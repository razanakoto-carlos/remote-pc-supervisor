/*
 * conn.h - Connexion tamponnée et non bloquante (TLS ou TCP brut).
 *
 * Utilisée à l'identique par le serveur (une conn par agent, boucle poll())
 * et par l'agent (une seule conn vers le serveur).
 *
 *  - conn_process() lit tout ce qui est disponible, découpe les messages
 *    complets selon le protocole et appelle le gestionnaire pour chacun.
 *  - conn_send() ajoute un message au tampon de sortie puis tente de l'envoyer.
 *  - conn_flush() est rappelée quand poll() signale POLLOUT.
 *
 * Si ssl == NULL, la connexion fonctionne en TCP brut (utile aux tests).
 */
#ifndef SUP_CONN_H
#define SUP_CONN_H

#include <openssl/ssl.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "protocol.h"

typedef struct {
  int fd;
  SSL *ssl;
  uint8_t *in;
  size_t in_len, in_cap;
  uint8_t *out;
  size_t out_off, out_len, out_cap; /* octets en attente : out[out_off .. out_len) */
  size_t out_limit;                 /* taille max du tampon de sortie */
} conn_t;

/* Gestionnaire appelé pour chaque message complet. Retourner -1 ferme la connexion. */
typedef int (*conn_handler_fn)(conn_t *c, const msg_t *m, void *ud);

void conn_init(conn_t *c, int fd, SSL *ssl, size_t out_limit);
void conn_close(conn_t *c); /* shutdown TLS, close(fd), libère les tampons */

/* Lit et distribue les messages. Retourne -1 si la connexion est fermée/invalide. */
int conn_process(conn_t *c, conn_handler_fn fn, void *ud);

/* Retourne 0 si OK, -1 si erreur ou tampon de sortie plein (message abandonné). */
int conn_send(conn_t *c, uint8_t type, const void *payload, uint32_t len);
int conn_send_json(conn_t *c, uint8_t type, const cJSON *json);

int conn_flush(conn_t *c);           /* -1 en cas d'erreur */
size_t conn_pending(const conn_t *c); /* octets restant à envoyer */

#endif
