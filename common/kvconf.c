#include "kvconf.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static char *trim(char *s) {
  while (isspace((unsigned char)*s)) s++;
  char *e = s + strlen(s);
  while (e > s && isspace((unsigned char)e[-1])) *--e = '\0';
  return s;
}

int kv_parse_file(const char *path, kv_cb cb, void *ud) {
  FILE *f = fopen(path, "r");
  if (!f) return -1;
  char line[1024];
  int first = 1;
  while (fgets(line, sizeof line, f)) {
    char *s = line;
    /* Marque UTF-8 (BOM) ajoutée par certains éditeurs Windows (Bloc-notes). */
    if (first && !strncmp(s, "\xEF\xBB\xBF", 3)) s += 3;
    first = 0;
    s = trim(s);
    if (*s == '\0' || *s == '#') continue;
    char *eq = strchr(s, '=');
    if (!eq) continue;
    *eq = '\0';
    /* Commentaire en fin de ligne : « valeur   # commentaire » */
    char *v = eq + 1;
    for (char *p = v; *p; p++) {
      if (*p == '#' && p > v && isspace((unsigned char)p[-1])) {
        *p = '\0';
        break;
      }
    }
    cb(trim(s), trim(v), ud);
  }
  fclose(f);
  return 0;
}

void str_copy(char *dst, size_t dstlen, const char *src) {
  if (dstlen == 0) return;
  if (!src) src = "";
  size_t n = strlen(src);
  if (n >= dstlen) n = dstlen - 1;
  memcpy(dst, src, n);
  dst[n] = '\0';
}
