/*
 * sysinfo.h - Collecte des informations système (Linux : /proc, statvfs...).
 * À n'appeler que depuis le thread réseau (état interne pour le calcul CPU).
 */
#ifndef AG_SYSINFO_H
#define AG_SYSINFO_H

#include <stddef.h>

#include "cJSON.h"

void sysinfo_identity(char *hostname, size_t hlen, char *os, size_t olen);

/* Mesures légères envoyées avec chaque heartbeat. */
cJSON *sysinfo_heartbeat(void);

/* Diagnostic complet : mémoire, disques, CPU, réseau, processus... */
cJSON *sysinfo_full(void);

#endif
