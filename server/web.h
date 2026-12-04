/*
 * web.h - Interface d'administration : HTTPS + API REST JSON + WebSocket.
 * Tourne dans le thread principal (boucle d'événements Mongoose).
 */
#ifndef SRV_WEB_H
#define SRV_WEB_H

#include <signal.h>

#include "config.h"

int web_init(const server_config_t *cfg);
void web_run(volatile sig_atomic_t *stop);
void web_shutdown(void);

#endif
