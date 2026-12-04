/*
 * capture.h - Capture de l'écran (X11, extension MIT-SHM) et compression JPEG
 * (TurboJPEG). Sans X11 à la compilation, capture_open() renvoie NULL et
 * l'agent refuse les demandes d'assistance.
 *
 * Utilisée uniquement par le thread réseau de l'agent.
 */
#ifndef AG_CAPTURE_H
#define AG_CAPTURE_H

#include <stddef.h>

typedef struct capture capture_t;

capture_t *capture_open(void); /* écran désigné par $DISPLAY */
void capture_close(capture_t *c);
void capture_size(capture_t *c, int *w, int *h);

/* Forcer l'envoi de la prochaine image même si l'écran n'a pas changé. */
void capture_reset(capture_t *c);

/* Capture + compression. 1 = nouvelle image (*jpeg à libérer via
 * capture_free_jpeg), 0 = écran inchangé, -1 = erreur. */
int capture_grab_jpeg(capture_t *c, int quality, unsigned char **jpeg, unsigned long *len);
void capture_free_jpeg(unsigned char *jpeg);

/* Display X11 (pour l'injection des entrées), NULL sans X11. */
void *capture_display(capture_t *c);

#endif
