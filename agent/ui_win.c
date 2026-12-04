/*
 * ui_win.c - Fenêtres de consentement Windows (API Win32), équivalent de ui_gtk.c.
 *
 *  - Demande : « L'administrateur X demande à voir votre écran »
 *              [Refuser] [Voir seulement] [Voir et contrôler] + compte à rebours
 *  - Bandeau : toujours au premier plan pendant la session, case
 *              « Autoriser le contrôle » et bouton « Arrêter la session ».
 *
 * Les appels venant du thread réseau sont transmis par PostMessage() à une
 * fenêtre cachée : tout le code d'interface s'exécute dans le thread principal.
 */
#ifdef _WIN32

#include <windows.h>
#include <commctrl.h>

#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "kvconf.h"
#include "log.h"
#include "remote.h"
#include "ui.h"

enum {
  WM_UI_REQUEST = WM_APP + 1,
  WM_UI_CANCEL,
  WM_UI_STARTED,
  WM_UI_CONTROL,
  WM_UI_ENDED,
};
enum { ID_REFUSE = 100, ID_VIEW, ID_CONTROL, ID_CHECK, ID_STOP };
enum { TIMER_QUIT = 1, TIMER_COUNTDOWN = 2 };

typedef struct {
  wchar_t admin[64];
  wchar_t text[256];
  int value;
} ui_msg_t;

static HWND g_hidden, g_dialog, g_countdown, g_banner, g_check;
static HFONT g_font, g_bold, g_big;
static HBRUSH g_banner_brush;
static int g_remaining, g_dpi = 96;
static int g_updating; /* évite de renvoyer un changement qu'on vient d'appliquer */

static int S(int px) { return MulDiv(px, g_dpi, 96); } /* mise à l'échelle (écrans 125 %, 150 %...) */

static ui_msg_t *msg_new(const char *admin, const char *text, int value) {
  ui_msg_t *m = calloc(1, sizeof *m);
  if (!m) return NULL;
  MultiByteToWideChar(CP_UTF8, 0, admin ? admin : "", -1, m->admin, 64);
  MultiByteToWideChar(CP_UTF8, 0, text ? text : "", -1, m->text, 256);
  m->admin[63] = m->text[255] = L'\0';
  m->value = value;
  return m;
}

static void post(UINT msg, ui_msg_t *m) {
  if (!g_hidden || !PostMessageW(g_hidden, msg, 0, (LPARAM)m)) free(m);
}

static HWND add_child(HWND parent, const wchar_t *cls, const wchar_t *text, DWORD style, int x, int y, int w, int h,
                      int id, HFONT font) {
  HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(h), parent,
                           (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
  SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
  return c;
}

/* ---------------- Fenêtre de demande ---------------- */

static void close_dialog(void) {
  if (!g_dialog) return;
  KillTimer(g_dialog, TIMER_COUNTDOWN);
  HWND d = g_dialog;
  g_dialog = g_countdown = NULL;
  DestroyWindow(d);
}

static void set_countdown(void) {
  wchar_t t[64];
  swprintf(t, 64, L"Refus automatique dans %d s", g_remaining);
  SetWindowTextW(g_countdown, t);
}

static LRESULT CALLBACK dialog_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_COMMAND: {
      int id = LOWORD(wp);
      if (id == ID_REFUSE || id == ID_VIEW || id == ID_CONTROL) {
        remote_user_decision(id == ID_CONTROL ? 2 : id == ID_VIEW ? 1 : 0);
        close_dialog();
      }
      return 0;
    }
    case WM_TIMER:
      if (wp == TIMER_COUNTDOWN && --g_remaining <= 0) {
        remote_user_decision(0);
        close_dialog();
      } else if (wp == TIMER_COUNTDOWN) {
        set_countdown();
      }
      return 0;
    case WM_CLOSE: /* croix de la fenêtre = refuser */
      remote_user_decision(0);
      close_dialog();
      return 0;
    case WM_CTLCOLORSTATIC:
      SetBkMode((HDC)wp, TRANSPARENT);
      return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
  }
  return DefWindowProcW(h, msg, wp, lp);
}

static void show_request(ui_msg_t *m) {
  close_dialog();
  int w = 560, h = 300;
  RECT r = {0, 0, S(w), S(h)};
  AdjustWindowRectEx(&r, WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_TOPMOST);
  int ww = r.right - r.left, wh = r.bottom - r.top;
  g_dialog = CreateWindowExW(WS_EX_TOPMOST | WS_EX_DLGMODALFRAME, L"SupAgentDialog",
                             L"Demande d'assistance à distance", WS_CAPTION | WS_SYSMENU,
                             (GetSystemMetrics(SM_CXSCREEN) - ww) / 2, (GetSystemMetrics(SM_CYSCREEN) - wh) / 2, ww,
                             wh, NULL, NULL, GetModuleHandleW(NULL), NULL);
  if (!g_dialog) return;

  wchar_t title[160], body[512];
  swprintf(title, 160, L"L'administrateur « %ls » demande à voir votre écran.", m->admin);
  swprintf(body, 512,
           L"Motif : %ls\r\n\r\n"
           L"« Voir seulement » : l'administrateur voit votre écran.\r\n"
           L"« Voir et contrôler » : il peut aussi utiliser votre souris et votre clavier.\r\n"
           L"Vous pourrez arrêter la session à tout moment.",
           m->text[0] ? m->text : L"(non précisé)");
  add_child(g_dialog, L"STATIC", title, SS_LEFT, 20, 16, 520, 48, 0, g_big);
  add_child(g_dialog, L"STATIC", body, SS_LEFT, 20, 70, 520, 120, 0, g_font);
  g_countdown = add_child(g_dialog, L"STATIC", L"", SS_LEFT, 20, 200, 520, 24, 0, g_bold);
  HWND refuse = add_child(g_dialog, L"BUTTON", L"&Refuser", WS_TABSTOP | BS_DEFPUSHBUTTON, 20, 240, 150, 40,
                          ID_REFUSE, g_font);
  add_child(g_dialog, L"BUTTON", L"&Voir seulement", WS_TABSTOP | BS_PUSHBUTTON, 200, 240, 160, 40, ID_VIEW, g_font);
  add_child(g_dialog, L"BUTTON", L"Voir et &contrôler", WS_TABSTOP | BS_PUSHBUTTON, 380, 240, 160, 40, ID_CONTROL,
            g_font);

  g_remaining = m->value > 0 ? m->value : 60;
  set_countdown();
  SetTimer(g_dialog, TIMER_COUNTDOWN, 1000, NULL);

  ShowWindow(g_dialog, SW_SHOWNORMAL);
  SetForegroundWindow(g_dialog);
  SetFocus(refuse);
  FLASHWINFO fi = {sizeof fi, g_dialog, FLASHW_ALL | FLASHW_TIMERNOFG, 0, 0};
  FlashWindowEx(&fi); /* si Windows refuse le premier plan, la barre des tâches clignote */
}

/* ---------------- Bandeau de session ---------------- */

static void close_banner(void) {
  if (!g_banner) return;
  HWND b = g_banner;
  g_banner = g_check = NULL;
  DestroyWindow(b);
}

static LRESULT CALLBACK banner_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_COMMAND:
      if (LOWORD(wp) == ID_STOP) remote_user_stop();
      else if (LOWORD(wp) == ID_CHECK && HIWORD(wp) == BN_CLICKED && !g_updating)
        remote_user_set_control(SendMessageW(g_check, BM_GETCHECK, 0, 0) == BST_CHECKED);
      return 0;
    case WM_CLOSE: /* Alt+F4 sur le bandeau = arrêter la session */
      remote_user_stop();
      return 0;
    case WM_CTLCOLORSTATIC:
      SetBkMode((HDC)wp, TRANSPARENT);
      SetTextColor((HDC)wp, RGB(127, 29, 29));
      return (LRESULT)g_banner_brush;
  }
  return DefWindowProcW(h, msg, wp, lp);
}

static void show_banner(ui_msg_t *m) {
  close_dialog();
  close_banner();
  int w = 760, h = 52;
  g_banner = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"SupAgentBanner", L"Assistance à distance en cours",
                             WS_POPUP | WS_BORDER, (GetSystemMetrics(SM_CXSCREEN) - S(w)) / 2, 0, S(w), S(h), NULL,
                             NULL, GetModuleHandleW(NULL), NULL);
  if (!g_banner) return;
  wchar_t label[128];
  swprintf(label, 128, L"● Écran partagé avec « %ls »", m->admin);
  add_child(g_banner, L"STATIC", label, SS_LEFT | SS_CENTERIMAGE, 14, 8, 270, 36, 0, g_bold);
  g_check = add_child(g_banner, L"BUTTON", L"Autoriser le contrôle souris/clavier", WS_TABSTOP | BS_AUTOCHECKBOX, 290,
                      8, 280, 36, ID_CHECK, g_font);
  add_child(g_banner, L"BUTTON", L"Arrêter la session", WS_TABSTOP | BS_PUSHBUTTON, 590, 8, 156, 36, ID_STOP, g_bold);
  g_updating = 1;
  SendMessageW(g_check, BM_SETCHECK, m->value ? BST_CHECKED : BST_UNCHECKED, 0);
  g_updating = 0;
  ShowWindow(g_banner, SW_SHOWNOACTIVATE);
}

/* ---------------- Fenêtre cachée : réception des messages du thread réseau ---------------- */

static LRESULT CALLBACK hidden_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  ui_msg_t *m = (ui_msg_t *)lp;
  if (msg > WM_UI_CANCEL && msg <= WM_UI_ENDED && !m) return 0; /* allocation échouée */
  switch (msg) {
    case WM_TIMER:
      if (wp == TIMER_QUIT && ui_quit_flag) PostQuitMessage(0);
      return 0;
    case WM_UI_REQUEST: show_request(m); break;
    case WM_UI_CANCEL: close_dialog(); break;
    case WM_UI_STARTED: show_banner(m); break;
    case WM_UI_CONTROL:
      if (g_check) {
        g_updating = 1;
        SendMessageW(g_check, BM_SETCHECK, m->value ? BST_CHECKED : BST_UNCHECKED, 0);
        g_updating = 0;
      }
      break;
    case WM_UI_ENDED: {
      int had_session = g_banner != NULL;
      close_dialog();
      close_banner();
      if (had_session) {
        wchar_t text[300];
        swprintf(text, 300, L"La session d'assistance est terminée.\r\n\r\n%ls", m->text);
        free(m); /* MessageBox est bloquant : on libère avant */
        MessageBoxW(NULL, text, L"Assistance à distance", MB_OK | MB_ICONINFORMATION | MB_TOPMOST | MB_SETFOREGROUND);
        return 0;
      }
      break;
    }
    default: return DefWindowProcW(h, msg, wp, lp);
  }
  free(m);
  return 0;
}

/* ---------------- Interface ui_ops_t ---------------- */

static int win_init(int *argc, char ***argv) {
  (void)argc, (void)argv;
  INITCOMMONCONTROLSEX icc = {sizeof icc, ICC_STANDARD_CLASSES};
  InitCommonControlsEx(&icc); /* boutons au style de Windows 10/11 (avec le manifeste) */

  HDC dc = GetDC(NULL);
  g_dpi = GetDeviceCaps(dc, LOGPIXELSY);
  ReleaseDC(NULL, dc);
  if (g_dpi <= 0) g_dpi = 96;
  g_font = CreateFontW(-MulDiv(10, g_dpi, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY,
                       0, L"Segoe UI");
  g_bold = CreateFontW(-MulDiv(10, g_dpi, 72), 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0,
                       L"Segoe UI");
  g_big = CreateFontW(-MulDiv(12, g_dpi, 72), 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0,
                      L"Segoe UI");
  g_banner_brush = CreateSolidBrush(RGB(254, 226, 226));

  HINSTANCE inst = GetModuleHandleW(NULL);
  WNDCLASSW wc = {0};
  wc.hInstance = inst;
  wc.hCursor = LoadCursor(NULL, IDC_ARROW);

  wc.lpfnWndProc = hidden_proc;
  wc.lpszClassName = L"SupAgentHidden";
  RegisterClassW(&wc);

  wc.lpfnWndProc = dialog_proc;
  wc.lpszClassName = L"SupAgentDialog";
  wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
  wc.hIcon = LoadIcon(NULL, IDI_WARNING);
  RegisterClassW(&wc);

  wc.lpfnWndProc = banner_proc;
  wc.lpszClassName = L"SupAgentBanner";
  wc.hbrBackground = g_banner_brush;
  RegisterClassW(&wc);

  g_hidden = CreateWindowExW(0, L"SupAgentHidden", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, inst, NULL);
  if (!g_hidden) {
    log_error("impossible de créer la fenêtre de messages Windows");
    return -1;
  }
  SetTimer(g_hidden, TIMER_QUIT, 300, NULL);
  return 0;
}

static void win_run(void) {
  MSG msg;
  while (GetMessageW(&msg, NULL, 0, 0) > 0) {
    /* Tab / Entrée / Échap entre les boutons des deux fenêtres. */
    if (g_dialog && IsDialogMessageW(g_dialog, &msg)) continue;
    if (g_banner && IsDialogMessageW(g_banner, &msg)) continue;
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
}

static void win_request(const char *admin, const char *reason, int timeout_s) {
  post(WM_UI_REQUEST, msg_new(admin, reason, timeout_s));
}
static void win_request_cancel(void) { post(WM_UI_CANCEL, NULL); }
static void win_started(const char *admin, int control) { post(WM_UI_STARTED, msg_new(admin, "", control)); }
static void win_control(int control) { post(WM_UI_CONTROL, msg_new("", "", control)); }
static void win_ended(const char *why) { post(WM_UI_ENDED, msg_new("", why, 0)); }

const ui_ops_t ui_win_ops = {
    .name = "win",
    .init = win_init,
    .run = win_run,
    .request = win_request,
    .request_cancel = win_request_cancel,
    .session_started = win_started,
    .session_control = win_control,
    .session_ended = win_ended,
};

#endif /* _WIN32 */
