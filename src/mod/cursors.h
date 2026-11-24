// cursors.h (stage 10) - pure (no Windows API) logic of "every player sees every other player's cursor, name plate and pings".
// Used by zarhook.c (in the game) and by test\tests_s10.inc (offline). PRESENTATION ONLY: nothing here touches simulation state or what the game sends for the lockstep.
//
// What the unmodified game does (stage10\analysis\cursors.md): the partner's cursor is ONE global state (visible byte, world x, world y) that the game's own handler of the Cursor
// message (kind 19: u8 visible, f32 x, f32 y) fills, plus a list of 8 pings that the handler of the Mark message (kind 20: f32 x, f32 y) fills. The draw code reads exactly that.
// With a host and ONE guest the game's own frames carry everything and the mod changes nothing (no frame of this file is ever produced).
// With more guests the host relays every guest's cursor / ping to the machines that cannot see it natively, over the DLL control channel (never a game stream, never in front of a
// lockstep frame), as the private frames below. Frames from the network are parsed strictly (lengths, ranges, finite floats); a malformed one drops the control link like any other.
//
//   host   --(K_P3_CUR / K_P3_MARK, control channel)-->  guest j     origin = guest index 1..NG_MAX whose cursor / ping this is
//   guest  --(K_P3_CURUP / K_P3_MARKUP, control channel)-> host      development self-test only (ZAR_CURSOR_SELFTEST=1): a synthetic cursor of the guest itself
//
// Who needs which origin (native = delivered by the game's own frames):  origin 0 (host): native to every guest.  origin 1: native to the host only.  origin g >= 2: native to nobody.
// So frames are produced only for origin >= 1 towards guests j != origin, except (origin 1 -> host), which the host game gets by itself.
#ifndef CURSORS_H
#define CURSORS_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "plan3.h"

#define CUR_K_CURSOR 19       // = K_CURSOR / K_MARK of relay.h (not included here)
#define CUR_K_MARK 20
#define K_P3_CUR    0x37      // host->guest: u8 origin (0..NG_MAX; 0 only in the self-test), u8 visible (0/1), f32 x, f32 y   (11 bytes)
#define K_P3_MARK   0x38      // host->guest: u8 origin, f32 x, f32 y                                                          (10 bytes)
#define K_P3_CURUP  0x39      // guest->host (self-test): u8 visible, f32 x, f32 y                                              (10 bytes)
#define K_P3_MARKUP 0x3A      // guest->host (self-test): f32 x, f32 y                                                          (9 bytes)
#define CUR_P (NG_MAX + 1)    // players 0..NG_MAX
#define CUR_MIN_MS 40         // per destination: at most one batch every 40 ms (25 Hz); every batch carries only the LATEST state of each origin (lossy by design)
#define CUR_MARKQ 8           // pending pings per destination; the oldest is dropped when full
#define CUR_LIM_DEFAULT 1.0e7f   // the game's own range check of the coordinates is |v| < 1e7 (float constant at rva 0x60eda0)
#define CUR_NAME 33

static uint32_t cur_u32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static float cur_f32(const uint8_t *p) { uint32_t u = cur_u32(p); float f; memcpy(&f, &u, 4); return f; }
static void cur_put_f32(uint8_t *p, float f) { uint32_t u; memcpy(&u, &f, 4); p[0] = (uint8_t)u; p[1] = (uint8_t)(u >> 8); p[2] = (uint8_t)(u >> 16); p[3] = (uint8_t)(u >> 24); }
static int cur_coord_ok(float v, float lim) { return fabsf(v) < lim; }        // false for NaN, +-inf and anything out of range (same test as the game's handler)

// ---- wire: the game's own frames (as sent by a client's game; parsed from an untrusted guest) ----
// Cursor: [19][u8 visible][f32 x][f32 y]   (the game accepts any length >= 10)       Mark: [20][f32 x][f32 y]   (any length >= 9)
static int cur_parse_game_cursor(const uint8_t *f, uint32_t n, float lim, int *vis, float *x, float *y) {
    if (n < 10 || f[0] != CUR_K_CURSOR) return 0;
    float a = cur_f32(f + 2), b = cur_f32(f + 6);
    if (!cur_coord_ok(a, lim) || !cur_coord_ok(b, lim)) return 0;
    *vis = f[1] != 0; *x = a; *y = b; return 1;
}
static int cur_parse_game_mark(const uint8_t *f, uint32_t n, float lim, float *x, float *y) {
    if (n < 9 || f[0] != CUR_K_MARK) return 0;
    float a = cur_f32(f + 1), b = cur_f32(f + 5);
    if (!cur_coord_ok(a, lim) || !cur_coord_ok(b, lim)) return 0;
    *x = a; *y = b; return 1;
}
// ---- wire: private control frames ----
static uint32_t cur_enc_cur(uint8_t *f, int origin, int vis, float x, float y) { f[0] = K_P3_CUR; f[1] = (uint8_t)origin; f[2] = vis ? 1 : 0; cur_put_f32(f + 3, x); cur_put_f32(f + 7, y); return 11; }
static uint32_t cur_enc_mark(uint8_t *f, int origin, float x, float y) { f[0] = K_P3_MARK; f[1] = (uint8_t)origin; cur_put_f32(f + 2, x); cur_put_f32(f + 6, y); return 10; }
static uint32_t cur_enc_curup(uint8_t *f, int vis, float x, float y) { f[0] = K_P3_CURUP; f[1] = vis ? 1 : 0; cur_put_f32(f + 2, x); cur_put_f32(f + 6, y); return 10; }
static uint32_t cur_enc_markup(uint8_t *f, float x, float y) { f[0] = K_P3_MARKUP; cur_put_f32(f + 1, x); cur_put_f32(f + 5, y); return 9; }
// strict decoders: exact length, origin in range, visible 0/1, finite in-range floats. 0 = malformed.
static int cur_parse_ctl_cur(const uint8_t *f, uint32_t n, float lim, int *origin, int *vis, float *x, float *y) {
    if (n != 11 || f[0] != K_P3_CUR || f[1] > NG_MAX || f[2] > 1) return 0;
    float a = cur_f32(f + 3), b = cur_f32(f + 7); if (!cur_coord_ok(a, lim) || !cur_coord_ok(b, lim)) return 0;
    *origin = f[1]; *vis = f[2]; *x = a; *y = b; return 1;
}
static int cur_parse_ctl_mark(const uint8_t *f, uint32_t n, float lim, int *origin, float *x, float *y) {
    if (n != 10 || f[0] != K_P3_MARK || f[1] > NG_MAX) return 0;
    float a = cur_f32(f + 2), b = cur_f32(f + 6); if (!cur_coord_ok(a, lim) || !cur_coord_ok(b, lim)) return 0;
    *origin = f[1]; *x = a; *y = b; return 1;
}
static int cur_parse_ctl_curup(const uint8_t *f, uint32_t n, float lim, int *vis, float *x, float *y) {
    if (n != 10 || f[0] != K_P3_CURUP || f[1] > 1) return 0;
    float a = cur_f32(f + 2), b = cur_f32(f + 6); if (!cur_coord_ok(a, lim) || !cur_coord_ok(b, lim)) return 0;
    *vis = f[1]; *x = a; *y = b; return 1;
}
static int cur_parse_ctl_markup(const uint8_t *f, uint32_t n, float lim, float *x, float *y) {
    if (n != 9 || f[0] != K_P3_MARKUP) return 0;
    float a = cur_f32(f + 1), b = cur_f32(f + 5); if (!cur_coord_ok(a, lim) || !cur_coord_ok(b, lim)) return 0;
    *x = a; *y = b; return 1;
}

// =====================================================================================
// host side: per-origin latest state, per-destination coalescing and rate limit, ping queues
// =====================================================================================
typedef struct { int valid; int vis; float x, y; uint32_t ver; } CurSt;
typedef struct { uint8_t origin; float x, y; int64_t t; } CurMk;      // t: arrival time (ms) in the display queue, so a ping that waited too long is not shown late
typedef struct { int is_mark; int origin; int vis; float x, y; uint32_t ver; } CurOut;
typedef struct CurHub {
    float lim; int selftest;
    CurSt st[CUR_P];
    uint32_t sent_ver[CUR_P][CUR_P]; uint8_t sent_vis[CUR_P][CUR_P];            // [dest][origin]: what dest was last told
    int64_t last_ms[CUR_P];                                                      // per destination: last batch
    CurMk mq[CUR_P][CUR_MARKQ]; int mn[CUR_P];                                   // pending pings per destination
    int64_t tok_ms[CUR_P]; int tok[CUR_P];                                       // per origin ping rate limit (token bucket)
    uint64_t n_cur_in, n_mark_in, n_bad, n_rate_drop, n_q_drop, n_cur_out, n_mark_out;
    void *ud; void (*pub)(void *ud, int origin, int is_mark, int vis, float x, float y);   // the HOST machine's own display (origin >= 2; any origin but 0 in the self-test)
} CurHub;
static void cur_hub_init(CurHub *H, float lim) { memset(H, 0, sizeof *H); H->lim = lim > 0 ? lim : CUR_LIM_DEFAULT; for (int i = 0; i < CUR_P; i++) { H->tok[i] = 6; H->last_ms[i] = -1000000; } }
// does destination dest (0 = the host machine, served through pub; 1.. = a guest, served with frames) need a private frame for this origin?
static int cur_need(const CurHub *H, int dest, int origin) {
    if (dest == origin || dest < 0 || origin < 0 || dest >= CUR_P || origin >= CUR_P) return 0;
    if (H->selftest) return 1;
    if (origin == 0) return 0;                  // the host's own cursor / pings reach every guest through the game's frames
    if (dest == 0 && origin == 1) return 0;     // guest 1's reach the host game through the game's own connection
    return 1;
}
static void cur_hub_set(CurHub *H, int origin, int vis, float x, float y) {      // values already validated
    if (origin < 0 || origin >= CUR_P) return;
    CurSt *s = &H->st[origin];
    if (s->valid && s->vis == vis && s->x == x && s->y == y) return;             // nothing changed: nothing to forward
    s->valid = 1; s->vis = vis; s->x = x; s->y = y; s->ver++; H->n_cur_in++;
    if (H->pub && cur_need(H, 0, origin)) H->pub(H->ud, origin, 0, vis, x, y);
}
static void cur_hub_mark_set(CurHub *H, int origin, float x, float y, int64_t now_ms) {
    if (origin < 0 || origin >= CUR_P) return;
    int64_t dt = now_ms - H->tok_ms[origin]; if (dt < 0) dt = 0;                 // refill 3 per second, burst 6
    if (dt >= 333) { int add = (int)(dt / 333); H->tok[origin] += add; if (H->tok[origin] > 6) H->tok[origin] = 6; H->tok_ms[origin] = now_ms; }
    if (H->tok[origin] <= 0) { H->n_rate_drop++; return; }
    H->tok[origin]--; H->n_mark_in++;
    for (int d = 1; d < CUR_P; d++) if (cur_need(H, d, origin)) {
        if (H->mn[d] == CUR_MARKQ) { memmove(&H->mq[d][0], &H->mq[d][1], (CUR_MARKQ - 1) * sizeof H->mq[d][0]); H->mn[d]--; H->n_q_drop++; }
        H->mq[d][H->mn[d]].origin = (uint8_t)origin; H->mq[d][H->mn[d]].x = x; H->mq[d][H->mn[d]].y = y; H->mn[d]++;
    }
    if (H->pub && cur_need(H, 0, origin)) H->pub(H->ud, origin, 1, 0, x, y);
}
// frames as the game's client sent them (origin = the sender's guest index 1..NG_MAX). 1 = accepted
static int cur_hub_cursor(CurHub *H, int origin, const uint8_t *f, uint32_t n) {
    int vis; float x, y;
    if (origin < 1 || origin >= CUR_P || !cur_parse_game_cursor(f, n, H->lim, &vis, &x, &y)) { H->n_bad++; return 0; }
    cur_hub_set(H, origin, vis, x, y); return 1;
}
static int cur_hub_mark(CurHub *H, int origin, const uint8_t *f, uint32_t n, int64_t now_ms) {
    float x, y;
    if (origin < 1 || origin >= CUR_P || !cur_parse_game_mark(f, n, H->lim, &x, &y)) { H->n_bad++; return 0; }
    cur_hub_mark_set(H, origin, x, y, now_ms); return 1;
}
// origin left the session: its cursor disappears everywhere (a clear frame follows at the next collect), its queued pings are dropped
static void cur_hub_leave(CurHub *H, int origin) {
    if (origin < 0 || origin >= CUR_P) return;
    CurSt *s = &H->st[origin];
    if (s->valid || s->vis) { s->valid = 0; s->vis = 0; s->ver++; if (H->pub && cur_need(H, 0, origin)) H->pub(H->ud, origin, 0, 0, 0.f, 0.f); }
    for (int d = 0; d < CUR_P; d++) {
        int k = 0; for (int i = 0; i < H->mn[d]; i++) if (H->mq[d][i].origin != origin) H->mq[d][k++] = H->mq[d][i];
        H->mn[d] = k;
    }
}
// destination d left (or joined again): it gets a full fresh state next time
static void cur_hub_dest_reset(CurHub *H, int d) {
    if (d < 0 || d >= CUR_P) return;
    memset(H->sent_ver[d], 0, sizeof H->sent_ver[d]); memset(H->sent_vis[d], 0, sizeof H->sent_vis[d]); H->mn[d] = 0; H->last_ms[d] = -1000000;
    for (int o = 0; o < CUR_P; o++) H->sent_ver[d][o] = H->st[o].ver;           // a destination that joins late does not replay history: only later changes are sent
    for (int o = 0; o < CUR_P; o++) if (H->st[o].valid && H->st[o].vis) H->sent_ver[d][o] = H->st[o].ver - 1;   // ... except cursors that are visible right now
}
// Items to send to guest `dest` now (pmask: bit i = player i is in the session). At most `cap`. Peek semantics: the caller sends each item and reports cur_hub_done.
// Cursor items carry the LATEST state of an origin (older states are never sent: back-pressure only ever skips intermediate positions); pings are sent in order.
static int cur_hub_collect(CurHub *H, int dest, unsigned pmask, int64_t now_ms, CurOut *out, int cap) {
    if (dest < 1 || dest >= CUR_P || cap <= 0) return 0;
    if (!(pmask >> dest & 1)) { cur_hub_dest_reset(H, dest); return 0; }
    if (now_ms - H->last_ms[dest] < CUR_MIN_MS) return 0;
    int k = 0;
    for (int o = 0; o < CUR_P && k < cap; o++) {
        if (!cur_need(H, dest, o)) continue;
        int here = (pmask >> o & 1) && H->st[o].valid;
        if (here) { if (H->st[o].ver != H->sent_ver[dest][o]) { out[k].is_mark = 0; out[k].origin = o; out[k].vis = H->st[o].vis; out[k].x = H->st[o].x; out[k].y = H->st[o].y; out[k].ver = H->st[o].ver; k++; } }
        else if (H->sent_vis[dest][o]) { out[k].is_mark = 0; out[k].origin = o; out[k].vis = 0; out[k].x = 0; out[k].y = 0; out[k].ver = H->st[o].ver; k++; }
    }
    for (int i = 0; i < H->mn[dest] && k < cap; i++) {
        if (!(pmask >> H->mq[dest][i].origin & 1)) continue;
        out[k].is_mark = 1; out[k].origin = H->mq[dest][i].origin; out[k].vis = 0; out[k].x = H->mq[dest][i].x; out[k].y = H->mq[dest][i].y; out[k].ver = 0; k++;
    }
    if (k) H->last_ms[dest] = now_ms;
    return k;
}
static void cur_hub_done(CurHub *H, int dest, const CurOut *it, int ok) {
    if (dest < 1 || dest >= CUR_P) return;
    if (!ok) { H->last_ms[dest] = -1000000; return; }
    if (!it->is_mark) { H->sent_ver[dest][it->origin] = it->ver; H->sent_vis[dest][it->origin] = (uint8_t)it->vis; H->n_cur_out++; return; }
    for (int i = 0; i < H->mn[dest]; i++) if (H->mq[dest][i].origin == it->origin && H->mq[dest][i].x == it->x && H->mq[dest][i].y == it->y) {
        memmove(&H->mq[dest][i], &H->mq[dest][i + 1], (size_t)(H->mn[dest] - i - 1) * sizeof H->mq[dest][0]); H->mn[dest]--; break; }
    H->n_mark_out++;
}
// pings whose origin is gone are dropped by collect's pmask filter; this removes them from the queue for good
static void cur_hub_prune(CurHub *H, int dest, unsigned pmask) {
    if (dest < 1 || dest >= CUR_P) return;
    int k = 0; for (int i = 0; i < H->mn[dest]; i++) if (pmask >> H->mq[dest][i].origin & 1) H->mq[dest][k++] = H->mq[dest][i];
    H->mn[dest] = k;
}

// =====================================================================================
// this machine's display table (host: fed by the relay, guest: fed by the control frames). The game thread only reads it.
// =====================================================================================
typedef struct CurDisp {
    int me, np;                    // my index (host 0) and the index the GAME already shows natively (host: 1 = guest 1, guest: 0 = host); -1 = unknown
    int selftest;                  // any origin but me may be shown (otherwise the native one is skipped: the game draws it itself)
    float lim;
    CurSt st[CUR_P]; unsigned pmask; char name[CUR_P][CUR_NAME];
    CurMk q[16]; unsigned qw, qr;
    uint64_t n_set[CUR_P], n_mark, n_mark_drop, n_mark_skip, n_reject;
} CurDisp;
static void disp_init(CurDisp *D, float lim) { memset(D, 0, sizeof *D); D->me = D->np = -1; D->lim = lim > 0 ? lim : CUR_LIM_DEFAULT; }
static int disp_shown(const CurDisp *D, int origin) {   // may this origin be drawn from the table?
    if (origin < 0 || origin >= CUR_P || D->me < 0 || origin == D->me) return 0;
    if (origin == D->np && !D->selftest) return 0;
    return 1;
}
static void disp_set_ids(CurDisp *D, int me, int np) { D->me = me; D->np = np; }
static void disp_cursor(CurDisp *D, int origin, int vis, float x, float y) {
    if (origin < 0 || origin >= CUR_P || !cur_coord_ok(x, D->lim) || !cur_coord_ok(y, D->lim)) { D->n_reject++; return; }
    CurSt *s = &D->st[origin]; s->valid = 1; s->vis = vis != 0; s->x = x; s->y = y; s->ver++; D->n_set[origin]++;
}
static void disp_mark(CurDisp *D, int origin, float x, float y, int64_t now_ms) {
    if (origin < 0 || origin >= CUR_P || !cur_coord_ok(x, D->lim) || !cur_coord_ok(y, D->lim)) { D->n_reject++; return; }
    if (!disp_shown(D, origin)) { D->n_mark_skip++; return; }
    if (D->qw - D->qr >= 16) { D->qr++; D->n_mark_drop++; }
    CurMk *m = &D->q[D->qw++ & 15]; m->origin = (uint8_t)origin; m->x = x; m->y = y; m->t = now_ms; D->n_mark++;
}
static int disp_pop_mark(CurDisp *D, CurMk *out) { if (D->qr == D->qw) return 0; *out = D->q[D->qr++ & 15]; return 1; }
// roster change: who is in the session, and their names (sanitised copies). A player that left loses their cursor and queued pings.
static void disp_roster(CurDisp *D, unsigned pmask, const char names[][CUR_NAME]) {
    for (int i = 0; i < CUR_P; i++) {
        if (!(pmask >> i & 1)) { D->st[i].valid = 0; D->st[i].vis = 0; D->st[i].ver++; D->name[i][0] = 0; }
        else if (names) { strncpy(D->name[i], names[i], CUR_NAME - 1); D->name[i][CUR_NAME - 1] = 0; }
    }
    D->pmask = pmask;
    unsigned k = D->qr, w = D->qr; for (; k != D->qw; k++) { CurMk m = D->q[k & 15]; if (pmask >> m.origin & 1) D->q[w++ & 15] = m; } D->qw = w;
}
// origins to draw this frame: visible, present, shown. Returns the count (<= CUR_P).
static int disp_extras(const CurDisp *D, int *out) {
    int n = 0;
    for (int o = 0; o < CUR_P; o++) if (disp_shown(D, o) && (D->pmask >> o & 1) && D->st[o].valid && D->st[o].vis) out[n++] = o;
    return n;
}
// the label of a player: the roster name, or "Host" / "Guest n"
static void disp_label(const CurDisp *D, int origin, char *o, size_t n) {
    const char *nm = (origin >= 0 && origin < CUR_P) ? D->name[origin] : "";
    if (nm[0]) snprintf(o, n, "%s", nm); else if (origin == 0) snprintf(o, n, "Host"); else snprintf(o, n, "Guest %d", origin);
}
// per-player colour (RGBA 0..1). 0 / 1 are the game's configured host / guest colours (the caller passes them: read from the game); 2.. a fixed small palette picked to stay apart
// from host blue and guest orange and from each other under red-green colour blindness (green, reddish purple, yellow, white, red, grey): the name plate tells the rest apart.
static void cur_palette(int idx, const float host_col[4], const float guest_col[4], float out[4]) {
    static const float p[CUR_P][4] = { {0.27f, 0.67f, 1.00f, 1.f}, {1.00f, 0.55f, 0.16f, 1.f},
        {0.00f, 0.62f, 0.45f, 1.f}, {0.80f, 0.47f, 0.65f, 1.f}, {0.94f, 0.89f, 0.26f, 1.f}, {0.92f, 0.92f, 0.92f, 1.f}, {0.84f, 0.20f, 0.20f, 1.f}, {0.50f, 0.50f, 0.50f, 1.f} };
    if (idx < 0 || idx >= CUR_P) idx = CUR_P - 1;
    const float *s = idx == 0 && host_col ? host_col : idx == 1 && guest_col ? guest_col : p[idx];
    for (int i = 0; i < 4; i++) out[i] = s[i];
}

// ---- stage 11: per-player ping colours (presentation only) ----
// The game's ping list entry is {f32 x, f32 y, f32 age, u8 host_flag, u8 pad[3]}. The game's own code zeroes the pad bytes when it inserts a ping (local ping and Mark handler) and every
// mover (ageing compaction, full-list replacement) copies the whole 16 bytes, so a tag kept in the pad bytes travels with the entry. A ping this mod inserts for another player carries
// that player's origin in the pad; the draw-time hook reads it. Tag = { 0xC0|origin, 0x7A, 0x5C } (never all-zero, so no native entry can look tagged).
static void cur_ptag_set(uint8_t pad[3], int origin) { pad[0] = (uint8_t)(0xC0 | (origin & 7)); pad[1] = 0x7A; pad[2] = 0x5C; }
static int cur_ptag_get(const uint8_t pad[3]) { return ((pad[0] & 0xF8) == 0xC0 && pad[1] == 0x7A && pad[2] == 0x5C) ? (pad[0] & 7) : -1; }
// Whose colour a ping entry is drawn in: its tag; else, on a guest machine with index >= 2, an untagged GUEST-flag entry is this player's own ping (the game writes the host flag for every
// ping it receives on a guest machine, and the guest flag only for the local player's own ping); otherwise -1 = leave the game's own choice (host / guest 1 keep the configured colours).
static int cur_ping_who(int flag, const uint8_t pad[3], int i_am_guest, int my_idx) {
    int t = cur_ptag_get(pad); if (t >= 0) return t;
    if (flag == 0 && i_am_guest && my_idx >= 2 && my_idx < CUR_P) return my_idx;
    return -1;
}
// The game loaded, for this entry, xmm12 = {R,G,0,0}, xmm6 = {B,..}, xmm11 = {A,..} (parameters x11 / x7 / x10 = R,G / B / A, named after the older build) from the host cells (flag != 0) or the guest cells. Check exactly that, then replace the colour by
// player `who`'s. Returns 1 = replaced, 0 = the registers did not hold what the code analysis says (nothing is changed).
static int cur_ping_apply(int who, int flag, const float host[4], const float guest[4], float x11[4], float x7[4], float x10[4]) {
    const float *sel = flag ? host : guest;
    if (memcmp(x11, sel, 8) || memcmp(x7, sel + 2, 4) || memcmp(x10, sel + 3, 4)) return 0;
    float c[4]; cur_palette(who, host, guest, c);
    x11[0] = c[0]; x11[1] = c[1]; x7[0] = c[2]; x10[0] = c[3];
    return 1;
}

// =====================================================================================
// the per-frame loop over players around the game's own (inlined) draw code: extras first, the game's own partner state LAST
// =====================================================================================
#define CUR_NATURAL 100
typedef struct { int active, n, k; int ord[CUR_P]; } CurLoop;
// Pass begins with the extra origins `ex[0..n)`. Returns the first origin to substitute, or -1 when there are none (the pass is not started).
static int cur_loop_begin(CurLoop *L, const int *ex, int n) {
    if (n <= 0 || n > CUR_P) { L->active = 0; return -1; }
    L->active = 1; L->n = n; L->k = 0; for (int i = 0; i < n; i++) L->ord[i] = ex[i];
    return L->ord[0];
}
// one iteration of the game's code finished: returns the next origin to substitute, CUR_NATURAL = restore the game's own state and run it once more (the last iteration), -1 = pass over
static int cur_loop_exit(CurLoop *L) {
    if (!L->active) return -1;
    L->k++;
    if (L->k < L->n) return L->ord[L->k];
    if (L->k == L->n) return CUR_NATURAL;
    L->active = 0; return -1;
}
#endif
