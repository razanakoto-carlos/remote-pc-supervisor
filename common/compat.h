/*
 * compat.h - Petite couche de portabilité Linux / Windows pour les sockets.
 *
 * Le code réseau commun (net_tls.c, conn.c) et le thread réseau de l'agent
 * utilisent ces noms au lieu des appels POSIX directs :
 *
 *   sock_read / sock_write / sock_close   read / write / close   | recv / send / closesocket
 *   sock_errno()                          errno                  | WSAGetLastError()
 *   poll()                                poll                   | WSAPoll
 *
 * Sous Windows, poll() ne fonctionne que sur des sockets : le « tube de réveil »
 * du thread réseau est donc une socket UDP connectée à elle-même (wake_*).
 */
#ifndef SUP_COMPAT_H
#define SUP_COMPAT_H

#include <stddef.h>

#ifdef _WIN32

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <sys/types.h>

#define poll(fds, n, timeout) WSAPoll((fds), (ULONG)(n), (timeout))

#define SOCK_EAGAIN      WSAEWOULDBLOCK
#define SOCK_EWOULDBLOCK WSAEWOULDBLOCK
#define SOCK_EINTR       WSAEINTR

static inline int sock_errno(void) { return WSAGetLastError(); }
static inline int sock_close(int fd) { return closesocket((SOCKET)fd); }
static inline ssize_t sock_read(int fd, void *buf, size_t n) { return recv((SOCKET)fd, (char *)buf, (int)n, 0); }
static inline ssize_t sock_write(int fd, const void *buf, size_t n) {
  return send((SOCKET)fd, (const char *)buf, (int)n, 0);
}

#else /* POSIX */

#include <errno.h>
#include <poll.h>
#include <unistd.h>

#define SOCK_EAGAIN      EAGAIN
#define SOCK_EWOULDBLOCK EWOULDBLOCK
#define SOCK_EINTR       EINTR

static inline int sock_errno(void) { return errno; }
static inline int sock_close(int fd) { return close(fd); }
static inline ssize_t sock_read(int fd, void *buf, size_t n) { return read(fd, buf, n); }
static inline ssize_t sock_write(int fd, const void *buf, size_t n) { return write(fd, buf, n); }

#endif

/* Initialisation réseau du processus (WSAStartup sous Windows, rien ailleurs). */
int net_global_init(void);

/* Canal de réveil d'une boucle poll() depuis un autre thread.
 * fds[0] se surveille avec POLLIN, wake_signal(fds[1]) le déclenche. */
int wake_open(int fds[2]);
void wake_signal(int fd);
void wake_drain(int fd);

#endif
