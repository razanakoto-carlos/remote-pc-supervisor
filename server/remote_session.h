/*
 * remote_session.h - Cycle de vie des sessions d'assistance à distance.
 *
 *   aucune ──demande admin──► en_attente ──acceptation utilisateur──► active
 *                                 │                                     │
 *                                 └─refus / délai──► terminée ◄─arrêt (utilisateur,
 *                                                                admin, coupure)
 *
 * Toutes les transitions sont enregistrées dans la table interventions.
 */
#ifndef SRV_REMOTE_SESSION_H
#define SRV_REMOTE_SESSION_H

#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"

void rs_init(int consent_timeout_s);

/* ---- Appelées par le thread web ---- */
int rs_request(const char *agent, const char *admin, const char *reason, unsigned long ws, char *err,
               size_t errlen);
void rs_stop_by_ws(unsigned long ws, const char *end_reason);
int rs_forward_input(unsigned long ws, const cJSON *in);
void rs_frame_ack(unsigned long ws);

/* ---- Appelées par le thread passerelle ---- */
void rs_on_accept(const char *agent, const cJSON *j);
void rs_on_refuse(const char *agent, const cJSON *j);
void rs_on_end(const char *agent, const cJSON *j);
void rs_on_control(const char *agent, const cJSON *j);
void rs_on_frame(const char *agent, const uint8_t *data, size_t len);
void rs_on_agent_offline(const char *agent);
void rs_check_timeouts(void);
void rs_shutdown(void);

#endif
