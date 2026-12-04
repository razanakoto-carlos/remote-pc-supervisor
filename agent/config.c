#include "config.h"

#include <stdlib.h>
#include <string.h>

#include "kvconf.h"
#include "log.h"

static void on_kv(const char *k, const char *v, void *ud) {
  agent_config_t *c = ud;
  if (!strcmp(k, "server_host")) str_copy(c->server_host, sizeof c->server_host, v);
  else if (!strcmp(k, "server_port")) c->server_port = atoi(v);
  else if (!strcmp(k, "server_name")) str_copy(c->server_name, sizeof c->server_name, v);
  else if (!strcmp(k, "ca")) str_copy(c->ca, sizeof c->ca, v);
  else if (!strcmp(k, "agent_id")) str_copy(c->agent_id, sizeof c->agent_id, v);
  else if (!strcmp(k, "token")) str_copy(c->token, sizeof c->token, v);
  else if (!strcmp(k, "fps")) c->fps = atoi(v);
  else if (!strcmp(k, "jpeg_quality")) c->jpeg_quality = atoi(v);
  else if (!strcmp(k, "ui")) str_copy(c->ui, sizeof c->ui, v);
  else log_warn("config: clé inconnue '%s'", k);
}

int agent_config_load(const char *path, agent_config_t *c) {
  memset(c, 0, sizeof *c);
  str_copy(c->server_host, sizeof c->server_host, "127.0.0.1");
  c->server_port = 5000;
  str_copy(c->ca, sizeof c->ca, "certs/ca.crt");
  c->fps = 8;
  c->jpeg_quality = 70;
  str_copy(c->ui, sizeof c->ui, "auto");

  if (kv_parse_file(path, on_kv, c) != 0) return -1;

  /* Nom vérifié dans le certificat du serveur. Avec une seule adresse fixe :
   * cette adresse. Avec « auto » ou une liste (l'adresse peut changer) : le nom
   * fixe que gen_certs.sh met toujours dans le certificat. */
  if (!c->server_name[0]) {
    int single = !strchr(c->server_host, ',') && strcmp(c->server_host, "auto") != 0;
    str_copy(c->server_name, sizeof c->server_name, single ? c->server_host : AGENT_DEFAULT_SERVER_NAME);
  }
  if (c->fps < 1) c->fps = 1;
  if (c->fps > 30) c->fps = 30;
  if (c->jpeg_quality < 10 || c->jpeg_quality > 95) c->jpeg_quality = 70;
  if (!c->agent_id[0] || !c->token[0]) {
    log_error("config: agent_id et token sont obligatoires (voir server --add-agent)");
    return -1;
  }
  return 0;
}
