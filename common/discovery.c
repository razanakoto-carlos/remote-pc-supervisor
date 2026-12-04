#include "discovery.h"

#include "compat.h"

#ifndef _WIN32
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "log.h"
#include "net_tls.h"

/* Demande volontairement plus longue que la réponse (64 octets, complétée). */
#define REQ_PREFIX "SUPERVISION-DISCOVER/1"
#define REQ_LEN    64
#define REP_PREFIX "SUPERVISION-HERE/1 "

static int udp_socket(void) {
  int fd = (int)socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (fd < 0) return -1;
  set_nonblocking(fd);
  return fd;
}

/* ------------------------------------------------------------------ */
/* Serveur                                                             */
/* ------------------------------------------------------------------ */

int discovery_responder_open(int port) {
  int fd = udp_socket();
  if (fd < 0) return -1;
  int one = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const void *)&one, sizeof one);
  struct sockaddr_in a = {0};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  a.sin_port = htons((unsigned short)port);
  if (bind(fd, (struct sockaddr *)&a, sizeof a) != 0) {
    sock_close(fd);
    return -1;
  }
  return fd;
}

void discovery_respond(int fd, int tcp_port) {
  char buf[REQ_LEN + 1];
  for (;;) {
    struct sockaddr_in from;
    socklen_t flen = sizeof from;
    int n = (int)recvfrom(fd, buf, REQ_LEN, 0, (struct sockaddr *)&from, &flen);
    if (n < 0) return; /* plus rien à lire */
    if (n != REQ_LEN || memcmp(buf, REQ_PREFIX, strlen(REQ_PREFIX)) != 0) continue;
    char rep[48];
    int len = snprintf(rep, sizeof rep, REP_PREFIX "%d", tcp_port);
    sendto(fd, rep, len, 0, (struct sockaddr *)&from, flen);
    char ip[INET_ADDRSTRLEN] = "?";
    inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
    log_debug("découverte : réponse envoyée à %s", ip);
  }
}

void discovery_close(int fd) {
  if (fd >= 0) sock_close(fd);
}

/* ------------------------------------------------------------------ */
/* Agent                                                               */
/* ------------------------------------------------------------------ */

static int64_t now_ms(void) {
#ifdef _WIN32
  return (int64_t)GetTickCount64();
#else
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
#endif
}

int discovery_find(int udp_port, int timeout_ms, discovered_t *out, int max) {
  int fd = udp_socket();
  if (fd < 0) return 0;
  int one = 1;
  setsockopt(fd, SOL_SOCKET, SO_BROADCAST, (const void *)&one, sizeof one);

  char req[REQ_LEN];
  memset(req, ' ', sizeof req);
  memcpy(req, REQ_PREFIX, strlen(REQ_PREFIX));
  struct sockaddr_in to = {0};
  to.sin_family = AF_INET;
  to.sin_addr.s_addr = htonl(INADDR_BROADCAST); /* 255.255.255.255 : tout le réseau local */
  to.sin_port = htons((unsigned short)udp_port);

  int found = 0;
  int64_t end = now_ms() + timeout_ms;
  /* Trois envois espacés : un datagramme UDP peut se perdre (Wi-Fi). */
  for (int attempt = 0; attempt < 3 && found == 0; attempt++) {
    sendto(fd, req, sizeof req, 0, (struct sockaddr *)&to, sizeof to);
    int64_t slice_end = now_ms() + timeout_ms / 3;
    if (slice_end > end) slice_end = end;
    for (;;) {
      int left = (int)(slice_end - now_ms());
      if (left <= 0) break;
      struct pollfd p = {fd, POLLIN, 0};
      if (poll(&p, 1, left) <= 0) continue;
      char buf[64];
      struct sockaddr_in from;
      socklen_t flen = sizeof from;
      int n = (int)recvfrom(fd, buf, sizeof buf - 1, 0, (struct sockaddr *)&from, &flen);
      if (n <= 0) continue;
      buf[n] = '\0';
      if (strncmp(buf, REP_PREFIX, strlen(REP_PREFIX)) != 0) continue;
      int port = atoi(buf + strlen(REP_PREFIX));
      if (port <= 0 || port > 65535) continue;
      char ip[INET_ADDRSTRLEN];
      if (!inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip)) continue;
      int dup = 0;
      for (int i = 0; i < found; i++)
        if (!strcmp(out[i].ip, ip)) dup = 1;
      if (dup || found >= max) continue;
      snprintf(out[found].ip, sizeof out[found].ip, "%s", ip);
      out[found].port = port;
      found++;
    }
  }
  sock_close(fd);
  return found;
}
