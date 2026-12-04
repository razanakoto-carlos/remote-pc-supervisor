#include "auth.h"

#include <stdio.h>
#include <string.h>

#include "db.h"
#include "kvconf.h"
#include "log.h"
#include "security.h"

#define MAX_SESSIONS 256
#define SESSION_MAX_AGE (12 * 3600) /* durée de vie absolue */

static auth_session_t g_sessions[MAX_SESSIONS];
static int g_idle = 1800, g_max_fail = 5, g_lockout = 300;
static char g_dummy_hash[PWD_HASH_MAX];

void auth_init(int idle_timeout_s, int max_failures, int lockout_s) {
  g_idle = idle_timeout_s;
  g_max_fail = max_failures;
  g_lockout = lockout_s;
  memset(g_sessions, 0, sizeof g_sessions);
  /* Hash factice : un identifiant inconnu coûte autant qu'un vrai (pas d'énumération). */
  password_hash("leurre-temps-constant", g_dummy_hash, sizeof g_dummy_hash);
}

int role_from_str(const char *s) {
  if (!s) return ROLE_NONE;
  if (!strcmp(s, "observateur")) return ROLE_OBSERVATEUR;
  if (!strcmp(s, "technicien")) return ROLE_TECHNICIEN;
  if (!strcmp(s, "admin")) return ROLE_ADMIN;
  return ROLE_NONE;
}

const char *role_to_str(int role) {
  switch (role) {
    case ROLE_OBSERVATEUR: return "observateur";
    case ROLE_TECHNICIEN: return "technicien";
    case ROLE_ADMIN: return "admin";
    default: return "aucun";
  }
}

int auth_check_credentials(const char *login, const char *password, const char *ip, char *err,
                           size_t errlen) {
  db_admin_t a;
  int found = valid_ident(login, 63) ? db_admin_get(login, &a) : 0;
  time_t now = time(NULL);

  if (found != 1) {
    password_verify(password, g_dummy_hash);
    snprintf(err, errlen, "identifiants invalides");
    db_audit(valid_ident(login, 63) ? login : "?", "connexion_refusee", "web", ip);
    return ROLE_NONE;
  }
  if (a.locked_until > now) {
    snprintf(err, errlen, "compte temporairement verrouillé (%ld s)", a.locked_until - now);
    db_audit(login, "connexion_verrouillee", "web", ip);
    return ROLE_NONE;
  }
  if (!password_verify(password, a.pwd_hash)) {
    db_admin_login_result(login, 0, g_max_fail, g_lockout);
    snprintf(err, errlen, "identifiants invalides");
    db_audit(login, "connexion_refusee", "web", ip);
    return ROLE_NONE;
  }
  if (!a.active) {
    snprintf(err, errlen, "compte désactivé");
    db_audit(login, "connexion_compte_desactive", "web", ip);
    return ROLE_NONE;
  }
  db_admin_login_result(login, 1, g_max_fail, g_lockout);
  db_audit(login, "connexion", "web", ip);
  return role_from_str(a.role);
}

auth_session_t *auth_session_create(const char *login, int role) {
  auth_sessions_gc();
  auth_session_t *slot = NULL;
  for (int i = 0; i < MAX_SESSIONS && !slot; i++)
    if (g_sessions[i].token[0] == '\0') slot = &g_sessions[i];
  if (!slot) {
    /* Plein : on évince la session la plus ancienne. */
    slot = &g_sessions[0];
    for (int i = 1; i < MAX_SESSIONS; i++)
      if (g_sessions[i].last_activity < slot->last_activity) slot = &g_sessions[i];
  }
  memset(slot, 0, sizeof *slot);
  if (random_hex(slot->token, 32) != 0) return NULL;
  str_copy(slot->login, sizeof slot->login, login);
  slot->role = role;
  slot->created = slot->last_activity = time(NULL);
  return slot;
}

static auth_session_t *lookup(const char *token, int touch) {
  if (!token || strlen(token) != 64) return NULL;
  time_t now = time(NULL);
  for (int i = 0; i < MAX_SESSIONS; i++) {
    auth_session_t *s = &g_sessions[i];
    if (s->token[0] && ct_streq(s->token, token)) {
      if (now - s->last_activity > g_idle || now - s->created > SESSION_MAX_AGE) {
        memset(s, 0, sizeof *s);
        return NULL;
      }
      if (touch) s->last_activity = now;
      return s;
    }
  }
  return NULL;
}

auth_session_t *auth_session_get(const char *token) { return lookup(token, 1); }
auth_session_t *auth_session_peek(const char *token) { return lookup(token, 0); }

void auth_session_destroy(const char *token) {
  for (int i = 0; i < MAX_SESSIONS; i++)
    if (g_sessions[i].token[0] && !strcmp(g_sessions[i].token, token)) memset(&g_sessions[i], 0, sizeof g_sessions[i]);
}

void auth_session_destroy_login(const char *login) {
  for (int i = 0; i < MAX_SESSIONS; i++)
    if (g_sessions[i].token[0] && !strcmp(g_sessions[i].login, login)) memset(&g_sessions[i], 0, sizeof g_sessions[i]);
}

void auth_sessions_gc(void) {
  time_t now = time(NULL);
  for (int i = 0; i < MAX_SESSIONS; i++) {
    auth_session_t *s = &g_sessions[i];
    if (s->token[0] && (now - s->last_activity > g_idle || now - s->created > SESSION_MAX_AGE))
      memset(s, 0, sizeof *s);
  }
}
