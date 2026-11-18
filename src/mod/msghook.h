// msghook.h (stage 16) - the game-side machinery of the in-game messages: a per-frame hook on the game's main thread that shows queued notices with the game's own message routine
// (coop_say), and a hook on the game's text formatter tr_format that puts the session roster into the two standing co-op status lines. Included by zarhook.c (in the game) and by
// test\stub-harness.c (which runs the SAME hook bodies on synthetic functions and buffers). Needs from the includer: g_base, g_role, logf_(), the Win32 API, MinHook types, notice.h, NOINLINE.
//
// Everything is PRESENTATION: the hooks read the game's flash state and write only what the game's own message routine writes (the flash slot / the menu status line), and, for the status
// lines, one argument value of one tr_format call (restored right after the call). Nothing simulated, hashed or sent is touched. Any exception / unexpected state switches the feature off
// for good with one log line; the hooks then only forward to the game's own code.
//
// Mod threads NEVER call the game: they enqueue into g_ntc (under g_ntc_cs); only msg_layer_body, on the game's main thread, pops and calls coop_say.
#ifndef MSGHOOK_H
#define MSGHOOK_H
#include "notice.h"
#define MSG_RVA_LAYER 0x798D0u      // the game's free_all(&context.temp_allocator, loc, Ctx*): the frame function (0x3A20C0) calls it ONCE per frame, unconditionally, right after the event queue was handled and before any screen is drawn; Ctx = R8
#define MSG_RVA_SITE 0x3A2327u      // the instruction after that call in the frame function: the hook acts only when called from there (7 other functions call free_all as well)
#define MSG_RVA_SITEWIN 0x3A2310u   // window around the call (lea rdx / lea rbp / mov rcx,r14 / mov r8,rbp / call rel32): pins the call site and its target
#define MSG_RVA_SAY 0x2AB30u        // coop_say(string *msg, Ctx *ctx): the game's own flash / menu-status message routine (takes final text, logs "told the player: ...")
#define MSG_RVA_TR 0xBA740u         // tr_format(string *out, key header *key, slice<named arg> *args): lang lookup + {placeholder} substitution, result in the game's ring buffer
#define MSG_RVA_KEY_CONN 0x5B34C0u  // key header of "coop.status.connected" = "CO-OP  with {name}  {ms} ms"
#define MSG_RVA_KEY_GLOBE 0x5C85F0u // key header of "globe.coop_connected" = "{name}  CONNECTED"
#define MSG_RVA_MODE 0x6B6FF0u      // i64 screen mode: (mode & ~4) == 0 -> menu-type screens (coop_say sets the persistent menu status line), else the HUD flash slot
#define MSG_RVA_FLASH_REM 0x6BF960u // f32 seconds the flash still has to show (<= 0: none); counted down by the frame function
#define MSG_RVA_FLASH_LEN 0x6BF970u // i64 flash text length
static Ntc g_ntc; static CRITICAL_SECTION g_ntc_cs;
static volatile LONG g_msg_state;                       // 0 = not installed, 1 = active, 2 = switched off at run time
static void (*g_msg_say)(const void *, void *);         // the game's coop_say
static void (*o_msg_layer)(void *, void *, void *);       // MinHook trampolines (the game's own code)
static void (*o_msg_tr)(void *, const void *, void *, void *);
static const void *g_msg_key[2];                        // key header addresses: [0] battle line, [1] globe line
static uint64_t g_msg_lo, g_msg_hi;                     // the game image (a context's procedure pointers must lie inside)
static uintptr_t g_msg_site_lo, g_msg_site_hi;          // allowed return addresses of the hooked call (the frame function's call site)
static DWORD g_msg_tid;                                 // the game's main (render) thread: the first one to reach the layer hook
static char g_msg_slbuf[SL_MAX + 8];                    // roster text for tr_format (only the main thread writes it; tr_format copies it into its own ring buffer)
static int g_msg_selftest;                              // ZAR_MSG_SELFTEST=1 (environment only): once per roster change run the game's own tr_format on both status keys and log the result
static struct { volatile uint64_t layer, other_thread, badctx, shown, tr_hit, tr_patched, tr_skip, flash_game, held_mode, other_site; } g_mst;
static NOINLINE int64_t msg_rd_i64(const void *p) { return *(volatile const int64_t *)p; }
static NOINLINE float msg_rd_f32(const void *p) { return *(volatile const float *)p; }
static void msg_fail(const char *why) {
    if (InterlockedExchange(&g_msg_state, 2) != 2) logf_("MSG DISABLED at run time: %s. The game's own messages and status lines keep working; nothing else is affected.", why);
}
static int msg_ctx_ok(const void *ctx) {      // Odin Context: allocator {proc, data} at +0, temp allocator at +0x10; both procedures must lie inside the game image
    if (!ctx || ((uintptr_t)ctx & 7)) return 0;
    uint64_t a = *(const uint64_t *)ctx, t = *(const uint64_t *)((const uint8_t *)ctx + 0x10);
    return a >= g_msg_lo && a < g_msg_hi && t >= g_msg_lo && t < g_msg_hi;
}
// ---- main-thread state (only the main thread touches these) ----
static float g_msg_prev_rem; static int g_msg_owner; static int64_t g_msg_game_t0;     // flash owner: 0 none, 1 the game, 2 this mod
static int64_t g_msg_modes_seen[6]; static int g_msg_nmodes;
static unsigned g_msg_sl_ver_seen = 0xFFFFFFFFu; static int g_msg_st_done[2];
static void msg_log_mode(int64_t mode) {
    for (int i = 0; i < g_msg_nmodes; i++) if (g_msg_modes_seen[i] == mode) return;
    if (g_msg_nmodes < 6) g_msg_modes_seen[g_msg_nmodes++] = mode;
    logf_("MSG main-thread hook: first frame in screen mode %lld (%s)", (long long)mode, (mode & ~4ll) == 0 ? "menu-type: a notice becomes the persistent menu status line" : "HUD: a notice is a flash");
}
static void msg_selftest(void *ctx_unused);
static NOINLINE void msg_layer_body(void *ctx) {      // ctx = the frame's Odin Context, valid until the frame function returns
    DWORD tid = GetCurrentThreadId();
    if (!g_msg_tid) {
        g_msg_tid = tid;
        HWND hw = (HWND)(uintptr_t)msg_rd_i64(g_base + 0x6F0B50u); DWORD wt = 0; if (hw && IsWindow(hw)) wt = GetWindowThreadProcessId(hw, NULL);
        logf_("MSG main-thread hook: first call on thread %lu (the game window belongs to thread %lu: %s)", (unsigned long)tid, (unsigned long)wt, !wt ? "not read" : wt == tid ? "same thread" : "DIFFERENT thread");
    } else if (tid != g_msg_tid) { g_mst.other_thread++; return; }
    g_mst.layer++;
    int64_t mode = msg_rd_i64(g_base + MSG_RVA_MODE); msg_log_mode(mode);
    if (!msg_ctx_ok(ctx)) { if (!g_mst.badctx++) logf_("MSG: the frame's context pointer %p does not look like an Odin Context: no message is shown from this call", ctx); return; }
    int64_t now = (int64_t)GetTickCount64(); int menu = (mode & ~4ll) == 0;
    // who owns the flash slot? the timer jumps up whenever something starts a flash (the game: 50 places; this mod: below)
    float rem = msg_rd_f32(g_base + MSG_RVA_FLASH_REM); int64_t flen = msg_rd_i64(g_base + MSG_RVA_FLASH_LEN);
    if (rem > g_msg_prev_rem + 0.02f) { g_msg_owner = 1; g_msg_game_t0 = now; g_mst.flash_game++; }
    if (!(rem > 0.f) || flen <= 0) g_msg_owner = 0;
    g_msg_prev_rem = rem;
    int64_t age = (g_msg_owner == 1 && rem > 0.f) ? now - g_msg_game_t0 : -1;
    char text[NTC_TXT]; int show;
    // only screens that draw the message: 0 / 4 = menu-type (the persistent menu status line, also the welcome / globe), 2 = battle / planning (the HUD flash). Modes 1 and 3 are not known to draw either: wait.
    if (mode != 0 && mode != 2 && mode != 4) { g_mst.held_mode++; show = 0; }
    else { EnterCriticalSection(&g_ntc_cs); show = ntc_pump(&g_ntc, now, age, menu, text, sizeof text); LeaveCriticalSection(&g_ntc_cs); }
    if (show) {
        struct { const char *p; int64_t n; } s = { text, (int64_t)strlen(text) };
        g_msg_say(&s, ctx);
        g_mst.shown++;
        float r2 = msg_rd_f32(g_base + MSG_RVA_FLASH_REM); g_msg_owner = (!menu && r2 > 0.f) ? 2 : 0; g_msg_prev_rem = r2;
        logf_("MSG shown (%s, mode %lld, %llu so far): \"%s\"", menu ? "menu status line" : "HUD flash", (long long)mode, (unsigned long long)g_mst.shown, text);
    }
    if (g_msg_selftest) msg_selftest(ctx);
}
void msg_layer_hook(void *a, void *b, void *ctx) {
    uintptr_t ra = (uintptr_t)__builtin_return_address(0);
    if (ra >= g_msg_site_lo && ra < g_msg_site_hi) { if (InterlockedCompareExchange(&g_msg_state, 1, 1) == 1) { __try { msg_layer_body(ctx); } __except (1) { msg_fail("exception in the main-thread hook"); } } }
    else g_mst.other_site++;
    o_msg_layer(a, b, ctx);
}
// ---- status lines ----
static NOINLINE TrArg *msg_tr_pre(const void *key, void *args, TrArg *save) {
    g_mst.tr_hit++;
    if (GetCurrentThreadId() != g_msg_tid || !g_msg_tid) { g_mst.tr_skip++; return NULL; }
    char tmp[SL_MAX + 1]; EnterCriticalSection(&g_ntc_cs); size_t n = ntc_sl_get(&g_ntc, tmp, sizeof tmp); LeaveCriticalSection(&g_ntc_cs);
    if (!n) return NULL;                                        // fewer than 3 players: the game's own text, untouched
    TrArg *p = tr_find_name((const TrArgs *)args); if (!p) { g_mst.tr_skip++; return NULL; }
    memcpy(g_msg_slbuf, tmp, n + 1);
    *save = *p; p->vptr = (uint64_t)(uintptr_t)g_msg_slbuf; p->vlen = (int64_t)n; g_mst.tr_patched++;
    int which = key == g_msg_key[1];
    if (!g_msg_st_done[which]) { g_msg_st_done[which] = 1; logf_("MSG status line (%s): {name} replaced by \"%s\" (first use; the game's own wording around it is kept)", which ? "globe" : "battle/planning", g_msg_slbuf); }
    return p;
}
void msg_tr_hook(void *out, const void *key, void *args, void *ctx) {
    TrArg *p = NULL, save;
    if ((key == g_msg_key[0] || key == g_msg_key[1]) && InterlockedCompareExchange(&g_msg_state, 1, 1) == 1) { __try { p = msg_tr_pre(key, args, &save); } __except (1) { p = NULL; msg_fail("exception in the status-line hook"); } }
    o_msg_tr(out, key, args, ctx);
    if (p) { p->vptr = save.vptr; p->vlen = save.vlen; }
}
// development self-test (ZAR_MSG_SELFTEST=1): the status lines are drawn, not logged, so once per roster change the REAL game tr_format is run (through the hook) on both keys with
// synthetic name / ms arguments, and the text it produces is logged. Runs on the main thread inside the layer hook, like the game's own formatting calls.
static NOINLINE void msg_selftest(void *ctx_unused) {
    (void)ctx_unused;
    if (g_msg_sl_ver_seen == g_ntc.sl_ver) return;
    g_msg_sl_ver_seen = g_ntc.sl_ver;
    void (*tr)(void *, const void *, void *, void *) = (void (*)(void *, const void *, void *, void *))(void *)(g_base + MSG_RVA_TR);
    const char *kn = "name", *km = "ms", *nv = "Test", *mv = "42";
    for (int w = 0; w < 2; w++) {
        TrArg a[2] = { { (uint64_t)(uintptr_t)kn, 4, (uint64_t)(uintptr_t)nv, 4 }, { (uint64_t)(uintptr_t)km, 2, (uint64_t)(uintptr_t)mv, 2 } };
        TrArgs sl = { a, w ? 1 : 2 }; struct { const char *p; int64_t n; } out = { 0, 0 };
        tr(&out, g_msg_key[w], &sl, NULL);
        char b[200]; size_t n = out.p && out.n > 0 && out.n < 190 ? (size_t)out.n : 0; if (n) memcpy(b, out.p, n); b[n] = 0;
        logf_("MSG SELFTEST tr_format(%s) with name=\"Test\"%s -> \"%s\" (roster text %s)", w ? "globe.coop_connected" : "coop.status.connected", w ? "" : " ms=42", b, g_ntc.sl[0] ? "active" : "empty: the game's own wording");
    }
}
#endif
