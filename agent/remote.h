/*
 * remote.h - Session d'assistance côté poste.
 *
 *   IDLE ──REMOTE_REQUEST──► ASKING ──utilisateur accepte──► ACTIVE
 *                              │                               │
 *                              └─refus / délai──► IDLE ◄──arrêt (utilisateur,
 *                                                         admin, coupure)
 *
 * Règle de sécurité : les entrées souris/clavier ne sont appliquées que si
 * la session est ACTIVE ET que l'utilisateur a autorisé le contrôle, quel
 * que soit ce que dit le serveur.
 */
#ifndef AG_REMOTE_H
#define AG_REMOTE_H

#include <stdint.h>

#include "cJSON.h"
#include "config.h"

void remote_init(const agent_config_t *cfg);
void remote_cleanup(void);

/* ---- Thread réseau ---- */
void remote_on_request(const cJSON *j);
void remote_on_end(const cJSON *j);
void remote_on_input(const cJSON *j);
void remote_on_frame_ack(void);
void remote_on_disconnect(void);
void remote_process_commands(void);
void remote_tick(int64_t now_ms);
int remote_next_timeout(int64_t now_ms); /* ms avant le prochain travail, -1 = aucun */

/* ---- Thread de l'interface utilisateur ---- */
void remote_user_decision(int decision); /* 0 refuser, 1 voir, 2 voir + contrôler */
void remote_user_stop(void);
void remote_user_set_control(int on);

#endif
