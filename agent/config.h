/*
 * config.h - Configuration de l'agent (fichier config/agent.conf).
 */
#ifndef AG_CONFIG_H
#define AG_CONFIG_H

/* Nom toujours présent dans le certificat du serveur (scripts/gen_certs.sh). */
#define AGENT_DEFAULT_SERVER_NAME "supervision-server"

typedef struct {
  char server_host[256]; /* adresse(s) du serveur : « auto », IP, nom, ou liste séparée par des virgules */
  int server_port;       /* port agents (5000) */
  char server_name[128]; /* nom attendu dans le certificat (défaut : server_host) */
  char ca[256];          /* CA du projet (certs/ca.crt) */
  char agent_id[64];     /* identifiant attribué à l'enrôlement */
  char token[128];       /* jeton secret attribué à l'enrôlement */
  int fps;               /* images/s max pendant une session */
  int jpeg_quality;      /* 1..100 */
  char ui[16];           /* auto | gtk | tty */
} agent_config_t;

int agent_config_load(const char *path, agent_config_t *cfg);

#endif
