// zarhook.dll (stage 4A) - Winsock logger + in-process three-player relay for the zombies-arent-real co-op experiment.
// ZAR_ROLE: unset/passive = log only (every hook calls the original unchanged);
//           host   = relay: owns 127.0.0.1:27016 for guest 2, merges guest 1 + guest 2 into the host game's inbound stream,
//                    rewrites the host->guest 1 stream, mirrors to guest 2; hooks lockstep_remote_cmd (sort-key patch);
//           guest  = guest 1 AND guest 2 (alias: guest2): whole-frame recv, private-kind / foreign-bit handling,
//                    hooks lockstep_remote_cmd (side + sort-key fix-up) and lockstep_stamp (own sort key).
// With no guest 2 taking part in the running battle the host<->guest 1 byte streams are exactly what the unmodified game produces.
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "MinHook.h"
#include "relay.h"
#include "pool3.h"
#include "bar7.h"

#define DUMP_CAP 256
#define LINK_SEND_RVA 0x44BF0
// from stage1\functions.csv (link_send). "??" = wildcard.
static const char *LINK_SEND_SIG =
    "41 57 41 56 56 57 53 48 81 EC A0 01 00 00 80 3D AC 2F 68 00 02 0F 85 C4 02 00 00 48 8B 31 48 8B";

static HANDLE g_log = INVALID_HANDLE_VALUE;
static CRITICAL_SECTION g_cs;
static volatile LONG g_ready = 0;
static HMODULE g_self;
static volatile LONG g_skip_recv = 0, g_skip_wsarecv = 0;

static void log_raw(const char *s, int n) {
    if (!InterlockedCompareExchange(&g_ready, 1, 1) || g_log == INVALID_HANDLE_VALUE) return;
    DWORD w;
    EnterCriticalSection(&g_cs);
    WriteFile(g_log, s, (DWORD)n, &w, NULL);
    LeaveCriticalSection(&g_cs);
}

static int stamp(char *o, int cap) {
    SYSTEMTIME t; GetLocalTime(&t);
    return snprintf(o, cap, "%04d-%02d-%02d %02d:%02d:%02d.%03d t%lu ", t.wYear, t.wMonth, t.wDay,
                    t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, GetCurrentThreadId());
}

static void vlogf_(const char *fmt, va_list ap) {
    char b[1024];
    int n = stamp(b, sizeof b);
    n += vsnprintf(b + n, sizeof b - n - 2, fmt, ap);
    if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n++] = '\n';
    log_raw(b, n);
}
static void logf_(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vlogf_(fmt, ap); va_end(ap); }
static void relay_log(void *ud, const char *fmt, ...) { (void)ud; va_list ap; va_start(ap, fmt); vlogf_(fmt, ap); va_end(ap); }

// ---- stage 6: full-length dump of Plan / Plan_Edit / Plan_Want / Start / LOADOUT frames (the per-call socket log above stops at 256 bytes) ----
static void plan_dump_cb(void *ud, const char *tag, const uint8_t *f, uint32_t n) {
    (void)ud; static const char hx[] = "0123456789abcdef";
    if (n < 1) return;
    logf_("PLAN3 DUMP [%s] kind=%s(%u) len=%u (frame body, without the 4-byte length prefix)", tag, kind_name(f[0]), f[0], n);
    for (uint32_t off = 0; off < n; off += 200) {
        char b[700]; uint32_t m = n - off < 200 ? n - off : 200; int k = 0;
        for (uint32_t i = 0; i < m; i++) { b[k++] = hx[f[off + i] >> 4]; b[k++] = hx[f[off + i] & 15]; b[k++] = (char)32; }
        b[k] = 0; logf_("PLAN3 DUMP [%s] hex[%u..%u] %s", tag, off, off + m, b);
    }
    PlanFr p; const uint8_t *t = NULL; uint32_t tl = 0;
    if ((f[0] == K_PLAN || f[0] == K_PLAN_EDIT || f[0] == K_PLAN_WANT) && plan_parse(f, n, &p))
        logf_("PLAN3 DUMP [%s] fields: %s=%u %s=%u key(%u)=\"%.*s\" flag=%u textlen=%u", tag, f[0] == K_PLAN ? "rev" : "counter", p.a, f[0] == K_PLAN ? "ack" : "zero", p.b, p.klen, (int)(p.klen < 64 ? p.klen : 64), (const char *)p.key, p.flag, p.tlen);
    if (f[0] == K_P3_LOADOUT && n >= P3_LOADOUT_LEN) { char b[700]; int k = 0; for (int i = 0; i < PL_N; i++) k += snprintf(b + k, sizeof b - k, "%s%d=%lld", i ? "," : "", i, (long long)rd64(f + 3 + 8 * i)); logf_("PLAN3 DUMP [%s] mode=%u levels{%s}", tag, f[1], b); }
    if (frame_text(f, n, &t, &tl)) {
        char b[760]; int k = 0; uint32_t part = 0;
        for (uint32_t i = 0; i <= tl; i++) {
            if (i < tl && t[i] != '\n') { uint8_t c = t[i]; if (c >= 32 && c < 127 && c != '\\') b[k++] = (char)c; else k += snprintf(b + k, sizeof b - k, "\\x%02x", c); }
            else { if (i < tl || k) { b[k++] = '|'; } }
            if (k > 600 || (i == tl && k)) { b[k] = 0; logf_("PLAN3 DUMP [%s] text part %u (line ends shown as |): %s", tag, part++, b); k = 0; }
        }
    }
}
static void grx_dump_cb(const char *tag, const uint8_t *f, uint32_t n) { plan_dump_cb(NULL, tag, f, n); }

// append hex of up to DUMP_CAP bytes from p (total bytes = total)
static int hexdump(char *o, int cap, const unsigned char *p, int total) {
    static const char hx[] = "0123456789abcdef";
    int n = total < DUMP_CAP ? total : DUMP_CAP, k = 0;
    if (n <= 0) return 0;
    for (int i = 0; i < n && k + 3 < cap; i++) {
        o[k++] = hx[p[i] >> 4]; o[k++] = hx[p[i] & 15];
        if (i + 1 < n) o[k++] = ' ';
    }
    if (total > n) k += snprintf(o + k, cap - k, " ...[truncated, %d of %d bytes shown]", n, total);
    return k;
}

static void log_data(const char *api, SOCKET s, int req, long long res, int err,
                     const unsigned char *data, int datalen, const char *extra) {
    char b[1500];
    int n = stamp(b, sizeof b);
    n += snprintf(b + n, sizeof b - n, "%s sock=%llu req=%d res=%lld", api, (unsigned long long)s, req, res);
    if (err) n += snprintf(b + n, sizeof b - n, " err=%d", err);
    if (extra) n += snprintf(b + n, sizeof b - n, " %s", extra);
    if (data && datalen > 0) {
        n += snprintf(b + n, sizeof b - n, " data=");
        n += hexdump(b + n, (int)sizeof b - n - 2, data, datalen);
    }
    b[n++] = '\n';
    log_raw(b, n);
}

static const char *addr_str(const struct sockaddr *a, int len, char *buf, int cap) {
    buf[0] = 0;
    if (!a || len < (int)sizeof(struct sockaddr_in)) return buf;
    if (a->sa_family == AF_INET) {
        const struct sockaddr_in *v = (const struct sockaddr_in *)a;
        unsigned char *ip = (unsigned char *)&v->sin_addr;
        snprintf(buf, cap, "%u.%u.%u.%u:%u", ip[0], ip[1], ip[2], ip[3], ntohs(v->sin_port));
    } else if (a->sa_family == AF_INET6 && len >= (int)sizeof(struct sockaddr_in6)) {
        const struct sockaddr_in6 *v = (const struct sockaddr_in6 *)a;
        const unsigned char *x = (const unsigned char *)&v->sin6_addr;
        int k = snprintf(buf, cap, "[");
        for (int i = 0; i < 16; i += 2) k += snprintf(buf + k, cap - k, "%x%s", (x[i] << 8) | x[i + 1], i < 14 ? ":" : "");
        snprintf(buf + k, cap - k, "]:%u", ntohs(v->sin6_port));
    } else snprintf(buf, cap, "family=%d", a->sa_family);
    return buf;
}

// ---- originals ----
static int (WSAAPI *o_send)(SOCKET, const char *, int, int);
static int (WSAAPI *o_recv)(SOCKET, char *, int, int);
static int (WSAAPI *o_sendto)(SOCKET, const char *, int, int, const struct sockaddr *, int);
static int (WSAAPI *o_recvfrom)(SOCKET, char *, int, int, struct sockaddr *, int *);
static int (WSAAPI *o_WSASend)(SOCKET, LPWSABUF, DWORD, LPDWORD, DWORD, LPWSAOVERLAPPED, LPWSAOVERLAPPED_COMPLETION_ROUTINE);
static int (WSAAPI *o_WSARecv)(SOCKET, LPWSABUF, DWORD, LPDWORD, LPDWORD, LPWSAOVERLAPPED, LPWSAOVERLAPPED_COMPLETION_ROUTINE);
static int (WSAAPI *o_connect)(SOCKET, const struct sockaddr *, int);
static int (WSAAPI *o_WSAConnect)(SOCKET, const struct sockaddr *, int, LPWSABUF, LPWSABUF, LPQOS, LPQOS);
static SOCKET (WSAAPI *o_accept)(SOCKET, struct sockaddr *, int *);
static int (WSAAPI *o_bind)(SOCKET, const struct sockaddr *, int);
static int (WSAAPI *o_listen)(SOCKET, int);
static int (WSAAPI *o_closesocket)(SOCKET);

#define SAVE_ERR int e_ = WSAGetLastError()
#define REST_ERR WSASetLastError(e_)

// =====================================================================================
// roles, host relay, guest client
// =====================================================================================
#define G2_PORT 27016
#define CMD_RVA 0x83920
#define STAMP_RVA 0x35E050
#define G_MYSIDE_RVA 0x6c7c60
#define G_QDATA_RVA 0x6c7c90
#define G_QCOUNT_RVA 0x6c7c98
#define G_NEXTSEQ_RVA 0x6c7c88
// from stage1\functions.csv
static const char *CMD_SIG = "41 57 41 56 41 55 41 54 56 57 55 53 48 83 EC 58 48 3B 0D ?? ?? ?? ?? 0F 8E 26 01 00 00 89 D6 3B";
static const char *STAMP_SIG = "41 57 41 56 41 55 41 54 56 57 55 53 48 81 EC C8 00 00 00 0F 29 B4 24 B0 00 00 00 4C 89 CF 4C 89";
static const char *LINK_SEND_SIG_NAME = "link_send";

enum { ROLE_PASSIVE = 0, ROLE_HOST = 1, ROLE_GUEST = 2 };
static int g_role = ROLE_PASSIVE;
static unsigned char *g_base;

// host role
static CRITICAL_SECTION g_rcs;                 // one lock: relay state + HostIO (rx/tx queues) + every write to S1 and S2
static Relay g_R;
static HostIO g_hio;
static volatile SOCKET g_s1 = INVALID_SOCKET;  // the game's accepted socket (host<->G1)
static SOCKET g_g2s = INVALID_SOCKET;          // S2 (G2 connection), guarded by g_rcs
static RBuf g_g2out; static size_t g_g2pos;    // pending bytes to S2 (whole frames appended under g_rcs)
static volatile int g_g2dead;
static volatile int g_hio_fault;               // an exception happened inside the hook logic: hooks bypass it from now on

// guest role
static GRx g_rx;
static SOCKET g_rxsock = INVALID_SOCKET;
static unsigned g_gidx = 1;                    // 1 = guest 1 (connected to the game's own port), 2 = guest 2 (connected to 27016)
static volatile LONG g_gidx_known;              // set once the game's connection to its host was identified
// stage 5 session state (see the pool3 block further down). Without ZAR_POOL3=1 none of this is ever touched: the DLL is stage 4.
static int g_p3_flag, g_p3_verified;
static int g_plan3_flag;                          // stage 6: ZAR_PLAN3=1 (G2 takes part in planning). 0 = exactly stage 5.
static int g_fz_frame_ok, g_fz_mode; static int64_t g_fz_lv[PL_N];   // host: G2-loadout decision frozen at the host's Start (see relay.h r_fz_event)
static volatile LONG g_p3_latched, g_p3_mode;   // mode is latched at the first battle Start of the session (all three machines)
static void (*o_cmd)(int64_t, int32_t, void *, void *);
static uint64_t (*o_stamp)(uint8_t, void *, int64_t, void *);
static uint64_t g_fixups, g_foreign_rejected, g_keyfix;

static void g2_flush_locked(void) {
    if (g_g2s == INVALID_SOCKET || g_g2dead) return;
    while (g_g2pos < g_g2out.len) {
        size_t left = g_g2out.len - g_g2pos; if (left > 65536) left = 65536;
        int r = o_send(g_g2s, (const char *)g_g2out.p + g_g2pos, (int)left, 0);
        if (r > 0) g_g2pos += (size_t)r;
        else { int e = WSAGetLastError(); if (e != WSAEWOULDBLOCK) { g_g2dead = 1; logf_("G2 send error %d: dropping G2", e); } break; }
    }
    if (g_g2pos >= g_g2out.len) { g_g2out.len = 0; g_g2pos = 0; }
}
// relay emit callback for the G2 sink: caller holds g_rcs; a frame (length prefix + kind + body) is appended in one piece
static void g2_emit(void *ud, const uint8_t *f, uint32_t n) {
    (void)ud;
    if (g_g2s == INVALID_SOCKET || g_g2dead) return;
    uint8_t h[4]; wr32(h, n);
    rb_add(&g_g2out, h, 4); rb_add(&g_g2out, f, n);
    if (g_g2out.len - g_g2pos > (8u << 20)) { g_g2dead = 1; logf_("G2 output backlog > 8MB: dropping G2 (host game is unaffected)"); return; }
    g2_flush_locked();
}
// the game's own recv/send on S1, as seen by HostIO (caller holds g_rcs)
static int s1_real_recv(void *ud, char *b, int len, int *err) { (void)ud; int r = o_recv(g_s1, b, len, 0); *err = r < 0 ? WSAGetLastError() : 0; return r; }
static int s1_real_send(void *ud, const char *b, int len, int *err) { (void)ud; int r = o_send(g_s1, b, len, 0); *err = r < 0 ? WSAGetLastError() : 0; return r; }

static DWORD WINAPI g2_worker(LPVOID unused) {
    (void)unused;
    WSADATA wd; WSAStartup(MAKEWORD(2, 2), &wd);
    SOCKET L = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in a; memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons(G2_PORT); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   // 127.0.0.1 ONLY
    if (L == INVALID_SOCKET || o_bind(L, (struct sockaddr *)&a, sizeof a) != 0 || o_listen(L, 1) != 0) {
        logf_("G2 relay: cannot listen on 127.0.0.1:%d (err %d); relay disabled", G2_PORT, WSAGetLastError()); return 1;
    }
    u_long nb = 1; ioctlsocket(L, FIONBIO, &nb);
    logf_("G2 relay: listening on 127.0.0.1:%d (loopback only)", G2_PORT);
    ULONGLONG lastping = 0;
    for (;;) {
        SOCKET c;
        EnterCriticalSection(&g_rcs);
        g_R.now_ms = (int64_t)GetTickCount64();
        if (!g_hio_fault) { __try { relay_tick(&g_R, g_R.now_ms); if (g_s1 != INVALID_SOCKET) hio_flush_tx(&g_hio); } __except (1) { logf_("EXCEPTION in worker tick"); g_hio_fault = 1; } }
        c = g_g2s;
        LeaveCriticalSection(&g_rcs);
        if (c == INVALID_SOCKET) {
            SOCKET n = o_accept(L, NULL, NULL);
            if (n == INVALID_SOCKET) { Sleep(10); continue; }
            ioctlsocket(n, FIONBIO, &nb);
            int one = 1; setsockopt(n, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
            EnterCriticalSection(&g_rcs);
            g_g2s = n; g_g2dead = 0; g_g2out.len = 0; g_g2pos = 0; relay_g2_reset(&g_R);
            LeaveCriticalSection(&g_rcs);
            lastping = 0;
            logf_("G2 relay: G2 connected on socket %llu (s1=%llu%s)", (unsigned long long)n, (unsigned long long)g_s1, g_s1 == INVALID_SOCKET ? " NONE: guest 1 not connected yet" : "");
            continue;
        }
        fd_set rd; FD_ZERO(&rd); FD_SET(c, &rd); struct timeval tv = { 0, 10000 };
        int sr = select(0, &rd, NULL, NULL, &tv);
        EnterCriticalSection(&g_rcs);
        if (sr > 0 && FD_ISSET(c, &rd)) {
            static char buf[16384];
            int r = o_recv(c, buf, sizeof buf, 0);
            if (r > 0) { __try { hio_feed_g2(&g_hio, buf, (size_t)r); } __except (1) { logf_("EXCEPTION in hio_feed_g2"); g_g2dead = 1; g_hio_fault = 1; } }
            else if (r == 0) { g_g2dead = 1; logf_("G2 relay: G2 closed the connection"); }
            else { int e = WSAGetLastError(); if (e != WSAEWOULDBLOCK) { g_g2dead = 1; logf_("G2 relay: recv error %d", e); } }
        }
        if (g_R.g2_reject) g_g2dead = 1;
        if (!g_g2dead && g_R.g2_joined) {
            ULONGLONG now = GetTickCount64();
            if (now - lastping >= 500) { uint8_t p[9]; p[0] = K_PING; wr64(p + 1, now); g2_emit(NULL, p, 9); lastping = now; }
        }
        g2_flush_locked();
        if (g_g2dead) {
            o_closesocket(c); g_g2s = INVALID_SOCKET; g_g2out.len = 0; g_g2pos = 0; relay_g2_reset(&g_R);
            logf_("G2 relay: G2 connection closed (hashcheck so far: G2 match=%ld mismatch=%ld, G1 match=%ld mismatch=%ld)", g_R.match, g_R.mismatch, g_R.match_g1, g_R.mismatch_g1);
        }
        LeaveCriticalSection(&g_rcs);
    }
}

static void host_s1_up(SOCKET s) {
    EnterCriticalSection(&g_rcs);
    g_s1 = s; relay_s1_reset(&g_R); hio_reset(&g_hio);
    LeaveCriticalSection(&g_rcs);
    logf_("RELAY: S1 (host<->guest1) = socket %llu", (unsigned long long)s);
}
static void host_s1_down(void) {
    EnterCriticalSection(&g_rcs);
    g_s1 = INVALID_SOCKET; relay_s1_reset(&g_R); hio_reset(&g_hio);
    if (g_g2s != INVALID_SOCKET) { g_g2dead = 1; logf_("RELAY: S1 closed: G2 will be dropped (hashcheck G2 match=%ld mismatch=%ld, G1 match=%ld mismatch=%ld)", g_R.match, g_R.mismatch, g_R.match_g1, g_R.mismatch_g1); }
    LeaveCriticalSection(&g_rcs);
}

// ---- host hooks on S1 (HostIO: passthrough unless a battle was started with G2 joined) ----
static int host_send(SOCKET s, const char *b, int len, int *handled) {
    EnterCriticalSection(&g_rcs);
    if (s != g_s1 || g_hio_fault) { LeaveCriticalSection(&g_rcs); *handled = 0; return 0; }
    g_R.now_ms = (int64_t)GetTickCount64();
    int err = 0, r = -1, eng = 0;
    __try { r = hio_send(&g_hio, b, len, &err); eng = g_R.tx_eng; g2_flush_locked(); }
    __except (1) { logf_("EXCEPTION in hio_send: relay logic bypassed from now on (session may break if it was engaged)"); g_hio_fault = 1; r = len; err = 0; }
    LeaveCriticalSection(&g_rcs);
    __try { log_data("send", s, len, r, r < 0 ? err : 0, (const unsigned char *)b, r > 0 ? (r < len ? r : len) : 0, eng ? "merged(tx engaged: all bytes consumed, DLL out-queue)" : NULL); } __except (1) {}
    WSASetLastError(r < 0 ? err : 0); *handled = 1; return r;
}
static int host_recv(SOCKET s, char *b, int len, int *handled) {
    EnterCriticalSection(&g_rcs);
    if (s != g_s1 || g_hio_fault) { LeaveCriticalSection(&g_rcs); *handled = 0; return 0; }
    g_R.now_ms = (int64_t)GetTickCount64();
    int err = 0, r = -1, eng = 0;
    __try { r = hio_recv(&g_hio, b, len, &err); eng = g_R.rx_eng; g2_flush_locked(); }
    __except (1) { logf_("EXCEPTION in hio_recv: relay logic bypassed from now on (session may break if it was engaged)"); g_hio_fault = 1; r = -1; err = WSAEWOULDBLOCK; }
    LeaveCriticalSection(&g_rcs);
    *handled = 1;
    if (r < 0 && err == WSAEWOULDBLOCK) { InterlockedIncrement(&g_skip_recv); WSASetLastError(err); return r; }
    __try {
        char x[64]; LONG sk = InterlockedExchange(&g_skip_recv, 0);
        snprintf(x, sizeof x, "%s%swouldblock_skipped=%ld", eng ? "merged " : "", "", sk);
        log_data("recv", s, len, r, r < 0 ? err : 0, (const unsigned char *)b, r > 0 ? r : 0, (sk || eng) ? x : NULL);
    } __except (1) {}
    WSASetLastError(r < 0 ? err : 0); return r;
}

// ---- guest: is s the game's connection to its host? (loopback peer; guest 2 connects to 27016, guest 1 to the game's own port) ----
static int is_rx_sock(SOCKET s) {
    if (g_rxsock != INVALID_SOCKET) return s == g_rxsock;
    struct sockaddr_in a; int l = sizeof a;
    if (getpeername(s, (struct sockaddr *)&a, &l) == 0 && a.sin_family == AF_INET && a.sin_addr.s_addr == htonl(INADDR_LOOPBACK)) {
        g_rxsock = s; rb_free(&g_rx.in.b); rb_free(&g_rx.outq); memset(&g_rx, 0, sizeof g_rx); g_rx.logf = logf_; if (g_plan3_flag) g_rx.dumpf = grx_dump_cb;
        g_gidx = ntohs(a.sin_port) == G2_PORT ? 2 : 1; InterlockedExchange(&g_gidx_known, 1);
        logf_("GRX: game socket %llu is the connection to 127.0.0.1:%u: I am guest %u; whole-frame recv + private-kind/foreign-bit handling active", (unsigned long long)s, ntohs(a.sin_port), g_gidx);
        return 1;
    }
    return 0;
}

// Canonical same-tick key for Guest-side queue entries: the game sorts a tick's command batch by (side, seq) [decompiled: 3D0EC0 @0x3DD325,
// comparator 0x492880 = side byte @+8, then u32 @+0xc]. Entry seq is read nowhere else.
static int patch_entry_key(int64_t before, int64_t tick, int32_t seq, uint8_t want_side, uint32_t key, const char *what) {
    uint8_t *q = *(uint8_t **)(g_base + G_QDATA_RVA);
    uint8_t *e = q + (size_t)before * 32;
    int64_t et = *(int64_t *)e; int32_t es = *(int32_t *)(e + 0xc); uint8_t side = e[8];
    if (et != tick || es != seq || side != want_side) { logf_("KEY_REWRITE-SKIPPED %s tick=%lld seq=%d: new queue entry has tick=%lld seq=%d side=%u", what, (long long)tick, seq, (long long)et, es, side); return 0; }
    *(uint32_t *)(e + 0xc) = key; g_keyfix++;
    logf_("KEY_REWRITE %s tick=%lld seq=%d -> key=0x%08x (side %u, key #%llu)", what, (long long)tick, seq, key, side, (unsigned long long)g_keyfix);
    return 1;
}

// hook on lockstep_remote_cmd (host: guest-side entries get the canonical key; guest: foreign entries get side + canonical key)
static void hk_cmd(int64_t tick, int32_t seq, void *payload, void *ctx) {
    int64_t before = -1, after = -1;
    __try { before = *(volatile int64_t *)(g_base + G_QCOUNT_RVA); } __except (1) {}
    unsigned fidx = 0; uint32_t forig = 0; int foreign = 0;
    if (g_role == ROLE_GUEST) foreign = grx_is_foreign(&g_rx, tick, seq, &fidx, &forig);
    o_cmd(tick, seq, payload, ctx);
    __try {
        after = *(volatile int64_t *)(g_base + G_QCOUNT_RVA);
        if (g_role == ROLE_HOST) {
            if (after == before + 1 && before >= 0) {
                unsigned g = 1; uint32_t o = (uint32_t)seq; int mapped;
                EnterCriticalSection(&g_rcs); mapped = relay_origin_lookup(&g_R, tick, (uint32_t)seq, &g, &o); LeaveCriticalSection(&g_rcs);
                patch_entry_key(before, tick, seq, 1, canon_key(g, o), mapped ? "host(guest-side, merged origin)" : "host(guest-side, G1 direct)");
            }
        } else if (foreign) {
            if (after == before + 1 && before >= 0) {
                uint8_t *q = *(uint8_t **)(g_base + G_QDATA_RVA);
                uint8_t *e = q + (size_t)before * 32;
                uint8_t mine = *(volatile uint8_t *)(g_base + G_MYSIDE_RVA);
                int64_t et = *(int64_t *)e; int32_t es = *(int32_t *)(e + 0xc); uint8_t old = e[8];
                if (et == tick && es == seq) {
                    uint8_t nside = mine; const char *why = "my_side (stage 4)";
                    if (InterlockedCompareExchange(&g_p3_latched, 1, 1) && InterlockedCompareExchange(&g_p3_mode, 1, 1)) {   // stage 5 attribution: only DEPLOY commands change tag
                        uint8_t *pl = *(uint8_t **)(e + 0x10); int64_t pn = *(int64_t *)(e + 0x18);
                        int is_deploy = pn >= 1 && pl && pl[0] == 0;
                        int s = p3_foreign_side((int)g_gidx, (int)fidx, is_deploy);
                        if (s >= 0) { nside = (uint8_t)s; why = "pool3 origin tag"; }
                    }
                    e[8] = nside; g_fixups++;
                    logf_("FIXUP foreign cmd tick=%lld seq=%d origin=g%u orig_seq=%u: queue entry side %u -> %u (%s) [queue count %lld, fixups=%llu]", (long long)tick, seq, fidx, forig, old, nside, why, (long long)after, (unsigned long long)g_fixups);
                    patch_entry_key(before, tick, seq, nside, canon_key(fidx, forig), "foreign");
                } else logf_("FIXUP-SKIPPED tick=%lld seq=%d: new queue entry has tick=%lld seq=%d", (long long)tick, seq, (long long)et, es);
            } else { g_foreign_rejected++; logf_("FOREIGN cmd tick=%lld seq=%d was NOT queued by the game (count %lld -> %lld): rejected (broken-link flag?)", (long long)tick, seq, (long long)before, (long long)after); }
        }
    } __except (1) { logf_("EXCEPTION in hk_cmd post-processing"); }
}
// hook on lockstep_stamp (guest: own commands get the canonical key). The queue append happens inside stamp, before the Cmd frame is built/sent.
static uint64_t hk_stamp(uint8_t single, void *payload, int64_t min_delay, void *ctx) {
    int64_t before = -1; uint32_t seq0 = 0;
    __try { before = *(volatile int64_t *)(g_base + G_QCOUNT_RVA); seq0 = *(volatile uint32_t *)(g_base + G_NEXTSEQ_RVA); } __except (1) {}
    uint64_t r = o_stamp(single, payload, min_delay, ctx);
    __try {
        int64_t after = *(volatile int64_t *)(g_base + G_QCOUNT_RVA);
        if (before >= 0 && after == before + 1) {
            uint8_t mine = *(volatile uint8_t *)(g_base + G_MYSIDE_RVA);
            patch_entry_key(before, (int64_t)r, (int32_t)seq0, mine, canon_key(g_gidx, seq0), "own");
        } else logf_("KEY_REWRITE-SKIPPED own: stamp changed queue count %lld -> %lld", (long long)before, (long long)after);
    } __except (1) { logf_("EXCEPTION in hk_stamp post-processing"); }
    return r;
}

// guest: hand the game only whole frames (bit 31 of Cmd seq cleared, private kinds stripped, foreign (tick,seq) remembered)
static int g_recv_pending_eof, g_recv_pending_err;
// Mirrors what the game does for a Menu_Off of side X (decompiled 2B3960 case 0x15 / local close path in 2D02D0):
//   e08[X] = max(e08[X], tick); e00[X] = 0     (e08 = per-side released-through tick i64[2] @0x6c7e08, e00 = per-side hold flag u8[2] @0x6c7e00)
// The game's own handler hard-wires X = the OTHER side; the other guest's hold belongs to OUR side (shared Guest seat), so we write X = my_side.
static void apply_guest_menu_off(int64_t tick) {
    __try {
        if (!*(volatile uint8_t *)(g_base + 0x6c7d30)) { logf_("MENU_OFF_FIXUP tick=%lld ignored: lockstep not active (same as the game's handler)", (long long)tick); return; }
        unsigned side = *(volatile uint8_t *)(g_base + G_MYSIDE_RVA) & 1;
        volatile int64_t *e08 = (volatile int64_t *)(g_base + 0x6c7e08 + side * 8);
        volatile uint8_t *e00 = (volatile uint8_t *)(g_base + 0x6c7e00 + side);
        int64_t o8 = *e08; uint8_t o0 = *e00;
        if (tick > o8) *e08 = tick;
        *e00 = 0;
        logf_("MENU_OFF_FIXUP side=%u release_tick=%lld: e08 %lld -> %lld, hold flag %u -> 0", side, (long long)tick, (long long)o8, (long long)*e08, o0);
    } __except (1) { logf_("EXCEPTION in apply_guest_menu_off"); }
}
static int g_recv(SOCKET s, char *b, int len) {
    { int64_t mt; while (grx_pop_action(&g_rx, &mt)) apply_guest_menu_off(mt); }
    int n = grx_take(&g_rx, (uint8_t *)b, len);
    if (n == 0) {
        static char tmp[16384];
        int r = o_recv(s, tmp, sizeof tmp, 0), e = WSAGetLastError();
        if (r > 0) { grx_feed(&g_rx, tmp, (size_t)r); n = grx_take(&g_rx, (uint8_t *)b, len); }
        else if (r == 0) g_recv_pending_eof = 1;
        else if (e != WSAEWOULDBLOCK) g_recv_pending_err = e;
        if (n == 0) {
            if (g_recv_pending_eof) { logf_("GRX: connection closed by peer"); return 0; }
            if (g_recv_pending_err) { int pe = g_recv_pending_err; WSASetLastError(pe); return -1; }
            WSASetLastError(WSAEWOULDBLOCK); return -1;
        }
    }
    __try { log_data("recv", s, len, n, 0, (const unsigned char *)b, n, "grx"); } __except (1) {}
    WSASetLastError(0); return n;
}

static int WSAAPI h_send(SOCKET s, const char *b, int len, int fl) {
    if (g_role == ROLE_HOST && fl == 0 && s == g_s1) { int handled = 0; int r = host_send(s, b, len, &handled); if (handled) return r; }
    int r = o_send(s, b, len, fl); SAVE_ERR;
    __try { log_data("send", s, len, r, r < 0 ? e_ : 0, (const unsigned char *)b, r > 0 ? (r < len ? r : len) : 0, NULL); } __except (1) {}
    REST_ERR; return r;
}
static int WSAAPI h_recv(SOCKET s, char *b, int len, int fl) {
    if (fl == 0) {
        if (g_role == ROLE_HOST && s == g_s1) { int handled = 0; int r = host_recv(s, b, len, &handled); if (handled) return r; }
        if (g_role == ROLE_GUEST && is_rx_sock(s)) return g_recv(s, b, len);
    }
    int r = o_recv(s, b, len, fl); SAVE_ERR;
    if (r < 0 && e_ == WSAEWOULDBLOCK) { InterlockedIncrement(&g_skip_recv); REST_ERR; return r; }
    __try {
        char x[48]; LONG sk = InterlockedExchange(&g_skip_recv, 0);
        snprintf(x, sizeof x, "wouldblock_skipped=%ld", sk);
        log_data("recv", s, len, r, r < 0 ? e_ : 0, (const unsigned char *)b, r > 0 ? r : 0, sk ? x : NULL);
    } __except (1) {}
    REST_ERR; return r;
}
static int WSAAPI h_sendto(SOCKET s, const char *b, int len, int fl, const struct sockaddr *to, int tl) {
    int r = o_sendto(s, b, len, fl, to, tl); SAVE_ERR;
    __try { char a[80], x[100]; snprintf(x, sizeof x, "to=%s", addr_str(to, tl, a, sizeof a));
        log_data("sendto", s, len, r, r < 0 ? e_ : 0, (const unsigned char *)b, r > 0 ? (r < len ? r : len) : 0, x); } __except (1) {}
    REST_ERR; return r;
}
static int WSAAPI h_recvfrom(SOCKET s, char *b, int len, int fl, struct sockaddr *from, int *fl2) {
    int r = o_recvfrom(s, b, len, fl, from, fl2); SAVE_ERR;
    if (r < 0 && e_ == WSAEWOULDBLOCK) { InterlockedIncrement(&g_skip_recv); REST_ERR; return r; }
    __try { char a[80], x[100]; snprintf(x, sizeof x, "from=%s", addr_str(from, fl2 ? *fl2 : 0, a, sizeof a));
        log_data("recvfrom", s, len, r, r < 0 ? e_ : 0, (const unsigned char *)b, r > 0 ? r : 0, x); } __except (1) {}
    REST_ERR; return r;
}

// copy up to DUMP_CAP bytes from the buffer array
static int gather(LPWSABUF bufs, DWORD n, unsigned char *out, int total_limit) {
    int k = 0;
    for (DWORD i = 0; i < n && k < total_limit; i++) {
        int c = (int)bufs[i].len; if (c > total_limit - k) c = total_limit - k;
        memcpy(out + k, bufs[i].buf, c); k += c;
    }
    return k;
}

static int WSAAPI h_WSASend(SOCKET s, LPWSABUF bufs, DWORD n, LPDWORD sent, DWORD fl, LPWSAOVERLAPPED ov, LPWSAOVERLAPPED_COMPLETION_ROUTINE cr) {
    int r = o_WSASend(s, bufs, n, sent, fl, ov, cr); SAVE_ERR;
    __try {
        unsigned char tmp[DUMP_CAP]; int total = 0;
        for (DWORD i = 0; i < n; i++) total += (int)bufs[i].len;
        int g = gather(bufs, n, tmp, DUMP_CAP);
        char x[80]; snprintf(x, sizeof x, "bufs=%lu%s", n, ov ? " overlapped" : "");
        char b[1500]; int k = stamp(b, sizeof b);
        k += snprintf(b + k, sizeof b - k, "WSASend sock=%llu req=%d res=%d", (unsigned long long)s, total, r);
        if (r != 0) k += snprintf(b + k, sizeof b - k, " err=%d", e_);
        if (r == 0 && sent) k += snprintf(b + k, sizeof b - k, " sent=%lu", *sent);
        k += snprintf(b + k, sizeof b - k, " %s data=", x);
        k += hexdump(b + k, (int)sizeof b - k - 2, tmp, g < DUMP_CAP && total > g ? g : total);
        b[k++] = '\n'; log_raw(b, k);
    } __except (1) {}
    REST_ERR; return r;
}
static int WSAAPI h_WSARecv(SOCKET s, LPWSABUF bufs, DWORD n, LPDWORD got, LPDWORD fl, LPWSAOVERLAPPED ov, LPWSAOVERLAPPED_COMPLETION_ROUTINE cr) {
    int r = o_WSARecv(s, bufs, n, got, fl, ov, cr); SAVE_ERR;
    if (r != 0 && (e_ == WSAEWOULDBLOCK || e_ == WSA_IO_PENDING)) {
        if (!ov) { InterlockedIncrement(&g_skip_wsarecv); REST_ERR; return r; }
    }
    __try {
        char b[1500]; int k = stamp(b, sizeof b);
        int total = 0; for (DWORD i = 0; i < n; i++) total += (int)bufs[i].len;
        k += snprintf(b + k, sizeof b - k, "WSARecv sock=%llu req=%d res=%d", (unsigned long long)s, total, r);
        if (r != 0) k += snprintf(b + k, sizeof b - k, " err=%d%s", e_, ov ? " (overlapped; data not captured)" : "");
        if (r == 0 && !ov && got) {
            int g = (int)*got; k += snprintf(b + k, sizeof b - k, " got=%d data=", g);
            unsigned char tmp[DUMP_CAP]; int c = gather(bufs, n, tmp, DUMP_CAP);
            if (c > g) c = g;
            k += hexdump(b + k, (int)sizeof b - k - 2, tmp, g > DUMP_CAP ? g : c);
        } else if (r == 0 && ov) k += snprintf(b + k, sizeof b - k, " (overlapped completed immediately; data not captured)");
        b[k++] = '\n'; log_raw(b, k);
    } __except (1) {}
    REST_ERR; return r;
}

static int WSAAPI h_connect(SOCKET s, const struct sockaddr *a, int l) {
    int r = o_connect(s, a, l); SAVE_ERR;
    char ab[80], x[100]; snprintf(x, sizeof x, "addr=%s", addr_str(a, l, ab, sizeof ab));
    log_data("connect", s, l, r, r < 0 ? e_ : 0, NULL, 0, x);
    REST_ERR; return r;
}
static int WSAAPI h_WSAConnect(SOCKET s, const struct sockaddr *a, int l, LPWSABUF c1, LPWSABUF c2, LPQOS q1, LPQOS q2) {
    int r = o_WSAConnect(s, a, l, c1, c2, q1, q2); SAVE_ERR;
    char ab[80], x[100]; snprintf(x, sizeof x, "addr=%s", addr_str(a, l, ab, sizeof ab));
    log_data("WSAConnect", s, l, r, r != 0 ? e_ : 0, NULL, 0, x);
    REST_ERR; return r;
}
static SOCKET WSAAPI h_accept(SOCKET s, struct sockaddr *a, int *l) {
    SOCKET r = o_accept(s, a, l); SAVE_ERR;
    if (r == INVALID_SOCKET && e_ == WSAEWOULDBLOCK) { REST_ERR; return r; }  // polling noise
    char ab[80], x[100]; snprintf(x, sizeof x, "peer=%s", (r != INVALID_SOCKET && a && l) ? addr_str(a, *l, ab, sizeof ab) : "");
    log_data("accept", s, 0, (long long)r, r == INVALID_SOCKET ? e_ : 0, NULL, 0, x);
    if (g_role == ROLE_HOST && r != INVALID_SOCKET && g_s1 == INVALID_SOCKET) host_s1_up(r);
    REST_ERR; return r;
}
static int WSAAPI h_bind(SOCKET s, const struct sockaddr *a, int l) {
    int r = o_bind(s, a, l); SAVE_ERR;
    char ab[80], x[100]; snprintf(x, sizeof x, "addr=%s", addr_str(a, l, ab, sizeof ab));
    log_data("bind", s, l, r, r < 0 ? e_ : 0, NULL, 0, x);
    REST_ERR; return r;
}
static int WSAAPI h_listen(SOCKET s, int bl) {
    int r = o_listen(s, bl); SAVE_ERR;
    log_data("listen", s, bl, r, r < 0 ? e_ : 0, NULL, 0, NULL);
    REST_ERR; return r;
}
static int WSAAPI h_closesocket(SOCKET s) {
    int r = o_closesocket(s); SAVE_ERR;
    log_data("closesocket", s, 0, r, r < 0 ? e_ : 0, NULL, 0, NULL);
    if (g_role == ROLE_HOST && s == g_s1) host_s1_down();
    if (g_role == ROLE_GUEST && s == g_rxsock) { g_rxsock = INVALID_SOCKET; g_recv_pending_eof = g_recv_pending_err = 0; }
    REST_ERR; return r;
}

static void hook_one(HMODULE ws, const char *name, void *det, void **orig) {
    FARPROC t = GetProcAddress(ws, name);
    if (!t) { logf_("hook %s: not exported", name); return; }
    MH_STATUS st = MH_CreateHook((LPVOID)t, det, orig);
    logf_("hook %s: target=%p create=%s", name, (void *)t, MH_StatusToString(st));
}

// ---- signature scan ----
static int parse_sig(const char *s, unsigned char *bytes, unsigned char *mask) {
    int n = 0;
    while (*s) {
        while (*s == ' ') s++;
        if (!*s) break;
        if (s[0] == '?') { bytes[n] = 0; mask[n++] = 0; s += (s[1] == '?') ? 2 : 1; }
        else { bytes[n] = (unsigned char)strtoul((char[]){s[0], s[1], 0}, NULL, 16); mask[n++] = 1; s += 2; }
    }
    return n;
}

// returns 1 iff the signature matches exactly once in .text and that match is at expected_rva
static int scan_signature(const char *name, const char *sig, unsigned long expected_rva) {
    unsigned char *base = (unsigned char *)GetModuleHandleW(NULL);
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(base + dos->e_lfanew);
    IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    unsigned char pat[128], msk[128]; int pn = parse_sig(sig, pat, msk);
    int matches = 0; unsigned long first_rva[4] = {0}; int found_expected = 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        if (memcmp(sec[i].Name, ".text", 5) != 0) continue;
        unsigned char *p = base + sec[i].VirtualAddress;
        DWORD sz = sec[i].Misc.VirtualSize;
        __try {
            for (DWORD o = 0; o + pn <= sz; o++) {
                int ok = 1;
                for (int j = 0; j < pn; j++) if (msk[j] && p[o + j] != pat[j]) { ok = 0; break; }
                if (ok) {
                    unsigned long rva = sec[i].VirtualAddress + o;
                    if (matches < 4) first_rva[matches] = rva;
                    matches++;
                    if (rva == expected_rva) found_expected = 1;
                }
            }
        } __except (1) { logf_("scan: exception while reading .text"); }
    }
    logf_("%s signature: matches=%d first_rva=0x%lx expected_rva=0x%lx at_expected=%s -> %s",
          name, matches, first_rva[0], expected_rva, found_expected ? "yes" : "no",
          (matches == 1 && found_expected) ? "OK (unique, at expected RVA)" : "MISMATCH");
    return matches == 1 && found_expected;
}

// ---- window label: SetWindowTextW on this process's own main window only; re-applied if the game resets the title ----
static wchar_t g_suffix[96];
struct FindW { DWORD pid; HWND hw; };
static BOOL CALLBACK find_main(HWND h, LPARAM lp) {
    struct FindW *f = (struct FindW *)lp; DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    if (pid != f->pid || !IsWindowVisible(h) || GetWindow(h, GW_OWNER) != NULL) return TRUE;
    if (GetWindowTextLengthW(h) <= 0) return TRUE;
    f->hw = h; return FALSE;
}
static DWORD WINAPI label_thread(LPVOID unused) {
    (void)unused; int applied = 0;
    for (;;) {
        struct FindW f = { GetCurrentProcessId(), NULL };
        EnumWindows(find_main, (LPARAM)&f);
        if (f.hw) {
            wchar_t cur[512]; int n = GetWindowTextW(f.hw, cur, 400); size_t sl = wcslen(g_suffix);
            if (n > 0 && ((size_t)n < sl || wcscmp(cur + n - sl, g_suffix) != 0)) {
                wcscat(cur, g_suffix); SetWindowTextW(f.hw, cur);
                char u8[1100]; WideCharToMultiByte(CP_UTF8, 0, cur, -1, u8, sizeof u8, NULL, NULL);
                logf_("window label applied (#%d): \"%s\"", ++applied, u8);
            }
        }
        Sleep(applied ? 1000 : 300);
    }
}

// =====================================================================================
// stage 5: pool3 = a true third battle-ability pool (G2 gets its own charges). Everything below is inert unless ZAR_POOL3=1 AND the
// runtime verification of the game code passed AND all three machines agreed (control channel) at the first battle Start.
// Design: see pool3.h. Hooks (MinHook, function entries only):
//   FUN_1402f0f30 (the seat swap)      asm detour p3_swap_detour -> p3c_swap_pre/post (site identified from the return address, RBX = batch entry)
//   FUN_1402e62b0 (battle Start)       hk_start: reset before, mode latch + pool init after
//   lockstep_my_hash 0x362820          hk_myhash: canonical (P_host, P_g1) presentation + hash of P_g2 for POOL3CHECK
// =====================================================================================
#define P3_CTL_PORT 27017
#define P3_TAG 0x35504c33u      // "3LP5": change when wire format / semantics change; peers with a different tag disagree => pool3 off
#define RVA_SWAP 0x2F0F30
#define RVA_TICKFN 0x188D00
#define RVA_START 0x2E62B0
#define RVA_MYHASH 0x362820
#define G_BA9_RVA 0x6c7ba9
#define G_TICKNO_RVA 0x6c7d38
#define G_BATCH_RVA 0x6c7ea0
#define G_BATCHN_RVA 0x6c7ea8
#define G_KIND2ITEM_RVA 0x608a50

static P3 g_p3;
static P3Neg g_neg;                       // host: what the guests announced (guarded by g_rcs)
static void (*o_start)(uint64_t, void *, void *);
static void (*o_myhash)(void *);
void *g_p3_orig_swap;                     // MinHook trampoline of FUN_1402f0f30 (non-static: referenced from the asm stub)
static volatile LONG g_ctl_connected, g_mode_final, g_mode_val, g_ctl_final_sent;
static uint64_t g_n_hash_p3;

// ---- runtime verification: exact bytes of every function / call site this logic assumes (FNV-64 of the file's windows, computed offline
// from game-copy\zombies-arent-real.exe). A different build => pool3 stays off and says why. ----
typedef struct { const char *name; uint32_t rva, len; uint64_t fnv; } P3Win;
static const P3Win g_p3wins[] = {
    { "swap FUN_1402f0f30", 0x2F0F30, 0x477, 0xB5B35F281B8F6826ULL },
    { "tick FUN_140188d00", 0x188D00, 0x3B4, 0x3016F7BF521014D0ULL },
    { "lockstep_my_hash", 0x362820, 0x419, 0x27C73F1502761961ULL },
    { "start FUN_1402e62b0 prologue", 0x2E62B0, 0x60, 0x27D535ADAE01F5F5ULL },
    { "Start swap site A (2E6CAA)", 0x2E6C90, 0x30, 0x3B1BC827DBE3CDBEULL },
    { "Start swap site B (2E6ED0)", 0x2E6EC6, 0x20, 0xEF8B38451400B62EULL },
    { "tick swap sites (3DD16F/3DD179)", 0x3DD14E, 0x38, 0x33B7E05D6AD68525ULL },
    { "batch entry load (RBX=entry, 3DD3BF)", 0x3DD3B1, 0x16, 0x1F41419CB38BBC64ULL },
    { "exec swap sites (3DD7AF/3DD7C6) + side compare", 0x3DD70B, 0xCE, 0x1097B29FD812B40EULL },
};
static uint64_t fnv64(const uint8_t *p, size_t n) { uint64_t h = 14695981039346656037ULL; for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; } return h; }
static int p3_verify(char *why, size_t wn) {
    for (unsigned i = 0; i < sizeof g_p3wins / sizeof *g_p3wins; i++) {
        const P3Win *w = &g_p3wins[i]; uint64_t h = 0;
        __try { h = fnv64(g_base + w->rva, w->len); } __except (1) { snprintf(why, wn, "access violation reading window '%s'", w->name); return 0; }
        if (h != w->fnv) { snprintf(why, wn, "code window '%s' @rva 0x%x differs (fnv %016llx, expected %016llx): not the build this was written for", w->name, w->rva, (unsigned long long)h, (unsigned long long)w->fnv); return 0; }
        logf_("POOL3 verify: window '%s' rva=0x%x len=0x%x fnv=%016llx OK", w->name, w->rva, w->len, (unsigned long long)h);
    }
    return 1;
}

// ---- Env for pool3.h on the game's real memory ----
#define SL_LOADOUT(s) ((s) == 0 ? 0x6b7b38 : 0x6c8040)
#define SL_STOCK(s)   ((s) == 0 ? 0x6b8038 : 0x6c80d8)
#define SL_RECH(s)    ((s) == 0 ? 0x6b80d8 : 0x6c8178)
#define SL_SPENT(s)   ((s) == 0 ? 0x6b8170 : 0x6c8210)
static void env_rd(void *ud, int s, PoolImg *o) {
    (void)ud; memset(o, 0, sizeof *o);
    memcpy(o->loadout, g_base + SL_LOADOUT(s), sizeof o->loadout); memcpy(o->stock, g_base + SL_STOCK(s), sizeof o->stock);
    memcpy(o->rech, g_base + SL_RECH(s), sizeof o->rech); memcpy(o->spent, g_base + SL_SPENT(s), sizeof o->spent);
}
static void env_wr(void *ud, int s, const PoolImg *i) {
    (void)ud;
    memcpy(g_base + SL_LOADOUT(s), i->loadout, sizeof i->loadout); memcpy(g_base + SL_STOCK(s), i->stock, sizeof i->stock);
    memcpy(g_base + SL_RECH(s), i->rech, sizeof i->rech); memcpy(g_base + SL_SPENT(s), i->spent, sizeof i->spent);
}
static void env_swap(void *ud) { (void)ud; ((void (*)(void))g_p3_orig_swap)(); }
static void env_tick(void *ud) { (void)ud; ((void (*)(void))(g_base + RVA_TICKFN))(); }
static void env_log(void *ud, const char *fmt, ...) { (void)ud; va_list ap; va_start(ap, fmt); vlogf_(fmt, ap); va_end(ap); }

// the swap's footprint must be exactly the four field pairs of PoolImg (checked once, on the real memory, at the first Start)
static int p3_swap_selftest(char *why, size_t wn) {
    const size_t b0 = 0x6b7b38, sz = 0x6c8260 - 0x6b7b38;
    uint8_t *mem = g_base + b0, *buf = (uint8_t *)malloc(sz * 2);
    if (!buf) { snprintf(why, wn, "out of memory"); return 0; }
    uint8_t *snap = buf, *exp = buf + sz;
    memcpy(snap, mem, sz); memcpy(exp, snap, sz);
    static const struct { size_t m, p, n; } f[4] = { { 0x6b7b38, 0x6c8040, 152 }, { 0x6b8038, 0x6c80d8, 156 }, { 0x6b80d8, 0x6c8178, 152 }, { 0x6b8170, 0x6c8210, 76 } };
    for (int i = 0; i < 4; i++) { memcpy(exp + (f[i].m - b0), snap + (f[i].p - b0), f[i].n); memcpy(exp + (f[i].p - b0), snap + (f[i].m - b0), f[i].n); }
    int ok = 1;
    ((void (*)(void))g_p3_orig_swap)();
    if (memcmp(mem, exp, sz)) { size_t k = 0; while (k < sz && mem[k] == exp[k]) k++; snprintf(why, wn, "swap footprint differs from the model at rva 0x%zx", b0 + k); ok = 0; }
    ((void (*)(void))g_p3_orig_swap)();
    if (memcmp(mem, snap, sz)) { if (ok) snprintf(why, wn, "swap twice is not the identity"); ok = 0; }
    free(buf); return ok;
}

static const char *pname(int id) { return p3_name(id); }
static void p3_log_pools(const char *what) {
    for (int id = 0; id < 3; id++) {
        float st[P3_NS]; char b[700]; int k = 0;
        p3_stock_of(&g_p3, id, st);
        for (int i = 0; i < P3_NS; i++) k += snprintf(b + k, sizeof b - k, "%s%g", i ? "," : "", (double)st[i]);
        logf_("POOL3 %s pool=%s%s stock[39]=%s (hash %016llx)", what, pname(id), id == g_p3.local ? "(local)" : "", b, (unsigned long long)p3_stock_hash(st));
    }
}

// ---- the swap detour: asm stub captures the return address (which of the six call sites) and RBX (the batch entry at the exec sites) ----
extern void p3_swap_detour(void);
__asm__(
    ".intel_syntax noprefix\n"
    ".text\n"
    ".globl p3_swap_detour\n"
    "p3_swap_detour:\n"
    "  push rbx\n  push rcx\n  push rdx\n  push r8\n  push r9\n"      // rsp+0 r9, +8 r8, +16 rdx, +24 rcx, +32 rbx, +40 return address
    "  sub rsp, 32\n"
    "  mov rcx, [rsp+72]\n"                                           // arg1 = return address
    "  mov rdx, rbx\n"                                                // arg2 = caller's RBX
    "  call p3c_swap_pre\n"
    "  add rsp, 32\n"
    "  mov r9, [rsp]\n  mov r8, [rsp+8]\n  mov rdx, [rsp+16]\n  mov rcx, [rsp+24]\n"
    "  sub rsp, 32\n"
    "  call qword ptr [rip + g_p3_orig_swap]\n"                       // the game's own swap, unchanged
    "  add rsp, 32\n"
    "  sub rsp, 32\n"
    "  mov rcx, [rsp+72]\n"
    "  mov rdx, [rsp+64]\n"                                           // saved RBX
    "  call p3c_swap_post\n"
    "  add rsp, 32\n"
    "  pop r9\n  pop r8\n  pop rdx\n  pop rcx\n  pop rbx\n"
    "  ret\n"
    ".att_syntax\n"
);

static int p3_site(uint64_t ret) {
    switch ((uint32_t)(ret - (uint64_t)g_base)) {
    case 0x2E6CAF: return SITE_START1;
    case 0x2E6ED5: return SITE_START2;
    case 0x3DD174: return SITE_TICK_IN;
    case 0x3DD17E: return SITE_TICK_OUT;
    case 0x3DD7B4: return SITE_EXEC_IN;
    case 0x3DD7CB: return SITE_EXEC_OUT;
    default: return SITE_NONE;
    }
}
static struct { int origin; unsigned kind, item, side; uint32_t key; float before; } g_ex;
static uint64_t g_n_exec_all;

// RBX at the exec swap-in must be an entry of the batch array, a partner-path entry (side != my side) carrying a Deploy payload, with
// a canonical key whose origin is allowed for this machine. Anything else => violation (the command would hit the wrong pool).
static int p3_exec_lookup(uint64_t rbx, int *origin, char *why, size_t wn) {
    const char *w = "";
    uint8_t *batch = *(uint8_t **)(g_base + G_BATCH_RVA); int64_t bn = *(int64_t *)(g_base + G_BATCHN_RVA);
    if (!batch || rbx < (uint64_t)batch || ((rbx - (uint64_t)batch) & 31) || (int64_t)((rbx - (uint64_t)batch) >> 5) >= bn) {
        snprintf(why, wn, "RBX %p is not an entry of the batch array (data=%p n=%lld)", (void *)rbx, (void *)batch, (long long)bn); return 0; }
    uint8_t *e = (uint8_t *)rbx; unsigned side = e[8]; uint32_t key = *(uint32_t *)(e + 0xc);
    uint8_t *pl = *(uint8_t **)(e + 0x10); int64_t pn = *(int64_t *)(e + 0x18);
    if (pn < 0x1e || !pl || pl[0] != 0) { snprintf(why, wn, "entry payload is not a Deploy (len %lld)", (long long)pn); return 0; }
    unsigned ba9 = *(volatile uint8_t *)(g_base + G_BA9_RVA);
    if (!p3_exec_origin(g_p3.local, side, key, ba9, origin, &w)) { snprintf(why, wn, "%s (side=%u key=0x%08x ba9=%u)", w, side, key, ba9); return 0; }
    g_ex.origin = *origin; g_ex.side = side; g_ex.key = key; g_ex.kind = pl[1];
    g_ex.item = g_ex.kind < 22 ? (unsigned)*(g_base + G_KIND2ITEM_RVA + g_ex.kind) : 255u;
    return 1;
}
void p3c_swap_pre(uint64_t ret, uint64_t rbx) {
    __try {
        if (!g_p3.ready || g_p3.broken) return;
        int site = p3_site(ret), origin = -1;
        if (site == SITE_NONE) { p3_violation(&g_p3, "FUN_1402f0f30 called from unexpected return address rva 0x%x", (unsigned)(ret - (uint64_t)g_base)); return; }
        if (site == SITE_EXEC_IN) {
            char why[240];
            if (!p3_exec_lookup(rbx, &origin, why, sizeof why)) { p3_violation(&g_p3, "exec swap-in: %s", why); return; }
        }
        p3_swap_pre(&g_p3, site, origin);
    } __except (1) { logf_("EXCEPTION in p3c_swap_pre: pool3 substitution disabled"); g_p3.broken = 1; }
}
void p3c_swap_post(uint64_t ret, uint64_t rbx) {
    (void)rbx;
    __try {
        if (!g_p3.ready || g_p3.broken) return;
        int site = p3_site(ret);
        p3_swap_post(&g_p3, site);
        if (g_p3.broken) return;
        if (site == SITE_EXEC_IN) g_ex.before = g_ex.item < P3_NS ? *(float *)(g_base + SL_STOCK(0) + 4 * g_ex.item) : -1.f;   // mine slot now holds the origin's pool
        else if (site == SITE_EXEC_OUT) {
            float after = g_ex.item < P3_NS ? *(float *)(g_base + SL_STOCK(1) + 4 * g_ex.item) : -1.f;                             // partner slot holds it again
            g_n_exec_all++;
            if (g_n_exec_all <= 400 || (g_n_exec_all % 10) == 0)
                logf_("POOL3 EXEC origin=%s kind=%u item=%u pool=%s side=%u key=0x%08x stock %g -> %g (n=%llu)", pname(g_ex.origin), g_ex.kind, g_ex.item, pname(g_ex.origin), g_ex.side, g_ex.key,
                      (double)g_ex.before, (double)after, (unsigned long long)g_n_exec_all);
        }
    } __except (1) { logf_("EXCEPTION in p3c_swap_post: pool3 substitution disabled"); g_p3.broken = 1; }
}

// ---- control channel (127.0.0.1:27017, separate from every game stream): mode negotiation + P_g2 hashes from the guests ----
typedef struct { SOCKET s; FrameAsm in; int gidx; int sent_final; } CtlConn;
static CtlConn g_ctl[3];
static void ctl_send(SOCKET s, const uint8_t *f, uint32_t n) { uint8_t h[4]; wr32(h, n); o_send(s, (const char *)h, 4, 0); o_send(s, (const char *)f, (int)n, 0); }
static void ctl_close(CtlConn *c) {
    if (c->s == INVALID_SOCKET) return;
    o_closesocket(c->s);
    EnterCriticalSection(&g_rcs); if (c->gidx >= 1 && c->gidx <= 2) { g_neg.g[c->gidx].present = 0; if (c->gidx == 2) g_R.p3_g2_ok = 0; } LeaveCriticalSection(&g_rcs);
    logf_("POOL3 CTL: connection of guest %d closed", c->gidx);
    c->s = INVALID_SOCKET; c->gidx = 0; c->sent_final = 0; fa_reset(&c->in);
}
static void ctl_host_frame(CtlConn *c, const uint8_t *f, uint32_t n) {
    if (f[0] == K_P3_HELLO && n >= 8) {
        unsigned gi = f[1]; if (gi < 1 || gi > 2) { logf_("POOL3 CTL: hello with bad guest index %u ignored", gi); return; }
        EnterCriticalSection(&g_rcs);
        g_neg.g[gi].present = 1; g_neg.g[gi].want = f[2]; g_neg.g[gi].ok = f[3]; g_neg.g[gi].tag = rd32(f + 4); g_neg.g[gi].plan = n >= 9 ? f[8] : 0;
        if (gi == 2) g_R.p3_g2_ok = p3neg_peer_ok(&g_neg, 2);
        LeaveCriticalSection(&g_rcs);
        c->gidx = (int)gi; c->sent_final = 0;
        logf_("POOL3 CTL: guest %u hello want=%u verified=%u tag=%08x (host tag %08x) plan3=%u", gi, f[2], f[3], rd32(f + 4), P3_TAG, n >= 9 ? f[8] : 0);
        uint8_t m[3]; int fin = InterlockedCompareExchange(&g_p3_latched, 1, 1), mode = fin ? (int)InterlockedCompareExchange(&g_p3_mode, 1, 1) : 0;
        if (fin && mode && !p3neg_peer_ok(&g_neg, (int)gi)) { mode = 0; logf_("POOL3 CTL: mode is latched ON but guest %u does not agree (flag/verification/tag): it is told OFF and cannot take part consistently", gi); }
        uint32_t k = p3_enc_mode(m, fin, mode); ctl_send(c->s, m, k); if (fin) c->sent_final = 1;
    } else if (f[0] == K_P3_HASH && n >= 17 && c->gidx) {
        EnterCriticalSection(&g_rcs); relay_p3_note(&g_R, c->gidx, (int64_t)rd64(f + 1), rd64(f + 9)); LeaveCriticalSection(&g_rcs);
    } else if (f[0] == K_P3_FAULT && n >= 2) {
        logf_("POOL3 FAULT reported by guest %d: code %u (see that guest's log)", c->gidx, f[1]);
    }
}
static DWORD WINAPI ctl_host_thread(LPVOID unused) {
    (void)unused;
    WSADATA wd; WSAStartup(MAKEWORD(2, 2), &wd);
    for (int i = 0; i < 3; i++) { g_ctl[i].s = INVALID_SOCKET; g_ctl[i].gidx = 0; }
    SOCKET L = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(P3_CTL_PORT); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   // 127.0.0.1 ONLY
    if (L == INVALID_SOCKET || o_bind(L, (struct sockaddr *)&a, sizeof a) != 0 || o_listen(L, 4) != 0) { logf_("POOL3 CTL: cannot listen on 127.0.0.1:%d (err %d): guests cannot announce pool3 -> mode will be OFF", P3_CTL_PORT, WSAGetLastError()); return 1; }
    u_long nb = 1; ioctlsocket(L, FIONBIO, &nb);
    logf_("POOL3 CTL: listening on 127.0.0.1:%d (loopback only)", P3_CTL_PORT);
    for (;;) {
        SOCKET n = o_accept(L, NULL, NULL);
        if (n != INVALID_SOCKET) {
            int slot = -1; for (int i = 0; i < 3; i++) if (g_ctl[i].s == INVALID_SOCKET) { slot = i; break; }
            if (slot < 0) { o_closesocket(n); logf_("POOL3 CTL: too many connections: refused"); }
            else { ioctlsocket(n, FIONBIO, &nb); int one = 1; setsockopt(n, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one); g_ctl[slot].s = n; g_ctl[slot].gidx = 0; g_ctl[slot].sent_final = 0; fa_reset(&g_ctl[slot].in); logf_("POOL3 CTL: connection accepted (slot %d)", slot); }
        }
        for (int i = 0; i < 3; i++) {
            CtlConn *c = &g_ctl[i]; if (c->s == INVALID_SOCKET) continue;
            char buf[4096]; int r = o_recv(c->s, buf, sizeof buf, 0);
            if (r > 0) {
                fa_feed(&c->in, buf, (size_t)r);
                const uint8_t *f; uint32_t fl; int rr;
                while ((rr = fa_next(&c->in, &f, &fl)) == 1) if (fl >= 1) ctl_host_frame(c, f, fl);
                if (rr < 0) { logf_("POOL3 CTL: stream desync, closing"); ctl_close(c); continue; }
            } else if (r == 0 || WSAGetLastError() != WSAEWOULDBLOCK) { ctl_close(c); continue; }
            if (c->gidx && !c->sent_final && InterlockedCompareExchange(&g_p3_latched, 1, 1)) {
                uint8_t m[3]; int mode = (int)InterlockedCompareExchange(&g_p3_mode, 1, 1);
                if (mode && !p3neg_peer_ok(&g_neg, c->gidx)) mode = 0;
                uint32_t k = p3_enc_mode(m, 1, mode); ctl_send(c->s, m, k); c->sent_final = 1;
                logf_("POOL3 CTL: final mode %d announced to guest %d", mode, c->gidx);
            }
        }
        Sleep(4);
    }
}
// guest side: P_g2 hashes queued by the game thread, sent by the control thread
static CRITICAL_SECTION g_hq_cs; static struct { int64_t t; uint64_t h; } g_hq[256]; static unsigned g_hq_w, g_hq_r;
static DWORD WINAPI ctl_guest_thread(LPVOID unused) {
    (void)unused;
    WSADATA wd; WSAStartup(MAKEWORD(2, 2), &wd);
    for (;;) {
        while (!InterlockedCompareExchange(&g_gidx_known, 1, 1)) Sleep(100);
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(P3_CTL_PORT); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (s == INVALID_SOCKET || o_connect(s, (struct sockaddr *)&a, sizeof a) != 0) { if (s != INVALID_SOCKET) o_closesocket(s); Sleep(500); continue; }
        u_long nb = 1; ioctlsocket(s, FIONBIO, &nb); int one = 1; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
        uint8_t h[16]; uint32_t k = p3_enc_hello2(h, g_gidx, g_p3_flag, g_p3_verified, P3_TAG, g_plan3_flag); ctl_send(s, h, k);
        EnterCriticalSection(&g_hq_cs); g_hq_r = g_hq_w; LeaveCriticalSection(&g_hq_cs);
        InterlockedExchange(&g_ctl_connected, 1);
        logf_("POOL3 CTL: connected to the host control channel as guest %u (want=%d verified=%d plan3=%d)", g_gidx, g_p3_flag, g_p3_verified, g_plan3_flag);
        FrameAsm in; memset(&in, 0, sizeof in); int dead = 0;
        while (!dead) {
            char buf[512]; int r = o_recv(s, buf, sizeof buf, 0);
            if (r > 0) {
                fa_feed(&in, buf, (size_t)r); const uint8_t *f; uint32_t fl; int rr;
                while ((rr = fa_next(&in, &f, &fl)) == 1) if (fl >= 3 && f[0] == K_P3_MODE) {
                    InterlockedExchange(&g_mode_val, f[2]); if (f[1]) InterlockedExchange(&g_mode_final, 1);
                    logf_("POOL3 CTL: host announced mode=%u final=%u", f[2], f[1]);
                }
            } else if (r == 0 || WSAGetLastError() != WSAEWOULDBLOCK) dead = 1;
            for (;;) {
                int64_t t = 0; uint64_t hh = 0; int have = 0;
                EnterCriticalSection(&g_hq_cs); if (g_hq_r != g_hq_w) { t = g_hq[g_hq_r & 255].t; hh = g_hq[g_hq_r & 255].h; g_hq_r++; have = 1; } LeaveCriticalSection(&g_hq_cs);
                if (!have) break;
                uint8_t m[17]; uint32_t n = p3_enc_hash(m, t, hh); ctl_send(s, m, n);
            }
            Sleep(4);
        }
        InterlockedExchange(&g_ctl_connected, 0);
        o_closesocket(s); logf_("POOL3 CTL: host control channel lost; reconnecting");
        Sleep(500);
    }
}

// ---- session mode: latched at the first battle Start ----
static void p3_latch_mode(void) {
    char why[300]; int mode = 0;
    if (g_role == ROLE_HOST) {
        for (int w = 0; w < 300; w++) {    // give guests up to 3 s to announce themselves on the control channel
            EnterCriticalSection(&g_rcs);
            int s1 = g_s1 != INVALID_SOCKET, g2 = g_R.g2_joined;
            int ready = (!s1 || g_neg.g[1].present) && (!g2 || g_neg.g[2].present);
            LeaveCriticalSection(&g_rcs);
            if (ready) break;
            Sleep(10);
        }
        EnterCriticalSection(&g_rcs);
        g_neg.host_want = g_p3_flag; g_neg.host_ok = g_p3_verified; g_neg.tag = P3_TAG;
        mode = p3neg_decide(&g_neg, g_s1 != INVALID_SOCKET, g_R.g2_joined, why, sizeof why);
        g_R.p3_on = mode; g_R.p3_g2_ok = p3neg_peer_ok(&g_neg, 2);
        LeaveCriticalSection(&g_rcs);
    } else {
        if (!InterlockedCompareExchange(&g_ctl_connected, 1, 1)) snprintf(why, sizeof why, "no control channel to the host (host has pool3 off / older DLL / not reachable)");
        else {
            for (int w = 0; w < 300 && !InterlockedCompareExchange(&g_mode_final, 1, 1); w++) Sleep(10);
            if (!InterlockedCompareExchange(&g_mode_final, 1, 1)) snprintf(why, sizeof why, "the host did not announce a final mode within 3 s");
            else { mode = InterlockedCompareExchange(&g_mode_val, 1, 1) == 1; snprintf(why, sizeof why, mode ? "host and this guest agree (guest %u)" : "host decided OFF (see host log for the reason)", g_gidx); }
        }
    }
    InterlockedExchange(&g_p3_mode, mode); InterlockedExchange(&g_p3_latched, 1);
    logf_("POOL3 %s (%s)%s", mode ? "enabled" : "disabled", why, mode ? "" : ": stage 4 behaviour (shared guest pool) on this machine");
}
// the game's own Start-formula inputs (config tables), read from the running game: see plan3.h p3_stock_from_levels
static void p3_read_cfg(P3Cfg *c) {
    memset(c, 0, sizeof *c);
    c->police = *(volatile int64_t *)(g_base + 0x6af9a0);
    c->one = *(volatile float *)(g_base + 0x60bbd8);
    memcpy(c->cooldown, g_base + 0x6b0510, sizeof c->cooldown);
    memcpy(c->charges, g_base + 0x6b05f8, sizeof c->charges);
    const uint8_t *T = g_base + 0x60b74c;
    c->i2s[0] = 8; for (int k = 1; k < PL_N; k++) c->i2s[k] = T[k - 1];
    c->cheat = *(volatile uint8_t *)(g_base + 0x6d5608) != 0;
}
static void plan3_lv_str(const int64_t *lv, char *b, size_t n) { int k = 0; b[0] = 0; for (int i = 0; i < PL_N; i++) k += snprintf(b + k, n - k, "%s%d=%lld", i ? "," : "", i, (long long)lv[i]); }
static void p3_after_start(void) {
    if (!InterlockedCompareExchange(&g_p3_latched, 1, 1)) p3_latch_mode();
    if (!InterlockedCompareExchange(&g_p3_mode, 1, 1)) return;
    static int tested;
    if (!tested) {
        char why[200];
        if (!p3_swap_selftest(why, sizeof why)) { logf_("POOL3 INVARIANT VIOLATION: swap self-test failed: %s -> pool3 NOT active on this machine (it will desync from pool3 machines)", why); g_p3.broken = 1; g_p3.ready = 0; tested = -1; return; }
        tested = 1; logf_("POOL3 swap self-test passed: FUN_1402f0f30 footprint == the four field pairs of the pool image, swap twice == identity");
    }
    if (tested < 0) return;
    int local = g_role == ROLE_HOST ? POOL_H : (g_gidx == 2 ? POOL_G2 : POOL_G1);
    if (g_plan3_flag) {
        P3G2Spec spec; P3Cfg cfg; memset(&spec, 0, sizeof spec); p3_read_cfg(&cfg); spec.cfg = &cfg;
        if (g_role == ROLE_HOST) { spec.use = g_fz_frame_ok && g_fz_mode; memcpy(spec.lv, g_fz_lv, sizeof spec.lv); }
        else { spec.use = g_rx.slo_have && g_rx.slo_mode; memcpy(spec.lv, g_rx.slo_lv, sizeof spec.lv);
               logf_("PLAN3 G2 loadout at Start: the host's LOADOUT frame %s", g_rx.slo_have ? (g_rx.slo_mode ? "says: G2 loadout = levels" : "says: none (copy the Guest seat)") : "was ABSENT (none: copy the Guest seat)"); }
        p3_init2(&g_p3, local, &spec);
        char lb[500]; plan3_lv_str(g_p3.stor[POOL_G2].loadout, lb, sizeof lb);
        logf_("PLAN3 G2 loadout at Start: I am %s; P_g2 source = %s; P_g2 loadout levels{%s}", pname(local), g_p3.g2_src ? "G2's own loadout (the game's Start formula)" : "copy of the Guest seat (G1's loadout)", lb);
    } else p3_init(&g_p3, local);
    logf_("POOL3 INIT at Start: I am %s (mine slot = %s); P_g2 = %s", pname(local), pname(local), g_p3.g2_src ? "built from G2's own loadout (stage 6)" : "exact copy of the Guest seat's fresh pool");
    p3_log_pools("INIT");
}
// ---- stage 7: the battle ability bar must show the LOCAL player's own abilities (bar7.h, analysis\bar-slot.md) ----
#define RVA_BARFN 0x8BB20            // FUN_14008bb20: reconcile the 7-slot battle bar (0x6b7dd7) with the mine loadout levels (0x6b7b38)
#define G_BAR_RVA 0x6b7dd7
#define G_ITEM2TOOL_RVA 0x60b0c0     // Loadout_Item -> main.Tool
static void bar_rd_lv(void *ud, int64_t *o) { (void)ud; memcpy(o, g_base + SL_LOADOUT(0), BAR7_LV * 8); }
static void bar_wr_lv(void *ud, const int64_t *i) { (void)ud; memcpy(g_base + SL_LOADOUT(0), i, BAR7_LV * 8); }
static void bar_reconcile(void *ud) { (void)ud; ((void (*)(void))(g_base + RVA_BARFN))(); }
static int g_barfix_on = 1;          // ZAR_BARFIX=0 switches the repair off (the BAR log lines stay)
static int bar_code_ok(void) {       // the exact bytes of FUN_14008bb20's first 0x120 bytes (FNV-64 of game-copy\zombies-arent-real.exe, computed offline)
    static int state;                // 0 unknown, 1 ok, -1 mismatch
    if (!state) { uint64_t h = 0; __try { h = fnv64(g_base + RVA_BARFN, 0x120); } __except (1) { h = 0; }
        state = h == 0x8C3EDE7193D93BC4ULL ? 1 : -1;
        if (state < 0) logf_("BAR fix DISABLED: FUN_14008bb20 differs from the build this was written for (fnv %016llx)", (unsigned long long)h); }
    return state > 0;
}
static void bar_log(const char *role, const char *extra) {
    uint8_t slots[BAR7_SLOTS], i2t[BAR7_LV], i2s[BAR7_LV]; int64_t lv[BAR7_LV]; float st[P3_NS]; char b[900];
    memcpy(slots, g_base + G_BAR_RVA, sizeof slots); memcpy(i2t, g_base + G_ITEM2TOOL_RVA, sizeof i2t); bar_rd_lv(NULL, lv);
    memcpy(st, g_base + SL_STOCK(0), sizeof st); i2s[0] = 8; for (int k = 1; k < BAR7_LV; k++) i2s[k] = g_base[0x60b74c + k - 1];
    bar7_fmt(b, sizeof b, role, slots, lv, i2t, i2s, st, P3_NS);
    logf_("%s%s%s", b, extra && extra[0] ? " " : "", extra ? extra : "");
}
static void bar_after_start(const int64_t pre[BAR7_LV]) {
    const char *role = g_role == ROLE_HOST ? "host" : g_role == ROLE_GUEST ? (g_gidx == 2 ? "g2" : "g1") : "passive";
    int64_t cur[BAR7_LV]; bar_rd_lv(NULL, cur);
    if (memcmp(cur, pre, sizeof cur)) {                       // the pool install changed the mine levels: the game built the bar from the OTHER levels
        char lb[500], lp[500]; plan3_lv_str(pre, lp, sizeof lp); plan3_lv_str(cur, lb, sizeof lb);
        bar_log(role, "(the bar the game's own Start built, before the repair)");
        logf_("BAR %s: mine loadout levels changed by the pool install: game's Start used levels{%s}; now levels{%s}", role, lp, lb);
        if (!g_barfix_on) { logf_("BAR fix is OFF (ZAR_BARFIX=0)"); }
        else if (!bar_code_ok()) { }
        else {
            Bar7Env e; e.ud = NULL; e.rd_lv = bar_rd_lv; e.wr_lv = bar_wr_lv; e.reconcile = bar_reconcile;
            int r = bar7_fix(&e, pre);
            logf_("BAR %s: repair %s", role, r == 0 ? "not needed" : r == 1 ? "done (the game's own bar reconcile FUN_14008bb20 re-run on the final mine levels)" : "done; the reconcile zeroed a level (bar full), the levels were put back so the pool image is unchanged");
        }
    }
    bar_log(role, "");
}
static void hk_start(uint64_t id, void *payload, void *ctx) {
    p3_reset(&g_p3);
    if (g_role == ROLE_HOST && g_plan3_flag) {      // freeze G2's loadout decision now: the Start frame to the guests may be written before or after this function returns
        EnterCriticalSection(&g_rcs);
        __try { g_fz_frame_ok = relay_fz_take(&g_R, &g_fz_mode, g_fz_lv); } __except (1) { g_fz_frame_ok = 0; g_fz_mode = 0; logf_("EXCEPTION in relay_fz_take: G2 loadout decision = none"); }
        LeaveCriticalSection(&g_rcs);
    }
    o_start(id, payload, ctx);
    int64_t bar_pre[BAR7_LV]; int bar_have = 0;
    __try { bar_rd_lv(NULL, bar_pre); bar_have = 1; } __except (1) { }
    __try { p3_after_start(); } __except (1) { logf_("EXCEPTION in pool3 Start post-processing: pool3 off"); g_p3.broken = 1; g_p3.ready = 0; }
    if (bar_have) __try { bar_after_start(bar_pre); } __except (1) { logf_("EXCEPTION in the BAR post-processing (bar left as the game built it)"); }
}
static void hk_myhash(void *ctx) {
    int on = g_p3.ready && !g_p3.broken;
    if (on) __try { p3_hash_pre(&g_p3); } __except (1) { logf_("EXCEPTION in p3_hash_pre"); g_p3.broken = 1; }
    o_myhash(ctx);
    if (on && g_p3.hash_open) __try {
        int64_t tick = *(volatile int64_t *)(g_base + G_TICKNO_RVA);
        uint64_t h2 = p3_pool_hash(&g_p3, POOL_G2), hh = p3_pool_hash(&g_p3, POOL_H), h1 = p3_pool_hash(&g_p3, POOL_G1);
        p3_hash_post(&g_p3);
        g_n_hash_p3++;
        if (g_role == ROLE_HOST) { EnterCriticalSection(&g_rcs); relay_p3_note(&g_R, 0, tick, h2); LeaveCriticalSection(&g_rcs); }
        else { EnterCriticalSection(&g_hq_cs); g_hq[g_hq_w & 255].t = tick; g_hq[g_hq_w & 255].h = h2; g_hq_w++; LeaveCriticalSection(&g_hq_cs); }
        if (g_n_hash_p3 <= 5 || (g_n_hash_p3 % 20) == 0)
            logf_("POOL3 HASH tick=%lld p_g2=%016llx (p_host=%016llx p_g1=%016llx) canonical pair presented; swaps=%llu places=%llu third-pool ticks=%llu exec h/g1/g2=%llu/%llu/%llu",
                  (long long)tick, (unsigned long long)h2, (unsigned long long)hh, (unsigned long long)h1, (unsigned long long)g_p3.n_swap, (unsigned long long)g_p3.n_place,
                  (unsigned long long)g_p3.n_tick_third, (unsigned long long)g_p3.n_exec[0], (unsigned long long)g_p3.n_exec[1], (unsigned long long)g_p3.n_exec[2]);
    } __except (1) { logf_("EXCEPTION in hk_myhash post-processing"); g_p3.broken = 1; }
}


static DWORD WINAPI init_thread(LPVOID unused) {
    (void)unused;
    wchar_t dll[MAX_PATH], dir[MAX_PATH], exe[MAX_PATH];
    GetModuleFileNameW(g_self, dll, MAX_PATH);
    wcscpy(dir, dll);
    wchar_t *sl = wcsrchr(dir, L'\\'); if (sl) *sl = 0;
    wcscat(dir, L"\\logs");
#ifdef PROXY_DBGHELP
    wcscpy(dir, L"stage7\\logs");  // not the game's own logs folder
#endif
    CreateDirectoryW(dir, NULL);
    wchar_t path[MAX_PATH];
    swprintf(path, MAX_PATH, L"%ls\\zarhook-%lu.log", dir, GetCurrentProcessId());
    g_log = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    InitializeCriticalSection(&g_cs);
    InterlockedExchange(&g_ready, 1);
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    char exe8[MAX_PATH * 3], cmd8[4096];
    WideCharToMultiByte(CP_UTF8, 0, exe, -1, exe8, sizeof exe8, NULL, NULL);
    WideCharToMultiByte(CP_UTF8, 0, GetCommandLineW(), -1, cmd8, sizeof cmd8, NULL, NULL);
    logf_("zarhook stage7 (pool3 + plan3 capable; stage 4 behaviour unless ZAR_POOL3=1; stage 5 behaviour unless ZAR_PLAN3=1) loaded pid=%lu exe=%s", GetCurrentProcessId(), exe8);
    logf_("cmdline=%s", cmd8);
    logf_("image base=%p", (void *)GetModuleHandleW(NULL));
    {   char rb[32] = {0}; GetEnvironmentVariableA("ZAR_ROLE", rb, sizeof rb - 1);
        if (!_stricmp(rb, "host")) g_role = ROLE_HOST;
        else if (!_stricmp(rb, "guest") || !_stricmp(rb, "guest2") || !_stricmp(rb, "guest1")) g_role = ROLE_GUEST;
        else g_role = ROLE_PASSIVE;
        logf_("ZAR_ROLE=%s -> role %s", rb[0] ? rb : "(unset)", g_role == ROLE_HOST ? "host (relay)" : g_role == ROLE_GUEST ? "guest (guest 1 or guest 2, decided by the peer port)" : "passive"); }
    {   char lb[64] = {0}; GetEnvironmentVariableA("ZAR_LABEL", lb, sizeof lb - 1);
        const char *l = lb[0] ? lb : (g_role == ROLE_HOST ? "HOST" : g_role == ROLE_GUEST ? "GUEST" : "");
        if (*l) { swprintf(g_suffix, 96, L" [%hs]", l); HANDLE lt = CreateThread(NULL, 0, label_thread, NULL, 0, NULL); if (lt) CloseHandle(lt); } }
    g_base = (unsigned char *)GetModuleHandleW(NULL);
    InitializeCriticalSection(&g_rcs);
    relay_init(&g_R, NULL, NULL, relay_log);
    hio_init(&g_hio, &g_R, NULL, s1_real_recv, s1_real_send, g2_emit);
    int sig_link = scan_signature(LINK_SEND_SIG_NAME, LINK_SEND_SIG, LINK_SEND_RVA);
    (void)sig_link;
    int sig_cmd = (g_role != ROLE_PASSIVE) ? scan_signature("lockstep_remote_cmd", CMD_SIG, CMD_RVA) : 0;
    int sig_stamp = (g_role == ROLE_GUEST) ? scan_signature("lockstep_stamp", STAMP_SIG, STAMP_RVA) : 0;
    {   // stage 5: pool3 flag + runtime verification of every code window the logic assumes
        char pb[8] = {0}; GetEnvironmentVariableA("ZAR_POOL3", pb, sizeof pb - 1);
        InitializeCriticalSection(&g_hq_cs);
        P3Env ev = { NULL, env_rd, env_wr, env_swap, env_tick, env_log }; g_p3.env = ev;
        g_p3_flag = pb[0] == '1' && g_role != ROLE_PASSIVE;
        {   char sb[8] = {0}; GetEnvironmentVariableA("ZAR_POOL3_STRICT", sb, sizeof sb - 1); g_p3.lenient = sb[0] == '0'; if (g_p3_flag) logf_("POOL3 strict=%d (ZAR_POOL3_STRICT=%s): %s", !g_p3.lenient, sb[0] ? sb : "(unset, default 1)", !g_p3.lenient ? "a failed image comparison disables substitution" : "a failed image comparison is logged with a diff and substitution continues; structural violations still disable"); }
        if (pb[0] == '1' && g_role == ROLE_PASSIVE) logf_("POOL3 disabled (ZAR_POOL3=1 but ZAR_ROLE is unset/passive)");
        else if (!g_p3_flag) logf_("POOL3 disabled (ZAR_POOL3 is not 1): stage 4 behaviour, no pool3 hook is installed");
        else {
            char why[400];
            if (!sig_cmd || (g_role == ROLE_GUEST && !sig_stamp)) { snprintf(why, sizeof why, "the stage 4 hooks (lockstep_remote_cmd%s) did not verify", g_role == ROLE_GUEST ? "/lockstep_stamp" : ""); g_p3_verified = 0; }
            else g_p3_verified = p3_verify(why, sizeof why);
            if (!g_p3_verified) { logf_("POOL3 disabled (%s)", why); InterlockedExchange(&g_p3_mode, 0); InterlockedExchange(&g_p3_latched, 1); }
            else logf_("POOL3 runtime verification passed: ZAR_POOL3=1, role %s", g_role == ROLE_HOST ? "host" : "guest");
        }
    }

    {   char bb[8] = {0}; GetEnvironmentVariableA("ZAR_BARFIX", bb, sizeof bb - 1); g_barfix_on = bb[0] != '0';
        if (g_p3_flag) logf_("BAR fix (stage 7): %s (ZAR_BARFIX=%s); a 'BAR local=..' line is logged at every battle Start", g_barfix_on ? "ON" : "OFF", bb[0] ? bb : "(unset, default on)"); }
    {   // stage 6: ZAR_PLAN3 (G2 takes part in planning). Off = exactly stage 5.
        char pb[8] = {0}; GetEnvironmentVariableA("ZAR_PLAN3", pb, sizeof pb - 1);
        g_plan3_flag = pb[0] == '1' && g_role != ROLE_PASSIVE;
        if (pb[0] == '1' && g_role == ROLE_PASSIVE) logf_("PLAN3 disabled (ZAR_PLAN3=1 but ZAR_ROLE is unset/passive)");
        else if (!g_plan3_flag) logf_("PLAN3 disabled (ZAR_PLAN3 is not 1): stage 5 behaviour in planning (G2's Plan_Edit frames are dropped, its loadout is ignored)");
        else logf_("PLAN3 flag is ON (role %s): G2 planning edits, merged edit counters, Ready gating%s; the separate G2 loadout needs pool3 on all three machines (ZAR_POOL3=%d, verified=%d here)", g_role == ROLE_HOST ? "host" : "guest", g_role == ROLE_HOST ? "" : " (host side)", g_p3_flag, g_p3_verified);
        if (g_role == ROLE_HOST) { g_neg.host_plan = g_plan3_flag; g_neg.host_want = g_p3_flag; g_neg.host_ok = g_p3_verified; g_neg.tag = P3_TAG; g_R.neg = &g_neg; if (g_plan3_flag) g_R.dumpf = plan_dump_cb; }
    }
    HMODULE ws = LoadLibraryA("ws2_32.dll");
    if (!ws) { logf_("ws2_32.dll not loadable"); return 1; }
    MH_STATUS st = MH_Initialize();
    logf_("MH_Initialize=%s", MH_StatusToString(st));
#define H(n) hook_one(ws, #n, (void *)h_##n, (void **)&o_##n)
    H(send); H(recv); H(sendto); H(recvfrom); H(WSASend); H(WSARecv);
    H(connect); H(WSAConnect); H(accept); H(bind); H(listen); H(closesocket);
    int cmd_hooked = 0, stamp_hooked = 0;
    if (g_role != ROLE_PASSIVE) {
        if (sig_cmd) {
            st = MH_CreateHook((LPVOID)(g_base + CMD_RVA), (LPVOID)hk_cmd, (LPVOID *)&o_cmd);
            logf_("hook lockstep_remote_cmd @ base+0x%x: create=%s", CMD_RVA, MH_StatusToString(st)); cmd_hooked = st == MH_OK;
        } else logf_("lockstep_remote_cmd hook REFUSED: signature did not match exactly once at base+0x%x", CMD_RVA);
    }
    if (g_role == ROLE_GUEST) {
        if (sig_stamp) {
            st = MH_CreateHook((LPVOID)(g_base + STAMP_RVA), (LPVOID)hk_stamp, (LPVOID *)&o_stamp);
            logf_("hook lockstep_stamp @ base+0x%x: create=%s", STAMP_RVA, MH_StatusToString(st)); stamp_hooked = st == MH_OK;
        } else logf_("lockstep_stamp hook REFUSED: signature did not match exactly once at base+0x%x (own commands will not get canonical keys)", STAMP_RVA);
    }
    if (g_p3_flag && g_p3_verified) {
        MH_STATUS s1 = MH_CreateHook((LPVOID)(g_base + RVA_SWAP), (LPVOID)p3_swap_detour, (LPVOID *)&g_p3_orig_swap);
        MH_STATUS s2 = MH_CreateHook((LPVOID)(g_base + RVA_START), (LPVOID)hk_start, (LPVOID *)&o_start);
        MH_STATUS s3 = MH_CreateHook((LPVOID)(g_base + RVA_MYHASH), (LPVOID)hk_myhash, (LPVOID *)&o_myhash);
        logf_("POOL3 hooks: swap FUN_1402f0f30=%s start FUN_1402e62b0=%s lockstep_my_hash=%s", MH_StatusToString(s1), MH_StatusToString(s2), MH_StatusToString(s3));
        if (s1 != MH_OK || s2 != MH_OK || s3 != MH_OK) {
            if (s1 == MH_OK) MH_RemoveHook((LPVOID)(g_base + RVA_SWAP)); if (s2 == MH_OK) MH_RemoveHook((LPVOID)(g_base + RVA_START)); if (s3 == MH_OK) MH_RemoveHook((LPVOID)(g_base + RVA_MYHASH));
            g_p3_verified = 0; InterlockedExchange(&g_p3_mode, 0); InterlockedExchange(&g_p3_latched, 1);
            logf_("POOL3 disabled (could not create all hooks): stage 4 behaviour");
        }
    }
    st = MH_EnableHook(MH_ALL_HOOKS);
    logf_("MH_EnableHook(all)=%s", MH_StatusToString(st));
    logf_("link_send hook: not installed (params unknown; passive only)");
    if (g_role == ROLE_HOST) {
        char nm[8] = {0}; GetEnvironmentVariableA("ZAR_NO_MERGE", nm, sizeof nm - 1);
        g_R.allow_merge = cmd_hooked && st == MH_OK && nm[0] != '1';
        logf_("host: merging of guest 2 into battles %s (remote_cmd hook %s%s)", g_R.allow_merge ? "ALLOWED" : "DISABLED: guest 2 can only spectate", cmd_hooked ? "ok" : "NOT installed", nm[0] == '1' ? ", ZAR_NO_MERGE=1" : "");
        HANDLE th = CreateThread(NULL, 0, g2_worker, NULL, 0, NULL); if (th) CloseHandle(th);
    }
    if (g_p3_flag || g_plan3_flag) {   // control channel: host listens, guests connect (always, so the host can tell "agrees" from "absent"/"disagrees")
        HANDLE th = CreateThread(NULL, 0, g_role == ROLE_HOST ? ctl_host_thread : ctl_guest_thread, NULL, 0, NULL); if (th) CloseHandle(th);
        logf_("POOL3 flag is ON: hooks %s; mode is negotiated and latched at the first battle Start", g_p3_verified ? "installed" : "NOT installed");
    }
    if (g_role == ROLE_GUEST && (!cmd_hooked || !stamp_hooked)) logf_("WARNING guest: remote_cmd hooked=%d stamp hooked=%d - a three-player battle needs both", cmd_hooked, stamp_hooked);
    {   // tell zarlaunch hooks are live (it keeps the game suspended until then)
        wchar_t nm[64]; swprintf(nm, 64, L"Local\\zarhook_ready_%lu", GetCurrentProcessId());
        HANDLE ev = OpenEventW(EVENT_MODIFY_STATE, FALSE, nm);
        if (ev) { SetEvent(ev); CloseHandle(ev); }
    }
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID res) {
    (void)res;
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = h;
        DisableThreadLibraryCalls(h);
        HANDLE t = CreateThread(NULL, 0, init_thread, NULL, 0, NULL);  // avoid work under loader lock
        if (t) CloseHandle(t);
    }
    return TRUE;
}

#ifdef PROXY_DBGHELP
// Proxy for dbghelp.dll: the game imports only MiniDumpWriteDump. Forward to the real one in System32 (lazy).
static FARPROC g_mdwd;
__declspec(dllexport) BOOL WINAPI MiniDumpWriteDump(HANDLE p, DWORD id, HANDLE f, int type, void *a, void *b, void *c) {
    if (!g_mdwd) {
        wchar_t path[MAX_PATH + 16];
        UINT n = GetSystemDirectoryW(path, MAX_PATH);
        wcscpy(path + n, L"\\dbghelp.dll");
        HMODULE m = LoadLibraryW(path);
        if (m) g_mdwd = GetProcAddress(m, "MiniDumpWriteDump");
    }
    if (!g_mdwd) { SetLastError(ERROR_PROC_NOT_FOUND); return FALSE; }
    return ((BOOL (WINAPI *)(HANDLE, DWORD, HANDLE, int, void *, void *, void *))g_mdwd)(p, id, f, type, a, b, c);
}
#endif
