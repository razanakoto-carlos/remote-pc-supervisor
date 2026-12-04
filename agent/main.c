/*
 * Agent de supervision installé sur chaque poste.
 *
 *   thread principal : interface utilisateur (GTK ou terminal)
 *   thread réseau    : connexion TLS, heartbeats, diagnostic, session
 *
 * Usage : agent [-c config/agent.conf] [--ui auto|gtk|tty] [-v]
 */
#include <locale.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "compat.h" /* en premier : winsock2.h doit précéder windows.h */

#ifdef _WIN32
#include <wchar.h>
#include <windows.h>
#endif
#ifdef HAVE_X11
#include <X11/Xlib.h>
#endif

#include "config.h"
#include "connection.h"
#include "log.h"
#include "net_tls.h"
#include "remote.h"
#include "ui.h"

#ifdef _WIN32
/* Ctrl+C, fermeture de la console, déconnexion de la session Windows. */
static BOOL WINAPI on_console_event(DWORD ev) {
  ui_quit_flag = 1;
  /* Fermeture de la fenêtre / fin de session : Windows termine le processus
   * dès le retour de cette fonction. On laisse au thread principal le temps
   * de prévenir le serveur ; la fin de main() termine le processus. */
  if (ev != CTRL_C_EVENT && ev != CTRL_BREAK_EVENT) Sleep(5000);
  return TRUE;
}

/* Les chemins relatifs (config/, certs/) partent du dossier de agent.exe :
 * l'agent fonctionne aussi lancé par un double-clic ou un raccourci. */
static void chdir_to_exe_dir(void) {
  wchar_t path[MAX_PATH];
  DWORD n = GetModuleFileNameW(NULL, path, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return;
  wchar_t *slash = wcsrchr(path, L'\\');
  if (!slash) return;
  *slash = L'\0';
  SetCurrentDirectoryW(path);
}
#else
static void on_signal(int sig) {
  (void)sig;
  ui_quit_flag = 1;
}
#endif

int main(int argc, char **argv) {
  const char *conf = "config/agent.conf";
  const char *ui_mode = NULL;

  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-c") && i + 1 < argc) conf = argv[++i];
    else if (!strcmp(argv[i], "--ui") && i + 1 < argc) ui_mode = argv[++i];
    else if (!strcmp(argv[i], "-v")) log_set_level(LOG_LVL_DEBUG);
    else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
      fprintf(stderr, "Usage : %s [-c config/agent.conf] [--ui auto|gtk|tty] [-v]\n", argv[0]);
      return 0;
    }
  }

#ifdef _WIN32
  SetConsoleOutputCP(CP_UTF8); /* accents corrects dans la console */
  SetProcessDPIAware();        /* capture en pixels réels, même avec une mise à l'échelle 125 %/150 % */
  chdir_to_exe_dir();
#endif

  log_set_prefix("agent");
  agent_config_t cfg;
  if (agent_config_load(conf, &cfg) != 0) {
    log_error("configuration invalide ou illisible : %s", conf);
    return 1;
  }
  if (!ui_mode) ui_mode = cfg.ui;

#ifdef _WIN32
  SetConsoleCtrlHandler(on_console_event, TRUE);
  if (net_global_init() != 0) {
    log_error("initialisation de Winsock impossible");
    return 1;
  }
#else
  struct sigaction sa = {0};
  sa.sa_handler = on_signal;
  sigaction(SIGINT, &sa, NULL);
  sigaction(SIGTERM, &sa, NULL);
  signal(SIGPIPE, SIG_IGN);
#endif

#ifdef HAVE_X11
  /* Xlib est utilisée par deux threads (capture + GTK) : obligatoire. */
  XInitThreads();
  /* La fenêtre de consentement doit s'afficher sur l'écran partagé (celui de
   * $DISPLAY), même si l'environnement impose GDK_BACKEND=wayland (KDE...). */
  if (getenv("DISPLAY")) setenv("GDK_BACKEND", "x11", 1);
#endif

  ui_init(ui_mode, &argc, &argv);
  /* GTK applique la locale du système (ex. fr_FR : « 14,1 ») : les nombres
   * du protocole JSON doivent toujours utiliser le point décimal. */
  setlocale(LC_NUMERIC, "C");
  tls_global_init();
  remote_init(&cfg);
  if (net_start(&cfg) != 0) {
    log_error("impossible de démarrer le module réseau (CA %s lisible ?)", cfg.ca);
    return 1;
  }
  log_info("agent « %s » démarré, serveur %s:%d", cfg.agent_id, cfg.server_host, cfg.server_port);

  ui_run(); /* jusqu'à Ctrl+C / SIGTERM */

  log_info("arrêt de l'agent...");
  net_stop();
  remote_cleanup();
  return 0;
}
