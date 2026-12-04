/*
 * input.h - Injection des événements souris/clavier (extension X11 XTest).
 * N'est appelée par remote.c que si l'utilisateur a autorisé le contrôle.
 */
#ifndef AG_INPUT_H
#define AG_INPUT_H

#include "cJSON.h"
#include "capture.h"

int input_available(capture_t *cap);

/* Événement nettoyé par le serveur : {kind, x, y, button, dy, key, code}. */
int input_apply(capture_t *cap, const cJSON *ev);

/* Relâche toutes les touches/boutons encore enfoncés (fin de session). */
void input_release_all(capture_t *cap);

#endif
