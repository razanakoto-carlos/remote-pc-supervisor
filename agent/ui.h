/*
 * ui.h - Interface locale de l'utilisateur du poste.
 *
 * Deux implémentations :
 *   - GTK 3 : fenêtre de demande (Refuser / Voir / Voir + contrôler) et
 *             bandeau permanent « Session en cours » avec bouton ARRÊTER ;
 *   - terminal : mêmes choix au clavier (repli si GTK est indisponible).
 *
 * ui_run() bloque le thread principal. Les fonctions ui_request(),
 * ui_session_*() peuvent être appelées depuis le thread réseau.
 * Les décisions de l'utilisateur remontent via remote_user_*().
 */
#ifndef AG_UI_H
#define AG_UI_H

#include <signal.h>

typedef struct {
  const char *name;
  int (*init)(int *argc, char ***argv);
  void (*run)(void);
  void (*request)(const char *admin, const char *reason, int timeout_s);
  void (*request_cancel)(void);
  void (*session_started)(const char *admin, int control);
  void (*session_control)(int control);
  void (*session_ended)(const char *why);
} ui_ops_t;

#ifdef _WIN32
extern const ui_ops_t ui_win_ops; /* fenêtres Windows natives (ui_win.c) */
#else
extern const ui_ops_t ui_tty_ops;
#endif
#ifdef HAVE_GTK
extern const ui_ops_t ui_gtk_ops;
#endif

/* Positionné par le gestionnaire de signal : l'UI doit se terminer. */
extern volatile sig_atomic_t ui_quit_flag;

int ui_init(const char *mode, int *argc, char ***argv); /* "auto", "gtk", "tty" */
void ui_run(void);
void ui_request(const char *admin, const char *reason, int timeout_s);
void ui_request_cancel(void);
void ui_session_started(const char *admin, int control);
void ui_session_control(int control);
void ui_session_ended(const char *why);

#endif
