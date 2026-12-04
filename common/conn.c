#include "conn.h"

#include <stdlib.h>
#include <string.h>

#include "compat.h"

#define READ_CHUNK 16384
#define IN_MAX (PROTO_HDR_SIZE + PROTO_MAX_PAYLOAD + READ_CHUNK)

void conn_init(conn_t *c, int fd, SSL *ssl, size_t out_limit) {
  memset(c, 0, sizeof *c);
  c->fd = fd;
  c->ssl = ssl;
  c->out_limit = out_limit;
}

void conn_close(conn_t *c) {
  if (c->ssl) {
    SSL_shutdown(c->ssl); /* best effort, non bloquant */
    SSL_free(c->ssl);
    c->ssl = NULL;
  }
  if (c->fd >= 0) sock_close(c->fd);
  c->fd = -1;
  free(c->in);
  free(c->out);
  c->in = c->out = NULL;
  c->in_len = c->in_cap = c->out_off = c->out_len = c->out_cap = 0;
}

/* Lit autant que possible. 0 = rien de plus à lire pour l'instant, -1 = fermé. */
static int conn_read(conn_t *c) {
  for (;;) {
    if (c->in_cap - c->in_len < READ_CHUNK) {
      if (c->in_cap >= IN_MAX) return 0; /* tampon plein : l'appelant doit consommer */
      size_t ncap = c->in_cap ? c->in_cap * 2 : 65536;
      if (ncap > IN_MAX) ncap = IN_MAX;
      uint8_t *n = realloc(c->in, ncap);
      if (!n) return -1;
      c->in = n;
      c->in_cap = ncap;
    }
    size_t avail = c->in_cap - c->in_len;
    if (c->ssl) {
      int n = SSL_read(c->ssl, c->in + c->in_len, (int)avail);
      if (n > 0) {
        c->in_len += (size_t)n;
        continue;
      }
      int err = SSL_get_error(c->ssl, n);
      if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) return 0;
      return -1; /* SSL_ERROR_ZERO_RETURN, SYSCALL, SSL... */
    } else {
      ssize_t n = sock_read(c->fd, c->in + c->in_len, avail);
      if (n > 0) {
        c->in_len += (size_t)n;
        continue;
      }
      if (n == 0) return -1;
      int e = sock_errno();
      if (e == SOCK_EINTR) continue;
      if (e == SOCK_EAGAIN || e == SOCK_EWOULDBLOCK) return 0;
      return -1;
    }
  }
}

/* Extrait un message complet du tampon d'entrée. 1 = message, 0 = incomplet, -1 = invalide. */
static int conn_next(conn_t *c, msg_t *m) {
  if (c->in_len < PROTO_HDR_SIZE) return 0;
  uint8_t type;
  uint32_t len;
  if (proto_parse_header(c->in, &type, &len) != 0) return -1;
  if (c->in_len < PROTO_HDR_SIZE + (size_t)len) return 0;
  m->type = type;
  m->len = len;
  m->data = malloc((size_t)len + 1);
  if (!m->data) return -1;
  memcpy(m->data, c->in + PROTO_HDR_SIZE, len);
  m->data[len] = '\0';
  size_t used = PROTO_HDR_SIZE + (size_t)len;
  memmove(c->in, c->in + used, c->in_len - used);
  c->in_len -= used;
  return 1;
}

int conn_process(conn_t *c, conn_handler_fn fn, void *ud) {
  for (;;) {
    int rc = conn_read(c);
    msg_t m;
    int r;
    while ((r = conn_next(c, &m)) == 1) {
      int hr = fn(c, &m, ud);
      msg_free(&m);
      if (hr < 0) return -1;
      if (c->fd < 0) return -1; /* fermée par le gestionnaire */
    }
    if (r < 0) return -1; /* en-tête invalide : on coupe */
    if (rc < 0) return -1;
    /* Des données déchiffrées peuvent rester dans OpenSSL sans que poll() le signale. */
    if (c->ssl && SSL_pending(c->ssl) > 0) continue;
    if (c->in_cap >= IN_MAX && c->in_cap - c->in_len < READ_CHUNK) continue;
    return 0;
  }
}

int conn_flush(conn_t *c) {
  while (c->out_off < c->out_len) {
    size_t left = c->out_len - c->out_off;
    if (c->ssl) {
      int n = SSL_write(c->ssl, c->out + c->out_off, (int)(left > 1 << 20 ? 1 << 20 : left));
      if (n > 0) {
        c->out_off += (size_t)n;
        continue;
      }
      int err = SSL_get_error(c->ssl, n);
      if (err == SSL_ERROR_WANT_WRITE || err == SSL_ERROR_WANT_READ) return 0;
      return -1;
    } else {
      ssize_t n = sock_write(c->fd, c->out + c->out_off, left);
      if (n > 0) {
        c->out_off += (size_t)n;
        continue;
      }
      int e = n < 0 ? sock_errno() : 0;
      if (n < 0 && e == SOCK_EINTR) continue;
      if (n < 0 && (e == SOCK_EAGAIN || e == SOCK_EWOULDBLOCK)) return 0;
      return -1;
    }
  }
  c->out_off = c->out_len = 0; /* tout est parti : on rembobine */
  return 0;
}

size_t conn_pending(const conn_t *c) { return c->out_len - c->out_off; }

int conn_send(conn_t *c, uint8_t type, const void *payload, uint32_t len) {
  if (c->fd < 0 || len > PROTO_MAX_PAYLOAD) return -1;
  size_t need = PROTO_HDR_SIZE + (size_t)len;
  if (conn_pending(c) + need > c->out_limit) return -1;

  /* Compactage : on récupère la place des octets déjà envoyés. Les octets en
   * attente gardent leur contenu (SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER est actif). */
  if (c->out_off > 0 && c->out_len + need > c->out_cap) {
    memmove(c->out, c->out + c->out_off, c->out_len - c->out_off);
    c->out_len -= c->out_off;
    c->out_off = 0;
  }
  if (c->out_len + need > c->out_cap) {
    size_t ncap = c->out_cap ? c->out_cap : 65536;
    while (ncap < c->out_len + need) ncap *= 2;
    uint8_t *n = realloc(c->out, ncap);
    if (!n) return -1;
    c->out = n;
    c->out_cap = ncap;
  }
  proto_pack_header(c->out + c->out_len, type, len);
  if (len) memcpy(c->out + c->out_len + PROTO_HDR_SIZE, payload, len);
  c->out_len += need;
  return conn_flush(c);
}

int conn_send_json(conn_t *c, uint8_t type, const cJSON *json) {
  char *s = cJSON_PrintUnformatted(json);
  if (!s) return -1;
  int rc = conn_send(c, type, s, (uint32_t)strlen(s));
  free(s);
  return rc;
}
