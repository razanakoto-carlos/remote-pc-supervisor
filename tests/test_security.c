/*
 * Tests unitaires des primitives de sécurité.
 */
#include <stdio.h>
#include <string.h>

#include "security.h"

static int failures = 0;
#define CHECK(cond)                                                    \
  do {                                                                 \
    if (!(cond)) {                                                     \
      fprintf(stderr, "  ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #cond); \
      failures++;                                                      \
    }                                                                  \
  } while (0)

int main(void) {
  printf("test_security\n");

  /* Hachage de mot de passe : sel aléatoire, vérification, rejet. */
  char h1[PWD_HASH_MAX], h2[PWD_HASH_MAX];
  CHECK(password_hash("correct horse battery", h1, sizeof h1) == 0);
  CHECK(password_hash("correct horse battery", h2, sizeof h2) == 0);
  CHECK(strncmp(h1, "pbkdf2_sha256$", 14) == 0);
  CHECK(strcmp(h1, h2) != 0); /* sels différents */
  CHECK(password_verify("correct horse battery", h1) == 1);
  CHECK(password_verify("correct horse batterY", h1) == 0);
  CHECK(password_verify("", h1) == 0);
  CHECK(password_verify("x", "n'importe quoi") == 0);
  CHECK(password_verify("x", "pbkdf2_sha256$10$zz$zz") == 0);
  printf("  mots de passe PBKDF2 : OK\n");

  /* SHA-256 (vecteur connu). */
  char d[65];
  sha256_hex("abc", 3, d);
  CHECK(strcmp(d, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);
  printf("  SHA-256 : OK\n");

  /* Jetons aléatoires. */
  char t1[65], t2[65];
  CHECK(random_hex(t1, 32) == 0 && random_hex(t2, 32) == 0);
  CHECK(strlen(t1) == 64 && strcmp(t1, t2) != 0);
  CHECK(ct_streq(t1, t1) && !ct_streq(t1, t2) && !ct_streq("abc", "abcd"));
  printf("  jetons et comparaison en temps constant : OK\n");

  /* Identifiants. */
  CHECK(valid_ident("poste-01", 63) && valid_ident("a.b_c", 63));
  CHECK(!valid_ident("", 63) && !valid_ident("a b", 63) && !valid_ident("../etc", 63));
  CHECK(!valid_ident("x'; DROP TABLE", 63) && !valid_ident("abcdef", 5) && valid_ident("abcde", 5));
  printf("  validation des identifiants : OK\n");

  if (failures) {
    fprintf(stderr, "%d échec(s)\n", failures);
    return 1;
  }
  printf("  => tout est OK\n");
  return 0;
}
