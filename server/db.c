#include "db.h"

#include <pthread.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kvconf.h"
#include "log.h"

static sqlite3 *g_db;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

#define LOCK() pthread_mutex_lock(&g_lock)
#define UNLOCK() pthread_mutex_unlock(&g_lock)

static char *read_file(const char *path) {
  FILE *f = fopen(path, "rb");
  if (!f) return NULL;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  char *buf = malloc((size_t)n + 1);
  if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
    free(buf);
    buf = NULL;
  }
  if (buf) buf[n] = '\0';
  fclose(f);
  return buf;
}

int db_open(const char *path, const char *schema_path) {
  if (sqlite3_open_v2(path, &g_db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                      NULL) != SQLITE_OK) {
    log_error("SQLite: ouverture de %s impossible: %s", path, sqlite3_errmsg(g_db));
    return -1;
  }
  sqlite3_busy_timeout(g_db, 5000);
  sqlite3_exec(g_db, "PRAGMA journal_mode=WAL; PRAGMA foreign_keys=ON;", NULL, NULL, NULL);

  char *schema = read_file(schema_path);
  if (!schema) {
    log_error("SQLite: schéma introuvable: %s", schema_path);
    return -1;
  }
  char *err = NULL;
  int rc = sqlite3_exec(g_db, schema, NULL, NULL, &err);
  free(schema);
  if (rc != SQLITE_OK) {
    log_error("SQLite: schéma invalide: %s", err ? err : "?");
    sqlite3_free(err);
    return -1;
  }
  return 0;
}

void db_close(void) {
  if (g_db) sqlite3_close(g_db);
  g_db = NULL;
}

/* ------------------------------------------------------------------ */
/* Aides                                                               */
/* ------------------------------------------------------------------ */

static sqlite3_stmt *prep(const char *sql) {
  sqlite3_stmt *st = NULL;
  if (sqlite3_prepare_v2(g_db, sql, -1, &st, NULL) != SQLITE_OK) {
    log_error("SQLite prepare: %s (%s)", sqlite3_errmsg(g_db), sql);
    return NULL;
  }
  return st;
}

static void bind_text(sqlite3_stmt *st, int i, const char *s) {
  if (s) sqlite3_bind_text(st, i, s, -1, SQLITE_TRANSIENT);
  else sqlite3_bind_null(st, i);
}

static int exec_simple(sqlite3_stmt *st) {
  if (!st) return -1;
  int rc = sqlite3_step(st);
  if (rc != SQLITE_DONE && rc != SQLITE_ROW) log_error("SQLite: %s", sqlite3_errmsg(g_db));
  sqlite3_finalize(st);
  return (rc == SQLITE_DONE || rc == SQLITE_ROW) ? 0 : -1;
}

/* Convertit la ligne courante en objet JSON (types SQLite respectés). */
static cJSON *row_to_json(sqlite3_stmt *st) {
  cJSON *o = cJSON_CreateObject();
  int n = sqlite3_column_count(st);
  for (int i = 0; i < n; i++) {
    const char *name = sqlite3_column_name(st, i);
    switch (sqlite3_column_type(st, i)) {
      case SQLITE_INTEGER: cJSON_AddNumberToObject(o, name, (double)sqlite3_column_int64(st, i)); break;
      case SQLITE_FLOAT: cJSON_AddNumberToObject(o, name, sqlite3_column_double(st, i)); break;
      case SQLITE_NULL: cJSON_AddNullToObject(o, name); break;
      default: cJSON_AddStringToObject(o, name, (const char *)sqlite3_column_text(st, i)); break;
    }
  }
  return o;
}

static cJSON *rows_to_json(sqlite3_stmt *st) {
  cJSON *arr = cJSON_CreateArray();
  if (!st) return arr;
  while (sqlite3_step(st) == SQLITE_ROW) cJSON_AddItemToArray(arr, row_to_json(st));
  sqlite3_finalize(st);
  return arr;
}

/* ------------------------------------------------------------------ */
/* Administrateurs                                                     */
/* ------------------------------------------------------------------ */

int db_admin_create(const char *login, const char *pwd_hash, const char *role) {
  LOCK();
  sqlite3_stmt *st = prep("INSERT INTO admins(login, pwd_hash, role, created_at) VALUES(?,?,?,?)");
  int rc = -1;
  if (st) {
    bind_text(st, 1, login);
    bind_text(st, 2, pwd_hash);
    bind_text(st, 3, role);
    sqlite3_bind_int64(st, 4, time(NULL));
    int s = sqlite3_step(st);
    rc = s == SQLITE_DONE ? 0 : (s == SQLITE_CONSTRAINT ? -2 : -1);
    sqlite3_finalize(st);
  }
  UNLOCK();
  return rc;
}

int db_admin_get(const char *login, db_admin_t *a) {
  LOCK();
  int rc = -1;
  sqlite3_stmt *st = prep(
      "SELECT login, pwd_hash, role, active, failed_logins, locked_until FROM admins WHERE login=?");
  if (st) {
    bind_text(st, 1, login);
    int s = sqlite3_step(st);
    if (s == SQLITE_ROW) {
      str_copy(a->login, sizeof a->login, (const char *)sqlite3_column_text(st, 0));
      str_copy(a->pwd_hash, sizeof a->pwd_hash, (const char *)sqlite3_column_text(st, 1));
      str_copy(a->role, sizeof a->role, (const char *)sqlite3_column_text(st, 2));
      a->active = sqlite3_column_int(st, 3);
      a->failed = sqlite3_column_int(st, 4);
      a->locked_until = (long)sqlite3_column_int64(st, 5);
      rc = 1;
    } else {
      rc = s == SQLITE_DONE ? 0 : -1;
    }
    sqlite3_finalize(st);
  }
  UNLOCK();
  return rc;
}

void db_admin_login_result(const char *login, int success, int max_fail, int lock_secs) {
  LOCK();
  sqlite3_stmt *st;
  if (success) {
    st = prep("UPDATE admins SET failed_logins=0, locked_until=0, last_login=? WHERE login=?");
    if (st) {
      sqlite3_bind_int64(st, 1, time(NULL));
      bind_text(st, 2, login);
    }
  } else {
    /* Au-delà de max_fail échecs consécutifs, le compte est verrouillé. */
    st = prep(
        "UPDATE admins SET failed_logins = failed_logins + 1, "
        "locked_until = CASE WHEN failed_logins + 1 >= ? THEN ? ELSE locked_until END "
        "WHERE login=?");
    if (st) {
      sqlite3_bind_int(st, 1, max_fail);
      sqlite3_bind_int64(st, 2, time(NULL) + lock_secs);
      bind_text(st, 3, login);
    }
  }
  exec_simple(st);
  if (!success) {
    /* Après verrouillage, on remet le compteur à zéro pour la prochaine fenêtre. */
    st = prep("UPDATE admins SET failed_logins=0 WHERE login=? AND locked_until > ?");
    if (st) {
      bind_text(st, 1, login);
      sqlite3_bind_int64(st, 2, time(NULL));
    }
    exec_simple(st);
  }
  UNLOCK();
}

int db_admin_set_active(const char *login, int active) {
  LOCK();
  sqlite3_stmt *st = prep("UPDATE admins SET active=? WHERE login=?");
  int rc = -1;
  if (st) {
    sqlite3_bind_int(st, 1, active);
    bind_text(st, 2, login);
    rc = exec_simple(st);
    if (rc == 0 && sqlite3_changes(g_db) == 0) rc = -1;
  }
  UNLOCK();
  return rc;
}

int db_admin_set_password(const char *login, const char *pwd_hash) {
  LOCK();
  sqlite3_stmt *st = prep("UPDATE admins SET pwd_hash=?, failed_logins=0, locked_until=0 WHERE login=?");
  int rc = -1;
  if (st) {
    bind_text(st, 1, pwd_hash);
    bind_text(st, 2, login);
    rc = exec_simple(st);
    if (rc == 0 && sqlite3_changes(g_db) == 0) rc = -1;
  }
  UNLOCK();
  return rc;
}

cJSON *db_admin_list(void) {
  LOCK();
  cJSON *r = rows_to_json(prep(
      "SELECT login, role, active, created_at, last_login, locked_until FROM admins ORDER BY login"));
  UNLOCK();
  return r;
}

int db_admin_count(void) {
  LOCK();
  int n = 0;
  sqlite3_stmt *st = prep("SELECT COUNT(*) FROM admins");
  if (st && sqlite3_step(st) == SQLITE_ROW) n = sqlite3_column_int(st, 0);
  sqlite3_finalize(st);
  UNLOCK();
  return n;
}

/* ------------------------------------------------------------------ */
/* Agents                                                              */
/* ------------------------------------------------------------------ */

int db_agent_create(const char *id, const char *token_hash) {
  LOCK();
  int rc = -1;
  sqlite3_stmt *st = prep("INSERT INTO agents(id, token_hash, created_at) VALUES(?,?,?)");
  if (st) {
    bind_text(st, 1, id);
    bind_text(st, 2, token_hash);
    sqlite3_bind_int64(st, 3, time(NULL));
    int s = sqlite3_step(st);
    rc = s == SQLITE_DONE ? 0 : (s == SQLITE_CONSTRAINT ? -2 : -1);
    sqlite3_finalize(st);
  }
  UNLOCK();
  return rc;
}

int db_agent_get_token(const char *id, char token_hash[65], int *revoked) {
  LOCK();
  int rc = -1;
  sqlite3_stmt *st = prep("SELECT token_hash, revoked FROM agents WHERE id=?");
  if (st) {
    bind_text(st, 1, id);
    int s = sqlite3_step(st);
    if (s == SQLITE_ROW) {
      str_copy(token_hash, 65, (const char *)sqlite3_column_text(st, 0));
      *revoked = sqlite3_column_int(st, 1);
      rc = 1;
    } else {
      rc = s == SQLITE_DONE ? 0 : -1;
    }
    sqlite3_finalize(st);
  }
  UNLOCK();
  return rc;
}

void db_agent_seen(const char *id, const char *hostname, const char *os, const char *ip) {
  LOCK();
  sqlite3_stmt *st = prep(
      "UPDATE agents SET last_seen=?, hostname=COALESCE(?,hostname), os=COALESCE(?,os), "
      "ip=COALESCE(?,ip) WHERE id=?");
  if (st) {
    sqlite3_bind_int64(st, 1, time(NULL));
    bind_text(st, 2, hostname);
    bind_text(st, 3, os);
    bind_text(st, 4, ip);
    bind_text(st, 5, id);
  }
  exec_simple(st);
  UNLOCK();
}

int db_agent_revoke(const char *id) {
  LOCK();
  int rc = -1;
  sqlite3_stmt *st = prep("UPDATE agents SET revoked=1 WHERE id=?");
  if (st) {
    bind_text(st, 1, id);
    rc = exec_simple(st);
    if (rc == 0 && sqlite3_changes(g_db) == 0) rc = -1;
  }
  UNLOCK();
  return rc;
}

cJSON *db_agent_list(void) {
  LOCK();
  cJSON *r = rows_to_json(
      prep("SELECT id, hostname, os, ip, created_at, last_seen, revoked FROM agents ORDER BY id"));
  UNLOCK();
  return r;
}

/* ------------------------------------------------------------------ */
/* Interventions                                                       */
/* ------------------------------------------------------------------ */

long db_interv_create(const char *agent, const char *admin, const char *type, const char *reason,
                      const char *status) {
  LOCK();
  long id = -1;
  sqlite3_stmt *st = prep(
      "INSERT INTO interventions(agent_id, admin_login, type, reason, status, requested_at, started_at) "
      "VALUES(?,?,?,?,?,?,?)");
  if (st) {
    time_t now = time(NULL);
    bind_text(st, 1, agent);
    bind_text(st, 2, admin);
    bind_text(st, 3, type);
    bind_text(st, 4, reason);
    bind_text(st, 5, status);
    sqlite3_bind_int64(st, 6, now);
    /* Un diagnostic démarre immédiatement ; une assistance démarre à l'acceptation. */
    if (!strcmp(type, "diagnostic")) sqlite3_bind_int64(st, 7, now);
    else sqlite3_bind_null(st, 7);
    if (sqlite3_step(st) == SQLITE_DONE) id = (long)sqlite3_last_insert_rowid(g_db);
    else log_error("SQLite: %s", sqlite3_errmsg(g_db));
    sqlite3_finalize(st);
  }
  UNLOCK();
  return id;
}

void db_interv_start(long id, int control) {
  LOCK();
  sqlite3_stmt *st = prep(
      "UPDATE interventions SET status='en_cours', started_at=?, control_granted=? WHERE id=?");
  if (st) {
    sqlite3_bind_int64(st, 1, time(NULL));
    sqlite3_bind_int(st, 2, control ? 1 : 0);
    sqlite3_bind_int64(st, 3, id);
  }
  exec_simple(st);
  UNLOCK();
}

void db_interv_grant_control(long id) {
  LOCK();
  sqlite3_stmt *st = prep("UPDATE interventions SET control_granted=1 WHERE id=?");
  if (st) sqlite3_bind_int64(st, 1, id);
  exec_simple(st);
  UNLOCK();
}

void db_interv_set_diag(long id, const char *agent, const char *json, int finish) {
  LOCK();
  sqlite3_stmt *st;
  if (finish) {
    st = prep(
        "UPDATE interventions SET diagnostic=?, status='terminee', ended_at=?, end_reason='diagnostic_recu' "
        "WHERE id=? AND agent_id=? AND type='diagnostic' AND ended_at IS NULL");
    if (st) {
      bind_text(st, 1, json);
      sqlite3_bind_int64(st, 2, time(NULL));
      sqlite3_bind_int64(st, 3, id);
      bind_text(st, 4, agent);
    }
  } else {
    /* Diagnostic joint à une session d'assistance (vérifie le poste). */
    st = prep("UPDATE interventions SET diagnostic=? WHERE id=? AND agent_id=? AND type='assistance'");
    if (st) {
      bind_text(st, 1, json);
      sqlite3_bind_int64(st, 2, id);
      bind_text(st, 3, agent);
    }
  }
  exec_simple(st);
  UNLOCK();
}

void db_interv_end(long id, const char *status, const char *end_reason) {
  LOCK();
  sqlite3_stmt *st = prep(
      "UPDATE interventions SET status=?, end_reason=?, ended_at=? WHERE id=? AND ended_at IS NULL");
  if (st) {
    bind_text(st, 1, status);
    bind_text(st, 2, end_reason);
    sqlite3_bind_int64(st, 3, time(NULL));
    sqlite3_bind_int64(st, 4, id);
  }
  exec_simple(st);
  UNLOCK();
}

void db_interv_fail_open_diags(const char *agent, const char *end_reason) {
  LOCK();
  sqlite3_stmt *st = prep(
      "UPDATE interventions SET status='echec', end_reason=?, ended_at=? "
      "WHERE agent_id=? AND type='diagnostic' AND ended_at IS NULL");
  if (st) {
    bind_text(st, 1, end_reason);
    sqlite3_bind_int64(st, 2, time(NULL));
    bind_text(st, 3, agent);
  }
  exec_simple(st);
  UNLOCK();
}

void db_interv_close_all_open(const char *end_reason) {
  LOCK();
  sqlite3_stmt *st = prep(
      "UPDATE interventions SET status = CASE WHEN status='en_cours' AND type='assistance' "
      "THEN 'terminee' ELSE 'echec' END, end_reason=?, ended_at=? WHERE ended_at IS NULL");
  if (st) {
    bind_text(st, 1, end_reason);
    sqlite3_bind_int64(st, 2, time(NULL));
  }
  exec_simple(st);
  UNLOCK();
}

cJSON *db_interv_list(const db_interv_filter_t *f, int with_diag) {
  char sql[1024];
  int n = snprintf(sql, sizeof sql,
                   "SELECT id, agent_id, admin_login, type, reason, status, requested_at, started_at, "
                   "ended_at, end_reason, control_granted%s FROM interventions WHERE 1=1",
                   with_diag ? ", diagnostic" : "");
  /* Filtres optionnels, toujours passés en paramètres liés (pas d'injection SQL). */
  if (f->agent) n += snprintf(sql + n, sizeof sql - (size_t)n, " AND agent_id=?");
  if (f->admin) n += snprintf(sql + n, sizeof sql - (size_t)n, " AND admin_login=?");
  if (f->type) n += snprintf(sql + n, sizeof sql - (size_t)n, " AND type=?");
  if (f->status) n += snprintf(sql + n, sizeof sql - (size_t)n, " AND status=?");
  if (f->from > 0) n += snprintf(sql + n, sizeof sql - (size_t)n, " AND requested_at>=?");
  if (f->to > 0) n += snprintf(sql + n, sizeof sql - (size_t)n, " AND requested_at<=?");
  snprintf(sql + n, sizeof sql - (size_t)n, " ORDER BY id DESC LIMIT ?");

  LOCK();
  sqlite3_stmt *st = prep(sql);
  cJSON *r;
  if (st) {
    int i = 1;
    if (f->agent) bind_text(st, i++, f->agent);
    if (f->admin) bind_text(st, i++, f->admin);
    if (f->type) bind_text(st, i++, f->type);
    if (f->status) bind_text(st, i++, f->status);
    if (f->from > 0) sqlite3_bind_int64(st, i++, f->from);
    if (f->to > 0) sqlite3_bind_int64(st, i++, f->to);
    int lim = f->limit > 0 && f->limit <= 5000 ? f->limit : 200;
    sqlite3_bind_int(st, i, lim);
  }
  r = rows_to_json(st);
  UNLOCK();
  return r;
}

cJSON *db_interv_get(long id) {
  LOCK();
  cJSON *o = NULL;
  sqlite3_stmt *st = prep("SELECT * FROM interventions WHERE id=?");
  if (st) {
    sqlite3_bind_int64(st, 1, id);
    if (sqlite3_step(st) == SQLITE_ROW) o = row_to_json(st);
    sqlite3_finalize(st);
  }
  UNLOCK();
  return o;
}

/* ------------------------------------------------------------------ */
/* Audit                                                               */
/* ------------------------------------------------------------------ */

void db_audit(const char *actor, const char *action, const char *target, const char *detail) {
  LOCK();
  sqlite3_stmt *st = prep("INSERT INTO audit_log(ts, actor, action, target, detail) VALUES(?,?,?,?,?)");
  if (st) {
    sqlite3_bind_int64(st, 1, time(NULL));
    bind_text(st, 2, actor ? actor : "systeme");
    bind_text(st, 3, action);
    bind_text(st, 4, target);
    bind_text(st, 5, detail);
  }
  exec_simple(st);
  UNLOCK();
}

cJSON *db_audit_list(int limit) {
  LOCK();
  sqlite3_stmt *st = prep("SELECT id, ts, actor, action, target, detail FROM audit_log ORDER BY id DESC LIMIT ?");
  if (st) sqlite3_bind_int(st, 1, limit > 0 && limit <= 5000 ? limit : 200);
  cJSON *r = rows_to_json(st);
  UNLOCK();
  return r;
}
