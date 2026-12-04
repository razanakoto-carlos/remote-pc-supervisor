#include "registry.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "db.h"
#include "kvconf.h"

static agent_entry_t *g_agents;
static int g_count, g_cap;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static atomic_ulong g_version;

void registry_init(void) {
  g_agents = NULL;
  g_count = g_cap = 0;
}

void registry_lock(void) { pthread_mutex_lock(&g_lock); }
void registry_unlock(void) { pthread_mutex_unlock(&g_lock); }

void registry_touch(void) { atomic_fetch_add(&g_version, 1); }
unsigned long registry_version(void) { return atomic_load(&g_version); }

agent_entry_t *registry_find(const char *id) {
  for (int i = 0; i < g_count; i++)
    if (!strcmp(g_agents[i].id, id)) return &g_agents[i];
  return NULL;
}

agent_entry_t *registry_find_by_ws(unsigned long ws) {
  for (int i = 0; i < g_count; i++)
    if (g_agents[i].sess != SESS_NONE && g_agents[i].sess_ws == ws) return &g_agents[i];
  return NULL;
}

agent_entry_t *registry_add(const char *id) {
  agent_entry_t *e = registry_find(id);
  if (e) return e;
  if (g_count == g_cap) {
    int ncap = g_cap ? g_cap * 2 : 32;
    agent_entry_t *n = realloc(g_agents, (size_t)ncap * sizeof *n);
    if (!n) return NULL;
    g_agents = n;
    g_cap = ncap;
  }
  e = &g_agents[g_count++];
  memset(e, 0, sizeof *e);
  str_copy(e->id, sizeof e->id, id);
  e->slot = -1;
  registry_touch();
  return e;
}

int registry_count(void) { return g_count; }
agent_entry_t *registry_at(int i) { return (i >= 0 && i < g_count) ? &g_agents[i] : NULL; }

static const char *sess_name(sess_state_t s) {
  return s == SESS_ACTIVE ? "active" : s == SESS_PENDING ? "pending" : "none";
}

static cJSON *entry_json(const agent_entry_t *e, int with_diag) {
  cJSON *o = cJSON_CreateObject();
  cJSON_AddStringToObject(o, "id", e->id);
  cJSON_AddBoolToObject(o, "online", e->online);
  cJSON_AddBoolToObject(o, "revoked", e->revoked);
  cJSON_AddStringToObject(o, "hostname", e->hostname);
  cJSON_AddStringToObject(o, "os", e->os);
  cJSON_AddStringToObject(o, "ip", e->ip);
  cJSON_AddStringToObject(o, "user", e->user);
  cJSON_AddNumberToObject(o, "last_seen", (double)e->last_seen);
  cJSON_AddNumberToObject(o, "connected_at", (double)e->connected_at);
  cJSON_AddNumberToObject(o, "cpu", e->cpu);
  cJSON_AddNumberToObject(o, "mem_used_pct", e->mem_used_pct);
  cJSON_AddNumberToObject(o, "disk_free_pct", e->disk_free_pct);
  cJSON_AddNumberToObject(o, "uptime", (double)e->uptime);
  cJSON_AddStringToObject(o, "session", sess_name(e->sess));
  if (e->sess != SESS_NONE) {
    cJSON_AddStringToObject(o, "session_admin", e->sess_admin);
    cJSON_AddBoolToObject(o, "session_control", e->sess_control);
  }
  cJSON_AddNumberToObject(o, "last_diag_at", (double)e->last_diag_at);
  if (with_diag && e->last_diag) {
    cJSON *d = cJSON_Parse(e->last_diag);
    if (d) cJSON_AddItemToObject(o, "last_diag", d);
  }
  return o;
}

cJSON *registry_list_json(void) {
  cJSON *arr = cJSON_CreateArray();
  registry_lock();
  for (int i = 0; i < g_count; i++) cJSON_AddItemToArray(arr, entry_json(&g_agents[i], 0));
  registry_unlock();
  return arr;
}

cJSON *registry_agent_json(const char *id) {
  cJSON *o = NULL;
  registry_lock();
  agent_entry_t *e = registry_find(id);
  if (e) o = entry_json(e, 1);
  registry_unlock();
  return o;
}

void registry_load_from_db(void) {
  cJSON *list = db_agent_list();
  cJSON *it;
  registry_lock();
  cJSON_ArrayForEach(it, list) {
    const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(it, "id"));
    if (!id) continue;
    agent_entry_t *e = registry_add(id);
    if (!e) continue;
    str_copy(e->hostname, sizeof e->hostname, cJSON_GetStringValue(cJSON_GetObjectItem(it, "hostname")));
    str_copy(e->os, sizeof e->os, cJSON_GetStringValue(cJSON_GetObjectItem(it, "os")));
    str_copy(e->ip, sizeof e->ip, cJSON_GetStringValue(cJSON_GetObjectItem(it, "ip")));
    cJSON *ls = cJSON_GetObjectItem(it, "last_seen");
    e->last_seen = cJSON_IsNumber(ls) ? (time_t)ls->valuedouble : 0;
    cJSON *rv = cJSON_GetObjectItem(it, "revoked");
    e->revoked = cJSON_IsNumber(rv) && rv->valueint;
  }
  registry_unlock();
  cJSON_Delete(list);
}
