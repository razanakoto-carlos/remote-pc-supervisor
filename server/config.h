/*
 * config.h - Configuration du serveur (fichier config/server.conf).
 */
#ifndef SRV_CONFIG_H
#define SRV_CONFIG_H

typedef struct {
  char agent_bind[64];     /* adresse d'écoute des agents */
  int agent_port;          /* port TCP/TLS des agents (5000) */
  char web_listen[128];    /* URL d'écoute HTTPS, ex. https://0.0.0.0:8443 */
  char cert[256];          /* certificat serveur (PEM) */
  char key[256];           /* clé privée serveur (PEM) */
  char db_path[256];       /* base SQLite */
  char schema_path[256];   /* db/schema.sql */
  char web_root[256];      /* fichiers statiques de l'interface */
  int heartbeat_interval;  /* s, communiqué aux agents */
  int heartbeat_timeout;   /* s sans signal => hors ligne */
  int consent_timeout;     /* s max d'attente de l'acceptation utilisateur */
  int web_session_idle;    /* s d'inactivité avant déconnexion admin */
  int max_login_failures;  /* échecs avant verrouillage */
  int lockout_seconds;     /* durée du verrouillage */
} server_config_t;

/* Charge les valeurs par défaut puis le fichier. Retourne -1 si illisible. */
int server_config_load(const char *path, server_config_t *cfg);

#endif
