#include "config.h"

#include <stdlib.h>
#include <string.h>

#include "kvconf.h"
#include "log.h"

static void on_kv(const char *k, const char *v, void *ud) {
  server_config_t *c = ud;
  if (!strcmp(k, "agent_bind")) str_copy(c->agent_bind, sizeof c->agent_bind, v);
  else if (!strcmp(k, "agent_port")) c->agent_port = atoi(v);
  else if (!strcmp(k, "web_listen")) str_copy(c->web_listen, sizeof c->web_listen, v);
  else if (!strcmp(k, "cert")) str_copy(c->cert, sizeof c->cert, v);
  else if (!strcmp(k, "key")) str_copy(c->key, sizeof c->key, v);
  else if (!strcmp(k, "db")) str_copy(c->db_path, sizeof c->db_path, v);
  else if (!strcmp(k, "schema")) str_copy(c->schema_path, sizeof c->schema_path, v);
  else if (!strcmp(k, "web_root")) str_copy(c->web_root, sizeof c->web_root, v);
  else if (!strcmp(k, "heartbeat_interval")) c->heartbeat_interval = atoi(v);
  else if (!strcmp(k, "heartbeat_timeout")) c->heartbeat_timeout = atoi(v);
  else if (!strcmp(k, "consent_timeout")) c->consent_timeout = atoi(v);
  else if (!strcmp(k, "web_session_idle")) c->web_session_idle = atoi(v);
  else if (!strcmp(k, "max_login_failures")) c->max_login_failures = atoi(v);
  else if (!strcmp(k, "lockout_seconds")) c->lockout_seconds = atoi(v);
  else log_warn("config: clé inconnue '%s'", k);
}

int server_config_load(const char *path, server_config_t *c) {
  memset(c, 0, sizeof *c);
  str_copy(c->agent_bind, sizeof c->agent_bind, "0.0.0.0");
  c->agent_port = 5000;
  str_copy(c->web_listen, sizeof c->web_listen, "https://0.0.0.0:8443");
  str_copy(c->cert, sizeof c->cert, "certs/server.crt");
  str_copy(c->key, sizeof c->key, "certs/server.key");
  str_copy(c->db_path, sizeof c->db_path, "data/supervision.db");
  str_copy(c->schema_path, sizeof c->schema_path, "db/schema.sql");
  str_copy(c->web_root, sizeof c->web_root, "web");
  c->heartbeat_interval = 5;
  c->heartbeat_timeout = 15;
  c->consent_timeout = 60;
  c->web_session_idle = 1800;
  c->max_login_failures = 5;
  c->lockout_seconds = 300;

  if (kv_parse_file(path, on_kv, c) != 0) return -1;

  if (c->heartbeat_interval < 1) c->heartbeat_interval = 5;
  if (c->heartbeat_timeout < 2 * c->heartbeat_interval) c->heartbeat_timeout = 3 * c->heartbeat_interval;
  if (c->consent_timeout < 10) c->consent_timeout = 10;
  return 0;
}
