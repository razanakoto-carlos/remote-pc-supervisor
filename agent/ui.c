#include "ui.h"

#include <string.h>

#include "log.h"

volatile sig_atomic_t ui_quit_flag = 0;

#ifdef _WIN32

/* Windows : toujours les fenêtres natives (pas de mode terminal). */
static const ui_ops_t *g_ops = &ui_win_ops;

int ui_init(const char *mode, int *argc, char ***argv) {
  if (strcmp(mode, "auto") != 0) log_info("option ui=%s ignorée sous Windows", mode);
  log_info("interface utilisateur : fenêtres Windows");
  return g_ops->init(argc, argv);
}

#else

static const ui_ops_t *g_ops = &ui_tty_ops;

int ui_init(const char *mode, int *argc, char ***argv) {
#ifdef HAVE_GTK
  if (strcmp(mode, "tty") != 0) {
    if (ui_gtk_ops.init(argc, argv) == 0) {
      g_ops = &ui_gtk_ops;
      log_info("interface utilisateur : GTK");
      return 0;
    }
    log_warn("GTK indisponible (pas d'affichage ?) : repli sur le terminal");
  }
#else
  if (!strcmp(mode, "gtk")) log_warn("agent compilé sans GTK : interface terminal");
#endif
  g_ops = &ui_tty_ops;
  log_info("interface utilisateur : terminal");
  return g_ops->init(argc, argv);
}

#endif

void ui_run(void) { g_ops->run(); }
void ui_request(const char *admin, const char *reason, int timeout_s) { g_ops->request(admin, reason, timeout_s); }
void ui_request_cancel(void) { g_ops->request_cancel(); }
void ui_session_started(const char *admin, int control) { g_ops->session_started(admin, control); }
void ui_session_control(int control) { g_ops->session_control(control); }
void ui_session_ended(const char *why) { g_ops->session_ended(why); }
