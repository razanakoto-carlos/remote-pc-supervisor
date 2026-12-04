/*
 * db.h - Persistance SQLite : comptes, postes, interventions, audit.
 * Toutes les fonctions sont sûres entre threads (mutex interne).
 */
#ifndef SRV_DB_H
#define SRV_DB_H

#include <stddef.h>
#include <time.h>

#include "cJSON.h"

int db_open(const char *path, const char *schema_path);
void db_close(void);

/* ---- Administrateurs ---- */
typedef struct {
  char login[64];
  char pwd_hash[160];
  char role[16];
  int active;
  int failed;
  long locked_until;
} db_admin_t;

int db_admin_create(const char *login, const char *pwd_hash, const char *role); /* 0, -1, -2 = existe */
int db_admin_get(const char *login, db_admin_t *out); /* 1 trouvé, 0 absent, -1 erreur */
void db_admin_login_result(const char *login, int success, int max_fail, int lock_secs);
int db_admin_set_active(const char *login, int active);
int db_admin_set_password(const char *login, const char *pwd_hash);
cJSON *db_admin_list(void);
int db_admin_count(void);

/* ---- Agents (postes) ---- */
int db_agent_create(const char *id, const char *token_hash); /* 0, -1, -2 = existe */
int db_agent_get_token(const char *id, char token_hash[65], int *revoked); /* 1, 0, -1 */
void db_agent_seen(const char *id, const char *hostname, const char *os, const char *ip);
int db_agent_revoke(const char *id);
cJSON *db_agent_list(void);

/* ---- Interventions ---- */
long db_interv_create(const char *agent, const char *admin, const char *type, const char *reason,
                      const char *status);
void db_interv_start(long id, int control);
void db_interv_grant_control(long id);
void db_interv_set_diag(long id, const char *agent, const char *json, int finish);
void db_interv_end(long id, const char *status, const char *end_reason);
void db_interv_fail_open_diags(const char *agent, const char *end_reason);
void db_interv_close_all_open(const char *end_reason);

typedef struct {
  const char *agent, *admin, *type, *status;
  long from, to;
  int limit;
} db_interv_filter_t;

cJSON *db_interv_list(const db_interv_filter_t *f, int with_diag);
cJSON *db_interv_get(long id);

/* ---- Audit ---- */
void db_audit(const char *actor, const char *action, const char *target, const char *detail);
cJSON *db_audit_list(int limit);

#endif
