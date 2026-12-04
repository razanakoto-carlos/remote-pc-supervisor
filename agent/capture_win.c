/*
 * capture_win.c - Capture de l'écran principal sous Windows (GDI) et
 * compression JPEG (libjpeg-turbo, interface libjpeg classique).
 *
 * Même interface que capture.c (X11). L'image est copiée par BitBlt dans une
 * DIB 32 bits (octets B,G,R,X), puis le curseur est dessiné par-dessus :
 * contrairement à XGetImage, l'administrateur voit donc le pointeur du poste.
 *
 * Limites : écran principal uniquement ; le bureau sécurisé (UAC, écran de
 * verrouillage) n'est pas capturable par un programme utilisateur.
 */
#ifdef _WIN32

#include "capture.h"

#include <windows.h>

#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Sous Windows, jconfig.h de libjpeg définit « boolean » comme unsigned char,
 * exactement comme windows.h : les deux s'accordent, rien à renommer. */
#include <jpeglib.h>

#include "log.h"

struct capture {
  HDC screen, mem;
  HBITMAP bmp;
  HGDIOBJ old;
  uint8_t *bits; /* w*h*4 octets, ligne du haut en premier */
  int w, h;
  uint64_t last_hash;
  int have_hash;
  int blt_failed; /* évite de répéter l'avertissement à chaque image */
};

/* libjpeg termine le processus en cas d'erreur : on revient par longjmp. */
typedef struct {
  struct jpeg_error_mgr pub;
  jmp_buf env;
} jerr_t;

static void jpeg_on_error(j_common_ptr ci) {
  char msg[JMSG_LENGTH_MAX];
  ci->err->format_message(ci, msg);
  log_warn("JPEG : %s", msg);
  longjmp(((jerr_t *)ci->err)->env, 1);
}

static void free_bitmap(capture_t *c) {
  if (c->mem && c->old) SelectObject(c->mem, c->old);
  if (c->bmp) DeleteObject(c->bmp);
  c->bmp = NULL;
  c->old = NULL;
  c->bits = NULL;
}

static int alloc_bitmap(capture_t *c) {
  c->w = GetSystemMetrics(SM_CXSCREEN);
  c->h = GetSystemMetrics(SM_CYSCREEN);
  if (c->w <= 0 || c->h <= 0) return -1;
  BITMAPINFO bi = {0};
  bi.bmiHeader.biSize = sizeof bi.bmiHeader;
  bi.bmiHeader.biWidth = c->w;
  bi.bmiHeader.biHeight = -c->h; /* négatif : de haut en bas, comme le JPEG */
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  void *bits = NULL;
  c->bmp = CreateDIBSection(c->screen, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
  if (!c->bmp) return -1;
  c->bits = bits;
  c->old = SelectObject(c->mem, c->bmp);
  return 0;
}

capture_t *capture_open(void) {
  capture_t *c = calloc(1, sizeof *c);
  if (!c) return NULL;
  c->screen = GetDC(NULL);
  c->mem = c->screen ? CreateCompatibleDC(c->screen) : NULL;
  if (!c->mem || alloc_bitmap(c) != 0) {
    log_warn("capture : impossible d'accéder à l'écran (session sans bureau ?)");
    capture_close(c);
    return NULL;
  }
  log_info("capture Windows prête : %dx%d (GDI)", c->w, c->h);
  return c;
}

void capture_close(capture_t *c) {
  if (!c) return;
  free_bitmap(c);
  if (c->mem) DeleteDC(c->mem);
  if (c->screen) ReleaseDC(NULL, c->screen);
  free(c);
}

void capture_size(capture_t *c, int *w, int *h) {
  *w = c->w;
  *h = c->h;
}

void capture_reset(capture_t *c) { c->have_hash = 0; }

void *capture_display(capture_t *c) {
  (void)c;
  return NULL; /* utilisé seulement par l'injection X11 */
}

static void draw_cursor(capture_t *c) {
  CURSORINFO ci = {.cbSize = sizeof ci};
  if (!GetCursorInfo(&ci) || !(ci.flags & CURSOR_SHOWING) || !ci.hCursor) return;
  ICONINFO ii;
  if (!GetIconInfo(ci.hCursor, &ii)) return;
  DrawIconEx(c->mem, ci.ptScreenPos.x - (int)ii.xHotspot, ci.ptScreenPos.y - (int)ii.yHotspot, ci.hCursor, 0, 0,
             0, NULL, DI_NORMAL);
  if (ii.hbmMask) DeleteObject(ii.hbmMask);
  if (ii.hbmColor) DeleteObject(ii.hbmColor);
}

/* FNV-1a 64 bits : détecte un écran inchangé sans rien envoyer. */
static uint64_t hash_pixels(const uint8_t *p, size_t n) {
  const uint64_t *q = (const uint64_t *)p;
  uint64_t x = 1469598103934665603ULL;
  for (size_t i = 0; i < n / 8; i++) x = (x ^ q[i]) * 1099511628211ULL;
  return x;
}

static int compress(capture_t *c, int quality, unsigned char **jpeg, unsigned long *len) {
  struct jpeg_compress_struct ci;
  jerr_t jerr;
  unsigned char *volatile out = NULL;
  unsigned long out_len = 0;

  ci.err = jpeg_std_error(&jerr.pub);
  jerr.pub.error_exit = jpeg_on_error;
  if (setjmp(jerr.env)) {
    jpeg_destroy_compress(&ci);
    free(out);
    return -1;
  }
  jpeg_create_compress(&ci);
  jpeg_mem_dest(&ci, (unsigned char **)&out, &out_len);
  ci.image_width = (JDIMENSION)c->w;
  ci.image_height = (JDIMENSION)c->h;
  ci.input_components = 4;
  ci.in_color_space = JCS_EXT_BGRX; /* extension libjpeg-turbo : pas de conversion */
  jpeg_set_defaults(&ci);
  jpeg_set_quality(&ci, quality, TRUE);
  ci.dct_method = JDCT_IFAST;
  jpeg_start_compress(&ci, TRUE);
  size_t stride = (size_t)c->w * 4;
  while (ci.next_scanline < ci.image_height) {
    JSAMPROW row = c->bits + (size_t)ci.next_scanline * stride;
    jpeg_write_scanlines(&ci, &row, 1);
  }
  jpeg_finish_compress(&ci);
  jpeg_destroy_compress(&ci);
  *jpeg = out;
  *len = out_len;
  return 1;
}

int capture_grab_jpeg(capture_t *c, int quality, unsigned char **jpeg, unsigned long *len) {
  /* Changement de résolution : on réalloue. */
  if (GetSystemMetrics(SM_CXSCREEN) != c->w || GetSystemMetrics(SM_CYSCREEN) != c->h) {
    free_bitmap(c);
    if (alloc_bitmap(c) != 0) return -1;
    c->have_hash = 0;
  }

  if (!BitBlt(c->mem, 0, 0, c->w, c->h, c->screen, 0, 0, SRCCOPY | CAPTUREBLT)) {
    /* Écran verrouillé ou fenêtre UAC : on attend sans inonder le journal. */
    if (!c->blt_failed) log_warn("capture momentanément impossible (écran verrouillé ou fenêtre administrateur ?)");
    c->blt_failed = 1;
    return 0;
  }
  c->blt_failed = 0;
  draw_cursor(c);
  GdiFlush();

  uint64_t h = hash_pixels(c->bits, (size_t)c->w * (size_t)c->h * 4);
  if (c->have_hash && h == c->last_hash) return 0;
  c->last_hash = h;
  c->have_hash = 1;

  *jpeg = NULL;
  *len = 0;
  return compress(c, quality, jpeg, len);
}

/* Le tampon de jpeg_mem_dest() est alloué avec malloc(). */
void capture_free_jpeg(unsigned char *jpeg) { free(jpeg); }

#endif /* _WIN32 */
