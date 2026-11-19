// steamobs_win.h (stage 13, mod version 12.0) - Windows glue of role = steam-observe: the pass-through wrappers for the game's Steam import slots.
//
// What a wrapper does, always in this order: (1) copies the few bytes it wants to log out of the caller's memory (read only, bounded, through so_peek), (2) calls the ORIGINAL function with
// exactly the arguments it received, (3) logs, (4) returns exactly what the original returned. A wrapper never writes to memory it did not allocate itself, never calls a Steam function
// (everything it logs is decoded from bytes it was handed: the SteamID64 inside a SteamNetworkingIdentity is read from the struct, not via SteamNetworkingIdentity_GetSteamID64), never
// waits for a lock (TryEnterCriticalSection: when another thread is logging, this event is not logged and only counted), keeps the thread's last-error value unchanged, and is safe to
// call before / after Steam is initialised, from any thread and re-entrantly (the original is always called OUTSIDE the lock). The observer can be switched off (g_so_on = 0: the wrappers then only pass through).  NOTE: with this toolchain (llvm-mingw clang) a __try / __except only catches faults raised inside CALLED functions: a faulting load or an inlined memcpy written directly in the try body is
// NOT caught (checked with a test program: the process dies). So no memory the game gave us is ever read with a plain load: every read of the caller's memory goes through so_peek
// (ReadProcessMemory on the own process: it returns an error instead of raising an exception).
//
// so_install verifies the import table before it patches: every slot must be where the investigation found it (RVA), must still hold the real export of steam_api64.dll, and the code of the exe
// must reach it only through the usual "jmp [slot]" thunk (no cached function pointers, no other reference). Anything unexpected: NOTHING is patched and the reason is logged.
#ifndef STEAMOBS_WIN_H
#define STEAMOBS_WIN_H
#include <windows.h>
#include "steamobs.h"
#include "steamnet.h"                // stage 24 (mod 21.0): the Steam MODE shares these wrappers: the manual-dispatch ones consume the mod's own callbacks (one coherent layer with the observer)
static SnCore g_sn;                  // the mod's Steam-mode core (steamnet.h); g_sn.enabled = 0 until steamnet_win.h verified everything: then every wrapper below behaves exactly as in version 20
static void sw_note_game_iface(void *mm);

#include "gameaddr.h"
typedef struct { const char *name; uint32_t rva; } SoExpect;
enum { SOS_INIT, SOS_MD_INIT, SOS_RUNFRAME, SOS_GETNEXT, SOS_FREELAST, SOS_APIRES, SOS_CREATE, SOS_JOIN, SOS_LEAVE, SOS_NUMEM, SOS_MEMIDX, SOS_OWNER, SOS_INVITE, SOS_GETID,
       SOS_SEND, SOS_RECV, SOS_ACCEPT, SOS_CLOSE, SOS_CFG, SO_NS };
// slot RVAs: stage12\analysis\evidence-exe-steam-iat-slots.txt (the game exe's own import table)
static const SoExpect SO_SLOTS[SO_NS] = {
    { "SteamAPI_InitFlat", GA_IMP_SteamAPI_InitFlat }, { "SteamAPI_ManualDispatch_Init", GA_IMP_SteamAPI_ManualDispatch_Init }, { "SteamAPI_ManualDispatch_RunFrame", GA_IMP_SteamAPI_ManualDispatch_RunFrame }, { "SteamAPI_ManualDispatch_GetNextCallback", GA_IMP_SteamAPI_ManualDispatch_GetNextCallback },
    { "SteamAPI_ManualDispatch_FreeLastCallback", GA_IMP_SteamAPI_ManualDispatch_FreeLastCallback }, { "SteamAPI_ManualDispatch_GetAPICallResult", GA_IMP_SteamAPI_ManualDispatch_GetAPICallResult },
    { "SteamAPI_ISteamMatchmaking_CreateLobby", GA_IMP_SteamAPI_ISteamMatchmaking_CreateLobby }, { "SteamAPI_ISteamMatchmaking_JoinLobby", GA_IMP_SteamAPI_ISteamMatchmaking_JoinLobby }, { "SteamAPI_ISteamMatchmaking_LeaveLobby", GA_IMP_SteamAPI_ISteamMatchmaking_LeaveLobby },
    { "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers", GA_IMP_SteamAPI_ISteamMatchmaking_GetNumLobbyMembers }, { "SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex", GA_IMP_SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex }, { "SteamAPI_ISteamMatchmaking_GetLobbyOwner", GA_IMP_SteamAPI_ISteamMatchmaking_GetLobbyOwner },
    { "SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialog", GA_IMP_SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialog }, { "SteamAPI_ISteamUser_GetSteamID", GA_IMP_SteamAPI_ISteamUser_GetSteamID },
    { "SteamAPI_ISteamNetworkingMessages_SendMessageToUser", GA_IMP_SteamAPI_ISteamNetworkingMessages_SendMessageToUser }, { "SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel", GA_IMP_SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel },
    { "SteamAPI_ISteamNetworkingMessages_AcceptSessionWithUser", GA_IMP_SteamAPI_ISteamNetworkingMessages_AcceptSessionWithUser }, { "SteamAPI_ISteamNetworkingMessages_CloseSessionWithUser", GA_IMP_SteamAPI_ISteamNetworkingMessages_CloseSessionWithUser },
    { "SteamAPI_ISteamNetworkingUtils_SetGlobalConfigValueInt32", GA_IMP_SteamAPI_ISteamNetworkingUtils_SetGlobalConfigValueInt32 },
};

// ---- state (one observer per process) ----
static SoCtx g_so; static CRITICAL_SECTION g_so_cs; static volatile LONG g_so_on, g_so_cs_ready; static volatile LONG64 g_so_dropped;
static void *g_so_orig[SO_NS]; static LARGE_INTEGER g_so_qf;

static uint64_t so_now(void) {
    LARGE_INTEGER c; QueryPerformanceCounter(&c); uint64_t q = (uint64_t)c.QuadPart, f = (uint64_t)g_so_qf.QuadPart;
    return f ? (q / f) * 1000000ull + (q % f) * 1000000ull / f : 0;
}
static int so_lock(void) {
    if (!InterlockedCompareExchange(&g_so_on, 1, 1)) return 0;
    if (!TryEnterCriticalSection(&g_so_cs)) { InterlockedIncrement64(&g_so_dropped); return 0; }
    if (!InterlockedCompareExchange(&g_so_on, 1, 1)) { LeaveCriticalSection(&g_so_cs); return 0; }
    return 1;
}
static void so_unlock(void) { LeaveCriticalSection(&g_so_cs); }

// copies up to n bytes from src into dst and returns how many were copied; never faults (ReadProcessMemory on the own process reports unreadable memory as an error); reads page by page when the
// whole range is not readable, so the result is the number of bytes up to the first unreadable page. src NULL / n 0 -> 0. Leaves the thread's last-error value unchanged.
static size_t so_peek(void *dst, const void *src, size_t n) {
    if (!src || !n) return 0;
    DWORD le = GetLastError(); HANDLE me = GetCurrentProcess(); SIZE_T got = 0; size_t done = 0;
    if (ReadProcessMemory(me, src, dst, n, &got) && got == n) done = n;
    else {
        const uint8_t *s = (const uint8_t *)src;
        while (done < n) {
            size_t pg = 4096 - (((uintptr_t)s + done) & 4095); if (pg > n - done) pg = n - done;
            SIZE_T g2 = 0; if (!ReadProcessMemory(me, s + done, (uint8_t *)dst + done, pg, &g2) || g2 != pg) break;
            done += pg;
        }
    }
    SetLastError(le); return done;
}
#define SO_BEGIN  uint64_t _n = so_now(); uint32_t _t = (uint32_t)GetCurrentThreadId(); if (so_lock()) {
#define SO_END    so_tick(&g_so, _n, _t); so_unlock(); }
#define SO_PRE    DWORD _le = 0;          /* set right after the original returned: the original's own last-error value is what the caller sees */
#define SO_POST   SetLastError(_le);
#define SO_ORIG(T, i) ((T)g_so_orig[i])        /* every use is followed by "_le = GetLastError();" */

// ---- the wrappers (prototypes of the flat C API, Win64) ----
static int32_t so_w_InitFlat(void *errmsg) { SO_PRE int32_t r = SO_ORIG(int32_t (*)(void *), SOS_INIT)(errmsg); _le = GetLastError(); SO_BEGIN so_ev_init(&g_so, _n, _t, (int)r); SO_END SO_POST return r; }
static void so_w_MdInit(void) { SO_PRE SO_ORIG(void (*)(void), SOS_MD_INIT)(); _le = GetLastError(); SO_BEGIN so_ev_pump(&g_so, _n, _t, 0, 0); SO_END SO_POST }
static void so_w_RunFrame(int32_t pipe) { SO_PRE SO_ORIG(void (*)(int32_t), SOS_RUNFRAME)(pipe); _le = GetLastError(); SO_BEGIN so_ev_pump(&g_so, _n, _t, 1, 0); SO_END SO_POST }
static void so_w_FreeLast(int32_t pipe) { if (g_sn.enabled && sn_wrap_free(&g_sn)) return; SO_PRE SO_ORIG(void (*)(int32_t), SOS_FREELAST)(pipe); _le = GetLastError(); SO_BEGIN so_ev_pump(&g_so, _n, _t, 3, 0); SO_END SO_POST }
static uint8_t so_getnext_obs(void *ud, int32_t pipe, void *msg) {      // (stage 24: the observer part; called through sn_wrap_next when the Steam mode is on)  CallbackMsg_t { i32 user; i32 callback; u8 *param; i32 cub } (24 bytes) [recalled layout; the game reads the same fields]
    (void)ud; SO_PRE uint8_t r = SO_ORIG(uint8_t (*)(int32_t, void *), SOS_GETNEXT)(pipe, msg); _le = GetLastError();
    uint8_t m[24]; uint8_t pb[SO_CB_COPY]; size_t pn = 0; int32_t id = 0, cub = 0, usr = 0; int have = 0;
    if (r && msg && InterlockedCompareExchange(&g_so_on, 1, 1)) {
        if (so_peek(m, msg, sizeof m) == sizeof m) { usr = (int32_t)so_rd32(m); id = (int32_t)so_rd32(m + 4); cub = (int32_t)so_rd32(m + 16); have = 1;
            const uint8_t *pp = (const uint8_t *)(uintptr_t)so_rd64(m + 8); size_t want = cub > 0 ? (size_t)(cub < SO_CB_COPY ? cub : SO_CB_COPY) : 0; pn = want ? so_peek(pb, pp, want) : 0; }
    }
    (void)usr;
    SO_BEGIN
        so_ev_pump(&g_so, _n, _t, 2, r ? 1 : 0);
        if (have) so_decode_callback(&g_so, _n, _t, id, pb, cub, pn);
    SO_END
    SO_POST return r;
}
static void so_free_raw(void *ud, int32_t pipe) { (void)ud; SO_ORIG(void (*)(int32_t), SOS_FREELAST)(pipe); }
static uint8_t so_w_GetNext(int32_t pipe, void *msg) {
    if (!g_sn.enabled) return so_getnext_obs(NULL, pipe, msg);
    DWORD le; uint8_t r = sn_wrap_next(&g_sn, pipe, msg, so_getnext_obs, so_free_raw, NULL, (int64_t)GetTickCount64()); le = GetLastError(); SetLastError(le); return r;
}
static uint8_t so_w_ApiRes(int32_t pipe, uint64_t call, void *cb, int32_t cub, int32_t expected, uint8_t *failed) {
    SO_PRE uint8_t r = SO_ORIG(uint8_t (*)(int32_t, uint64_t, void *, int32_t, int32_t, uint8_t *), SOS_APIRES)(pipe, call, cb, cub, expected, failed); _le = GetLastError();
    uint8_t buf[64]; size_t bn = 0; uint8_t fl = 0; int flk = 0;
    if (InterlockedCompareExchange(&g_so_on, 1, 1)) { if (r && cb && cub > 0) bn = so_peek(buf, cb, (size_t)(cub < 64 ? cub : 64)); if (failed) flk = so_peek(&fl, failed, 1) == 1; }
    SO_BEGIN so_ev_apicallresult(&g_so, _n, _t, call, expected, cub, r ? 1 : 0, flk, fl, buf, bn); SO_END
    SO_POST return r;
}
static uint64_t so_w_Create(void *mm, int32_t type, int32_t max) { sw_note_game_iface(mm); SO_PRE uint64_t r = SO_ORIG(uint64_t (*)(void *, int32_t, int32_t), SOS_CREATE)(mm, type, max); _le = GetLastError(); SO_BEGIN so_ev_createlobby(&g_so, _n, _t, type, max, r); SO_END SO_POST return r; }
static uint64_t so_w_Join(void *mm, uint64_t lobby) { SO_PRE uint64_t r = SO_ORIG(uint64_t (*)(void *, uint64_t), SOS_JOIN)(mm, lobby); _le = GetLastError(); SO_BEGIN so_ev_joinlobby(&g_so, _n, _t, lobby, r); SO_END SO_POST return r; }
static void so_w_Leave(void *mm, uint64_t lobby) { SO_PRE SO_ORIG(void (*)(void *, uint64_t), SOS_LEAVE)(mm, lobby); _le = GetLastError(); SO_BEGIN so_ev_leavelobby(&g_so, _n, _t, lobby); SO_END SO_POST }
static int32_t so_w_NumMem(void *mm, uint64_t lobby) { sw_note_game_iface(mm); SO_PRE int32_t r = SO_ORIG(int32_t (*)(void *, uint64_t), SOS_NUMEM)(mm, lobby); _le = GetLastError(); SO_BEGIN so_ev_numembers(&g_so, _n, _t, lobby, (int)r); SO_END SO_POST return r; }
static uint64_t so_w_MemIdx(void *mm, uint64_t lobby, int32_t idx) { SO_PRE uint64_t r = SO_ORIG(uint64_t (*)(void *, uint64_t, int32_t), SOS_MEMIDX)(mm, lobby, idx); _le = GetLastError(); SO_BEGIN so_ev_memberbyidx(&g_so, _n, _t, lobby, idx, r); SO_END SO_POST return r; }
static uint64_t so_w_Owner(void *mm, uint64_t lobby) { sw_note_game_iface(mm); SO_PRE uint64_t r = SO_ORIG(uint64_t (*)(void *, uint64_t), SOS_OWNER)(mm, lobby); _le = GetLastError(); SO_BEGIN so_ev_getowner(&g_so, _n, _t, lobby, r); SO_END SO_POST return r; }
static void so_w_Invite(void *friends, uint64_t lobby) { SO_PRE SO_ORIG(void (*)(void *, uint64_t), SOS_INVITE)(friends, lobby); _le = GetLastError(); SO_BEGIN so_ev_invite(&g_so, _n, _t, lobby); SO_END SO_POST }
static uint64_t so_w_GetId(void *user) { SO_PRE uint64_t r = SO_ORIG(uint64_t (*)(void *), SOS_GETID)(user); _le = GetLastError(); SO_BEGIN so_ev_self(&g_so, _n, _t, r); SO_END SO_POST return r; }
static int32_t so_w_Send(void *self, const void *ident, const void *data, uint32_t cub, int32_t flags, int32_t ch) {
    SO_PRE uint8_t id[16], head[SO_HEAD_BYTES]; size_t idn = 0, hn = 0;     // (so_peek leaves the last-error value as it found it)
    if (InterlockedCompareExchange(&g_so_on, 1, 1)) { idn = so_peek(id, ident, sizeof id); hn = so_peek(head, data, cub < sizeof head ? cub : sizeof head); }
    int32_t r = SO_ORIG(int32_t (*)(void *, const void *, const void *, uint32_t, int32_t, int32_t), SOS_SEND)(self, ident, data, cub, flags, ch); _le = GetLastError();
    SO_BEGIN SoIdent in; so_ident(id, idn, &in); so_ev_send(&g_so, _n, _t, &in, idn >= 16, cub, flags, ch, (int)r, head, hn); SO_END
    SO_POST return r;
}
static int32_t so_w_Recv(void *self, int32_t ch, void **out, int32_t max) {
    SO_PRE int32_t r = SO_ORIG(int32_t (*)(void *, int32_t, void **, int32_t), SOS_RECV)(self, ch, out, max); _le = GetLastError();
    if (!InterlockedCompareExchange(&g_so_on, 1, 1)) { SO_POST return r; }
    if (r <= 0 || !out) { SO_BEGIN so_ev_recvcall(&g_so, _n, _t, ch, max, (int)r); SO_END SO_POST return r; }
    int32_t cnt = r < 32 ? r : 32;
    { SO_BEGIN so_ev_recvcall(&g_so, _n, _t, ch, max, (int)r); SO_END }
    for (int32_t i = 0; i < cnt; i++) {
        uint8_t mp[8], ms[SO_MSG_COPY], head[SO_HEAD_BYTES]; size_t mn = 0, hn = 0; int32_t sz = 0;
        if (so_peek(mp, out + i, 8) == 8) { const uint8_t *msg = (const uint8_t *)(uintptr_t)so_rd64(mp); mn = so_peek(ms, msg, sizeof ms);
            if (mn >= 12) { sz = (int32_t)so_rd32(ms + 8); const uint8_t *dp = (const uint8_t *)(uintptr_t)so_rd64(ms); size_t want = sz > 0 ? (size_t)(sz < (int32_t)sizeof head ? sz : (int32_t)sizeof head) : 0; hn = want ? so_peek(head, dp, want) : 0; } }
        SO_BEGIN SoIdent in; SoMsgX mx; so_ident(ms + 16, mn > 16 ? mn - 16 : 0, &in); so_msgx(ms, mn, &mx);
            if (mn >= 12) so_ev_recvmsg(&g_so, _n, _t, ch, max, (int)r, (int)i, &in, mn >= 32, sz, head, hn, &mx);
            else so_emit(&g_so, _n, _t, 0, "RECV ch=%d max=%d n=%d i=%d message struct unreadable", ch, max, (int)r, (int)i); SO_END
    }
    SO_POST return r;
}
static uint8_t so_w_Accept(void *self, const void *ident) {
    SO_PRE uint8_t id[16]; size_t idn = InterlockedCompareExchange(&g_so_on, 1, 1) ? so_peek(id, ident, sizeof id) : 0;
    uint8_t r = SO_ORIG(uint8_t (*)(void *, const void *), SOS_ACCEPT)(self, ident); _le = GetLastError();
    SO_BEGIN SoIdent in; so_ident(id, idn, &in); so_ev_accept(&g_so, _n, _t, &in, idn >= 16, r ? 1 : 0); SO_END SO_POST return r;
}
static uint8_t so_w_Close(void *self, const void *ident) {
    if (g_sn.enabled) { uint8_t gi[16]; if (so_peek(gi, ident, sizeof gi) == sizeof gi) { SoIdent q; so_ident(gi, sizeof gi, &q); if (q.ok && sn_guard_close(&g_sn, q.id)) return 1; } }      // stage 24: the game must never close a session with a tunnel peer
    SO_PRE uint8_t id[16]; size_t idn = InterlockedCompareExchange(&g_so_on, 1, 1) ? so_peek(id, ident, sizeof id) : 0;
    uint8_t r = SO_ORIG(uint8_t (*)(void *, const void *), SOS_CLOSE)(self, ident); _le = GetLastError();
    SO_BEGIN SoIdent in; so_ident(id, idn, &in); so_ev_close(&g_so, _n, _t, &in, idn >= 16, r ? 1 : 0); SO_END SO_POST return r;
}
static uint8_t so_w_Cfg(void *utils, int32_t value, int32_t val) { SO_PRE uint8_t r = SO_ORIG(uint8_t (*)(void *, int32_t, int32_t), SOS_CFG)(utils, value, val); _le = GetLastError(); SO_BEGIN so_ev_config(&g_so, _n, _t, value, val, r ? 1 : 0); SO_END SO_POST return r; }

static void *const SO_WRAP[SO_NS] = { (void *)so_w_InitFlat, (void *)so_w_MdInit, (void *)so_w_RunFrame, (void *)so_w_GetNext, (void *)so_w_FreeLast, (void *)so_w_ApiRes,
    (void *)so_w_Create, (void *)so_w_Join, (void *)so_w_Leave, (void *)so_w_NumMem, (void *)so_w_MemIdx, (void *)so_w_Owner, (void *)so_w_Invite, (void *)so_w_GetId,
    (void *)so_w_Send, (void *)so_w_Recv, (void *)so_w_Accept, (void *)so_w_Close, (void *)so_w_Cfg };

// ---- start / stop ----
static void so_start(SoSink sink, void *ud) {
    QueryPerformanceFrequency(&g_so_qf);
    if (!InterlockedExchange(&g_so_cs_ready, 1)) InitializeCriticalSection(&g_so_cs);
    EnterCriticalSection(&g_so_cs); so_init(&g_so, sink, ud, so_now()); g_so_dropped = 0; LeaveCriticalSection(&g_so_cs);
    InterlockedExchange(&g_so_on, 1);
}
static void so_stop(void) {             // final statistics (never blocks), then the wrappers only pass through
    uint64_t n = so_now(); uint32_t t = (uint32_t)GetCurrentThreadId();
    if (InterlockedCompareExchange(&g_so_on, 1, 1) && TryEnterCriticalSection(&g_so_cs)) { g_so.dropped = (uint64_t)g_so_dropped; so_stats(&g_so, n, t, 1); LeaveCriticalSection(&g_so_cs); }
    InterlockedExchange(&g_so_on, 0);
}

// ---- import table verification + patching (the exe's own import table: data only) ----
typedef FARPROC (*SoRealFn)(void *ud, const char *name);
static void **so_iat_slot(unsigned char *b, const char *dll, const char *func) {
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)b; if (dos->e_magic != IMAGE_DOS_SIGNATURE) return NULL;
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(b + dos->e_lfanew); if (nt->Signature != IMAGE_NT_SIGNATURE) return NULL;
    IMAGE_DATA_DIRECTORY *d = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT]; if (!d->VirtualAddress) return NULL;
    for (IMAGE_IMPORT_DESCRIPTOR *id = (IMAGE_IMPORT_DESCRIPTOR *)(b + d->VirtualAddress); id->Name; id++) {
        if (_stricmp((const char *)(b + id->Name), dll)) continue;
        IMAGE_THUNK_DATA64 *ot = (IMAGE_THUNK_DATA64 *)(b + (id->OriginalFirstThunk ? id->OriginalFirstThunk : id->FirstThunk)), *ft = (IMAGE_THUNK_DATA64 *)(b + id->FirstThunk);
        for (; ot->u1.AddressOfData; ot++, ft++) {
            if (IMAGE_SNAP_BY_ORDINAL64(ot->u1.Ordinal)) continue;
            if (!strcmp((const char *)((IMAGE_IMPORT_BY_NAME *)(b + ot->u1.AddressOfData))->Name, func)) return (void **)&ft->u1.Function;
        }
    }
    return NULL;
}
// counts the references to the 8-byte slots [lo, lo+span) found in the code sections: jmp [rip+rel] thunks (FF 25) and any other rip-relative use of a slot
static void so_scan_refs(unsigned char *b, uint32_t lo, uint32_t span, const uint32_t *rva, int n, int *thunks, int *others) {
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew); IMAGE_SECTION_HEADER *sh = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < n; i++) thunks[i] = others[i] = 0;
    for (int s = 0; s < nt->FileHeader.NumberOfSections; s++) {
        if (!(sh[s].Characteristics & IMAGE_SCN_CNT_CODE) && !(sh[s].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        const uint8_t *p = b + sh[s].VirtualAddress; uint32_t sz = sh[s].Misc.VirtualSize; uint32_t va = sh[s].VirtualAddress;
        for (uint32_t i = 2; i + 4 <= sz; i++) {
            int32_t rel = (int32_t)so_rd32(p + i); int64_t tg = (int64_t)va + (int64_t)i + 4 + rel;
            if (tg < (int64_t)lo || tg >= (int64_t)lo + span || ((tg - lo) & 7)) continue;
            int k = -1; for (int j = 0; j < n; j++) if ((int64_t)rva[j] == tg) { k = j; break; }
            if (k < 0) continue;
            if (p[i - 2] == 0xFF && p[i - 1] == 0x25) thunks[k]++;
            else if ((p[i - 1] & 0xC7) == 5 && (p[i - 2] == 0x8B || p[i - 2] == 0x8D || p[i - 2] == 0xFF || p[i - 2] == 0x89 || p[i - 2] == 0x3B || p[i - 2] == 0x39 || p[i - 2] == 0x85 || p[i - 2] == 0x03)) others[k]++;
        }
    }
}
typedef struct { int ok, patched; char why[300]; } SoInstall;
// Verifies the table and patches all slots, or patches none. base = the exe image, dll = import descriptor name, real(name) = the real export, tab/n = slots expected (name, RVA).
static void so_install(unsigned char *base, const char *dll, SoRealFn real, void *real_ud, const SoExpect *tab, void *const *wrap, void **orig_out, int n, SoInstall *res) {
    memset(res, 0, sizeof *res); void **slot[64]; if (n > 64) { snprintf(res->why, sizeof res->why, "too many slots"); return; }
    uint32_t rv[64], lo = 0xFFFFFFFFu, hi = 0;
    for (int i = 0; i < n; i++) {
        slot[i] = so_iat_slot(base, dll, tab[i].name);
        if (!slot[i]) { snprintf(res->why, sizeof res->why, "import %s not found in the exe's import table", tab[i].name); return; }
        uint32_t r = (uint32_t)((unsigned char *)slot[i] - base); rv[i] = r;
        if (r != tab[i].rva) { snprintf(res->why, sizeof res->why, "import %s is at RVA 0x%x, expected 0x%x (a different exe build?)", tab[i].name, (unsigned)r, (unsigned)tab[i].rva); return; }
        FARPROC f = real ? real(real_ud, tab[i].name) : NULL;
        if (!f) { snprintf(res->why, sizeof res->why, "%s is not exported by the loaded steam_api64.dll", tab[i].name); return; }
        if (*slot[i] != (void *)f) { snprintf(res->why, sizeof res->why, "slot of %s does not hold the real export (not resolved yet, or already patched by something else)", tab[i].name); return; }
        if (r < lo) lo = r; if (r + 8 > hi) hi = r + 8;
    }
    int th[64], ot[64]; so_scan_refs(base, lo, hi - lo, rv, n, th, ot);
    for (int i = 0; i < n; i++) {
        if (th[i] < 1) { snprintf(res->why, sizeof res->why, "no jmp [slot] thunk for %s found in the code", tab[i].name); return; }
        if (ot[i] > 0) { snprintf(res->why, sizeof res->why, "the code references the slot of %s other than through its thunk (%d times): a cached call would bypass the wrapper", tab[i].name, ot[i]); return; }
    }
    int done = 0; void *old[64];
    for (; done < n; done++) {
        DWORD op; if (!VirtualProtect(slot[done], sizeof(void *), PAGE_READWRITE, &op)) break;
        old[done] = *slot[done]; orig_out[done] = old[done]; *slot[done] = (void *)wrap[done]; VirtualProtect(slot[done], sizeof(void *), op, &op);
    }
    if (done < n) {
        for (int i = 0; i < done; i++) { DWORD op; if (VirtualProtect(slot[i], sizeof(void *), PAGE_READWRITE, &op)) { *slot[i] = old[i]; VirtualProtect(slot[i], sizeof(void *), op, &op); } }
        snprintf(res->why, sizeof res->why, "VirtualProtect failed on the slot of %s: nothing patched (rolled back)", tab[done].name); return;
    }
    res->ok = 1; res->patched = n; snprintf(res->why, sizeof res->why, "all %d slots verified (RVA, real export, exactly the jmp thunk) and patched", n);
}
#endif
