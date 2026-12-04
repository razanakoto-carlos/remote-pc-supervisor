/*
 * kvconf.h - Lecture de fichiers de configuration "clé = valeur".
 * Les lignes vides et celles commençant par '#' sont ignorées.
 */
#ifndef SUP_KVCONF_H
#define SUP_KVCONF_H

#include <stddef.h>

typedef void (*kv_cb)(const char *key, const char *value, void *ud);

/* Retourne 0 si le fichier a été lu, -1 sinon. */
int kv_parse_file(const char *path, kv_cb cb, void *ud);

/* Copie sûre (toujours terminée par '\0'). */
void str_copy(char *dst, size_t dstlen, const char *src);

#endif
