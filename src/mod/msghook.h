// msghook.h (stage 17; first written in stage 16) - the game-side machinery of the in-game messages: a per-frame hook on the game's main thread that shows queued notices (and, on the menu screens,
// the roster summary) with the game's own message routine (coop_say), and a hook on the game's text formatter tr_format that puts the per-player latencies into the in-game co-op status line
// (the {name} argument of coop.status.connected). The green globe box (globe.coop_connected) is NOT touched any more. Included by zarhook.c (in the game) and by
// test\stub-harness.c (which runs the SAME hook bodies on synthetic functions and buffers). Needs from the includer: g_base, g_role, logf_(), the Win32 API, MinHook types, notice.h, NOINLINE.
//
// Everything is PRESENTATION: the hooks read the game's flash state and write only what the game's own message routine writes (the flash slot / the menu status line), and, for the status
// lines, one argument value of one tr_format call (restored right after the call). Nothing simulated, hashed or sent is touched. Any exception / unexpected state switches the feature off
// for good with one log line; the hooks then only forward to the game's own code.
// Stage 17: the in-game line is "CO-OP  with <our text>  <the game's own ms> ms": the text is built by notice.h (ntc_line_build) from the roster and the latency table; the game's own ms value (the argument the game itself
// formatted) is only READ (parsed) to add this player's own round trip to the other guests' values.
//
// Mod threads NEVER call the game: they enqueue into g_ntc (under g_ntc_cs); only msg_layer_body, on the game's main thread, pops and calls coop_say.
#ifndef MSGHOOK_H
#define MSGHOOK_H
#include "notice.h"
#include "gameaddr.h"
#define MSG_RVA_LAYER GA_FN_FREE_ALL      // the game's free_all(&context.temp_allocator, loc, Ctx*): the frame function (0x3A20C0) calls it ONCE per frame, unconditionally, right after the event queue was handled and before any screen is drawn; Ctx = R8
#define MSG_RVA_SITE GA_SITE_FRAME_FREE_ALL      // the instruction after that call in the frame function: the hook acts only when called from there (7 other functions call free_all as well)
#define MSG_RVA_SITEWIN GA_WIN_FRAME_FREE_CALL   // window around the call (lea rdx / lea rbp / mov rcx,r14 / mov r8,rbp / call rel32): pins the call site and its target
#define MSG_RVA_SAY GA_FN_COOP_SAY        // coop_say(string *msg, Ctx *ctx): the game's own flash / menu-status message routine (takes final text, logs "told the player: ...")
#define MSG_RVA_TR GA_FN_TR_FORMAT         // tr_format(string *out, key header *key, slice<named arg> *args): lang lookup + {placeholder} substitution, result in the game's ring buffer
#define MSG_RVA_KEY_CONN GA_D_KEY_CONN  // key header of "coop.status.connected" = "CO-OP  with {name}  {ms} ms"
#define MSG_RVA_KEY_GLOBE GA_D_KEY_GLOBE // key header of "globe.coop_connected" = "{name}  CONNECTED" (the green box: since stage 17 only the self-test formats it, to show it is unchanged)
#define MSG_RVA_MENU_LINE GA_G_MENU_LINE // {ptr, len} of the persistent blue menu status line (written by coop_say on the menu screens; the game frees the old string itself)
#define MSG_RVA_RTT GA_G_RTT       // f32 smoothed round trip (seconds) of the game's own link to its one partner (guest 1 on the host, the host on a guest)
#define MSG_RVA_RTT_FACTOR GA_D_RTT_FACTOR // f32 factor the status line multiplies it by before printing {ms} (1000)
#define MSG_RVA_MODE GA_G_SCREEN_MODE      // i64 screen mode: (mode & ~4) == 0 -> menu-type screens (coop_say sets the persistent menu status line), else the HUD flash slot
#define MSG_RVA_FLASH_REM GA_G_FLASH_REM // f32 seconds the flash still has to show (<= 0: none); counted down by the frame function
#define MSG_RVA_FLASH_LEN GA_G_FLASH_LEN // i64 flash text length
static Ntc g_ntc; static CRITICAL_SECTION g_ntc_cs;
static volatile LONG g_msg_state;                       // 0 = not installed, 1 = active, 2 = switched off at run time
static void (*g_msg_say)(const void *, void *);         // the game's coop_say
static void (*o_msg_layer)(void *, void *, void *);       // MinHook trampolines (the game's own code)
static void (*o_msg_tr)(void *, const void *, void *, void *);
static const void *g_msg_key[2];                        // key header addresses: [0] in-game line (patched), [1] globe line (never patched; self-test only)
static uint64_t g_msg_lo, g_msg_hi;                     // the game image (a context's procedure pointers must lie inside)
static uintptr_t g_msg_site_lo, g_msg_site_hi;          // allowed return addresses of the hooked call (the frame function's call site)
static DWORD g_msg_tid;                                 // the game's main (render) thread: the first one to reach the layer hook
static char g_msg_slbuf[LN_MAX + 8];                    // status-line text for tr_format (only the main thread writes it; tr_format copies it into its own ring buffer)
static char g_msg_ours[NTC_TXT + SM_MAX + 8];           // the last text this mod put on the persistent menu line (to tell it from a message the game wrote itself)
static int g_msg_selftest;                              // ZAR_MSG_SELFTEST=1 (environment only): once per roster change run the game's own tr_format on both status keys and log the result
static struct { volatile uint64_t layer, other_thread, badctx, shown, summary, summary_blocked, tr_hit, tr_patched, tr_skip, flash_game, held_mode, other_site; } g_mst;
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
static unsigned g_msg_st_seen = 0xFFFFFFFFu; static int64_t g_msg_st_t; static int g_msg_st_done;
static void msg_log_mode(int64_t mode) {
    for (int i = 0; i < g_msg_nmodes; i++) if (g_msg_modes_seen[i] == mode) return;
    if (g_msg_nmodes < 6) g_msg_modes_seen[g_msg_nmodes++] = mode;
    logf_("MSG main-thread hook: first frame in screen mode %lld (%s)", (long long)mode, (mode & ~4ll) == 0 ? "menu-type: a notice becomes the persistent menu status line" : "HUD: a notice is a flash");
}
#ifdef ZAR_DEV
static void msg_selftest(void *ctx_unused);
#endif
static NOINLINE int msg_menu_line_state(void) {      // 0 = the line holds somebody else's text (the game's own), 1 = it still holds this mod's last text, 2 = it is empty
    int64_t p = msg_rd_i64(g_base + MSG_RVA_MENU_LINE), n = msg_rd_i64(g_base + MSG_RVA_MENU_LINE + 8);
    if (n <= 0 || !p) return 2;
    size_t ol = strlen(g_msg_ours);
    return ol && n == (int64_t)ol && memcmp((const void *)(uintptr_t)p, g_msg_ours, ol) == 0 ? 1 : 0;
}
static NOINLINE void msg_layer_body(void *ctx) {      // ctx = the frame's Odin Context, valid until the frame function returns
    DWORD tid = GetCurrentThreadId();
    if (!g_msg_tid) {
        g_msg_tid = tid;
        HWND hw = (HWND)(uintptr_t)msg_rd_i64(g_base + GA_G_WINDOW_HWND); DWORD wt = 0; if (hw && IsWindow(hw)) wt = GetWindowThreadProcessId(hw, NULL);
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
        if (menu) { strncpy(g_msg_ours, text, sizeof g_msg_ours - 1); g_msg_ours[sizeof g_msg_ours - 1] = 0; }
        g_mst.shown++;
        float r2 = msg_rd_f32(g_base + MSG_RVA_FLASH_REM); g_msg_owner = (!menu && r2 > 0.f) ? 2 : 0; g_msg_prev_rem = r2;
        logf_("MSG shown (%s, mode %lld, %llu so far): \"%s\"", menu ? "menu status line" : "HUD flash", (long long)mode, (unsigned long long)g_mst.shown, text);
    }
    else if (menu && g_msg_state == 1) {      // stage 17: after the notices have had their time the persistent blue line settles on the roster summary - but never over a message the game wrote itself
        char sm[SM_MAX + 8];
        EnterCriticalSection(&g_ntc_cs); int due = ntc_summary(&g_ntc, now, menu, sm, sizeof sm); LeaveCriticalSection(&g_ntc_cs);
        if (due) {
            int st = msg_menu_line_state();
            if (st == 0) { if (!g_mst.summary_blocked++) logf_("MSG: the menu line holds a message of the game itself: the roster summary waits (the game's own text is never replaced)"); }
            else {
                struct { const char *p; int64_t n; } s = { sm, (int64_t)strlen(sm) };
                g_msg_say(&s, ctx);
                strncpy(g_msg_ours, sm, sizeof g_msg_ours - 1); g_msg_ours[sizeof g_msg_ours - 1] = 0;
                EnterCriticalSection(&g_ntc_cs); ntc_summary_done(&g_ntc); LeaveCriticalSection(&g_ntc_cs);
                g_mst.summary++; g_msg_prev_rem = msg_rd_f32(g_base + MSG_RVA_FLASH_REM);
                logf_("MSG roster summary (menu status line, %llu so far): \"%s\"", (unsigned long long)g_mst.summary, sm);
            }
        }
    }
#ifdef ZAR_DEV
    if (g_msg_selftest) msg_selftest(ctx);
#endif
}
// stage 18: a second client of the same verified main-thread call site: g_mt_hook (set by zarhook.c, NULL in the harness) runs the mod's queued calls of the game's own host / join / leave routines
// (runtime.h). It runs first, on every frame, whatever g_msg_state says (in role menu with no session the notices are off but this must still run).
static void (*g_mt_hook)(void *ctx);
static volatile LONG g_mt_faults;
void msg_layer_hook(void *a, void *b, void *ctx) {
    uintptr_t ra = (uintptr_t)__builtin_return_address(0);
    if (ra >= g_msg_site_lo && ra < g_msg_site_hi) {
        if (g_mt_hook) { __try { g_mt_hook(ctx); } __except (1) { if (InterlockedIncrement(&g_mt_faults) == 1) logf_("MT: exception in the main-thread action hook (the queued action is abandoned)"); } }
        if (InterlockedCompareExchange(&g_msg_state, 1, 1) == 1) { __try { msg_layer_body(ctx); } __except (1) { msg_fail("exception in the main-thread hook"); } }
    }
    else g_mst.other_site++;
    o_msg_layer(a, b, ctx);
}
// ---- the in-game status line (coop.status.connected only; the globe box is left to the game) ----
static NOINLINE TrArg *msg_tr_pre(const void *key, void *args, TrArg *save) {
    (void)key; g_mst.tr_hit++;
    if (GetCurrentThreadId() != g_msg_tid || !g_msg_tid) { g_mst.tr_skip++; return NULL; }
    TrArg *p = tr_find_name((const TrArgs *)args); if (!p) { g_mst.tr_skip++; return NULL; }
    int own = tr_arg_int(tr_find_arg((const TrArgs *)args, "ms"));          // the game's own value for its partner link, as it printed it
    char tmp[LN_MAX + 8]; EnterCriticalSection(&g_ntc_cs); size_t n = ntc_line_build(&g_ntc, own, (int64_t)GetTickCount64(), tmp, sizeof tmp); LeaveCriticalSection(&g_ntc_cs);
    if (!n) return NULL;                                        // fewer than 3 players: the game's own text, untouched
    memcpy(g_msg_slbuf, tmp, n + 1);
    *save = *p; p->vptr = (uint64_t)(uintptr_t)g_msg_slbuf; p->vlen = (int64_t)n; g_mst.tr_patched++;
    if (!g_msg_st_done) { g_msg_st_done = 1; logf_("MSG status line: {name} replaced by \"%s\" (game's own ms = %d; first use; the game's own wording around it is kept)", g_msg_slbuf, own); }
    return p;
}
void msg_tr_hook(void *out, const void *key, void *args, void *ctx) {
    TrArg *p = NULL, save;
    if (key == g_msg_key[0] && InterlockedCompareExchange(&g_msg_state, 1, 1) == 1) { __try { p = msg_tr_pre(key, args, &save); } __except (1) { p = NULL; msg_fail("exception in the status-line hook"); } }
    o_msg_tr(out, key, args, ctx);
    if (p) { p->vptr = save.vptr; p->vlen = save.vlen; }
}
#ifdef ZAR_DEV
// development self-test (ZAR_MSG_SELFTEST=1): the status lines are drawn, not logged, so whenever the roster / latency table changed (at most every 2 s) the REAL game tr_format is run (through the hook)
// on both keys with synthetic name / ms arguments and the text it produces is logged: the in-game line (patched) and the green globe box (must be exactly the game's own "Test  CONNECTED").
// Runs on the main thread inside the layer hook, like the game's own formatting calls.
static NOINLINE void msg_selftest(void *ctx_unused) {
    (void)ctx_unused;
    int64_t now = (int64_t)GetTickCount64(); unsigned st = g_ntc.sum_ver * 1000003u + g_ntc.lat_ver;
    if (st == g_msg_st_seen || now - g_msg_st_t < 2000) return;
    g_msg_st_seen = st; g_msg_st_t = now;
    void (*tr)(void *, const void *, void *, void *) = (void (*)(void *, const void *, void *, void *))(void *)(g_base + MSG_RVA_TR);
    const char *kn = "name", *km = "ms", *nv = "Test", *mv = "42";
    for (int w = 0; w < 2; w++) {
        TrArg a[2] = { { (uint64_t)(uintptr_t)kn, 4, (uint64_t)(uintptr_t)nv, 4 }, { (uint64_t)(uintptr_t)km, 2, (uint64_t)(uintptr_t)mv, 2 } };
        TrArgs sl = { a, w ? 1 : 2 }; struct { const char *p; int64_t n; } out = { 0, 0 };
        tr(&out, g_msg_key[w], &sl, NULL);
        char b[200]; size_t n = out.p && out.n > 0 && out.n < 190 ? (size_t)out.n : 0; if (n) memcpy(b, out.p, n); b[n] = 0;
        logf_("MSG SELFTEST tr_format(%s) with name=\"Test\"%s -> \"%s\"%s", w ? "globe.coop_connected" : "coop.status.connected", w ? "" : " ms=42", b,
              w ? (!strcmp(b, "Test  CONNECTED") ? " (green box: exactly the game's own text)" : " (!! NOT the game's own text !!)") : "");
    }
}
#endif
#endif
