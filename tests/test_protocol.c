/*
 * Tests unitaires du protocole et de la connexion tamponnée (sans TLS,
 * via une paire de sockets locale).
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "conn.h"
#include "protocol.h"

static int failures = 0;
#define CHECK(cond)                                                    \
  do {                                                                 \
    if (!(cond)) {                                                     \
      fprintf(stderr, "  ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #cond); \
      failures++;                                                      \
    }                                                                  \
  } while (0)

static void test_header(void) {
  uint8_t h[PROTO_HDR_SIZE], type;
  uint32_t len;
  proto_pack_header(h, MSG_HEARTBEAT, 0x01020304);
  CHECK(h[0] == PROTO_VERSION && h[1] == MSG_HEARTBEAT);
  CHECK(h[4] == 1 && h[5] == 2 && h[6] == 3 && h[7] == 4); /* big-endian */
  CHECK(proto_parse_header(h, &type, &len) == -1);         /* > 8 Mo : refusé */

  proto_pack_header(h, MSG_FRAME, 1000);
  CHECK(proto_parse_header(h, &type, &len) == 0 && type == MSG_FRAME && len == 1000);

  h[0] = 9; /* mauvaise version */
  CHECK(proto_parse_header(h, &type, &len) == -1);
  proto_pack_header(h, 200, 10); /* type inconnu */
  CHECK(proto_parse_header(h, &type, &len) == -1);
  printf("  en-têtes : OK\n");
}

typedef struct {
  int count;
  uint8_t types[16];
  uint32_t lens[16];
  int big_ok;
} recv_state_t;

static int on_msg(conn_t *c, const msg_t *m, void *ud) {
  (void)c;
  recv_state_t *s = ud;
  if (s->count < 16) {
    s->types[s->count] = m->type;
    s->lens[s->count] = m->len;
  }
  if (m->type == MSG_FRAME && m->len == 3 * 1024 * 1024) {
    int ok = 1;
    for (uint32_t i = 0; i < m->len; i++)
      if (m->data[i] != (uint8_t)(i * 7)) ok = 0;
    s->big_ok = ok;
  }
  if (m->type == MSG_HELLO) CHECK(m->data[m->len] == '\0' && strstr((char *)m->data, "poste-01"));
  s->count++;
  return 0;
}

static void test_conn_roundtrip(void) {
  int sv[2];
  CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
  fcntl(sv[0], F_SETFL, O_NONBLOCK);
  fcntl(sv[1], F_SETFL, O_NONBLOCK);

  conn_t a, b;
  conn_init(&a, sv[0], NULL, 64u * 1024u * 1024u);
  conn_init(&b, sv[1], NULL, 64u * 1024u * 1024u);

  const char *hello = "{\"id\":\"poste-01\"}";
  CHECK(conn_send(&a, MSG_HELLO, hello, (uint32_t)strlen(hello)) == 0);
  CHECK(conn_send(&a, MSG_FRAME_ACK, NULL, 0) == 0);

  /* Grand message (3 Mo) : doit traverser en plusieurs morceaux. */
  uint32_t big = 3 * 1024 * 1024;
  uint8_t *buf = malloc(big);
  for (uint32_t i = 0; i < big; i++) buf[i] = (uint8_t)(i * 7);
  CHECK(conn_send(&a, MSG_FRAME, buf, big) == 0);
  free(buf);

  recv_state_t st = {0};
  for (int iter = 0; iter < 10000 && st.count < 3; iter++) {
    conn_flush(&a);
    CHECK(conn_process(&b, on_msg, &st) == 0);
  }
  CHECK(st.count == 3);
  CHECK(st.types[0] == MSG_HELLO && st.types[1] == MSG_FRAME_ACK && st.lens[1] == 0);
  CHECK(st.types[2] == MSG_FRAME && st.big_ok);

  /* Limite du tampon de sortie : un message trop gros pour la file est refusé. */
  conn_t small;
  int sv2[2];
  socketpair(AF_UNIX, SOCK_STREAM, 0, sv2);
  fcntl(sv2[0], F_SETFL, O_NONBLOCK);
  conn_init(&small, sv2[0], NULL, 1024);
  uint8_t tmp[2048] = {0};
  CHECK(conn_send(&small, MSG_FRAME, tmp, sizeof tmp) == -1);
  conn_close(&small);
  close(sv2[1]);

  /* En-tête corrompu : la connexion doit être rejetée. */
  uint8_t junk[8] = {0x47, 0x45, 0x54, 0x20, 0x2f, 0x20, 0x48, 0x54}; /* "GET / HT" */
  CHECK(write(sv[0], junk, sizeof junk) == 8);
  recv_state_t st2 = {0};
  CHECK(conn_process(&b, on_msg, &st2) == -1);

  /* Fermeture du pair détectée. */
  conn_close(&a);
  printf("  connexion tamponnée (petits, vides, 3 Mo, limite, corruption) : OK\n");
  conn_close(&b);
}

int main(void) {
  printf("test_protocol\n");
  test_header();
  test_conn_roundtrip();
  if (failures) {
    fprintf(stderr, "%d échec(s)\n", failures);
    return 1;
  }
  printf("  => tout est OK\n");
  return 0;
}
