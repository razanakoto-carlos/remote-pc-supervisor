/*
 * discovery.h - Découverte automatique du serveur sur le réseau local (UDP).
 *
 * L'agent envoie en diffusion (broadcast) « où est le serveur ? » sur le port
 * des agents (UDP 5000) ; le serveur répond avec son port TCP. L'agent se
 * connecte alors à l'adresse d'où vient la réponse.
 *
 * Sécurité : la découverte ne fait que proposer une adresse. La connexion qui
 * suit reste en TLS avec la CA du projet épinglée et le nom du serveur vérifié
 * (server_name) : un faux serveur qui répondrait ferait échouer la poignée de
 * main TLS, avant tout envoi du jeton. La réponse est plus courte que la
 * demande (pas d'amplification possible).
 *
 * Fonctionne sous Linux et Windows (voir compat.h).
 */
#ifndef SUP_DISCOVERY_H
#define SUP_DISCOVERY_H

#define DISCOVERY_MAX 4 /* serveurs retenus au plus par recherche */

typedef struct {
  char ip[64];
  int port;
} discovered_t;

/* ---- Serveur ---- */
/* Socket UDP d'écoute (toutes interfaces IPv4). -1 si impossible. */
int discovery_responder_open(int port);
/* Lit les demandes en attente et répond à chacune. */
void discovery_respond(int fd, int tcp_port);
void discovery_close(int fd);

/* ---- Agent ---- */
/* Diffuse une demande et collecte les réponses pendant timeout_ms.
 * Retourne le nombre de serveurs trouvés (0..max). */
int discovery_find(int udp_port, int timeout_ms, discovered_t *out, int max);

#endif
