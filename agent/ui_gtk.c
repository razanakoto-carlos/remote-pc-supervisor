/*
 * ui_gtk.c - Fenêtres de consentement GTK 3.
 *
 *  - Demande : « L'administrateur X demande à voir votre écran »
 *              [Refuser] [Voir seulement] [Voir et contrôler] + compte à rebours
 *  - Bandeau : toujours au premier plan pendant la session, case
 *              « Autoriser le contrôle » et bouton « Arrêter la session ».
 *
 * Les appels venant du thread réseau passent par g_idle_add() : tout le
 * code GTK s'exécute dans le thread principal.
 */
#ifdef HAVE_GTK

#include <gtk/gtk.h>
#include <stdlib.h>
#include <string.h>

#include "kvconf.h"
#include "remote.h"
#include "ui.h"

enum { RESP_REFUSE = 100, RESP_VIEW = 101, RESP_CONTROL = 102 };

static GtkWidget *g_dialog, *g_countdown;
static guint g_timer;
static int g_remaining;

static GtkWidget *g_banner, *g_banner_check, *g_banner_label;
static gboolean g_updating; /* évite de renvoyer un changement qu'on vient d'appliquer */

typedef struct {
  char admin[64];
  char text[256];
  int value;
} ui_msg_t;

static ui_msg_t *msg_new(const char *admin, const char *text, int value) {
  ui_msg_t *m = g_new0(ui_msg_t, 1);
  str_copy(m->admin, sizeof m->admin, admin);
  str_copy(m->text, sizeof m->text, text);
  m->value = value;
  return m;
}

/* ---------------- Fenêtre de demande ---------------- */

static void close_dialog(void) {
  if (g_timer) g_source_remove(g_timer);
  g_timer = 0;
  if (g_dialog) gtk_widget_destroy(g_dialog);
  g_dialog = NULL;
}

static gboolean on_tick(gpointer data) {
  (void)data;
  if (--g_remaining <= 0) {
    g_timer = 0;
    remote_user_decision(0);
    close_dialog();
    return G_SOURCE_REMOVE;
  }
  char txt[64];
  g_snprintf(txt, sizeof txt, "Refus automatique dans %d s", g_remaining);
  gtk_label_set_text(GTK_LABEL(g_countdown), txt);
  return G_SOURCE_CONTINUE;
}

static void on_response(GtkDialog *d, gint resp, gpointer data) {
  (void)d, (void)data;
  remote_user_decision(resp == RESP_CONTROL ? 2 : resp == RESP_VIEW ? 1 : 0);
  close_dialog();
}

static gboolean idle_request(gpointer p) {
  ui_msg_t *m = p;
  close_dialog();
  g_dialog = gtk_dialog_new_with_buttons("Demande d'assistance à distance", NULL, 0, "_Refuser", RESP_REFUSE,
                                         "_Voir seulement", RESP_VIEW, "Voir et _contrôler", RESP_CONTROL, NULL);
  gtk_window_set_keep_above(GTK_WINDOW(g_dialog), TRUE);
  gtk_window_set_position(GTK_WINDOW(g_dialog), GTK_WIN_POS_CENTER);
  gtk_window_set_urgency_hint(GTK_WINDOW(g_dialog), TRUE);
  gtk_dialog_set_default_response(GTK_DIALOG(g_dialog), RESP_REFUSE);

  GtkWidget *box = gtk_dialog_get_content_area(GTK_DIALOG(g_dialog));
  gtk_container_set_border_width(GTK_CONTAINER(box), 16);
  gtk_box_set_spacing(GTK_BOX(box), 10);

  char *markup = g_markup_printf_escaped(
      "<big><b>L'administrateur « %s » demande à voir votre écran.</b></big>\n\n"
      "Motif : %s\n\n"
      "« Voir seulement » : l'administrateur voit votre écran.\n"
      "« Voir et contrôler » : il peut aussi utiliser votre souris et votre clavier.\n"
      "Vous pourrez arrêter la session à tout moment.",
      m->admin, m->text);
  GtkWidget *label = gtk_label_new(NULL);
  gtk_label_set_markup(GTK_LABEL(label), markup);
  gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
  g_free(markup);
  gtk_box_pack_start(GTK_BOX(box), label, FALSE, FALSE, 0);

  g_remaining = m->value > 0 ? m->value : 60;
  char txt[64];
  g_snprintf(txt, sizeof txt, "Refus automatique dans %d s", g_remaining);
  g_countdown = gtk_label_new(txt);
  gtk_box_pack_start(GTK_BOX(box), g_countdown, FALSE, FALSE, 0);
  g_timer = g_timeout_add_seconds(1, on_tick, NULL);

  g_signal_connect(g_dialog, "response", G_CALLBACK(on_response), NULL);
  gtk_widget_show_all(g_dialog);
  gtk_window_present(GTK_WINDOW(g_dialog));
  g_free(m);
  return G_SOURCE_REMOVE;
}

static gboolean idle_cancel(gpointer p) {
  (void)p;
  close_dialog();
  return G_SOURCE_REMOVE;
}

/* ---------------- Bandeau de session ---------------- */

static void on_stop_clicked(GtkButton *b, gpointer data) {
  (void)b, (void)data;
  remote_user_stop();
}

static gboolean on_banner_delete(GtkWidget *w, GdkEvent *e, gpointer data) {
  (void)w, (void)e, (void)data;
  remote_user_stop(); /* fermer la fenêtre = arrêter la session */
  return TRUE;
}

static void on_control_toggled(GtkToggleButton *t, gpointer data) {
  (void)data;
  if (!g_updating) remote_user_set_control(gtk_toggle_button_get_active(t));
}

static void close_banner(void) {
  if (g_banner) gtk_widget_destroy(g_banner);
  g_banner = g_banner_check = g_banner_label = NULL;
}

static void load_css(void) {
  static const char css[] =
      ".sup-banner { background: #7f1d1d; color: white; }"
      ".sup-banner label { color: white; }"
      ".sup-banner button.sup-stop { background-image: none; background-color: white; border-color: white;"
      "  padding: 6px 14px; }"
      ".sup-banner button.sup-stop label { color: #7f1d1d; font-weight: bold; }";
  GtkCssProvider *p = gtk_css_provider_new();
  gtk_css_provider_load_from_data(p, css, -1, NULL);
  gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(p),
                                            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_object_unref(p);
}

static gboolean idle_started(gpointer p) {
  ui_msg_t *m = p;
  close_dialog();
  close_banner();

  g_banner = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  gtk_window_set_title(GTK_WINDOW(g_banner), "Assistance à distance en cours");
  gtk_window_set_keep_above(GTK_WINDOW(g_banner), TRUE);
  gtk_window_stick(GTK_WINDOW(g_banner)); /* visible sur tous les bureaux */
  gtk_window_set_gravity(GTK_WINDOW(g_banner), GDK_GRAVITY_NORTH);
  gtk_window_set_resizable(GTK_WINDOW(g_banner), FALSE);
  gtk_style_context_add_class(gtk_widget_get_style_context(g_banner), "sup-banner");
  g_signal_connect(g_banner, "delete-event", G_CALLBACK(on_banner_delete), NULL);

  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
  gtk_container_set_border_width(GTK_CONTAINER(row), 10);
  gtk_container_add(GTK_CONTAINER(g_banner), row);

  char *markup = g_markup_printf_escaped("<b>● Écran partagé avec « %s »</b>", m->admin);
  g_banner_label = gtk_label_new(NULL);
  gtk_label_set_markup(GTK_LABEL(g_banner_label), markup);
  g_free(markup);
  gtk_box_pack_start(GTK_BOX(row), g_banner_label, FALSE, FALSE, 0);

  g_banner_check = gtk_check_button_new_with_label("Autoriser le contrôle souris/clavier");
  g_updating = TRUE;
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(g_banner_check), m->value);
  g_updating = FALSE;
  g_signal_connect(g_banner_check, "toggled", G_CALLBACK(on_control_toggled), NULL);
  gtk_box_pack_start(GTK_BOX(row), g_banner_check, FALSE, FALSE, 0);

  GtkWidget *stop = gtk_button_new_with_label("Arrêter la session");
  gtk_style_context_add_class(gtk_widget_get_style_context(stop), "sup-stop");
  g_signal_connect(stop, "clicked", G_CALLBACK(on_stop_clicked), NULL);
  gtk_box_pack_end(GTK_BOX(row), stop, FALSE, FALSE, 0);

  gtk_widget_show_all(g_banner);
  gtk_window_move(GTK_WINDOW(g_banner), 0, 0);
  g_free(m);
  return G_SOURCE_REMOVE;
}

static gboolean idle_control(gpointer p) {
  ui_msg_t *m = p;
  if (g_banner_check) {
    g_updating = TRUE;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(g_banner_check), m->value);
    g_updating = FALSE;
  }
  g_free(m);
  return G_SOURCE_REMOVE;
}

static gboolean idle_ended(gpointer p) {
  ui_msg_t *m = p;
  int had_session = g_banner != NULL;
  close_dialog();
  close_banner();
  if (had_session) {
    GtkWidget *info = gtk_message_dialog_new(NULL, 0, GTK_MESSAGE_INFO, GTK_BUTTONS_OK,
                                             "La session d'assistance est terminée.");
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(info), "%s", m->text);
    gtk_window_set_keep_above(GTK_WINDOW(info), TRUE);
    g_signal_connect(info, "response", G_CALLBACK(gtk_widget_destroy), NULL);
    gtk_widget_show_all(info);
  }
  g_free(m);
  return G_SOURCE_REMOVE;
}

static gboolean check_quit(gpointer p) {
  (void)p;
  if (ui_quit_flag) {
    gtk_main_quit();
    return G_SOURCE_REMOVE;
  }
  return G_SOURCE_CONTINUE;
}

/* ---------------- Interface ui_ops_t ---------------- */

static int gtk_ui_init(int *argc, char ***argv) {
  if (!gtk_init_check(argc, argv)) return -1;
  load_css();
  g_timeout_add(300, check_quit, NULL);
  return 0;
}

static void gtk_ui_run(void) { gtk_main(); }

static void gtk_ui_request(const char *admin, const char *reason, int timeout_s) {
  g_idle_add(idle_request, msg_new(admin, reason, timeout_s));
}
static void gtk_ui_request_cancel(void) { g_idle_add(idle_cancel, NULL); }
static void gtk_ui_started(const char *admin, int control) {
  g_idle_add(idle_started, msg_new(admin, "", control));
}
static void gtk_ui_control(int control) { g_idle_add(idle_control, msg_new("", "", control)); }
static void gtk_ui_ended(const char *why) { g_idle_add(idle_ended, msg_new("", why, 0)); }

const ui_ops_t ui_gtk_ops = {
    .name = "gtk",
    .init = gtk_ui_init,
    .run = gtk_ui_run,
    .request = gtk_ui_request,
    .request_cancel = gtk_ui_request_cancel,
    .session_started = gtk_ui_started,
    .session_control = gtk_ui_control,
    .session_ended = gtk_ui_ended,
};

#endif /* HAVE_GTK */
