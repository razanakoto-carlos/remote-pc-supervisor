#include "security.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void to_hex(const unsigned char *in, size_t n, char *out) {
  static const char hx[] = "0123456789abcdef";
  for (size_t i = 0; i < n; i++) {
    out[2 * i] = hx[in[i] >> 4];
    out[2 * i + 1] = hx[in[i] & 15];
  }
  out[2 * n] = '\0';
}

static int from_hex(const char *in, unsigned char *out, size_t maxout) {
  size_t n = strlen(in);
  if (n % 2 || n / 2 > maxout) return -1;
  for (size_t i = 0; i < n / 2; i++) {
    unsigned v;
    if (sscanf(in + 2 * i, "%2x", &v) != 1) return -1;
    out[i] = (unsigned char)v;
  }
  return (int)(n / 2);
}

int random_hex(char *out, size_t nbytes) {
  unsigned char buf[64];
  if (nbytes > sizeof buf) return -1;
  if (RAND_bytes(buf, (int)nbytes) != 1) return -1;
  to_hex(buf, nbytes, out);
  OPENSSL_cleanse(buf, sizeof buf);
  return 0;
}

void sha256_hex(const void *data, size_t len, char out[65]) {
  unsigned char md[32];
  unsigned int mdlen = 0;
  EVP_Digest(data, len, md, &mdlen, EVP_sha256(), NULL);
  to_hex(md, 32, out);
}

int ct_streq(const char *a, const char *b) {
  size_t la = strlen(a), lb = strlen(b);
  if (la != lb) return 0;
  return CRYPTO_memcmp(a, b, la) == 0;
}

int password_hash(const char *password, char *out, size_t outlen) {
  unsigned char salt[16], dk[32];
  char salt_hex[33], dk_hex[65];
  if (RAND_bytes(salt, sizeof salt) != 1) return -1;
  if (PKCS5_PBKDF2_HMAC(password, (int)strlen(password), salt, sizeof salt, PBKDF2_ITERATIONS,
                        EVP_sha256(), sizeof dk, dk) != 1)
    return -1;
  to_hex(salt, sizeof salt, salt_hex);
  to_hex(dk, sizeof dk, dk_hex);
  OPENSSL_cleanse(dk, sizeof dk);
  int n = snprintf(out, outlen, "pbkdf2_sha256$%d$%s$%s", PBKDF2_ITERATIONS, salt_hex, dk_hex);
  return (n > 0 && (size_t)n < outlen) ? 0 : -1;
}

int password_verify(const char *password, const char *stored) {
  char copy[PWD_HASH_MAX];
  if (strlen(stored) >= sizeof copy) return 0;
  strcpy(copy, stored);

  char *save = NULL;
  char *algo = strtok_r(copy, "$", &save);
  char *iter_s = strtok_r(NULL, "$", &save);
  char *salt_hex = strtok_r(NULL, "$", &save);
  char *dk_hex = strtok_r(NULL, "$", &save);
  if (!algo || !iter_s || !salt_hex || !dk_hex || strcmp(algo, "pbkdf2_sha256") != 0) return 0;

  int iter = atoi(iter_s);
  unsigned char salt[64], expected[64], dk[64];
  int slen = from_hex(salt_hex, salt, sizeof salt);
  int dlen = from_hex(dk_hex, expected, sizeof expected);
  if (iter < 1000 || slen <= 0 || dlen <= 0) return 0;

  if (PKCS5_PBKDF2_HMAC(password, (int)strlen(password), salt, slen, iter, EVP_sha256(), dlen,
                        dk) != 1)
    return 0;
  int ok = CRYPTO_memcmp(dk, expected, (size_t)dlen) == 0;
  OPENSSL_cleanse(dk, sizeof dk);
  return ok;
}

int valid_ident(const char *s, size_t maxlen) {
  size_t n = 0;
  if (!s || !*s) return 0;
  for (; s[n]; n++) {
    char ch = s[n];
    int ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
             ch == '.' || ch == '_' || ch == '-';
    if (!ok || n >= maxlen) return 0;
  }
  return 1;
}
