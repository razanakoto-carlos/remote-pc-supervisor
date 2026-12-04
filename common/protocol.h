/*
 * protocol.h - Protocole binaire agent <-> serveur.
 *
 * Chaque message = en-tête fixe de 8 octets (big-endian) + charge utile :
 *
 *   +---------+------+----------+--------------------+------------------+
 *   | version | type | réservé  | longueur (uint32)  | payload (<= 8 Mo)|
 *   |  1 oct. | 1 o. |  2 oct.  |      4 octets      |                  |
 *   +---------+------+----------+--------------------+------------------+
 *
 * Les messages de contrôle transportent du JSON (UTF-8).
 * MSG_FRAME transporte une image JPEG brute.
 */
#ifndef SUP_PROTOCOL_H
#define SUP_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

#define PROTO_VERSION     1
#define PROTO_HDR_SIZE    8
#define PROTO_MAX_PAYLOAD (8u * 1024u * 1024u)

typedef enum {
  /* Établissement de la connexion */
  MSG_HELLO = 1,        /* agent -> serveur : {id, token, hostname, os, version} */
  MSG_HELLO_OK = 2,     /* serveur -> agent : {heartbeat} */
  MSG_HELLO_FAIL = 3,   /* serveur -> agent : {error} */
  MSG_HEARTBEAT = 4,    /* agent -> serveur : {cpu, mem_used_pct, ...} */

  /* Diagnostic */
  MSG_DIAG_REQUEST = 10,  /* serveur -> agent : {req} */
  MSG_DIAG_RESPONSE = 11, /* agent -> serveur : {req, data:{...}} */

  /* Assistance à distance */
  MSG_REMOTE_REQUEST = 20,  /* serveur -> agent : {session, admin, reason} */
  MSG_REMOTE_ACCEPT = 21,   /* agent -> serveur : {session, control, width, height} */
  MSG_REMOTE_REFUSE = 22,   /* agent -> serveur : {session, reason} */
  MSG_REMOTE_END = 23,      /* dans les deux sens : {session, reason} */
  MSG_CONTROL_CHANGED = 24, /* agent -> serveur : {session, control} */

  MSG_FRAME = 30,     /* agent -> serveur : JPEG binaire */
  MSG_FRAME_ACK = 31, /* serveur -> agent : {} (contrôle de flux) */
  MSG_INPUT = 32,     /* serveur -> agent : {kind, x, y, button, key, ...} */

  MSG_BYE = 40 /* fermeture propre */
} msg_type_t;

/* Message décodé. data est toujours terminé par '\0' (pratique pour JSON). */
typedef struct {
  uint8_t type;
  uint32_t len;
  uint8_t *data;
} msg_t;

const char *msg_type_name(int type);
int msg_type_valid(int type);

/* Encode l'en-tête dans out[8]. */
void proto_pack_header(uint8_t out[PROTO_HDR_SIZE], uint8_t type, uint32_t len);

/* Décode et valide un en-tête. Retourne 0 si valide, -1 sinon. */
int proto_parse_header(const uint8_t in[PROTO_HDR_SIZE], uint8_t *type, uint32_t *len);

void msg_free(msg_t *m);

#endif
