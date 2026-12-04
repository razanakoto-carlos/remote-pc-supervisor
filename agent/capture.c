#include "capture.h"

#include <stdint.h>
#include <stdlib.h>

#include "log.h"

#ifdef HAVE_X11

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <turbojpeg.h>

struct capture {
  Display *dpy;
  Window root;
  int w, h;
  int use_shm;
  XShmSegmentInfo shm;
  XImage *img;
  tjhandle tj;
  uint64_t last_hash;
  int have_hash;
};

/* Sans ce gestionnaire, une erreur X11 terminerait tout le processus. */
static int x_error_handler(Display *d, XErrorEvent *e) {
  char msg[128];
  XGetErrorText(d, e->error_code, msg, sizeof msg);
  log_warn("X11 : %s (requête %d)", msg, e->request_code);
  return 0;
}

static void free_image(capture_t *c) {
  if (!c->img) return;
  if (c->use_shm) {
    XShmDetach(c->dpy, &c->shm);
    XDestroyImage(c->img);
    shmdt(c->shm.shmaddr);
    shmctl(c->shm.shmid, IPC_RMID, NULL);
  } else {
    XDestroyImage(c->img);
  }
  c->img = NULL;
}

static int alloc_image(capture_t *c) {
  int scr = DefaultScreen(c->dpy);
  XWindowAttributes wa;
  XGetWindowAttributes(c->dpy, c->root, &wa);
  c->w = wa.width;
  c->h = wa.height;

  c->use_shm = XShmQueryExtension(c->dpy);
  if (c->use_shm) {
    c->img = XShmCreateImage(c->dpy, DefaultVisual(c->dpy, scr), (unsigned)DefaultDepth(c->dpy, scr), ZPixmap,
                             NULL, &c->shm, (unsigned)c->w, (unsigned)c->h);
    if (c->img) {
      c->shm.shmid = shmget(IPC_PRIVATE, (size_t)c->img->bytes_per_line * (size_t)c->h, IPC_CREAT | 0600);
      c->shm.shmaddr = c->img->data = c->shm.shmid >= 0 ? shmat(c->shm.shmid, NULL, 0) : (char *)-1;
      c->shm.readOnly = False;
      if (c->shm.shmaddr == (char *)-1 || !XShmAttach(c->dpy, &c->shm)) {
        if (c->shm.shmid >= 0) shmctl(c->shm.shmid, IPC_RMID, NULL);
        c->img->data = NULL;
        XDestroyImage(c->img);
        c->img = NULL;
      }
      XSync(c->dpy, False);
    }
    if (!c->img) {
      log_warn("MIT-SHM indisponible, capture plus lente via XGetImage");
      c->use_shm = 0;
    }
  }
  return 0;
}

capture_t *capture_open(void) {
  capture_t *c = calloc(1, sizeof *c);
  if (!c) return NULL;
  XSetErrorHandler(x_error_handler);
  c->dpy = XOpenDisplay(NULL);
  if (!c->dpy) {
    log_warn("capture : impossible d'ouvrir l'écran X11 (DISPLAY non défini ou session Wayland native)");
    free(c);
    return NULL;
  }
  int scr = DefaultScreen(c->dpy);
  if (DefaultDepth(c->dpy, scr) < 24) {
    log_warn("capture : profondeur de couleur %d non gérée (24/32 requis)", DefaultDepth(c->dpy, scr));
    XCloseDisplay(c->dpy);
    free(c);
    return NULL;
  }
  c->root = RootWindow(c->dpy, scr);
  alloc_image(c);
  c->tj = tjInitCompress();
  if (!c->tj) {
    capture_close(c);
    return NULL;
  }
  log_info("capture X11 prête : %dx%d (%s)", c->w, c->h, c->use_shm ? "MIT-SHM" : "XGetImage");
  return c;
}

void capture_close(capture_t *c) {
  if (!c) return;
  free_image(c);
  if (c->tj) tjDestroy(c->tj);
  if (c->dpy) XCloseDisplay(c->dpy);
  free(c);
}

void capture_size(capture_t *c, int *w, int *h) {
  *w = c->w;
  *h = c->h;
}

void capture_reset(capture_t *c) { c->have_hash = 0; }

void *capture_display(capture_t *c) { return c ? c->dpy : NULL; }

/* FNV-1a 64 bits : détecte un écran inchangé sans rien envoyer. */
static uint64_t hash_pixels(const XImage *img, int h) {
  const uint64_t *p = (const uint64_t *)img->data;
  size_t n = (size_t)img->bytes_per_line * (size_t)h / 8;
  uint64_t x = 1469598103934665603ULL;
  for (size_t i = 0; i < n; i++) x = (x ^ p[i]) * 1099511628211ULL;
  return x;
}

int capture_grab_jpeg(capture_t *c, int quality, unsigned char **jpeg, unsigned long *len) {
  /* Changement de résolution (xrandr) : on réalloue. */
  XWindowAttributes wa;
  XGetWindowAttributes(c->dpy, c->root, &wa);
  if (wa.width != c->w || wa.height != c->h) {
    free_image(c);
    alloc_image(c);
    c->have_hash = 0;
  }

  XImage *img = NULL;
  if (c->use_shm) {
    if (!XShmGetImage(c->dpy, c->root, c->img, 0, 0, AllPlanes)) return -1;
    img = c->img;
  } else {
    img = XGetImage(c->dpy, c->root, 0, 0, (unsigned)c->w, (unsigned)c->h, AllPlanes, ZPixmap);
    if (!img) return -1;
  }

  int rc = 0;
  uint64_t hsh = hash_pixels(img, c->h);
  if (c->have_hash && hsh == c->last_hash) goto done;
  c->last_hash = hsh;
  c->have_hash = 1;

  if (img->bits_per_pixel != 32) {
    rc = -1;
    goto done;
  }
  /* Ordre des octets en mémoire. Cas courant (PC, little-endian, pixel
   * 0x00RRGGBB) : B,G,R,X => TJPF_BGRX. */
  int lsb = img->byte_order == LSBFirst;
  int pf;
  if (img->red_mask == 0xff0000) pf = lsb ? TJPF_BGRX : TJPF_XRGB;
  else pf = lsb ? TJPF_RGBX : TJPF_XBGR;

  *jpeg = NULL;
  *len = 0;
  if (tjCompress2(c->tj, (unsigned char *)img->data, c->w, img->bytes_per_line, c->h, pf, jpeg, len,
                  TJSAMP_420, quality, TJFLAG_FASTDCT) != 0) {
    log_warn("TurboJPEG : %s", tjGetErrorStr2(c->tj));
    rc = -1;
  } else {
    rc = 1;
  }

done:
  if (!c->use_shm) XDestroyImage(img);
  return rc;
}

void capture_free_jpeg(unsigned char *jpeg) { tjFree(jpeg); }

#else /* !HAVE_X11 : agent compilé sans capture d'écran */

capture_t *capture_open(void) {
  log_warn("agent compilé sans X11/TurboJPEG : assistance à distance indisponible");
  return NULL;
}
void capture_close(capture_t *c) { (void)c; }
void capture_size(capture_t *c, int *w, int *h) {
  (void)c;
  *w = *h = 0;
}
void capture_reset(capture_t *c) { (void)c; }
int capture_grab_jpeg(capture_t *c, int q, unsigned char **j, unsigned long *l) {
  (void)c, (void)q, (void)j, (void)l;
  return -1;
}
void capture_free_jpeg(unsigned char *jpeg) { (void)jpeg; }
void *capture_display(capture_t *c) {
  (void)c;
  return NULL;
}

#endif
