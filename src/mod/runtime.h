// runtime.h (stage 18) - the run-time engine of role = menu: start hosting, join a host and leave, any number of times in one process, driven by the API of zarapi.h.
// Included by zarhook.c after every piece it drives (relay, session table, control threads, hooks). One translation unit; nothing here is used by the old start-time roles except
// the shared helpers (roster_apply feeds the player count to the state machine).
//
// Threads:  any mod thread calls zar_*()  ->  they validate under g_api_cs, change the state machine (rtapi.h), queue a request and wake the CONTROLLER thread (created on the first call; parked
//           on an event otherwise). The controller does everything slow (resolve, probe, handshake, hook installation, teardown) and is the only thread that changes g_role / the session globals.
//           The GAME's own routines (host start 0x28F690, join 0x2916E0, leave 0x293400) are only ever called from the game's main thread, inside the verified free_all hook at the frame
//           function's call site (msghook.h: g_mt_hook = mt_pump), one queued action at a time, with the frame's Odin Context.
// Rule: the game's main thread never waits for the network here. The only work it does is the game's own routine; the join's dial is additionally bounded by h_connect (see bounded_connect).
#ifndef RUNTIME_H
#define RUNTIME_H
#include "modelreset.h"

#include "gameaddr.h"
#define RVA_HOST_START GA_FN_COOP_HOST_START     // coop host start: void (i64 port, Ctx*)       - calls coop_leave, binds 0.0.0.0:port, listens, phase 1 (Waiting) / side 0 (Host)
#define RVA_JOIN_TCP GA_FN_COOP_JOIN       // coop join:       void (string* "host:port", Ctx*) - calls coop_leave, side 1 (Guest), BLOCKING dial, phase 2 (Connected), queues the Hello
#define RVA_LEAVE GA_FN_COOP_LEAVE          // coop leave:      void (Ctx*)                      - returns at once when phase == 0; else Bye, closes the link, zeroes the 0xA50-byte co-op block at 0x6F1C98
#define G_PHASE_RVA GA_G_COOP_PHASE        // byte: 0 none, 1 waiting (host), 2 connected
#define G_SIDE_RVA GA_G_COOP_SIDE         // byte: 0 host, 1 guest
#define G_LINKST_RVA GA_G_LINK_STATE       // byte: 1 waiting, 2 up, 3 down
// exact bytes of the three routines (FNV-64 of the file's windows of game-copy\zombies-arent-real.exe, computed offline; analysis\evidence\dis-*.txt): a different build => the API refuses (version differs)
static const P3Win g_apiwins[] = {
    { "coop host start 0x28F690 (whole success path)", RVA_HOST_START, GA_WIN_API_HOST_START_LEN, GA_WIN_API_HOST_START_FNV },
    { "coop join 0x2916E0 (whole main path)", RVA_JOIN_TCP, GA_WIN_API_JOIN_LEN, GA_WIN_API_JOIN_FNV },
    { "coop leave 0x293400 (entry: phase test, log, status line)", RVA_LEAVE, GA_WIN_API_LEAVE_ENTRY_LEN, GA_WIN_API_LEAVE_ENTRY_FNV },
    { "coop leave 0x293400 (state reset: memset of the co-op block)", GA_WIN_API_LEAVE_RESET, GA_WIN_API_LEAVE_RESET_LEN, GA_WIN_API_LEAVE_RESET_FNV },
};
static int api_verify(char *why, size_t wn) {
    for (unsigned i = 0; i < sizeof g_apiwins / sizeof *g_apiwins; i++) {
        const P3Win *w = &g_apiwins[i]; uint64_t h = 0;
        __try { h = fnv64(g_base + w->rva, w->len); } __except (1) { snprintf(why, wn, "access violation reading window '%s'", w->name); return 0; }
        if (h != w->fnv) { snprintf(why, wn, "code window '%s' @rva 0x%x differs (fnv %016llx, expected %016llx): not the game build this was written for", w->name, w->rva, (unsigned long long)h, (unsigned long long)w->fnv); return 0; }
    }
    return 1;
}
static NOINLINE int rd_game_u8(const void *p) { return *(volatile const uint8_t *)p; }
static int game_u8(uint32_t rva) { int v = -1; __try { v = rd_game_u8(g_base + rva); } __except (1) { v = -1; } return v; }
static int game_phase(void) { return game_u8(G_PHASE_RVA); }
static int64_t game_mode(void) { int64_t v = -1; __try { v = msg_rd_i64(g_base + MSG_RVA_MODE); } __except (1) { v = -1; } return v; }

// ------------------------------------------------------------------ API state
static CRITICAL_SECTION g_api_cs; static volatile LONG g_api_cs_ready;
static ApiSm g_sm;
static volatile LONG g_api_ready;                  // 1 = role menu, game build verified, main-thread hook installed
static char g_last_refusal[200], g_fail_detail[140], g_peer[64];
static int g_sess_port, g_sess_lan, g_sess_role;
static char g_sess_key[KEY_MAX + 1], g_saved_key[KEY_MAX + 1], g_saved_last_host[64];      // g_sess_key / g_saved_key: guarded by g_api_cs; never logged
static char g_cand[ZAR_MAX_CAND][48]; static int g_n_cand;
enum { REQ_NONE = 0, REQ_HOST = 1, REQ_JOIN = 2, REQ_HOST_STEAM = 3 };
// g_steam_sess (zarhook.c, next to steer_connect): 0 = a direct session (or none), 1 = hosting with Steam, 2 = joined through Steam
static volatile LONG g_steam_join_pending;         // the main thread decided that an invite is for a mod lobby and the engine said go: the controller runs the Steam join
static int g_steam_port;
static struct { int kind, port, lan; char addr[128]; char key[KEY_MAX + 1]; } g_req;      // the one pending request (guarded by g_api_cs)
static HANDLE g_req_ev;                            // created at init (role menu); the controller waits on it
static volatile LONG g_ctlr_started;
static ULONGLONG g_run_since, g_ctl_down_t0;       // controller-only
static int g_rt_installed, g_rt_sig_cmd, g_rt_sig_stamp, g_rt_cmd_hooked, g_rt_stamp_hooked, g_msg_tr_ok, g_rt_leaked;
static HANDLE g_thr[3]; static int g_nthr;         // the session's threads (data worker, control thread, ...); controller-only
static volatile LONG g_rt_layer_live;              // the main-thread hook is installed and has been seen running

// ------------------------------------------------------------------ main-thread actions (the game's own host / join / leave, run on the game's main thread)
enum { MTA_NONE = 0, MTA_HOST, MTA_JOIN, MTA_LEAVE };
static struct { volatile LONG state; int kind, port; char addr[80]; int ok, fail; char why[160]; int phase_before, phase_after, link_after; int64_t mode, us; } g_mta;     // state: 0 free, 1 posted, 2 done
static volatile LONG g_mt_frames, g_mt_reset_req, g_msg_reset_req; static int64_t g_mt_prev_us, g_mt_gap_max_us, g_mt_act_max_us, g_mt_gap_frames;
static NOINLINE int mt_call_host(int port, void *ctx) { __try { ((void (*)(int64_t, void *))(void *)(g_base + RVA_HOST_START))((int64_t)port, ctx); return 1; } __except (1) { return 0; } }
static NOINLINE int mt_call_join(const char *s, int64_t n, void *ctx) { struct { const char *p; int64_t n; } sl = { s, n }; __try { ((void (*)(void *, void *))(void *)(g_base + RVA_JOIN_TCP))(&sl, ctx); return 1; } __except (1) { return 0; } }
static NOINLINE int mt_call_leave(void *ctx) { __try { ((void (*)(void *))(void *)(g_base + RVA_LEAVE))(ctx); return 1; } __except (1) { return 0; } }
static void mt_fail(int code, const char *why) { g_mta.ok = 0; g_mta.fail = code; snprintf(g_mta.why, sizeof g_mta.why, "%s", why); }
static NOINLINE void mt_exec(void *ctx) {
    g_mta.ok = 0; g_mta.fail = ZF_INTERNAL; g_mta.why[0] = 0;
    int64_t mode = game_mode(); int ph = game_phase(); g_mta.mode = mode; g_mta.phase_before = ph;
    if (!msg_ctx_ok(ctx)) { mt_fail(ZF_INTERNAL, "the frame's context pointer is not a valid Odin Context"); return; }
    int64_t t0 = qpc_us();
    if (g_mta.kind == MTA_HOST) {
        if (!api_screen_ok(mode)) mt_fail(ZF_SCREEN, "screen mode is not a menu-type screen");
        else if (ph != 0) mt_fail(ZF_GAME_BUSY, "the game's co-op phase is not 0");
        else if (!mt_call_host(g_mta.port, ctx)) mt_fail(ZF_INTERNAL, "exception inside the game's host routine");
        else { g_mta.phase_after = game_phase(); g_mta.link_after = game_u8(G_LINKST_RVA); if (g_mta.phase_after == 1 && g_mta.link_after == 1 && game_u8(G_SIDE_RVA) == 0) g_mta.ok = 1; else mt_fail(ZF_LISTEN, "the game did not reach the Waiting state (listen failed)"); }
    } else if (g_mta.kind == MTA_JOIN) {
        if (!api_screen_ok(mode)) mt_fail(ZF_SCREEN, "screen mode is not a menu-type screen");
        else if (ph != 0) mt_fail(ZF_GAME_BUSY, "the game's co-op phase is not 0");
        else if (!mt_call_join(g_mta.addr, (int64_t)strlen(g_mta.addr), ctx)) mt_fail(ZF_INTERNAL, "exception inside the game's join routine");
        else { g_mta.phase_after = game_phase(); g_mta.link_after = game_u8(G_LINKST_RVA); if (g_mta.phase_after == 2 && g_mta.link_after == 2 && game_u8(G_SIDE_RVA) == 1) g_mta.ok = 1; else mt_fail(ZF_UNREACHABLE, "the game could not connect to the host's game port"); }
    } else if (g_mta.kind == MTA_LEAVE) {
        if (ph != 0 && !mt_call_leave(ctx)) mt_fail(ZF_INTERNAL, "exception inside the game's leave routine");
        else { g_mta.phase_after = game_phase(); g_mta.ok = 1; }
    }
    g_mta.us = qpc_us() - t0; if (g_mta.us > g_mt_act_max_us) g_mt_act_max_us = g_mta.us;
    logf_("MT: %s call on the game's main thread: %s (screen mode %lld, game phase %d -> %d, %lld us)", g_mta.kind == MTA_HOST ? "host-start" : g_mta.kind == MTA_JOIN ? "join" : "leave",
          g_mta.ok ? "done" : g_mta.why, (long long)mode, ph, g_mta.phase_after, (long long)g_mta.us);
}
static NOINLINE void mt_pump_body(void *ctx) {      // runs on the game's main thread once per frame (msghook.h: g_mt_hook)
    int64_t t = qpc_us();
    if (!g_rt_layer_live) { InterlockedExchange(&g_rt_layer_live, 1); logf_("MT: the main-thread hook runs (first frame on thread %lu)", (unsigned long)GetCurrentThreadId()); }
    if (InterlockedExchange(&g_mt_reset_req, 0)) { g_mt_gap_max_us = 0; g_mt_act_max_us = 0; g_mt_prev_us = 0; InterlockedExchange(&g_mt_frames, 0); }
    if (InterlockedExchange(&g_msg_reset_req, 0)) {      // a new / ended session: the message machinery's main-thread-only state starts afresh
        g_msg_prev_rem = 0.f; g_msg_owner = 0; g_msg_game_t0 = 0; g_msg_ours[0] = 0; g_msg_st_seen = 0xFFFFFFFFu; g_msg_st_t = 0; g_msg_st_done = 0;
    }
    if (g_mt_prev_us) { int64_t gap = t - g_mt_prev_us; if (gap > g_mt_gap_max_us) g_mt_gap_max_us = gap; }
    g_mt_prev_us = t; InterlockedIncrement(&g_mt_frames);
    if (InterlockedCompareExchange(&g_mta.state, 1, 1) == 1 && g_mta.kind != MTA_NONE) { mt_exec(ctx); MemoryBarrier(); InterlockedExchange(&g_mta.state, 2); }
}
static void ovl_pump(void);                           // stage 19: ovlhook.h (the in-game panel; included after this file)
static void ovl_setup(void);
#ifdef ZAR_DEV
static int ovl_tc(const char *line, char *out, size_t n);
#endif
// stage 24: the Steam mode's per-frame work, on the game's main thread: verification retries until Steam is ready, the tunnel's main tick (messages in / out, lobby state, timeouts), and the +connect_lobby hand-over
static NOINLINE uint64_t rd_game_u64(const void *p) { return *(volatile const uint64_t *)p; }
static NOINLINE void wr_game_u64(void *p, uint64_t v) { *(volatile uint64_t *)p = v; }
static uint64_t game_pending_lobby(void) { uint64_t v = 0; __try { v = rd_game_u64(g_base + GA_G_PENDING_LOBBY); } __except (1) { v = 0; } return v; }
static void game_set_pending_lobby(uint64_t v) { __try { wr_game_u64(g_base + GA_G_PENDING_LOBBY, v); } __except (1) {} }
static void rt_kick(void);
static NOINLINE void sn_pump_main_body(void) {
    if (!g_sn_cfg) return;
    if (!InterlockedCompareExchange(&g_sw.ready, 1, 1)) { sn_win_try_setup(); if (!InterlockedCompareExchange(&g_sw.ready, 1, 1)) return; }
    int64_t now = (int64_t)GetTickCount64();
#ifdef ZAR_DEV
    if (g_fk_on) { sw_lock(NULL); fk_pump_callbacks(&g_sn, now); sw_unlock(NULL); }       // (development switch ZAR_STEAM_FAKE only)
#endif
    sn_main_tick(&g_sn, now);
    uint64_t pl = game_pending_lobby();                              // +connect_lobby <id>: the game's per-frame code reads this global right after this hook (call site 0x3A2327 -> 0x3A232F), so taking it here wins the race
    if (pl && sn_cl_take(&g_sn, pl, now)) game_set_pending_lobby(0);
    if (g_sn.pend_inv_kind) rt_kick();                               // an invite decision is waiting for the engine: make sure the controller thread exists (it is created lazily by the first API call) and wakes up
    uint64_t rl; if (sn_take_restore(&g_sn, &rl) && game_pending_lobby() == 0) { game_set_pending_lobby(rl); logf_("STEAMNET: the launch-argument lobby is not a mod lobby: handed back to the game unchanged"); }
}
static void sn_pump_main(void) { __try { sn_pump_main_body(); } __except (1) { static int once; if (!once++) logf_("STEAMNET EXCEPTION in the main-thread tick: skipped this frame"); } }
static void mt_pump(void *ctx) { mt_pump_body(ctx); share_pump(); sn_pump_main(); ovl_pump(); }
// controller side: post one action and wait for the main thread (<= MT_WAIT_MS). cancel_ok: a pending (not yet started) action may be retracted when the session is being cancelled.
// Returns 1 = ran (g_mta.ok tells the result), 0 = the main thread did not get to it (retracted), -1 = cancelled before it ran.
static int rt_leaving(void);
static void rt_steam_stop(void);
static int rt_mt_call(int kind, int port, const char *addr, int cancel_ok) {
    for (int i = 0; i < 200 && InterlockedCompareExchange(&g_mta.state, 0, 0) != 0; i++) Sleep(10);     // a previous action (a leave the main thread has not run yet) is still queued
    if (InterlockedCompareExchange(&g_mta.state, 0, 0) != 0) return 0;
    g_mta.kind = kind; g_mta.port = port; g_mta.addr[0] = 0; if (addr) snprintf(g_mta.addr, sizeof g_mta.addr, "%s", addr);
    g_mta.ok = 0; g_mta.fail = ZF_INTERNAL; g_mta.why[0] = 0; MemoryBarrier(); InterlockedExchange(&g_mta.state, 1);
    ULONGLONG t0 = GetTickCount64();
    for (;;) {
        if (InterlockedCompareExchange(&g_mta.state, 2, 2) == 2) { MemoryBarrier(); return 1; }
        if (cancel_ok && rt_leaving() && InterlockedCompareExchange(&g_mta.state, 0, 1) == 1) return -1;
        if (GetTickCount64() - t0 > MT_WAIT_MS) {
            if (kind != MTA_LEAVE && InterlockedCompareExchange(&g_mta.state, 0, 1) == 1) { logf_("MT: the game's main thread did not run the queued action within %d ms: retracted", MT_WAIT_MS); return 0; }
            if (kind == MTA_LEAVE) { logf_("MT: the game's main thread has not run the leave yet (it stays queued; the mod goes on tearing down)"); return 0; }
        }
        Sleep(4);
    }
}
static void rt_mt_done(void) { InterlockedExchange(&g_mta.state, 0); }

// ------------------------------------------------------------------ helpers
static int rt_leaving(void) { if (!g_api_cs_ready) return 0; EnterCriticalSection(&g_api_cs); int v = g_sm.st == AS_LEAVING; LeaveCriticalSection(&g_api_cs); return v; }
static void rt_set_fail(int reason, const char *detail) {
    EnterCriticalSection(&g_api_cs);
    if (g_sm.st != AS_LEAVING || g_sm.pend_fail == ZF_NONE) { snprintf(g_fail_detail, sizeof g_fail_detail, "%s", detail ? detail : ""); }
    ap_ev_fail(&g_sm, reason);
    LeaveCriticalSection(&g_api_cs);
    logf_("API: failure %s (%s)", ap_fail_name(reason), detail ? detail : "");
}
static int snap_players(void) { EnterCriticalSection(&g_title_cs); int n = g_snap_players; LeaveCriticalSection(&g_title_cs); return n; }
static void rt_note_players(int n) { if (!InterlockedCompareExchange(&g_api_cs_ready, 1, 1)) return; EnterCriticalSection(&g_api_cs); ap_ev_players(&g_sm, n); LeaveCriticalSection(&g_api_cs); }
void zar_generate_key(char *out, int cap) {
    static const char al[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";       // 32 symbols, no 0/O/1/I/l
    if (cap < 13) { if (cap > 0) out[0] = 0; return; }
    for (int i = 0; i < 12; i++) { unsigned v = 0; rand_s(&v); out[i] = al[v & 31]; }
    out[12] = 0;
}
int zar_key_valid(const char *key) { return api_key_ok(key); }
int zar_address_valid(const char *addr, char *why, int cap) { char h[128]; int p; char w[96]; int ok = api_addr_parse(addr, h, sizeof h, &p, w, sizeof w); if (why && cap > 0) snprintf(why, (size_t)cap, "%s", w); return ok; }
void zar_stall_reset(void) { InterlockedExchange(&g_mt_reset_req, 1); }
void zar_stall_stats(int *frames, int *gap_max_ms, int *action_max_ms) {
    if (frames) *frames = (int)InterlockedCompareExchange(&g_mt_frames, 0, 0);
    if (gap_max_ms) *gap_max_ms = (int)(g_mt_gap_max_us / 1000); if (action_max_ms) *action_max_ms = (int)(g_mt_act_max_us / 1000);
}
static void rt_collect_candidates(int port, int lan) {
    g_n_cand = 0;
    if (lan) {
        ULONG len = 0; GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, NULL, NULL, &len);
        IP_ADAPTER_ADDRESSES *a = len ? (IP_ADAPTER_ADDRESSES *)malloc(len) : NULL;
        if (a && GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, NULL, a, &len) == NO_ERROR) {
            for (IP_ADAPTER_ADDRESSES *p = a; p && g_n_cand < ZAR_MAX_CAND - 1; p = p->Next) {
                if (p->OperStatus != IfOperStatusUp || p->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
                for (IP_ADAPTER_UNICAST_ADDRESS *u = p->FirstUnicastAddress; u && g_n_cand < ZAR_MAX_CAND - 1; u = u->Next) {
                    if (!u->Address.lpSockaddr || u->Address.lpSockaddr->sa_family != AF_INET) continue;
                    const unsigned char *ip = (const unsigned char *)&((struct sockaddr_in *)u->Address.lpSockaddr)->sin_addr;
                    if (ip[0] == 127 || (ip[0] == 169 && ip[1] == 254) || ip[0] == 0) continue;
                    snprintf(g_cand[g_n_cand++], sizeof g_cand[0], "%u.%u.%u.%u:%d", ip[0], ip[1], ip[2], ip[3], port);
                }
            }
        }
        free(a);
    }
    if (g_n_cand < ZAR_MAX_CAND) snprintf(g_cand[g_n_cand++], sizeof g_cand[0], "127.0.0.1:%d%s", port, lan ? " (this PC)" : "");
}

// ------------------------------------------------------------------ settings persistence (role menu): last_host and key in zar.ini, atomic (temp file + replace), every other byte kept
static int rt_ini_path(wchar_t *p, size_t n) { return swprintf(p, n, L"%ls\\zar.ini", g_dlldir) > 0; }
static void rt_persist(const char *k1, const char *v1, const char *k2, const char *v2) {      // k2 may be NULL. Never logs a value.
#ifdef ZAR_DEV
    char e[8]; if (env_get("ZAR_NO_PERSIST", e, sizeof e) && e[0] == '1') { logf_("SETTINGS: not saved (ZAR_NO_PERSIST=1)"); return; }
#endif
    wchar_t ini[MAX_PATH + 32], tmp[MAX_PATH + 48]; if (!rt_ini_path(ini, MAX_PATH + 32)) return;
    swprintf(tmp, MAX_PATH + 48, L"%ls.tmp%lu", ini, GetCurrentProcessId());
    char *old = NULL; DWORD on = 0;
    HANDLE h = CreateFileW(ini, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) { DWORD sz = GetFileSize(h, NULL); if (sz != INVALID_FILE_SIZE && sz < 65536) { old = (char *)calloc(1, sz + 1); if (old) { ReadFile(h, old, sz, &on, NULL); old[on] = 0; } } CloseHandle(h); }
    if (!old) old = (char *)calloc(1, 1);
    const char *keys[2] = { k1, k2 }, *vals[2] = { v1, v2 }; int nk = k2 ? 2 : 1; char cur[200]; int same = 1;
    for (int i = 0; i < nk; i++) { if (!ini_find(old, keys[i], cur, sizeof cur) || strcmp(cur, vals[i])) same = 0; }
    if (same) { free(old); return; }
    size_t cap = on + 256 + KEY_MAX * 2; char *nw = (char *)malloc(cap);
    size_t nl = nw ? ini_merge(old, on, keys, vals, nk, nw, cap) : 0;
    int ok = 0; DWORD err = 0;
    if (nl) {
        HANDLE w = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (w != INVALID_HANDLE_VALUE) { DWORD wr = 0; if (WriteFile(w, nw, (DWORD)nl, &wr, NULL) && wr == nl && FlushFileBuffers(w)) ok = 1; else err = GetLastError(); CloseHandle(w); } else err = GetLastError();
        if (ok) { ok = 0; for (int i = 0; i < 8 && !ok; i++) { if (MoveFileExW(tmp, ini, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) ok = 1; else { err = GetLastError(); Sleep(25); } } }
        if (!ok) DeleteFileW(tmp);
    }
    if (ok) logf_("SETTINGS: saved %s%s%s in zar.ini (atomic replace; values not logged)", k1, k2 ? " and " : "", k2 ? k2 : "");
    else logf_("SETTINGS: could not save zar.ini (error %lu): the panel will not be prefilled next time", (unsigned long)err);
    free(nw); free(old);
}

// ------------------------------------------------------------------ per-session reset (see analysis\runtime-role.md for the audited list)
static void rt_reset_state(int role, const char *key) {
    ModelSet ms = { &g_R, &g_hio, &g_S, &g_p3, &g_neg, &g_rx, &g_gctl, &g_ntc, &g_disp, &g_fz_lo, &g_fz_frame_ok };
    ModelCfg mc; memset(&mc, 0, sizeof mc);
    mc.role = role; mc.key = key; mc.relay_logf = relay_log; mc.io_rr = s1_real_recv; mc.io_rs = s1_real_send; mc.io_egx = gx_emit;
    { SessEnv se = { NULL, sc_send, sc_drop, sc_data_drop, sc_log, sc_pool_hash, sc_neg, sc_mode_for, sc_cur_up }; mc.se = se; }
    mc.game_port = g_cfg.game_port; mc.notices_on = g_msg_tr_ok && g_cfg.messages && (role == ROLE_HOST || role == ROLE_GUEST); mc.cursor_selftest = g_cur_selftest;
    mc.grx_logf = logf_; mc.grx_dumpf = (g_plan3_flag ? grx_dump_cb : NULL); mc.gctl_cur_cb = (g_cur_cfg ? cur_display_cb : NULL);
    // models + OS-level host state, all under the relay lock (the worker threads are stopped when this runs, but the game's main thread may still call the S1 hooks)
    EnterCriticalSection(&g_rcs);
    EnterCriticalSection(&g_ntc_cs); EnterCriticalSection(&g_cur_cs);
    models_reset(&ms, &mc);
    LeaveCriticalSection(&g_cur_cs); LeaveCriticalSection(&g_ntc_cs);
    g_s1 = INVALID_SOCKET; g_hio_fault = 0;
    for (int g = 0; g <= NG_MAX; g++) { rb_free(&g_x[g].out); rb_free(&g_x[g].held); rb_free(&g_x[g].pre.b); memset(&g_x[g], 0, sizeof g_x[g]); g_x[g].s = INVALID_SOCKET; }
    for (int i = 0; i < CTL_SLOTS; i++) { rb_free(&g_ctl[i].in.b); memset(&g_ctl[i], 0, sizeof g_ctl[i]); cq_free(&g_cq[i]); }
    cq_free(&g_gq);
    ctl_slots_init(); g_g1_ready = INVALID_SOCKET; g_n_loc_refused = 0; InterlockedExchange(&g_game_lport, 0); InterlockedExchange(&g_front_up, 0);
    LeaveCriticalSection(&g_rcs);
    // guest side + negotiation / latch state
    g_rxsock = INVALID_SOCKET; g_pre_sent = 0; g_recv_pending_eof = g_recv_pending_err = 0; g_nprobed = 0; memset(g_probed, 0, sizeof g_probed);
    InterlockedExchange(&g_gidx, 0); InterlockedExchange(&g_link, 0); InterlockedExchange(&g_gidx_known, 0);
    InterlockedExchange(&g_slot_state, 0); InterlockedExchange(&g_slot_link, 0); InterlockedExchange(&g_slot_port, 0); InterlockedExchange(&g_slot_busy_seen, 0);
    InterlockedExchange(&g_slot_reason, 0); InterlockedExchange(&g_ever_joined, 0); InterlockedExchange(&g_ctl_connected, 0); InterlockedExchange(&g_solo, 0);
    InterlockedExchange(&g_mode_final, 0); InterlockedExchange(&g_mode_val, 0); g_ctl_down_t0 = 0;
    if (g_p3_flag && !g_p3_verified) { InterlockedExchange(&g_p3_mode, 0); InterlockedExchange(&g_p3_latched, 1); } else { InterlockedExchange(&g_p3_mode, 0); InterlockedExchange(&g_p3_latched, 0); }
    g_n_hash_p3 = 0; g_n_exec_all = 0; g_fixups = g_foreign_rejected = g_keyfix = 0; memset(&g_ex, 0, sizeof g_ex);
    EnterCriticalSection(&g_hq_cs); g_hq_r = g_hq_w = 0; g_up_dirty = 0; g_up_mn = 0; LeaveCriticalSection(&g_hq_cs);
    g_cur_pings_added = g_cur_other_thread = g_cur_ping_calls = g_cur_ping_recol = 0; memset((void *)g_cur_ping_who, 0, sizeof g_cur_ping_who); memset(g_cst, 0, sizeof g_cst);
    // title snapshot
    EnterCriticalSection(&g_title_cs); g_snap_players = 0; memset(g_snap_pr, 0, sizeof g_snap_pr); g_snap_names[0] = 0; g_snap_host[0] = 0; memset(g_snap_nm, 0, sizeof g_snap_nm); LeaveCriticalSection(&g_title_cs);
    InterlockedExchange(&g_msg_reset_req, 1);
}
static void rt_ensure_label_thread(void) { if (!g_title_on) { g_title_on = 1; HANDLE lt = CreateThread(NULL, 0, label_thread, NULL, 0, NULL); if (lt) CloseHandle(lt); } }

// ------------------------------------------------------------------ one-time installation of everything a session needs (at the first host / join). Hooks stay installed afterwards, inert between sessions.
// Why not remove them on leave: MinHook removal while another thread may be inside the trampoline / detour (the game's main thread inside a cursor loop-back pass, a recv hook, the pool swap stub) is
// the dangerous operation; every one of these hooks already tests g_role / its feature state at call time and forwards untouched (hk_cmd, hk_stamp, hk_start, the Winsock wrappers, msg_tr_hook,
// cur_c_*, p3c_swap_*, hk_myhash). Installing once also means no run-time MH_EnableHook freeze of the game's threads after the first session.
static int rt_install_once(char *why, size_t wn) {
    if (g_rt_installed) return 1;
    WSADATA wd; WSAStartup(MAKEWORD(2, 2), &wd);
    HMODULE ws = LoadLibraryA("ws2_32.dll"); if (!ws) { snprintf(why, wn, "ws2_32.dll not loadable"); return 0; }
    lat_clock_us = qpc_us;
    g_p3_flag = g_cfg.pool3; g_p3.lenient = !g_cfg.strict; { P3Env ev = { NULL, env_rd, env_wr, env_swap, env_tick, env_log }; g_p3.env = ev; }
    if (!g_p3_flag) logf_("POOL3 disabled (pool3 = 0): stage 4 behaviour, no pool3 hook is installed");
    else { char w2[400]; g_p3_verified = (g_rt_sig_cmd && g_rt_sig_stamp) ? p3_verify(w2, sizeof w2) : 0; if (!g_p3_verified) logf_("POOL3 disabled (%s)", g_rt_sig_cmd && g_rt_sig_stamp ? w2 : "the stage 4 hooks did not verify"); else logf_("POOL3 runtime verification passed: pool3=1 (menu session)"); }
    g_barfix_on = g_cfg.barfix; g_plan3_flag = g_cfg.plan3;
    MH_STATUS crit = MH_OK, st;
#define HC(n) do { st = hook_one(ws, #n, (void *)h_##n, (void **)&o_##n); if (st != MH_OK) crit = st; } while (0)
    HC(send); HC(recv); HC(sendto); HC(recvfrom); HC(WSASend); HC(WSARecv); HC(connect); HC(WSAConnect); HC(accept); HC(bind); HC(listen); HC(closesocket);
#undef HC
    if (crit != MH_OK) { snprintf(why, wn, "a Winsock hook could not be created (%s)", MH_StatusToString(crit)); return 0; }
    st = MH_CreateHook((LPVOID)(g_base + CMD_RVA), (LPVOID)hk_cmd, (LPVOID *)&o_cmd); logf_("hook lockstep_remote_cmd @ base+0x%x: create=%s", CMD_RVA, MH_StatusToString(st)); g_rt_cmd_hooked = st == MH_OK;
    st = MH_CreateHook((LPVOID)(g_base + STAMP_RVA), (LPVOID)hk_stamp, (LPVOID *)&o_stamp); logf_("hook lockstep_stamp @ base+0x%x: create=%s", STAMP_RVA, MH_StatusToString(st)); g_rt_stamp_hooked = st == MH_OK;
    if (!g_rt_cmd_hooked || !g_rt_stamp_hooked) { snprintf(why, wn, "the lockstep hooks could not be created"); return 0; }
    if (g_p3_flag && g_p3_verified) {
        MH_STATUS s1 = MH_CreateHook((LPVOID)(g_base + RVA_SWAP), (LPVOID)p3_swap_detour, (LPVOID *)&g_p3_orig_swap);
        MH_STATUS s2 = MH_CreateHook((LPVOID)(g_base + RVA_START), (LPVOID)hk_start, (LPVOID *)&o_start);
        MH_STATUS s3 = MH_CreateHook((LPVOID)(g_base + RVA_MYHASH), (LPVOID)hk_myhash, (LPVOID *)&o_myhash);
        logf_("POOL3 hooks: swap FUN_1402f0f30=%s start FUN_1402e62b0=%s lockstep_my_hash=%s", MH_StatusToString(s1), MH_StatusToString(s2), MH_StatusToString(s3));
        if (s1 != MH_OK || s2 != MH_OK || s3 != MH_OK) {
            if (s1 == MH_OK) MH_RemoveHook((LPVOID)(g_base + RVA_SWAP)); if (s2 == MH_OK) MH_RemoveHook((LPVOID)(g_base + RVA_START)); if (s3 == MH_OK) MH_RemoveHook((LPVOID)(g_base + RVA_MYHASH));
            g_p3_verified = 0; logf_("POOL3 disabled (could not create all hooks): stage 4 behaviour");
        }
    }
    g_msg_tr_ok = msg_tr_only();
    cursors_install();
    st = MH_EnableHook(MH_ALL_HOOKS); logf_("MH_EnableHook(all)=%s", MH_StatusToString(st));
    if (st != MH_OK) { snprintf(why, wn, "MH_EnableHook failed (%s)", MH_StatusToString(st)); return 0; }
    leaderboard_hook_install();
    g_rt_installed = 1;
    logf_("MENU: session machinery installed for the first session (kept installed, inert between sessions): Winsock wrappers (12), lockstep hooks (2), pool3 hooks %s, status-line hook %s, cursor draw hooks %s, leaderboard guard",
          (g_p3_flag && g_p3_verified) ? "yes" : "no", g_msg_tr_ok ? "yes" : "no", InterlockedCompareExchange(&g_cur_state, 1, 1) == 1 ? "yes" : "no");
    return 1;
}

// ------------------------------------------------------------------ session begin / teardown (controller thread)
static void rt_session_begin(int role, const char *key, const char *host_ip, int game_port, int lan) {
    EnterCriticalSection(&g_api_cs); snprintf(g_sess_key, sizeof g_sess_key, "%s", key ? key : ""); LeaveCriticalSection(&g_api_cs);
    strncpy(g_cfg.key, key ? key : "", KEY_MAX); g_cfg.key[KEY_MAX] = 0; strncpy(g_logkey, g_cfg.key, KEY_MAX); g_logkey[KEY_MAX] = 0;
    g_cfg.game_port = game_port; g_cfg.join_port = 0; g_cfg.join_host[0] = 0; g_cfg.link = 0;
    if (host_ip) snprintf(g_cfg.host, sizeof g_cfg.host, "%s", host_ip);
    if (role == ROLE_HOST) { g_cfg.bind_addr = lan ? 0ul : (127ul | 1ul << 24); strcpy(g_cfg.bind, lan ? "0.0.0.0" : "127.0.0.1"); g_cfg.bind_loopback = !lan; }
    InterlockedExchange(&g_game_bind_lo, role == ROLE_HOST); InterlockedExchange(&g_bounded_dial, role == ROLE_GUEST);       // stage 21: the game's own listener is ALWAYS moved to 127.0.0.1 (the mod's front door is the only public listener)
    g_nonce = rand64();
    rt_reset_state(role, g_cfg.key);
    if (role == ROLE_HOST) {
        g_R.allow_merge = g_rt_cmd_hooked && !g_cfg.no_merge; g_neg.host_plan = g_plan3_flag; g_neg.host_want = g_p3_flag; g_neg.host_ok = g_p3_verified; g_neg.tag = P3_TAG; g_R.neg = &g_neg; if (g_plan3_flag) g_R.dumpf = plan_dump_cb;
        if (InterlockedCompareExchange(&g_cur_state, 1, 1) == 1) { g_R.cur.pub = cur_display_cb; g_R.cur.ud = NULL; g_R.cur.selftest = g_cur_selftest; }
#ifdef ZAR_DEV
        char d[64]; if (env_get("ZAR_LAT_DEBUG_DELAY", d, sizeof d)) { int gi = 2; for (const char *q = d; *q && gi <= NG_MAX; gi++) { int v = atoi(q); if (v < 0) v = 0; if (v > 900) v = 900; g_R.dbg_pong_us[gi] = (int64_t)v * 1000; g_R.lat.dbg_us[gi] = (int64_t)v * 1000; const char *c = strchr(q, ','); if (!c) break; q = c + 1; } }
#endif
    }
    if (g_msg_tr_ok && g_cfg.messages) InterlockedCompareExchange(&g_msg_state, 1, 0);       // 0 -> 1 (a state of 2 = faulted earlier: stays off)
    rt_ensure_label_thread();
    InterlockedExchange(&g_stop, 0);
    g_role = role;                                                                            // last: hooks that test the role now see a fully reset session
    title_update();
}
static void rt_teardown(void) {
    int role = g_role;
    logf_("API: tearing the session down (was %s)", role == ROLE_HOST ? "hosting" : role == ROLE_GUEST ? "joined / joining" : "starting");
    // 1. the game: its own leave routine on the main thread (Bye to the partner, closes the link and the listener, zeroes the co-op block). Only if the game is in a session at all.
    int ph = game_phase();
    if (ph != 0 && ph != -1) {
        int r = rt_mt_call(MTA_LEAVE, 0, NULL, 0);
        if (r == 1) { logf_("API: the game's leave routine ran (phase %d -> %d)", g_mta.phase_before, g_mta.phase_after); rt_mt_done(); }
        else logf_("API: the game's leave routine did not run yet (main thread busy / not running); the game still has its link until it does");
    }
    // 1b. stage 24: the Steam part (leave the lobby, close the tunnel streams) while the main thread still ticks
    rt_steam_stop();
    // 2. the session's threads
    InterlockedExchange(&g_stop, 1);
    if (g_nthr) { DWORD w = WaitForMultipleObjects((DWORD)g_nthr, g_thr, TRUE, 5000); if (w == WAIT_TIMEOUT) { g_rt_leaked++; logf_("RT: a session thread did not stop within 5 s (it is abandoned; the next session is refused)"); } for (int i = 0; i < g_nthr; i++) CloseHandle(g_thr[i]); g_nthr = 0; }
    // 3. every model / table / flag back to the process-start state; the role last
    g_role = ROLE_MENU; InterlockedExchange(&g_game_bind_lo, 0); InterlockedExchange(&g_bounded_dial, 0);
    InterlockedCompareExchange(&g_msg_state, 0, 1);                                           // notices off (a faulted state of 2 stays)
    rt_reset_state(ROLE_MENU, "");
    InterlockedExchange(&g_stop, 0);
    EnterCriticalSection(&g_api_cs); g_sess_key[0] = 0; g_sess_port = 0; g_sess_lan = 0; g_n_cand = 0; g_peer[0] = 0; LeaveCriticalSection(&g_api_cs);
    strncpy(g_cfg.key, g_saved_key, KEY_MAX); g_cfg.key[KEY_MAX] = 0;
    title_update();                                                                           // the label thread then strips the tag from the window title
    EnterCriticalSection(&g_api_cs); ap_ev_left(&g_sm); int st = ap_public(&g_sm), fl = g_sm.fail; LeaveCriticalSection(&g_api_cs);
    logf_("API: session ended: state %s%s%s", ap_state_name(st), st == ZS_FAILED ? ", reason " : "", st == ZS_FAILED ? ap_fail_name(fl) : "");
}

// ------------------------------------------------------------------ bounded resolve (a host NAME): the lookup runs on a helper thread so that the controller can still cancel / give up
typedef struct { volatile LONG refs, done; unsigned long addr; int ok; char host[130]; } ResolveJob;
static DWORD WINAPI resolve_thread(LPVOID p) {
    ResolveJob *j = (ResolveJob *)p; WSADATA wd; WSAStartup(MAKEWORD(2, 2), &wd);
    struct addrinfo h, *res = NULL; memset(&h, 0, sizeof h); h.ai_family = AF_INET; h.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(j->host, NULL, &h, &res) == 0 && res) { j->addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr; j->ok = 1; freeaddrinfo(res); }
    InterlockedExchange(&j->done, 1); if (InterlockedDecrement(&j->refs) == 0) free(j); return 0;
}
static int rt_resolve(const char *host, unsigned long *addr, int ms) {      // 1 = ok, 0 = failed / timed out, -1 = cancelled
    ResolveJob *j = (ResolveJob *)calloc(1, sizeof *j); if (!j) return 0; j->refs = 2; snprintf(j->host, sizeof j->host, "%s", host);
    HANDLE t = CreateThread(NULL, 0, resolve_thread, j, 0, NULL); if (!t) { free(j); return 0; } CloseHandle(t);
    ULONGLONG t0 = GetTickCount64(); int res = 0;
    for (;;) {
        if (InterlockedCompareExchange(&j->done, 1, 1)) { res = j->ok; if (res) *addr = j->addr; break; }
        if (rt_leaving()) { res = -1; break; }
        if (GetTickCount64() - t0 > (ULONGLONG)ms) { res = 0; break; }
        Sleep(20);
    }
    if (InterlockedDecrement(&j->refs) == 0) free(j);
    return res;
}

// ------------------------------------------------------------------ run host
static int rt_steam_host_open(int port, const char *key);
static void rt_run_host(int port, int lan, const char *key, int steam) {
    char why[240];
    if (!rt_install_once(why, sizeof why)) { rt_set_fail(ZF_INTERNAL, why); return; }
    if (g_rt_leaked) { rt_set_fail(ZF_INTERNAL, "an earlier session thread is still stuck: restart the game"); return; }
    rt_session_begin(ROLE_HOST, key, NULL, port, lan);
    if (steam) logf_("API: host with STEAM requested: no public port at all: the mod's listener is on 127.0.0.1:%d (this PC only) and guests reach it through the Steam tunnel", port);
    else logf_("API: host requested: ONE port %d (the only one to forward), %s", port, lan ? "other PCs may connect (public listener on 0.0.0.0; the game's own listener stays on 127.0.0.1)" : "this PC only (public listener on 127.0.0.1)");
    if (lan) logf_("*** WARNING *** the public listener binds to 0.0.0.0:%d: it is reachable from other machines and parses bytes from them (only this one port; the game's own listener stays on 127.0.0.1). A session key is set (every guest, the first included, must present it; it is sent unencrypted, so it keeps strangers out but does not stop eavesdropping).", port);
    SOCKET Lp = listen_on("DLL public listener (one port)", g_cfg.game_port);
    if (Lp == INVALID_SOCKET) { char d[100]; snprintf(d, sizeof d, "cannot listen on port %d", g_cfg.game_port); rt_set_fail(ZF_LISTEN, d); return; }
    ctl_slots_init();
    g_thr[0] = CreateThread(NULL, 0, x_worker, NULL, 0, NULL); g_thr[1] = CreateThread(NULL, 0, ctl_host_thread, NULL, 0, NULL); g_thr[2] = CreateThread(NULL, 0, front_thread, (LPVOID)(uintptr_t)Lp, 0, NULL); g_nthr = 3;
    if (!g_thr[0] || !g_thr[1] || !g_thr[2]) { rt_set_fail(ZF_INTERNAL, "could not start the relay threads"); return; }
    if (rt_leaving()) return;
    int r = rt_mt_call(MTA_HOST, port, NULL, 1);
    if (r != 1) { rt_set_fail(r < 0 ? ZF_CANCELLED : ZF_INTERNAL, r < 0 ? "cancelled" : "the game's main thread did not run the host start"); return; }
    int ok = g_mta.ok, code = g_mta.fail; char w[160]; snprintf(w, sizeof w, "%s", g_mta.why); rt_mt_done();
    if (!ok) { rt_set_fail(code, w); return; }
    if (steam && !rt_steam_host_open(port, key)) return;
    rt_collect_candidates(port, lan);
    EnterCriticalSection(&g_api_cs); g_sess_port = port; g_sess_lan = lan; g_peer[0] = 0; ap_ev_host_ready(&g_sm); int np = snap_players(); ap_ev_players(&g_sm, np > 1 ? np : 1); LeaveCriticalSection(&g_api_cs);
    g_run_since = GetTickCount64();
    logf_("API: hosting on game port %d (%s)", port, steam ? "Steam: this PC only, guests come through the Steam tunnel" : lan ? "other PCs may connect" : "this PC only");
    if (!steam) { rt_persist("key", key, NULL, NULL);
    EnterCriticalSection(&g_api_cs); snprintf(g_saved_key, sizeof g_saved_key, "%s", key); LeaveCriticalSection(&g_api_cs); }
}

// ------------------------------------------------------------------ run join
static void rt_run_join(const char *addr, const char *key) {
    char host[128], why[240]; int port; unsigned long ip = 0;
    if (!api_addr_parse(addr, host, sizeof host, &port, why, sizeof why)) { rt_set_fail(ZF_BAD_ADDRESS, why); return; }
    if (!ipv4_parse(host, &ip)) {
        int rr = rt_resolve(host, &ip, 4000);
        if (rr < 0) { rt_set_fail(ZF_CANCELLED, "cancelled while looking up the host name"); return; }
        if (rr == 0) { rt_set_fail(ZF_BAD_ADDRESS, "the host name could not be resolved"); return; }
    }
    if (rt_leaving()) return;
    const unsigned char *b = (const unsigned char *)&ip; char ipstr[24]; snprintf(ipstr, sizeof ipstr, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    if (!rt_install_once(why, sizeof why)) { rt_set_fail(ZF_INTERNAL, why); return; }
    if (g_rt_leaked) { rt_set_fail(ZF_INTERNAL, "an earlier session thread is still stuck: restart the game"); return; }
    rt_session_begin(ROLE_GUEST, key, ipstr, port, 0);
    logf_("API: join requested: host %s (as %s), port %d (control and game connections both go there)", host, ipstr, port);
    EnterCriticalSection(&g_api_cs); snprintf(g_peer, sizeof g_peer, "%s", addr); LeaveCriticalSection(&g_api_cs);
    ULONGLONG t0 = GetTickCount64();
    g_thr[0] = CreateThread(NULL, 0, ctl_guest_thread, NULL, 0, NULL); g_nthr = 1; if (!g_thr[0]) { rt_set_fail(ZF_INTERNAL, "could not start the control thread"); return; }
    // 1. probe + control handshake + slot answer on the control thread; this thread only watches the clock and the cancel flag
    for (;;) {
        JDec d = join_hs_decide((int)(GetTickCount64() - t0), (int)InterlockedCompareExchange(&g_slot_state, 0, 0), (int)InterlockedCompareExchange(&g_slot_reason, 0, 0), (int)InterlockedCompareExchange(&g_slot_busy_seen, 0, 0), rt_leaving());
        if (d.d == JD_GO) break;
        if (d.d == JD_FAIL) { char w[120]; snprintf(w, sizeof w, "control handshake with %s:%d: %s", ipstr, port, ap_fail_name(d.fail)); rt_set_fail(d.fail, w); return; }
        Sleep(20);
    }
    logf_("API: the host answered on its port (%d ms): slot received, now the game's own join", (int)(GetTickCount64() - t0));
    // 2. the game's own join, on the main thread (the dial is bounded by h_connect; the slot answer is already here, so steer_connect does not wait)
    char gaddr[40]; snprintf(gaddr, sizeof gaddr, "%s:%d", ipstr, port);
    int r = rt_mt_call(MTA_JOIN, port, gaddr, 1);
    if (r != 1) { rt_set_fail(r < 0 ? ZF_CANCELLED : ZF_INTERNAL, r < 0 ? "cancelled" : "the game's main thread did not run the join"); return; }
    int ok = g_mta.ok, code = g_mta.fail; char w[160]; snprintf(w, sizeof w, "%s", g_mta.why); rt_mt_done();
    if (!ok) { rt_set_fail(code, w); return; }
    // 3. the host's assignment + roster must follow
    ULONGLONG t1 = GetTickCount64();
    for (;;) {
        JDec d = join_done_decide((int)(GetTickCount64() - t1), g_idx() > 0, snap_players() > 0, game_phase(), rt_leaving());
        if (d.d == JD_GO) break;
        if (d.d == JD_FAIL) { rt_set_fail(d.fail, "after the game's join"); return; }
        Sleep(20);
    }
    EnterCriticalSection(&g_api_cs); ap_ev_joined(&g_sm, g_idx()); int np = snap_players(); ap_ev_players(&g_sm, np); LeaveCriticalSection(&g_api_cs);
    g_run_since = GetTickCount64();
    logf_("API: joined as guest %d (%d players)", g_idx(), np);
    if (!g_steam_sess) { rt_persist("last_host", addr, "key", key);      // (a Steam session has no address and an internal key: nothing of it is remembered)
    EnterCriticalSection(&g_api_cs); snprintf(g_saved_key, sizeof g_saved_key, "%s", key); snprintf(g_saved_last_host, sizeof g_saved_last_host, "%s", addr); LeaveCriticalSection(&g_api_cs); }
}

// ------------------------------------------------------------------ stage 24: the Steam mode (host with Steam / join through a Steam invite)
static int api_refuse(int code, const char *extra);
static int rt_steam_fail_code(int kind, int host) {
    switch (kind) { case SNF_UNAVAILABLE: return ZF_STEAM_UNAVAILABLE; case SNF_CREATE: return ZF_STEAM_LOBBY; case SNF_TIMEOUT: return host ? ZF_STEAM_LOBBY : ZF_STEAM_JOIN; case SNF_VERSION: return ZF_HOST_VERSION; case SNF_FULL: return ZF_FULL;
    case SNF_LOST: return ZF_HOST_GONE; case SNF_BUSY: return ZF_BUSY; default: return host ? ZF_STEAM_LOBBY : ZF_STEAM_JOIN; }
}
static int rt_steam_host_open(int port, const char *key) {
    g_steam_sess = 1; g_sns.front_port = port;
    if (!sn_host_begin(&g_sn, key, g_sn_lobby_type, 8, g_sw.self)) { rt_set_fail(ZF_STEAM_LOBBY, "the Steam layer is busy (a Steam session is already running)"); return 0; }
    sn_worker_start();
    ULONGLONG t0 = GetTickCount64();
    for (;;) {
        SnStatus s; sn_status(&g_sn, &s);
        if (s.st == SNST_H_OPEN) break;
        if (s.st == SNST_FAILED) { rt_set_fail(rt_steam_fail_code(s.fail_kind, 1), s.fail); return 0; }
        if (rt_leaving()) return 0;
        if (GetTickCount64() - t0 > 20000) { rt_set_fail(ZF_STEAM_LOBBY, "Steam did not create the lobby within 20 s (is the game's main thread running?)"); return 0; }
        Sleep(20);
    }
    logf_("API: Steam lobby is open (%llu ms); the front door listens on 127.0.0.1:%d only", (unsigned long long)(GetTickCount64() - t0), port);
    return 1;
}
static void rt_steam_stop(void) {          // controller thread; the Steam calls themselves run on the main thread (sn_stop is completed by the next main tick)
    if (!InterlockedCompareExchange(&g_sw.ready, 1, 1)) { g_steam_sess = 0; return; }
    SnStatus s; sn_status(&g_sn, &s);
    if (s.mode != SNM_NONE || s.st == SNST_FAILED) {
        sn_stop(&g_sn); ULONGLONG t0 = GetTickCount64(); while (!sn_stopped(&g_sn) && GetTickCount64() - t0 < 3000) Sleep(10);
        if (!sn_stopped(&g_sn)) { logf_("STEAMNET: the main thread did not complete the stop within 3 s: state forced to idle (the lobby may stay open until the game exits)"); sn_force_reset(&g_sn); }
    }
    sn_clear_failed(&g_sn); sn_set_listener(&g_sn, 0); sn_worker_stop(); sns_close_all(&g_sns); g_steam_sess = 0; g_steam_join_pending = 0;
}
static void rt_steam_poll(void) {          // controller thread: what the main thread decided about Steam invites
    if (!InterlockedCompareExchange(&g_sw.ready, 1, 1)) return;
    int kind; uint64_t lobby;
    while (sn_pop_invite(&g_sn, &kind, &lobby)) {
        int64_t mode = game_mode(); int ph = game_phase(); int go = 0;
        EnterCriticalSection(&g_api_cs);
        if (kind == SNI_MOD) {
            int rc = 0; if (!ap_idle(&g_sm)) rc = ZF_WRONG_STATE; else if (!api_screen_ok(mode)) rc = ZF_SCREEN; else if (ph != 0) rc = ZF_GAME_BUSY;
            if (rc) api_refuse(rc, "A Steam invite to a multiplayer game arrived and was not taken.");
            else { ap_req_join(&g_sm); g_last_refusal[0] = 0; g_fail_detail[0] = 0; g_peer[0] = 0; g_sess_port = 0; g_sess_lan = 0; g_sess_key[0] = 0; g_n_cand = 0; go = 1; }
        } else if (kind == SNI_VERSION) {
            if (ap_idle(&g_sm)) { snprintf(g_fail_detail, sizeof g_fail_detail, "the lobby is a multiplayer lobby of another mod version"); ap_set_failed(&g_sm, ZF_HOST_VERSION); }
        } else api_refuse(ZF_WRONG_STATE, "A Steam invite to a multiplayer game arrived while you are already in a session or connecting: leave first.");
        LeaveCriticalSection(&g_api_cs);
        if (kind == SNI_MOD && go) { logf_("API: a Steam invite to a multiplayer game was accepted: joining through Steam"); g_steam_sess = 2; g_steam_join_pending = 1; sn_guest_go(&g_sn); }
        else if (kind == SNI_MOD) sn_guest_drop(&g_sn, "the multiplayer engine is busy or the screen is not the start menu");
        else if (kind == SNI_VERSION) logf_("API: Steam invite refused: the host runs another mod version");
    }
}
static void rt_run_join_steam(void) {      // controller thread; the API state is already CONNECTING and the core has been told to go
    char why[240];
    if (!rt_install_once(why, sizeof why)) { rt_set_fail(ZF_INTERNAL, why); return; }
    if (g_rt_leaked) { rt_set_fail(ZF_INTERNAL, "an earlier session thread is still stuck: restart the game"); return; }
    sn_worker_start();
    ULONGLONG t0 = GetTickCount64();
    for (;;) {
        SnStatus s; sn_status(&g_sn, &s);
        if (s.st == SNST_G_READY) break;
        if (s.st == SNST_FAILED) { rt_set_fail(rt_steam_fail_code(s.fail_kind, 0), s.fail); return; }
        if (rt_leaving()) return;
        if (GetTickCount64() - t0 > 40000) { rt_set_fail(ZF_STEAM_JOIN, "the Steam join did not complete within 40 s"); return; }
        Sleep(20);
    }
    int port = sns_listen(&g_sns);
    if (!port) { rt_set_fail(ZF_INTERNAL, "could not open the local listener of the Steam tunnel"); return; }
    sn_set_listener(&g_sn, 1);
    char key[KEY_MAX + 1], addr[40]; sn_key_copy(&g_sn, key, sizeof key); snprintf(addr, sizeof addr, "127.0.0.1:%d", port);
    logf_("API: Steam tunnel ready (%llu ms): the local listener is 127.0.0.1:%d; the multiplayer join now runs against it", (unsigned long long)(GetTickCount64() - t0), port);
    rt_run_join(addr, key); memset(key, 0, sizeof key);
}

// ------------------------------------------------------------------ monitor (controller thread, every ~100 ms while hosting / joined)
static void rt_monitor(void) {
    int role = g_role; int phase = game_phase(); ULONGLONG now = GetTickCount64();
    int down = 0;
    if (role == ROLE_GUEST) { if (InterlockedCompareExchange(&g_ctl_connected, 1, 1)) g_ctl_down_t0 = 0; else { if (!g_ctl_down_t0) g_ctl_down_t0 = now; down = (int)(now - g_ctl_down_t0); } }
    if (g_steam_sess && InterlockedCompareExchange(&g_sw.ready, 1, 1)) { SnStatus ss; sn_status(&g_sn, &ss); if (ss.st == SNST_FAILED) { rt_set_fail(rt_steam_fail_code(ss.fail_kind, role == ROLE_HOST), ss.fail); return; } }
    int f = monitor_decide(role == ROLE_HOST, phase, (int)(now - g_run_since), (int)InterlockedCompareExchange(&g_ever_joined, 1, 1), down);
    if (f != ZF_NONE) rt_set_fail(f, role == ROLE_HOST ? "the game's co-op phase went back to 0 (ended from the game's own menu)" : (phase == 0 ? "the game left the session (the host's link closed)" : "the host's control link has been down"));
}
static DWORD WINAPI rt_controller(LPVOID unused) {
    (void)unused;
    for (;;) {
        WaitForSingleObject(g_req_ev, 100);
        int kind = REQ_NONE, port = 0, lan = 0; char addr[128], key[KEY_MAX + 1];
        EnterCriticalSection(&g_api_cs); kind = g_req.kind; port = g_req.port; lan = g_req.lan; snprintf(addr, sizeof addr, "%s", g_req.addr); snprintf(key, sizeof key, "%s", g_req.key); g_req.kind = REQ_NONE; LeaveCriticalSection(&g_api_cs);
        if (kind == REQ_HOST) rt_run_host(port, lan, key, 0);
        else if (kind == REQ_HOST_STEAM) rt_run_host(port, 0, key, 1);
        else if (kind == REQ_JOIN) rt_run_join(addr, key);
        rt_steam_poll();
        if (InterlockedExchange(&g_steam_join_pending, 0)) rt_run_join_steam();
        EnterCriticalSection(&g_api_cs); int st = g_sm.st; LeaveCriticalSection(&g_api_cs);
        if (st == AS_LEAVING) rt_teardown();
        else if (st == AS_HOSTING || st == AS_JOINED) rt_monitor();
        memset(key, 0, sizeof key);
    }
}
static void rt_kick(void) {
    if (!InterlockedExchange(&g_ctlr_started, 1)) { HANDLE t = CreateThread(NULL, 0, rt_controller, NULL, 0, NULL); if (t) CloseHandle(t); else logf_("API: could not start the controller thread"); }
    SetEvent(g_req_ev);
}

// ------------------------------------------------------------------ the public API
static int api_gate(void) { if (InterlockedCompareExchange(&g_api_ready, 1, 1)) return ZF_NONE; if (InterlockedCompareExchange(&g_dormant, 1, 1)) return ZF_VERSION; return g_cfg.role_id == ROLE_MENU ? ZF_INTERNAL : ZF_NOT_MENU; }
static int api_refuse(int code, const char *extra) {         // caller holds g_api_cs (or it is not initialised yet)
    if (g_api_cs_ready) { snprintf(g_last_refusal, sizeof g_last_refusal, "%s%s%s", ap_fail_text(code), extra && extra[0] ? " " : "", extra ? extra : ""); g_sm.seq++; }
    logf_("API: refused: %s%s%s", ap_fail_name(code), extra && extra[0] ? ": " : "", extra ? extra : "");
    return code;
}
int zar_host(int game_port, int allow_other_pcs, const char *key) {
    int g = api_gate(); if (g) { if (g_api_cs_ready) { EnterCriticalSection(&g_api_cs); api_refuse(g, ""); LeaveCriticalSection(&g_api_cs); } return g; }
    if (game_port <= 0) game_port = API_DEFAULT_PORT;
    char k[KEY_MAX + 1]; int rc = 0; const char *ex = "";
    if (!api_port_ok(game_port)) { rc = ZF_BAD_PORT; }
    else if (key && key[0]) { if (!api_key_ok(key)) rc = ZF_BAD_KEY; else snprintf(k, sizeof k, "%s", key); }
    else zar_generate_key(k, sizeof k);
    int64_t mode = game_mode(); int ph = game_phase();
    EnterCriticalSection(&g_api_cs);
    if (!rc && !ap_idle(&g_sm)) { rc = ZF_WRONG_STATE; ex = ap_state_name(ap_public(&g_sm)); }
    else if (!rc && !api_screen_ok(mode)) rc = ZF_SCREEN;
    else if (!rc && ph != 0) rc = ZF_GAME_BUSY;
    if (rc) { api_refuse(rc, ex); LeaveCriticalSection(&g_api_cs); return rc; }
    ap_req_host(&g_sm); g_last_refusal[0] = 0; g_fail_detail[0] = 0;
    g_req.kind = REQ_HOST; g_req.port = game_port; g_req.lan = allow_other_pcs ? 1 : 0; g_req.addr[0] = 0; snprintf(g_req.key, sizeof g_req.key, "%s", k);
    g_sess_port = game_port; g_sess_lan = allow_other_pcs ? 1 : 0; snprintf(g_sess_key, sizeof g_sess_key, "%s", k); g_n_cand = 0; g_peer[0] = 0;
    LeaveCriticalSection(&g_api_cs);
    logf_("API: zar_host accepted (port %d, %s)", game_port, allow_other_pcs ? "other PCs allowed" : "this PC only");
    rt_kick(); return 0;
}
// stage 24: a free port on 127.0.0.1 for the front door of a Steam host (no public port: the number never leaves this PC)
static int rt_pick_free_port(void) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP); if (s == INVALID_SOCKET) return 0;
    struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); int port = 0, al = sizeof a;
    if (bind(s, (struct sockaddr *)&a, sizeof a) == 0 && getsockname(s, (struct sockaddr *)&a, &al) == 0) port = ntohs(a.sin_port);
    closesocket(s); return port;
}
int zar_host_steam(void) {
    int g = api_gate(); if (g) { if (g_api_cs_ready) { EnterCriticalSection(&g_api_cs); api_refuse(g, ""); LeaveCriticalSection(&g_api_cs); } return g; }
    char k[KEY_MAX + 1]; int rc = 0; char ex[160]; ex[0] = 0;
    if (!g_sn_cfg) { rc = ZF_STEAM_UNAVAILABLE; snprintf(ex, sizeof ex, "The Steam mode is switched off (steam = 0 in zar.ini)."); }
    else if (!InterlockedCompareExchange(&g_sw.ready, 1, 1)) { rc = ZF_STEAM_UNAVAILABLE; snprintf(ex, sizeof ex, "%s", g_sw.failed ? g_sw.why : "Steam is not ready yet (is Steam running and the game logged in?)."); }
    int port = 0; if (!rc) { port = rt_pick_free_port(); if (!port) { rc = ZF_LISTEN; snprintf(ex, sizeof ex, "no free local port"); } }
    zar_generate_key(k, sizeof k);                                    // the internal session key: it never leaves the Steam tunnel and is never shown
    int64_t mode = game_mode(); int ph = game_phase();
    EnterCriticalSection(&g_api_cs);
    if (!rc && !ap_idle(&g_sm)) { rc = ZF_WRONG_STATE; snprintf(ex, sizeof ex, "%s", ap_state_name(ap_public(&g_sm))); }
    else if (!rc && !api_screen_ok(mode)) rc = ZF_SCREEN;
    else if (!rc && ph != 0) rc = ZF_GAME_BUSY;
    if (rc) { api_refuse(rc, ex); LeaveCriticalSection(&g_api_cs); memset(k, 0, sizeof k); return rc; }
    ap_req_host(&g_sm); g_last_refusal[0] = 0; g_fail_detail[0] = 0;
    g_req.kind = REQ_HOST_STEAM; g_req.port = port; g_req.lan = 0; g_req.addr[0] = 0; snprintf(g_req.key, sizeof g_req.key, "%s", k);
    g_sess_port = port; g_sess_lan = 0; snprintf(g_sess_key, sizeof g_sess_key, "%s", k); g_n_cand = 0; g_peer[0] = 0;
    LeaveCriticalSection(&g_api_cs);
    memset(k, 0, sizeof k); g_steam_sess = 1;
    logf_("API: zar_host_steam accepted (local front door port %d, no public port)", port);
    rt_kick(); return 0;
}
int zar_steam_invite(void) {
    int g = api_gate(); if (g) return g;
    if (g_steam_sess != 1 || !InterlockedCompareExchange(&g_sw.ready, 1, 1)) return ZF_WRONG_STATE;
    sn_host_invite(&g_sn); logf_("API: Steam invite dialog requested (panel button)"); return 0;
}
int zar_join(const char *host_address, const char *key) {
    int g = api_gate(); if (g) { if (g_api_cs_ready) { EnterCriticalSection(&g_api_cs); api_refuse(g, ""); LeaveCriticalSection(&g_api_cs); } return g; }
    char h[128], w[100]; int port, rc = 0; const char *ex = "";
    if (!api_addr_parse(host_address, h, sizeof h, &port, w, sizeof w)) { rc = ZF_BAD_ADDRESS; ex = w; }
    else if (key && key[0] && !api_key_ok(key)) rc = ZF_BAD_KEY;
    int64_t mode = game_mode(); int ph = game_phase();
    EnterCriticalSection(&g_api_cs);
    if (!rc && !ap_idle(&g_sm)) { rc = ZF_WRONG_STATE; ex = ap_state_name(ap_public(&g_sm)); }
    else if (!rc && !api_screen_ok(mode)) rc = ZF_SCREEN;
    else if (!rc && ph != 0) rc = ZF_GAME_BUSY;
    if (rc) { api_refuse(rc, ex); LeaveCriticalSection(&g_api_cs); return rc; }
    ap_req_join(&g_sm); g_last_refusal[0] = 0; g_fail_detail[0] = 0;
    g_req.kind = REQ_JOIN; g_req.port = port; g_req.lan = 0; snprintf(g_req.addr, sizeof g_req.addr, "%s", host_address); snprintf(g_req.key, sizeof g_req.key, "%s", key ? key : "");
    snprintf(g_peer, sizeof g_peer, "%s", host_address); g_sess_port = port; g_sess_lan = 0; snprintf(g_sess_key, sizeof g_sess_key, "%s", key ? key : ""); g_n_cand = 0;
    LeaveCriticalSection(&g_api_cs);
    logf_("API: zar_join accepted (port %d)", port);
    rt_kick(); return 0;
}
int zar_leave(void) {
    int g = api_gate(); if (g) { if (g_api_cs_ready) { EnterCriticalSection(&g_api_cs); api_refuse(g, ""); LeaveCriticalSection(&g_api_cs); } return g; }
    EnterCriticalSection(&g_api_cs);
    int rc = ap_req_leave(&g_sm); if (rc) { api_refuse(rc, ap_state_name(ap_public(&g_sm))); LeaveCriticalSection(&g_api_cs); return rc; }
    g_last_refusal[0] = 0; LeaveCriticalSection(&g_api_cs);
    logf_("API: zar_leave accepted"); rt_kick(); return 0;
}
int zar_cancel(void) {
    int g = api_gate(); if (g) { if (g_api_cs_ready) { EnterCriticalSection(&g_api_cs); api_refuse(g, ""); LeaveCriticalSection(&g_api_cs); } return g; }
    EnterCriticalSection(&g_api_cs);
    int rc = ap_req_cancel(&g_sm); if (rc) { api_refuse(rc, ap_state_name(ap_public(&g_sm))); LeaveCriticalSection(&g_api_cs); return rc; }
    g_last_refusal[0] = 0; LeaveCriticalSection(&g_api_cs);
    logf_("API: zar_cancel accepted"); rt_kick(); return 0;
}
int zar_host_key(char *out, int cap) { if (!out || cap < 1) return 0; out[0] = 0; if (!g_api_cs_ready) return 0; EnterCriticalSection(&g_api_cs); snprintf(out, (size_t)cap, "%s", g_sess_key); int n = (int)strlen(out); LeaveCriticalSection(&g_api_cs); return n; }
int zar_saved_key(char *out, int cap) { if (!out || cap < 1) return 0; out[0] = 0; if (!g_api_cs_ready) return 0; EnterCriticalSection(&g_api_cs); snprintf(out, (size_t)cap, "%s", g_saved_key); int n = (int)strlen(out); LeaveCriticalSection(&g_api_cs); return n; }
void zar_state(ZarSnapshot *o) {
    memset(o, 0, sizeof *o); o->my_index = -1; o->screen_mode = -1; o->game_phase = -1; o->frame_gap_max_ms = -1;
    if (!InterlockedCompareExchange(&g_api_cs_ready, 1, 1)) { snprintf(o->err, sizeof o->err, "%s", ap_fail_text(ZF_NOT_MENU)); return; }
    o->ready = (int)InterlockedCompareExchange(&g_api_ready, 1, 1);
    int64_t mode = o->ready ? game_mode() : -1; int ph = o->ready ? game_phase() : -1;
    EnterCriticalSection(&g_api_cs);
    o->seq = g_sm.seq; o->state = ap_public(&g_sm); o->fail = g_sm.st == AS_FAILED ? g_sm.fail : ZF_NONE;
    if (g_sm.st == AS_FAILED) { snprintf(o->err, sizeof o->err, "%s%s%s", ap_fail_text(g_sm.fail), g_fail_detail[0] ? " (" : "", g_fail_detail[0] ? g_fail_detail : ""); if (g_fail_detail[0]) strncat(o->err, ")", sizeof o->err - strlen(o->err) - 1); }
    else if (!o->ready) snprintf(o->err, sizeof o->err, "%s", ap_fail_text(InterlockedCompareExchange(&g_dormant, 1, 1) ? ZF_VERSION : ZF_NOT_MENU));
    else snprintf(o->err, sizeof o->err, "%s", g_last_refusal);
    o->my_index = g_sm.my_index; o->game_port = g_sess_port; o->lan = g_sess_lan; snprintf(o->peer, sizeof o->peer, "%s", g_peer); o->has_key = g_sess_key[0] != 0;
    o->n_cand = g_sm.st == AS_HOSTING ? g_n_cand : 0; for (int i = 0; i < o->n_cand; i++) snprintf(o->cand[i], sizeof o->cand[i], "%s", g_cand[i]);
    o->saved_has_key = g_saved_key[0] != 0; snprintf(o->saved_last_host, sizeof o->saved_last_host, "%s", g_saved_last_host);
    int idle = ap_idle(&g_sm); LeaveCriticalSection(&g_api_cs);
    o->screen_mode = mode; o->game_phase = ph; o->screen_ok = o->ready && idle && api_screen_ok(mode) && ph == 0;
    o->modified = (int)InterlockedCompareExchange(&g_modified, 1, 1);
    int active = o->state == ZS_HOSTING_WAIT || o->state == ZS_HOSTING || o->state == ZS_JOINED || o->state == ZS_CONNECTING;
    if (active) {
        EnterCriticalSection(&g_title_cs);
        for (int i = 0; i < ZAR_MAX_PLAYERS && i <= NG_MAX; i++) if (g_snap_pr[i]) { o->roster[i].present = 1; o->roster[i].index = i; snprintf(o->roster[i].name, sizeof o->roster[i].name, "%s", g_snap_nm[i]); o->roster[i].latency_ms = -1; o->players++; }
        LeaveCriticalSection(&g_title_cs);
        EnterCriticalSection(&g_ntc_cs); int lat[NG_MAX + 1]; memcpy(lat, g_ntc.lat, sizeof lat); int64_t lt = g_ntc.lat_t; LeaveCriticalSection(&g_ntc_cs);
        int64_t now = (int64_t)GetTickCount64();
        for (int i = 1; i <= NG_MAX; i++) if (o->roster[i].present && lt && now - lt < NTC_LAT_FRESH_MS) o->roster[i].latency_ms = lat[i];
        if (o->my_index >= 0 && o->my_index < ZAR_MAX_PLAYERS) o->roster[o->my_index].is_me = 1;
    }
    { int f = (int)(g_mt_gap_max_us / 1000); o->frame_gap_max_ms = InterlockedCompareExchange(&g_mt_frames, 0, 0) > 1 ? f : -1; }
    // stage 24: the Steam part of the snapshot
    o->steam_avail = InterlockedCompareExchange(&g_sw.ready, 1, 1) ? 1 : 0;
    if (!o->steam_avail) snprintf(o->steam_why, sizeof o->steam_why, "%s", !g_sn_cfg ? "The Steam mode is switched off (steam = 0 in zar.ini)." : g_sw.failed ? g_sw.why : "Steam is not ready yet.");
    if (o->steam_avail) {
        SnStatus ss; sn_status(&g_sn, &ss); o->steam_overlay = ss.overlay_ok; o->steam_members = ss.members; o->steam_streams = ss.streams;
        o->steam_mode = (o->state == ZS_IDLE || o->state == ZS_FAILED) ? 0 : (int)g_steam_sess;
        const char *t = "";
        switch (ss.st) {
        case SNST_H_REQ: case SNST_H_CREATING: t = "creating the Steam lobby"; break;
        case SNST_H_OPEN: t = "lobby open"; break;
        case SNST_H_CLOSING: t = "closing the lobby"; break;
        case SNST_G_WAITGO: t = "invite accepted"; break;
        case SNST_G_JOIN_REQ: case SNST_G_JOINING: t = "joining the Steam lobby"; break;
        case SNST_G_AFTERGO: t = "contacting the host through Steam"; break;
        case SNST_G_HELLO: t = "contacting the host through Steam"; break;
        case SNST_G_READY: t = "connected to the host through Steam"; break;
        case SNST_FAILED: t = ss.fail; break;
        default: break;
        }
        if (o->steam_mode) snprintf(o->steam_status, sizeof o->steam_status, "%s", t);
    }
    if (o->steam_mode == 2) snprintf(o->peer, sizeof o->peer, "Steam");
}

#ifdef ZAR_DEV
// ------------------------------------------------------------------ debug-only test control (ZAR_TEST_CONTROL=1): a named pipe \\.\pipe\zar-multiplayer-test-<pid>, this user only, no remote clients
static int tc_state_text(char *b, size_t n) {
    ZarSnapshot s; zar_state(&s); int k = 0;
    k += snprintf(b + k, n - k, "state=%s fail=%s players=%d my_index=%d ready=%d screen_ok=%d mode=%lld phase=%d port=%d lan=%d has_key=%d modified=%d frames_gap_max_ms=%d seq=%u\n",
                  ap_state_name(s.state), ap_fail_name(s.fail), s.players, s.my_index, s.ready, s.screen_ok, (long long)s.screen_mode, s.game_phase, s.game_port, s.lan, s.has_key, s.modified, s.frame_gap_max_ms, (unsigned)s.seq);
    if (s.err[0]) k += snprintf(b + k, n - k, "err=%s\n", s.err);
    if (s.peer[0] && (s.state == ZS_CONNECTING || s.state == ZS_JOINED)) k += snprintf(b + k, n - k, "peer=%s\n", s.peer);
    for (int i = 0; i < ZAR_MAX_PLAYERS; i++) if (s.roster[i].present) k += snprintf(b + k, n - k, "roster %d \"%s\" ms=%d%s\n", i, s.roster[i].name, s.roster[i].latency_ms, s.roster[i].is_me ? " (me)" : "");
    for (int i = 0; i < s.n_cand; i++) k += snprintf(b + k, n - k, "candidate %s\n", s.cand[i]);
    k += snprintf(b + k, n - k, "role=%s saved_last_host=%s saved_key=%s\n", g_role == ROLE_HOST ? "host" : g_role == ROLE_GUEST ? "guest" : g_role == ROLE_MENU ? "menu" : "other", s.saved_last_host[0] ? s.saved_last_host : "-", s.saved_has_key ? "set" : "none");
    return k;
}
static void tc_handle(const char *line, char *out, size_t n) {
    TcCmd c; char why[100]; out[0] = 0;
    if (!tc_parse(line, &c, why, sizeof why)) { snprintf(out, n, "error: %s\n", why); return; }
    int k = 0;
    switch (c.cmd) {
    case TC_HOST: { int rc = zar_host(c.port ? c.port : API_DEFAULT_PORT, c.lan, c.key); k += snprintf(out + k, n - k, "rc=%s\n", ap_fail_name(rc)); break; }
    case TC_JOIN: { int rc = zar_join(c.addr, c.key); k += snprintf(out + k, n - k, "rc=%s\n", ap_fail_name(rc)); break; }
    case TC_LEAVE: { int rc = zar_leave(); k += snprintf(out + k, n - k, "rc=%s\n", ap_fail_name(rc)); break; }
    case TC_CANCEL: { int rc = zar_cancel(); k += snprintf(out + k, n - k, "rc=%s\n", ap_fail_name(rc)); break; }
    case TC_HOST_STEAM: { int rc = zar_host_steam(); k += snprintf(out + k, n - k, "rc=%s\n", ap_fail_name(rc)); break; }
    case TC_STEAM_INVITE: { int rc = zar_steam_invite(); k += snprintf(out + k, n - k, "rc=%s\n", ap_fail_name(rc)); break; }
    case TC_STEAM_STATE: { ZarSnapshot s; zar_state(&s); SnStatus ss; memset(&ss, 0, sizeof ss); if (s.steam_avail) sn_status(&g_sn, &ss);
        k += snprintf(out + k, n - k, "steam avail=%d why=%s mode=%d overlay=%d members=%d streams=%d core_mode=%d core_st=%d peers=%d fail=%s status=%s\n", s.steam_avail, s.steam_why[0] ? s.steam_why : "-", s.steam_mode, s.steam_overlay, s.steam_members, s.steam_streams, ss.mode, ss.st, ss.ready_peers, ss.fail[0] ? ss.fail : "-", s.steam_status[0] ? s.steam_status : "-");
        k += snprintf(out + k, n - k, "steam core: tx %llu msgs %llu B, rx %llu msgs %llu B, bad frames %u, consumed callbacks %llu, passed %llu, injected %llu, listener port %d, front port %d\n", (unsigned long long)ss.tx_msgs, (unsigned long long)ss.tx_bytes, (unsigned long long)ss.rx_msgs, (unsigned long long)ss.rx_bytes, (unsigned)ss.bad_frames,
            (unsigned long long)g_sn.n_cb_consumed, (unsigned long long)g_sn.n_cb_passed, (unsigned long long)g_sn.n_cb_injected, g_sns.lport, g_sns.front_port); break; }
    case TC_STALL: { if (c.reset) { zar_stall_reset(); k += snprintf(out + k, n - k, "stall reset\n"); } else { int f, g, a; zar_stall_stats(&f, &g, &a); k += snprintf(out + k, n - k, "stall frames=%d gap_max_ms=%d action_max_ms=%d\n", f, g, a); } break; }
    case TC_PING: k += snprintf(out + k, n - k, "pong pid=%lu\n", GetCurrentProcessId()); break;
    case TC_OVL: k += ovl_tc(c.addr, out + k, n - k); break;
    default: break;
    }
    tc_state_text(out + k, n - k);
}
static DWORD WINAPI tc_thread(LPVOID unused) {
    (void)unused; char name[80]; snprintf(name, sizeof name, "\\\\.\\pipe\\zar-multiplayer-test-%lu", GetCurrentProcessId());
    SECURITY_ATTRIBUTES sa; memset(&sa, 0, sizeof sa); sa.nLength = sizeof sa; PSECURITY_DESCRIPTOR sd = NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA("D:P(A;;GA;;;OW)(A;;GA;;;SY)", SDDL_REVISION_1, &sd, NULL)) { logf_("TESTCTL: could not build the pipe's access list: the test pipe is NOT created"); return 1; }
    sa.lpSecurityDescriptor = sd;
    logf_("TESTCTL: debug test-control pipe %s (ZAR_TEST_CONTROL=1; this user only, local clients only)", name);
    HANDLE h = CreateNamedPipeA(name, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 16384, 16384, 0, &sa);
    if (h == INVALID_HANDLE_VALUE) { logf_("TESTCTL: CreateNamedPipe failed (%lu): no test pipe", (unsigned long)GetLastError()); return 1; }
    for (;;) {
        if (ConnectNamedPipe(h, NULL) || GetLastError() == ERROR_PIPE_CONNECTED) {
            char line[400]; DWORD got = 0; size_t len = 0; int done = 0;
            while (!done && len < sizeof line - 1) { char ch; if (!ReadFile(h, &ch, 1, &got, NULL) || got == 0) break; if (ch == '\n') done = 1; else line[len++] = ch; }
            line[len] = 0;
            if (len) { static char out[8192]; tc_handle(line, out, sizeof out); size_t ol = strlen(out); DWORD wr; WriteFile(h, out, (DWORD)ol, &wr, NULL); WriteFile(h, "END\n", 4, &wr, NULL); FlushFileBuffers(h); }
        }
        DisconnectNamedPipe(h);
    }
}
#endif

// ------------------------------------------------------------------ role menu start-up (init thread): verify, install the main-thread hook only, say what is installed
static void rt_menu_init(void) {
    g_base = (unsigned char *)GetModuleHandleW(NULL);
    g_req_ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    InitializeCriticalSection(&g_api_cs); ap_init(&g_sm); InterlockedExchange(&g_api_cs_ready, 1);
    snprintf(g_saved_key, sizeof g_saved_key, "%s", g_cfg.key); snprintf(g_saved_last_host, sizeof g_saved_last_host, "%s", g_cfg.last_host);
#ifdef ZAR_DEV
    char e[8]; int tc = env_get("ZAR_TEST_CONTROL", e, sizeof e) && e[0] == '1';
#endif
    g_rt_sig_cmd = scan_signature("lockstep_remote_cmd", CMD_SIG, CMD_RVA);
    g_rt_sig_stamp = scan_signature("lockstep_stamp", STAMP_SIG, STAMP_RVA);
#ifdef ZAR_DEV
    if (env_get("ZAR_FORCE_VERSION_FAIL", e, sizeof e) && e[0] == '1') { logf_("DEBUG: ZAR_FORCE_VERSION_FAIL=1 (development switch): pretending the code verification failed"); g_rt_sig_cmd = 0; }
#endif
    char why[400]; int ok = g_rt_sig_cmd && g_rt_sig_stamp;
    if (ok && !api_verify(why, sizeof why)) { logf_("VERSION: %s", why); ok = 0; }
    if (ok && !msg_setup(why, sizeof why)) { logf_("VERSION: %s", why); ok = 0; }
    if (!ok) {
        InterlockedExchange(&g_dormant, 1);
        logf_("VERSION: the game's code differs from the build this mod was written for: the mod is INACTIVE (role menu: every API call is refused with 'version differs'; no hook is installed, no socket is opened). An updated mod is needed.");
        HANDLE nt = CreateThread(NULL, 0, notice_thread, NULL, 0, NULL); if (nt) CloseHandle(nt);
    } else {
        MH_STATUS ms = MH_Initialize(); logf_("MH_Initialize=%s", MH_StatusToString(ms));
        if (ms == MH_OK && msg_layer_only()) {
            g_mt_hook = mt_pump; g_msg_tid = 0; InterlockedExchange(&g_api_ready, 1);
            char slx[640]; if (g_sl_state == 1) snprintf(slx, sizeof slx, "; PLUS, in the exe's import table only (data, no code patched), %d Steam import wrappers (all slots verified before patching; steamlog = %d%s, steam = %d): they pass every call through unchanged; the log (steamlog) only reads; the Steam mode (steam) takes only the mod's OWN lobby / tunnel callbacks out of the game's callback queue, and only while a Steam session of this mod exists", SO_NS, g_cfg.steamlog ? 1 : 0, g_cfg.steamlog ? " (zar-steam-observe-<pid>.log)" : "", g_cfg.steam ? 1 : 0);
            else if (g_sl_state == 2) snprintf(slx, sizeof slx, "; the Steam wrappers (steamlog / steam) were REFUSED, so none is installed: no Steam log and no Steam mode (%.200s)", g_sl_why);
            else snprintf(slx, sizeof slx, "; no Steam wrappers (steamlog = 0, steam = 0)");
            ovl_setup();      // stage 19: the in-game panel (event hook now, Present patch once the swap chain exists); logs its own line, switched off by overlay = 0
            logf_("MENU idle: role = menu, game code verified (4 routine windows of the host / join / leave code + lockstep signatures + free_all / coop_say / tr_format windows). INSTALLED: exactly one code hook, the game's per-frame free_all at rva 0x%x (acts only for the frame function's call at rva 0x%x, once per frame, on the main thread)%s. "
                  "NOT installed: no Winsock hook, no lockstep / pool / bar / cursor / status-line hook, no leaderboard guard, no command-line argument. No listener, no socket, no network thread, no control channel exists. The game behaves as unmodified until the in-game menu calls zar_host / zar_host_steam / zar_join (or a Steam invite for a mod lobby is accepted); the Steam wrappers, when installed, pass everything through).", MSG_RVA_LAYER, MSG_RVA_SITE, slx);
        } else { InterlockedExchange(&g_dormant, 1); logf_("MENU: could not install the main-thread hook: the API is refused"); }
    }
#ifdef ZAR_DEV
    if (tc) { HANDLE t = CreateThread(NULL, 0, tc_thread, NULL, 0, NULL); if (t) CloseHandle(t); }
#endif
}
#endif
