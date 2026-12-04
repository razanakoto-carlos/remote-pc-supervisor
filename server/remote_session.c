#include "remote_session.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "bus.h"
#include "db.h"
#include "kvconf.h"
#include "log.h"
#include "protocol.h"
#include "registry.h"

static int g_consent_timeout = 60;

void rs_init(int consent_timeout_s) { g_consent_timeout = consent_timeout_s; }

/* Notifie la page « session distante » de l'administrateur. */
static void notify_ws(const agent_entry_t *e, unsigned long ws, const char *state, const char *reason) {
  cJSON *j = cJSON_CreateObject();
  cJSON_AddStringToObject(j, "t", "remote_state");
  cJSON_AddStringToObject(j, "agent", e->id);
  cJSON_AddStringToObject(j, "state", state);
  cJSON_AddNumberToObject(j, "session", (double)e->sess_iid);
  cJSON_AddBoolToObject(j, "control", e->sess_control);
  if (e->scr_w > 0) {
    cJSON_AddNumberToObject(j, "width", e->scr_w);
    cJSON_AddNumberToObject(j, "height", e->scr_h);
  }
  if (reason) cJSON_AddStringToObject(j, "reason", reason);
  bus_to_web_json(ws, j);
  cJSON_Delete(j);
}

static void send_end_to_agent(const agent_entry_t *e, const char *reason) {
  cJSON *j = cJSON_CreateObject();
  cJSON_AddNumberToObject(j, "session", (double)e->sess_iid);
  cJSON_AddStringToObject(j, "reason", reason);
  bus_to_agent_json(e->id, MSG_REMOTE_END, j);
  cJSON_Delete(j);
}

/* Termine la session du poste e. Verrou du registre requis. */
static void end_locked(agent_entry_t *e, const char *status, const char *end_reason, int tell_agent) {
  if (e->sess == SESS_NONE) return;
  db_interv_end(e->sess_iid, status, end_reason);
  if (tell_agent && e->online) send_end_to_agent(e, end_reason);
  notify_ws(e, e->sess_ws, !strcmp(status, "refusee") ? "refused" : "ended", end_reason);

  char detail[96];
  snprintf(detail, sizeof detail, "intervention %ld : %s", e->sess_iid, end_reason);
  db_audit(e->sess_admin, "assistance_fin", e->id, detail);
  log_info("session %ld (%s) terminée : %s", e->sess_iid, e->id, end_reason);

  e->sess = SESS_NONE;
  e->sess_iid = 0;
  e->sess_ws = 0;
  e->sess_admin[0] = '\0';
  e->sess_control = 0;
  e->scr_w = e->scr_h = 0;
  registry_touch();
}

/* Vérifie que le message de l'agent concerne bien la session en cours. */
static agent_entry_t *find_session(const char *agent, const cJSON *j) {
  agent_entry_t *e = registry_find(agent);
  if (!e || e->sess == SESS_NONE) return NULL;
  const cJSON *sid = cJSON_GetObjectItem(j, "session");
  if (!cJSON_IsNumber(sid) || (long)sid->valuedouble != e->sess_iid) {
    log_warn("agent %s : identifiant de session inattendu", agent);
    return NULL;
  }
  return e;
}

/* ------------------------------------------------------------------ */
/* Thread web                                                          */
/* ------------------------------------------------------------------ */

int rs_request(const char *agent, const char *admin, const char *reason, unsigned long ws, char *err,
               size_t errlen) {
  int rc = -1;
  registry_lock();
  agent_entry_t *e = registry_find(agent);
  if (!e || e->revoked) {
    snprintf(err, errlen, "poste inconnu");
  } else if (!e->online) {
    snprintf(err, errlen, "poste hors ligne");
  } else if (e->sess != SESS_NONE) {
    snprintf(err, errlen, "une session est déjà en cours sur ce poste (%s)", e->sess_admin);
  } else if (registry_find_by_ws(ws)) {
    snprintf(err, errlen, "cette page pilote déjà une session");
  } else {
    long iid = db_interv_create(agent, admin, "assistance", reason, "en_attente");
    if (iid < 0) {
      snprintf(err, errlen, "erreur base de données");
    } else {
      e->sess = SESS_PENDING;
      e->sess_iid = iid;
      e->sess_ws = ws;
      str_copy(e->sess_admin, sizeof e->sess_admin, admin);
      e->sess_control = 0;
      e->sess_since = time(NULL);
      registry_touch();

      cJSON *j = cJSON_CreateObject();
      cJSON_AddNumberToObject(j, "session", (double)iid);
      cJSON_AddStringToObject(j, "admin", admin);
      cJSON_AddStringToObject(j, "reason", reason ? reason : "");
      cJSON_AddNumberToObject(j, "timeout", g_consent_timeout);
      bus_to_agent_json(agent, MSG_REMOTE_REQUEST, j);
      cJSON_Delete(j);

      notify_ws(e, ws, "pending", NULL);
      db_audit(admin, "assistance_demande", agent, reason);
      log_info("session %ld : %s demande l'accès à %s", iid, admin, agent);
      rc = 0;
    }
  }
  registry_unlock();
  return rc;
}

void rs_stop_by_ws(unsigned long ws, const char *end_reason) {
  registry_lock();
  agent_entry_t *e = registry_find_by_ws(ws);
  if (e) end_locked(e, e->sess == SESS_ACTIVE ? "terminee" : "echec", end_reason, 1);
  registry_unlock();
}

/* Reconstruit un événement propre à partir de l'entrée du navigateur. */
static cJSON *sanitize_input(const cJSON *in) {
  static const char *kinds[] = {"move", "down", "up", "wheel", "keydown", "keyup"};
  const char *kind = cJSON_GetStringValue(cJSON_GetObjectItem(in, "kind"));
  int ok = 0;
  for (size_t i = 0; kind && i < sizeof kinds / sizeof *kinds; i++)
    if (!strcmp(kind, kinds[i])) ok = 1;
  if (!ok) return NULL;

  cJSON *out = cJSON_CreateObject();
  cJSON_AddStringToObject(out, "kind", kind);
  if (!strncmp(kind, "key", 3)) {
    const char *key = cJSON_GetStringValue(cJSON_GetObjectItem(in, "key"));
    const char *code = cJSON_GetStringValue(cJSON_GetObjectItem(in, "code"));
    if (!key || strlen(key) > 32 || (code && strlen(code) > 32)) {
      cJSON_Delete(out);
      return NULL;
    }
    cJSON_AddStringToObject(out, "key", key);
    cJSON_AddStringToObject(out, "code", code ? code : "");
  } else {
    const cJSON *x = cJSON_GetObjectItem(in, "x"), *y = cJSON_GetObjectItem(in, "y");
    if (!cJSON_IsNumber(x) || !cJSON_IsNumber(y)) {
      cJSON_Delete(out);
      return NULL;
    }
    double fx = x->valuedouble, fy = y->valuedouble;
    fx = fx < 0 ? 0 : fx > 1 ? 1 : fx;
    fy = fy < 0 ? 0 : fy > 1 ? 1 : fy;
    cJSON_AddNumberToObject(out, "x", fx);
    cJSON_AddNumberToObject(out, "y", fy);
    const cJSON *b = cJSON_GetObjectItem(in, "button");
    int btn = cJSON_IsNumber(b) ? b->valueint : 0;
    cJSON_AddNumberToObject(out, "button", btn < 0 || btn > 2 ? 0 : btn);
    const cJSON *dy = cJSON_GetObjectItem(in, "dy");
    if (cJSON_IsNumber(dy)) cJSON_AddNumberToObject(out, "dy", dy->valuedouble > 0 ? 1 : -1);
  }
  return out;
}

int rs_forward_input(unsigned long ws, const cJSON *in) {
  int rc = -1;
  registry_lock();
  agent_entry_t *e = registry_find_by_ws(ws);
  /* Le serveur vérifie le droit de contrôle ; l'agent le revérifiera aussi. */
  if (e && e->sess == SESS_ACTIVE && e->sess_control) {
    cJSON *clean = sanitize_input(in);
    if (clean) {
      cJSON_AddNumberToObject(clean, "session", (double)e->sess_iid);
      bus_to_agent_json(e->id, MSG_INPUT, clean);
      cJSON_Delete(clean);
      rc = 0;
    }
  }
  registry_unlock();
  return rc;
}

void rs_frame_ack(unsigned long ws) {
  registry_lock();
  agent_entry_t *e = registry_find_by_ws(ws);
  if (e && e->sess == SESS_ACTIVE) bus_to_agent(e->id, MSG_FRAME_ACK, NULL, 0);
  registry_unlock();
}

/* ------------------------------------------------------------------ */
/* Thread passerelle                                                   */
/* ------------------------------------------------------------------ */

void rs_on_accept(const char *agent, const cJSON *j) {
  registry_lock();
  agent_entry_t *e = find_session(agent, j);
  if (e && e->sess == SESS_PENDING) {
    const cJSON *c = cJSON_GetObjectItem(j, "control");
    const cJSON *w = cJSON_GetObjectItem(j, "width"), *h = cJSON_GetObjectItem(j, "height");
    e->sess = SESS_ACTIVE;
    e->sess_control = cJSON_IsTrue(c) || (cJSON_IsNumber(c) && c->valueint);
    e->scr_w = cJSON_IsNumber(w) ? w->valueint : 0;
    e->scr_h = cJSON_IsNumber(h) ? h->valueint : 0;
    e->sess_since = time(NULL);
    db_interv_start(e->sess_iid, e->sess_control);
    db_audit(e->sess_admin, "assistance_acceptee", e->id,
             e->sess_control ? "affichage + contrôle" : "affichage seul");
    notify_ws(e, e->sess_ws, "active", NULL);
    registry_touch();

    /* Diagnostic automatique joint à la session (traçabilité). */
    cJSON *d = cJSON_CreateObject();
    cJSON_AddNumberToObject(d, "req", (double)e->sess_iid);
    bus_to_agent_json(e->id, MSG_DIAG_REQUEST, d);
    cJSON_Delete(d);
    log_info("session %ld acceptée par l'utilisateur de %s (contrôle=%d)", e->sess_iid, agent,
             e->sess_control);
  }
  registry_unlock();
}

void rs_on_refuse(const char *agent, const cJSON *j) {
  registry_lock();
  agent_entry_t *e = find_session(agent, j);
  if (e && e->sess == SESS_PENDING) {
    const char *why = cJSON_GetStringValue(cJSON_GetObjectItem(j, "reason"));
    if (!why || strlen(why) > 40) why = "refus_utilisateur";
    end_locked(e, "refusee", why, 0);
  }
  registry_unlock();
}

void rs_on_end(const char *agent, const cJSON *j) {
  registry_lock();
  agent_entry_t *e = find_session(agent, j);
  if (e) end_locked(e, e->sess == SESS_ACTIVE ? "terminee" : "refusee", "arret_utilisateur", 0);
  registry_unlock();
}

void rs_on_control(const char *agent, const cJSON *j) {
  registry_lock();
  agent_entry_t *e = find_session(agent, j);
  if (e && e->sess == SESS_ACTIVE) {
    const cJSON *c = cJSON_GetObjectItem(j, "control");
    e->sess_control = cJSON_IsTrue(c) || (cJSON_IsNumber(c) && c->valueint);
    if (e->sess_control) db_interv_grant_control(e->sess_iid);
    db_audit("utilisateur", e->sess_control ? "controle_accorde" : "controle_retire", e->id, NULL);
    notify_ws(e, e->sess_ws, "active", NULL);
    registry_touch();
  }
  registry_unlock();
}

void rs_on_frame(const char *agent, const uint8_t *data, size_t len) {
  registry_lock();
  agent_entry_t *e = registry_find(agent);
  if (e && e->sess == SESS_ACTIVE) bus_to_web(e->sess_ws, agent, 1, data, len);
  registry_unlock();
}

void rs_on_agent_offline(const char *agent) {
  registry_lock();
  agent_entry_t *e = registry_find(agent);
  if (e && e->sess != SESS_NONE)
    end_locked(e, e->sess == SESS_ACTIVE ? "terminee" : "echec", "perte_connexion", 0);
  registry_unlock();
}

void rs_check_timeouts(void) {
  time_t now = time(NULL);
  registry_lock();
  for (int i = 0; i < registry_count(); i++) {
    agent_entry_t *e = registry_at(i);
    /* Filet de sécurité : l'agent refuse normalement de lui-même à l'expiration. */
    if (e->sess == SESS_PENDING && now - e->sess_since > g_consent_timeout + 15)
      end_locked(e, "echec", "delai_depasse", 1);
  }
  registry_unlock();
}

void rs_shutdown(void) {
  registry_lock();
  for (int i = 0; i < registry_count(); i++) {
    agent_entry_t *e = registry_at(i);
    if (e->sess != SESS_NONE) end_locked(e, e->sess == SESS_ACTIVE ? "terminee" : "echec", "arret_serveur", 1);
  }
  registry_unlock();
}
