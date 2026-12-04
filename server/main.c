/*
 * Serveur central de supervision.
 *
 *   thread principal : interface web (Mongoose : HTTPS + WebSocket)
 *   thread passerelle : connexions TCP/TLS des agents (poll)
 *
 * Usage :
 *   server [-c fichier.conf] [-v]                    lance le serveur
 *   server [-c ...] --add-admin LOGIN ROLE           crée un compte (mot de passe demandé)
 *   server [-c ...] --add-agent ID                   enrôle un poste (affiche son jeton)
 *   server [-c ...] --revoke-agent ID                révoque un poste
 *   server [-c ...] --list-agents                    liste les postes enregistrés
 */
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

#include "agent_gateway.h"
#include "auth.h"
#include "bus.h"
#include "config.h"
#include "db.h"
#include "log.h"
#include "net_tls.h"
#include "registry.h"
#include "remote_session.h"
#include "security.h"
#include "web.h"

static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig) {
  (void)sig;
  g_stop = 1;
}

static void usage(const char *prog) {
  fprintf(stderr,
          "Usage :\n"
          "  %s [-c config] [-v]                 démarre le serveur\n"
          "  %s [-c config] --add-admin LOGIN ROLE  (ROLE = observateur|technicien|admin)\n"
          "  %s [-c config] --add-agent ID\n"
          "  %s [-c config] --revoke-agent ID\n"
          "  %s [-c config] --list-agents\n"
          "Le mot de passe de --add-admin est lu sur le terminal, ou dans SUP_ADMIN_PASSWORD.\n",
          prog, prog, prog, prog, prog);
}

/* Lecture d'un mot de passe sans écho. */
static int read_password(const char *prompt, char *buf, size_t n) {
  struct termios old, noecho;
  int tty = isatty(STDIN_FILENO);
  fprintf(stderr, "%s", prompt);
  if (tty) {
    tcgetattr(STDIN_FILENO, &old);
    noecho = old;
    noecho.c_lflag &= ~(tcflag_t)ECHO;
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &noecho);
  }
  char *r = fgets(buf, (int)n, stdin);
  if (tty) {
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &old);
    fprintf(stderr, "\n");
  }
  if (!r) return -1;
  buf[strcspn(buf, "\r\n")] = '\0';
  return 0;
}

static int cmd_add_admin(const char *login, const char *role) {
  char pwd[257], pwd2[257], hash[PWD_HASH_MAX];
  if (!valid_ident(login, 63) || role_from_str(role) == ROLE_NONE) {
    fprintf(stderr, "login invalide ou rôle inconnu (observateur|technicien|admin)\n");
    return 1;
  }
  const char *env = getenv("SUP_ADMIN_PASSWORD");
  if (env) {
    snprintf(pwd, sizeof pwd, "%s", env);
  } else {
    if (read_password("Mot de passe : ", pwd, sizeof pwd) || read_password("Confirmation : ", pwd2, sizeof pwd2))
      return 1;
    if (strcmp(pwd, pwd2) != 0) {
      fprintf(stderr, "les mots de passe diffèrent\n");
      return 1;
    }
  }
  if (strlen(pwd) < 10) {
    fprintf(stderr, "mot de passe trop court (10 caractères minimum)\n");
    return 1;
  }
  if (password_hash(pwd, hash, sizeof hash) != 0) return 1;
  int rc = db_admin_create(login, hash, role);
  if (rc == -2) fprintf(stderr, "le compte '%s' existe déjà\n", login);
  else if (rc == 0) {
    db_audit("console", "compte_cree", login, role);
    printf("Compte '%s' (%s) créé.\n", login, role);
  }
  return rc == 0 ? 0 : 1;
}

static int cmd_add_agent(const char *id, const server_config_t *cfg) {
  char token[65], hash[65];
  if (!valid_ident(id, 63)) {
    fprintf(stderr, "identifiant invalide (lettres, chiffres, . _ -)\n");
    return 1;
  }
  if (random_hex(token, 32) != 0) return 1;
  sha256_hex(token, strlen(token), hash);
  int rc = db_agent_create(id, hash);
  if (rc == -2) {
    fprintf(stderr, "le poste '%s' existe déjà\n", id);
    return 1;
  }
  if (rc != 0) return 1;
  db_audit("console", "poste_ajoute", id, NULL);
  printf("Poste '%s' enregistré. Jeton (affiché une seule fois) :\n\n  %s\n\n", id, token);
  printf("Configuration de l'agent (agent.conf) :\n"
         "  agent_id = %s\n  token = %s\n  server_port = %d\n",
         id, token, cfg->agent_port);
  return 0;
}

int main(int argc, char **argv) {
  const char *conf = "config/server.conf";
  const char *cmd = NULL, *arg1 = NULL, *arg2 = NULL;

  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-c") && i + 1 < argc) conf = argv[++i];
    else if (!strcmp(argv[i], "-v")) log_set_level(LOG_LVL_DEBUG);
    else if (!strcmp(argv[i], "--add-admin") && i + 2 < argc) cmd = argv[i], arg1 = argv[i + 1], arg2 = argv[i + 2], i += 2;
    else if ((!strcmp(argv[i], "--add-agent") || !strcmp(argv[i], "--revoke-agent")) && i + 1 < argc)
      cmd = argv[i], arg1 = argv[++i];
    else if (!strcmp(argv[i], "--list-agents")) cmd = argv[i];
    else {
      usage(argv[0]);
      return 2;
    }
  }

  log_set_prefix("server");
  server_config_t cfg;
  if (server_config_load(conf, &cfg) != 0) {
    log_error("configuration illisible : %s", conf);
    return 1;
  }
  /* Crée le dossier de la base s'il n'existe pas (ex. data/). */
  char dbdir[256];
  snprintf(dbdir, sizeof dbdir, "%s", cfg.db_path);
  char *slash = strrchr(dbdir, '/');
  if (slash && slash != dbdir) {
    *slash = '\0';
    mkdir(dbdir, 0700);
  }
  if (db_open(cfg.db_path, cfg.schema_path) != 0) return 1;

  /* ---- Commandes d'administration en ligne de commande ---- */
  if (cmd) {
    int rc = 0;
    if (!strcmp(cmd, "--add-admin")) rc = cmd_add_admin(arg1, arg2);
    else if (!strcmp(cmd, "--add-agent")) rc = cmd_add_agent(arg1, &cfg);
    else if (!strcmp(cmd, "--revoke-agent")) {
      rc = db_agent_revoke(arg1) == 0 ? 0 : 1;
      if (!rc) db_audit("console", "poste_revoque", arg1, NULL);
      printf(rc ? "poste inconnu\n" : "poste révoqué\n");
    } else if (!strcmp(cmd, "--list-agents")) {
      cJSON *l = db_agent_list();
      char *s = cJSON_Print(l);
      printf("%s\n", s);
      free(s);
      cJSON_Delete(l);
    }
    db_close();
    return rc;
  }

  /* ---- Démarrage du service ---- */
  struct sigaction sa = {0};
  sa.sa_handler = on_signal;
  sigaction(SIGINT, &sa, NULL);
  sigaction(SIGTERM, &sa, NULL);
  signal(SIGPIPE, SIG_IGN);

  tls_global_init();
  if (bus_init() != 0) return 1;
  registry_init();
  registry_load_from_db();
  rs_init(cfg.consent_timeout);
  auth_init(cfg.web_session_idle, cfg.max_login_failures, cfg.lockout_seconds);

  /* Interventions restées ouvertes lors d'un arrêt brutal précédent. */
  db_interv_close_all_open("arret_serveur");

  if (db_admin_count() == 0)
    log_warn("aucun compte administrateur : créez-en un avec %s --add-admin LOGIN admin", argv[0]);

  if (gateway_init(&cfg) != 0 || web_init(&cfg) != 0) return 1;
  db_audit("systeme", "demarrage_serveur", NULL, NULL);

  pthread_t gw;
  if (pthread_create(&gw, NULL, gateway_thread, (void *)&g_stop) != 0) return 1;

  web_run(&g_stop);

  log_info("arrêt en cours...");
  pthread_join(gw, NULL);
  web_shutdown();
  db_audit("systeme", "arret_serveur", NULL, NULL);
  db_close();
  log_info("serveur arrêté");
  return 0;
}
