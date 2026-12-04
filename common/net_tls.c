#include "net_tls.h"

#include "compat.h"

#ifndef _WIN32
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>
#endif
#include <errno.h>
#include <openssl/err.h>
#include <stdio.h>
#include <string.h>

#include "log.h"

/* ------------------------------------------------------------------ */
/* Portabilité : initialisation et canal de réveil                     */
/* ------------------------------------------------------------------ */

#ifdef _WIN32

int net_global_init(void) {
  WSADATA wsa;
  return WSAStartup(MAKEWORD(2, 2), &wsa) == 0 ? 0 : -1;
}

/* Socket UDP liée à 127.0.0.1 et connectée à elle-même : ce qu'on y envoie
 * revient sur la même socket, que WSAPoll() sait surveiller. */
int wake_open(int fds[2]) {
  SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == INVALID_SOCKET) return -1;
  struct sockaddr_in a = {0};
  int alen = sizeof a;
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (bind(s, (struct sockaddr *)&a, sizeof a) != 0 || getsockname(s, (struct sockaddr *)&a, &alen) != 0 ||
      connect(s, (struct sockaddr *)&a, sizeof a) != 0) {
    closesocket(s);
    return -1;
  }
  u_long nb = 1;
  ioctlsocket(s, FIONBIO, &nb);
  fds[0] = fds[1] = (int)s;
  return 0;
}

void wake_signal(int fd) { send((SOCKET)fd, "w", 1, 0); }

void wake_drain(int fd) {
  char buf[64];
  while (recv((SOCKET)fd, buf, sizeof buf, 0) > 0) {
  }
}

#else

int net_global_init(void) { return 0; }

int wake_open(int fds[2]) {
  if (pipe(fds) != 0) return -1;
  for (int i = 0; i < 2; i++) fcntl(fds[i], F_SETFL, fcntl(fds[i], F_GETFL) | O_NONBLOCK);
  return 0;
}

void wake_signal(int fd) {
  char c = 1;
  (void)!write(fd, &c, 1);
}

void wake_drain(int fd) {
  char buf[64];
  while (read(fd, buf, sizeof buf) > 0) {
  }
}

#endif

void tls_global_init(void) {
  OPENSSL_init_ssl(OPENSSL_INIT_LOAD_SSL_STRINGS | OPENSSL_INIT_LOAD_CRYPTO_STRINGS, NULL);
}

const char *tls_last_error(void) {
  static __thread char buf[256];
  unsigned long e = ERR_get_error();
  if (e == 0) return "aucune erreur OpenSSL";
  ERR_error_string_n(e, buf, sizeof buf);
  ERR_clear_error();
  return buf;
}

static void common_ctx_setup(SSL_CTX *ctx) {
  SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
  SSL_CTX_set_options(ctx, SSL_OP_NO_COMPRESSION | SSL_OP_NO_RENEGOTIATION);
  /* Écritures partielles + tampon mobile : indispensable en mode non bloquant. */
  SSL_CTX_set_mode(ctx, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
  /* Pas de relance automatique : un SSL_read ne bloque jamais sur des
   * messages TLS internes (tickets de session TLS 1.3). */
  SSL_CTX_clear_mode(ctx, SSL_MODE_AUTO_RETRY);
}

SSL_CTX *tls_server_ctx(const char *cert_file, const char *key_file) {
  SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
  if (!ctx) return NULL;
  common_ctx_setup(ctx);
  SSL_CTX_set_num_tickets(ctx, 0); /* pas de reprise de session nécessaire */
  if (SSL_CTX_use_certificate_chain_file(ctx, cert_file) != 1 ||
      SSL_CTX_use_PrivateKey_file(ctx, key_file, SSL_FILETYPE_PEM) != 1 ||
      SSL_CTX_check_private_key(ctx) != 1) {
    log_error("TLS: certificat/clé invalides (%s, %s): %s", cert_file, key_file, tls_last_error());
    SSL_CTX_free(ctx);
    return NULL;
  }
  return ctx;
}

SSL_CTX *tls_client_ctx(const char *ca_file) {
  SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
  if (!ctx) return NULL;
  common_ctx_setup(ctx);
  if (SSL_CTX_load_verify_locations(ctx, ca_file, NULL) != 1) {
    log_error("TLS: impossible de charger la CA %s: %s", ca_file, tls_last_error());
    SSL_CTX_free(ctx);
    return NULL;
  }
  SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
  return ctx;
}

#ifdef _WIN32

int set_nonblocking(int fd) {
  u_long on = 1;
  return ioctlsocket((SOCKET)fd, FIONBIO, &on) == 0 ? 0 : -1;
}

static int set_blocking(int fd) {
  u_long off = 0;
  return ioctlsocket((SOCKET)fd, FIONBIO, &off) == 0 ? 0 : -1;
}

int set_io_timeout(int fd, int timeout_ms) {
  DWORD tv = (DWORD)timeout_ms; /* Windows : millisecondes dans un DWORD */
  if (setsockopt((SOCKET)fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof tv) != 0) return -1;
  return setsockopt((SOCKET)fd, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof tv);
}

#else

int set_nonblocking(int fd) {
  int fl = fcntl(fd, F_GETFL, 0);
  if (fl < 0) return -1;
  return fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static int set_blocking(int fd) {
  int fl = fcntl(fd, F_GETFL, 0);
  if (fl < 0) return -1;
  return fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);
}

int set_io_timeout(int fd, int timeout_ms) {
  struct timeval tv = {timeout_ms / 1000, (timeout_ms % 1000) * 1000};
  if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) < 0) return -1;
  return setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
}

#endif

int tcp_listen(const char *bind_addr, int port) {
  char portstr[16];
  snprintf(portstr, sizeof portstr, "%d", port);
  struct addrinfo hints = {0}, *res = NULL;
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_flags = AI_PASSIVE | AI_NUMERICHOST;
  int rc = getaddrinfo(bind_addr, portstr, &hints, &res);
  if (rc != 0) {
    log_error("adresse d'écoute invalide '%s': %s", bind_addr, gai_strerror(rc));
    return -1;
  }
  int fd = (int)socket(res->ai_family, res->ai_socktype, res->ai_protocol);
  if (fd < 0) {
    freeaddrinfo(res);
    return -1;
  }
  int one = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const void *)&one, sizeof one);
  if (bind(fd, res->ai_addr, (int)res->ai_addrlen) < 0 || listen(fd, 64) < 0) {
    log_error("bind/listen %s:%d: %s", bind_addr, port, strerror(errno));
    sock_close(fd);
    freeaddrinfo(res);
    return -1;
  }
  freeaddrinfo(res);
  set_nonblocking(fd);
  return fd;
}

int tcp_connect(const char *host, int port, int timeout_ms) {
  char portstr[16];
  snprintf(portstr, sizeof portstr, "%d", port);
  struct addrinfo hints = {0}, *res = NULL, *ai;
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  if (getaddrinfo(host, portstr, &hints, &res) != 0) return -1;

  int fd = -1;
  for (ai = res; ai; ai = ai->ai_next) {
    fd = (int)socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (fd < 0) continue;
    set_nonblocking(fd);
    int rc = connect(fd, ai->ai_addr, (int)ai->ai_addrlen);
#ifdef _WIN32
    /* WSAPoll ne signale pas toujours un échec de connexion : select(). */
    if (rc != 0 && WSAGetLastError() == WSAEWOULDBLOCK) {
      fd_set wr, ex;
      FD_ZERO(&wr);
      FD_ZERO(&ex);
      FD_SET((SOCKET)fd, &wr);
      FD_SET((SOCKET)fd, &ex);
      struct timeval tv = {timeout_ms / 1000, (timeout_ms % 1000) * 1000};
      rc = (select(0, NULL, &wr, &ex, &tv) == 1 && FD_ISSET((SOCKET)fd, &wr)) ? 0 : -1;
    }
#else
    if (rc < 0 && errno == EINPROGRESS) {
      struct pollfd p = {fd, POLLOUT, 0};
      if (poll(&p, 1, timeout_ms) == 1) {
        int err = 0;
        socklen_t len = sizeof err;
        getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len);
        rc = err == 0 ? 0 : -1;
      } else {
        rc = -1;
      }
    }
#endif
    if (rc == 0) break;
    sock_close(fd);
    fd = -1;
  }
  freeaddrinfo(res);
  if (fd >= 0) {
    set_blocking(fd);
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const void *)&one, sizeof one);
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, (const void *)&one, sizeof one);
  }
  return fd;
}

void peer_ip(int fd, char *out, size_t outlen) {
  struct sockaddr_storage ss;
  socklen_t len = sizeof ss;
  snprintf(out, outlen, "?");
  if (getpeername(fd, (struct sockaddr *)&ss, &len) != 0) return;
  if (ss.ss_family == AF_INET) {
    inet_ntop(AF_INET, &((struct sockaddr_in *)&ss)->sin_addr, out, (socklen_t)outlen);
  } else if (ss.ss_family == AF_INET6) {
    struct sockaddr_in6 *s6 = (struct sockaddr_in6 *)&ss;
    if (IN6_IS_ADDR_V4MAPPED(&s6->sin6_addr)) {
      inet_ntop(AF_INET, &s6->sin6_addr.s6_addr[12], out, (socklen_t)outlen);
    } else {
      inet_ntop(AF_INET6, &s6->sin6_addr, out, (socklen_t)outlen);
    }
  }
}
