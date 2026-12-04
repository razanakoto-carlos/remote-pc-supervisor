/*
 * net_tls.h - Sockets TCP/IP et contextes TLS (OpenSSL).
 */
#ifndef SUP_NET_TLS_H
#define SUP_NET_TLS_H

#include <openssl/ssl.h>
#include <stddef.h>

void tls_global_init(void);

/* Contexte serveur : TLS >= 1.2, certificat + clé PEM. */
SSL_CTX *tls_server_ctx(const char *cert_file, const char *key_file);

/* Contexte client : TLS >= 1.2, vérification obligatoire du certificat
 * serveur contre la CA locale (épinglage de la CA du projet). */
SSL_CTX *tls_client_ctx(const char *ca_file);

/* Dernière erreur OpenSSL sous forme de texte (tampon statique par thread). */
const char *tls_last_error(void);

/* Socket d'écoute non bloquante. bind_addr peut valoir "0.0.0.0" ou "::". */
int tcp_listen(const char *bind_addr, int port);

/* Connexion TCP bloquante avec délai (ms). Retourne le descripteur ou -1. */
int tcp_connect(const char *host, int port, int timeout_ms);

int set_nonblocking(int fd);
int set_io_timeout(int fd, int timeout_ms); /* 0 = pas de délai */

/* Adresse IP du pair, en texte. */
void peer_ip(int fd, char *out, size_t outlen);

#endif
