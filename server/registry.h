/*
 * registry.h - État en mémoire de tous les postes connus (protégé par mutex).
 *
 * Partagé entre le thread passerelle (heartbeats, connexions) et le thread
 * web (affichage, demandes). Toute lecture/écriture se fait sous verrou.
 */
#ifndef SRV_REGISTRY_H
#define SRV_REGISTRY_H

#include <time.h>

#include "cJSON.h"

typedef enum { SESS_NONE = 0, SESS_PENDING, SESS_ACTIVE } sess_state_t;

typedef struct {
  char id[64];
  int revoked;

  /* Connexion */
  int online;
  int slot; /* index de connexion dans la passerelle, -1 si hors ligne */
  char hostname[128], os[128], ip[64], user[64];
  time_t last_seen, connected_at;

  /* Dernières mesures reçues par heartbeat */
  double cpu, mem_used_pct, disk_free_pct;
  long uptime;

  /* Dernier diagnostic complet */
  char *last_diag;
  time_t last_diag_at;

  /* Session d'assistance (une seule par poste) */
  sess_state_t sess;
  long sess_iid;           /* id de l'intervention en base */
  unsigned long sess_ws;   /* connexion WebSocket de l'administrateur */
  char sess_admin[64];
  int sess_control;        /* contrôle souris/clavier autorisé par l'utilisateur */
  time_t sess_since;
  int scr_w, scr_h;
} agent_entry_t;

void registry_init(void);
void registry_lock(void);
void registry_unlock(void);

/* Les fonctions suivantes exigent le verrou. */
agent_entry_t *registry_find(const char *id);
agent_entry_t *registry_add(const char *id);
agent_entry_t *registry_find_by_ws(unsigned long ws);
int registry_count(void);
agent_entry_t *registry_at(int i);

/* Signale un changement (le web rediffusera la liste). */
void registry_touch(void);
unsigned long registry_version(void);

/* Snapshot JSON (prend le verrou). */
cJSON *registry_list_json(void);
cJSON *registry_agent_json(const char *id); /* NULL si inconnu */

/* Charge les agents enregistrés en base. */
void registry_load_from_db(void);

#endif
