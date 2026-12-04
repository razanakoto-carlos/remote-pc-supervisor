/*
 * security.h - Primitives de sécurité (OpenSSL libcrypto).
 */
#ifndef SUP_SECURITY_H
#define SUP_SECURITY_H

#include <stddef.h>

#define PWD_HASH_MAX 160
#define PBKDF2_ITERATIONS 200000

/* Remplit out avec nbytes aléatoires encodés en hexadécimal (out >= 2*nbytes+1). */
int random_hex(char *out, size_t nbytes);

/* SHA-256 en hexadécimal (out >= 65 octets). */
void sha256_hex(const void *data, size_t len, char out[65]);

/* Comparaison en temps constant de deux chaînes (évite les attaques temporelles). */
int ct_streq(const char *a, const char *b);

/* Hachage de mot de passe : "pbkdf2_sha256$<iter>$<sel hex>$<hash hex>". */
int password_hash(const char *password, char *out, size_t outlen);
int password_verify(const char *password, const char *stored); /* 1 = OK */

/* Identifiant sûr : [A-Za-z0-9._-], 1 à maxlen caractères. */
int valid_ident(const char *s, size_t maxlen);

#endif
