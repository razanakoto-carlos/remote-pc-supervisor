/*
 * auth.h - Authentification des administrateurs et sessions web.
 *
 * Les sessions ne sont manipulées que par le thread web (pas de verrou).
 */
#ifndef SRV_AUTH_H
#define SRV_AUTH_H

#include <time.h>

enum { ROLE_NONE = 0, ROLE_OBSERVATEUR = 1, ROLE_TECHNICIEN = 2, ROLE_ADMIN = 3 };

typedef struct {
  char token[65]; /* 256 bits aléatoires en hexadécimal */
  char login[64];
  int role;
  time_t created, last_activity;
} auth_session_t;

void auth_init(int idle_timeout_s, int max_failures, int lockout_s);

int role_from_str(const char *s);
const char *role_to_str(int role);

/* Vérifie identifiant/mot de passe (avec verrouillage). Retourne le rôle ou ROLE_NONE. */
int auth_check_credentials(const char *login, const char *password, const char *ip, char *err,
                           size_t errlen);

auth_session_t *auth_session_create(const char *login, int role);
auth_session_t *auth_session_get(const char *token); /* NULL si absente/expirée ; prolonge */
auth_session_t *auth_session_peek(const char *token); /* vérifie sans prolonger */
void auth_session_destroy(const char *token);
void auth_session_destroy_login(const char *login); /* compte désactivé */
void auth_sessions_gc(void);

#endif
