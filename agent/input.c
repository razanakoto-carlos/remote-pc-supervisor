#include "input.h"

#include <string.h>

#include "log.h"

#ifdef HAVE_X11

#include <X11/Xlib.h>
#include <X11/XKBlib.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>

/* Touches spéciales : nom KeyboardEvent.key du navigateur -> keysym X11. */
static const struct {
  const char *name;
  KeySym sym;
} k_named[] = {
    {"Enter", XK_Return},       {"Backspace", XK_BackSpace}, {"Tab", XK_Tab},
    {"Escape", XK_Escape},      {"Delete", XK_Delete},       {"Insert", XK_Insert},
    {"Home", XK_Home},          {"End", XK_End},             {"PageUp", XK_Prior},
    {"PageDown", XK_Next},      {"ArrowLeft", XK_Left},      {"ArrowRight", XK_Right},
    {"ArrowUp", XK_Up},         {"ArrowDown", XK_Down},      {"Shift", XK_Shift_L},
    {"Control", XK_Control_L},  {"Alt", XK_Alt_L},           {"AltGraph", XK_ISO_Level3_Shift},
    {"Meta", XK_Super_L},       {"OS", XK_Super_L},          {"CapsLock", XK_Caps_Lock},
    {"ContextMenu", XK_Menu},   {"NumLock", XK_Num_Lock},    {"PrintScreen", XK_Print},
    {"Pause", XK_Pause},        {"ScrollLock", XK_Scroll_Lock}, {" ", XK_space},
    {"F1", XK_F1},   {"F2", XK_F2},   {"F3", XK_F3},   {"F4", XK_F4},   {"F5", XK_F5},   {"F6", XK_F6},
    {"F7", XK_F7},   {"F8", XK_F8},   {"F9", XK_F9},   {"F10", XK_F10}, {"F11", XK_F11}, {"F12", XK_F12},
};

/* Décode un unique caractère UTF-8. Retourne le point de code ou -1. */
static long utf8_single(const char *s) {
  const unsigned char *u = (const unsigned char *)s;
  long cp;
  int n;
  if (u[0] < 0x80) cp = u[0], n = 1;
  else if ((u[0] & 0xE0) == 0xC0) cp = u[0] & 0x1F, n = 2;
  else if ((u[0] & 0xF0) == 0xE0) cp = u[0] & 0x0F, n = 3;
  else if ((u[0] & 0xF8) == 0xF0) cp = u[0] & 0x07, n = 4;
  else return -1;
  for (int i = 1; i < n; i++) {
    if ((u[i] & 0xC0) != 0x80) return -1;
    cp = (cp << 6) | (u[i] & 0x3F);
  }
  return u[n] == '\0' ? cp : -1;
}

static KeySym key_to_keysym(const char *key) {
  for (size_t i = 0; i < sizeof k_named / sizeof *k_named; i++)
    if (!strcmp(key, k_named[i].name)) return k_named[i].sym;
  long cp = utf8_single(key);
  if (cp < 0x20) return NoSymbol;
  /* Latin-1 : keysym = point de code ; au-delà : 0x01000000 + point de code. */
  return cp < 0x100 ? (KeySym)cp : (KeySym)(0x01000000 + cp);
}

int input_available(capture_t *cap) {
  Display *d = capture_display(cap);
  int ev, err, maj, min;
  return d && XTestQueryExtension(d, &ev, &err, &maj, &min);
}

int input_apply(capture_t *cap, const cJSON *ev) {
  Display *d = capture_display(cap);
  if (!d) return -1;
  const char *kind = cJSON_GetStringValue(cJSON_GetObjectItem(ev, "kind"));
  if (!kind) return -1;

  if (!strncmp(kind, "key", 3)) {
    const char *key = cJSON_GetStringValue(cJSON_GetObjectItem(ev, "key"));
    if (!key) return -1;
    KeySym ks = key_to_keysym(key);
    KeyCode kc = ks != NoSymbol ? XKeysymToKeycode(d, ks) : 0;
    if (!kc) {
      log_debug("touche '%s' absente du clavier distant", key);
      return -1;
    }
    XTestFakeKeyEvent(d, kc, !strcmp(kind, "keydown"), CurrentTime);
  } else {
    int w, h;
    capture_size(cap, &w, &h);
    const cJSON *jx = cJSON_GetObjectItem(ev, "x"), *jy = cJSON_GetObjectItem(ev, "y");
    if (!cJSON_IsNumber(jx) || !cJSON_IsNumber(jy)) return -1;
    int x = (int)(jx->valuedouble * (w - 1) + 0.5), y = (int)(jy->valuedouble * (h - 1) + 0.5);
    XTestFakeMotionEvent(d, -1, x, y, CurrentTime);

    const cJSON *jb = cJSON_GetObjectItem(ev, "button");
    int b = cJSON_IsNumber(jb) ? jb->valueint : 0;
    unsigned xbtn = b == 1 ? 2 : b == 2 ? 3 : 1; /* navigateur 0/1/2 -> X11 1/2/3 */
    if (!strcmp(kind, "down")) XTestFakeButtonEvent(d, xbtn, True, CurrentTime);
    else if (!strcmp(kind, "up")) XTestFakeButtonEvent(d, xbtn, False, CurrentTime);
    else if (!strcmp(kind, "wheel")) {
      const cJSON *dy = cJSON_GetObjectItem(ev, "dy");
      unsigned wb = cJSON_IsNumber(dy) && dy->valuedouble > 0 ? 5 : 4;
      XTestFakeButtonEvent(d, wb, True, CurrentTime);
      XTestFakeButtonEvent(d, wb, False, CurrentTime);
    }
  }
  XFlush(d);
  return 0;
}

void input_release_all(capture_t *cap) {
  Display *d = capture_display(cap);
  if (!d) return;
  static const KeySym mods[] = {XK_Shift_L,  XK_Shift_R,  XK_Control_L, XK_Control_R,
                                XK_Alt_L,    XK_Alt_R,    XK_Super_L,   XK_ISO_Level3_Shift};
  for (size_t i = 0; i < sizeof mods / sizeof *mods; i++) {
    KeyCode kc = XKeysymToKeycode(d, mods[i]);
    if (kc) XTestFakeKeyEvent(d, kc, False, CurrentTime);
  }
  for (unsigned b = 1; b <= 3; b++) XTestFakeButtonEvent(d, b, False, CurrentTime);
  XFlush(d);
}

#else

int input_available(capture_t *cap) {
  (void)cap;
  return 0;
}
int input_apply(capture_t *cap, const cJSON *ev) {
  (void)cap, (void)ev;
  return -1;
}
void input_release_all(capture_t *cap) { (void)cap; }

#endif
