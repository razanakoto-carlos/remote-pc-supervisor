#include "web.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "auth.h"
#include "bus.h"
#include "db.h"
#include "kvconf.h"
#include "log.h"
#include "mongoose.h"
#include "protocol.h"
#include "registry.h"
#include "remote_session.h"
#include "security.h"

/* En-têtes de sécurité ajoutés à toutes les réponses. */
#define SEC_HEADERS                                                                          \
  "X-Content-Type-Options: nosniff\r\n"                                                      \
  "X-Frame-Options: DENY\r\n"                                                                \
  "Referrer-Policy: no-referrer\r\n"                                                         \
  "Content-Security-Policy: default-src 'self'; img-src 'self' blob: data:; "                \
  "connect-src 'self'; style-src 'self'; script-src 'self'; frame-ancestors 'none'; "        \
  "base-uri 'none'; form-action 'self'\r\n"

#define JSON_HEADERS "Content-Type: application/json; charset=utf-8\r\nCache-Control: no-store\r\n" SEC_HEADERS

#define WS_SEND_LIMIT (8u * 1024u * 1024u) /* au-delà, les images sont abandonnées */

typedef struct ws_client {
  struct ws_client *next;
  unsigned long id; /* mg_connection::id */
  char token[65];
  char login[64];
  int role;
} ws_client_t;

static struct mg_mgr s_mgr;
static const server_config_t *g_cfg;
static struct mg_str g_cert, g_key;
static ws_client_t *g_ws;
static unsigned long g_last_version = (unsigned long)-1;
static time_t g_last_broadcast;

/* ------------------------------------------------------------------ */
/* Aides HTTP                                                          */
/* ------------------------------------------------------------------ */

static void reply_json(struct mg_connection *c, int code, cJSON *j) {
  char *s = cJSON_PrintUnformatted(j);
  mg_http_reply(c, code, JSON_HEADERS, "%s", s ? s : "{}");
  free(s);
  cJSON_Delete(j);
}

static void reply_err(struct mg_connection *c, int code, const char *msg) {
  cJSON *j = cJSON_CreateObject();
  cJSON_AddStringToObject(j, "error", msg);
  reply_json(c, code, j);
}

static void reply_ok(struct mg_connection *c) {
  cJSON *j = cJSON_CreateObject();
  cJSON_AddBoolToObject(j, "ok", 1);
  reply_json(c, 200, j);
}

static int is_method(struct mg_http_message *hm, const char *m) {
  return mg_strcmp(hm->method, mg_str(m)) == 0;
}

static void client_ip(struct mg_connection *c, char *out, size_t n) {
  mg_snprintf(out, n, "%M", mg_print_ip, &c->rem);
}

/* Lit le jeton de session dans le cookie "sid". */
static void cookie_token(struct mg_http_message *hm, char out[65]) {
  out[0] = '\0';
  struct mg_str *ck = mg_http_get_header(hm, "Cookie");
  if (!ck) return;
  struct mg_str v = mg_http_get_header_var(*ck, mg_str("sid"));
  if (v.len == 64) {
    memcpy(out, v.buf, 64);
    out[64] = '\0';
  }
}

/* Protection CSRF / CSWSH : l'Origin, si présente, doit être le serveur lui-même. */
static int origin_ok(struct mg_http_message *hm) {
  struct mg_str *origin = mg_http_get_header(hm, "Origin");
  struct mg_str *host = mg_http_get_header(hm, "Host");
  if (!origin) return 1; /* clients non navigateurs (curl, tests) */
  if (!host) return 0;
  char expected[300];
  mg_snprintf(expected, sizeof expected, "https://%.*s", (int)host->len, host->buf);
  return origin->len == strlen(expected) && memcmp(origin->buf, expected, origin->len) == 0;
}

/* Exige une session valide d'un rôle minimal ; répond 401/403 sinon. */
static auth_session_t *require(struct mg_connection *c, struct mg_http_message *hm, int min_role) {
  char tok[65];
  cookie_token(hm, tok);
  auth_session_t *s = auth_session_get(tok);
  if (!s) {
    reply_err(c, 401, "authentification requise");
    return NULL;
  }
  if (s->role < min_role) {
    reply_err(c, 403, "droits insuffisants");
    return NULL;
  }
  return s;
}

/* Corps JSON d'une requête POST (Content-Type obligatoire : bloque les formulaires cross-site). */
static cJSON *body_json(struct mg_connection *c, struct mg_http_message *hm) {
  struct mg_str *ct = mg_http_get_header(hm, "Content-Type");
  if (!ct || ct->len < 16 || strncasecmp(ct->buf, "application/json", 16) != 0) {
    reply_err(c, 415, "Content-Type application/json attendu");
    return NULL;
  }
  if (!origin_ok(hm)) {
    reply_err(c, 403, "origine refusée");
    return NULL;
  }
  cJSON *j = cJSON_ParseWithLength(hm->body.buf, hm->body.len);
  if (!j || !cJSON_IsObject(j)) {
    cJSON_Delete(j);
    reply_err(c, 400, "JSON invalide");
    return NULL;
  }
  return j;
}

static const char *jstr(const cJSON *j, const char *k) {
  return cJSON_GetStringValue(cJSON_GetObjectItem(j, k));
}

/* Copie la capture mg_match dans buf et vérifie que c'est un identifiant sûr. */
static int cap_ident(struct mg_str cap, char *buf, size_t n) {
  if (cap.len == 0 || cap.len >= n) return 0;
  memcpy(buf, cap.buf, cap.len);
  buf[cap.len] = '\0';
  return valid_ident(buf, n - 1);
}

static int qvar(struct mg_http_message *hm, const char *name, char *buf, size_t n) {
  int r = mg_http_get_var(&hm->query, name, buf, n);
  return r > 0;
}

/* ------------------------------------------------------------------ */
/* API : authentification                                              */
/* ------------------------------------------------------------------ */

static void api_login(struct mg_connection *c, struct mg_http_message *hm) {
  cJSON *b = body_json(c, hm);
  if (!b) return;
  const char *login = jstr(b, "login"), *pwd = jstr(b, "password");
  char ip[64], err[128];
  client_ip(c, ip, sizeof ip);
  if (!login || !pwd || strlen(pwd) > 256) {
    cJSON_Delete(b);
    reply_err(c, 400, "login et password requis");
    return;
  }
  int role = auth_check_credentials(login, pwd, ip, err, sizeof err);
  if (role == ROLE_NONE) {
    cJSON_Delete(b);
    reply_err(c, 401, err);
    return;
  }
  auth_session_t *s = auth_session_create(login, role);
  cJSON_Delete(b); /* login pointe dans b : ne plus l'utiliser après ceci */
  if (!s) {
    reply_err(c, 500, "session impossible");
    return;
  }
  char headers[512];
  snprintf(headers, sizeof headers,
           "Set-Cookie: sid=%s; Path=/; HttpOnly; Secure; SameSite=Strict; Max-Age=43200\r\n" JSON_HEADERS,
           s->token);
  cJSON *j = cJSON_CreateObject();
  cJSON_AddStringToObject(j, "login", s->login);
  cJSON_AddStringToObject(j, "role", role_to_str(s->role));
  char *txt = cJSON_PrintUnformatted(j);
  mg_http_reply(c, 200, headers, "%s", txt);
  free(txt);
  cJSON_Delete(j);
  log_info("connexion web de %s (%s) depuis %s", s->login, role_to_str(role), ip);
}

static void api_logout(struct mg_connection *c, struct mg_http_message *hm) {
  char tok[65];
  cookie_token(hm, tok);
  auth_session_t *s = auth_session_get(tok);
  if (s) {
    db_audit(s->login, "deconnexion", "web", NULL);
    auth_session_destroy(tok);
  }
  mg_http_reply(c, 200,
                "Set-Cookie: sid=; Path=/; HttpOnly; Secure; SameSite=Strict; Max-Age=0\r\n" JSON_HEADERS,
                "{\"ok\":true}");
}

static void api_me(struct mg_connection *c, struct mg_http_message *hm) {
  auth_session_t *s = require(c, hm, ROLE_OBSERVATEUR);
  if (!s) return;
  cJSON *j = cJSON_CreateObject();
  cJSON_AddStringToObject(j, "login", s->login);
  cJSON_AddStringToObject(j, "role", role_to_str(s->role));
  reply_json(c, 200, j);
}

static void api_change_password(struct mg_connection *c, struct mg_http_message *hm) {
  auth_session_t *s = require(c, hm, ROLE_OBSERVATEUR);
  if (!s) return;
  cJSON *b = body_json(c, hm);
  if (!b) return;
  const char *old = jstr(b, "old"), *nw = jstr(b, "new");
  db_admin_t a;
  char hash[PWD_HASH_MAX];
  if (!old || !nw || strlen(nw) < 10 || strlen(nw) > 256) {
    reply_err(c, 400, "nouveau mot de passe : 10 caractères minimum");
  } else if (db_admin_get(s->login, &a) != 1 || !password_verify(old, a.pwd_hash)) {
    reply_err(c, 403, "mot de passe actuel incorrect");
  } else if (password_hash(nw, hash, sizeof hash) != 0 || db_admin_set_password(s->login, hash) != 0) {
    reply_err(c, 500, "échec de la mise à jour");
  } else {
    db_audit(s->login, "mot_de_passe_change", s->login, NULL);
    reply_ok(c);
  }
  cJSON_Delete(b);
}

/* ------------------------------------------------------------------ */
/* API : postes                                                        */
/* ------------------------------------------------------------------ */

static void api_agents_list(struct mg_connection *c, struct mg_http_message *hm) {
  if (!require(c, hm, ROLE_OBSERVATEUR)) return;
  cJSON *j = cJSON_CreateObject();
  cJSON_AddNumberToObject(j, "now", (double)time(NULL));
  cJSON_AddItemToObject(j, "agents", registry_list_json());
  reply_json(c, 200, j);
}

static void api_agent_get(struct mg_connection *c, struct mg_http_message *hm, const char *id) {
  auth_session_t *s = require(c, hm, ROLE_OBSERVATEUR);
  if (!s) return;
  cJSON *a = registry_agent_json(id);
  if (!a) {
    reply_err(c, 404, "poste inconnu");
    return;
  }
  cJSON_AddNumberToObject(a, "now", (double)time(NULL));
  if (s->role >= ROLE_TECHNICIEN) {
    db_interv_filter_t f = {.agent = id, .limit = 25};
    cJSON_AddItemToObject(a, "interventions", db_interv_list(&f, 0));
  }
  reply_json(c, 200, a);
}

static void api_agent_diag(struct mg_connection *c, struct mg_http_message *hm, const char *id) {
  auth_session_t *s = require(c, hm, ROLE_TECHNICIEN);
  if (!s) return;
  if (!origin_ok(hm)) {
    reply_err(c, 403, "origine refusée");
    return;
  }
  registry_lock();
  agent_entry_t *e = registry_find(id);
  int online = e && e->online && !e->revoked;
  registry_unlock();
  if (!online) {
    reply_err(c, 409, "poste hors ligne ou inconnu");
    return;
  }
  long iid = db_interv_create(id, s->login, "diagnostic", NULL, "en_cours");
  if (iid < 0) {
    reply_err(c, 500, "erreur base de données");
    return;
  }
  cJSON *req = cJSON_CreateObject();
  cJSON_AddNumberToObject(req, "req", (double)iid);
  bus_to_agent_json(id, MSG_DIAG_REQUEST, req);
  cJSON_Delete(req);
  db_audit(s->login, "diagnostic_demande", id, NULL);

  cJSON *j = cJSON_CreateObject();
  cJSON_AddNumberToObject(j, "intervention", (double)iid);
  reply_json(c, 202, j);
}

static void api_agent_create(struct mg_connection *c, struct mg_http_message *hm) {
  auth_session_t *s = require(c, hm, ROLE_ADMIN);
  if (!s) return;
  cJSON *b = body_json(c, hm);
  if (!b) return;
  const char *id = jstr(b, "id");
  char token[65], hash[65];
  if (!valid_ident(id, 63)) {
    reply_err(c, 400, "identifiant invalide (lettres, chiffres, . _ -)");
  } else if (random_hex(token, 32) != 0) {
    reply_err(c, 500, "aléa indisponible");
  } else {
    sha256_hex(token, strlen(token), hash);
    int rc = db_agent_create(id, hash);
    if (rc == -2) {
      reply_err(c, 409, "ce poste existe déjà");
    } else if (rc != 0) {
      reply_err(c, 500, "erreur base de données");
    } else {
      registry_lock();
      registry_add(id);
      registry_unlock();
      db_audit(s->login, "poste_ajoute", id, NULL);
      cJSON *j = cJSON_CreateObject();
      cJSON_AddStringToObject(j, "id", id);
      cJSON_AddStringToObject(j, "token", token); /* affiché une seule fois */
      reply_json(c, 201, j);
    }
  }
  cJSON_Delete(b);
}

static void api_agent_revoke(struct mg_connection *c, struct mg_http_message *hm, const char *id) {
  auth_session_t *s = require(c, hm, ROLE_ADMIN);
  if (!s) return;
  if (!origin_ok(hm)) {
    reply_err(c, 403, "origine refusée");
    return;
  }
  if (db_agent_revoke(id) != 0) {
    reply_err(c, 404, "poste inconnu");
    return;
  }
  registry_lock();
  agent_entry_t *e = registry_find(id);
  if (e) e->revoked = 1;
  registry_touch();
  registry_unlock();
  bus_to_agent(id, BUS_KICK_AGENT, NULL, 0);
  db_audit(s->login, "poste_revoque", id, NULL);
  reply_ok(c);
}

/* ------------------------------------------------------------------ */
/* API : traçabilité                                                   */
/* ------------------------------------------------------------------ */

static void read_filter(struct mg_http_message *hm, db_interv_filter_t *f, char *agent, char *admin,
                        char *type, char *status) {
  char num[32];
  memset(f, 0, sizeof *f);
  if (qvar(hm, "agent", agent, 64) && valid_ident(agent, 63)) f->agent = agent;
  if (qvar(hm, "admin", admin, 64) && valid_ident(admin, 63)) f->admin = admin;
  if (qvar(hm, "type", type, 32) && valid_ident(type, 31)) f->type = type;
  if (qvar(hm, "status", status, 32) && valid_ident(status, 31)) f->status = status;
  if (qvar(hm, "from", num, sizeof num)) f->from = atol(num);
  if (qvar(hm, "to", num, sizeof num)) f->to = atol(num);
  if (qvar(hm, "limit", num, sizeof num)) f->limit = atoi(num);
}

static void api_interventions(struct mg_connection *c, struct mg_http_message *hm) {
  if (!require(c, hm, ROLE_TECHNICIEN)) return;
  char agent[64], admin[64], type[32], status[32];
  db_interv_filter_t f;
  read_filter(hm, &f, agent, admin, type, status);
  cJSON *j = cJSON_CreateObject();
  cJSON_AddItemToObject(j, "interventions", db_interv_list(&f, 0));
  reply_json(c, 200, j);
}

static void api_intervention_get(struct mg_connection *c, struct mg_http_message *hm, long id) {
  if (!require(c, hm, ROLE_TECHNICIEN)) return;
  cJSON *o = db_interv_get(id);
  if (!o) {
    reply_err(c, 404, "intervention inconnue");
    return;
  }
  /* Le diagnostic est stocké en texte JSON : on le renvoie comme objet. */
  cJSON *d = cJSON_GetObjectItem(o, "diagnostic");
  if (cJSON_IsString(d)) {
    cJSON *parsed = cJSON_Parse(d->valuestring);
    if (parsed) cJSON_ReplaceItemInObject(o, "diagnostic", parsed);
  }
  reply_json(c, 200, o);
}

/* Champ CSV : guillemets doublés, neutralisation des formules (=, +, -, @). */
static void csv_field(char **buf, size_t *len, size_t *cap, const char *s) {
  size_t need = *len + 2 * strlen(s) + 8;
  if (need > *cap) {
    while (*cap < need) *cap *= 2;
    *buf = realloc(*buf, *cap);
  }
  char *p = *buf + *len;
  *p++ = '"';
  if (strchr("=+-@", s[0]) && s[0]) *p++ = '\'';
  for (; *s; s++) {
    if (*s == '"') *p++ = '"';
    *p++ = (*s == '\n' || *s == '\r') ? ' ' : *s;
  }
  *p++ = '"';
  *len = (size_t)(p - *buf);
}

static void api_interventions_csv(struct mg_connection *c, struct mg_http_message *hm) {
  auth_session_t *s = require(c, hm, ROLE_TECHNICIEN);
  if (!s) return;
  char agent[64], admin[64], type[32], status[32];
  db_interv_filter_t f;
  read_filter(hm, &f, agent, admin, type, status);
  if (f.limit == 0) f.limit = 5000;
  cJSON *rows = db_interv_list(&f, 1);

  static const char *cols[] = {"id", "agent_id", "admin_login", "type", "reason", "status", "requested_at",
                               "started_at", "ended_at", "end_reason", "control_granted", "diagnostic"};
  const size_t ncols = sizeof cols / sizeof *cols;
  size_t cap = 4096, len = 0;
  char *buf = malloc(cap);
  for (size_t i = 0; i < ncols; i++) {
    csv_field(&buf, &len, &cap, cols[i]);
    buf[len++] = i + 1 < ncols ? ';' : '\n';
  }
  cJSON *row;
  cJSON_ArrayForEach(row, rows) {
    for (size_t i = 0; i < ncols; i++) {
      cJSON *v = cJSON_GetObjectItem(row, cols[i]);
      char tmp[64] = "";
      const char *txt = tmp;
      if (cJSON_IsString(v)) {
        txt = v->valuestring;
      } else if (cJSON_IsNumber(v)) {
        time_t t = (time_t)v->valuedouble;
        struct tm tm;
        if (strstr(cols[i], "_at") && t > 0 && localtime_r(&t, &tm))
          strftime(tmp, sizeof tmp, "%Y-%m-%d %H:%M:%S", &tm);
        else
          snprintf(tmp, sizeof tmp, "%.0f", v->valuedouble);
      }
      csv_field(&buf, &len, &cap, txt);
      buf[len++] = i + 1 < ncols ? ';' : '\n';
    }
  }
  buf[len] = '\0';
  cJSON_Delete(rows);
  db_audit(s->login, "export_journal", "csv", NULL);
  mg_http_reply(c, 200,
                "Content-Type: text/csv; charset=utf-8\r\n"
                "Content-Disposition: attachment; filename=\"interventions.csv\"\r\n"
                "Cache-Control: no-store\r\n" SEC_HEADERS,
                "%s", buf);
  free(buf);
}

/* ------------------------------------------------------------------ */
/* API : comptes et audit (rôle admin)                                 */
/* ------------------------------------------------------------------ */

static void api_admins_list(struct mg_connection *c, struct mg_http_message *hm) {
  if (!require(c, hm, ROLE_ADMIN)) return;
  cJSON *j = cJSON_CreateObject();
  cJSON_AddItemToObject(j, "admins", db_admin_list());
  reply_json(c, 200, j);
}

static void api_admin_create(struct mg_connection *c, struct mg_http_message *hm) {
  auth_session_t *s = require(c, hm, ROLE_ADMIN);
  if (!s) return;
  cJSON *b = body_json(c, hm);
  if (!b) return;
  const char *login = jstr(b, "login"), *pwd = jstr(b, "password"), *role = jstr(b, "role");
  char hash[PWD_HASH_MAX];
  if (!valid_ident(login, 63)) {
    reply_err(c, 400, "identifiant invalide");
  } else if (!pwd || strlen(pwd) < 10 || strlen(pwd) > 256) {
    reply_err(c, 400, "mot de passe : 10 caractères minimum");
  } else if (role_from_str(role) == ROLE_NONE) {
    reply_err(c, 400, "rôle invalide (observateur, technicien, admin)");
  } else if (password_hash(pwd, hash, sizeof hash) != 0) {
    reply_err(c, 500, "hachage impossible");
  } else {
    int rc = db_admin_create(login, hash, role);
    if (rc == -2) {
      reply_err(c, 409, "ce compte existe déjà");
    } else if (rc != 0) {
      reply_err(c, 500, "erreur base de données");
    } else {
      db_audit(s->login, "compte_cree", login, role);
      reply_ok(c);
    }
  }
  cJSON_Delete(b);
}

static void api_admin_active(struct mg_connection *c, struct mg_http_message *hm, const char *login, int active) {
  auth_session_t *s = require(c, hm, ROLE_ADMIN);
  if (!s) return;
  if (!origin_ok(hm)) {
    reply_err(c, 403, "origine refusée");
    return;
  }
  if (!active && !strcmp(login, s->login)) {
    reply_err(c, 400, "impossible de désactiver son propre compte");
    return;
  }
  if (db_admin_set_active(login, active) != 0) {
    reply_err(c, 404, "compte inconnu");
    return;
  }
  if (!active) auth_session_destroy_login(login);
  db_audit(s->login, active ? "compte_active" : "compte_desactive", login, NULL);
  reply_ok(c);
}

static void api_audit(struct mg_connection *c, struct mg_http_message *hm) {
  if (!require(c, hm, ROLE_ADMIN)) return;
  char num[16];
  int limit = qvar(hm, "limit", num, sizeof num) ? atoi(num) : 200;
  cJSON *j = cJSON_CreateObject();
  cJSON_AddItemToObject(j, "audit", db_audit_list(limit));
  reply_json(c, 200, j);
}

static void api_registered_agents(struct mg_connection *c, struct mg_http_message *hm) {
  if (!require(c, hm, ROLE_ADMIN)) return;
  cJSON *j = cJSON_CreateObject();
  cJSON_AddItemToObject(j, "agents", db_agent_list());
  reply_json(c, 200, j);
}

/* ------------------------------------------------------------------ */
/* Routage                                                             */
/* ------------------------------------------------------------------ */

static void handle_api(struct mg_connection *c, struct mg_http_message *hm) {
  struct mg_str caps[3];
  char id[64];
  int get = is_method(hm, "GET"), post = is_method(hm, "POST");

  if (post && mg_match(hm->uri, mg_str("/api/login"), NULL)) return api_login(c, hm);
  if (post && mg_match(hm->uri, mg_str("/api/logout"), NULL)) return api_logout(c, hm);
  if (get && mg_match(hm->uri, mg_str("/api/me"), NULL)) return api_me(c, hm);
  if (post && mg_match(hm->uri, mg_str("/api/me/password"), NULL)) return api_change_password(c, hm);

  if (get && mg_match(hm->uri, mg_str("/api/agents"), NULL)) return api_agents_list(c, hm);
  if (post && mg_match(hm->uri, mg_str("/api/agents"), NULL)) return api_agent_create(c, hm);
  if (get && mg_match(hm->uri, mg_str("/api/registered-agents"), NULL)) return api_registered_agents(c, hm);
  if (mg_match(hm->uri, mg_str("/api/agents/*/diagnostic"), caps) && post) {
    if (!cap_ident(caps[0], id, sizeof id)) return reply_err(c, 400, "identifiant invalide");
    return api_agent_diag(c, hm, id);
  }
  if (mg_match(hm->uri, mg_str("/api/agents/*/revoke"), caps) && post) {
    if (!cap_ident(caps[0], id, sizeof id)) return reply_err(c, 400, "identifiant invalide");
    return api_agent_revoke(c, hm, id);
  }
  if (mg_match(hm->uri, mg_str("/api/agents/*"), caps) && get) {
    if (!cap_ident(caps[0], id, sizeof id)) return reply_err(c, 400, "identifiant invalide");
    return api_agent_get(c, hm, id);
  }

  if (get && mg_match(hm->uri, mg_str("/api/interventions.csv"), NULL)) return api_interventions_csv(c, hm);
  if (get && mg_match(hm->uri, mg_str("/api/interventions"), NULL)) return api_interventions(c, hm);
  if (get && mg_match(hm->uri, mg_str("/api/interventions/*"), caps)) {
    char num[24];
    if (caps[0].len == 0 || caps[0].len >= sizeof num) return reply_err(c, 400, "identifiant invalide");
    memcpy(num, caps[0].buf, caps[0].len);
    num[caps[0].len] = '\0';
    return api_intervention_get(c, hm, atol(num));
  }

  if (get && mg_match(hm->uri, mg_str("/api/admins"), NULL)) return api_admins_list(c, hm);
  if (post && mg_match(hm->uri, mg_str("/api/admins"), NULL)) return api_admin_create(c, hm);
  if (post && mg_match(hm->uri, mg_str("/api/admins/*/disable"), caps)) {
    if (!cap_ident(caps[0], id, sizeof id)) return reply_err(c, 400, "identifiant invalide");
    return api_admin_active(c, hm, id, 0);
  }
  if (post && mg_match(hm->uri, mg_str("/api/admins/*/enable"), caps)) {
    if (!cap_ident(caps[0], id, sizeof id)) return reply_err(c, 400, "identifiant invalide");
    return api_admin_active(c, hm, id, 1);
  }
  if (get && mg_match(hm->uri, mg_str("/api/audit"), NULL)) return api_audit(c, hm);

  reply_err(c, 404, "route inconnue");
}

/* ------------------------------------------------------------------ */
/* WebSocket                                                           */
/* ------------------------------------------------------------------ */

static ws_client_t *ws_find(unsigned long id) {
  for (ws_client_t *w = g_ws; w; w = w->next)
    if (w->id == id) return w;
  return NULL;
}

static void ws_remove(unsigned long id) {
  for (ws_client_t **pp = &g_ws; *pp; pp = &(*pp)->next) {
    if ((*pp)->id == id) {
      ws_client_t *dead = *pp;
      *pp = dead->next;
      free(dead);
      return;
    }
  }
}

static struct mg_connection *conn_by_id(unsigned long id) {
  for (struct mg_connection *c = s_mgr.conns; c; c = c->next)
    if (c->id == id) return c;
  return NULL;
}

static void ws_send_json(struct mg_connection *c, cJSON *j) {
  char *s = cJSON_PrintUnformatted(j);
  if (s) mg_ws_send(c, s, strlen(s), WEBSOCKET_OP_TEXT);
  free(s);
  cJSON_Delete(j);
}

static void ws_upgrade(struct mg_connection *c, struct mg_http_message *hm) {
  char tok[65];
  cookie_token(hm, tok);
  auth_session_t *s = auth_session_get(tok);
  if (!s) return reply_err(c, 401, "authentification requise");
  if (!origin_ok(hm)) return reply_err(c, 403, "origine refusée");

  ws_client_t *w = calloc(1, sizeof *w);
  if (!w) return reply_err(c, 500, "mémoire");
  w->id = c->id;
  str_copy(w->token, sizeof w->token, tok);
  str_copy(w->login, sizeof w->login, s->login);
  w->role = s->role;
  w->next = g_ws;
  g_ws = w;
  mg_ws_upgrade(c, hm, NULL);
}

static cJSON *agents_event(void) {
  cJSON *j = cJSON_CreateObject();
  cJSON_AddStringToObject(j, "t", "agents");
  cJSON_AddNumberToObject(j, "now", (double)time(NULL));
  cJSON_AddItemToObject(j, "agents", registry_list_json());
  return j;
}

static void ws_message(struct mg_connection *c, struct mg_ws_message *wm) {
  ws_client_t *w = ws_find(c->id);
  if (!w || (wm->flags & 0x0F) != WEBSOCKET_OP_TEXT) return;

  auth_session_t *s = auth_session_get(w->token);
  if (!s) {
    cJSON *e = cJSON_CreateObject();
    cJSON_AddStringToObject(e, "t", "auth_expired");
    ws_send_json(c, e);
    c->is_draining = 1;
    return;
  }

  cJSON *j = cJSON_ParseWithLength(wm->data.buf, wm->data.len);
  const char *t = j ? jstr(j, "t") : NULL;
  if (!t) {
    cJSON_Delete(j);
    return;
  }

  if (!strcmp(t, "frame_ack")) {
    rs_frame_ack(c->id);
  } else if (!strcmp(t, "input")) {
    rs_forward_input(c->id, j);
  } else if (!strcmp(t, "remote_request")) {
    const char *agent = jstr(j, "agent"), *reason = jstr(j, "reason");
    char err[160] = "";
    int ok = 0;
    if (s->role < ROLE_TECHNICIEN) snprintf(err, sizeof err, "droits insuffisants (technicien requis)");
    else if (!valid_ident(agent, 63)) snprintf(err, sizeof err, "poste invalide");
    else if (!reason || strlen(reason) < 3 || strlen(reason) > 200)
      snprintf(err, sizeof err, "motif requis (3 à 200 caractères)");
    else ok = rs_request(agent, s->login, reason, c->id, err, sizeof err) == 0;
    if (!ok) {
      cJSON *e = cJSON_CreateObject();
      cJSON_AddStringToObject(e, "t", "remote_state");
      cJSON_AddStringToObject(e, "state", "error");
      cJSON_AddStringToObject(e, "reason", err);
      ws_send_json(c, e);
    }
  } else if (!strcmp(t, "remote_stop")) {
    rs_stop_by_ws(c->id, "arret_admin");
  } else if (!strcmp(t, "hello")) {
    ws_send_json(c, agents_event());
  }
  cJSON_Delete(j);
}

/* ------------------------------------------------------------------ */
/* Boucle d'événements                                                 */
/* ------------------------------------------------------------------ */

static void broadcast_text(const char *s, size_t len) {
  for (struct mg_connection *c = s_mgr.conns; c; c = c->next)
    if (c->is_websocket && ws_find(c->id)) mg_ws_send(c, s, len, WEBSOCKET_OP_TEXT);
}

/* Messages produits par le thread passerelle. */
static void drain_bus(void) {
  bus_msg_t *list = bus_take_web_msgs();
  for (bus_msg_t *m = list; m; m = m->next) {
    if (m->ws == 0) {
      broadcast_text((const char *)m->data, m->len);
      continue;
    }
    struct mg_connection *c = conn_by_id(m->ws);
    if (!c || !c->is_websocket) continue;
    if (m->binary) {
      if (c->send.len > WS_SEND_LIMIT) {
        /* Navigateur trop lent : on saute l'image et on débloque l'agent. */
        bus_to_agent(m->agent, MSG_FRAME_ACK, NULL, 0);
        continue;
      }
      mg_ws_send(c, m->data, m->len, WEBSOCKET_OP_BINARY);
    } else {
      mg_ws_send(c, m->data, m->len, WEBSOCKET_OP_TEXT);
    }
  }
  bus_free(list);
}

static void on_timer(void *arg) {
  (void)arg;
  time_t now = time(NULL);
  auth_sessions_gc();

  /* Ferme les WebSockets dont la session web a expiré. */
  for (ws_client_t *w = g_ws; w; w = w->next) {
    if (!auth_session_peek(w->token)) {
      struct mg_connection *c = conn_by_id(w->id);
      if (c && !c->is_draining) {
        cJSON *e = cJSON_CreateObject();
        cJSON_AddStringToObject(e, "t", "auth_expired");
        ws_send_json(c, e);
        c->is_draining = 1;
      }
    }
  }

  /* Diffuse l'état des postes si quelque chose a changé (ou toutes les 5 s). */
  unsigned long v = registry_version();
  if (g_ws && (v != g_last_version || now - g_last_broadcast >= 5)) {
    g_last_version = v;
    g_last_broadcast = now;
    cJSON *j = agents_event();
    char *s = cJSON_PrintUnformatted(j);
    if (s) broadcast_text(s, strlen(s));
    free(s);
    cJSON_Delete(j);
  }
}

static void ev_handler(struct mg_connection *c, int ev, void *ev_data) {
  if (ev == MG_EV_ACCEPT && c->fn_data != NULL) {
    struct mg_tls_opts opts = {.cert = g_cert, .key = g_key};
    mg_tls_init(c, &opts);
  } else if (ev == MG_EV_HTTP_MSG) {
    struct mg_http_message *hm = ev_data;
    if (mg_match(hm->uri, mg_str("/api/#"), NULL)) {
      handle_api(c, hm);
    } else if (mg_match(hm->uri, mg_str("/ws"), NULL)) {
      ws_upgrade(c, hm);
    } else {
      struct mg_http_serve_opts opts = {.root_dir = g_cfg->web_root, .extra_headers = SEC_HEADERS};
      mg_http_serve_dir(c, hm, &opts);
    }
  } else if (ev == MG_EV_WS_OPEN) {
    ws_send_json(c, agents_event());
  } else if (ev == MG_EV_WS_MSG) {
    ws_message(c, ev_data);
  } else if (ev == MG_EV_CLOSE) {
    if (ws_find(c->id)) {
      rs_stop_by_ws(c->id, "deconnexion_admin");
      ws_remove(c->id);
    }
  }
}

int web_init(const server_config_t *cfg) {
  g_cfg = cfg;
  mg_log_set(MG_LL_ERROR);
  mg_mgr_init(&s_mgr);
  g_cert = mg_file_read(&mg_fs_posix, cfg->cert);
  g_key = mg_file_read(&mg_fs_posix, cfg->key);
  if (g_cert.buf == NULL || g_key.buf == NULL) {
    log_error("web: certificat ou clé illisible (%s, %s)", cfg->cert, cfg->key);
    return -1;
  }
  int tls = strncmp(cfg->web_listen, "https://", 8) == 0;
  if (!tls) log_warn("web: écoute en HTTP clair ! À réserver aux tests locaux.");
  /* fn_data non NULL => TLS activé sur chaque connexion acceptée. */
  if (!mg_http_listen(&s_mgr, cfg->web_listen, ev_handler, tls ? (void *)1 : NULL)) {
    log_error("web: impossible d'écouter sur %s", cfg->web_listen);
    return -1;
  }
  mg_timer_add(&s_mgr, 1000, MG_TIMER_REPEAT, on_timer, NULL);
  log_info("interface web disponible sur %s", cfg->web_listen);
  return 0;
}

void web_run(volatile sig_atomic_t *stop) {
  while (!*stop) {
    mg_mgr_poll(&s_mgr, 20);
    drain_bus();
  }
}

void web_shutdown(void) {
  mg_mgr_poll(&s_mgr, 50);
  mg_mgr_free(&s_mgr);
  while (g_ws) {
    ws_client_t *n = g_ws->next;
    free(g_ws);
    g_ws = n;
  }
  free((void *)g_cert.buf);
  free((void *)g_key.buf);
}
