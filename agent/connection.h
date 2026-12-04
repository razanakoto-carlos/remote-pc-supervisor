/*
 * connection.h - Thread réseau de l'agent.
 *
 * Connexion TLS au serveur (CA épinglée), authentification HELLO,
 * heartbeats périodiques, réponses aux diagnostics, relais de la session
 * d'assistance, reconnexion automatique avec attente exponentielle.
 */
#ifndef AG_CONNECTION_H
#define AG_CONNECTION_H

#include <stdint.h>

#include "cJSON.h"
#include "config.h"

int net_start(const agent_config_t *cfg);
void net_stop(void);
void net_wake(void); /* sûr depuis n'importe quel thread */

/* Thread réseau uniquement. */
int net_send(uint8_t type, const void *data, uint32_t len);
int net_send_json(uint8_t type, const cJSON *j);
int64_t net_now_ms(void);

#endif
