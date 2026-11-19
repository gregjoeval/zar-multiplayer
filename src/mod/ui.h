// ui.h (stage 21, mod 19.0) - the PURE model of the in-game multiplayer panel: layout, hit testing, focus, one-line text fields, view selection from a ZarSnapshot, the draw list.
// No Windows API, no D3D, no game memory: the renderer (ovlgfx.h) turns the draw list (rectangles + text runs) into quads, the glue (ovlhook.h) feeds events and performs the actions
// (API calls, clipboard) that this model only RECORDS. Unit-tested offline (test\tests_s19.inc); the render harness (test\ovl-harness.c) draws every view of it through the real renderer.
//
// Coordinates are framebuffer pixels. Text is measured through UiMetrics (the renderer's font in the game, a fixed-width fake in the tests).
// THE PASSWORD: it is stored only in the field buffers / host_key of Ui. A draw command containing it exists only while the matching Show flag is on; otherwise the field is drawn as '*' per
// character. Nothing in this file logs anything.
#ifndef UI_H
#define UI_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include <stdarg.h>
#include "zarapi.h"
#define KEY_MAX_UI 64

// ---- sokol key codes / modifiers (the game's event layout; verified live, see analysis\overlay.md) ----
enum { UK_TAB = 258, UK_ENTER = 257, UK_ESC = 256, UK_BACKSPACE = 259, UK_INSERT = 260, UK_DELETE = 261, UK_RIGHT = 262, UK_LEFT = 263, UK_DOWN = 264, UK_UP = 265, UK_PGUP = 266, UK_PGDN = 267,
       UK_HOME = 268, UK_END = 269, UK_F1 = 290, UK_F12 = 301, UK_KPENTER = 335, UK_PAUSE = 284, UK_SPACE = 32 };
enum { UM_SHIFT = 1, UM_CTRL = 2, UM_ALT = 4, UM_SUPER = 8 };
enum { UE_NONE = 0, UE_KEYDOWN, UE_KEYUP, UE_CHAR, UE_MDOWN, UE_MUP, UE_MMOVE, UE_SCROLL };
typedef struct { int type, key, mods, ch, btn, x, y, rep; } UiEv;          // btn: 0 left, 1 right, 2 middle

// ---- actions the model asks the glue to perform ----
enum { UA_NONE = 0, UA_HOST, UA_JOIN, UA_LEAVE, UA_CANCEL, UA_COPY_KEY, UA_PASTE, UA_COPY_FIELD, UA_NEWKEY, UA_CLOSED, UA_HOST_STEAM, UA_STEAM_INVITE };
typedef struct { int kind; int arg; } UiAct;

// ---- colours 0xAARRGGBB ----
#define UC_BACKDROP 0x99050810u
#define UC_PANEL 0xF2111821u
#define UC_PANEL2 0xFF18222Eu
#define UC_BORDER 0xFF35597Fu
#define UC_TEXT 0xFFE9EFF6u
#define UC_MUTED 0xFF93A6BAu
#define UC_WARN 0xFFFFC76Au
#define UC_ERR 0xFFFF8080u
#define UC_OK 0xFF8CE59Bu
#define UC_BLUE 0xFF2C4A78u
#define UC_BLUE_B 0xFF4A7FC0u
#define UC_GREEN 0xFF2E6B3Cu
#define UC_GREEN_B 0xFF54AA68u
#define UC_RED 0xFF7A3434u
#define UC_RED_B 0xFFB75A5Au
#define UC_OFF 0xFF2A313Au
#define UC_OFF_B 0xFF424C58u
#define UC_FIELD 0xFF0A0E13u
#define UC_SEL 0xFF35609Au
#define UC_WHITE 0xFFFFFFFFu

#define UI_MAXCMD 420
#define UI_MAXW 48
#define UI_TXT 100
typedef struct { int kind; int x, y, w, h; uint32_t col; int style; char txt[UI_TXT]; } UiCmd;       // kind 0 = filled rectangle, 1 = text run (x, y = top-left of the line box), style 0 normal / 1 small / 2 big
typedef struct { UiCmd c[UI_MAXCMD]; int n; int overflow; } UiDraw;
typedef struct { void *u; int (*tw)(void *u, int style, const char *s, int n); int (*lh)(void *u, int style); } UiMetrics;

enum { WK_BTN = 1, WK_FIELD, WK_CHECK };
enum { W_NONE = 0, W_LAUNCH, W_CLOSE, W_HOST, W_JOIN, W_BACK, W_ADDR, W_PASS, W_SHOW, W_PASTE_A, W_PASTE_P, W_DOJOIN, W_CANCEL, W_LEAVE, W_STOP, W_LAN0, W_LAN1, W_HPASS, W_HSHOW, W_NEWKEY, W_START,
       W_COPYKEY, W_SHOWKEY, W_HOSTSTEAM, W_INVITE };
typedef struct { int id, kind, x, y, w, h, enabled; int checked; } UiW;
typedef struct { char t[72]; int len, cur, sel, max, scroll, mode; } UiField;             // mode 0 address (A-Z a-z 0-9 . : _ -), 1 password (visible ASCII, no quote)
enum { PG_HOME = 0, PG_JOIN, PG_HOST };
enum { V_CLOSED = 0, V_HOME, V_JOIN, V_HOST_FORM, V_CONNECTING, V_HOSTING, V_JOINED, V_LEAVING, V_INACTIVE };

typedef struct Ui {
    int open, page, view;
    UiField addr, pass, hpass;
    int show_j, show_h, show_k;                 // Show toggles (reset to masked whenever the panel closes)
    int host_lan;                               // 0 this PC only, 1 friends on other PCs
    int addr_touched, pass_touched, hpass_init;
    char host_key[KEY_MAX_UI + 1];              // display copy of the hosting key (set by the glue; wiped when the session ends)
    int focus;                                  // widget id with the keyboard focus (0 = none)
    int hover, pressed;                         // widget ids
    int mx, my; int have_mouse;
    char msg[140]; uint32_t msg_col; int64_t msg_until;
    int last_state; int last_fail_shown;
    int hotkey, hotmods;                        // 0 = no hotkey
    uint8_t kdown[64], mdown[8];                // press was swallowed by the panel: its release is too
    UiAct act[8]; int nact;
    // result of the last build
    UiW w[UI_MAXW]; int nw;
    int px, py, pw, ph;                         // panel rectangle
    int lx, ly, lw, lh, launcher_visible;       // launcher rectangle
    int fbw, fbh; float sc; int clipped;
    const char *version;
    int form_game;                              // the port a session started from the host form would use (set by the glue from the engine's settings; the only port, stage 21)
} Ui;
#define KEY_MAX_UI 64

// ------------------------------------------------------------------ small helpers
static int ui_imin(int a, int b) { return a < b ? a : b; }
static int ui_imax(int a, int b) { return a > b ? a : b; }
static float ui_calc_scale(int fbw, int fbh) {            // text / layout scale from the framebuffer height (the game's own UI scale setting is not known to the mod)
    float s = (float)fbh / 800.f; if (s < 0.75f) s = 0.75f; if (s > 2.5f) s = 2.5f;
    if (fbw > 0) { float t = (float)fbw / 1100.f; if (t < 0.75f) t = 0.75f; if (t < s) s = t; }
    return s;
}
static int ui_style_px(int style, float sc) { float b = style == 1 ? 12.5f : style == 2 ? 21.f : 15.f; int p = (int)(b * sc + 0.5f); return p < 9 ? 9 : p; }
static void ui_init(Ui *u, const char *version) {
    memset(u, 0, sizeof *u); u->version = version; u->page = PG_HOME; u->addr.max = 63; u->addr.mode = 0; u->pass.max = 64; u->pass.mode = 1; u->hpass.max = 64; u->hpass.mode = 1; u->last_state = -1;
    u->focus = 0; u->sc = 1.f; u->form_game = 27015;
}
// the one calm line about reachability, with the ACTUAL port of the session (stage 21: one port, the host forwards only this)
static void ui_port_hint(char *o, size_t n, int g) {
    snprintf(o, n, "Friends over the internet: forward TCP port %d to this PC on your router. Same home network or a virtual-LAN tool: no forwarding needed.", g);
}static int ui_hotkey_parse(const char *s, int *key, int *mods) {         // "ctrl+shift+o", "F9", "insert", "off" (= none)
    *key = 0; *mods = 0; if (!s) return 0;
    char t[64]; size_t n = 0; for (; *s && n < sizeof t - 1; s++) if (*s != ' ') t[n++] = (char)tolower((unsigned char)*s); t[n] = 0;
    if (!strcmp(t, "off") || !strcmp(t, "none") || !strcmp(t, "0") || !t[0]) return 1;
    char *p = t; int m = 0;
    for (;;) {
        char *pl = strchr(p, '+'); if (!pl || !pl[1]) break;
        size_t l = (size_t)(pl - p);
        if (l == 4 && !strncmp(p, "ctrl", 4)) m |= UM_CTRL; else if (l == 5 && !strncmp(p, "shift", 5)) m |= UM_SHIFT; else if (l == 3 && !strncmp(p, "alt", 3)) m |= UM_ALT; else return 0;
        p = pl + 1;
    }
    int k = 0;
    if (strlen(p) == 1 && ((p[0] >= 'a' && p[0] <= 'z') || (p[0] >= '0' && p[0] <= '9'))) k = toupper((unsigned char)p[0]);
    else if (p[0] == 'f' && isdigit((unsigned char)p[1])) { int v = atoi(p + 1); if (v >= 1 && v <= 12 && (v < 10 ? !p[2] : strlen(p) == 3)) k = UK_F1 + v - 1; }
    else if (!strcmp(p, "insert")) k = UK_INSERT; else if (!strcmp(p, "home")) k = UK_HOME; else if (!strcmp(p, "end")) k = UK_END; else if (!strcmp(p, "pageup")) k = UK_PGUP;
    else if (!strcmp(p, "pagedown")) k = UK_PGDN; else if (!strcmp(p, "pause")) k = UK_PAUSE;
    if (!k) return 0;
    int fkey = k >= UK_F1 && k <= UK_F12, other = k == UK_INSERT || k == UK_HOME || k == UK_END || k == UK_PGUP || k == UK_PGDN || k == UK_PAUSE;
    if (!(m & (UM_CTRL | UM_ALT)) && !fkey && !other) return 0;          // a bare letter / digit would fight with typing and with the game's own keys
    if (m & UM_ALT) return 0;                                              // Alt combinations belong to Windows (Alt+F4, Alt+Enter)
    *key = k; *mods = m; return 1;
}
static void ui_hotkey_name(const Ui *u, char *o, size_t n) {
    if (!u->hotkey) { snprintf(o, n, "none"); return; }
    char k[16]; int c = u->hotkey;
    if (c >= UK_F1 && c <= UK_F12) snprintf(k, sizeof k, "F%d", c - UK_F1 + 1); else if (c == UK_INSERT) snprintf(k, sizeof k, "Insert"); else if (c == UK_HOME) snprintf(k, sizeof k, "Home");
    else if (c == UK_END) snprintf(k, sizeof k, "End"); else if (c == UK_PGUP) snprintf(k, sizeof k, "PageUp"); else if (c == UK_PGDN) snprintf(k, sizeof k, "PageDown"); else if (c == UK_PAUSE) snprintf(k, sizeof k, "Pause");
    else snprintf(k, sizeof k, "%c", c);
    snprintf(o, n, "%s%s%s", (u->hotmods & UM_CTRL) ? "Ctrl+" : "", (u->hotmods & UM_SHIFT) ? "Shift+" : "", k);
}
static void ui_msg(Ui *u, uint32_t col, int64_t now, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
static void ui_msg(Ui *u, uint32_t col, int64_t now, const char *fmt, ...) { va_list a; va_start(a, fmt); vsnprintf(u->msg, sizeof u->msg, fmt, a); va_end(a); u->msg_col = col; u->msg_until = now + 6000; }

// ------------------------------------------------------------------ text fields
static int ui_char_ok(int mode, int c) {
    if (mode == 0) return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == ':' || c == '_' || c == '-';
    return c >= 0x21 && c <= 0x7e && c != '"';
}
static void uf_set(UiField *f, const char *s) { size_t n = strlen(s); if ((int)n > f->max) n = (size_t)f->max; memcpy(f->t, s, n); f->t[n] = 0; f->len = (int)n; f->cur = f->len; f->sel = 0; f->scroll = 0; }
static void uf_wipe(UiField *f) { memset(f->t, 0, sizeof f->t); f->len = f->cur = f->sel = f->scroll = 0; }
static void uf_delsel(UiField *f) { if (f->sel) { f->t[0] = 0; f->len = f->cur = 0; f->sel = 0; } }
static int uf_insert(UiField *f, int c) {
    if (!ui_char_ok(f->mode, c)) return 0; if (f->sel) uf_delsel(f);
    if (f->len >= f->max) return 0;
    memmove(f->t + f->cur + 1, f->t + f->cur, (size_t)(f->len - f->cur + 1)); f->t[f->cur] = (char)c; f->len++; f->cur++; return 1;
}
static void uf_key(UiField *f, int key, int mods) {
    int ctrl = (mods & UM_CTRL) != 0;
    if (key == 'A' && ctrl) { f->sel = f->len > 0; f->cur = f->len; return; }
    if (key == UK_LEFT) { if (f->sel) { f->sel = 0; f->cur = 0; } else if (f->cur > 0) f->cur--; }
    else if (key == UK_RIGHT) { if (f->sel) { f->sel = 0; f->cur = f->len; } else if (f->cur < f->len) f->cur++; }
    else if (key == UK_HOME) { f->sel = 0; f->cur = 0; } else if (key == UK_END) { f->sel = 0; f->cur = f->len; }
    else if (key == UK_BACKSPACE) { if (f->sel) uf_delsel(f); else if (f->cur > 0) { memmove(f->t + f->cur - 1, f->t + f->cur, (size_t)(f->len - f->cur + 1)); f->cur--; f->len--; } }
    else if (key == UK_DELETE) { if (f->sel) uf_delsel(f); else if (f->cur < f->len) { memmove(f->t + f->cur, f->t + f->cur + 1, (size_t)(f->len - f->cur)); f->len--; } }
}
// text pasted from the clipboard: ASCII only, first line only, trimmed, every character must be legal for the field, the result must fit. 1 = inserted (replacing a selection / inserting at the caret), 0 = rejected (why)
static int uf_paste(UiField *f, const char *txt, const char **why) {
    char t[160]; size_t n = 0; const char *s = txt ? txt : "";
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    while (*s && *s != '\r' && *s != '\n' && n < sizeof t - 1) t[n++] = *s++;
    while (n && (t[n - 1] == ' ' || t[n - 1] == '\t')) n--;
    t[n] = 0;
    if (!n) { *why = "The clipboard holds no text."; return 0; }
    for (size_t i = 0; i < n; i++) if (!ui_char_ok(f->mode, (unsigned char)t[i])) { *why = f->mode == 0 ? "That text does not look like an address." : "That text cannot be used as a password (spaces, quotes and special characters are not allowed)."; return 0; }
    int room = f->max - (f->sel ? 0 : f->len); if ((int)n > room) { *why = "That text is too long for this field."; return 0; }
    if (f->sel) uf_delsel(f);
    memmove(f->t + f->cur + n, f->t + f->cur, (size_t)(f->len - f->cur + 1)); memcpy(f->t + f->cur, t, n); f->len += (int)n; f->cur += (int)n; return 1;
}
// ------------------------------------------------------------------ drawing into the list
static void d_rect(UiDraw *d, int x, int y, int w, int h, uint32_t col) {
    if (w <= 0 || h <= 0) return; if (d->n >= UI_MAXCMD) { d->overflow = 1; return; }
    UiCmd *c = &d->c[d->n++]; c->kind = 0; c->x = x; c->y = y; c->w = w; c->h = h; c->col = col; c->style = 0; c->txt[0] = 0;
}
static void d_text(UiDraw *d, int style, int x, int y, uint32_t col, const char *s) {
    if (!s || !*s) return; if (d->n >= UI_MAXCMD) { d->overflow = 1; return; }
    UiCmd *c = &d->c[d->n++]; c->kind = 1; c->x = x; c->y = y; c->w = c->h = 0; c->col = col; c->style = style; snprintf(c->txt, sizeof c->txt, "%s", s);
}
static void d_frame(UiDraw *d, int x, int y, int w, int h, int t, uint32_t col) { d_rect(d, x, y, w, t, col); d_rect(d, x, y + h - t, w, t, col); d_rect(d, x, y + t, t, h - 2 * t, col); d_rect(d, x + w - t, y + t, t, h - 2 * t, col); }
static uint32_t ui_lighten(uint32_t c, int k) { int r = (int)((c >> 16) & 255) + k, g = (int)((c >> 8) & 255) + k, b = (int)(c & 255) + k; r = r > 255 ? 255 : r < 0 ? 0 : r; g = g > 255 ? 255 : g < 0 ? 0 : g; b = b > 255 ? 255 : b < 0 ? 0 : b; return (c & 0xFF000000u) | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b; }
// player colours: the cursor colours of cursors.h (0 host blue, 1 guest orange, then the fixed palette)
static uint32_t ui_player_col(int idx) {
    static const uint32_t p[8] = { 0xFF45AAFFu, 0xFFFF8C29u, 0xFF009E73u, 0xFFCC78A6u, 0xFFF0E342u, 0xFFEBEBEBu, 0xFFD63333u, 0xFF808080u };
    return p[idx < 0 ? 7 : idx > 7 ? 7 : idx];
}

typedef struct { Ui *u; UiDraw *d; const UiMetrics *m; int x, y, w, h; int pad; int cx, cy, cw; int bottom; float sc; int64_t now; } UiL;     // layout cursor inside the panel
#define SC(v) ((int)((v) * L->sc + 0.5f))
static int L_tw(const UiL *L, int st, const char *s) { return L->m->tw(L->m->u, st, s, (int)strlen(s)); }
static int L_lh(const UiL *L, int st) { return L->m->lh(L->m->u, st); }
static void L_fit(const UiL *L, int st, const char *s, int maxw, char *o, size_t on) {            // truncate with ".." so it fits maxw
    snprintf(o, on, "%s", s); int n = (int)strlen(o); if (L_tw(L, st, o) <= maxw) return;
    while (n > 1) { n--; o[n] = 0; char t[UI_TXT + 4]; snprintf(t, sizeof t, "%s..", o); if (L_tw(L, st, t) <= maxw) { snprintf(o, on, "%s", t); return; } }
    o[0] = 0;
}
static int L_room(const UiL *L, int need) { return L->cy + need <= L->bottom; }
static void L_gap(UiL *L, int u) { L->cy += SC(u); }
static void L_text(UiL *L, int st, uint32_t col, const char *s) {      // one line, truncated
    int lh = L_lh(L, st); if (!L_room(L, lh)) { L->u->clipped = 1; return; }
    char b[UI_TXT]; L_fit(L, st, s, L->cw, b, sizeof b); d_text(L->d, st, L->cx, L->cy, col, b); L->cy += lh + SC(3);
}
static void L_wrap(UiL *L, int st, uint32_t col, const char *s, int maxlines) {      // word wrap into up to maxlines lines
    char buf[200]; snprintf(buf, sizeof buf, "%s", s); char *p = buf; int lines = 0;
    while (*p && lines < maxlines) {
        char *q = p; char *brk = NULL; char save;
        for (;;) {
            char *e = q; while (*e && *e != ' ') e++;
            save = *e; *e = 0; int fits = L_tw(L, st, p) <= L->cw; *e = save;
            if (!fits) { if (!brk) brk = e; break; }
            brk = e; if (!*e) break; q = e + 1;
        }
        char sv = *brk; *brk = 0; L_text(L, st, col, p); *brk = sv; lines++; p = brk; while (*p == ' ') p++;
    }
}
static UiW *ui_addw(Ui *u, int id, int kind, int x, int y, int w, int h, int enabled) {
    if (u->nw >= UI_MAXW) return NULL; UiW *k = &u->w[u->nw++]; k->id = id; k->kind = kind; k->x = x; k->y = y; k->w = w; k->h = h; k->enabled = enabled; k->checked = 0; return k;
}
static void L_button(UiL *L, int id, int x, int y, int w, int h, const char *label, uint32_t base, uint32_t edge, int enabled, int style) {
    Ui *u = L->u; if (y + h > L->bottom + SC(2)) { u->clipped = 1; return; }
    ui_addw(u, id, WK_BTN, x, y, w, h, enabled);
    uint32_t f = enabled ? base : UC_OFF, e = enabled ? edge : UC_OFF_B;
    if (enabled && u->pressed == id && u->hover == id) f = ui_lighten(f, -14); else if (enabled && u->hover == id) f = ui_lighten(f, 22);
    d_rect(L->d, x, y, w, h, f); d_frame(L->d, x, y, w, h, ui_imax(1, SC(1)), e);
    if (u->focus == id && enabled) d_frame(L->d, x - SC(2), y - SC(2), w + SC(4), h + SC(4), ui_imax(1, SC(2)), UC_WHITE);
    char b[UI_TXT]; L_fit(L, style, label, w - SC(10), b, sizeof b); int tw = L_tw(L, style, b), lh = L_lh(L, style);
    d_text(L->d, style, x + (w - tw) / 2, y + (h - lh) / 2, enabled ? UC_TEXT : UC_MUTED, b);
}
static void L_check(UiL *L, int id, int x, int y, const char *label, int checked, int radio, int w) {
    Ui *u = L->u; int bh = L_lh(L, 0) + SC(6); if (y + bh > L->bottom + SC(2)) { u->clipped = 1; return; }
    UiW *k = ui_addw(u, id, WK_CHECK, x, y, w, bh, 1); if (k) k->checked = checked;
    int bs = bh - SC(8), bx = x, by = y + SC(4);
    uint32_t e = u->hover == id ? UC_BLUE_B : UC_BORDER; d_rect(L->d, bx, by, bs, bs, UC_FIELD); d_frame(L->d, bx, by, bs, bs, ui_imax(1, SC(1)), e);
    if (checked) d_rect(L->d, bx + bs / 4, by + bs / 4, bs - bs / 2, bs - bs / 2, UC_GREEN_B);
    if (u->focus == id) d_frame(L->d, x - SC(2), y - SC(1), w + SC(4), bh + SC(2), ui_imax(1, SC(2)), UC_WHITE);
    (void)radio; char b[UI_TXT]; L_fit(L, 0, label, w - bs - SC(10), b, sizeof b); d_text(L->d, 0, bx + bs + SC(8), y + (bh - L_lh(L, 0)) / 2, UC_TEXT, b);
}
// a one-line field with masking, selection, caret (blinking) and horizontal scroll. show: 1 = draw the real text (password fields only)
static void L_field(UiL *L, int id, int x, int y, int w, UiField *f, int mask, int show) {
    Ui *u = L->u; int h = L_lh(L, 0) + SC(12); if (y + h > L->bottom + SC(2)) { u->clipped = 1; return; }
    ui_addw(u, id, WK_FIELD, x, y, w, h, 1);
    int foc = id != 0 && u->focus == id; d_rect(L->d, x, y, w, h, UC_FIELD); d_frame(L->d, x, y, w, h, ui_imax(1, SC(1)), foc ? UC_BLUE_B : (u->hover == id ? UC_BORDER : UC_OFF_B));
    char shown[80]; int n = f->len; if (mask && !show) { for (int i = 0; i < n; i++) shown[i] = '*'; shown[n] = 0; } else memcpy(shown, f->t, (size_t)n + 1);
    int iw = w - SC(16), ix = x + SC(8), ty = y + (h - L_lh(L, 0)) / 2;
    if (f->cur < f->scroll) f->scroll = f->cur;
    while (f->scroll < f->cur && L->m->tw(L->m->u, 0, shown + f->scroll, f->cur - f->scroll) > iw) f->scroll++;
    int vis = n - f->scroll; while (vis > 0 && L->m->tw(L->m->u, 0, shown + f->scroll, vis) > iw) vis--;
    if (f->sel && f->len) { int sw = L->m->tw(L->m->u, 0, shown + f->scroll, vis); d_rect(L->d, ix, ty - SC(1), ui_imin(sw, iw), L_lh(L, 0) + SC(2), UC_SEL); }
    char seg[80]; memcpy(seg, shown + f->scroll, (size_t)vis); seg[vis] = 0; d_text(L->d, 0, ix, ty, UC_TEXT, seg);
    if (foc && ((L->now / 530) & 1) == 0) { int cw = L->m->tw(L->m->u, 0, shown + f->scroll, f->cur - f->scroll); d_rect(L->d, ix + ui_imin(cw, iw), ty, ui_imax(1, SC(1)), L_lh(L, 0), UC_TEXT); }
    L->cy = y + h + SC(6);
}
static int ui_field_hit_caret(const UiL *L, const UiField *f, int mask, int show, int ix, int px) {      // character index nearest to pixel px
    char shown[80]; int n = f->len; if (mask && !show) { for (int i = 0; i < n; i++) shown[i] = '*'; shown[n] = 0; } else memcpy(shown, f->t, (size_t)n + 1);
    int best = f->scroll, bd = 1 << 30;
    for (int i = f->scroll; i <= n; i++) { int x = ix + L->m->tw(L->m->u, 0, shown + f->scroll, i - f->scroll); int dd = x > px ? x - px : px - x; if (dd < bd) { bd = dd; best = i; } }
    return best;
}

// ------------------------------------------------------------------ view selection
static int ui_launcher_ok(const ZarSnapshot *s) { return s->ready && (s->screen_mode == 0 || s->screen_mode == 4); }
static int ui_view_of(const Ui *u, const ZarSnapshot *s) {
    if (!u->open) return V_CLOSED;
    if (!s->ready) return V_INACTIVE;
    switch (s->state) {
    case ZS_STARTING_HOST: case ZS_HOSTING_WAIT: case ZS_HOSTING: return V_HOSTING;
    case ZS_CONNECTING: return V_CONNECTING; case ZS_JOINED: return V_JOINED; case ZS_LEAVING: return V_LEAVING;
    default: return u->page == PG_JOIN ? V_JOIN : u->page == PG_HOST ? V_HOST_FORM : V_HOME;
    }
}
static const char *ui_fail_text(int f) {          // plain words for the player
    switch (f) {
    case ZF_UNREACHABLE: return "Could not reach the host. Check the address, that the host has started hosting, and that the host's PC allows the connection (firewall / router).";
    case ZF_WRONG_KEY: return "Wrong password. Ask the host to read it out or send it again.";
    case ZF_FULL: return "The host's game is full (8 players).";
    case ZF_VERSION: return "This game version is not the one the mod was built for: the multiplayer mod is switched off.";
    case ZF_HOST_GONE: return "The host left or the connection was lost.";
    case ZF_CANCELLED: return "";
    case ZF_BUSY: return "The host is letting another player in. Try again in a few seconds.";
    case ZF_BAD_ADDRESS: return "That address cannot be used. Type the host's address like 192.168.1.20 or 192.168.1.20:27015.";
    case ZF_BAD_KEY: return "That password cannot be used (1 to 64 visible characters, no spaces, no quotation marks).";
    case ZF_BAD_PORT: return "The port must be between 1 and 65535.";
    case ZF_SCREEN: return "Hosting and joining only work on the start menu or the globe, not during a battle.";
    case ZF_GAME_BUSY: return "The game is already in a co-op session of its own. Leave it in the game first.";
    case ZF_LISTEN: return "Could not start hosting: the port is in use (another game window or program).";
    case ZF_REJECTED: return "The host's game refused the connection (probably a different game version).";
    case ZF_TIMEOUT: return "The host did not answer in time. Try again.";
    case ZF_WRONG_STATE: return "That is not possible right now.";
    case ZF_NOT_MENU: return "The multiplayer panel is not active.";
    case ZF_INTERNAL: return "The mod could not set itself up. See its log file.";
    case ZF_INCOMPATIBLE: return "Not a compatible host (older mod version?). The host and every guest need mod version 21.";
    case ZF_HOST_VERSION: return "The host uses a different mod version. The host and every guest need mod version 21.";
    case ZF_STEAM_UNAVAILABLE: return "The Steam mode is not available (is Steam running, and is the game started through Steam?).";
    case ZF_STEAM_LOBBY: return "Steam could not create the multiplayer lobby. Try again; if it keeps failing, check that Steam is online.";
    case ZF_STEAM_JOIN: return "Joining through Steam did not work. Ask the host to send the invite again.";
    case ZF_ENDED_IN_GAME: return "The session ended. The game ends it when its own partner (the first guest) leaves. Host again to continue.";
    default: return "Something went wrong.";
    }
}
// why Host / Join are not available right now ("" = they are)
static const char *ui_block_reason(const ZarSnapshot *s) {
    if (!s->ready) return "The multiplayer mod is not active in this game build.";
    if (s->screen_mode != 0 && s->screen_mode != 4) return "Host and Join only work on the start menu or the globe. Finish or leave the battle first.";
    if (s->game_phase > 0 && s->state != ZS_IDLE && s->state != ZS_FAILED) return "";
    if (s->game_phase > 0) return "The game is already in a co-op session of its own. Leave it in the game first.";
    return "";
}

// ------------------------------------------------------------------ the build: sync with the snapshot, lay out, emit the draw list, record the widgets
static void ui_wipe_secrets(Ui *u) { memset(u->host_key, 0, sizeof u->host_key); u->show_k = 0; }
static void ui_close(Ui *u) { if (u->open) { u->open = 0; u->show_j = u->show_h = u->show_k = 0; u->focus = 0; u->pressed = 0; if (u->nact < 8) u->act[u->nact++] = (UiAct){ UA_CLOSED, 0 }; } }
static void ui_open(Ui *u) { if (!u->open) { u->open = 1; u->focus = 0; u->pressed = 0; } }
static void ui_toggle(Ui *u) { if (u->open) ui_close(u); else ui_open(u); }
static void ui_act(Ui *u, int kind, int arg) { if (u->nact < 8) { u->act[u->nact].kind = kind; u->act[u->nact].arg = arg; u->nact++; } }
static int ui_pop_act(Ui *u, UiAct *a) { if (!u->nact) return 0; *a = u->act[0]; memmove(u->act, u->act + 1, (size_t)(u->nact - 1) * sizeof(UiAct)); u->nact--; return 1; }
// the glue calls this before ui_build whenever it knows the saved values (first call and after the persisted values change); fields the player already edited are left alone
static void ui_prefill(Ui *u, const char *saved_host, const char *saved_key) {
    if (!u->addr_touched && saved_host && saved_host[0]) uf_set(&u->addr, saved_host);
    if (!u->pass_touched && saved_key && saved_key[0]) uf_set(&u->pass, saved_key);
}
static void ui_set_hostpass(Ui *u, const char *k) { uf_set(&u->hpass, k); u->hpass_init = 1; }
static void ui_sync(Ui *u, const ZarSnapshot *s, int64_t now) {
    if (u->last_state != s->state) {
        int was = u->last_state;
        if ((was == ZS_HOSTING || was == ZS_HOSTING_WAIT || was == ZS_STARTING_HOST || was == ZS_JOINED || was == ZS_CONNECTING || was == ZS_LEAVING) && (s->state == ZS_IDLE || s->state == ZS_FAILED)) {
            ui_wipe_secrets(u); u->show_j = u->show_h = 0;
            if (s->state == ZS_IDLE) u->page = PG_HOME;
            if (s->state == ZS_FAILED && was == ZS_JOINED) u->page = PG_HOME;
        }
        if (s->state == ZS_FAILED && s->fail != ZF_CANCELLED && (was == ZS_CONNECTING || was == ZS_STARTING_HOST || was == ZS_LEAVING)) u->msg[0] = 0;
        if ((s->state == ZS_STARTING_HOST || s->state == ZS_CONNECTING) && was != s->state) u->msg[0] = 0;
        u->last_state = s->state;
    }
    if (u->msg[0] && now > u->msg_until) u->msg[0] = 0;
}
static const char *ui_dots(int64_t now) { static const char *d[4] = { "", ".", "..", "..." }; return d[(now / 400) & 3]; }

static void ui_players(UiL *L, const ZarSnapshot *s) {
    int lh = L_lh(L, 0), rowh = lh + SC(6);
    d_text(L->d, 1, L->cx, L->cy, UC_MUTED, "PLAYERS"); L->cy += L_lh(L, 1) + SC(3);
    for (int i = 0; i < ZAR_MAX_PLAYERS; i++) {
        const ZarPlayer *p = &s->roster[i]; if (!p->present) continue;
        if (!L_room(L, rowh)) { L->u->clipped = 1; break; }
        int x = L->cx, y = L->cy;
        d_rect(L->d, x, y, L->cw, rowh - SC(2), (i & 1) ? UC_PANEL2 : 0xFF141C26u);
        int sw = lh - SC(2); d_rect(L->d, x + SC(8), y + (rowh - SC(2) - sw) / 2, sw, sw, ui_player_col(p->index)); d_frame(L->d, x + SC(8), y + (rowh - SC(2) - sw) / 2, sw, sw, ui_imax(1, SC(1)), 0xFF000000u);
        char idx[8]; if (p->index == 0) snprintf(idx, sizeof idx, "HOST"); else snprintf(idx, sizeof idx, "%d", p->index);
        d_text(L->d, 1, x + SC(12) + sw + SC(4), y + (rowh - L_lh(L, 1)) / 2 - SC(1), UC_MUTED, idx);
        int nx = x + SC(12) + sw + SC(4) + SC(50);
        char lat[24]; if (p->is_me) snprintf(lat, sizeof lat, "you"); else if (p->latency_ms >= 0) snprintf(lat, sizeof lat, "%d ms", p->latency_ms); else snprintf(lat, sizeof lat, "-");
        int lw = L_tw(L, 0, lat); char nm[UI_TXT]; L_fit(L, 0, p->name[0] ? p->name : "?", x + L->cw - SC(10) - lw - SC(12) - nx, nm, sizeof nm);
        d_text(L->d, 0, nx, y + (rowh - SC(2) - lh) / 2, p->is_me ? UC_OK : UC_TEXT, nm);
        d_text(L->d, 0, x + L->cw - SC(10) - lw, y + (rowh - SC(2) - lh) / 2, UC_MUTED, lat);
        L->cy += rowh;
    }
    L->cy += SC(4);
}

static void ui_build(Ui *u, const ZarSnapshot *s, const UiMetrics *m, int fbw, int fbh, float sc, int64_t now, UiDraw *d) {
    d->n = 0; d->overflow = 0; u->nw = 0; u->clipped = 0; u->fbw = fbw; u->fbh = fbh; u->sc = sc; u->launcher_visible = 0; u->px = u->py = u->pw = u->ph = 0;
    ui_sync(u, s, now);
    if (u->hover && u->nw == 0) u->hover = 0;
    UiL L0; UiL *L = &L0; L->u = u; L->d = d; L->m = m; L->sc = sc; L->now = now;
    int margin = SC(14);
    // ---- the launcher (menu-type screens only, panel closed)
    if (!u->open && ui_launcher_ok(s)) {
        char b[48]; uint32_t dot = UC_OFF_B; const char *st = NULL;
        switch (s->state) {
        case ZS_HOSTING_WAIT: case ZS_STARTING_HOST: snprintf(b, sizeof b, "MULTIPLAYER: HOSTING"); dot = UC_GREEN_B; break;
        case ZS_HOSTING: snprintf(b, sizeof b, "MULTIPLAYER: HOSTING %d", s->players); dot = UC_GREEN_B; break;
        case ZS_CONNECTING: snprintf(b, sizeof b, "MULTIPLAYER: JOINING%s", ui_dots(now)); dot = UC_WARN; break;
        case ZS_JOINED: snprintf(b, sizeof b, "MULTIPLAYER: JOINED %d", s->players); dot = UC_GREEN_B; break;
        case ZS_FAILED: snprintf(b, sizeof b, "MULTIPLAYER MOD !"); dot = UC_ERR; break;
        default: snprintf(b, sizeof b, "MULTIPLAYER MOD"); break;
        }
        (void)st;
        int lh = L_lh(L, 0), tw = L_tw(L, 0, b), w = tw + SC(38), h = lh + SC(14);
        if (s->state == ZS_CONNECTING) w = L_tw(L, 0, "MULTIPLAYER: JOINING...") + SC(38);
        u->lx = margin; u->ly = margin; u->lw = w; u->lh = h; u->launcher_visible = 1;
        ui_addw(u, W_LAUNCH, WK_BTN, u->lx, u->ly, w, h, 1);
        uint32_t f = u->pressed == W_LAUNCH && u->hover == W_LAUNCH ? 0xFF1B2D4Bu : u->hover == W_LAUNCH ? 0xFF3A5E94u : 0xE02C4A78u;
        d_rect(d, u->lx, u->ly, w, h, f); d_frame(d, u->lx, u->ly, w, h, ui_imax(1, SC(1)), UC_BLUE_B);
        int ds = SC(9); d_rect(d, u->lx + SC(10), u->ly + (h - ds) / 2, ds, ds, dot);
        d_text(d, 0, u->lx + SC(10) + ds + SC(8), u->ly + (h - lh) / 2, UC_TEXT, b);
        u->view = V_CLOSED; return;
    }
    u->view = ui_view_of(u, s);
    if (u->view == V_CLOSED) return;
    // ---- panel geometry
    d_rect(d, 0, 0, fbw, fbh, UC_BACKDROP);
    int pw = ui_imin(SC(520), fbw - 2 * ui_imin(margin, fbw / 8)); if (pw < 40) pw = ui_imax(fbw - 4, 1);
    int ph_max = fbh - 2 * ui_imin(margin, fbh / 8); if (ph_max < 40) ph_max = ui_imax(fbh - 4, 1);
    // pass 1 measures the content height with a dry run into a scratch draw list, pass 2 draws centred
    static UiDraw scratch; int content_h = 0;
    for (int pass = 0; pass < 2; pass++) {
        UiDraw *dd = pass == 0 ? &scratch : d; if (pass == 0) { scratch.n = 0; scratch.overflow = 0; } L->d = dd;
        int saved_nw = u->nw; int saved_clip = u->clipped;
        int ph = pass == 0 ? ph_max : ui_imin(ph_max, content_h);
        int px = (fbw - pw) / 2, py = (fbh - ph) / 2; if (px < 0) px = 0; if (py < 0) py = 0;
        if (pass == 1) { u->px = px; u->py = py; u->pw = pw; u->ph = ph; d_rect(dd, px, py, pw, ph, UC_PANEL); d_frame(dd, px, py, pw, ph, ui_imax(1, SC(1)), UC_BORDER); }
        L->pad = SC(18); L->cx = px + L->pad; L->cw = pw - 2 * L->pad; L->cy = py + SC(14); L->bottom = py + ph - SC(10);
        // title bar
        { int lh = L_lh(L, 2); d_text(dd, 2, L->cx, L->cy, UC_TEXT, "MULTIPLAYER");
          char hk[40], t[80]; ui_hotkey_name(u, hk, sizeof hk); if (u->hotkey) snprintf(t, sizeof t, "mod %s   [%s]", u->version ? u->version : "", hk); else snprintf(t, sizeof t, "mod %s", u->version ? u->version : "");
          d_text(dd, 1, L->cx + L_tw(L, 2, "MULTIPLAYER") + SC(12), L->cy + lh - L_lh(L, 1) - SC(2), UC_MUTED, t);
          int cb = lh + SC(4); L_button(L, W_CLOSE, L->cx + L->cw - cb, L->cy - SC(2), cb, cb, "X", UC_OFF, UC_OFF_B, 1, 0);
          L->cy += lh + SC(10); d_rect(dd, L->cx, L->cy - SC(5), L->cw, ui_imax(1, SC(1)), UC_BORDER); }
        int bw = L->cw, bh = L_lh(L, 0) + SC(16);
        switch (u->view) {
        case V_INACTIVE: L_wrap(L, 0, UC_WARN, s->err[0] ? s->err : "The multiplayer mod is not active.", 4); L_gap(L, 6);
            L_wrap(L, 1, UC_MUTED, "Check that mods\\zar-multiplayer\\zar.ini contains the line: role = menu. See README.txt.", 3); break;
        case V_HOME: {
            const char *why = ui_block_reason(s); int ok = !why[0];
            if (s->state == ZS_FAILED && s->fail != ZF_CANCELLED) { L_wrap(L, 0, UC_ERR, ui_fail_text(s->fail), 4); L_gap(L, 4); }
            else if (s->state == ZS_IDLE || s->state == ZS_FAILED) { L_text(L, 0, UC_MUTED, "You are not in a multiplayer session."); L_gap(L, 4); }
            if (!ok) { L_wrap(L, 1, UC_WARN, why, 3); L_gap(L, 4); }
            int bhh = bh + SC(8);
            L_button(L, W_HOST, L->cx, L->cy, bw, bhh, "HOST A GAME", UC_GREEN, UC_GREEN_B, ok, 2); L->cy += bhh + SC(4);
            L_text(L, 1, UC_MUTED, "Start a session on this PC. Friends join with your address and password."); L_gap(L, 10);
            L_button(L, W_JOIN, L->cx, L->cy, bw, bhh, "JOIN A GAME", UC_BLUE, UC_BLUE_B, ok, 2); L->cy += bhh + SC(4);
            L_text(L, 1, UC_MUTED, "Join a friend's session. You need their address and password."); L_gap(L, 10);
            L_button(L, W_HOSTSTEAM, L->cx, L->cy, bw, bhh, "HOST WITH STEAM", UC_GREEN, UC_GREEN_B, ok && s->steam_avail, 2); L->cy += bhh + SC(4);
            if (s->steam_avail) { L_text(L, 1, UC_MUTED, "No port forwarding: invite your Steam friends. New, not yet tested between real PCs."); L_wrap(L, 1, UC_MUTED, "To join a Steam host, just accept the Steam invite you receive.", 2); }
            else L_wrap(L, 1, UC_WARN, s->steam_why[0] ? s->steam_why : "Steam is not available.", 3);
            break; }
        case V_JOIN: {
            const char *why = ui_block_reason(s); int ok = !why[0];
            d_text(dd, 2, L->cx, L->cy, UC_TEXT, "JOIN A GAME"); L->cy += L_lh(L, 2) + SC(8);
            L_text(L, 1, UC_MUTED, "Host address (ask the host)"); int pb = L_tw(L, 1, "PASTE") + SC(24); int fw = L->cw - pb - SC(8);
            int fy = L->cy; L_field(L, W_ADDR, L->cx, fy, fw, &u->addr, 0, 1);
            L_button(L, W_PASTE_A, L->cx + fw + SC(8), fy, pb, L_lh(L, 0) + SC(12), "PASTE", UC_BLUE, UC_BLUE_B, 1, 1);
            L_text(L, 1, UC_MUTED, "Password (the host's session key)");
            int sb = L_tw(L, 1, "SHOW") + SC(24); fw = L->cw - pb - sb - SC(16); fy = L->cy; L_field(L, W_PASS, L->cx, fy, fw, &u->pass, 1, u->show_j);
            L_button(L, W_SHOW, L->cx + fw + SC(8), fy, sb, L_lh(L, 0) + SC(12), u->show_j ? "HIDE" : "SHOW", UC_BLUE, UC_BLUE_B, 1, 1);
            L_button(L, W_PASTE_P, L->cx + fw + sb + SC(16), fy, pb, L_lh(L, 0) + SC(12), "PASTE", UC_BLUE, UC_BLUE_B, 1, 1);
            if (u->msg[0]) L_wrap(L, 0, u->msg_col, u->msg, 2);
            if (s->state == ZS_FAILED && s->fail != ZF_CANCELLED) L_wrap(L, 0, UC_ERR, ui_fail_text(s->fail), 4);
            if (!ok) L_wrap(L, 1, UC_WARN, why, 3);
            L_gap(L, 6); int w2 = (L->cw - SC(10)) * 2 / 3; int by = L->cy;
            L_button(L, W_DOJOIN, L->cx, by, w2, bh, "JOIN", UC_GREEN, UC_GREEN_B, ok, 0); L_button(L, W_BACK, L->cx + w2 + SC(10), by, L->cw - w2 - SC(10), bh, "BACK", UC_OFF, UC_OFF_B, 1, 0); L->cy += bh + SC(4);
            break; }
        case V_HOST_FORM: {
            const char *why = ui_block_reason(s); int ok = !why[0];
            d_text(dd, 2, L->cx, L->cy, UC_TEXT, "HOST A GAME"); L->cy += L_lh(L, 2) + SC(8);
            { char ph[200]; ui_port_hint(ph, sizeof ph, u->form_game); L_wrap(L, 1, UC_MUTED, ph, 3); L_gap(L, 6); }
            L_text(L, 1, UC_MUTED, "Password (friends need it to join)");
            int sb = L_tw(L, 1, "SHOW") + SC(24), nb = L_tw(L, 1, "NEW") + SC(24); int fw = L->cw - sb - nb - SC(16); int fy = L->cy;
            L_field(L, W_HPASS, L->cx, fy, fw, &u->hpass, 1, u->show_h);
            L_button(L, W_HSHOW, L->cx + fw + SC(8), fy, sb, L_lh(L, 0) + SC(12), u->show_h ? "HIDE" : "SHOW", UC_BLUE, UC_BLUE_B, 1, 1);
            L_button(L, W_NEWKEY, L->cx + fw + sb + SC(16), fy, nb, L_lh(L, 0) + SC(12), "NEW", UC_BLUE, UC_BLUE_B, 1, 1);
            if (u->msg[0]) L_wrap(L, 0, u->msg_col, u->msg, 2);
            if (s->state == ZS_FAILED && s->fail != ZF_CANCELLED) L_wrap(L, 0, UC_ERR, ui_fail_text(s->fail), 4);
            if (!ok) L_wrap(L, 1, UC_WARN, why, 3);
            L_gap(L, 6); int w2 = (L->cw - SC(10)) * 2 / 3; int by = L->cy;
            L_button(L, W_START, L->cx, by, w2, bh, "START HOSTING", UC_GREEN, UC_GREEN_B, ok, 0); L_button(L, W_BACK, L->cx + w2 + SC(10), by, L->cw - w2 - SC(10), bh, "BACK", UC_OFF, UC_OFF_B, 1, 0); L->cy += bh + SC(4);
            break; }
        case V_CONNECTING: {
            char t[120]; if (s->steam_mode == 2) snprintf(t, sizeof t, "Joining through Steam%s", ui_dots(now)); else snprintf(t, sizeof t, "Connecting to %s%s", s->peer[0] ? s->peer : "the host", ui_dots(now)); d_text(dd, 0, L->cx, L->cy, UC_TEXT, t); L->cy += L_lh(L, 0) + SC(8);
            if (s->steam_mode == 2) { if (s->steam_status[0]) { char st2[130]; snprintf(st2, sizeof st2, "Steam: %s", s->steam_status); L_wrap(L, 0, UC_MUTED, st2, 2); L_gap(L, 4); } L_wrap(L, 1, UC_MUTED, "Joining the host's Steam lobby, then the multiplayer connection. This can take a few seconds.", 3); }
            else L_wrap(L, 1, UC_MUTED, "Checking the address and password, then joining the game. This can take a few seconds.", 3); L_gap(L, 10);
            L_button(L, W_CANCEL, L->cx, L->cy, bw, bh, "CANCEL", UC_RED, UC_RED_B, 1, 0); L->cy += bh + SC(4); break; }
        case V_LEAVING: L_text(L, 0, UC_TEXT, "Leaving the session..."); break;
        case V_HOSTING: case V_JOINED: {
            int hosting = u->view == V_HOSTING;
            char t[96];
            int st_host = hosting && s->steam_mode == 1;
            if (s->state == ZS_STARTING_HOST) snprintf(t, sizeof t, st_host ? "Starting to host with Steam%s" : "Starting to host%s", ui_dots(now));
            else if (st_host) snprintf(t, sizeof t, "Steam: lobby open, %d player%s", s->players, s->players == 1 ? "" : "s");
            else if (hosting) snprintf(t, sizeof t, s->players >= 2 ? "HOSTING   %d players" : "HOSTING   waiting for players", s->players);
            else snprintf(t, sizeof t, s->steam_mode == 2 ? "CONNECTED THROUGH STEAM   %d players" : "CONNECTED   %d players", s->players);
            d_text(dd, 2, L->cx, L->cy, UC_OK, t); L->cy += L_lh(L, 2) + SC(8);
            if (!hosting) { if (s->steam_mode == 2) snprintf(t, sizeof t, "You are player %d. Connected through Steam.", s->my_index); else snprintf(t, sizeof t, "You are player %d. Host: %s", s->my_index, s->peer[0] ? s->peer : "?"); L_text(L, 0, UC_MUTED, t); L_gap(L, 4); }
            if (st_host && s->state != ZS_STARTING_HOST) {
                if (s->steam_status[0] && strcmp(s->steam_status, "lobby open")) { L_wrap(L, 0, UC_WARN, s->steam_status, 2); L_gap(L, 4); }
                int bhh = bh; L_button(L, W_INVITE, L->cx, L->cy, bw, bhh, "INVITE FRIENDS", UC_BLUE, UC_BLUE_B, s->steam_overlay, 0); L->cy += bhh + SC(4);
                if (!s->steam_overlay) { L_wrap(L, 1, UC_WARN, "The Steam overlay is not available, so the invite dialog cannot open. Turn the Steam overlay on for this game in Steam, restart the game and host again.", 4); L_gap(L, 4); }
                else { L_wrap(L, 1, UC_MUTED, "Friends you invite join by accepting the Steam invite. No password, no port forwarding.", 2); L_gap(L, 4); }
            }
            if (hosting && !st_host && s->state != ZS_STARTING_HOST) {
                L_text(L, 1, UC_MUTED, "Password");
                int sb = L_tw(L, 1, "SHOW") + SC(24), cb = L_tw(L, 1, "COPY") + SC(24), fw = L->cw - sb - cb - SC(16), fy = L->cy; UiField kf; memset(&kf, 0, sizeof kf); kf.mode = 1; kf.max = KEY_MAX_UI;
                uf_set(&kf, u->host_key); kf.cur = 0; L_field(L, 0, L->cx, fy, fw, &kf, 1, u->show_k);     // display only: id 0 = not a widget
                if (u->nw > 0 && u->w[u->nw - 1].id == 0) u->nw--;
                L_button(L, W_SHOWKEY, L->cx + fw + SC(8), fy, sb, L_lh(L, 0) + SC(12), u->show_k ? "HIDE" : "SHOW", UC_BLUE, UC_BLUE_B, 1, 1);
                L_button(L, W_COPYKEY, L->cx + fw + sb + SC(16), fy, cb, L_lh(L, 0) + SC(12), "COPY", UC_BLUE, UC_BLUE_B, 1, 1);
                memset(&kf, 0, sizeof kf);
                { char ph[200]; int g = s->game_port > 0 ? s->game_port : u->form_game; ui_port_hint(ph, sizeof ph, g); L_wrap(L, 1, UC_MUTED, ph, 3); L_gap(L, 4); }
            }
            if (u->msg[0]) L_wrap(L, 0, u->msg_col, u->msg, 2);
            if (s->players > 0) ui_players(L, s);
            if (s->modified) { L_wrap(L, 1, UC_WARN, "This run of the game was played with a multiplayer session: its scores are not uploaded to the leaderboards until the game is restarted.", 3); L_gap(L, 4); }
            L_button(L, hosting ? W_STOP : W_LEAVE, L->cx, L->cy, bw, bh, hosting ? "STOP HOSTING" : "LEAVE", UC_RED, UC_RED_B, 1, 0); L->cy += bh + SC(4);
            break; }
        default: break;
        }
        if (u->view != V_HOSTING && u->view != V_JOINED && s->modified) { L_gap(L, 4); L_wrap(L, 1, UC_WARN, "Scores of this run of the game are not uploaded to the leaderboards (restart the game to upload again).", 3); }
        if (pass == 0) { content_h = L->cy - py + SC(14); if (content_h < SC(120)) content_h = SC(120); u->nw = saved_nw; u->clipped = saved_clip; }
    }
}
#undef SC

// ------------------------------------------------------------------ events
static UiW *ui_hit(Ui *u, int x, int y) { for (int i = u->nw - 1; i >= 0; i--) { UiW *w = &u->w[i]; if (x >= w->x && x < w->x + w->w && y >= w->y && y < w->y + w->h) return w; } return NULL; }
static UiField *ui_field_of(Ui *u, int id) { return id == W_ADDR ? &u->addr : id == W_PASS ? &u->pass : id == W_HPASS ? &u->hpass : NULL; }
static int ui_focusable(const UiW *w) { return w->enabled && w->id != W_LAUNCH; }
static void ui_focus_move(Ui *u, int dir) {
    int n = 0, cur = -1, idx[UI_MAXW]; for (int i = 0; i < u->nw; i++) if (ui_focusable(&u->w[i])) { if (u->w[i].id == u->focus) cur = n; idx[n++] = i; }
    if (!n) return; int k = cur < 0 ? (dir > 0 ? 0 : n - 1) : (cur + dir + n) % n; u->focus = u->w[idx[k]].id;
}
// the default (Enter) button of the current view, 0 = none
static int ui_default_button(const Ui *u) {
    switch (u->view) { case V_JOIN: return W_DOJOIN; case V_HOST_FORM: return W_START; case V_CONNECTING: return 0; default: return 0; }
}
static const UiW *ui_find(const Ui *u, int id) { for (int i = 0; i < u->nw; i++) if (u->w[i].id == id) return &u->w[i]; return NULL; }
static void ui_activate(Ui *u, int id, int64_t now) {
    const UiW *w = ui_find(u, id); if (!w || !w->enabled) return;
    switch (id) {
    case W_LAUNCH: ui_open(u); break;
    case W_CLOSE: ui_close(u); break;
    case W_HOST: u->page = PG_HOST; u->focus = 0; u->msg[0] = 0; break;
    case W_JOIN: u->page = PG_JOIN; u->focus = u->addr.len ? W_PASS : W_ADDR; u->msg[0] = 0; break;
    case W_BACK: u->page = PG_HOME; u->focus = 0; u->show_j = u->show_h = 0; u->msg[0] = 0; break;
    case W_SHOW: u->show_j = !u->show_j; break; case W_HSHOW: u->show_h = !u->show_h; break; case W_SHOWKEY: u->show_k = !u->show_k; break;
    case W_LAN0: u->host_lan = 0; break; case W_LAN1: u->host_lan = 1; break;
    case W_PASTE_A: u->focus = W_ADDR; ui_act(u, UA_PASTE, W_ADDR); break; case W_PASTE_P: u->focus = W_PASS; ui_act(u, UA_PASTE, W_PASS); break;
    case W_NEWKEY: ui_act(u, UA_NEWKEY, 0); break;
    case W_DOJOIN: u->msg[0] = 0; u->addr_touched = 1; ui_act(u, UA_JOIN, 0); break;
    case W_START: u->msg[0] = 0; ui_act(u, UA_HOST, 1); break;      // the panel always hosts for other PCs (a window on the same PC joins 127.0.0.1)
    case W_CANCEL: ui_act(u, UA_CANCEL, 0); break;
    case W_HOSTSTEAM: u->msg[0] = 0; ui_act(u, UA_HOST_STEAM, 0); break;
    case W_INVITE: ui_act(u, UA_STEAM_INVITE, 0); break;
    case W_LEAVE: case W_STOP: ui_act(u, UA_LEAVE, 0); break;
    case W_COPYKEY: ui_act(u, UA_COPY_KEY, 0); break;
    default: break;
    }
    (void)now;
}
static int kd_get(const Ui *u, int k) { return k >= 0 && k < 512 && (u->kdown[k >> 3] >> (k & 7) & 1); }
static void kd_set(Ui *u, int k, int v) { if (k >= 0 && k < 512) { if (v) u->kdown[k >> 3] |= (uint8_t)(1 << (k & 7)); else u->kdown[k >> 3] &= (uint8_t)~(1 << (k & 7)); } }
// One event from the game's event callback. Returns 1 = the panel consumed it (the game must not see it), 0 = pass it on. Call ui_build at least once before (the widget rectangles).
static int ui_event(Ui *u, const UiEv *e, int64_t now) {
    if (e->type == UE_MMOVE) { u->mx = e->x; u->my = e->y; u->have_mouse = 1; UiW *h = ui_hit(u, e->x, e->y); u->hover = h && h->enabled ? h->id : 0; return u->open; }
    if (e->type == UE_KEYDOWN) {
        int m = e->mods & (UM_SHIFT | UM_CTRL | UM_ALT);
        if (u->hotkey && e->key == u->hotkey && m == u->hotmods && !e->rep) { ui_toggle(u); kd_set(u, e->key, 1); return 1; }
        if (u->hotkey && e->key == u->hotkey && m == u->hotmods) return 1;               // auto-repeat of the hotkey
        if (!u->open) return 0;
        kd_set(u, e->key, 1);
        if (e->key == UK_ESC) { ui_close(u); return 1; }
        if (e->key == UK_TAB) { ui_focus_move(u, (e->mods & UM_SHIFT) ? -1 : 1); return 1; }
        UiField *f = ui_field_of(u, u->focus);
        if (e->key == UK_ENTER || e->key == UK_KPENTER) {
            if (!f && u->focus && ui_find(u, u->focus)) ui_activate(u, u->focus, now); else { int b = ui_default_button(u); if (b) ui_activate(u, b, now); }
            return 1;
        }
        if (f) {
            if ((e->mods & UM_CTRL) && e->key == 'V') { ui_act(u, UA_PASTE, u->focus); return 1; }
            if ((e->mods & UM_CTRL) && e->key == 'C') { ui_act(u, UA_COPY_FIELD, u->focus); return 1; }
            if (e->key == UK_LEFT || e->key == UK_RIGHT || e->key == UK_HOME || e->key == UK_END || e->key == UK_BACKSPACE || e->key == UK_DELETE || ((e->mods & UM_CTRL) && e->key == 'A')) {
                uf_key(f, e->key, e->mods); if (u->focus == W_ADDR || u->focus == W_PASS) { if (u->focus == W_ADDR) u->addr_touched = 1; else u->pass_touched = 1; } }
            return 1;
        }
        if (e->key == UK_SPACE && u->focus) { ui_activate(u, u->focus, now); return 1; }
        if (e->key == UK_DOWN || e->key == UK_RIGHT) { ui_focus_move(u, 1); return 1; }
        if (e->key == UK_UP || e->key == UK_LEFT) { ui_focus_move(u, -1); return 1; }
        return 1;
    }
    if (e->type == UE_KEYUP) { if (kd_get(u, e->key)) { kd_set(u, e->key, 0); return 1; } return 0; }
    if (e->type == UE_CHAR) {
        if (!u->open) return 0;
        UiField *f = ui_field_of(u, u->focus);
        if (f && e->ch >= 32 && e->ch < 127 && !(e->mods & UM_CTRL)) { if (uf_insert(f, e->ch)) { if (u->focus == W_ADDR) u->addr_touched = 1; else if (u->focus == W_PASS) u->pass_touched = 1; } }
        return 1;
    }
    if (e->type == UE_SCROLL) return u->open;
    if (e->type == UE_MDOWN) {
        u->mx = e->x; u->my = e->y; u->have_mouse = 1; UiW *h = ui_hit(u, e->x, e->y);
        if (!u->open) { if (h && h->id == W_LAUNCH && e->btn == 0) { u->pressed = W_LAUNCH; u->hover = W_LAUNCH; if (e->btn >= 0 && e->btn < 8) u->mdown[e->btn] = 1; return 1; } return 0; }
        if (e->btn >= 0 && e->btn < 8) u->mdown[e->btn] = 1;
        if (e->btn == 0 && h && h->enabled) {
            u->pressed = h->id; u->hover = h->id;
            if (h->kind == WK_FIELD) {
                u->focus = h->id; UiField *f = ui_field_of(u, h->id);
                if (f) { f->sel = 0; /* caret from the click: measured by the renderer's metrics at the next build (cheap approximation: end of text if beyond) */ }
            } else if (h->kind == WK_BTN || h->kind == WK_CHECK) u->focus = h->id;
        } else if (e->btn == 0) { u->pressed = 0; if (!(e->x >= u->px && e->x < u->px + u->pw && e->y >= u->py && e->y < u->py + u->ph)) u->focus = 0; }
        return 1;
    }
    if (e->type == UE_MUP) {
        int had = e->btn >= 0 && e->btn < 8 && u->mdown[e->btn]; if (!had) return 0;
        u->mdown[e->btn] = 0; UiW *h = ui_hit(u, e->x, e->y);
        if (e->btn == 0 && u->pressed) { int id = u->pressed; u->pressed = 0; if (h && h->id == id && h->kind != WK_FIELD) ui_activate(u, id, now); }
        return 1;
    }
    return 0;
}
// a click inside a text field places the caret: needs the metrics, so the glue calls this right after ui_event for a left MDOWN that the panel consumed (it only acts when a field is focused and hit)
static void ui_click_caret(Ui *u, const UiMetrics *m, int x, int y) {
    UiW *h = ui_hit(u, x, y); if (!h || h->kind != WK_FIELD) return; UiField *f = ui_field_of(u, h->id); if (!f) return;
    UiL L; memset(&L, 0, sizeof L); L.m = m; L.sc = u->sc; int ix = h->x + (int)(8 * u->sc + 0.5f);
    int show = h->id == W_PASS ? u->show_j : h->id == W_HPASS ? u->show_h : 1; int mask = h->id != W_ADDR;
    f->cur = ui_field_hit_caret(&L, f, mask, show, ix, x); f->sel = 0;
}
#endif
