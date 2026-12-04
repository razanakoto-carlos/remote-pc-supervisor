#include "connection.h"

#include "compat.h"

#ifndef _WIN32
#include <arpa/inet.h>
#endif
#include <errno.h>
#include <openssl/x509v3.h>
#include <pthread.h>
#include <signal.h>
#include <string.h>
#include <time.h>

#include "conn.h"
#include "discovery.h"
#include "kvconf.h"
#include "log.h"
#include "net_tls.h"
#include "protocol.h"
#include "remote.h"
#include "sysinfo.h"

#define OUT_LIMIT (32u * 1024u * 1024u)
#define AGENT_VERSION "1.0"

static const agent_config_t *C;
static SSL_CTX *g_ctx;
static conn_t g_conn;
static int g_connected, g_authed, g_auth_failed;
static int g_hb_interval = 5;
static int g_wake[2] = {-1, -1};
static volatile sig_atomic_t g_stop;
static pthread_t g_thread;

int64_t net_now_ms(void) {
#ifdef _WIN32
  return (int64_t)GetTickCount64();
#else
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
#endif
}

void net_wake(void) { wake_signal(g_wake[1]); }

static void drain_wake(void) { wake_drain(g_wake[0]); }

int net_send(uint8_t type, const void *data, uint32_t len) {
  if (!g_connected || !g_authed) return -1;
  return conn_send(&g_conn, type, data, len);
}

int net_send_json(uint8_t type, const cJSON *j) {
  if (!g_connected || !g_authed) return -1;
  return conn_send_json(&g_conn, type, j);
}

/* Attente interruptible (arrêt ou commande UI). */
static void sleep_ms(int ms) {
  struct pollfd p = {g_wake[0], POLLIN, 0};
  int64_t end = net_now_ms() + ms;
  while (!g_stop) {
    int left = (int)(end - net_now_ms());
    if (left <= 0) break;
    if (poll(&p, 1, left) > 0) {
      drain_wake();
      remote_process_commands(); /* décisions UI sans connexion : ignorées proprement */
    }
  }
}

static void send_heartbeat(void) {
  cJSON *j = sysinfo_heartbeat();
  net_send_json(MSG_HEARTBEAT, j);
  cJSON_Delete(j);
}

static int on_message(conn_t *c, const msg_t *m, void *ud) {
  (void)c, (void)ud;
  if (m->type == MSG_FRAME_ACK) {
    remote_on_frame_ack();
    return 0;
  }
  cJSON *j = cJSON_ParseWithLength((const char *)m->data, m->len);
  if (!j) j = cJSON_CreateObject();
  int rc = 0;

  if (!g_authed) {
    if (m->type == MSG_HELLO_OK) {
      const cJSON *hb = cJSON_GetObjectItem(j, "heartbeat");
      if (cJSON_IsNumber(hb) && hb->valueint >= 1 && hb->valueint <= 300) g_hb_interval = hb->valueint;
      g_authed = 1;
      log_info("authentifié auprès du serveur (heartbeat toutes les %d s)", g_hb_interval);
    } else {
      const char *err = cJSON_GetStringValue(cJSON_GetObjectItem(j, "error"));
      log_error("connexion refusée par le serveur : %s", err ? err : "?");
      g_auth_failed = 1;
      rc = -1;
    }
    cJSON_Delete(j);
    return rc;
  }

  switch (m->type) {
    case MSG_DIAG_REQUEST: {
      cJSON *r = cJSON_CreateObject();
      cJSON_AddItemToObject(r, "req", cJSON_Duplicate(cJSON_GetObjectItem(j, "req"), 1));
      cJSON_AddItemToObject(r, "data", sysinfo_full());
      net_send_json(MSG_DIAG_RESPONSE, r);
      cJSON_Delete(r);
      log_info("diagnostic envoyé");
      break;
    }
    case MSG_REMOTE_REQUEST: remote_on_request(j); break;
    case MSG_REMOTE_END: remote_on_end(j); break;
    case MSG_INPUT: remote_on_input(j); break;
    case MSG_BYE:
      log_info("le serveur ferme la connexion");
      rc = -1;
      break;
    default: log_warn("message inattendu : %s", msg_type_name(m->type));
  }
  cJSON_Delete(j);
  return rc;
}

/* Une adresse : connexion TCP + poignée de main TLS avec vérification du certificat. */
static int try_connect(const char *host, int port, int timeout_ms) {
  int fd = tcp_connect(host, port, timeout_ms);
  if (fd < 0) {
    log_warn("serveur %s:%d injoignable", host, port);
    return -1;
  }
  set_io_timeout(fd, 10000);
  SSL *ssl = SSL_new(g_ctx);
  SSL_set_fd(ssl, fd);

  /* Le nom (ou l'IP) attendu doit figurer dans le certificat du serveur. */
  unsigned char addr[16];
  if (inet_pton(AF_INET, C->server_name, addr) == 1 || inet_pton(AF_INET6, C->server_name, addr) == 1) {
    X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(ssl), C->server_name);
  } else {
    SSL_set_tlsext_host_name(ssl, C->server_name);
    SSL_set1_host(ssl, C->server_name);
  }

  if (SSL_connect(ssl) != 1) {
    long vr = SSL_get_verify_result(ssl);
    log_error("TLS : échec de la connexion sécurisée à %s (%s ; vérification : %s)", host, tls_last_error(),
              X509_verify_cert_error_string(vr));
    SSL_free(ssl);
    sock_close(fd);
    return -1;
  }
  set_io_timeout(fd, 0);
  set_nonblocking(fd);
  conn_init(&g_conn, fd, ssl, OUT_LIMIT);
  g_connected = 1;
  g_authed = 0;
  g_auth_failed = 0;
  log_info("connecté à %s:%d (%s)", host, port, SSL_get_version(ssl));
  return 0;
}

/* server_host peut être une liste « auto, 192.168.1.20, 100.85.62.7 » :
 * chaque élément est essayé dans l'ordre ; « auto » cherche le serveur sur le
 * réseau local (diffusion UDP, voir discovery.h). */
static int connect_server(void) {
  char list[sizeof C->server_host];
  str_copy(list, sizeof list, C->server_host);
  int timeout = strchr(list, ',') ? 3000 : 5000; /* plusieurs choix : on passe plus vite au suivant */

  char *p = list;
  while (p && *p) {
    char *comma = strchr(p, ',');
    if (comma) *comma = '\0';
    char *tok = p;
    p = comma ? comma + 1 : NULL;
    while (*tok == ' ' || *tok == '\t') tok++;
    char *e = tok + strlen(tok);
    while (e > tok && (e[-1] == ' ' || e[-1] == '\t')) *--e = '\0';
    if (!*tok) continue;

    if (!strcmp(tok, "auto")) {
      discovered_t found[DISCOVERY_MAX];
      int n = discovery_find(C->server_port, 1500, found, DISCOVERY_MAX);
      if (n == 0) log_info("découverte automatique : aucun serveur trouvé sur le réseau local");
      for (int i = 0; i < n && !g_stop; i++) {
        log_info("serveur trouvé automatiquement : %s:%d", found[i].ip, found[i].port);
        if (try_connect(found[i].ip, found[i].port, timeout) == 0) return 0;
      }
      continue;
    }
    if (try_connect(tok, C->server_port, timeout) == 0) return 0;
    if (g_stop) break;
  }
  return -1;
}

static void run_session(void) {
  char host[128], os[128];
  sysinfo_identity(host, sizeof host, os, sizeof os);
  cJSON *hello = cJSON_CreateObject();
  cJSON_AddStringToObject(hello, "id", C->agent_id);
  cJSON_AddStringToObject(hello, "token", C->token);
  cJSON_AddStringToObject(hello, "hostname", host);
  cJSON_AddStringToObject(hello, "os", os);
  cJSON_AddStringToObject(hello, "version", AGENT_VERSION);
  int rc = conn_send_json(&g_conn, MSG_HELLO, hello);
  cJSON_Delete(hello);
  if (rc != 0) return;

  int64_t hello_deadline = net_now_ms() + 10000;
  int64_t next_hb = 0;

  while (!g_stop) {
    int64_t now = net_now_ms();
    int timeout = 1000;
    if (g_authed) {
      int64_t d = next_hb - now;
      if (d < timeout) timeout = d < 0 ? 0 : (int)d;
      int r = remote_next_timeout(now);
      if (r >= 0 && r < timeout) timeout = r;
    }

    struct pollfd p[2] = {{g_conn.fd, POLLIN, 0}, {g_wake[0], POLLIN, 0}};
    if (conn_pending(&g_conn) > 0) p[0].events |= POLLOUT;
    if (poll(p, 2, timeout) < 0 && sock_errno() != SOCK_EINTR) break;

    if (p[1].revents) drain_wake();
    if (p[0].revents & (POLLIN | POLLHUP | POLLERR)) {
      if (conn_process(&g_conn, on_message, NULL) != 0) {
        if (!g_auth_failed) log_warn("connexion au serveur perdue");
        break;
      }
    }
    if ((p[0].revents & POLLOUT) && conn_flush(&g_conn) != 0) break;

    now = net_now_ms();
    if (!g_authed) {
      if (now > hello_deadline) {
        log_warn("pas de réponse à l'authentification");
        break;
      }
      continue;
    }
    if (now >= next_hb) {
      send_heartbeat();
      next_hb = now + (int64_t)g_hb_interval * 1000;
    }
    remote_process_commands();
    remote_tick(now);
  }
}

static void *net_thread(void *arg) {
  (void)arg;
  int backoff = 1;
  while (!g_stop) {
    if (connect_server() != 0) {
      sleep_ms(backoff * 1000);
      backoff = backoff < 30 ? backoff * 2 : 30;
      continue;
    }
    run_session();
    int was_authed = g_authed;
    if (g_stop && g_authed) {
      /* Arrêt de l'agent : on clôt proprement la session éventuelle puis on salue. */
      remote_user_stop();
      remote_process_commands();
      conn_send(&g_conn, MSG_BYE, NULL, 0);
      conn_flush(&g_conn);
    }
    remote_on_disconnect();
    conn_close(&g_conn);
    g_connected = g_authed = 0;
    if (g_stop) break;

    if (g_auth_failed) backoff = 60; /* jeton invalide : inutile d'insister */
    else if (was_authed) backoff = 1;
    log_info("nouvelle tentative dans %d s", backoff);
    sleep_ms(backoff * 1000);
    if (!g_auth_failed) backoff = backoff < 30 ? backoff * 2 : 30;
  }
  return NULL;
}

int net_start(const agent_config_t *cfg) {
  C = cfg;
  if (wake_open(g_wake) != 0) return -1;
  g_ctx = tls_client_ctx(cfg->ca);
  if (!g_ctx) return -1;
  return pthread_create(&g_thread, NULL, net_thread, NULL) == 0 ? 0 : -1;
}

void net_stop(void) {
  g_stop = 1;
  net_wake();
  pthread_join(g_thread, NULL);
  SSL_CTX_free(g_ctx);
}
