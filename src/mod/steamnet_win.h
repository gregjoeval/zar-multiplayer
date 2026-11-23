// steamnet_win.h (stage 24, mod 21.0) - the Windows / Steam glue of the Steam mode: finds the Steam functions the game does not import, in the steam_api64.dll that is already loaded (GetProcAddress;
// the versioned interface accessors are found by SCANNING the dll's export table), verifies everything before the first use, and turns them into the SnSteam table of steamnet.h.
// Everything here runs on the game's main thread (the per-frame hook, or the manual-dispatch wrappers in steamobs_win.h) except the socket worker. If anything is missing or wrong, ONLY the Steam mode is
// switched off (g_sw.why says why, the panel shows it); direct mode, the observer and the game are not touched.
// The mod's own Steam calls go straight to the dll's exports (never through the exe's import slots), so the observer's wrappers never see them; the observer logs what Steam delivers.
#ifndef STEAMNET_WIN_H
#define STEAMNET_WIN_H
#include "steamnet.h"
#include <mmsystem.h>
#ifdef ZAR_DEV
#include "steamnet_fake.h"           // DEVELOPMENT / TEST ONLY switch (ZAR_STEAM_FAKE): a fake Steam hub for live tests with several windows on one PC
#endif

typedef struct SwFns {
    uint64_t (*CreateLobby)(void *, int, int); uint64_t (*JoinLobby)(void *, uint64_t); void (*LeaveLobby)(void *, uint64_t);
    uint8_t (*SetLobbyData)(void *, uint64_t, const char *, const char *); const char *(*GetLobbyData)(void *, uint64_t, const char *); uint8_t (*RequestLobbyData)(void *, uint64_t);
    uint8_t (*SetLobbyJoinable)(void *, uint64_t, uint8_t); int (*GetNumLobbyMembers)(void *, uint64_t); uint64_t (*GetLobbyMemberByIndex)(void *, uint64_t, int); uint64_t (*GetLobbyOwner)(void *, uint64_t);
    void (*InviteDialog)(void *, uint64_t); uint8_t (*IsOverlayEnabled)(void *); uint64_t (*GetSteamID)(void *);
    int (*SendMessageToUser)(void *, const void *, const void *, uint32_t, int, int); int (*ReceiveMessagesOnChannel)(void *, int, void **, int);
    uint8_t (*AcceptSession)(void *, const void *); uint8_t (*CloseSession)(void *, const void *);
    void (*IdClear)(void *); void (*IdSetSteamID64)(void *, uint64_t); uint64_t (*IdGetSteamID64)(const void *); void (*MsgRelease)(void *);
    int32_t (*GetHSteamPipe)(void);
} SwFns;
typedef struct SwCtx {
    volatile LONG ready, failed;            // ready: verified and usable; failed: gave up (why says why)
    char why[200]; char ver[160];
    SwFns f; void *mm, *friends, *user, *msgs, *utils; uint64_t self; int32_t pipe;
    int mm_game_checked; ULONGLONG t_first, t_try; int game_taken;
} SwCtx;
static SwCtx g_sw;
static CRITICAL_SECTION g_sn_cs; static volatile LONG g_sn_cs_ready;
static int g_sn_cfg;                       // zar.ini steam = 1 (default) / ZAR_STEAM
static int g_sn_lobby_type = 1;            // steam_lobby = friends (1, default) | invite (0)
static SnsCtx g_sns;                       // the tunnel's sockets (steamnet_sock.h; included by zarhook.c after the o_* originals are declared)

// ---- export scan: "SteamAPI_SteamMatchmaking_v" -> the accessor with the preferred version, else the highest ----
static void *sw_accessor(HMODULE dll, const char *prefix, int prefer, int *ver_out) {
    unsigned char *b = (unsigned char *)dll; IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)b; if (dos->e_magic != IMAGE_DOS_SIGNATURE) return NULL;
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(b + dos->e_lfanew); if (nt->Signature != IMAGE_NT_SIGNATURE) return NULL;
    IMAGE_DATA_DIRECTORY *d = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT]; if (!d->VirtualAddress || !d->Size) return NULL;
    IMAGE_EXPORT_DIRECTORY *ed = (IMAGE_EXPORT_DIRECTORY *)(b + d->VirtualAddress);
    DWORD *names = (DWORD *)(b + ed->AddressOfNames), *funcs = (DWORD *)(b + ed->AddressOfFunctions); WORD *ords = (WORD *)(b + ed->AddressOfNameOrdinals);
    size_t pl = strlen(prefix); int best = -1; void *bestf = NULL;
    for (DWORD i = 0; i < ed->NumberOfNames; i++) {
        const char *nm = (const char *)(b + names[i]); if (strncmp(nm, prefix, pl)) continue;
        const char *r = nm + pl; if (!*r) continue; int ok = 1; for (const char *q = r; *q; q++) if (*q < '0' || *q > '9') ok = 0; if (!ok || strlen(r) > 4) continue;
        int v = atoi(r); WORD o = ords[i]; if (o >= ed->NumberOfFunctions) continue; void *f = (void *)(b + funcs[o]);
        if (v == prefer) { *ver_out = v; return f; }
        if (v > best) { best = v; bestf = f; }
    }
    *ver_out = best; return bestf;
}
#define SW_NEED(field, name) do { void *p_ = (void *)GetProcAddress(dll, name); if (!p_) { snprintf(why, wn, "steam_api64.dll does not export %s", name); return 0; } *(void **)&g_sw.f.field = p_; } while (0)
static int sw_resolve(char *why, size_t wn) {
    HMODULE dll = GetModuleHandleW(L"steam_api64.dll"); if (!dll) { snprintf(why, wn, "steam_api64.dll is not loaded in this process"); return 0; }
    SW_NEED(CreateLobby, "SteamAPI_ISteamMatchmaking_CreateLobby"); SW_NEED(JoinLobby, "SteamAPI_ISteamMatchmaking_JoinLobby"); SW_NEED(LeaveLobby, "SteamAPI_ISteamMatchmaking_LeaveLobby");
    SW_NEED(SetLobbyData, "SteamAPI_ISteamMatchmaking_SetLobbyData"); SW_NEED(GetLobbyData, "SteamAPI_ISteamMatchmaking_GetLobbyData"); SW_NEED(RequestLobbyData, "SteamAPI_ISteamMatchmaking_RequestLobbyData");
    SW_NEED(SetLobbyJoinable, "SteamAPI_ISteamMatchmaking_SetLobbyJoinable"); SW_NEED(GetNumLobbyMembers, "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers"); SW_NEED(GetLobbyMemberByIndex, "SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex");
    SW_NEED(GetLobbyOwner, "SteamAPI_ISteamMatchmaking_GetLobbyOwner"); SW_NEED(InviteDialog, "SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialog"); SW_NEED(IsOverlayEnabled, "SteamAPI_ISteamUtils_IsOverlayEnabled");
    SW_NEED(GetSteamID, "SteamAPI_ISteamUser_GetSteamID"); SW_NEED(SendMessageToUser, "SteamAPI_ISteamNetworkingMessages_SendMessageToUser"); SW_NEED(ReceiveMessagesOnChannel, "SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel");
    SW_NEED(AcceptSession, "SteamAPI_ISteamNetworkingMessages_AcceptSessionWithUser"); SW_NEED(CloseSession, "SteamAPI_ISteamNetworkingMessages_CloseSessionWithUser");
    SW_NEED(IdClear, "SteamAPI_SteamNetworkingIdentity_Clear"); SW_NEED(IdSetSteamID64, "SteamAPI_SteamNetworkingIdentity_SetSteamID64"); SW_NEED(IdGetSteamID64, "SteamAPI_SteamNetworkingIdentity_GetSteamID64");
    SW_NEED(MsgRelease, "SteamAPI_SteamNetworkingMessage_t_Release"); SW_NEED(GetHSteamPipe, "SteamAPI_GetHSteamPipe");
    if (!GetProcAddress(dll, "SteamAPI_ManualDispatch_GetAPICallResult")) { snprintf(why, wn, "steam_api64.dll does not export SteamAPI_ManualDispatch_GetAPICallResult"); return 0; }
    int vm = 0, vf = 0, vu = 0, vg = 0, vt = 0;
    void *am = sw_accessor(dll, "SteamAPI_SteamMatchmaking_v", 9, &vm), *af = sw_accessor(dll, "SteamAPI_SteamFriends_v", 18, &vf), *au = sw_accessor(dll, "SteamAPI_SteamUser_v", 23, &vu),
         *ag = sw_accessor(dll, "SteamAPI_SteamNetworkingMessages_SteamAPI_v", 2, &vg), *at = sw_accessor(dll, "SteamAPI_SteamUtils_v", 11, &vt);
    if (!am || !af || !au || !ag || !at) { snprintf(why, wn, "steam_api64.dll has no accessor for %s", !am ? "SteamMatchmaking" : !af ? "SteamFriends" : !au ? "SteamUser" : !ag ? "SteamNetworkingMessages" : "SteamUtils"); return 0; }
    g_sw.mm = ((void *(*)(void))am)(); g_sw.friends = ((void *(*)(void))af)(); g_sw.user = ((void *(*)(void))au)(); g_sw.msgs = ((void *(*)(void))ag)(); g_sw.utils = ((void *(*)(void))at)();
    snprintf(g_sw.ver, sizeof g_sw.ver, "matchmaking v%03d, friends v%03d, user v%03d, messages v%03d, utils v%03d (the game itself asks for 009 / 018 / 023 / 002; a different number here is only logged)", vm, vf, vu, vg, vt);
    if (!g_sw.mm || !g_sw.friends || !g_sw.user || !g_sw.msgs || !g_sw.utils) { snprintf(why, wn, "a Steam interface is not available yet (%s)", !g_sw.mm ? "matchmaking" : !g_sw.friends ? "friends" : !g_sw.user ? "user" : !g_sw.msgs ? "networking messages" : "utils"); return 0; }
    return 1;
}
// ---- the SnSteam table ----
static void sw_ident(uint8_t *id, uint64_t peer) { g_sw.f.IdClear(id); g_sw.f.IdSetSteamID64(id, peer); }
static uint64_t sw_self(void *ud) { (void)ud; return g_sw.self; }
static uint64_t sw_create(void *ud, int type, int max) { (void)ud; return g_sw.f.CreateLobby(g_sw.mm, type, max); }
static uint64_t sw_join(void *ud, uint64_t l) { (void)ud; return g_sw.f.JoinLobby(g_sw.mm, l); }
static void sw_leave(void *ud, uint64_t l) { (void)ud; g_sw.f.LeaveLobby(g_sw.mm, l); }
static int sw_set_data(void *ud, uint64_t l, const char *k, const char *v) { (void)ud; return g_sw.f.SetLobbyData(g_sw.mm, l, k, v) ? 1 : 0; }
static int sw_get_data(void *ud, uint64_t l, const char *k, char *out, int cap) {
    (void)ud; if (cap < 2) return 0; out[0] = 0; const char *v = g_sw.f.GetLobbyData(g_sw.mm, l, k); if (!v) return 0;
    char t[32]; size_t n = so_peek(t, v, sizeof t - 1); t[n] = 0; size_t k2 = strlen(t); if ((int)k2 >= cap) k2 = (size_t)cap - 1; memcpy(out, t, k2); out[k2] = 0; return (int)k2;
}
static int sw_request_data(void *ud, uint64_t l) { (void)ud; return g_sw.f.RequestLobbyData(g_sw.mm, l) ? 1 : 0; }
static int sw_joinable(void *ud, uint64_t l, int on) { (void)ud; return g_sw.f.SetLobbyJoinable(g_sw.mm, l, (uint8_t)on) ? 1 : 0; }
static int sw_nmem(void *ud, uint64_t l) { (void)ud; return g_sw.f.GetNumLobbyMembers(g_sw.mm, l); }
static uint64_t sw_member(void *ud, uint64_t l, int i) { (void)ud; return g_sw.f.GetLobbyMemberByIndex(g_sw.mm, l, i); }
static uint64_t sw_owner(void *ud, uint64_t l) { (void)ud; return g_sw.f.GetLobbyOwner(g_sw.mm, l); }
static int sw_overlay(void *ud) { (void)ud; return g_sw.f.IsOverlayEnabled(g_sw.utils) ? 1 : 0; }
static void sw_invite(void *ud, uint64_t l) { (void)ud; g_sw.f.InviteDialog(g_sw.friends, l); }
static int sw_send(void *ud, uint64_t peer, const void *d, uint32_t n, int flags, int ch) { (void)ud; uint8_t id[136]; sw_ident(id, peer); return g_sw.f.SendMessageToUser(g_sw.msgs, id, d, n, flags, ch); }
static int sw_poll(void *ud, int ch, SnRxFn fn, void *ctx, int max) {
    (void)ud; int total = 0;
    while (total < max) {
        void *m[16]; int want = max - total > 16 ? 16 : max - total; int n = g_sw.f.ReceiveMessagesOnChannel(g_sw.msgs, ch, m, want); if (n <= 0 || n > want) break;
        for (int i = 0; i < n; i++) {
            uint8_t hd[24]; size_t got = so_peek(hd, m[i], sizeof hd);       // SteamNetworkingMessage_t { void *data @0; int size @8; conn @12; identity @16 ...} (the same offsets the game and the observer use)
            if (got == sizeof hd) { const uint8_t *data = (const uint8_t *)(uintptr_t)sn_rd64(hd); int32_t sz = (int32_t)sn_rd32(hd + 8); uint64_t peer = g_sw.f.IdGetSteamID64((const uint8_t *)m[i] + 16);
                if (data && sz >= 0 && sz <= SN_MAX_FRAME && peer) fn(ctx, peer, data, (uint32_t)sz); }
            g_sw.f.MsgRelease(m[i]);
        }
        total += n; if (n < want) break;
    }
    return total;
}
static int sw_accept(void *ud, uint64_t peer) { (void)ud; uint8_t id[136]; sw_ident(id, peer); return g_sw.f.AcceptSession(g_sw.msgs, id) ? 1 : 0; }
static int sw_close(void *ud, uint64_t peer) { (void)ud; uint8_t id[136]; sw_ident(id, peer); return g_sw.f.CloseSession(g_sw.msgs, id) ? 1 : 0; }
static int sw_api_result(void *ud, uint64_t call, void *buf, int cap, int expected) {
    (void)ud; uint8_t failed = 1; int32_t pipe = g_sn.pipe ? g_sn.pipe : g_sw.pipe; if (!g_so_orig[SOS_APIRES]) return 0;
    uint8_t r = ((uint8_t (*)(int32_t, uint64_t, void *, int32_t, int32_t, uint8_t *))g_so_orig[SOS_APIRES])(pipe, call, buf, cap, expected, &failed); return r && !failed;
}
static size_t sw_peek(void *ud, void *dst, const void *src, size_t n) { (void)ud; return so_peek(dst, src, n); }
static void sw_log(void *ud, const char *line) { (void)ud; logf_("%s", line); }
static void sw_lock(void *u) { (void)u; EnterCriticalSection(&g_sn_cs); }
static void sw_unlock(void *u) { (void)u; LeaveCriticalSection(&g_sn_cs); }

// the thread that serves the tunnel's sockets (started with a Steam session, joined at its teardown)
static volatile LONG g_sn_worker_stop; static HANDLE g_sn_worker;
static NOINLINE void sn_worker_body(void) { sn_sock_pump(&g_sn, (int64_t)GetTickCount64()); }
static DWORD WINAPI sn_worker(LPVOID unused) {
    (void)unused; timeBeginPeriod(1);          // a 1 ms timer so that Sleep(1) really is about 1 ms (process-wide request, undone below)
    while (!InterlockedCompareExchange(&g_sn_worker_stop, 0, 0)) { __try { sn_worker_body(); } __except (1) { logf_("STEAMNET EXCEPTION in the socket worker: ignored"); Sleep(50); } Sleep(1); }
    timeEndPeriod(1); return 0;
}
static void sn_worker_start(void) { if (g_sn_worker) return; InterlockedExchange(&g_sn_worker_stop, 0); g_sn_worker = CreateThread(NULL, 0, sn_worker, NULL, 0, NULL); }
static void sn_worker_stop(void) { if (!g_sn_worker) return; InterlockedExchange(&g_sn_worker_stop, 1); WaitForSingleObject(g_sn_worker, 3000); CloseHandle(g_sn_worker); g_sn_worker = NULL; }

// ---- verification + enabling (main thread; called every frame until it works or gives up) ----
static int sw_verify(char *why, size_t wn) {
    g_sw.pipe = g_sw.f.GetHSteamPipe(); if (g_sw.pipe == 0) { snprintf(why, wn, "Steam is not initialised yet (no pipe)"); return 0; }
    g_sw.self = g_sw.f.GetSteamID(g_sw.user); if (!so_is_sid(g_sw.self) || ((g_sw.self >> 52) & 0xF) != 1) { snprintf(why, wn, "the user's Steam ID is not a valid individual account ID"); return 0; }
    return 1;
}
static void sn_win_try_setup(void) {
    if (g_sw.ready || g_sw.failed || !g_sn_cfg) return;
    ULONGLONG now = GetTickCount64(); if (!g_sw.t_first) g_sw.t_first = now; if (now - g_sw.t_try < 250) return; g_sw.t_try = now;
    char why[200]; why[0] = 0;
    if (!InterlockedCompareExchange(&g_sn_cs_ready, 1, 1)) { InitializeCriticalSection(&g_sn_cs); InterlockedExchange(&g_sn_cs_ready, 1); }
#ifdef ZAR_DEV
    char fake[64]; if (env_get("ZAR_STEAM_FAKE", fake, sizeof fake) && g_sl_state == 1) {      // development / tests only: the Steam calls go to a fake hub (steamnet_fake.h)
        if (!fk_connect(fake)) { snprintf(g_sw.why, sizeof g_sw.why, "the fake Steam hub (ZAR_STEAM_FAKE) did not answer"); InterlockedExchange(&g_sw.failed, 1); logf_("STEAMNET: Steam mode DISABLED: %s", g_sw.why); return; }
        SnSteam fst = fk_table(); SnSock fsk = sns_table(&g_sns);
        EnterCriticalSection(&g_sn_cs); sn_init(&g_sn, &fst, &fsk, sw_log, NULL, sw_lock, sw_unlock, NULL); g_sn.self = g_fk_self; g_sw.self = g_fk_self; LeaveCriticalSection(&g_sn_cs);
        { char e[8]; if (env_get("ZAR_STEAM_NO_OVERLAY", e, sizeof e) && e[0] == '1') g_sn.dbg_flags |= 1; }
        g_sn.enabled = 1; InterlockedExchange(&g_sw.ready, 1);
        logf_("STEAMNET: Steam mode READY with a FAKE STEAM (development switch ZAR_STEAM_FAKE, node %d): this is a test setup, not Steam", g_fk_node); return;
    }
#endif
    if (g_sl_state != 1) { snprintf(g_sw.why, sizeof g_sw.why, "the Steam import wrappers are not installed (%s)", g_sl_why[0] ? g_sl_why : "not requested"); InterlockedExchange(&g_sw.failed, 1); logf_("STEAMNET: Steam mode DISABLED: %s", g_sw.why); return; }
    int ok = sw_resolve(why, sizeof why) && sw_verify(why, sizeof why);
    if (!ok) {
        int hard = strstr(why, "export") || strstr(why, "accessor") || strstr(why, "not loaded") || now - g_sw.t_first > 60000;
        if (hard) { snprintf(g_sw.why, sizeof g_sw.why, "%s", why); InterlockedExchange(&g_sw.failed, 1); logf_("STEAMNET: Steam mode DISABLED (direct mode is unaffected): %s", why); }
        return;
    }
    SnSteam st; memset(&st, 0, sizeof st); st.ud = NULL; st.self_id = sw_self; st.create_lobby = sw_create; st.join_lobby = sw_join; st.leave_lobby = sw_leave; st.set_lobby_data = sw_set_data; st.get_lobby_data = sw_get_data;
    st.request_lobby_data = sw_request_data; st.set_joinable = sw_joinable; st.num_members = sw_nmem; st.member_by_index = sw_member; st.owner = sw_owner; st.overlay_enabled = sw_overlay; st.invite_dialog = sw_invite;
    st.send = sw_send; st.poll = sw_poll; st.accept = sw_accept; st.close = sw_close; st.api_result = sw_api_result; st.peek = sw_peek;
    SnSock sk = sns_table(&g_sns);
    EnterCriticalSection(&g_sn_cs);
    sn_init(&g_sn, &st, &sk, sw_log, NULL, sw_lock, sw_unlock, NULL); g_sn.self = g_sw.self; g_sn.pipe = g_sw.pipe;
#ifdef ZAR_DEV
    { char e[8]; if (env_get("ZAR_STEAM_NO_OVERLAY", e, sizeof e) && e[0] == '1') g_sn.dbg_flags |= 1; }     // development / tests: the invite dialog call itself is skipped
#endif
    LeaveCriticalSection(&g_sn_cs);
    g_sn.enabled = 1; InterlockedExchange(&g_sw.ready, 1);
    logf_("STEAMNET: Steam mode READY: all Steam functions resolved from steam_api64.dll and verified; interfaces: %s; own Steam account recognised (token only: user#self); lobby type %d, tunnel channel %d, protocol %d%s", g_sw.ver, g_sn_lobby_type, SN_CH, SN_PROTO, DEV_STR(g_sn.dbg_flags & 1, "; TEST FLAG: the invite dialog call is skipped (ZAR_STEAM_NO_OVERLAY=1)"));
}
// the game's own interface pointers (seen by the observer wrappers) must be ours: one log line, once
static void sw_note_game_iface(void *mm) {
    if (!g_sw.ready || g_sw.mm_game_checked || !mm) return; g_sw.mm_game_checked = 1;
    logf_("STEAMNET: interface check: the game's matchmaking interface pointer %s the one this mod uses", mm == g_sw.mm ? "IS" : "is NOT");
}
#endif
