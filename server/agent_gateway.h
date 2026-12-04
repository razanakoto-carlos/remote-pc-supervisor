/*
 * agent_gateway.h - Passerelle TCP/TLS vers les agents (thread dédié).
 *
 * Une seule boucle poll() surveille : la socket d'écoute, le pipe de réveil
 * du bus et toutes les connexions d'agents. Elle gère l'authentification
 * (HELLO), les heartbeats, les diagnostics et le relais des sessions.
 */
#ifndef SRV_AGENT_GATEWAY_H
#define SRV_AGENT_GATEWAY_H

#include <signal.h>

#include "config.h"

/* Initialise la socket d'écoute et le contexte TLS. 0 si OK. */
int gateway_init(const server_config_t *cfg);

/* Boucle principale (à lancer dans un thread). S'arrête quand *stop != 0. */
void *gateway_thread(void *stop_flag);

#endif
