#include "remote.h"

#include <pthread.h>
#include <string.h>

#include "capture.h"
#include "connection.h"
#include "input.h"
#include "kvconf.h"
#include "log.h"
#include "protocol.h"
#include "ui.h"

#define CONSENT_TIMEOUT_DEFAULT 60
#define ACK_TIMEOUT_MS 3000

typedef enum { R_IDLE = 0, R_ASKING, R_ACTIVE } rstate_t;

/* État de session : manipulé uniquement par le thread réseau. */
static struct {
  rstate_t st;
  long sid;
  char admin[64];
  int control;
  int64_t deadline;   /* fin du délai de consentement */
  int awaiting_ack;
  int64_t ack_deadline;
  int64_t next_frame;
  int frames;
} R;

static const agent_config_t *g_cfg;
static capture_t *g_cap;

/* File de commandes venant de l'interface utilisateur. */
enum { CMD_DECISION = 1, CMD_STOP, CMD_SET_CONTROL };
static pthread_mutex_t g_cmd_lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
  int type, value;
} g_cmds[16];
static int g_ncmds;

void remote_init(const agent_config_t *cfg) {
  g_cfg = cfg;
  memset(&R, 0, sizeof R);
}

void remote_cleanup(void) {
  capture_close(g_cap);
  g_cap = NULL;
}

static void push_cmd(int type, int value) {
  pthread_mutex_lock(&g_cmd_lock);
  if (g_ncmds < 16) {
    g_cmds[g_ncmds].type = type;
    g_cmds[g_ncmds].value = value;
    g_ncmds++;
  }
  pthread_mutex_unlock(&g_cmd_lock);
  net_wake();
}

void remote_user_decision(int d) { push_cmd(CMD_DECISION, d); }
void remote_user_stop(void) { push_cmd(CMD_STOP, 0); }
void remote_user_set_control(int on) { push_cmd(CMD_SET_CONTROL, on ? 1 : 0); }

/* ------------------------------------------------------------------ */

static void send_simple(uint8_t type, const char *reason) {
  cJSON *j = cJSON_CreateObject();
  cJSON_AddNumberToObject(j, "session", (double)R.sid);
  if (reason) cJSON_AddStringToObject(j, "reason", reason);
  net_send_json(type, j);
  cJSON_Delete(j);
}

static void end_local(const char *why_for_user) {
  if (R.st == R_ACTIVE) {
    input_release_all(g_cap);
    log_info("session %ld terminée (%d images envoyées)", R.sid, R.frames);
  }
  if (R.st != R_IDLE) ui_session_ended(why_for_user);
  memset(&R, 0, sizeof R);
}

void remote_on_request(const cJSON *j) {
  const cJSON *sid = cJSON_GetObjectItem(j, "session");
  const char *admin = cJSON_GetStringValue(cJSON_GetObjectItem(j, "admin"));
  const char *reason = cJSON_GetStringValue(cJSON_GetObjectItem(j, "reason"));
  const cJSON *to = cJSON_GetObjectItem(j, "timeout");
  if (!cJSON_IsNumber(sid) || !admin) return;

  if (R.st != R_IDLE) {
    /* Une seule session à la fois. */
    cJSON *r = cJSON_CreateObject();
    cJSON_AddNumberToObject(r, "session", sid->valuedouble);
    cJSON_AddStringToObject(r, "reason", "poste_occupe");
    net_send_json(MSG_REMOTE_REFUSE, r);
    cJSON_Delete(r);
    return;
  }
  if (!g_cap) g_cap = capture_open();
  if (!g_cap) {
    cJSON *r = cJSON_CreateObject();
    cJSON_AddNumberToObject(r, "session", sid->valuedouble);
    cJSON_AddStringToObject(r, "reason", "capture_indisponible");
    net_send_json(MSG_REMOTE_REFUSE, r);
    cJSON_Delete(r);
    return;
  }

  int timeout = cJSON_IsNumber(to) && to->valueint >= 10 && to->valueint <= 600 ? to->valueint
                                                                                 : CONSENT_TIMEOUT_DEFAULT;
  R.st = R_ASKING;
  R.sid = (long)sid->valuedouble;
  str_copy(R.admin, sizeof R.admin, admin);
  R.deadline = net_now_ms() + (int64_t)timeout * 1000;
  log_info("demande d'assistance %ld de « %s » : en attente de l'utilisateur", R.sid, admin);
  ui_request(admin, reason ? reason : "", timeout);
}

void remote_on_end(const cJSON *j) {
  const cJSON *sid = cJSON_GetObjectItem(j, "session");
  if (R.st == R_IDLE || !cJSON_IsNumber(sid) || (long)sid->valuedouble != R.sid) return;
  if (R.st == R_ASKING) ui_request_cancel();
  const char *reason = cJSON_GetStringValue(cJSON_GetObjectItem(j, "reason"));
  log_info("session %ld arrêtée par le serveur (%s)", R.sid, reason ? reason : "?");
  end_local("L'administrateur a mis fin à la session.");
}

void remote_on_input(const cJSON *j) {
  /* Double vérification locale : le serveur ne peut pas forcer le contrôle. */
  const cJSON *sid = cJSON_GetObjectItem(j, "session");
  if (R.st != R_ACTIVE || !R.control || !cJSON_IsNumber(sid) || (long)sid->valuedouble != R.sid) {
    log_warn("événement d'entrée ignoré : contrôle non autorisé par l'utilisateur");
    return;
  }
  input_apply(g_cap, j);
}

void remote_on_frame_ack(void) { R.awaiting_ack = 0; }

void remote_on_disconnect(void) {
  if (R.st == R_ASKING) ui_request_cancel();
  end_local("La connexion avec le serveur a été perdue.");
}

void remote_process_commands(void) {
  pthread_mutex_lock(&g_cmd_lock);
  int n = g_ncmds;
  typeof(g_cmds[0]) cmds[16];
  memcpy(cmds, g_cmds, sizeof cmds);
  g_ncmds = 0;
  pthread_mutex_unlock(&g_cmd_lock);

  for (int i = 0; i < n; i++) {
    int type = cmds[i].type, v = cmds[i].value;
    if (type == CMD_DECISION && R.st == R_ASKING) {
      if (v == 0) {
        log_info("session %ld refusée par l'utilisateur", R.sid);
        send_simple(MSG_REMOTE_REFUSE, "refus_utilisateur");
        memset(&R, 0, sizeof R);
        continue;
      }
      int w, h;
      capture_size(g_cap, &w, &h);
      R.st = R_ACTIVE;
      R.control = v == 2 && input_available(g_cap);
      R.awaiting_ack = 0;
      R.next_frame = 0;
      capture_reset(g_cap);

      cJSON *j = cJSON_CreateObject();
      cJSON_AddNumberToObject(j, "session", (double)R.sid);
      cJSON_AddBoolToObject(j, "control", R.control);
      cJSON_AddNumberToObject(j, "width", w);
      cJSON_AddNumberToObject(j, "height", h);
      net_send_json(MSG_REMOTE_ACCEPT, j);
      cJSON_Delete(j);
      log_info("session %ld acceptée (contrôle=%d)", R.sid, R.control);
      ui_session_started(R.admin, R.control);
    } else if (type == CMD_STOP && R.st != R_IDLE) {
      if (R.st == R_ASKING) send_simple(MSG_REMOTE_REFUSE, "refus_utilisateur");
      else send_simple(MSG_REMOTE_END, "arret_utilisateur");
      log_info("session %ld arrêtée par l'utilisateur", R.sid);
      end_local("Vous avez arrêté la session.");
    } else if (type == CMD_SET_CONTROL && R.st == R_ACTIVE) {
      R.control = v && input_available(g_cap);
      if (!R.control) input_release_all(g_cap);
      cJSON *j = cJSON_CreateObject();
      cJSON_AddNumberToObject(j, "session", (double)R.sid);
      cJSON_AddBoolToObject(j, "control", R.control);
      net_send_json(MSG_CONTROL_CHANGED, j);
      cJSON_Delete(j);
      ui_session_control(R.control);
    }
  }
}

void remote_tick(int64_t now) {
  if (R.st == R_ASKING && now >= R.deadline) {
    log_info("session %ld : pas de réponse de l'utilisateur, refus automatique", R.sid);
    send_simple(MSG_REMOTE_REFUSE, "delai_depasse");
    ui_request_cancel();
    memset(&R, 0, sizeof R);
    return;
  }
  if (R.st != R_ACTIVE) return;
  if (R.awaiting_ack && now < R.ack_deadline) return; /* contrôle de flux */
  if (now < R.next_frame) return;

  R.next_frame = now + 1000 / g_cfg->fps;
  unsigned char *jpeg = NULL;
  unsigned long len = 0;
  int rc = capture_grab_jpeg(g_cap, g_cfg->jpeg_quality, &jpeg, &len);
  if (rc == 1) {
    if (net_send(MSG_FRAME, jpeg, (uint32_t)len) == 0) {
      R.awaiting_ack = 1;
      R.ack_deadline = now + ACK_TIMEOUT_MS;
      R.frames++;
    }
    capture_free_jpeg(jpeg);
  } else if (rc < 0) {
    log_warn("échec de la capture d'écran");
  }
}

int remote_next_timeout(int64_t now) {
  int64_t next = -1;
  if (R.st == R_ASKING) next = R.deadline;
  else if (R.st == R_ACTIVE) next = R.awaiting_ack ? (R.ack_deadline < R.next_frame ? R.next_frame : R.ack_deadline) : R.next_frame;
  if (next < 0) return -1;
  int64_t d = next - now;
  return d < 0 ? 0 : (int)d;
}
