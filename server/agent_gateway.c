#include "agent_gateway.h"

#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "bus.h"
#include "conn.h"
#include "db.h"
#include "discovery.h"
#include "kvconf.h"
#include "log.h"
#include "net_tls.h"
#include "registry.h"
#include "remote_session.h"
#include "security.h"

#define MAX_SLOTS 1024
#define HELLO_TIMEOUT 10                  /* s pour s'authentifier après connexion */
#define OUT_LIMIT (16u * 1024u * 1024u)   /* tampon de sortie max par agent */

typedef enum { SL_FREE = 0, SL_HANDSHAKE, SL_HELLO, SL_READY } slot_state_t;

typedef struct {
  slot_state_t st;
  conn_t c;
  int want_write; /* poignée de main TLS en attente d'écriture */
  char agent[64];
  char ip[64];
  time_t opened;
} slot_t;

static slot_t g_slots[MAX_SLOTS];
static int g_listen_fd = -1;
static int g_disc_fd = -1; /* réponses UDP à la découverte automatique */
static SSL_CTX *g_ctx;
static const server_config_t *g_cfg;

int gateway_init(const server_config_t *cfg) {
  g_cfg = cfg;
  g_ctx = tls_server_ctx(cfg->cert, cfg->key);
  if (!g_ctx) return -1;
  g_listen_fd = tcp_listen(cfg->agent_bind, cfg->agent_port);
  if (g_listen_fd < 0) return -1;
  log_info("passerelle agents en écoute sur %s:%d (TLS)", cfg->agent_bind, cfg->agent_port);
  g_disc_fd = discovery_responder_open(cfg->agent_port);
  if (g_disc_fd >= 0) log_info("découverte automatique active (UDP %d)", cfg->agent_port);
  else log_warn("découverte automatique indisponible (UDP %d occupé ?)", cfg->agent_port);
  return 0;
}

/* ------------------------------------------------------------------ */

static void close_slot(int i, const char *why) {
  slot_t *s = &g_slots[i];
  if (s->st == SL_FREE) return;
  if (s->st == SL_READY) {
    int was_current = 0;
    registry_lock();
    agent_entry_t *e = registry_find(s->agent);
    if (e && e->slot == i) {
      e->online = 0;
      e->slot = -1;
      was_current = 1;
      registry_touch();
    }
    registry_unlock();
    if (was_current) {
      rs_on_agent_offline(s->agent);
      db_interv_fail_open_diags(s->agent, "perte_connexion");
      db_audit(s->agent, "agent_deconnexion", s->agent, why);
    }
    log_info("agent %s (%s) déconnecté : %s", s->agent, s->ip, why);
  } else {
    log_debug("connexion %s fermée avant authentification : %s", s->ip, why);
  }
  conn_close(&s->c);
  memset(s, 0, sizeof *s);
}

static int find_slot_by_agent(const char *agent) {
  for (int i = 0; i < MAX_SLOTS; i++)
    if (g_slots[i].st == SL_READY && !strcmp(g_slots[i].agent, agent)) return i;
  return -1;
}

static void accept_new(void) {
  for (;;) {
    int fd = accept(g_listen_fd, NULL, NULL);
    if (fd < 0) {
      if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
        log_warn("accept: %s", strerror(errno));
      return;
    }
    int i;
    for (i = 0; i < MAX_SLOTS && g_slots[i].st != SL_FREE; i++) {
    }
    if (i == MAX_SLOTS) {
      log_warn("trop de connexions agents, refus");
      close(fd);
      continue;
    }
    set_nonblocking(fd);
    SSL *ssl = SSL_new(g_ctx);
    if (!ssl) {
      close(fd);
      continue;
    }
    SSL_set_fd(ssl, fd);
    SSL_set_accept_state(ssl);
    slot_t *s = &g_slots[i];
    memset(s, 0, sizeof *s);
    conn_init(&s->c, fd, ssl, OUT_LIMIT);
    s->st = SL_HANDSHAKE;
    s->opened = time(NULL);
    peer_ip(fd, s->ip, sizeof s->ip);
  }
}

static int do_handshake(int i) {
  slot_t *s = &g_slots[i];
  int rc = SSL_accept(s->c.ssl);
  if (rc == 1) {
    s->st = SL_HELLO;
    s->want_write = 0;
    return 0;
  }
  int err = SSL_get_error(s->c.ssl, rc);
  if (err == SSL_ERROR_WANT_READ) {
    s->want_write = 0;
    return 0;
  }
  if (err == SSL_ERROR_WANT_WRITE) {
    s->want_write = 1;
    return 0;
  }
  log_warn("poignée de main TLS échouée depuis %s : %s", s->ip, tls_last_error());
  return -1;
}

/* ------------------------------------------------------------------ */
/* Traitement des messages reçus                                       */
/* ------------------------------------------------------------------ */

static const char *jstr(const cJSON *j, const char *k) {
  const char *v = cJSON_GetStringValue(cJSON_GetObjectItem(j, k));
  return v ? v : "";
}

static double jnum(const cJSON *j, const char *k) {
  const cJSON *v = cJSON_GetObjectItem(j, k);
  return cJSON_IsNumber(v) ? v->valuedouble : 0;
}

static int handle_hello(int i, const cJSON *j) {
  slot_t *s = &g_slots[i];
  const char *id = jstr(j, "id");
  const char *token = jstr(j, "token");
  char stored[65] = "", given[65];
  int revoked = 0;

  int found = valid_ident(id, 63) ? db_agent_get_token(id, stored, &revoked) : 0;
  sha256_hex(token, strlen(token), given);
  /* Comparaison en temps constant du SHA-256 du jeton. */
  if (found != 1 || revoked || !ct_streq(stored, given)) {
    cJSON *r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "error", revoked ? "poste révoqué" : "authentification refusée");
    conn_send_json(&s->c, MSG_HELLO_FAIL, r);
    cJSON_Delete(r);
    log_warn("authentification agent refusée (id='%.63s', ip=%s)", id, s->ip);
    db_audit("inconnu", "agent_auth_refusee", valid_ident(id, 63) ? id : "?", s->ip);
    return -1;
  }

  /* Une ancienne connexion du même poste est remplacée. */
  int old = find_slot_by_agent(id);
  if (old >= 0) close_slot(old, "remplacée par une nouvelle connexion");

  s->st = SL_READY;
  str_copy(s->agent, sizeof s->agent, id);

  registry_lock();
  agent_entry_t *e = registry_add(id);
  if (e) {
    e->online = 1;
    e->slot = i;
    e->revoked = 0;
    e->connected_at = e->last_seen = time(NULL);
    str_copy(e->hostname, sizeof e->hostname, jstr(j, "hostname"));
    str_copy(e->os, sizeof e->os, jstr(j, "os"));
    str_copy(e->ip, sizeof e->ip, s->ip); /* IP observée par le serveur */
    registry_touch();
  }
  registry_unlock();
  db_agent_seen(id, jstr(j, "hostname"), jstr(j, "os"), s->ip);
  db_audit(id, "agent_connexion", id, s->ip);

  cJSON *r = cJSON_CreateObject();
  cJSON_AddNumberToObject(r, "heartbeat", g_cfg->heartbeat_interval);
  conn_send_json(&s->c, MSG_HELLO_OK, r);
  cJSON_Delete(r);
  log_info("agent %s connecté depuis %s (%s)", id, s->ip, jstr(j, "hostname"));
  return 0;
}

static void handle_heartbeat(slot_t *s, const cJSON *j) {
  registry_lock();
  agent_entry_t *e = registry_find(s->agent);
  if (e) {
    e->last_seen = time(NULL);
    e->cpu = jnum(j, "cpu");
    e->mem_used_pct = jnum(j, "mem_used_pct");
    e->disk_free_pct = jnum(j, "disk_free_pct");
    e->uptime = (long)jnum(j, "uptime");
    str_copy(e->user, sizeof e->user, jstr(j, "user"));
    registry_touch();
  }
  registry_unlock();
}

static void touch_alive(slot_t *s) {
  registry_lock();
  agent_entry_t *e = registry_find(s->agent);
  if (e) e->last_seen = time(NULL);
  registry_unlock();
}

static void handle_diag(slot_t *s, const cJSON *j) {
  long req = (long)jnum(j, "req");
  const cJSON *data = cJSON_GetObjectItem(j, "data");
  if (!cJSON_IsObject(data)) return;
  char *txt = cJSON_PrintUnformatted(data);
  if (!txt) return;

  int attached_to_session = 0;
  registry_lock();
  agent_entry_t *e = registry_find(s->agent);
  if (e) {
    free(e->last_diag);
    e->last_diag = strdup(txt);
    e->last_diag_at = time(NULL);
    attached_to_session = e->sess != SESS_NONE && e->sess_iid == req;
    registry_touch();
  }
  registry_unlock();

  /* Diagnostic demandé seul : l'intervention est clôturée. Joint à une session : simple ajout. */
  if (req > 0) db_interv_set_diag(req, s->agent, txt, !attached_to_session);

  cJSON *ev = cJSON_CreateObject();
  cJSON_AddStringToObject(ev, "t", "diag");
  cJSON_AddStringToObject(ev, "agent", s->agent);
  cJSON_AddNumberToObject(ev, "intervention", (double)req);
  cJSON_AddItemToObject(ev, "data", cJSON_Duplicate(data, 1));
  bus_to_web_json(0, ev);
  cJSON_Delete(ev);
  free(txt);
}

static int on_message(conn_t *c, const msg_t *m, void *ud) {
  (void)c;
  int i = (int)(intptr_t)ud;
  slot_t *s = &g_slots[i];

  if (m->type == MSG_FRAME) {
    if (s->st == SL_READY && m->len > 2 && m->data[0] == 0xFF && m->data[1] == 0xD8)
      rs_on_frame(s->agent, m->data, m->len);
    return 0;
  }

  cJSON *j = cJSON_ParseWithLength((const char *)m->data, m->len);
  if (!j) {
    if (m->len > 0)
      log_warn("agent %s : JSON invalide dans %s : %.120s", s->agent[0] ? s->agent : s->ip,
               msg_type_name(m->type), (const char *)m->data);
    j = cJSON_CreateObject(); /* charge vide tolérée */
  }

  int rc = 0;
  if (s->st == SL_HELLO) {
    rc = m->type == MSG_HELLO ? handle_hello(i, j) : -1;
  } else {
    if (m->type != MSG_HEARTBEAT) touch_alive(s); /* tout message prouve que l'agent est vivant */
    switch (m->type) {
      case MSG_HEARTBEAT: handle_heartbeat(s, j); break;
      case MSG_DIAG_RESPONSE: handle_diag(s, j); break;
      case MSG_REMOTE_ACCEPT: rs_on_accept(s->agent, j); break;
      case MSG_REMOTE_REFUSE: rs_on_refuse(s->agent, j); break;
      case MSG_REMOTE_END: rs_on_end(s->agent, j); break;
      case MSG_CONTROL_CHANGED: rs_on_control(s->agent, j); break;
      case MSG_BYE: rc = -1; break;
      default: log_warn("agent %s : message inattendu %s", s->agent, msg_type_name(m->type));
    }
  }
  cJSON_Delete(j);
  return rc;
}

/* ------------------------------------------------------------------ */
/* Messages en provenance du thread web                                */
/* ------------------------------------------------------------------ */

static void dispatch_bus(void) {
  bus_agent_drain_wake();
  bus_msg_t *list = bus_take_agent_msgs();
  for (bus_msg_t *m = list; m; m = m->next) {
    int i = find_slot_by_agent(m->agent);
    if (i < 0) continue; /* agent parti entre-temps */
    if (m->type == BUS_KICK_AGENT) {
      close_slot(i, "révoqué par un administrateur");
      continue;
    }
    if (conn_send(&g_slots[i].c, m->type, m->data, (uint32_t)m->len) != 0) {
      if (g_slots[i].c.fd >= 0 && conn_pending(&g_slots[i].c) > 0)
        log_warn("agent %s : tampon plein, message %s abandonné", m->agent, msg_type_name(m->type));
      else close_slot(i, "erreur d'écriture");
    }
  }
  bus_free(list);
}

static void check_timeouts(void) {
  time_t now = time(NULL);
  for (int i = 0; i < MAX_SLOTS; i++) {
    slot_t *s = &g_slots[i];
    if (s->st == SL_HANDSHAKE || s->st == SL_HELLO) {
      if (now - s->opened > HELLO_TIMEOUT) close_slot(i, "délai d'authentification dépassé");
    } else if (s->st == SL_READY) {
      time_t last = 0;
      registry_lock();
      agent_entry_t *e = registry_find(s->agent);
      if (e) last = e->last_seen;
      registry_unlock();
      if (now - last > g_cfg->heartbeat_timeout) close_slot(i, "aucun heartbeat reçu (délai dépassé)");
    }
  }
  rs_check_timeouts();
}

void *gateway_thread(void *stop_flag) {
  volatile sig_atomic_t *stop = stop_flag;
  struct pollfd *pfd = calloc(MAX_SLOTS + 3, sizeof *pfd);
  int *map = calloc(MAX_SLOTS + 3, sizeof *map);
  time_t last_check = 0;

  while (!*stop) {
    int n = 0;
    pfd[n].fd = g_listen_fd, pfd[n].events = POLLIN, map[n++] = -1;
    pfd[n].fd = bus_agent_wakefd(), pfd[n].events = POLLIN, map[n++] = -2;
    if (g_disc_fd >= 0) pfd[n].fd = g_disc_fd, pfd[n].events = POLLIN, map[n++] = -3;
    for (int i = 0; i < MAX_SLOTS; i++) {
      slot_t *s = &g_slots[i];
      if (s->st == SL_FREE) continue;
      short ev = POLLIN;
      if ((s->st == SL_HANDSHAKE && s->want_write) || conn_pending(&s->c) > 0) ev |= POLLOUT;
      pfd[n].fd = s->c.fd, pfd[n].events = ev, pfd[n].revents = 0, map[n++] = i;
    }

    int rc = poll(pfd, (nfds_t)n, 500);
    if (rc < 0 && errno != EINTR) {
      log_error("poll: %s", strerror(errno));
      break;
    }

    for (int k = 0; rc > 0 && k < n; k++) {
      if (!pfd[k].revents) continue;
      if (map[k] == -1) {
        accept_new();
        continue;
      }
      if (map[k] == -2) {
        dispatch_bus();
        continue;
      }
      if (map[k] == -3) {
        discovery_respond(g_disc_fd, g_cfg->agent_port);
        continue;
      }
      int i = map[k];
      slot_t *s = &g_slots[i];
      if (s->st == SL_FREE || s->c.fd != pfd[k].fd) continue; /* fermé pendant ce tour */

      if (s->st == SL_HANDSHAKE) {
        if (do_handshake(i) != 0) close_slot(i, "TLS");
        if (s->st != SL_HELLO) continue;
      }
      if (pfd[k].revents & (POLLIN | POLLHUP | POLLERR)) {
        if (conn_process(&s->c, on_message, (void *)(intptr_t)i) != 0) {
          close_slot(i, "connexion fermée");
          continue;
        }
      }
      if (s->st != SL_FREE && (pfd[k].revents & POLLOUT) && conn_flush(&s->c) != 0)
        close_slot(i, "erreur d'écriture");
    }

    time_t now = time(NULL);
    if (now != last_check) {
      last_check = now;
      check_timeouts();
    }
  }

  /* Arrêt propre : sessions clôturées « arret_serveur », agents prévenus. */
  rs_shutdown();
  dispatch_bus();
  for (int i = 0; i < MAX_SLOTS; i++) {
    if (g_slots[i].st == SL_READY) {
      conn_send(&g_slots[i].c, MSG_BYE, NULL, 0);
      conn_flush(&g_slots[i].c);
    }
    close_slot(i, "arrêt du serveur");
  }
  close(g_listen_fd);
  discovery_close(g_disc_fd);
  SSL_CTX_free(g_ctx);
  free(pfd);
  free(map);
  return NULL;
}
