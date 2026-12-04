/*
 * input_win.c - Injection souris/clavier sous Windows (SendInput).
 *
 * Même interface que input.c (XTest). Appelée par remote.c uniquement si
 * l'utilisateur a autorisé le contrôle.
 *
 * Clavier : le texte est envoyé en Unicode (KEYEVENTF_UNICODE), donc le bon
 * caractère arrive quelle que soit la disposition du clavier du poste
 * (AZERTY, QWERTY...). Quand Ctrl ou Alt est enfoncé (raccourcis : Ctrl+C,
 * Alt+F4...), on envoie au contraire la touche virtuelle correspondante.
 *
 * Limite Windows (UIPI) : un programme non administrateur ne peut pas agir
 * sur une fenêtre lancée « en tant qu'administrateur ».
 */
#ifdef _WIN32

#include "input.h"

#include <windows.h>

#include <string.h>

#include "log.h"

/* Touches spéciales : nom KeyboardEvent.key du navigateur -> touche virtuelle. */
static const struct {
  const char *name;
  WORD vk;
  int ext; /* touche « étendue » (pavé de navigation, touches de droite) */
} k_named[] = {
    {"Enter", VK_RETURN, 0},     {"Backspace", VK_BACK, 0},   {"Tab", VK_TAB, 0},
    {"Escape", VK_ESCAPE, 0},    {"Delete", VK_DELETE, 1},    {"Insert", VK_INSERT, 1},
    {"Home", VK_HOME, 1},        {"End", VK_END, 1},          {"PageUp", VK_PRIOR, 1},
    {"PageDown", VK_NEXT, 1},    {"ArrowLeft", VK_LEFT, 1},   {"ArrowRight", VK_RIGHT, 1},
    {"ArrowUp", VK_UP, 1},       {"ArrowDown", VK_DOWN, 1},   {"Shift", VK_SHIFT, 0},
    {"Control", VK_CONTROL, 0},  {"Alt", VK_MENU, 0},         {"AltGraph", VK_RMENU, 1},
    {"Meta", VK_LWIN, 1},        {"OS", VK_LWIN, 1},          {"CapsLock", VK_CAPITAL, 0},
    {"ContextMenu", VK_APPS, 1}, {"NumLock", VK_NUMLOCK, 1},  {"PrintScreen", VK_SNAPSHOT, 1},
    {"Pause", VK_PAUSE, 0},      {"ScrollLock", VK_SCROLL, 0}, {" ", VK_SPACE, 0},
    {"F1", VK_F1, 0},   {"F2", VK_F2, 0},   {"F3", VK_F3, 0},   {"F4", VK_F4, 0},
    {"F5", VK_F5, 0},   {"F6", VK_F6, 0},   {"F7", VK_F7, 0},   {"F8", VK_F8, 0},
    {"F9", VK_F9, 0},   {"F10", VK_F10, 0}, {"F11", VK_F11, 0}, {"F12", VK_F12, 0},
};

/* Ce que l'agent a enfoncé lui-même (pour tout relâcher en fin de session). */
static struct {
  int shift, ctrl, alt, altgr, win;
  int buttons; /* bit 0 gauche, 1 milieu, 2 droit */
} S;

static void send_one(INPUT *in) {
  if (SendInput(1, in, sizeof *in) != 1) log_debug("SendInput refusé (fenêtre administrateur ?)");
}

static void key_vk(WORD vk, int ext, int down) {
  INPUT in = {.type = INPUT_KEYBOARD};
  in.ki.wVk = vk;
  in.ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
  in.ki.dwFlags = (ext ? KEYEVENTF_EXTENDEDKEY : 0) | (down ? 0 : KEYEVENTF_KEYUP);
  send_one(&in);
}

static void key_unicode(const wchar_t *w, int n, int down) {
  for (int i = 0; i < n; i++) {
    INPUT in = {.type = INPUT_KEYBOARD};
    in.ki.wScan = w[i];
    in.ki.dwFlags = KEYEVENTF_UNICODE | (down ? 0 : KEYEVENTF_KEYUP);
    send_one(&in);
  }
}

static void track_modifier(WORD vk, int down) {
  if (vk == VK_SHIFT) S.shift = down;
  else if (vk == VK_CONTROL) S.ctrl = down;
  else if (vk == VK_MENU) S.alt = down;
  else if (vk == VK_RMENU) S.altgr = down;
  else if (vk == VK_LWIN) S.win = down;
}

static int apply_key(const char *key, const char *code, int down) {
  for (size_t i = 0; i < sizeof k_named / sizeof *k_named; i++) {
    if (!strcmp(key, k_named[i].name)) {
      track_modifier(k_named[i].vk, down);
      key_vk(k_named[i].vk, k_named[i].ext, down);
      return 0;
    }
  }

  wchar_t w[4];
  int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, key, -1, w, 4) - 1; /* sans le '\0' */
  if (n <= 0 || n > 2) {
    /* « Dead », « Unidentified »... : on tente la position physique (KeyA, Digit1). */
    if (code && !strncmp(code, "Key", 3) && code[3] >= 'A' && code[3] <= 'Z' && !code[4]) {
      key_vk((WORD)code[3], 0, down);
      return 0;
    }
    if (code && !strncmp(code, "Digit", 5) && code[5] >= '0' && code[5] <= '9' && !code[6]) {
      key_vk((WORD)code[5], 0, down);
      return 0;
    }
    log_debug("touche '%s' ignorée", key);
    return -1;
  }

  /* Raccourci (Ctrl/Alt sans AltGr) : touche virtuelle de ce caractère sur le clavier du poste. */
  if ((S.ctrl || S.alt) && !S.altgr && n == 1) {
    SHORT r = VkKeyScanW(w[0]);
    if (r != -1) {
      key_vk((WORD)LOBYTE(r), 0, down);
      return 0;
    }
  }
  key_unicode(w, n, down);
  return 0;
}

int input_available(capture_t *cap) { return cap != NULL; }

int input_apply(capture_t *cap, const cJSON *ev) {
  if (!cap) return -1;
  const char *kind = cJSON_GetStringValue(cJSON_GetObjectItem(ev, "kind"));
  if (!kind) return -1;

  if (!strncmp(kind, "key", 3)) {
    const char *key = cJSON_GetStringValue(cJSON_GetObjectItem(ev, "key"));
    const char *code = cJSON_GetStringValue(cJSON_GetObjectItem(ev, "code"));
    if (!key) return -1;
    return apply_key(key, code, !strcmp(kind, "keydown"));
  }

  const cJSON *jx = cJSON_GetObjectItem(ev, "x"), *jy = cJSON_GetObjectItem(ev, "y");
  if (!cJSON_IsNumber(jx) || !cJSON_IsNumber(jy)) return -1;
  /* Coordonnées absolues Windows : 0..65535 sur l'écran principal. */
  INPUT in = {.type = INPUT_MOUSE};
  in.mi.dx = (LONG)(jx->valuedouble * 65535.0 + 0.5);
  in.mi.dy = (LONG)(jy->valuedouble * 65535.0 + 0.5);
  in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE;

  const cJSON *jb = cJSON_GetObjectItem(ev, "button");
  int b = cJSON_IsNumber(jb) ? jb->valueint : 0; /* navigateur : 0 gauche, 1 milieu, 2 droit */
  if (b < 0 || b > 2) b = 0;
  static const DWORD down_flag[] = {MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_RIGHTDOWN};
  static const DWORD up_flag[] = {MOUSEEVENTF_LEFTUP, MOUSEEVENTF_MIDDLEUP, MOUSEEVENTF_RIGHTUP};

  if (!strcmp(kind, "down")) {
    in.mi.dwFlags |= down_flag[b];
    S.buttons |= 1 << b;
  } else if (!strcmp(kind, "up")) {
    in.mi.dwFlags |= up_flag[b];
    S.buttons &= ~(1 << b);
  } else if (!strcmp(kind, "wheel")) {
    const cJSON *dy = cJSON_GetObjectItem(ev, "dy");
    in.mi.dwFlags |= MOUSEEVENTF_WHEEL;
    in.mi.mouseData = (DWORD)(cJSON_IsNumber(dy) && dy->valuedouble > 0 ? -WHEEL_DELTA : WHEEL_DELTA);
  }
  send_one(&in);
  return 0;
}

void input_release_all(capture_t *cap) {
  (void)cap;
  if (S.shift) key_vk(VK_SHIFT, 0, 0);
  if (S.ctrl) key_vk(VK_CONTROL, 0, 0);
  if (S.alt) key_vk(VK_MENU, 0, 0);
  if (S.altgr) key_vk(VK_RMENU, 1, 0);
  if (S.win) key_vk(VK_LWIN, 1, 0);
  static const DWORD up_flag[] = {MOUSEEVENTF_LEFTUP, MOUSEEVENTF_MIDDLEUP, MOUSEEVENTF_RIGHTUP};
  for (int b = 0; b < 3; b++) {
    if (!(S.buttons & (1 << b))) continue;
    INPUT in = {.type = INPUT_MOUSE};
    in.mi.dwFlags = up_flag[b];
    send_one(&in);
  }
  memset(&S, 0, sizeof S);
}

#endif /* _WIN32 */
