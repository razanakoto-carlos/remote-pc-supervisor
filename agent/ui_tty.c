/*
 * ui_tty.c - Consentement de l'utilisateur dans le terminal.
 */
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "kvconf.h"
#include "log.h"
#include "remote.h"
#include "ui.h"

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_pending, g_active, g_control;

static int tty_init(int *argc, char ***argv) {
  (void)argc, (void)argv;
  return 0;
}

static void tty_request(const char *admin, const char *reason, int timeout_s) {
  pthread_mutex_lock(&g_lock);
  g_pending = 1;
  printf("\n=================== DEMANDE D'ASSISTANCE ===================\n"
         "  L'administrateur « %s » demande à voir votre écran.\n"
         "  Motif : %s\n"
         "  Tapez puis Entrée :  v = voir seulement\n"
         "                       c = voir + contrôler (souris/clavier)\n"
         "                       n = refuser\n"
         "  (refus automatique dans %d s)\n"
         "=============================================================\n> ",
         admin, reason, timeout_s);
  fflush(stdout);
  pthread_mutex_unlock(&g_lock);
}

static void tty_request_cancel(void) {
  pthread_mutex_lock(&g_lock);
  if (g_pending) printf("\n[assistance] Demande expirée ou annulée.\n");
  g_pending = 0;
  fflush(stdout);
  pthread_mutex_unlock(&g_lock);
}

static void tty_session_started(const char *admin, int control) {
  pthread_mutex_lock(&g_lock);
  g_pending = 0;
  g_active = 1;
  g_control = control;
  printf("\n*** SESSION D'ASSISTANCE EN COURS avec « %s » — écran partagé, contrôle %s ***\n"
         "    s = ARRÊTER la session   |   c = %s le contrôle\n> ",
         admin, control ? "AUTORISÉ" : "non autorisé", control ? "retirer" : "accorder");
  fflush(stdout);
  pthread_mutex_unlock(&g_lock);
}

static void tty_session_control(int control) {
  pthread_mutex_lock(&g_lock);
  g_control = control;
  printf("\n[assistance] Contrôle souris/clavier : %s  (c = %s)\n> ", control ? "AUTORISÉ" : "retiré",
         control ? "retirer" : "accorder");
  fflush(stdout);
  pthread_mutex_unlock(&g_lock);
}

static void tty_session_ended(const char *why) {
  pthread_mutex_lock(&g_lock);
  if (g_active || g_pending) printf("\n[assistance] Session terminée : %s\n", why);
  g_active = g_pending = 0;
  fflush(stdout);
  pthread_mutex_unlock(&g_lock);
}

static void handle_line(const char *line) {
  char ch = line[0];
  log_debug("saisie utilisateur : '%s'", line);
  pthread_mutex_lock(&g_lock);
  int pending = g_pending, active = g_active, control = g_control;
  pthread_mutex_unlock(&g_lock);

  if (pending) {
    if (ch == 'v') remote_user_decision(1);
    else if (ch == 'c') remote_user_decision(2);
    else if (ch == 'n') remote_user_decision(0);
    else printf("Réponse attendue : v, c ou n\n> ");
  } else if (active) {
    if (ch == 's') remote_user_stop();
    else if (ch == 'c') remote_user_set_control(!control);
    else printf("s = arrêter, c = %s le contrôle\n> ", control ? "retirer" : "accorder");
  }
  fflush(stdout);
}

static void tty_run(void) {
  char buf[256];
  size_t len = 0;
  int stdin_open = 1;
  while (!ui_quit_flag) {
    struct pollfd p = {STDIN_FILENO, POLLIN, 0};
    int r = poll(&p, stdin_open ? 1 : 0, 300);
    if (r <= 0 || !(p.revents & (POLLIN | POLLHUP))) continue;
    ssize_t n = read(STDIN_FILENO, buf + len, sizeof buf - 1 - len);
    if (n <= 0) {
      log_debug("entrée standard fermée : les demandes seront refusées à l'expiration");
      stdin_open = 0; /* pas de terminal : les demandes expireront (refus) */
      continue;
    }
    len += (size_t)n;
    buf[len] = '\0';
    char *nl;
    while ((nl = strchr(buf, '\n'))) {
      *nl = '\0';
      handle_line(buf);
      size_t used = (size_t)(nl - buf) + 1;
      memmove(buf, nl + 1, len - used + 1);
      len -= used;
    }
    if (len >= sizeof buf - 1) len = 0;
  }
}

const ui_ops_t ui_tty_ops = {
    .name = "tty",
    .init = tty_init,
    .run = tty_run,
    .request = tty_request,
    .request_cancel = tty_request_cancel,
    .session_started = tty_session_started,
    .session_control = tty_session_control,
    .session_ended = tty_session_ended,
};
