// zarhook.dll (stage 3) - Winsock logger + in-process spectator relay for the zombies-arent-real co-op experiment.
// ZAR_ROLE: unset/passive = log only (every hook calls the original unchanged);
//           host   = additionally mirrors the host<->G1 session to a spectator (G2) on 127.0.0.1:27016;
//           guest2 = spectator client: whole-frame recv + foreign-command side fix-up (hooks lockstep_remote_cmd).
// Nothing from G2 is ever passed to the host game; the host game's view of G1 is never altered.
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "MinHook.h"
#include "relay.h"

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
// stage 3: roles, relay (host) and spectator client (guest2)
// =====================================================================================
#define G2_PORT 27016
#define CMD_RVA 0x83920
#define G_MYSIDE_RVA 0x6c7c60
#define G_QDATA_RVA 0x6c7c90
#define G_QCOUNT_RVA 0x6c7c98
// from stage1\functions.csv (lockstep_remote_cmd)
static const char *CMD_SIG = "41 57 41 56 41 55 41 54 56 57 55 53 48 83 EC 58 48 3B 0D ?? ?? ?? ?? 0F 8E 26 01 00 00 89 D6 3B";
static const char *LINK_SEND_SIG_NAME = "link_send";

enum { ROLE_PASSIVE = 0, ROLE_HOST = 1, ROLE_GUEST2 = 2 };
static int g_role = ROLE_PASSIVE;
static unsigned char *g_base;

// host role
static CRITICAL_SECTION g_rcs;                 // one lock: relay state + every write to S2
static Relay g_R;
static volatile SOCKET g_s1 = INVALID_SOCKET;  // the game's accepted socket (host<->G1)
static SOCKET g_g2s = INVALID_SOCKET;          // S2 (G2 connection), guarded by g_rcs
static RBuf g_g2out; static size_t g_g2pos;    // pending bytes to S2 (whole frames appended under g_rcs)
static volatile int g_g2dead;

// guest2 role
static G2Rx g_rx;
static SOCKET g_rxsock = INVALID_SOCKET;
static void (*o_cmd)(int64_t, int32_t, void *, void *);
static uint64_t g_fixups, g_foreign_rejected;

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
// relay emit callback: caller holds g_rcs; a frame (length prefix + kind + body) is appended in one piece
static void g2_emit(void *ud, const uint8_t *f, uint32_t n) {
    (void)ud;
    if (g_g2s == INVALID_SOCKET || g_g2dead) return;
    uint8_t h[4]; wr32(h, n);
    rb_add(&g_g2out, h, 4); rb_add(&g_g2out, f, n);
    if (g_g2out.len - g_g2pos > (8u << 20)) { g_g2dead = 1; logf_("G2 output backlog > 8MB: dropping G2 (host game is unaffected)"); return; }
    g2_flush_locked();
}
// host-role taps. They only READ the buffers; the game's own calls are never altered.
static void tap_host_send(const char *b, int r) {
    EnterCriticalSection(&g_rcs);
    __try { relay_feed_host_out(&g_R, b, (size_t)r); g2_flush_locked(); } __except (1) { logf_("EXCEPTION in relay_feed_host_out"); g_g2dead = 1; }
    LeaveCriticalSection(&g_rcs);
}
static void tap_g1_recv(const char *b, int r) {
    EnterCriticalSection(&g_rcs);
    __try { relay_feed_g1_in(&g_R, b, (size_t)r); g2_flush_locked(); } __except (1) { logf_("EXCEPTION in relay_feed_g1_in"); g_g2dead = 1; }
    LeaveCriticalSection(&g_rcs);
}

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
        EnterCriticalSection(&g_rcs); c = g_g2s; LeaveCriticalSection(&g_rcs);
        if (c == INVALID_SOCKET) {
            SOCKET n = o_accept(L, NULL, NULL);
            if (n == INVALID_SOCKET) { Sleep(20); continue; }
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
            if (r > 0) { __try { relay_feed_g2_in(&g_R, buf, (size_t)r); } __except (1) { logf_("EXCEPTION in relay_feed_g2_in"); g_g2dead = 1; } }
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
            logf_("G2 relay: G2 connection closed (hashcheck so far: match=%ld mismatch=%ld)", g_R.match, g_R.mismatch);
        }
        LeaveCriticalSection(&g_rcs);
    }
}

static void host_s1_up(SOCKET s) {
    EnterCriticalSection(&g_rcs);
    g_s1 = s; relay_s1_reset(&g_R);
    LeaveCriticalSection(&g_rcs);
    logf_("RELAY: S1 (host<->guest1) = socket %llu", (unsigned long long)s);
}
static void host_s1_down(void) {
    EnterCriticalSection(&g_rcs);
    g_s1 = INVALID_SOCKET; relay_s1_reset(&g_R);
    if (g_g2s != INVALID_SOCKET) { g_g2dead = 1; logf_("RELAY: S1 closed: G2 will be dropped (hashcheck match=%ld mismatch=%ld)", g_R.match, g_R.mismatch); }
    LeaveCriticalSection(&g_rcs);
}

// guest2: is s the game's connection to 127.0.0.1:27016 ?
static int is_rx_sock(SOCKET s) {
    if (g_rxsock != INVALID_SOCKET) return s == g_rxsock;
    struct sockaddr_in a; int l = sizeof a;
    if (getpeername(s, (struct sockaddr *)&a, &l) == 0 && a.sin_family == AF_INET && a.sin_port == htons(G2_PORT) && a.sin_addr.s_addr == htonl(INADDR_LOOPBACK)) {
        g_rxsock = s; memset(&g_rx, 0, sizeof g_rx); g_rx.logf = logf_;
        logf_("G2RX: game socket %llu is the connection to 127.0.0.1:%d: whole-frame recv + foreign-bit handling active", (unsigned long long)s, G2_PORT);
        return 1;
    }
    return 0;
}

// hook on lockstep_remote_cmd: same four arguments, same (void) return
static void hk_cmd(int64_t tick, int32_t seq, void *payload, void *ctx) {
    int64_t before = -1, after = -1;
    __try { before = *(volatile int64_t *)(g_base + G_QCOUNT_RVA); } __except (1) {}
    o_cmd(tick, seq, payload, ctx);
    __try {
        after = *(volatile int64_t *)(g_base + G_QCOUNT_RVA);
        if (g2rx_is_foreign(&g_rx, tick, seq)) {
            if (after == before + 1) {
                uint8_t *q = *(uint8_t **)(g_base + G_QDATA_RVA);
                uint8_t *e = q + (size_t)before * 32;
                uint8_t mine = *(volatile uint8_t *)(g_base + G_MYSIDE_RVA);
                int64_t et = *(int64_t *)e; int32_t es = *(int32_t *)(e + 0xc); uint8_t old = e[8];
                if (et == tick && es == seq) {
                    e[8] = mine; g_fixups++;
                    logf_("FIXUP foreign cmd tick=%lld seq=%d: queue entry side %u -> %u (my_side) [queue count %lld, fixups=%llu]", (long long)tick, seq, old, mine, (long long)after, (unsigned long long)g_fixups);
                } else logf_("FIXUP-SKIPPED tick=%lld seq=%d: new queue entry has tick=%lld seq=%d", (long long)tick, seq, (long long)et, es);
            } else { g_foreign_rejected++; logf_("FOREIGN cmd tick=%lld seq=%d was NOT queued by the game (count %lld -> %lld): rejected (broken-link flag?)", (long long)tick, seq, (long long)before, (long long)after); }
        }
    } __except (1) { logf_("EXCEPTION in hk_cmd post-processing"); }
}

// guest2: hand the game only whole frames (bit 31 of Cmd seq cleared, foreign (tick,seq) remembered)
static int g2_recv_pending_eof, g2_recv_pending_err;
// Mirrors what the game does for a Menu_Off of side X (decompiled 2B3960 case 0x15 / local close path in 2D02D0):
//   e08[X] = max(e08[X], tick); e00[X] = 0     (e08 = per-side released-through tick i64[2] @0x6c7e08, e00 = per-side hold flag u8[2] @0x6c7e00)
// The game's own handler hard-wires X = the OTHER side; G1's hold belongs to OUR side (shared Guest seat), so we write X = my_side.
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
static int g2_recv(SOCKET s, char *b, int len) {
    { int64_t mt; while (g2rx_pop_action(&g_rx, &mt)) apply_guest_menu_off(mt); }
    int n = g2rx_take(&g_rx, (uint8_t *)b, len);
    if (n == 0) {
        static char tmp[16384];
        int r = o_recv(s, tmp, sizeof tmp, 0), e = WSAGetLastError();
        if (r > 0) { g2rx_feed(&g_rx, tmp, (size_t)r); n = g2rx_take(&g_rx, (uint8_t *)b, len); }
        else if (r == 0) g2_recv_pending_eof = 1;
        else if (e != WSAEWOULDBLOCK) g2_recv_pending_err = e;
        if (n == 0) {
            if (g2_recv_pending_eof) { logf_("G2RX: connection closed by relay"); return 0; }
            if (g2_recv_pending_err) { int pe = g2_recv_pending_err; WSASetLastError(pe); return -1; }
            WSASetLastError(WSAEWOULDBLOCK); return -1;
        }
    }
    __try { log_data("recv", s, len, n, 0, (const unsigned char *)b, n, "g2rx"); } __except (1) {}
    WSASetLastError(0); return n;
}

static int WSAAPI h_send(SOCKET s, const char *b, int len, int fl) {
    int r = o_send(s, b, len, fl); SAVE_ERR;
    if (g_role == ROLE_HOST && r > 0 && s == g_s1) tap_host_send(b, r);
    __try { log_data("send", s, len, r, r < 0 ? e_ : 0, (const unsigned char *)b, r > 0 ? (r < len ? r : len) : 0, NULL); } __except (1) {}
    REST_ERR; return r;
}
static int WSAAPI h_recv(SOCKET s, char *b, int len, int fl) {
    if (g_role == ROLE_GUEST2 && fl == 0 && is_rx_sock(s)) return g2_recv(s, b, len);
    int r = o_recv(s, b, len, fl); SAVE_ERR;
    if (g_role == ROLE_HOST && r > 0 && s == g_s1) tap_g1_recv(b, r);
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
        // hexdump prints truncation relative to 'total'; pass a fake pointer length via manual path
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
    if (g_role == ROLE_GUEST2 && s == g_rxsock) { g_rxsock = INVALID_SOCKET; g2_recv_pending_eof = g2_recv_pending_err = 0; }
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
        logf_("scan .text rva=0x%lx size=0x%lx", sec[i].VirtualAddress, sz);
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

static DWORD WINAPI init_thread(LPVOID unused) {
    (void)unused;
    wchar_t dll[MAX_PATH], dir[MAX_PATH], exe[MAX_PATH];
    GetModuleFileNameW(g_self, dll, MAX_PATH);
    wcscpy(dir, dll);
    wchar_t *sl = wcsrchr(dir, L'\\'); if (sl) *sl = 0;
    wcscat(dir, L"\\logs");
#ifdef PROXY_DBGHELP
    wcscpy(dir, L"stage3\\logs");  // not the game's own logs folder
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
    logf_("zarhook loaded pid=%lu exe=%s", GetCurrentProcessId(), exe8);
    logf_("cmdline=%s", cmd8);
    logf_("image base=%p", (void *)GetModuleHandleW(NULL));
    {   char rb[32] = {0}; GetEnvironmentVariableA("ZAR_ROLE", rb, sizeof rb - 1);
        if (!_stricmp(rb, "host")) g_role = ROLE_HOST; else if (!_stricmp(rb, "guest2")) g_role = ROLE_GUEST2; else g_role = ROLE_PASSIVE;
        logf_("ZAR_ROLE=%s -> role %s", rb[0] ? rb : "(unset)", g_role == ROLE_HOST ? "host (relay)" : g_role == ROLE_GUEST2 ? "guest2 (spectator client)" : "passive"); }
    {   char lb[64] = {0}; GetEnvironmentVariableA("ZAR_LABEL", lb, sizeof lb - 1);
        const char *l = lb[0] ? lb : (g_role == ROLE_HOST ? "HOST" : g_role == ROLE_GUEST2 ? "GUEST 2 - spectator, hands off" : "");
        if (*l) { swprintf(g_suffix, 96, L" [%hs]", l); HANDLE lt = CreateThread(NULL, 0, label_thread, NULL, 0, NULL); if (lt) CloseHandle(lt); } }
    g_base = (unsigned char *)GetModuleHandleW(NULL);
    InitializeCriticalSection(&g_rcs);
    relay_init(&g_R, NULL, g2_emit, relay_log);
    int sig_link = scan_signature(LINK_SEND_SIG_NAME, LINK_SEND_SIG, LINK_SEND_RVA);
    (void)sig_link;
    int sig_cmd = (g_role == ROLE_GUEST2) ? scan_signature("lockstep_remote_cmd", CMD_SIG, CMD_RVA) : 0;

    HMODULE ws = LoadLibraryA("ws2_32.dll");
    if (!ws) { logf_("ws2_32.dll not loadable"); return 1; }
    MH_STATUS st = MH_Initialize();
    logf_("MH_Initialize=%s", MH_StatusToString(st));
#define H(n) hook_one(ws, #n, (void *)h_##n, (void **)&o_##n)
    H(send); H(recv); H(sendto); H(recvfrom); H(WSASend); H(WSARecv);
    H(connect); H(WSAConnect); H(accept); H(bind); H(listen); H(closesocket);
    if (g_role == ROLE_GUEST2) {
        if (sig_cmd) {
            st = MH_CreateHook((LPVOID)(g_base + CMD_RVA), (LPVOID)hk_cmd, (LPVOID *)&o_cmd);
            logf_("hook lockstep_remote_cmd @ base+0x%x: create=%s", CMD_RVA, MH_StatusToString(st));
        } else logf_("lockstep_remote_cmd hook REFUSED: signature did not match exactly once at base+0x%x", CMD_RVA);
    }
    st = MH_EnableHook(MH_ALL_HOOKS);
    logf_("MH_EnableHook(all)=%s", MH_StatusToString(st));
    logf_("link_send hook: not installed (params unknown; passive only)");
    if (g_role == ROLE_HOST) { HANDLE th = CreateThread(NULL, 0, g2_worker, NULL, 0, NULL); if (th) CloseHandle(th); }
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





