// zar-multiplayer.dll (mod 22.0) - the multiplayer mod for zombies-arent-real: host + up to 7 guests. It is loaded by the tiny loader dbghelp.dll next to the game's exe
// (loader\loader.c) and lives in <game>\mods\zar-multiplayer\ together with its zar.ini and its logs.
// role (zar.ini / ZAR_ROLE):
//   off     (default when zar.ini is missing; the shipped zar.ini says menu) = does NOTHING: no hooks, no sockets, no threads, one short line in logs\zar-multiplayer-off.txt; the game behaves as unmodified
//   passive = hook-and-log only (debug option; every hook calls the original unchanged)
//   host    = relay: ONE public listener on <bind>:<game_port> owned by the mod (control + data connections told apart by a preamble, every guest incl. the first passes the key check there), the game's own listener is moved to 127.0.0.1; merges extra guests into the host game's streams; supplies --coop-host <game_port> if the player gave no argument
//   steam-observe = (stage 13) observe-only: pass-through logging wrappers on the game's Steam imports, no other hook, no socket, no command-line argument (steamobs.h / steamobs_win.h)
//   guest   = asks the host (control connection to <host>:<game_port>) for a slot (guest 1 / extra guest), the game's own connection goes to the same port after the data preamble, supplies --coop-join <host>:<game_port>
//   menu    = (the shipped default) idle until the in-game panel / API starts a host, guest or Steam session at run time (runtime.h)
// With no extra guest taking part in the running battle the host<->guest 1 byte streams are exactly what the unmodified game produces.
#define WIN32_LEAN_AND_MEAN
#define _CRT_RAND_S
#include <stdlib.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "MinHook.h"
#include "modcore.h"
#include "relay.h"
#include "sharesw.h"
#include "session.h"
#include "ctlq.h"                    // mod 21.1: per-connection send queue of the control channel (never sleeps under the relay lock; pure, unit-tested)
#include "portmux.h"                // stage 21: the one public port: preamble, table of unauthenticated connections, dispatch (pure, unit-tested)
#include "pool3.h"
#include "bar7.h"
#include "steamobs_win.h"           // stage 13: role = steam-observe (pass-through logging of the game's Steam import slots); nothing in it runs for any other role
#include "status.h"                 // stage 14: title status state machine, guest reachability policy, version-notice marker (pure, unit-tested)
#include "notice.h"                 // stage 16: in-game notice queue, roster text for the status lines, name sanitising, log scrubber (pure, unit-tested)
#include "rtapi.h"                  // stage 18: run-time API (zarapi.h): state machine, address / key checks, zar.ini merge, test-control parser (pure, unit-tested)
#include <iphlpapi.h>
#include <sddl.h>
#include "gameaddr.h"
#include "iat.h"                      // stage 23: iat_slot / iat_patch (moved out of this file unchanged)

#define DUMP_CAP 256
#define LINK_SEND_RVA GA_FN_LINK_SEND
#define MOD_VERSION "22.0"
#define NOINLINE __attribute__((noinline))   // SEH note (stage 14): with this toolchain a __try only catches faults raised inside CALLED functions, so a guard around direct memory access calls a NOINLINE body (analysis\seh-guards.md)
// from stage1\functions.csv (link_send). "??" = wildcard.
static const char *LINK_SEND_SIG = GA_FN_LINK_SEND_SIG;

static HANDLE g_log = INVALID_HANDLE_VALUE;
static CRITICAL_SECTION g_cs;
static volatile LONG g_ready = 0;
static HMODULE g_self;
static volatile LONG g_skip_recv = 0, g_skip_wsarecv = 0;
static int g_debug;                       // debug = 1 (zar.ini / ZAR_DEBUG): verbose per-packet / per-frame dumps. Default off: only one-line diagnostic events (modcore.h log_class)
static uint64_t g_log_bytes, g_log_cap = 8u << 20; static int g_log_capped;   // per-file cap (8 MB; 64 MB with debug); total size over all files is trimmed at start (log_rotate)
static unsigned long g_n_sample_hc, g_n_sample_pc;

static void log_raw(const char *s, int n) {
    if (!InterlockedCompareExchange(&g_ready, 1, 1) || g_log == INVALID_HANDLE_VALUE) return;
    DWORD w;
    EnterCriticalSection(&g_cs);
    if (g_log_bytes + (uint64_t)n > g_log_cap) {
        if (!g_log_capped) { static const char m[] = "LOG size cap of this file reached: further lines are dropped (the next run starts a new file)\n"; WriteFile(g_log, m, sizeof m - 1, &w, NULL); g_log_capped = 1; }
    } else { WriteFile(g_log, s, (DWORD)n, &w, NULL); g_log_bytes += (uint64_t)n; }
    LeaveCriticalSection(&g_cs);
}

static int stamp(char *o, int cap) {
    SYSTEMTIME t; GetLocalTime(&t);
    return snprintf(o, cap, "%04d-%02d-%02d %02d:%02d:%02d.%03d t%lu ", t.wYear, t.wMonth, t.wDay,
                    t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, GetCurrentThreadId());
}

static char g_logkey[KEY_MAX + 1];      // stage 16: the session key (never written to any log: every occurrence in a line, as text or hex, becomes ***)
static void vlogf_(const char *fmt, va_list ap) {
    char b[1024], m[900];
    vsnprintf(m, sizeof m, fmt, ap);
    if (g_logkey[0]) ntc_scrub(m, strlen(m), sizeof m, g_logkey);
    if (!g_debug) {                                        // one-line diagnostic events only (SESSION, ROSTER, mismatches, STALL, enable/disable, violations, ...)
        int c = log_class(m);
        if (c == LC_DROP) return;
        if (c == LC_SAMPLE) { unsigned long k = m[0] == 'H' ? ++g_n_sample_hc : ++g_n_sample_pc; if (!sample_keep(k)) return; }
    }
    int n = stamp(b, sizeof b);
    n += snprintf(b + n, sizeof b - n - 2, "%s", m);
    if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n++] = '\n';
    log_raw(b, n);
}
static void logf_(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vlogf_(fmt, ap); va_end(ap); }
static void relay_log(void *ud, const char *fmt, ...) { (void)ud; va_list ap; va_start(ap, fmt); vlogf_(fmt, ap); va_end(ap); }

// ---- stage 6: full-length dump of Plan / Plan_Edit / Plan_Want / Start / LOADOUT frames (the per-call socket log above stops at 256 bytes) ----
static void plan_dump_cb(void *ud, const char *tag, const uint8_t *f, uint32_t n) {
    (void)ud; static const char hx[] = "0123456789abcdef";
    if (!g_debug) return;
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
    if (f[0] == K_P3_LOADOUT) { P3Lo lo; if (p3lo_parse(f, n, &lo)) { for (int g = 2; g <= lo.maxidx; g++) { char b[700]; int k = 0; for (int i = 0; i < PL_N; i++) k += snprintf(b + k, sizeof b - k, "%s%d=%lld", i ? "," : "", i, (long long)lo.lv[g][i]); logf_("PLAN3 DUMP [%s] g%d mode=%d levels{%s} (pools host..g%d)", tag, g, lo.mode[g], b, lo.maxidx); } } else logf_("PLAN3 DUMP [%s] LOADOUT frame does not parse", tag); }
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
    if (!g_debug) return;                              // per-packet dumps are opt-in (debug = 1)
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

// mod 21.1 (privacy): the address of a peer as it may appear in the log: a per-run token (addr#N), "loopback", or the real address with debug = 1 (modcore.h at_text). addr_str above stays the raw formatter (debug dumps only).
static AddrTok g_at; static volatile LONG g_at_lock;
static const char *key_log(const uint8_t *key, int klen, const char *real, char *buf, int cap) {
    while (InterlockedExchange(&g_at_lock, 1)) Sleep(0);
    at_text(&g_at, key, klen, g_debug, real, buf, (size_t)cap);
    InterlockedExchange(&g_at_lock, 0); return buf;
}
static const char *addr_log(const struct sockaddr *a, int len, char *buf, int cap) {
    char raw[80]; addr_str(a, len, raw, sizeof raw);
    if (a && len >= (int)sizeof(struct sockaddr_in) && a->sa_family == AF_INET) return key_log((const uint8_t *)&((const struct sockaddr_in *)a)->sin_addr, 4, raw, buf, cap);
    if (a && len >= (int)sizeof(struct sockaddr_in6) && a->sa_family == AF_INET6) return key_log((const uint8_t *)&((const struct sockaddr_in6 *)a)->sin6_addr, 16, raw, buf, cap);
    return key_log(NULL, 0, raw, buf, cap);
}
static const char *ip_log(uint32_t ip_net, char *buf, int cap) {
    const unsigned char *q = (const unsigned char *)&ip_net; char raw[24]; snprintf(raw, sizeof raw, "%u.%u.%u.%u", q[0], q[1], q[2], q[3]);
    return key_log(q, 4, raw, buf, cap);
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
#define SNS_socket socket                   // stage 24: the Steam tunnel's sockets use the UN-hooked originals (the Winsock wrappers of the multiplayer mod must not see them)
#define SNS_connect o_connect
#define SNS_bind o_bind
#define SNS_listen o_listen
#define SNS_accept o_accept
#define SNS_recv o_recv
#define SNS_send o_send
#define SNS_close o_closesocket
#include "steamnet_sock.h"

#define SAVE_ERR int e_ = WSAGetLastError()
#define REST_ERR WSASetLastError(e_)

// =====================================================================================
// configuration (stage 9): zar.ini in the mod's own folder (<game>\mods\zar-multiplayer\), environment variables (ZAR_*) override it. Parsing, defaults and the
// meaning of every key are in modcore.h (unit-tested); zar.ini.example explains them for players.
// =====================================================================================
static Cfg g_cfg;
static char *g_ini; static wchar_t g_dlldir[MAX_PATH];
static int env_get(const char *name, char *out, size_t n) { DWORD r = GetEnvironmentVariableA(name, out, (DWORD)n); return r > 0 && r < n; }
// mod 21.1: development switches exist ONLY in a build made with -DZAR_DEV (src\build.ps1 -Dev). In the release build none of the switch names is in the binary and nothing looks them up.
#ifdef ZAR_DEV
#define DEV_FLAG(var, name) do { char b_[8]; var = env_get(name, b_, sizeof b_) && b_[0] == '1'; } while (0)
#define DEV_STR(cond, text) ((cond) ? (text) : "")
#else
#define DEV_FLAG(var, name) ((void)0)
#define DEV_STR(cond, text) ""
#endif
// --coop-join <addr>:<port> (also --coop-join=<addr>:<port>) from the command line; fills host / port. IPv4 literals and host names only.
static void parse_coop_join(const wchar_t *cl, char *host, size_t hn, int *port_out) {
    host[0] = 0; *port_out = 0;
    const wchar_t *p = wcsstr(cl, L"--coop-join"); if (!p) return;
    p += 11; while (*p == L' ' || *p == L'=' || *p == L'"') p++;
    char tok[200]; int k = 0; while (*p && *p != L' ' && *p != L'"' && k < 199) { if (*p > 126 || *p < 32) return; tok[k++] = (char)*p++; } tok[k] = 0;
    char *c = strrchr(tok, ':'); if (!c || c == tok) return;
    *c = 0; long port = strtol(c + 1, NULL, 10); if (port < 1 || port > 65535 || strlen(tok) >= hn) return;
    strcpy(host, tok); *port_out = (int)port;
}
static void cfg_load(const wchar_t *cmdline) {
    wchar_t ini[MAX_PATH + 16]; swprintf(ini, MAX_PATH + 16, L"%ls\\zar.ini", g_dlldir);
    HANDLE h = CreateFileW(ini, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) { DWORD sz = GetFileSize(h, NULL); if (sz > 0 && sz < 65536) { g_ini = (char *)calloc(1, sz + 1); DWORD rd = 0; if (g_ini) ReadFile(h, g_ini, sz, &rd, NULL); } CloseHandle(h); }
    char jh[128]; int jp; parse_coop_join(cmdline, jh, sizeof jh, &jp);
    modcfg_load(&g_cfg, g_ini, env_get, jh[0] ? jh : NULL, jp);
    strncpy(g_logkey, g_cfg.key, KEY_MAX); g_logkey[KEY_MAX] = 0;
    if (g_cfg.logdir_s[0]) { wchar_t w[MAX_PATH]; if (MultiByteToWideChar(CP_UTF8, 0, g_cfg.logdir_s, -1, w, MAX_PATH) > 0) { if (w[1] == L':' || w[0] == L'\\') wcscpy(g_cfg.logdir, w); else swprintf(g_cfg.logdir, MAX_PATH, L"%ls\\%ls", g_dlldir, w); } }
    if (!g_cfg.logdir[0]) swprintf(g_cfg.logdir, MAX_PATH, L"%ls\\logs", g_dlldir);
    WideCharToMultiByte(CP_UTF8, 0, g_cfg.logdir, -1, g_cfg.logdir8, sizeof g_cfg.logdir8, NULL, NULL);
    unsigned long ba; if (ipv4_parse(g_cfg.bind, &ba)) g_cfg.bind_addr = ba; else { g_cfg.bind_addr = 127ul | 1ul << 24; strcpy(g_cfg.src[2], "default (bad address ignored)"); strcpy(g_cfg.bind, "127.0.0.1"); }
    g_cfg.bind_loopback = (g_cfg.bind_addr & 0xFF) == 127;
}
// stage 21: the ONE port of a session: a guest's control connection and its game's data connection both go to <host>:this
static int host_port(void) { return g_cfg.join_port ? g_cfg.join_port : g_cfg.game_port; }
static void cfg_log(void) {
    char gd8[MAX_PATH * 3], ld8[780]; { wchar_t ex[MAX_PATH]; GetModuleFileNameW(NULL, ex, MAX_PATH); wchar_t *sl = wcsrchr(ex, L'\\'); if (sl) *sl = 0; gd8[0] = 0; WideCharToMultiByte(CP_UTF8, 0, ex, -1, gd8, sizeof gd8, NULL, NULL); log_path_short(g_cfg.logdir8, gd8, ld8, sizeof ld8); }      // mod 21.1: the log folder relative to the game folder (no full path in the log)
    logf_("CONFIG zar.ini=%s role=%s(%s) host=%s(%s) bind=%s(%s) game_port=%d(%s) link=%s label=\"%s\"(%s) key=%s pool3=%d(%s) strict=%d plan3=%d(%s) barfix=%d no_merge=%d debug=%d log_dir=%s",
          g_ini ? "found" : "absent", g_cfg.role, g_cfg.src[0], g_cfg.host, g_cfg.src[1], g_cfg.bind, g_cfg.src[2], g_cfg.game_port, g_cfg.src[5], g_cfg.link == 0 ? "auto" : g_cfg.link == 1 ? "1" : "2", g_cfg.label, g_cfg.src[6],
          g_cfg.key[0] ? "set" : "not set", g_cfg.pool3, g_cfg.src[8], g_cfg.strict, g_cfg.plan3, g_cfg.src[10], g_cfg.barfix, g_cfg.no_merge, g_debug, ld8);
    if (g_cfg.join_port) logf_("CONFIG --coop-join on the command line: %s:%d", g_cfg.join_host, g_cfg.join_port);
    if (g_cfg.legacy_ports) logf_("CONFIG data_port / control_port are ignored since mod 19.0: a session uses ONE port (game_port, default 27015) for everything; remove them from zar.ini");
    logf_("CONFIG steamlog=%d(%s) (stage 23: pass-through Steam logging wrappers + the log zar-steam-observe-<pid>.log; default on with role = menu, otherwise off; only used with role = menu)", g_cfg.steamlog, g_cfg.src[22]);
    logf_("CONFIG cursors=%d(%s) (stage 10: every player sees every other player's cursor, name plate and pings)", g_cfg.cursors, g_cfg.src[16]);
    logf_("CONFIG overlay=%d(%s) menu_key=%s(%s) (stage 19: the in-game multiplayer panel; only used with role = menu)", g_cfg.overlay, g_cfg.src[20], g_cfg.menu_key, g_cfg.src[21]);
    logf_("CONFIG messages=%d(%s) (join / leave / failure notices, roster summary on the menu line and each player's ping in the in-game status text, through the game's own message system; the green box is not touched; needs role host or guest)", g_cfg.messages, g_cfg.src[18]);
}

// =====================================================================================
// roles, host relay, guest client
// =====================================================================================
#define CMD_RVA GA_FN_LOCKSTEP_REMOTE_CMD
#define STAMP_RVA GA_FN_LOCKSTEP_STAMP
#define G_MYSIDE_RVA GA_G_MYSIDE
#define G_QDATA_RVA GA_G_Q_DATA
#define G_QCOUNT_RVA GA_G_Q_COUNT
#define G_NEXTSEQ_RVA GA_G_Q_NEXTSEQ
// from stage1\functions.csv
static const char *CMD_SIG = GA_FN_LOCKSTEP_REMOTE_CMD_SIG;
static const char *STAMP_SIG = GA_FN_LOCKSTEP_STAMP_SIG;
static const char *LINK_SEND_SIG_NAME = "link_send";

static volatile int g_role = ROLE_PASSIVE;      // stage 18: changes at run time in role menu (ROLE_MENU while idle, ROLE_HOST / ROLE_GUEST while a session runs); every hook tests it at call time
static unsigned char *g_base;

// host role
static CRITICAL_SECTION g_rcs;                 // one lock: relay state + HostIO (rx/tx queues) + session table + every write to S1 and the extra guests' sockets
static Relay g_R;
static HostIO g_hio;
static Session g_S;
static volatile SOCKET g_s1 = INVALID_SOCKET;  // the game's accepted socket (host<->G1)
typedef struct { SOCKET s; RBuf out; size_t pos; int dead; FrameAsm pre; int pre_done; RBuf held; ULONGLONG lastping; char peer[48]; } XConn;   // held: the game's bytes parked until the guest's control handshake has bound its index
static XConn g_x[NG_MAX + 1];                  // extra guests' data connections, indexed by guest index (2..NG_MAX), guarded by g_rcs
static volatile int g_hio_fault;               // an exception happened inside the hook logic: hooks bypass it from now on

// guest role
static GRx g_rx;
static SOCKET g_rxsock = INVALID_SOCKET;
static volatile LONG g_gidx;                    // this guest's index: 1 for the game's own link, otherwise assigned by the host in the DLL handshake (0 = not yet)
static volatile LONG g_link;                    // 1 = the game connected to the host's game port (guest 1), 2 = extra guest (relay data link; both go to the one public port), 0 = unknown yet
static volatile LONG g_gidx_known;              // set once the game's connection to its host was identified
static uint64_t g_nonce; static int g_pre_sent;       // g_nonce: one per process (stage 9: chosen at start, it ties the control link to the data link)
static volatile LONG g_slot_state;               // guest, stage 9: 0 = asking the host for a slot, 1 = slot received, 2 = refused for good (wrong key / full), 3 = host not reachable (so far)
static volatile LONG g_slot_link, g_slot_port;   // the host's answer: link 1 (guest 1) / 2 (extra guest) and the port to connect the game to (always the one public port)
static volatile LONG g_slot_busy_seen;           // stage 18: the host answered "still admitting another guest" at least once (join decision: busy instead of unreachable)
static volatile LONG g_modified;                 // sticky: this session was modified (more than one guest ever connected, or extra pools / planning engaged) -> leaderboard uploads are blocked
static void note_modified(const char *why) { if (!InterlockedExchange(&g_modified, 1)) logf_("LEADERBOARD: this session is now modified (%s): Steam leaderboard score uploads are blocked from now on", why); }
static int g_p3_flag, g_p3_verified;
static int g_plan3_flag;                          // ZAR_PLAN3=1 (extra guests take part in planning). 0 = exactly stage 5.
static P3Lo g_fz_lo; static int g_fz_frame_ok;    // host: extra guests' loadout decision frozen at the host's Start (see relay.h r_fz_event)
static volatile LONG g_p3_latched, g_p3_mode;   // mode is latched at the first battle Start of the session (all machines)
static void (*o_cmd)(int64_t, int32_t, void *, void *);
static uint64_t (*o_stamp)(uint8_t, void *, int64_t, void *);
static uint64_t g_fixups, g_foreign_rejected, g_keyfix;

static void title_update(void);                  // window title suffix (state); defined with the label code
static void rt_note_players(int n);              // stage 18: tell the API state machine the player count (runtime.h)
static DWORD WINAPI notice_thread(LPVOID unused);
static GCtl g_gctl;                               // guest: what the host told this guest over the control channel
// stage 14: state shown in the window title (see status.h). All plain volatile ints / a snapshot of the last roster under g_title_cs; title_update() derives the tag from them.
static volatile LONG g_dormant;                   // host / guest: the game's code did not verify (different game version): the mod is inactive (no hooks, no sockets, no arguments)
static volatile LONG g_solo;                      // guest: the host did not answer at start: the game was started without a co-op argument
static volatile LONG g_ever_joined, g_slot_reason;   // guest: an index was assigned at some point; reason of the last refusal (SLOT_FULL / SLOT_BADKEY)
static volatile LONG g_ctl_connected;             // guest: control link to the host is up (set by the control thread)
static volatile LONG g_args_go = 1;              // 0 = the init thread decided to withhold the co-op argument (the game reads its own, unchanged command line)
#include "msghook.h"                // stage 16/17: main-thread hook + status-line hook (game-side machinery of the in-game messages)
static int64_t qpc_us(void) { static LARGE_INTEGER fq; LARGE_INTEGER c; if (!fq.QuadPart) QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&c); return (int64_t)((double)c.QuadPart * 1e6 / (double)fq.QuadPart); }
// stage 17: the game's own smoothed round trip to its partner (guest 1 on the host), exactly the number its status line prints: float at RVA 0x6C7E4C times the float at 0x60BF70 (read-only, under SEH)
static int lat_game_read(void) { int v = -1; __try { float r = *(volatile float *)(g_base + MSG_RVA_RTT), f = *(volatile float *)(g_base + MSG_RVA_RTT_FACTOR); v = lat_game_ms(r, f); } __except (1) { v = -1; } return v; }
static ULONGLONG g_g1_t0;                      // stage 21: when guest 1's data connection was attached (a waiting one whose control link is gone for 5 s is dropped)
static int g_snap_players, g_snap_pr[NG_MAX + 1]; static char g_snap_names[300], g_snap_host[NAME_MAX + 1], g_snap_nm[NG_MAX + 1][NAME_MAX + 1];   // last roster: guarded by g_title_cs

static void x_flush_locked(int g) {
    XConn *x = &g_x[g];
    if (x->s == INVALID_SOCKET || x->dead) return;
    while (x->pos < x->out.len) {
        size_t left = x->out.len - x->pos; if (left > 65536) left = 65536;
        int r = o_send(x->s, (const char *)x->out.p + x->pos, (int)left, 0);
        if (r > 0) x->pos += (size_t)r;
        else { int e = WSAGetLastError(); if (e != WSAEWOULDBLOCK) { x->dead = 1; logf_("G%d send error %d: dropping it", g, e); } break; }
    }
    if (x->pos >= x->out.len) { x->out.len = 0; x->pos = 0; }
}
// relay emit callback for an extra guest: caller holds g_rcs; a frame (length prefix + kind + body) is appended in one piece
static void gx_emit(void *ud, int g, const uint8_t *f, uint32_t n) {
    (void)ud;
    if (g < 2 || g > NG_MAX) return;
    XConn *x = &g_x[g];
    if (x->s == INVALID_SOCKET || x->dead) return;
    uint8_t h[4]; wr32(h, n);
    rb_add(&x->out, h, 4); rb_add(&x->out, f, n);
    if (x->out.len - x->pos > (4u << 20)) { x->dead = 1; logf_("G%d output backlog > 4MB: dropping it (host game is unaffected)", g); return; }
    x_flush_locked(g);
}
// the game's own recv/send on S1, as seen by HostIO (caller holds g_rcs)
static int s1_real_recv(void *ud, char *b, int len, int *err) { (void)ud; int r = o_recv(g_s1, b, len, 0); *err = r < 0 ? WSAGetLastError() : 0; return r; }
static int s1_real_send(void *ud, const char *b, int len, int *err) { (void)ud; int r = o_send(g_s1, b, len, 0); *err = r < 0 ? WSAGetLastError() : 0; return r; }

static SOCKET listen_on(const char *what, int port) {
    SOCKET L = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons((u_short)port); a.sin_addr.s_addr = g_cfg.bind_addr;
    if (L == INVALID_SOCKET || o_bind(L, (struct sockaddr *)&a, sizeof a) != 0 || o_listen(L, 128) != 0) {
        logf_("%s: cannot listen on %s:%d (err %d)", what, g_cfg.bind, port, WSAGetLastError()); if (L != INVALID_SOCKET) o_closesocket(L); return INVALID_SOCKET; }
    u_long nb = 1; ioctlsocket(L, FIONBIO, &nb);
    logf_("%s: listening on %s:%d (%s)", what, g_cfg.bind, port, g_cfg.bind_loopback ? "loopback only: this PC" : "NOT loopback: reachable from the network");
    return L;
}
static void x_close_locked(int g, const char *why) {
    XConn *x = &g_x[g];
    if (x->s != INVALID_SOCKET) o_closesocket(x->s);
    x->s = INVALID_SOCKET; x->out.len = 0; x->pos = 0; x->dead = 0; x->pre_done = 0; x->held.len = 0; fa_reset(&x->pre);
    relay_gx_reset(&g_R, g); sess_data_closed(&g_S, g);
    logf_("G%d relay: connection closed (%s) (hashcheck so far: extras match=%ld mismatch=%ld, G1 match=%ld mismatch=%ld)", g, why, g_R.match, g_R.mismatch, g_R.match_g1, g_R.mismatch_g1);
}
// data worker (stage 21: no listener of its own any more; the front door below hands it the authenticated extra guests' data connections): owns every extra guest's data connection
static volatile LONG g_stop;                   // stage 18: 1 = the session's threads (data worker, control thread, front door) must end now (set by the teardown, which then waits for them)
// guest 1's authenticated data connection, waiting for the host game's accept() (accept substitution, h_accept); guarded by g_rcs
static SOCKET g_g1_ready = INVALID_SOCKET; static struct sockaddr_in g_g1_peer; static int g_g1_peerlen;
static volatile LONG g_n_loc_refused;          // connections that reached the game's internal loopback listener on their own (not brokered by the mod) and were closed by the accept hook
static void g1_ready_close_locked(const char *why) {
    if (g_g1_ready == INVALID_SOCKET) return;
    o_closesocket(g_g1_ready); g_g1_ready = INVALID_SOCKET; g_S.g1_data = 0; logf_("G1 relay: the authenticated guest-1 connection waiting for the game was closed (%s)", why);
}
static DWORD WINAPI x_worker(LPVOID lp) {
    (void)lp; WSADATA wd; WSAStartup(MAKEWORD(2, 2), &wd);
    ULONGLONG lastsum = 0; long l1 = 0, l2 = 0, l3 = 0, l4 = 0, l5 = 0, l6 = 0;      // (stage 18: per thread run, not per process: a second session starts its summaries afresh)
    while (!InterlockedCompareExchange(&g_stop, 0, 0)) {
        EnterCriticalSection(&g_rcs);
        g_R.now_ms = (int64_t)GetTickCount64();
        if (!g_hio_fault) { __try { relay_tick(&g_R, g_R.now_ms); if (g_s1 != INVALID_SOCKET) hio_flush_tx(&g_hio); sess_tick(&g_S, g_R.now_ms); } __except (1) { logf_("EXCEPTION in worker tick"); g_hio_fault = 1; } }
        if (g_R.tx_eng || g_R.rx_eng) note_modified("battle engaged with extra guests");
        {   // periodic summary of the state checks (one line per minute while anything changed)
            ULONGLONG nw = GetTickCount64();
            if (nw - lastsum >= 60000) { lastsum = nw;
                if (g_R.match != l1 || g_R.mismatch != l2 || g_R.match_g1 != l3 || g_R.mismatch_g1 != l4 || g_R.p3_match != l5 || g_R.p3_mismatch != l6) {
                    l1 = g_R.match; l2 = g_R.mismatch; l3 = g_R.match_g1; l4 = g_R.mismatch_g1; l5 = g_R.p3_match; l6 = g_R.p3_mismatch;
                    logf_("SUMMARY state checks so far: HASHCHECK extras match=%ld mismatch=%ld, HASHCHECK_G1 match=%ld mismatch=%ld, POOLCHECK match=%ld mismatch=%ld", l1, l2, l3, l4, l5, l6); } }
        }
        LeaveCriticalSection(&g_rcs);
        EnterCriticalSection(&g_rcs);       // guest 1's connection waits for the game's accept(): if its peer vanished meanwhile, drop it (the guest's mod then sees the control link end)
        if (g_g1_ready != INVALID_SOCKET && g_s1 == INVALID_SOCKET) { char pk; int pr = o_recv(g_g1_ready, &pk, 1, MSG_PEEK); if (pr == 0 || (pr < 0 && WSAGetLastError() != WSAEWOULDBLOCK)) g1_ready_close_locked("the guest closed it before the game accepted it"); else if (sess_g1_slot(&g_S) < 0 && GetTickCount64() - g_g1_t0 > 5000) g1_ready_close_locked("its control link is gone"); }
        LeaveCriticalSection(&g_rcs);
        fd_set rd; FD_ZERO(&rd); int any = 0;
        EnterCriticalSection(&g_rcs); for (int g = 2; g <= NG_MAX; g++) if (g_x[g].s != INVALID_SOCKET) { FD_SET(g_x[g].s, &rd); any = 1; } LeaveCriticalSection(&g_rcs);
        if (any) { struct timeval tv = { 0, 10000 }; select(0, &rd, NULL, NULL, &tv); } else Sleep(10);
        EnterCriticalSection(&g_rcs);
        for (int g = 2; g <= NG_MAX; g++) {
            XConn *x = &g_x[g]; if (x->s == INVALID_SOCKET) continue;
            if (FD_ISSET(x->s, &rd)) {
                static char buf[16384];
                int r = o_recv(x->s, buf, sizeof buf, 0);
                if (r > 0) {
                    __try {
                        rb_add(&x->held, buf, (size_t)r);
                        if (x->held.len > 65536 + XG_MAX_FRAME) { x->dead = 1; logf_("G%d: too much data before its control handshake completed: dropped", g); }
                    } __except (1) { logf_("EXCEPTION in extra-guest input: dropping G%d", g); x->dead = 1; g_hio_fault = 1; }
                }
                else if (r == 0) { x->dead = 1; logf_("G%d relay: peer closed the connection", g); }
                else { int e = WSAGetLastError(); if (e != WSAEWOULDBLOCK) { x->dead = 1; logf_("G%d relay: recv error %d", g, e); } }
            }
            if (x->pre_done && g_S.x[g].bound && x->held.len && !x->dead) { __try { hio_feed_gx(&g_hio, g, x->held.p, x->held.len); } __except (1) { x->dead = 1; g_hio_fault = 1; logf_("EXCEPTION in extra-guest input: dropping G%d", g); } x->held.len = 0; }   // joins only after its control handshake: negotiation and join are atomic
            if (g_R.reject[g]) x->dead = 1;
            if (!x->dead && g_R.joined[g]) { ULONGLONG now = GetTickCount64(); if (now - x->lastping >= 500) { uint8_t p[9]; lat_enc_ping(p, lat_now()); gx_emit(NULL, g, p, 9); x->lastping = now; } }      // stage 17: the stamp is microseconds of a monotonic clock; the Pong that comes back is the round trip to this guest (lat.h)
#ifdef ZAR_DEV
            if (g_R.dbg_pong_us[2] | g_R.dbg_pong_us[3] | g_R.dbg_pong_us[4] | g_R.dbg_pong_us[5] | g_R.dbg_pong_us[6] | g_R.dbg_pong_us[7]) relay_dbg_flush(&g_R);
#endif
            x_flush_locked(g);
            if (x->dead) x_close_locked(g, "dropped");
        }
        LeaveCriticalSection(&g_rcs);
    }
    // stage 18: the session ended: close every extra guest's data link (their games see the host go away) and a guest-1 connection nobody accepted
    EnterCriticalSection(&g_rcs); for (int g = 2; g <= NG_MAX; g++) if (g_x[g].s != INVALID_SOCKET) x_close_locked(g, "session ended"); g1_ready_close_locked("session ended"); LeaveCriticalSection(&g_rcs);
    logf_("relay worker: ended (session ended)");
    return 0;
}

static void host_s1_up(SOCKET s) {
    EnterCriticalSection(&g_rcs);
    g_s1 = s; g_S.s1_up = 1; g_g1_t0 = GetTickCount64(); relay_s1_reset(&g_R); hio_reset(&g_hio);
    LeaveCriticalSection(&g_rcs);
    logf_("RELAY: S1 (host<->guest1) = socket %llu", (unsigned long long)s);
}
static void host_s1_down(void) {
    EnterCriticalSection(&g_rcs);
    g_s1 = INVALID_SOCKET; g_S.s1_up = 0; g_S.g1_data = 0; relay_s1_reset(&g_R); hio_reset(&g_hio);
    for (int g = 2; g <= NG_MAX; g++) if (g_x[g].s != INVALID_SOCKET) { g_x[g].dead = 1; logf_("RELAY: S1 closed: G%d will be dropped (hashcheck extras match=%ld mismatch=%ld, G1 match=%ld mismatch=%ld)", g, g_R.match, g_R.mismatch, g_R.match_g1, g_R.mismatch_g1); }
    LeaveCriticalSection(&g_rcs);
}

// ---- host hooks on S1 (HostIO: passthrough unless a battle was started with an extra guest joined) ----
static int host_send(SOCKET s, const char *b, int len, int *handled) {
    EnterCriticalSection(&g_rcs);
    if (s != g_s1 || g_hio_fault) { LeaveCriticalSection(&g_rcs); *handled = 0; return 0; }
    g_R.now_ms = (int64_t)GetTickCount64();
    int err = 0, r = -1, eng = 0;
    __try { r = hio_send(&g_hio, b, len, &err); eng = g_R.tx_eng; for (int g = 2; g <= NG_MAX; g++) x_flush_locked(g); }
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
    __try { r = hio_recv(&g_hio, b, len, &err); eng = g_R.rx_eng; for (int g = 2; g <= NG_MAX; g++) x_flush_locked(g); }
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

// ---- guest: which socket is the game's connection to its host? Identified when the game connects (port == --coop-join's port). ----
// link 2 (extra guest): the guest DLL sends the join preamble in front of the game's first bytes; link 1: guest 1 on the game's own port.
static uint64_t rand64(void) { unsigned a = 0, b = 0, c = 0, d = 0; rand_s(&a); rand_s(&b); rand_s(&c); rand_s(&d); return ((uint64_t)a << 32 | b) ^ ((uint64_t)c << 17) ^ ((uint64_t)d << 49) ^ GetTickCount64(); }
// stage 21: both kinds of guest connect to the host's ONE port; link 1 / 2 = which kind the host decided (the control channel's slot answer), it only decides what the host does with the data connection afterwards
static void grx_attach(SOCKET s, int link, const char *what) {
    g_rl_oom = 0; g_rxsock = s; rb_free(&g_rx.in.b); rb_free(&g_rx.outq); memset(&g_rx, 0, sizeof g_rx); g_rx.logf = logf_; if (g_plan3_flag) g_rx.dumpf = grx_dump_cb;
    g_pre_sent = 0; InterlockedExchange(&g_link, link);
    if (link == 1) InterlockedExchange(&g_gidx, 1); else InterlockedExchange(&g_gidx, 0);
    InterlockedExchange(&g_gidx_known, 1);
    logf_("GRX: game socket %llu is %s: link=%d (%s); whole-frame recv + private-kind/foreign-bit handling active%s", (unsigned long long)s, what, link, link == 1 ? "guest 1: the host game's own guest seat" : "extra guest: relay data link, guest index will be assigned by the host DLL",
          "; the data preamble (nonce) is sent before the game's first byte");
}
// forced_link: the connection was steered by the slot answer (stage 9): the link is the host's decision, not derived from the port
static void note_connect(SOCKET s, const struct sockaddr *a, int l, int r, int e, int forced_link) {
    if (g_role != ROLE_GUEST || g_rxsock != INVALID_SOCKET || !a || l < (int)sizeof(struct sockaddr_in) || a->sa_family != AF_INET) return;
    if (r != 0 && e != WSAEWOULDBLOCK && e != WSAEINPROGRESS) return;
    int port = ntohs(((const struct sockaddr_in *)a)->sin_port);
    int ok = forced_link || (g_cfg.join_port ? port == g_cfg.join_port : port == g_cfg.game_port);
    if (!ok) return;
    char ab[48]; addr_str(a, l, ab, sizeof ab);
    grx_attach(s, forced_link ? forced_link : 1, ab);
}
// stage 9: the game is about to connect to the host it was told to join (<host>:<game_port>). Ask for the slot (the control thread does the talking; this waits for its answer,
// at most a few seconds): the host says whether this guest is guest 1 or an extra guest (both connect to the host's one public port; the answer decides what the host does with the data connection).
// Returns the link (1/2) and fills *to when the game's connect must be redirected, 0 = leave the connect as the game made it. -1 = refuse the connect (the host said no).
static volatile LONG g_steam_sess;               // stage 24: 0 = a direct session (or none), 1 = hosting with Steam, 2 = joined through Steam (the game's connection must then stay on the local tunnel listener)
static int steer_connect(const struct sockaddr *a, int l, struct sockaddr_in *to) {
    if (g_role != ROLE_GUEST || g_cfg.link || g_rxsock != INVALID_SOCKET || !a || l < (int)sizeof(struct sockaddr_in) || a->sa_family != AF_INET) return 0;
    int port = ntohs(((const struct sockaddr_in *)a)->sin_port);
    if (g_cfg.join_port ? port != g_cfg.join_port : port != g_cfg.game_port) return 0;
    ULONGLONG t0 = GetTickCount64(); LONG st;
    while ((st = InterlockedCompareExchange(&g_slot_state, 0, 0)) == 0 && GetTickCount64() - t0 < 6000) Sleep(10);
    if (st == 2) { logf_("SLOT: the host refused this guest (see the lines above): the game's connection is refused here"); return -1; }
    if (st == 4 || st == 5) { logf_("SLOT: %s: the game's connection is refused here (nothing of the game reaches that host)", st == 4 ? "not a compatible host (older mod version?)" : "the host uses a different mod version"); return -1; }
    if (st != 1) { logf_("SLOT: no authenticated control link to the host (state %ld): the game's connection is refused here (a game connection without one would be closed by the host anyway)", (long)st); return -1; }
    int link = (int)g_slot_link, p = (int)g_slot_port;
    if (InterlockedCompareExchange(&g_steam_sess, 2, 2) == 2) p = host_port();       // stage 24 (Steam mode): the host announces ITS front-door port (a loopback port on the host's PC); this guest's game must stay on its OWN tunnel listener (the port it was told to join)
    *to = *(const struct sockaddr_in *)a; to->sin_port = htons((u_short)p);
    logf_("SLOT: the game's connection goes to port %d, host says: link %d (%s)", p, link, link == 1 ? "guest 1" : "extra guest");
    return link;
}
// The game may connect before the hooks are enabled (init thread race): then the first send/recv on the socket identifies it by its peer port (same rule as note_connect).
static SOCKET g_probed[32]; static int g_nprobed;
static void probe_rx_sock(SOCKET s) {
    if (g_role != ROLE_GUEST || g_rxsock != INVALID_SOCKET) return;
    for (int i = 0; i < g_nprobed; i++) if (g_probed[i] == s) return;
    struct sockaddr_in a; int l = sizeof a;
    if (getpeername(s, (struct sockaddr *)&a, &l) == 0 && a.sin_family == AF_INET) {
        int port = ntohs(a.sin_port);
        int ok = g_cfg.join_port ? port == g_cfg.join_port : port == g_cfg.game_port;
        if (ok) { char ab[48]; addr_str((struct sockaddr *)&a, l, ab, sizeof ab); grx_attach(s, 1, ab); logf_("GRX: (the game connected before the hooks were live: identified by its peer address on first use)"); return; }
    }
    if (g_nprobed < 32) g_probed[g_nprobed++] = s;
}
static int is_rx_sock(SOCKET s) { if (g_rxsock == INVALID_SOCKET) probe_rx_sock(s); return g_rxsock != INVALID_SOCKET && s == g_rxsock; }
// both kinds of guest: the data preamble, sent by the DLL in front of the game's first send on its data link (the host's front door is the only reader of it; it reads exactly these bytes)
#ifdef ZAR_DEV
static int force_proto(void) { char b[16]; return env_get("ZAR_FORCE_PROTO", b, sizeof b) ? atoi(b) : 0; }       // development switch (never documented): pretend to be another mod protocol, to test the host's 'different mod version' answer
#else
#define force_proto() 0
#endif
static void send_preamble(SOCKET s) {
    uint8_t pk[DOOR_DATA_LEN]; uint32_t n = door_enc_data(pk, g_nonce); { int fp = force_proto(); if (fp > 0 && fp < 65536) { pk[4] = (uint8_t)(fp & 255); pk[5] = (uint8_t)(fp >> 8); } } size_t off = 0, tot = (size_t)n;
    for (int tries = 0; off < tot && tries < 400; tries++) {
        int r = o_send(s, (const char *)pk + off, (int)(tot - off), 0);
        if (r > 0) off += (size_t)r; else if (r < 0 && WSAGetLastError() == WSAEWOULDBLOCK) Sleep(5); else break;
    }
    g_pre_sent = off == tot;
    logf_("GRX: data preamble %s (the nonce value is not logged; the host binds it to this guest's authenticated control link)", g_pre_sent ? "sent" : "NOT SENT (the host will drop this link)");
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
static int g_idx(void) { return (int)InterlockedCompareExchange(&g_gidx, 0, 0); }
static NOINLINE int64_t rd_i64(const void *p) { return *(volatile const int64_t *)p; }
static NOINLINE uint32_t rd_u32(const void *p) { return *(volatile const uint32_t *)p; }
static NOINLINE void hk_cmd_post(int64_t tick, int32_t seq, int64_t before, int foreign, unsigned fidx, uint32_t forig);
static void hk_cmd(int64_t tick, int32_t seq, void *payload, void *ctx) {
    if (g_role != ROLE_HOST && g_role != ROLE_GUEST) { o_cmd(tick, seq, payload, ctx); return; }     // stage 18: installed but inert between sessions (role menu idle)
    int64_t before = -1;
    __try { before = rd_i64(g_base + G_QCOUNT_RVA); } __except (1) {}
    unsigned fidx = 0; uint32_t forig = 0; int foreign = 0;
    if (g_role == ROLE_GUEST) foreign = grx_is_foreign(&g_rx, tick, seq, &fidx, &forig);
    o_cmd(tick, seq, payload, ctx);
    __try { hk_cmd_post(tick, seq, before, foreign, fidx, forig); } __except (1) { logf_("EXCEPTION in hk_cmd post-processing"); }
}
static NOINLINE void hk_cmd_post(int64_t tick, int32_t seq, int64_t before, int foreign, unsigned fidx, uint32_t forig) {
    {
        int64_t after = *(volatile int64_t *)(g_base + G_QCOUNT_RVA);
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
                        int s = p3_foreign_side(g_idx(), (int)fidx, is_deploy);
                        if (s >= 0) { nside = (uint8_t)s; why = "pool3 origin tag"; }
                    }
                    e[8] = nside; g_fixups++;
                    logf_("FIXUP foreign cmd tick=%lld seq=%d origin=g%u orig_seq=%u: queue entry side %u -> %u (%s) [queue count %lld, fixups=%llu]", (long long)tick, seq, fidx, forig, old, nside, why, (long long)after, (unsigned long long)g_fixups);
                    patch_entry_key(before, tick, seq, nside, canon_key(fidx, forig), "foreign");
                } else logf_("FIXUP-SKIPPED tick=%lld seq=%d: new queue entry has tick=%lld seq=%d", (long long)tick, seq, (long long)et, es);
            } else { g_foreign_rejected++; logf_("FOREIGN cmd tick=%lld seq=%d was NOT queued by the game (count %lld -> %lld): rejected (broken-link flag?)", (long long)tick, seq, (long long)before, (long long)after); }
        }
    }
}
// hook on lockstep_stamp (guest: own commands get the canonical key). The queue append happens inside stamp, before the Cmd frame is built/sent.
static NOINLINE void hk_stamp_post(int64_t before, uint32_t seq0, uint64_t r);
static uint64_t hk_stamp(uint8_t single, void *payload, int64_t min_delay, void *ctx) {
    if (g_role != ROLE_GUEST) return o_stamp(single, payload, min_delay, ctx);     // stage 18: this hook exists in role menu for both roles; only a guest session uses it
    int64_t before = -1; uint32_t seq0 = 0;
    __try { before = rd_i64(g_base + G_QCOUNT_RVA); seq0 = rd_u32(g_base + G_NEXTSEQ_RVA); } __except (1) {}
    uint64_t r = o_stamp(single, payload, min_delay, ctx);
    __try { hk_stamp_post(before, seq0, r); } __except (1) { logf_("EXCEPTION in hk_stamp post-processing"); }
    return r;
}
static NOINLINE void hk_stamp_post(int64_t before, uint32_t seq0, uint64_t r) {
    {
        int64_t after = *(volatile int64_t *)(g_base + G_QCOUNT_RVA);
        if (before >= 0 && after == before + 1) {
            uint8_t mine = *(volatile uint8_t *)(g_base + G_MYSIDE_RVA);
            if (g_idx() < 1) logf_("KEY_REWRITE-SKIPPED own: guest index not assigned yet (no host handshake): the own command keeps the game's key");
            else patch_entry_key(before, (int64_t)r, (int32_t)seq0, mine, canon_key((unsigned)g_idx(), seq0), "own");
        } else logf_("KEY_REWRITE-SKIPPED own: stamp changed queue count %lld -> %lld", (long long)before, (long long)after);
    }
}

// guest: hand the game only whole frames (bit 31 of Cmd seq cleared, private kinds stripped, foreign (tick,seq) remembered)
static int g_recv_pending_eof, g_recv_pending_err;
// Mirrors what the game does for a Menu_Off of side X (decompiled 2B3960 case 0x15 / local close path in 2D02D0):
//   e08[X] = max(e08[X], tick); e00[X] = 0     (e08 = per-side released-through tick i64[2] @0x6c7e08, e00 = per-side hold flag u8[2] @0x6c7e00)
// The game's own handler hard-wires X = the OTHER side; the other guest's hold belongs to OUR side (shared Guest seat), so we write X = my_side.
static NOINLINE void apply_guest_menu_off_body(int64_t tick);
static void apply_guest_menu_off(int64_t tick) { __try { apply_guest_menu_off_body(tick); } __except (1) { logf_("EXCEPTION in apply_guest_menu_off"); } }
static NOINLINE void apply_guest_menu_off_body(int64_t tick) {
    {
        if (!*(volatile uint8_t *)(g_base + GA_G_LOCKSTEP_ACTIVE)) { logf_("MENU_OFF_FIXUP tick=%lld ignored: lockstep not active (same as the game's handler)", (long long)tick); return; }
        unsigned side = *(volatile uint8_t *)(g_base + G_MYSIDE_RVA) & 1;
        volatile int64_t *e08 = (volatile int64_t *)(g_base + GA_G_HOLD_TICK + side * 8);
        volatile uint8_t *e00 = (volatile uint8_t *)(g_base + GA_G_HOLD_FLAG + side);
        int64_t o8 = *e08; uint8_t o0 = *e00;
        if (tick > o8) *e08 = tick;
        *e00 = 0;
        logf_("MENU_OFF_FIXUP side=%u release_tick=%lld: e08 %lld -> %lld, hold flag %u -> 0", side, (long long)tick, (long long)o8, (long long)*e08, o0);
    }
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
    if (g_role == ROLE_GUEST && is_rx_sock(s) && !g_pre_sent && InterlockedCompareExchange(&g_link, 0, 0) != 0) send_preamble(s);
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
    if (g_debug) __try {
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
    if (g_debug) __try {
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

// stage 18 (role menu): the game dials on its MAIN thread with a blocking connect (OS timeout ~21 s). The control handshake has just succeeded, so the host is there; this only bounds the rare case that it
// vanished in between: the connect runs non-blocking and is waited for at most 3 s, then the socket is put back to blocking mode (the game sets non-blocking itself after a successful dial).
static volatile LONG g_bounded_dial;
static int bounded_connect(SOCKET s, const struct sockaddr *a, int l, int ms) {
    u_long nb = 1; ioctlsocket(s, FIONBIO, &nb);
    int cr = o_connect(s, a, l);
    if (cr != 0 && WSAGetLastError() == WSAEWOULDBLOCK) {
        fd_set wr, ex; FD_ZERO(&wr); FD_ZERO(&ex); FD_SET(s, &wr); FD_SET(s, &ex); struct timeval tv; tv.tv_sec = ms / 1000; tv.tv_usec = (ms % 1000) * 1000;
        int n = select(0, NULL, &wr, &ex, &tv);
        if (n > 0 && FD_ISSET(s, &wr) && !FD_ISSET(s, &ex)) cr = 0;
        else { int se = WSAETIMEDOUT, sl = sizeof se; if (n > 0) getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&se, &sl); if (!se) se = WSAECONNREFUSED; WSASetLastError(se); cr = SOCKET_ERROR; logf_("API: the game's dial did not complete within %d ms (error %d)", ms, se); }
    }
    int e = WSAGetLastError(); nb = 0; ioctlsocket(s, FIONBIO, &nb); WSASetLastError(e);
    return cr;
}
static int WSAAPI h_connect(SOCKET s, const struct sockaddr *a, int l) {
    struct sockaddr_in to; int link = steer_connect(a, l, &to);
    if (link < 0) { WSASetLastError(WSAECONNREFUSED); return SOCKET_ERROR; }
    const struct sockaddr *use = link ? (const struct sockaddr *)&to : a; int ul = link ? (int)sizeof to : l;
    int r = (link && g_role == ROLE_GUEST && InterlockedCompareExchange(&g_bounded_dial, 1, 1)) ? bounded_connect(s, use, ul, 3000) : o_connect(s, use, ul); SAVE_ERR;
    char ab[80], x[100]; snprintf(x, sizeof x, "addr=%s", addr_str(use, ul, ab, sizeof ab));
    log_data("connect", s, l, r, r < 0 ? e_ : 0, NULL, 0, x);
    note_connect(s, use, ul, r, e_, link);
    REST_ERR; return r;
}
static int WSAAPI h_WSAConnect(SOCKET s, const struct sockaddr *a, int l, LPWSABUF c1, LPWSABUF c2, LPQOS q1, LPQOS q2) {
    struct sockaddr_in to; int link = steer_connect(a, l, &to);
    if (link < 0) { WSASetLastError(WSAECONNREFUSED); return SOCKET_ERROR; }
    const struct sockaddr *use = link ? (const struct sockaddr *)&to : a; int ul = link ? (int)sizeof to : l;
    int r = o_WSAConnect(s, use, ul, c1, c2, q1, q2); SAVE_ERR;
    char ab[80], x[100]; snprintf(x, sizeof x, "addr=%s", addr_str(use, ul, ab, sizeof ab));
    log_data("WSAConnect", s, l, r, r != 0 ? e_ : 0, NULL, 0, x);
    note_connect(s, use, ul, r, e_, link);
    REST_ERR; return r;
}
static volatile LONG g_game_bind_lo;            // stage 21: every host: the game's own listener (it binds 0.0.0.0:<game port> itself) is bound to 127.0.0.1 on an EPHEMERAL port instead (the mod owns <bind>:<game port>)
static volatile LONG g_game_lport;              // the internal port the OS gave it (0 = none yet)
// stage 21 (host): the game's own listener is bound to 127.0.0.1 on an internal port and nothing but this hook ever gives it a guest. ACCEPT SUBSTITUTION: when the game polls accept() and guest 1's
// connection has already passed the mod's front door (preamble + key check + nonce bound to its control link), that socket - the preamble consumed, nothing else read - is handed to the game as if
// its own listener had accepted it. No bytes are copied, the host relay keeps working on the very socket the game uses. A connection that reached the internal listener on its own (a local program;
// the mod never connects there) is closed here and never becomes the game's guest.
static SOCKET WSAAPI h_accept(SOCKET s, struct sockaddr *a, int *l) {
    SOCKET r = o_accept(s, a, l); SAVE_ERR;
    if (g_role == ROLE_HOST && InterlockedCompareExchange(&g_game_bind_lo, 1, 1)) {
        if (r != INVALID_SOCKET) {
            LONG n = InterlockedIncrement(&g_n_loc_refused); char ab[80]; addr_log(a, a && l ? *l : 0, ab, sizeof ab);
            if (n <= 5 || n % 100 == 0) logf_("FRONT: a connection reached the game's internal listener without the mod's door (%s): closed, it cannot become a guest (%ld so far)", ab, (long)n);
            o_closesocket(r); r = INVALID_SOCKET; e_ = WSAEWOULDBLOCK;
        }
        if (r == INVALID_SOCKET && e_ == WSAEWOULDBLOCK && g_g1_ready != INVALID_SOCKET) {      // (unlocked pre-check: the common polling case takes no lock)
            EnterCriticalSection(&g_rcs);
            if (g_g1_ready != INVALID_SOCKET && g_s1 == INVALID_SOCKET) {
                r = g_g1_ready; g_g1_ready = INVALID_SOCKET; u_long nb = 1; ioctlsocket(r, FIONBIO, &nb);
                if (a && l && *l >= (int)sizeof(struct sockaddr_in)) { memcpy(a, &g_g1_peer, sizeof g_g1_peer); *l = (int)sizeof g_g1_peer; }
                host_s1_up(r); e_ = 0;
                logf_("G1 relay: the host game accepted guest 1's authenticated connection (socket %llu): it talks to the guest directly from here on", (unsigned long long)r);
            }
            LeaveCriticalSection(&g_rcs);
        }
    }
    if (r == INVALID_SOCKET && e_ == WSAEWOULDBLOCK) { REST_ERR; return r; }  // polling noise
    char ab[80], x[100]; snprintf(x, sizeof x, "peer=%s", (r != INVALID_SOCKET && a && l) ? addr_str(a, *l, ab, sizeof ab) : "");
    log_data("accept", s, 0, (long long)r, r == INVALID_SOCKET ? e_ : 0, NULL, 0, x);
    REST_ERR; return r;
}
static int WSAAPI h_bind(SOCKET s, const struct sockaddr *a, int l) {
    struct sockaddr_in lo; int rewritten = 0;
    if (g_role == ROLE_HOST && InterlockedCompareExchange(&g_game_bind_lo, 1, 1) && a && l >= (int)sizeof lo && a->sa_family == AF_INET && ((const struct sockaddr_in *)a)->sin_addr.s_addr == 0 && ntohs(((const struct sockaddr_in *)a)->sin_port) == (u_short)g_cfg.game_port) {
        lo = *(const struct sockaddr_in *)a; lo.sin_addr.s_addr = htonl(INADDR_LOOPBACK); lo.sin_port = 0; a = (const struct sockaddr *)&lo; l = (int)sizeof lo; rewritten = 1;      // (the game passes a 128-byte length for its 16-byte address)
    }
    int r = o_bind(s, a, l); SAVE_ERR;
    if (rewritten) {
        struct sockaddr_in bn; int bl = sizeof bn;
        if (r == 0 && getsockname(s, (struct sockaddr *)&bn, &bl) == 0) { InterlockedExchange(&g_game_lport, ntohs(bn.sin_port)); logf_("FRONT: the game's own listener is bound to 127.0.0.1:%d (internal, this PC only; the mod owns the public port %d)", ntohs(bn.sin_port), g_cfg.game_port); }
        else logf_("FRONT: the game's own listener could not be moved to 127.0.0.1 (error %d)", e_);
    }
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
    for (int i = 0; i < g_nprobed; i++) if (g_probed[i] == s) { g_probed[i] = g_probed[--g_nprobed]; break; }
    if (g_role == ROLE_HOST && s == g_s1) host_s1_down();
    if (g_role == ROLE_GUEST && s == g_rxsock) { g_rxsock = INVALID_SOCKET; g_recv_pending_eof = g_recv_pending_err = 0; InterlockedExchange(&g_gidx_known, 0); InterlockedExchange(&g_link, 0); g_pre_sent = 0; }
    REST_ERR; return r;
}

static MH_STATUS hook_one(HMODULE ws, const char *name, void *det, void **orig) {
    FARPROC t = GetProcAddress(ws, name);
    if (!t) { logf_("hook %s: not exported", name); return MH_ERROR_FUNCTION_NOT_FOUND; }
    MH_STATUS st = MH_CreateHook((LPVOID)t, det, orig);
    logf_("hook %s: target=%p create=%s", name, (void *)t, MH_StatusToString(st));
    return st;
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
static wchar_t g_suffix[320];          // title suffix currently wanted: " [LABEL] with Alice, Bob" (host) / " [GUEST 2: Bob] host Carol" (guest)
static wchar_t g_applied[320];         // the suffix this thread appended last (so a changed roster replaces it instead of piling up)
static CRITICAL_SECTION g_title_cs; static int g_title_on;
static char g_ovl_note[48];            // stage 19: non-empty = the in-game panel is off although it was wanted: the title says so (ovlhook.h)
static void title_update(void) {
    if (!g_title_on) return;
    const char *lab = g_cfg.label[0] ? g_cfg.label : (g_role == ROLE_HOST ? "HOST" : g_role == ROLE_GUEST ? "GUEST" : "");
    StIn in; memset(&in, 0, sizeof in);
    in.role = g_role; in.dormant = (int)InterlockedCompareExchange(&g_dormant, 0, 0); in.solo = (int)InterlockedCompareExchange(&g_solo, 0, 0);
    in.slot_state = (int)InterlockedCompareExchange(&g_slot_state, 0, 0); in.slot_reason = (int)InterlockedCompareExchange(&g_slot_reason, 0, 0);
    in.idx = g_idx(); in.ctl_connected = (int)InterlockedCompareExchange(&g_ctl_connected, 0, 0); in.ever_joined = (int)InterlockedCompareExchange(&g_ever_joined, 0, 0);
    char u8[600]; StTxt tx; memset(&tx, 0, sizeof tx);
    EnterCriticalSection(&g_title_cs);
    in.players = g_snap_players;
    tx.state = st_state(&in); tx.label = lab; tx.idx = in.idx; tx.own = (in.idx > 0 && in.idx <= NG_MAX && g_snap_pr[in.idx]) ? g_snap_nm[in.idx] : ""; tx.host = g_snap_host; tx.players = g_snap_players; tx.names = g_snap_names;
    int stv = tx.state; int k = st_title(u8, sizeof u8, &tx);
    if (!k && lab[0]) snprintf(u8, sizeof u8, " [%s]", lab);       // passive role with a label: the label only
    if (g_ovl_note[0]) { size_t l = strlen(u8); snprintf(u8 + l, sizeof u8 - l, " [multiplayer panel: %s - press the hotkey for help]", g_ovl_note); }
    wchar_t w[320]; if (MultiByteToWideChar(CP_UTF8, 0, u8, -1, w, 320) <= 0) { w[0] = 0; }
    wcsncpy(g_suffix, w, 319); g_suffix[319] = 0; LeaveCriticalSection(&g_title_cs);
    if (g_role == ROLE_HOST || g_role == ROLE_GUEST) { EnterCriticalSection(&g_ntc_cs); ntc_state(&g_ntc, stv, (int64_t)GetTickCount64()); LeaveCriticalSection(&g_ntc_cs); }       // stage 16: one in-game notice per failure state entered
}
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
        title_update();                                   // stage 14: the tag follows the state (derived afresh every round; a changed state REPLACES the previous tag below)
        struct FindW f = { GetCurrentProcessId(), NULL };
        EnumWindows(find_main, (LPARAM)&f);
        if (f.hw) {
            wchar_t cur[700]; int n = GetWindowTextW(f.hw, cur, 400); wchar_t want[320];
            EnterCriticalSection(&g_title_cs); wcscpy(want, g_suffix); LeaveCriticalSection(&g_title_cs);
            size_t al = wcslen(g_applied), wl = wcslen(want);
            if (n > 0) {
                size_t cl = (size_t)n;
                if (al && cl >= al && !wcscmp(cur + cl - al, g_applied)) { cl -= al; cur[cl] = 0; }          // strip what we appended before
                else if (al && cl >= al) { /* title was reset by the game: nothing of ours left */ }
                if (!(al == wl && !wcscmp(g_applied, want) && cl + al == (size_t)n)) {
                    wcscat(cur, want); SetWindowTextW(f.hw, cur); wcscpy(g_applied, want);
                    char u8[1500]; WideCharToMultiByte(CP_UTF8, 0, cur, -1, u8, sizeof u8, NULL, NULL);
                    logf_("window label applied (#%d): \"%s\"", ++applied, u8);
                }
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
#define P3_TAG 0x35504c33u      // "3LP5": change when wire format / semantics change; peers with a different tag disagree => pool3 off
#define RVA_SWAP GA_FN_COOP_SWAP
#define RVA_TICKFN GA_FN_SIM_TICK_FN
#define RVA_START GA_FN_COOP_START
#define RVA_MYHASH GA_FN_LOCKSTEP_MY_HASH
#define G_BA9_RVA GA_G_COOP_SIDE
#define G_TICKNO_RVA GA_G_TICKNO
#define G_BATCH_RVA GA_G_BATCH
#define G_BATCHN_RVA GA_G_BATCHN
#define G_KIND2ITEM_RVA GA_D_KIND2ITEM

static P3 g_p3;
static P3Neg g_neg;                       // host: what the guests announced (guarded by g_rcs)
static void (*o_start)(uint64_t, void *, void *);
static void (*o_myhash)(void *);
void *g_p3_orig_swap;                     // MinHook trampoline of FUN_1402f0f30 (non-static: referenced from the asm stub)
static uint64_t g_n_hash_p3;

// ---- runtime verification: exact bytes of every function / call site this logic assumes (FNV-64 of the file's windows, computed offline
// from game-copy\zombies-arent-real.exe). A different build => pool3 stays off and says why. ----
typedef struct { const char *name; uint32_t rva, len; uint64_t fnv; } P3Win;
static const P3Win g_p3wins[] = {
    { "swap FUN_1402f0f30", GA_WIN_SWAP, GA_WIN_SWAP_LEN, GA_WIN_SWAP_FNV },
    { "tick FUN_140188d00", GA_WIN_TICKFN, GA_WIN_TICKFN_LEN, GA_WIN_TICKFN_FNV },
    { "lockstep_my_hash", GA_WIN_MYHASH, GA_WIN_MYHASH_LEN, GA_WIN_MYHASH_FNV },
    { "start FUN_1402e62b0 prologue", GA_WIN_START_PROLOGUE, GA_WIN_START_PROLOGUE_LEN, GA_WIN_START_PROLOGUE_FNV },
    { "Start swap site A (2E6CAA)", GA_WIN_START_SITE_A, GA_WIN_START_SITE_A_LEN, GA_WIN_START_SITE_A_FNV },
    { "Start swap site B (2E6ED0)", GA_WIN_START_SITE_B, GA_WIN_START_SITE_B_LEN, GA_WIN_START_SITE_B_FNV },
    { "tick swap sites (3DD16F/3DD179)", GA_WIN_TICK_SITES, GA_WIN_TICK_SITES_LEN, GA_WIN_TICK_SITES_FNV },
    { "batch entry load (RBX=entry, 3DD3BF)", GA_WIN_BATCH_LOAD, GA_WIN_BATCH_LOAD_LEN, GA_WIN_BATCH_LOAD_FNV },
    { "exec swap sites (3DD7AF/3DD7C6) + side compare", GA_WIN_EXEC_SITES, GA_WIN_EXEC_SITES_LEN, GA_WIN_EXEC_SITES_FNV },
};
static NOINLINE uint64_t fnv64(const uint8_t *p, size_t n) { uint64_t h = 14695981039346656037ULL; for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; } return h; }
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
#define SL_LOADOUT(s) ((s) == 0 ? GA_G_LOADOUT_MINE : GA_G_LOADOUT_PARTNER)
#define SL_STOCK(s)   ((s) == 0 ? GA_G_STOCK_MINE : GA_G_STOCK_PARTNER)
#define SL_RECH(s)    ((s) == 0 ? GA_G_RECH_MINE : GA_G_RECH_PARTNER)
#define SL_SPENT(s)   ((s) == 0 ? GA_G_SPENT_MINE : GA_G_SPENT_PARTNER)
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
    const size_t b0 = GA_G_LOADOUT_MINE, sz = GA_G_POOL_BLOCK_END - GA_G_LOADOUT_MINE;
    uint8_t *mem = g_base + b0, *buf = (uint8_t *)malloc(sz * 2);
    if (!buf) { snprintf(why, wn, "out of memory"); return 0; }
    uint8_t *snap = buf, *exp = buf + sz;
    memcpy(snap, mem, sz); memcpy(exp, snap, sz);
    static const struct { size_t m, p, n; } f[4] = { { GA_G_LOADOUT_MINE, GA_G_LOADOUT_PARTNER, GA_POOL_SZ_LOADOUT }, { GA_G_STOCK_MINE, GA_G_STOCK_PARTNER, GA_POOL_SZ_STOCK }, { GA_G_RECH_MINE, GA_G_RECH_PARTNER, GA_POOL_SZ_RECH }, { GA_G_SPENT_MINE, GA_G_SPENT_PARTNER, GA_POOL_SZ_SPENT } };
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
    for (int id = 0; id < g_p3.np; id++) {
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
    case GA_SITE_START1: return SITE_START1;
    case GA_SITE_START2: return SITE_START2;
    case GA_SITE_TICK_IN: return SITE_TICK_IN;
    case GA_SITE_TICK_OUT: return SITE_TICK_OUT;
    case GA_SITE_EXEC_IN: return SITE_EXEC_IN;
    case GA_SITE_EXEC_OUT: return SITE_EXEC_OUT;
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
    if (!p3_exec_origin_n(g_p3.local, g_p3.np, side, key, ba9, origin, &w)) { snprintf(why, wn, "%s (side=%u key=0x%08x ba9=%u)", w, side, key, ba9); return 0; }
    g_ex.origin = *origin; g_ex.side = side; g_ex.key = key; g_ex.kind = pl[1];
    g_ex.item = g_ex.kind < 22 ? (unsigned)*(g_base + G_KIND2ITEM_RVA + g_ex.kind) : 255u;
    return 1;
}
static NOINLINE void p3c_swap_pre_body(uint64_t ret, uint64_t rbx);
static NOINLINE void p3c_swap_post_body(uint64_t ret, uint64_t rbx);
void p3c_swap_pre(uint64_t ret, uint64_t rbx) { __try { p3c_swap_pre_body(ret, rbx); } __except (1) { logf_("EXCEPTION in p3c_swap_pre: pool3 substitution disabled"); g_p3.broken = 1; } }
void p3c_swap_post(uint64_t ret, uint64_t rbx) { __try { p3c_swap_post_body(ret, rbx); } __except (1) { logf_("EXCEPTION in p3c_swap_post: pool3 substitution disabled"); g_p3.broken = 1; } }
static NOINLINE void p3c_swap_pre_body(uint64_t ret, uint64_t rbx) {
    {
        if (!g_p3.ready || g_p3.broken) return;
        int site = p3_site(ret), origin = -1;
        if (site == SITE_NONE) { p3_violation(&g_p3, "FUN_1402f0f30 called from unexpected return address rva 0x%x", (unsigned)(ret - (uint64_t)g_base)); return; }
        if (site == SITE_EXEC_IN) {
            char why[240];
            if (!p3_exec_lookup(rbx, &origin, why, sizeof why)) { p3_violation(&g_p3, "exec swap-in: %s", why); return; }
        }
        p3_swap_pre(&g_p3, site, origin);
    }
}
static NOINLINE void p3c_swap_post_body(uint64_t ret, uint64_t rbx) {
    (void)rbx;
    {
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
    }
}

// =====================================================================================
// stage 10: CURSORS - every player sees every other player's cursor, name plate and pings (presentation only; see cursors.h and stage10\analysis\cursors.md).
// The game keeps ONE remote-cursor state (visible byte rva 0x655020, world x/y floats 0x655024/0x655028, partner name string 0x6c7d20/0x6c7d28, colours from the config cells
// 0x6afc88..0x6afca7) and draws it with code that is INLINED in two big functions (a dot + underline in 362CD0, the name plate in 36ECA0). The mod does not add a renderer: it runs the
// game's own drawing code once more per extra player, by "loop-back" detours at the entry and the exit of each of the two inlined blocks. At the entry the registers are saved; at the
// exit, while players remain, the next player's state is substituted (visible, x, y, name, colours), all registers are restored and control jumps back to the start of the block. The
// game's OWN partner state is substituted back and drawn LAST, so when the block is finally left the registers and every global are exactly what the unmodified game would have.
// Nothing hashed, nothing simulated and nothing sent is touched. Any unexpected state => the feature disables itself at run time with one log line.
// =====================================================================================
static const P3Win g_curwins[] = {
    { "cursor dot + underline block (inlined in FUN_140362cd0)", GA_WIN_CUR_BLOCK_A, GA_WIN_CUR_BLOCK_A_LEN, GA_WIN_CUR_BLOCK_A_FNV },
    { "cursor name plate block (inlined in FUN_14036eca0)", GA_WIN_CUR_BLOCK_B, GA_WIN_CUR_BLOCK_B_LEN, GA_WIN_CUR_BLOCK_B_FNV },
    { "Mark handler (coop_handle case 20)", GA_WIN_MARK_HANDLER, GA_WIN_MARK_HANDLER_LEN, GA_WIN_MARK_HANDLER_FNV },
    { "ping ageing (frame function)", GA_WIN_PING_AGEING, GA_WIN_PING_AGEING_LEN, GA_WIN_PING_AGEING_FNV },
    { "ping ring loop + colour selection (inlined in FUN_140362cd0)", GA_WIN_PING_RING, GA_WIN_PING_RING_LEN, GA_WIN_PING_RING_FNV },
    { "local ping insertion (FUN_1400589e0)", GA_WIN_PING_LOCAL_INSERT, GA_WIN_PING_LOCAL_INSERT_LEN, GA_WIN_PING_LOCAL_INSERT_FNV },
};
#include "curhook.h"
static NOINLINE float rd_f32(const void *p) { return *(volatile const float *)p; }
static int cur_verify(char *why, size_t wn) {
    for (unsigned i = 0; i < sizeof g_curwins / sizeof *g_curwins; i++) {
        const P3Win *w = &g_curwins[i]; uint64_t h = 0;
        __try { h = fnv64(g_base + w->rva, w->len); } __except (1) { snprintf(why, wn, "access violation reading window '%s'", w->name); return 0; }
        if (h != w->fnv) { snprintf(why, wn, "code window '%s' @rva 0x%x differs (fnv %016llx, expected %016llx): not the game build this was written for", w->name, w->rva, (unsigned long long)h, (unsigned long long)w->fnv); return 0; }
    }
    float lim = 0; __try { lim = rd_f32(cur_p(CUR_RVA_LIM)); } __except (1) { snprintf(why, wn, "cannot read the range limit"); return 0; }
    if (lim != CUR_LIM_DEFAULT) { snprintf(why, wn, "the game's coordinate range limit is %g, expected %g", (double)lim, (double)CUR_LIM_DEFAULT); return 0; }
    return 1;
}
// roster (host: from the session; guest: from the host) -> who is in the session + their names
static void cur_roster(const Roster *r) {
    if (InterlockedCompareExchange(&g_cur_state, 0, 0) == 0) return;
    unsigned m = 0; char nm[CUR_P][CUR_NAME]; memset(nm, 0, sizeof nm);
    for (int i = 0; i <= NG_MAX; i++) if (r->present[i]) { m |= 1u << i; strncpy(nm[i], r->name[i], CUR_NAME - 1); }
    EnterCriticalSection(&g_cur_cs); cur_ids_refresh(); disp_roster(&g_disp, m, (const char (*)[CUR_NAME])nm); LeaveCriticalSection(&g_cur_cs);
}
static void cur_display_cb(void *ud, int origin, int is_mark, int vis, float x, float y) {      // host relay (origin >= 2) and guest control frames
    (void)ud; if (InterlockedCompareExchange(&g_cur_state, 1, 1) != 1) return;
    EnterCriticalSection(&g_cur_cs); cur_ids_refresh();
    if (is_mark) disp_mark(&g_disp, origin, x, y, (int64_t)GetTickCount64()); else if (disp_shown(&g_disp, origin)) disp_cursor(&g_disp, origin, vis, x, y);
    LeaveCriticalSection(&g_cur_cs);
}
#ifdef ZAR_DEV
static void cur_selftest_stats(void) {
    static uint64_t p_set[CUR_P], p_it[2][CUR_P], p_ent[2], p_ok[2], p_pass[2], p_nat[2], p_ping, p_mark, p_pc, p_pr;
    char a[200], b[200]; int ka = 0, kb = 0; uint64_t se[CUR_P]; EnterCriticalSection(&g_cur_cs); for (int o = 0; o < CUR_P; o++) se[o] = g_disp.n_set[o]; uint64_t nm = g_disp.n_mark; LeaveCriticalSection(&g_cur_cs);
    a[0] = b[0] = 0;
    for (int o = 0; o < CUR_P; o++) { if (se[o] != p_set[o]) ka += snprintf(a + ka, sizeof a - ka, " o%d=+%llu", o, (unsigned long long)(se[o] - p_set[o])); p_set[o] = se[o]; }
    char d[2][160]; for (int s = 0; s < 2; s++) { int kd = 0; d[s][0] = 0; for (int o = 0; o < CUR_P; o++) { uint64_t v = g_cst[s].iters[o]; if (v != p_it[s][o]) kd += snprintf(d[s] + kd, sizeof d[s] - kd, " o%d=+%llu", o, (unsigned long long)(v - p_it[s][o])); p_it[s][o] = v; } }
    (void)kb;
    logf_("CURSORS stat: states received:%s | marks received +%llu, added to the game's ping list +%llu | site A: entries +%llu (game state ok +%llu) passes +%llu iterations:%s own-partner +%llu | ping rings: colour hook calls +%llu recoloured +%llu | site B: entries +%llu (ok +%llu) passes +%llu iterations:%s own-partner +%llu | state=%ld",
          a[0] ? a : " none", (unsigned long long)(nm - p_mark), (unsigned long long)(g_cur_pings_added - p_ping),
          (unsigned long long)(g_cst[0].entry - p_ent[0]), (unsigned long long)(g_cst[0].ok_entry - p_ok[0]), (unsigned long long)(g_cst[0].passes - p_pass[0]), d[0][0] ? d[0] : " none", (unsigned long long)(g_cst[0].nat_iter - p_nat[0]), (unsigned long long)(g_cur_ping_calls - p_pc), (unsigned long long)(g_cur_ping_recol - p_pr),
          (unsigned long long)(g_cst[1].entry - p_ent[1]), (unsigned long long)(g_cst[1].ok_entry - p_ok[1]), (unsigned long long)(g_cst[1].passes - p_pass[1]), d[1][0] ? d[1] : " none", (unsigned long long)(g_cst[1].nat_iter - p_nat[1]), (long)g_cur_state);
    p_mark = nm; p_ping = g_cur_pings_added; p_pc = g_cur_ping_calls; p_pr = g_cur_ping_recol; for (int s = 0; s < 2; s++) { p_ent[s] = g_cst[s].entry; p_ok[s] = g_cst[s].ok_entry; p_pass[s] = g_cst[s].passes; p_nat[s] = g_cst[s].nat_iter; }
}
#endif
static int cursors_install(void) {      // called once from the init thread, after MH_Initialize and before MH_EnableHook(all)
    g_cur_cfg = g_cfg.cursors && (g_role == ROLE_HOST || g_role == ROLE_GUEST || g_role == ROLE_MENU); g_cur_selftest = g_cur_cfg && g_cfg.cursor_selftest && g_role != ROLE_MENU;
    disp_init(&g_disp, CUR_LIM_DEFAULT); g_disp.selftest = g_cur_selftest; 
    if (!g_cur_cfg) { logf_("CURSORS disabled (%s): the game's own two-player cursor and pings only", !g_cfg.cursors ? "cursors = 0 / ZAR_CURSORS=0" : "role is not host or guest"); return 0; }
    char why[400];
    if (!cur_verify(why, sizeof why)) { logf_("CURSORS disabled (%s)", why); return 0; }
    int ok = 1; MH_STATUS st[CUR_SITE_N]; void *stub[CUR_SITE_N] = { (void *)cur_stub_a_entry, (void *)cur_stub_a_exit, (void *)cur_stub_b_entry, (void *)cur_stub_b_exit };
    for (int i = 0; i < CUR_SITE_N; i++) { st[i] = MH_CreateHook((LPVOID)(g_base + g_cur_hook_rva[i]), stub[i], (LPVOID *)&g_cur_tramp[i]); if (st[i] != MH_OK) ok = 0; }
    if (!ok) { for (int i = 0; i < CUR_SITE_N; i++) if (st[i] == MH_OK) MH_RemoveHook((LPVOID)(g_base + g_cur_hook_rva[i])); logf_("CURSORS disabled (could not create the draw hooks: %s %s %s %s)", MH_StatusToString(st[0]), MH_StatusToString(st[1]), MH_StatusToString(st[2]), MH_StatusToString(st[3])); return 0; }
    {   // stage 11: per-player ping colours. Optional: if this hook cannot be created the extra cursors still work and pings stay guest-coloured.
        MH_STATUS ps = MH_CreateHook((LPVOID)(g_base + CUR_PING_RVA), (LPVOID)cur_stub_p, (LPVOID *)&g_cur_tramp[4]);
        if (ps == MH_OK) g_cur_ping_hooked = 1; else logf_("CURSORS: ping colour hook not created (%s): every other player's ping is drawn in the guest colour (stage 10 behaviour)", MH_StatusToString(ps));
    }
    InterlockedExchange(&g_cur_state, 1);
    logf_("CURSORS enabled: code windows verified (6), %d draw hooks created (dot A %x/%x, name plate B %x/%x); every other player's cursor, name and pings are drawn by the game's own code%s",
          CUR_SITE_N, g_cur_hook_rva[0], g_cur_hook_rva[1], g_cur_hook_rva[2], g_cur_hook_rva[3], DEV_STR(g_cur_selftest, "; SELF-TEST synthetic cursors ON (ZAR_CURSOR_SELFTEST)"));
    if (g_cur_ping_hooked) logf_("CURSORS ping colours ON: ring colour hook at rva 0x%x; every ping is drawn in its player's cursor colour (own pings too, on every machine)", CUR_PING_RVA);
    return 1;
}

// =====================================================================================
// stage 16: in-game messages (msghook.h / notice.h). Two hooks, both on verified code: the game's free_all(temp allocator) FUN_1400798d0 (acts only when called from the frame function's own
// call site, which runs once per frame on every screen before anything is drawn, with the frame's Context in R8) shows queued notices through the game's own coop_say; tr_format FUN_1400ba740 gets the roster text as the {name} argument of the two
// standing co-op status lines. See analysis\ingame-messages.md for the disassembly this rests on.
// =====================================================================================
static const P3Win g_msgwins[] = {
    { "coop_say (flash / menu status line), whole function", MSG_RVA_SAY, GA_WIN_COOP_SAY_LEN, GA_WIN_COOP_SAY_FNV },
    { "free_all(temp allocator, loc, Ctx) - the whole function", MSG_RVA_LAYER, GA_WIN_FREE_ALL_LEN, GA_WIN_FREE_ALL_FNV },
    { "frame function: the once-per-frame call of it (after the event queue, before any screen)", MSG_RVA_SITEWIN, GA_WIN_FRAME_FREE_CALL_LEN, GA_WIN_FRAME_FREE_CALL_FNV },
    { "tr_format (prologue, lang lookup)", MSG_RVA_TR, GA_WIN_TR_FORMAT_LEN, GA_WIN_TR_FORMAT_FNV },
};
static int msg_key_ok(uint32_t rva, const char *text) {      // the key header at base+rva = {ptr to the key text, length}
    const uint8_t *h = g_base + rva; const uint8_t *p = (const uint8_t *)(uintptr_t)rd_i64(h); int64_t n = rd_i64(h + 8); size_t tl = strlen(text);
    if (n != (int64_t)tl || !p) return 0;
    return memcmp(p, text, tl) == 0;
}
static int msg_verify(char *why, size_t wn) {
    for (unsigned i = 0; i < sizeof g_msgwins / sizeof *g_msgwins; i++) {
        const P3Win *w = &g_msgwins[i]; uint64_t h = 0;
        __try { h = fnv64(g_base + w->rva, w->len); } __except (1) { snprintf(why, wn, "access violation reading window '%s'", w->name); return 0; }
        if (h != w->fnv) { snprintf(why, wn, "code window '%s' @rva 0x%x differs (fnv %016llx, expected %016llx): not the game build this was written for", w->name, w->rva, (unsigned long long)h, (unsigned long long)w->fnv); return 0; }
    }
    int ko = 0; __try { ko = msg_key_ok(MSG_RVA_KEY_CONN, "coop.status.connected") && msg_key_ok(MSG_RVA_KEY_GLOBE, "globe.coop_connected"); } __except (1) { ko = 0; }
    if (!ko) { snprintf(why, wn, "the status-line key headers do not hold the expected key texts"); return 0; }
    return 1;
}
// stage 18: msg_install is split so that role menu can install ONLY the main-thread hook while idle (msg_layer_only) and add the status-line hook with the first session (msg_tr_only).
static int msg_setup(char *why, size_t wn) {        // verify the code windows and set the image bounds / addresses the hooks use (no hook yet)
    if (!msg_verify(why, wn)) return 0;
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(g_base + ((IMAGE_DOS_HEADER *)g_base)->e_lfanew);
    g_msg_lo = (uint64_t)(uintptr_t)g_base; g_msg_hi = g_msg_lo + nt->OptionalHeader.SizeOfImage;
    g_msg_site_lo = (uintptr_t)(g_base + MSG_RVA_SITE); g_msg_site_hi = g_msg_site_lo + 1; g_msg_say = (void (*)(const void *, void *))(void *)(g_base + MSG_RVA_SAY); g_msg_key[0] = g_base + MSG_RVA_KEY_CONN; g_msg_key[1] = g_base + MSG_RVA_KEY_GLOBE;
    return 1;
}
static int msg_install(const char *where) {      // after MH_Initialize; creates (does not enable) the two hooks; 1 = ready
    DEV_FLAG(g_msg_selftest, "ZAR_MSG_SELFTEST");
    if (!g_cfg.messages) { logf_("MSG disabled (messages = 0 / ZAR_MESSAGES=0): no in-game notices, no roster in the status lines; the window title is the only status"); return 0; }
    char why[400];
    if (!msg_setup(why, sizeof why)) { logf_("MSG disabled (%s)", why); return 0; }
    MH_STATUS s1 = MH_CreateHook((LPVOID)(g_base + MSG_RVA_LAYER), (LPVOID)msg_layer_hook, (LPVOID *)&o_msg_layer);
    MH_STATUS s2 = s1 == MH_OK ? MH_CreateHook((LPVOID)(g_base + MSG_RVA_TR), (LPVOID)msg_tr_hook, (LPVOID *)&o_msg_tr) : s1;
    if (s1 != MH_OK || s2 != MH_OK) { if (s1 == MH_OK) MH_RemoveHook((LPVOID)(g_base + MSG_RVA_LAYER)); logf_("MSG disabled (could not create the hooks: %s %s)", MH_StatusToString(s1), MH_StatusToString(s2)); return 0; }
    EnterCriticalSection(&g_ntc_cs); g_ntc.enabled = 1; LeaveCriticalSection(&g_ntc_cs);
    InterlockedExchange(&g_msg_state, 1);
    logf_("MSG enabled (%s): code windows + key headers verified; main-thread hook at rva 0x%x, acting only for the frame function's call at rva 0x%x (once per frame, every screen), status-line hook at rva 0x%x; notices through the game's coop_say (rva 0x%x)%s",
          where, MSG_RVA_LAYER, MSG_RVA_SITE, MSG_RVA_TR, MSG_RVA_SAY, DEV_STR(g_msg_selftest, "; SELF-TEST ON (ZAR_MSG_SELFTEST)"));
    return 1;
}
static int msg_layer_only(void) {                // role menu, idle: the main-thread hook alone (created AND enabled; MH_Initialize was called). msg_setup must have passed.
    MH_STATUS s = MH_CreateHook((LPVOID)(g_base + MSG_RVA_LAYER), (LPVOID)msg_layer_hook, (LPVOID *)&o_msg_layer);
    if (s != MH_OK) { logf_("MENU: the main-thread hook could not be created: %s", MH_StatusToString(s)); return 0; }
    s = MH_EnableHook((LPVOID)(g_base + MSG_RVA_LAYER));
    if (s != MH_OK) { logf_("MENU: the main-thread hook could not be enabled: %s", MH_StatusToString(s)); MH_RemoveHook((LPVOID)(g_base + MSG_RVA_LAYER)); return 0; }
    return 1;
}
static int msg_tr_only(void) {                   // first session: the status-line hook (created and enabled); the notices themselves are switched on per session (g_msg_state)
    DEV_FLAG(g_msg_selftest, "ZAR_MSG_SELFTEST");
    if (!g_cfg.messages) { logf_("MSG disabled (messages = 0 / ZAR_MESSAGES=0): no in-game notices, no roster in the status lines; the window title is the only status"); return 0; }
    MH_STATUS s = MH_CreateHook((LPVOID)(g_base + MSG_RVA_TR), (LPVOID)msg_tr_hook, (LPVOID *)&o_msg_tr);      // enabled together with the other new hooks (MH_EnableHook(all))
    if (s != MH_OK) { logf_("MSG disabled (could not create the status-line hook: %s)", MH_StatusToString(s)); return 0; }
    logf_("MSG enabled (menu session): status-line hook at rva 0x%x installed; notices are switched on per session", MSG_RVA_TR);
    return 1;
}static void msg_enable_only(void) { MH_EnableHook((LPVOID)(g_base + MSG_RVA_LAYER)); MH_EnableHook((LPVOID)(g_base + MSG_RVA_TR)); }
// ---- control channel (its own connection on the host's one public port, separate from every game stream): handshake (index assignment, key), mode negotiation, roster, pool hashes ----
// Host: one connection per guest (limit = NG_MAX), every frame length-capped (CTL_MAX_FRAME), first frame must be a valid hello within a few seconds; all parsing is in session.h.
typedef struct { SOCKET s; FrameAsm in; int sent_final; uint64_t tag; int doomed; } CtlConn;      // tag: which accepted connection holds the slot (portmux.h table); doomed: a send failed (ctlq.h code), the control thread drops the connection at its next loop (never from inside a session callback)
static CtlConn g_ctl[CTL_SLOTS];
static void ctl_slots_init(void) { for (int i = 0; i < CTL_SLOTS; i++) { g_ctl[i].s = INVALID_SOCKET; g_ctl[i].in.maxf = CTL_MAX_FRAME; g_ctl[i].in.strict = 1; g_ctl[i].tag = 0; g_ctl[i].doomed = 0; } }
// mod 21.1: every control frame goes through the per-connection queue of ctlq.h (cursor frames too: their half-sent rest is part of the same queue, so frames never interleave). Nothing sleeps under g_rcs any more:
// the control thread drains the queues on its loop and drops a connection whose queue would exceed CQ_MAX or whose socket took nothing for CQ_STALL_MS (sc_drop, the existing path).
static CtlQ g_cq[CTL_SLOTS];
static int cq_sock_send(void *ud, const uint8_t *b, int n) { int r = o_send((SOCKET)(uintptr_t)ud, (const char *)b, n, 0); if (r >= 0) return r; return WSAGetLastError() == WSAEWOULDBLOCK ? 0 : -1; }
static int ctl_send_raw(int cs, const uint8_t *f, uint32_t n) {         // host side, g_rcs held; 1 = the frame was written or queued
    CtlConn *c = &g_ctl[cs]; if (c->s == INVALID_SOCKET || c->doomed) return 0;
    int r = cq_send(&g_cq[cs], cq_sock_send, (void *)(uintptr_t)c->s, f, n, (int64_t)GetTickCount64());
    if (r < 0) { c->doomed = r; return 0; }
    return r == CQ_OK;
}
// Session callbacks (called with g_rcs held)
static void sc_send(void *ud, int cs, const uint8_t *f, uint32_t n) { (void)ud; if (cs >= 0 && cs < CTL_SLOTS && g_ctl[cs].s != INVALID_SOCKET) ctl_send_raw(cs, f, n); }
static void sc_drop(void *ud, int cs, const char *why) {
    (void)ud; if (cs < 0 || cs >= CTL_SLOTS || g_ctl[cs].s == INVALID_SOCKET) return;
    logf_("POOL3 CTL: connection in slot %d dropped (%s)", cs, why);
    cq_clear(&g_cq[cs]); g_ctl[cs].doomed = 0; o_closesocket(g_ctl[cs].s); g_ctl[cs].s = INVALID_SOCKET; fa_reset(&g_ctl[cs].in); g_ctl[cs].sent_final = 0; sess_ctl_closed(&g_S, cs);
}
static void sc_data_drop(void *ud, int g, const char *why) { (void)ud; if (g >= 2 && g <= NG_MAX && g_x[g].s != INVALID_SOCKET) { logf_("G%d data link dropped by the session (%s)", g, why); x_close_locked(g, why); } }
static void sc_log(void *ud, const char *fmt, ...) { (void)ud; va_list ap; va_start(ap, fmt); vlogf_(fmt, ap); va_end(ap); }
static void sc_cur_up(void *ud, int idx, int is_mark, int vis, float x, float y) {      // development self-test: a guest's synthetic cursor / ping (host side, g_rcs held)
    (void)ud; if (!g_cur_selftest || idx < 1 || idx > NG_MAX) return;
    if (is_mark) cur_hub_mark_set(&g_R.cur, idx, x, y, g_R.now_ms); else cur_hub_set(&g_R.cur, idx, vis, x, y);
}
static void sc_pool_hash(void *ud, int who, int pool, int64_t tick, uint64_t h) { (void)ud; relay_p3_note_pool(&g_R, who, pool, tick, h); }
static void sc_neg(void *ud, int idx, int present, int want, int ok, uint32_t tag, int plan) {
    (void)ud; if (idx < 1 || idx > NG_MAX) return;
    g_neg.g[idx].present = present; g_neg.g[idx].want = want; g_neg.g[idx].ok = ok; g_neg.g[idx].tag = tag; g_neg.g[idx].plan = plan;
    g_R.p3_ok[idx] = present ? p3neg_peer_ok(&g_neg, idx) : 0;
    if (present) logf_("POOL3 CTL: guest %d hello want=%d verified=%d tag=%08x (host tag %08x) plan3=%d", idx, want, ok, tag, P3_TAG, plan);
}
static void sc_mode_for(void *ud, int idx, int *fin, int *mode) {
    (void)ud; *fin = (int)InterlockedCompareExchange(&g_p3_latched, 1, 1); *mode = *fin ? (int)InterlockedCompareExchange(&g_p3_mode, 1, 1) : 0;
    if (*fin && *mode && !p3neg_peer_ok(&g_neg, idx)) { *mode = 0; logf_("POOL3 CTL: mode is latched ON but guest %d does not agree (flag/verification/tag): it is told OFF and cannot take part consistently", idx); }
}
// stage 16: a player name that is (or contains) the session key is replaced by its default name before it reaches the log, the title, the status lines or a notice (ntc_name decides)
static void roster_mask(Roster *r) { for (int i = 0; i <= NG_MAX; i++) if (r->present[i]) { char t[NTC_NAME + 1]; if (ntc_name(t, r->name[i], i, g_cfg.key)) sess_default_name(i, r->name[i]); } }
static void roster_apply(const Roster *r0, int mine) {     // text for the log and the window title
    Roster rm = *r0; roster_mask(&rm); const Roster *r = &rm;
    cur_roster(r);
    EnterCriticalSection(&g_ntc_cs); ntc_roster(&g_ntc, g_role == ROLE_HOST ? 0 : mine, r, (int64_t)GetTickCount64()); LeaveCriticalSection(&g_ntc_cs);      // stage 16: notices + status-line text (never calls the game)
    // stage 14: snapshot for the title (status.h): player count (host included), all names (host first), the host's name, this guest's own name
    char names[300]; int nk = 0, np = 0; names[0] = 0;
    for (int i = 0; i <= NG_MAX; i++) if (r->present[i]) { np++; if (nk < (int)sizeof names - NAME_MAX - 6) nk += snprintf(names + nk, sizeof names - nk, "%s%s", nk ? ", " : "", r->name[i]); else if (nk < (int)sizeof names - 5) { nk += snprintf(names + nk, sizeof names - nk, "..."); nk = (int)sizeof names; } }
    EnterCriticalSection(&g_title_cs);
    g_snap_players = np; strncpy(g_snap_names, names, sizeof g_snap_names - 1); g_snap_names[sizeof g_snap_names - 1] = 0;
    snprintf(g_snap_host, sizeof g_snap_host, "%s", r->present[0] ? r->name[0] : "");
    for (int i = 0; i <= NG_MAX; i++) { g_snap_pr[i] = r->present[i]; snprintf(g_snap_nm[i], sizeof g_snap_nm[i], "%s", r->name[i]); }
    (void)mine; LeaveCriticalSection(&g_title_cs);
    rt_note_players(np);
    title_update();
}
// stage 10: relay the guests' cursors / pings to the guests that cannot see them natively (cursors.h). Called with g_rcs held on every loop of the control thread. It never blocks: a frame goes out only
// if the socket takes it at once, otherwise it simply waits (cursor states coalesce to the latest one); the half-sent rest is part of the connection's queue (ctlq.h), drained before any other control frame is written.
static int ctl_cur_try(int cs, const uint8_t *f, uint32_t n) {
    CtlConn *c = &g_ctl[cs];
    if (c->s == INVALID_SOCKET || c->doomed || n > 16) return 0;
    int r = cq_try(&g_cq[cs], cq_sock_send, (void *)(uintptr_t)c->s, f, n, (int64_t)GetTickCount64());
    if (r < 0) { c->doomed = r; return 0; }
    return r == CQ_OK;
}
static void cur_host_pump(void) {
    if (InterlockedCompareExchange(&g_cur_state, 1, 1) != 1) return;
    __try {
        unsigned pm = 1; for (int i = 1; i <= NG_MAX; i++) if (sess_connected(&g_S, i)) pm |= 1u << i;
        int64_t now = (int64_t)GetTickCount64();
        for (int i = 0; i < CTL_SLOTS; i++) {
            if (g_ctl[i].s == INVALID_SOCKET || !g_S.c[i].bound_idx) continue;
            int j = g_S.c[i].bound_idx; CurOut it[12];
            cur_hub_prune(&g_R.cur, j, pm);
            int k = cur_hub_collect(&g_R.cur, j, pm, now, it, 12);
            for (int q = 0; q < k; q++) {
                uint8_t f[16]; uint32_t n = it[q].is_mark ? cur_enc_mark(f, it[q].origin, it[q].x, it[q].y) : cur_enc_cur(f, it[q].origin, it[q].vis, it[q].x, it[q].y);
                int ok = ctl_cur_try(i, f, n); cur_hub_done(&g_R.cur, j, &it[q], ok); if (!ok) break;
            }
        }
    } __except (1) { cur_fail("exception in the host cursor relay"); }
}
// stage 21: the control connections are accepted and told apart from data connections by the front door (front_thread, below); this thread only serves the ones installed in g_ctl[]
static DWORD WINAPI ctl_host_thread(LPVOID lp) {
    (void)lp; WSADATA wd; WSAStartup(MAKEWORD(2, 2), &wd);
    ULONGLONG lat_t0 = 0, lat_log = 0;                  // (stage 18: per thread run)
    while (!InterlockedCompareExchange(&g_stop, 0, 0)) {
        for (int i = 0; i < CTL_SLOTS; i++) {
            CtlConn *c = &g_ctl[i]; EnterCriticalSection(&g_rcs);
            if (c->s != INVALID_SOCKET) {
                { int pr = cq_pump(&g_cq[i], cq_sock_send, (void *)(uintptr_t)c->s, (int64_t)GetTickCount64()); if (pr < 0 && !c->doomed) c->doomed = pr;       // mod 21.1: drain this connection's queue (never sleeps); a failed send or a queue that overflowed / made no progress ends the connection through sc_drop
                  if (c->doomed) { sc_drop(NULL, i, cq_why(c->doomed)); LeaveCriticalSection(&g_rcs); continue; } }
                char buf[1024]; int r = o_recv(c->s, buf, sizeof buf, 0);
                if (r > 0) {
                    __try {
                        fa_feed(&c->in, buf, (size_t)r);
                        const uint8_t *f; uint32_t fl; int rr, dead = 0;
                        while (!dead && c->s != INVALID_SOCKET && (rr = fa_next(&c->in, &f, &fl)) == 1) if (!sess_ctl_frame(&g_S, i, f, fl)) dead = 1;
                        if (c->s != INVALID_SOCKET && (dead || c->in.bad)) sc_drop(NULL, i, "malformed input / refused");
                    } __except (1) { logf_("EXCEPTION in the control parser: connection dropped"); sc_drop(NULL, i, "exception"); }
                } else if (r == 0 || WSAGetLastError() != WSAEWOULDBLOCK) sc_drop(NULL, i, "closed by peer");
                if (g_ctl[i].s != INVALID_SOCKET && !c->sent_final && g_S.c[i].bound_idx && InterlockedCompareExchange(&g_p3_latched, 1, 1)) {
                    int fin, mode; sc_mode_for(NULL, g_S.c[i].bound_idx, &fin, &mode);
                    uint8_t m[3]; uint32_t k = p3_enc_mode(m, 1, mode); ctl_send_raw(i, m, k); c->sent_final = 1;
                    logf_("POOL3 CTL: final mode %d announced to guest %d", mode, g_S.c[i].bound_idx);
                }
            }
            LeaveCriticalSection(&g_rcs);
        }
        { EnterCriticalSection(&g_rcs); cur_host_pump(); LeaveCriticalSection(&g_rcs); }
        {   // roster: log + broadcast when it changes
            EnterCriticalSection(&g_rcs);
            uint8_t rf[2 + (NG_MAX + 1) * (2 + NAME_MAX)]; uint32_t rn; Roster ro;
            if (sess_roster_changed(&g_S, &g_R, rf, &rn, &ro)) {
                char t[500]; int k = 0; Roster rl = ro; roster_mask(&rl); for (int i = 0; i <= NG_MAX; i++) if (rl.present[i]) k += snprintf(t + k, sizeof t - k, "%s%s=\"%s\"", k ? ", " : "", i == 0 ? "host" : (const char[]){ 'g', (char)('0' + i), 0 }, rl.name[i]);
                logf_("ROSTER %d player(s): %s", ro.count, t);
                for (int i = 0; i < CTL_SLOTS; i++) if (g_ctl[i].s != INVALID_SOCKET && g_S.c[i].bound_idx) ctl_send_raw(i, rf, rn);
                roster_apply(&ro, 0);
            }
            LeaveCriticalSection(&g_rcs);
        }
        {   // stage 17: the latency table of the guests is refreshed and sent to every guest about once a second (only with 2+ guests and messages on); an older guest build ignores the frame
            ULONGLONG now = GetTickCount64();
            if (now - lat_t0 >= 1000 && InterlockedCompareExchange(&g_msg_state, 1, 1) == 1) {
                lat_t0 = now;
                EnterCriticalSection(&g_rcs);
                if (sess_count(&g_S) >= 2) {
                    int ms[NG_MAX + 1]; int64_t nu = lat_now(); for (int i = 0; i <= NG_MAX; i++) ms[i] = -1;
                    for (int gi = 1; gi <= NG_MAX; gi++) if (sess_connected(&g_S, gi)) ms[gi] = gi == 1 ? lat_game_read() : lat_get_ms(&g_R.lat, gi, nu);
                    uint8_t lf[LAT_FRAME_MAX]; uint32_t ln = lat_enc(lf, ms);
                    for (int i = 0; i < CTL_SLOTS; i++) if (g_ctl[i].s != INVALID_SOCKET && g_S.c[i].bound_idx) ctl_send_raw(i, lf, ln);
                    EnterCriticalSection(&g_ntc_cs); ntc_lat_set(&g_ntc, ms, (int64_t)now); LeaveCriticalSection(&g_ntc_cs);
                    if (now - lat_log >= 5000) {
                        lat_log = now; char t[160]; int k = 0;
                        for (int gi = 1; gi <= NG_MAX; gi++) if (ms[gi] >= 0 || sess_connected(&g_S, gi)) k += snprintf(t + k, sizeof t - k, "%sg%d=%s%d%s", k ? " " : "", gi, ms[gi] < 0 ? "?" : "", ms[gi] < 0 ? 0 : ms[gi], gi == 1 ? "(game)" : "(mod)");
                        logf_("LAT table (host, round trip host<->guest, ms): %s [mod samples %llu, rejected %llu]", t, (unsigned long long)g_R.lat.n_samples, (unsigned long long)g_R.lat.n_rejected);
                    }
                }
                LeaveCriticalSection(&g_rcs);
            }
        }
        Sleep(4);
    }
    // stage 18: the session ended: close every guest's control link
    EnterCriticalSection(&g_rcs); for (int i = 0; i < CTL_SLOTS; i++) if (g_ctl[i].s != INVALID_SOCKET) sc_drop(NULL, i, "session ended"); LeaveCriticalSection(&g_rcs);
    logf_("POOL3 CTL: control thread ended (session ended)");
    return 0;
}
// guest side: pool hashes queued by the game thread, sent by the control thread
static CtlQ g_gq;      // mod 21.1: the guest's send queue to the host (touched by the guest control thread only): a frame that does not fit the socket waits here instead of the thread sleeping; overflow / no progress for a few seconds ends the link (it reconnects)
static int gctl_send(SOCKET s, const uint8_t *f, uint32_t n) { return cq_send(&g_gq, cq_sock_send, (void *)(uintptr_t)s, f, n, (int64_t)GetTickCount64()) == CQ_OK; }
static CRITICAL_SECTION g_hq_cs; static struct { int64_t t; uint64_t h; int pool; } g_hq[1024]; static unsigned g_hq_w, g_hq_r;
static volatile LONG g_up_dirty; static int g_up_vis; static float g_up_x, g_up_y, g_up_mx[8], g_up_my[8]; static int g_up_mn;      // self-test: what the guest wants to send to the host (guarded by g_hq_cs)
static volatile LONG g_mode_final, g_mode_val;
// development self-test (ZAR_CURSOR_SELFTEST=1, never documented for players): every instance publishes a slowly moving synthetic cursor of its OWN player (and a ping every 3 s) through the new private
// path, so the receive / table / draw-hook code runs on the other instances even though nobody moves a mouse. Logs one "CURSORS stat" line per second.
// =====================================================================================
// stage 21: the front door. The ONE public listener <bind>:P (P = game_port) is owned by the mod. Every accepted connection must start with the mod preamble (portmux.h): control
// connection -> acked, becomes a control slot (the key is checked on its hello); data connection -> bound to an authenticated control session by its nonce, then handed over: guest 1's to
// the host GAME (accept substitution in h_accept, no byte copied), an extra guest's to the relay. Anything else is closed without a byte reaching the game or the relay. The game's own listener
// is bound to 127.0.0.1 (h_bind), so this is the only door from other machines.
// =====================================================================================
static volatile LONG g_front_up;                // 1 = the front door runs (host session); the guest-1 handover only works then
static DoorTable g_door;                            // unauthenticated connections + per-source records (touched by the front thread only, plus counters read for the log)
static SOCKET g_door_sock[DOOR_PEND_MAX]; static uint64_t g_ctl_tag;
static void front_send_ack(SOCKET s, int status) { uint8_t a[DOOR_ACK_LEN]; uint32_t n = door_enc_ack(a, status); o_send(s, (const char *)a, (int)n, 0); }     // best effort: a fresh socket takes 8 bytes
// A refusal that carries an answer ("busy", "different mod version") must arrive: closing a socket that still has unread bytes makes Windows send a reset, which can discard the answer before the peer reads it.
// So the answer is sent, the sending side is shut down (graceful FIN after the data) and the socket lingers briefly, its input drained and discarded, until the peer closes or 1.5 s are over.
#define DOOR_LING 128
static SOCKET g_door_ling[DOOR_LING]; static ULONGLONG g_door_ling_t[DOOR_LING];
static void front_ack_close(SOCKET s, int status) {
    front_send_ack(s, status); shutdown(s, SD_SEND);
    for (int i = 0; i < DOOR_LING; i++) if (g_door_ling[i] == INVALID_SOCKET) { g_door_ling[i] = s; g_door_ling_t[i] = GetTickCount64(); return; }
    o_closesocket(s);
}
static void front_ling_pump(ULONGLONG now) {
    for (int i = 0; i < DOOR_LING; i++) if (g_door_ling[i] != INVALID_SOCKET) {
        char b[64]; int r = o_recv(g_door_ling[i], b, sizeof b, 0);
        if (r == 0 || (r < 0 && WSAGetLastError() != WSAEWOULDBLOCK) || now - g_door_ling_t[i] > 1500) { o_closesocket(g_door_ling[i]); g_door_ling[i] = INVALID_SOCKET; }
    }
}
static void front_close(int slot, int ip_fail_now) { (void)ip_fail_now; if (g_door_sock[slot] != INVALID_SOCKET) { o_closesocket(g_door_sock[slot]); g_door_sock[slot] = INVALID_SOCKET; } }
static DWORD WINAPI front_thread(LPVOID lp) {
    WSADATA wd; WSAStartup(MAKEWORD(2, 2), &wd);
    SOCKET L = lp ? (SOCKET)(uintptr_t)lp : listen_on("DLL public listener (one port)", g_cfg.game_port);
    if (L == INVALID_SOCKET) { logf_("DLL public listener: NOT listening: guests cannot reach this host"); return 1; }
    door_init(&g_door); for (int i = 0; i < DOOR_PEND_MAX; i++) g_door_sock[i] = INVALID_SOCKET;
    InterlockedExchange(&g_front_up, 1); for (int i = 0; i < DOOR_LING; i++) g_door_ling[i] = INVALID_SOCKET;
    u_long nb = 1; unsigned long n_logged_ref = 0; ULONGLONG last_sum = 0; uint64_t sum_prev = 0;
    while (!InterlockedCompareExchange(&g_stop, 0, 0)) {
        int64_t now = (int64_t)GetTickCount64();
        // 1. control connections already installed: authenticated (free the entry) or gone before a valid hello (a failure of that source)
        for (int i = 0; i < DOOR_PEND_MAX; i++) if (g_door.c[i].state == DOORS_CTLWAIT) {
            EnterCriticalSection(&g_rcs);
            int cs = g_door.c[i].cs, alive = cs >= 0 && cs < CTL_SLOTS && g_ctl[cs].s != INVALID_SOCKET && g_ctl[cs].tag == g_door.c[i].tag, failed = 0;
            uint32_t ip = g_door.c[i].ip;
            if (door_ctl_settle(&g_door, i, &g_S, alive, &failed) && failed) door_fail(&g_door, ip, now);
            LeaveCriticalSection(&g_rcs);
        }
        // 2. accept (a burst is handled in chunks; refused connections get a best-effort 'busy' answer and are closed at once)
        for (int guard = 0; guard < 64; guard++) {
            struct sockaddr_in pa; int pl = sizeof pa; SOCKET n = o_accept(L, (struct sockaddr *)&pa, &pl);
            if (n == INVALID_SOCKET) break;
            ioctlsocket(n, FIONBIO, &nb);
            int why = 0, slot = door_accept(&g_door, pa.sin_addr.s_addr, now, &why);
            if (slot < 0) {
                front_ack_close(n, DOOR_ACK_BUSY);
                if (n_logged_ref++ < 5 || n_logged_ref % 200 == 0) { char ab[48]; addr_log((struct sockaddr *)&pa, pl, ab, sizeof ab); logf_("FRONT: connection from %s refused (%s); %lu refused so far", ab, why == DOOR_R_BLOCK ? "this source made too many failed handshakes and is paused for a few seconds" : why == DOOR_R_IP ? "too many unfinished connections from this source" : "too many unfinished connections", n_logged_ref); }
                continue;
            }
            g_door_sock[slot] = n;
        }
        // 3. read preambles (exactly as many bytes as the preamble still needs: nothing beyond it is ever consumed, so the game's own bytes that follow a data preamble stay in the socket)
        for (int i = 0; i < DOOR_PEND_MAX; i++) if (g_door.c[i].state == DOORS_PRE && g_door_sock[i] != INVALID_SOCKET) {
            unsigned want = door_want(&g_door, i); if (!want) continue;
            uint8_t b[DOOR_DATA_LEN]; int r = o_recv(g_door_sock[i], (char *)b, (int)want, 0);
            if (r == 0 || (r < 0 && WSAGetLastError() != WSAEWOULDBLOCK)) { door_fail(&g_door, g_door.c[i].ip, now); front_close(i, 1); door_free(&g_door, i); continue; }
            if (r < 0) continue;
            DoorHdr h; int res = door_feed(&g_door, i, b, (size_t)r, &h);
            if (res == DOOR_MORE) continue;
            uint32_t ip = g_door.c[i].ip; char ab[24]; ip_log(ip, ab, sizeof ab);
            if (res == DOOR_BAD) { door_fail(&g_door, ip, now); if (g_door.n_bad <= 5 || g_door.n_bad % 200 == 0) { if (door_is_legacy(b, (size_t)r)) logf_("FRONT: connection from %s uses the OLD mod preamble (mod 19.0 or older; this host runs mod %s, protocol %d): refused and closed (%llu so far). Everyone in a session needs the same mod version.", ab, MOD_VERSION, DOOR_PROTO, (unsigned long long)g_door.n_bad); else logf_("FRONT: connection from %s is not a mod connection (bad preamble): closed (%llu so far)", ab, (unsigned long long)g_door.n_bad); } front_close(i, 1); door_free(&g_door, i); continue; }
            if (res == DOOR_VERSION) { SOCKET vs = g_door_sock[i]; g_door_sock[i] = INVALID_SOCKET; front_ack_close(vs, DOOR_ACK_VERSION); logf_("FRONT: connection from %s uses mod protocol %u (this host: %d): told 'different mod version' and closed", ab, h.proto, DOOR_PROTO); door_free(&g_door, i); continue; }
            DoorAct a; EnterCriticalSection(&g_rcs);
            door_dispatch(&g_door, &g_S, i, &h, now, ++g_ctl_tag, &a);
            SOCKET s = g_door_sock[i]; g_door_sock[i] = INVALID_SOCKET;
            if (a.act == DOORA_CTL) {
                front_send_ack(s, DOOR_ACK_OK);
                int one = 1; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
                cq_clear(&g_cq[a.cs]); g_ctl[a.cs].doomed = 0; g_ctl[a.cs].s = s; g_ctl[a.cs].sent_final = 0; g_ctl[a.cs].tag = g_ctl_tag; fa_reset(&g_ctl[a.cs].in);
                logf_("FRONT: control connection from %s accepted (slot %d)", ab, a.cs);
            } else if (a.act == DOORA_G1) {
                g1_ready_close_locked("replaced"); g_g1_ready = s; g_g1_peerlen = (int)sizeof g_g1_peer; if (getpeername(s, (struct sockaddr *)&g_g1_peer, &g_g1_peerlen) != 0) { memset(&g_g1_peer, 0, sizeof g_g1_peer); g_g1_peer.sin_family = AF_INET; g_g1_peer.sin_addr.s_addr = ip; g_g1_peerlen = (int)sizeof g_g1_peer; }
                g_S.g1_data = 1; g_g1_t0 = GetTickCount64();
                logf_("FRONT: guest 1's data connection from %s authenticated (nonce matched its control link): waiting for the host game to accept it", ab);
            } else if (a.act == DOORA_EXTRA) {
                int g = a.idx; note_modified("an extra guest (2 or more guests) connected");
                int one = 1; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
                XConn *x = &g_x[g]; x->s = s; x->dead = 0; x->out.len = 0; x->pos = 0; x->pre_done = 1; x->held.len = 0; fa_reset(&x->pre); x->lastping = 0; snprintf(x->peer, sizeof x->peer, "%s", ab); relay_gx_reset(&g_R, g);
                logf_("FRONT: data connection from %s bound to guest %d (socket %llu; s1=%llu%s)", ab, g, (unsigned long long)s, (unsigned long long)g_s1, g_s1 == INVALID_SOCKET ? " NONE: guest 1 not connected yet" : "");
            } else {
                if (h.type == DOOR_T_DATA) logf_("FRONT: data connection from %s refused: no authenticated control link with that nonce (or nothing free): closed, no byte reached the game", ab);
                else logf_("FRONT: control connection from %s refused (limit of unauthenticated / total control connections): told 'busy'", ab);
                if (a.ack >= 0) front_ack_close(s, a.ack); else o_closesocket(s);
            }
            LeaveCriticalSection(&g_rcs);
        }
        front_ling_pump((ULONGLONG)now);
        // 4. preamble deadline
        { int ex[DOOR_PEND_MAX]; int k = door_expired(&g_door, now, ex, DOOR_PEND_MAX);
          for (int q = 0; q < k; q++) { int i = ex[q]; door_fail(&g_door, g_door.c[i].ip, now); front_close(i, 1); door_free(&g_door, i); if (g_door.n_timeout <= 5 || g_door.n_timeout % 200 == 0) logf_("FRONT: a connection sent no complete preamble within %d ms: closed (%llu so far)", DOOR_HS_MS, (unsigned long long)g_door.n_timeout); } }
        { ULONGLONG nw = GetTickCount64(); uint64_t cur = g_door.n_accepted + g_door.n_bad + g_door.n_timeout + g_door.n_ctl + g_door.n_g1 + g_door.n_extra + g_door.n_version;
          if (nw - last_sum >= 60000) { last_sum = nw; if (cur != sum_prev) { sum_prev = cur; logf_("FRONT summary: accepted %llu, control %llu, guest-1 data %llu, extra data %llu, bad preamble %llu, timeout %llu, other version %llu, bad nonce %llu, refused (paused source %llu, per-source cap %llu, table full %llu, control limit %llu); %lu local connections to the game's internal listener closed",
              (unsigned long long)g_door.n_accepted, (unsigned long long)g_door.n_ctl, (unsigned long long)g_door.n_g1, (unsigned long long)g_door.n_extra, (unsigned long long)g_door.n_bad, (unsigned long long)g_door.n_timeout, (unsigned long long)g_door.n_version, (unsigned long long)g_door.n_bad_nonce,
              (unsigned long long)g_door.n_ref_block, (unsigned long long)g_door.n_ref_ip, (unsigned long long)g_door.n_ref_cap, (unsigned long long)g_door.n_ref_ctl, (unsigned long)InterlockedCompareExchange(&g_n_loc_refused, 0, 0)); } } }
        Sleep(4);
    }
    InterlockedExchange(&g_front_up, 0);
    for (int i = 0; i < DOOR_PEND_MAX; i++) front_close(i, 0);
    for (int i = 0; i < DOOR_LING; i++) if (g_door_ling[i] != INVALID_SOCKET) { o_closesocket(g_door_ling[i]); g_door_ling[i] = INVALID_SOCKET; }
    o_closesocket(L);
    logf_("DLL public listener: closed (session ended); accepted %llu connection(s) in this session: control %llu, guest-1 data %llu, extra data %llu, bad preamble %llu, timeout %llu, other version %llu, bad nonce %llu",
          (unsigned long long)g_door.n_accepted, (unsigned long long)g_door.n_ctl, (unsigned long long)g_door.n_g1, (unsigned long long)g_door.n_extra, (unsigned long long)g_door.n_bad, (unsigned long long)g_door.n_timeout, (unsigned long long)g_door.n_version, (unsigned long long)g_door.n_bad_nonce);
    return 0;
}
#ifdef ZAR_DEV
static DWORD WINAPI cur_selftest_thread(LPVOID unused) {
    (void)unused; ULONGLONG t0 = GetTickCount64(), last_stat = t0, last_mark = t0;
    for (;;) {
        Sleep(66);
        ULONGLONG now = GetTickCount64();
        if (InterlockedCompareExchange(&g_cur_state, 1, 1) != 1) { Sleep(500); continue; }
        int me = g_role == ROLE_HOST ? 0 : g_idx();
        if (now - last_stat >= 1000) { last_stat = now; cur_selftest_stats(); }
        if (g_role == ROLE_GUEST && me <= 0) continue;
        double t = (double)(now - t0) / 1000.0; float x = (float)(60.0 * cos(t * 0.8 + me)) + 20.f * (float)me, y = (float)(40.0 * sin(t * 0.8 + me));
        int mark = now - last_mark >= 3000; if (mark) last_mark = now;
        if (g_role == ROLE_HOST) { EnterCriticalSection(&g_rcs); cur_hub_set(&g_R.cur, 0, 1, x, y); if (mark) cur_hub_mark_set(&g_R.cur, 0, x, y, (int64_t)now); LeaveCriticalSection(&g_rcs); }
        else { EnterCriticalSection(&g_hq_cs); g_up_vis = 1; g_up_x = x; g_up_y = y; g_up_dirty = 1; if (mark && g_up_mn < 8) { g_up_mx[g_up_mn] = x; g_up_my[g_up_mn] = y; g_up_mn++; } LeaveCriticalSection(&g_hq_cs); }
    }
}
#endif
static void stop_sleep(DWORD ms) { while (ms && !InterlockedCompareExchange(&g_stop, 0, 0)) { DWORD s = ms > 20 ? 20 : ms; Sleep(s); ms -= s; } }     // stage 18: a sleep that ends early when the session is being torn down
static DWORD WINAPI ctl_guest_thread(LPVOID unused) {    (void)unused;
    WSADATA wd; WSAStartup(MAKEWORD(2, 2), &wd);
    int warned = 0;
    while (!InterlockedCompareExchange(&g_stop, 0, 0)) {
        // stage 9: no waiting for the game any more: the control link is opened at start, asks the host for a slot (hello link 0 = auto) and the game's own
        // connection is steered to the answer (steer_connect). After a drop it reconnects with the link it was given.
        struct addrinfo hints, *res = NULL; memset(&hints, 0, sizeof hints); hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM; char ps[8]; snprintf(ps, sizeof ps, "%d", host_port());
        SOCKET s = INVALID_SOCKET;
        if (getaddrinfo(g_cfg.host, ps, &hints, &res) == 0 && res) {
            s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (s != INVALID_SOCKET) {                  // connect with a 1.5 s limit (a dead host must not stall the game's connect for the OS default of ~20 s)
                u_long nb0 = 1; ioctlsocket(s, FIONBIO, &nb0);
                int cr = o_connect(s, res->ai_addr, (int)res->ai_addrlen); int ok = cr == 0;
                if (cr != 0 && WSAGetLastError() == WSAEWOULDBLOCK) { fd_set wr, ex; FD_ZERO(&wr); FD_ZERO(&ex); FD_SET(s, &wr); FD_SET(s, &ex); struct timeval tv = { 1, 500000 }; ok = select(0, NULL, &wr, &ex, &tv) > 0 && FD_ISSET(s, &wr) && !FD_ISSET(s, &ex); }
                if (!ok) { o_closesocket(s); s = INVALID_SOCKET; }
            }
            freeaddrinfo(res);
        }
        if (s == INVALID_SOCKET) {
            if (InterlockedCompareExchange(&g_slot_state, 0, 0) == 0) InterlockedExchange(&g_slot_state, 3);
            if (!warned++ || warned % 20 == 0) logf_("POOL3 CTL: cannot reach the host at %s:%d (will keep trying)", g_cfg.host, host_port());
            stop_sleep(1000); continue;
        }
        u_long nb = 1; ioctlsocket(s, FIONBIO, &nb); int one = 1; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
        {   // stage 21: the mod preamble, then the host's answer BEFORE anything else is sent: a v18-or-earlier host's game listener, another service or a different mod version is recognised here, fast
            uint8_t pre[DOOR_CTL_LEN]; uint32_t pn = door_enc_ctl(pre); { int fp = force_proto(); if (fp > 0 && fp < 65536) { pre[4] = (uint8_t)(fp & 255); pre[5] = (uint8_t)(fp >> 8); } } size_t off = 0; for (int tr = 0; off < pn && tr < 200; tr++) { int r = o_send(s, (const char *)pre + off, (int)(pn - off), 0); if (r > 0) off += (size_t)r; else if (r < 0 && WSAGetLastError() == WSAEWOULDBLOCK) Sleep(2); else break; }
            uint8_t ack[DOOR_ACK_LEN]; size_t got = 0; int status = 0, pr = DOOR_MORE, eof = 0; unsigned hp = 0; ULONGLONG t0 = GetTickCount64();
            while (off == pn && pr == DOOR_MORE && GetTickCount64() - t0 < 3000 && !InterlockedCompareExchange(&g_stop, 0, 0)) {
                int r = o_recv(s, (char *)ack + got, (int)(DOOR_ACK_LEN - got), 0);
                if (r > 0) { got += (size_t)r; pr = door_parse_ack(ack, got, &status, &hp); }
                else if (r == 0 || WSAGetLastError() != WSAEWOULDBLOCK) { eof = 1; break; }
                else Sleep(4);
            }
            if (InterlockedCompareExchange(&g_stop, 0, 0)) { o_closesocket(s); break; }
            if (!(pr == DOOR_OK && status == DOOR_ACK_OK)) {
                int ms = 3000;
                if (pr == DOOR_OK) { InterlockedExchange(&g_slot_busy_seen, 1); logf_("SLOT: the host answered busy (it is pausing connections or has no free control slot): asking again shortly"); ms = 700; }
                else {
                    int ns = pr == DOOR_VERSION ? 5 : 4;
                    if (pr == DOOR_VERSION) logf_("SLOT: the host uses a different mod version (its protocol %u, ours %d): host and guests need the same mod version", hp, DOOR_PROTO);
                    else logf_("SLOT: not a compatible host (older mod version?): %s; this guest's game does NOT connect", eof ? "the connection was closed right after our preamble" : got ? "the answer is not this mod's" : "no answer to our preamble within 3 s");
                    LONG cur = InterlockedCompareExchange(&g_slot_state, 0, 0); if (cur == 0 || cur == 3) InterlockedExchange(&g_slot_state, ns);
                }
                o_closesocket(s); stop_sleep((DWORD)ms); continue;
            }
        }
        if (InterlockedCompareExchange(&g_slot_state, 3, 3) == 3 || InterlockedCompareExchange(&g_slot_state, 4, 4) == 4 || InterlockedCompareExchange(&g_slot_state, 5, 5) == 5) InterlockedExchange(&g_slot_state, 0);
        int link = InterlockedCompareExchange(&g_slot_state, 1, 1) == 1 ? (int)g_slot_link : g_cfg.link;      // 0 = auto
        uint8_t h[18 + KEY_MAX]; uint32_t k = ctl_enc_hello(h, link, g_p3_flag, g_p3_verified, P3_TAG, g_plan3_flag, g_nonce, (const uint8_t *)g_cfg.key, strlen(g_cfg.key)); cq_clear(&g_gq); if (!gctl_send(s, h, k)) { logf_("POOL3 CTL: could not send the hello to the host: reconnecting"); o_closesocket(s); stop_sleep(500); continue; }
        EnterCriticalSection(&g_hq_cs); g_hq_r = g_hq_w; LeaveCriticalSection(&g_hq_cs);
        InterlockedExchange(&g_ctl_connected, 1);
        logf_("POOL3 CTL: connected to the host control channel %s:%d (link=%s want=%d verified=%d plan3=%d key=%s)", g_cfg.host, host_port(), link == 0 ? "auto" : link == 1 ? "1" : "2", g_p3_flag, g_p3_verified, g_plan3_flag, g_cfg.key[0] ? "presented" : "none");
        FrameAsm in; memset(&in, 0, sizeof in); in.maxf = CTL_MAX_FRAME; in.strict = 1; int dead = 0, retry_ms = 500; memset(&g_gctl, 0, sizeof g_gctl); if (g_cur_cfg) g_gctl.cur_cb = cur_display_cb;
        while (!dead && !InterlockedCompareExchange(&g_stop, 0, 0)) {
            char buf[1024]; int r = o_recv(s, buf, sizeof buf, 0);
            if (r > 0) {
                fa_feed(&in, buf, (size_t)r); const uint8_t *f; uint32_t fl; int rr;
                while (!dead && (rr = fa_next(&in, &f, &fl)) == 1) {
                    unsigned rv = g_gctl.roster_ver; int had = g_gctl.have_assign; int sv = g_gctl.slot_ver;
                    if (!gctl_frame(&g_gctl, f, fl)) { logf_("POOL3 CTL: malformed control frame from the host (kind %u, %u bytes): dropping the control link", fl ? f[0] : 0, fl); dead = 1; break; }
                    if (g_gctl.slot_ver != sv) {
                        if (g_gctl.slot_link) {
                            InterlockedExchange(&g_slot_link, g_gctl.slot_link); InterlockedExchange(&g_slot_port, g_gctl.slot_port); InterlockedExchange(&g_slot_state, 1);
                            logf_("SLOT: the host gave this guest link %d: the game connects to port %d (%d guest(s) connected)", g_gctl.slot_link, g_gctl.slot_port, g_gctl.slot_count);
                        } else if (g_gctl.slot_reason == SLOT_BUSY) { InterlockedExchange(&g_slot_busy_seen, 1); logf_("SLOT: the host says guest 1 is still joining: asking again shortly"); dead = 1; retry_ms = 700; }
                        else { InterlockedExchange(&g_slot_reason, g_gctl.slot_reason); LONG prev = InterlockedExchange(&g_slot_state, 2); if (prev != 2) logf_("SLOT: the host REFUSED this guest: %s", g_gctl.slot_reason == SLOT_BADKEY ? "wrong or missing key (check key = in zar.ini; fix it and restart the game)" : "all guest slots are in use (asking again every 10 s)"); dead = 1; retry_ms = g_gctl.slot_reason == SLOT_BADKEY ? 60000 : 10000; }
                    }
                    if (f[0] == K_P3_LAT && InterlockedCompareExchange(&g_msg_state, 1, 1) == 1) {      // stage 17: the host's latency table (round trip host <-> each player)
                        EnterCriticalSection(&g_ntc_cs); ntc_lat_set(&g_ntc, g_gctl.lat_ms, (int64_t)GetTickCount64()); LeaveCriticalSection(&g_ntc_cs);
                        if (g_gctl.n_lat == 1 || g_gctl.n_lat % 30 == 0) { char t[160]; int k = 0; for (int gi = 1; gi <= NG_MAX; gi++) if (g_gctl.lat_ms[gi] >= 0) k += snprintf(t + k, sizeof t - k, "%sg%d=%d", k ? " " : "", gi, g_gctl.lat_ms[gi]); logf_("LAT table received from the host (#%llu, round trip host<->player, ms): %s", (unsigned long long)g_gctl.n_lat, t); }
                    }
                    if (f[0] == K_P3_MODE) { InterlockedExchange(&g_mode_val, g_gctl.mode_val); if (g_gctl.mode_final) InterlockedExchange(&g_mode_final, 1); logf_("POOL3 CTL: host announced mode=%u final=%u", f[2], f[1]); }
                    if (f[0] == K_P3_ASSIGN && !had) {
                        if (g_gctl.refused) logf_("SESSION: the host REFUSED this guest (reason %d: 1 = another guest-1 link, other = see host log); retrying", g_gctl.reason);
                        else { logf_("SESSION: assigned guest index %d (host reports %d guest(s) connected, maximum %d)", g_gctl.idx, g_gctl.count, g_gctl.maxg);
                               if (InterlockedCompareExchange(&g_link, 1, 1) == 1 && g_gctl.idx != 1) logf_("SESSION WARNING: this is the game's own link (guest 1) but the host assigned index %d", g_gctl.idx);
                               InterlockedExchange(&g_gidx, g_gctl.idx); InterlockedExchange(&g_ever_joined, 1); } }
                    if (g_gctl.roster_ver != rv) { char t[500]; int kk = 0; Roster rl = g_gctl.roster; roster_mask(&rl); for (int i = 0; i <= NG_MAX; i++) if (rl.present[i]) kk += snprintf(t + kk, sizeof t - kk, "%s%s=\"%s\"", kk ? ", " : "", i == 0 ? "host" : (const char[]){ 'g', (char)('0' + i), 0 }, rl.name[i]);
                        logf_("ROSTER %d player(s): %s", g_gctl.roster.count, t); roster_apply(&g_gctl.roster, g_gctl.idx); if (g_gctl.roster.count > 2 || g_gctl.idx >= 2) note_modified("more than one guest in the session"); }
                }
                if (in.bad) { logf_("POOL3 CTL: control stream from the host over the frame cap: dropping"); dead = 1; }
            } else if (r == 0 || WSAGetLastError() != WSAEWOULDBLOCK) dead = 1;
            { int pr = cq_pump(&g_gq, cq_sock_send, (void *)(uintptr_t)s, (int64_t)GetTickCount64()); if (pr < 0) { logf_("POOL3 CTL: control link to the host dropped (%s)", cq_why(pr)); dead = 1; } }      // mod 21.1: drain the send queue (never sleeps)
            if (dead) break;
#ifdef ZAR_DEV
            if (g_cur_selftest) {      // development self-test: this guest's synthetic cursor / ping to the host (which relays it as private frames to the others)
                int vis = 0, dirty = 0, mn = 0; float x = 0, y = 0, mx[4], my[4];
                EnterCriticalSection(&g_hq_cs); if (g_up_dirty) { dirty = 1; vis = g_up_vis; x = g_up_x; y = g_up_y; g_up_dirty = 0; } while (g_up_mn > 0 && mn < 4) { mx[mn] = g_up_mx[0]; my[mn] = g_up_my[0]; mn++; g_up_mn--; memmove(g_up_mx, g_up_mx + 1, 7 * sizeof(float)); memmove(g_up_my, g_up_my + 1, 7 * sizeof(float)); } LeaveCriticalSection(&g_hq_cs);
                uint8_t m[16]; if (dirty) { uint32_t n = cur_enc_curup(m, vis, x, y); if (!gctl_send(s, m, n)) { dead = 1; break; } }
                for (int q = 0; q < mn; q++) { uint32_t n = cur_enc_markup(m, mx[q], my[q]); if (!gctl_send(s, m, n)) { dead = 1; break; } }
            }
#endif
            for (;;) {
                int64_t t = 0; uint64_t hh = 0; int pl = 0, have = 0;
                EnterCriticalSection(&g_hq_cs); if (g_hq_r != g_hq_w) { t = g_hq[g_hq_r & 1023].t; hh = g_hq[g_hq_r & 1023].h; pl = g_hq[g_hq_r & 1023].pool; g_hq_r++; have = 1; } LeaveCriticalSection(&g_hq_cs);
                if (!have) break;
                uint8_t m[18]; uint32_t n = p3_enc_hash(m, t, pl, hh); if (!gctl_send(s, m, n)) { dead = 1; break; }
            }
            Sleep(4);
        }
        InterlockedExchange(&g_ctl_connected, 0); rb_free(&in.b);
        o_closesocket(s); if (!InterlockedCompareExchange(&g_stop, 0, 0) && (InterlockedCompareExchange(&g_slot_state, 1, 1) == 1 || retry_ms == 500)) logf_("POOL3 CTL: host control channel lost; reconnecting");
        stop_sleep((DWORD)retry_ms);
    }
    logf_("POOL3 CTL: guest control thread ended (session ended)");
    return 0;
}

// ---- session mode: latched at the first battle Start ----
static void p3_latch_mode(void) {
    char why[300]; int mode = 0;
    if (g_role == ROLE_HOST) {
        for (int w = 0; w < 300; w++) {    // give the guests up to 3 s to announce themselves on the control channel
            EnterCriticalSection(&g_rcs);
            int s1 = g_s1 != INVALID_SOCKET, ready = !s1 || g_neg.g[1].present;
            for (int g = 2; g <= NG_MAX; g++) if (g_R.joined[g] && !g_neg.g[g].present) ready = 0;
            LeaveCriticalSection(&g_rcs);
            if (ready) break;
            Sleep(10);
        }
        EnterCriticalSection(&g_rcs);
        g_neg.host_want = g_p3_flag; g_neg.host_ok = g_p3_verified; g_neg.tag = P3_TAG;
        mode = p3neg_decide_m(&g_neg, g_s1 != INVALID_SOCKET, r_jmask(&g_R), why, sizeof why);
        g_R.p3_on = mode; for (int g = 1; g <= NG_MAX; g++) g_R.p3_ok[g] = p3neg_peer_ok(&g_neg, g);
        g_S.mode_val = mode; g_S.mode_final = 1;
        LeaveCriticalSection(&g_rcs);
    } else {
        if (!InterlockedCompareExchange(&g_ctl_connected, 1, 1)) snprintf(why, sizeof why, "no control channel to the host (host has pool3 off / older DLL / not reachable)");
        else {
            for (int w = 0; w < 300 && !InterlockedCompareExchange(&g_mode_final, 1, 1); w++) Sleep(10);
            if (!InterlockedCompareExchange(&g_mode_final, 1, 1)) snprintf(why, sizeof why, "the host did not announce a final mode within 3 s");
            else if (g_idx() < 1) snprintf(why, sizeof why, "the host never assigned this guest an index");
            else { mode = InterlockedCompareExchange(&g_mode_val, 1, 1) == 1; snprintf(why, sizeof why, mode ? "host and this guest agree (guest %d)" : "host decided OFF (see host log for the reason)", g_idx()); }
        }
    }
    InterlockedExchange(&g_p3_mode, mode); InterlockedExchange(&g_p3_latched, 1);
    logf_("POOL3 %s (%s)%s", mode ? "enabled" : "disabled", why, mode ? "" : ": stage 4 behaviour (shared guest pool) on this machine");
}// the game's own Start-formula inputs (config tables), read from the running game: see plan3.h p3_stock_from_levels
static void p3_read_cfg(P3Cfg *c) {
    memset(c, 0, sizeof *c);
    c->police = *(volatile int64_t *)(g_base + GA_G_CFG_POLICE);
    c->one = *(volatile float *)(g_base + GA_D_FLOAT_ONE);
    memcpy(c->cooldown, g_base + GA_G_CFG_COOLDOWN, sizeof c->cooldown);
    memcpy(c->charges, g_base + GA_G_CFG_CHARGES, sizeof c->charges);
    const uint8_t *T = g_base + GA_D_ITEM2STOCK;
    c->i2s[0] = 8; for (int k = 1; k < PL_N; k++) c->i2s[k] = T[k - 1];
    c->cheat = *(volatile uint8_t *)(g_base + GA_G_CHEAT) != 0;
}
static void plan3_lv_str(const int64_t *lv, char *b, size_t n) { int k = 0; b[0] = 0; for (int i = 0; i < PL_N; i++) k += snprintf(b + k, n - k, "%s%d=%lld", i ? "," : "", i, (long long)lv[i]); }
static NOINLINE void p3_after_start(void) {
    if (!InterlockedCompareExchange(&g_p3_latched, 1, 1)) p3_latch_mode();
    if (!InterlockedCompareExchange(&g_p3_mode, 1, 1)) return;
    static int tested;
    if (!tested) {
        char why[200];
        if (!p3_swap_selftest(why, sizeof why)) { logf_("POOL3 INVARIANT VIOLATION: swap self-test failed: %s -> pool3 NOT active on this machine (it will desync from pool3 machines)", why); g_p3.broken = 1; g_p3.ready = 0; tested = -1; return; }
        tested = 1; logf_("POOL3 swap self-test passed: FUN_1402f0f30 footprint == the four field pairs of the pool image, swap twice == identity");
    }
    if (tested < 0) return;
    int local = g_role == ROLE_HOST ? POOL_H : g_idx();
    P3Spec spec; P3Cfg cfg; memset(&spec, 0, sizeof spec); p3_read_cfg(&cfg); spec.cfg = &cfg; spec.np = 3;
    int maxidx = 2;
    if (g_plan3_flag) {
        if (g_role == ROLE_HOST) { maxidx = g_fz_frame_ok ? g_fz_lo.maxidx : 2; for (int g = 2; g <= NG_MAX; g++) { spec.use[g] = g_fz_frame_ok && g_fz_lo.mode[g]; memcpy(spec.lv[g], g_fz_lo.lv[g], sizeof spec.lv[g]); } }
        else { maxidx = grx_slo_maxidx(&g_rx); for (int g = 2; g <= NG_MAX; g++) { spec.use[g] = grx_slo_mode(&g_rx, g); memcpy(spec.lv[g], grx_slo_lv(&g_rx, g), sizeof spec.lv[g]); }
               logf_("PLAN3 loadouts at Start: the host's LOADOUT frame %s", g_rx.slo_have ? "present (pool count + extra guests' decisions)" : "was ABSENT (pools host,g1,g2; no extra loadouts: copy the Guest seat)"); }
    }
    spec.np = maxidx + 1 < 3 ? 3 : maxidx + 1;
    if (local < 0 || local >= spec.np) { logf_("POOL3: this machine (pool %d) is not part of the battle's pool set (np=%d): it joined too late or the host's frame is missing -> pool3 NOT active here", local, spec.np); g_p3.broken = 1; g_p3.ready = 0; return; }
    p3_initn(&g_p3, local, &spec);
    if (g_p3.np > 2 && g_p3.xsrc_mask) note_modified("extra battle-ability pools built from extra guests' own loadouts");
    for (int g = 2; g < spec.np; g++) { char lb[500]; plan3_lv_str(g_p3.stor[g].loadout, lb, sizeof lb);
        logf_("PLAN3 G2 loadout at Start: I am %s; P_%s source = %s; P_%s loadout levels{%s}", pname(local), pname(g), (g_p3.xsrc_mask >> g & 1) ? "its own loadout (the game's Start formula)" : "copy of the Guest seat (G1's loadout)", pname(g), lb); }
    logf_("POOL3 INIT at Start: I am %s (mine slot = %s); %d pools (host + %d guests); extra pools built from own loadouts: mask 0x%x", pname(local), pname(local), g_p3.np, g_p3.np - 1, g_p3.xsrc_mask);
    p3_log_pools("INIT");
}// ---- stage 7: the battle ability bar must show the LOCAL player's own abilities (bar7.h, analysis\bar-slot.md) ----
#define RVA_BARFN GA_FN_BAR_RECONCILE            // FUN_14008bb20: reconcile the 7-slot battle bar (0x6b7dd7) with the mine loadout levels (0x6b7b38)
#define G_BAR_RVA GA_G_BAR_SLOTS
#define G_ITEM2TOOL_RVA GA_D_ITEM2TOOL     // Loadout_Item -> main.Tool
static NOINLINE void bar_rd_lv(void *ud, int64_t *o) { (void)ud; memcpy(o, g_base + SL_LOADOUT(0), BAR7_LV * 8); }
static void bar_wr_lv(void *ud, const int64_t *i) { (void)ud; memcpy(g_base + SL_LOADOUT(0), i, BAR7_LV * 8); }
static void bar_reconcile(void *ud) { (void)ud; ((void (*)(void))(g_base + RVA_BARFN))(); }
static int g_barfix_on = 1;          // ZAR_BARFIX=0 switches the repair off (the BAR log lines stay)
static int bar_code_ok(void) {       // the exact bytes of FUN_14008bb20's first 0x120 bytes (FNV-64 of game-copy\zombies-arent-real.exe, computed offline)
    static int state;                // 0 unknown, 1 ok, -1 mismatch
    if (!state) { uint64_t h = 0; __try { h = fnv64(g_base + RVA_BARFN, GA_WIN_BAR_RECONCILE_LEN); } __except (1) { h = 0; }
        state = h == GA_WIN_BAR_RECONCILE_FNV ? 1 : -1;
        if (state < 0) logf_("BAR fix DISABLED: FUN_14008bb20 differs from the build this was written for (fnv %016llx)", (unsigned long long)h); }
    return state > 0;
}
static void bar_log(const char *role, const char *extra) {
    uint8_t slots[BAR7_SLOTS], i2t[BAR7_LV], i2s[BAR7_LV]; int64_t lv[BAR7_LV]; float st[P3_NS]; char b[900];
    memcpy(slots, g_base + G_BAR_RVA, sizeof slots); memcpy(i2t, g_base + G_ITEM2TOOL_RVA, sizeof i2t); bar_rd_lv(NULL, lv);
    memcpy(st, g_base + SL_STOCK(0), sizeof st); i2s[0] = 8; for (int k = 1; k < BAR7_LV; k++) i2s[k] = g_base[GA_D_ITEM2STOCK + k - 1];
    bar7_fmt(b, sizeof b, role, slots, lv, i2t, i2s, st, P3_NS);
    logf_("%s%s%s", b, extra && extra[0] ? " " : "", extra ? extra : "");
}
static NOINLINE void bar_after_start(const int64_t pre[BAR7_LV]) {
    const char *role = g_role == ROLE_HOST ? "host" : g_role == ROLE_GUEST ? (g_idx() == 1 ? "g1" : pname(g_idx())) : "passive";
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
    if (g_role != ROLE_HOST && g_role != ROLE_GUEST) { o_start(id, payload, ctx); return; }     // stage 18: inert between sessions
    p3_reset(&g_p3);
    if (g_role == ROLE_HOST && g_plan3_flag) {      // freeze G2's loadout decision now: the Start frame to the guests may be written before or after this function returns
        EnterCriticalSection(&g_rcs);
        __try { g_fz_frame_ok = relay_fz_take(&g_R, &g_fz_lo); } __except (1) { g_fz_frame_ok = 0; memset(&g_fz_lo, 0, sizeof g_fz_lo); logf_("EXCEPTION in relay_fz_take: extra guests' loadout decision = none"); }
        LeaveCriticalSection(&g_rcs);
    }
    o_start(id, payload, ctx);
    int64_t bar_pre[BAR7_LV]; int bar_have = 0;
    __try { bar_rd_lv(NULL, bar_pre); bar_have = 1; } __except (1) { }
    __try { p3_after_start(); } __except (1) { logf_("EXCEPTION in pool3 Start post-processing: pool3 off"); g_p3.broken = 1; g_p3.ready = 0; }
    if (bar_have) __try { bar_after_start(bar_pre); } __except (1) { logf_("EXCEPTION in the BAR post-processing (bar left as the game built it)"); }
}
static NOINLINE void hk_myhash_pre(void); static NOINLINE void hk_myhash_post(void);
static void hk_myhash(void *ctx) {
    int on = g_p3.ready && !g_p3.broken;
    if (on) __try { hk_myhash_pre(); } __except (1) { logf_("EXCEPTION in p3_hash_pre"); g_p3.broken = 1; }
    o_myhash(ctx);
    if (on && g_p3.hash_open) __try { hk_myhash_post(); } __except (1) { logf_("EXCEPTION in hk_myhash post-processing"); g_p3.broken = 1; }
}
static NOINLINE void hk_myhash_pre(void) { p3_hash_pre(&g_p3); }
static NOINLINE void hk_myhash_post(void) {
    {
        int64_t tick = *(volatile int64_t *)(g_base + G_TICKNO_RVA);
        uint64_t hx[P3_MAXP]; int np = g_p3.np;
        for (int q = 0; q < np; q++) hx[q] = p3_pool_hash(&g_p3, q);
        p3_hash_post(&g_p3);
        g_n_hash_p3++;
        for (int q = 2; q < np; q++) {          // every extra pool is outside the game's own hash: compare it per pool (POOLCHECK on the host)
            if (g_role == ROLE_HOST) { EnterCriticalSection(&g_rcs); relay_p3_note_pool(&g_R, 0, q, tick, hx[q]); LeaveCriticalSection(&g_rcs); }
            else { EnterCriticalSection(&g_hq_cs); g_hq[g_hq_w & 1023].t = tick; g_hq[g_hq_w & 1023].h = hx[q]; g_hq[g_hq_w & 1023].pool = q; g_hq_w++; LeaveCriticalSection(&g_hq_cs); }
        }
        if (g_n_hash_p3 <= 5 || (g_n_hash_p3 % 20) == 0)
            logf_("POOL3 HASH tick=%lld p_g2=%016llx (p_host=%016llx p_g1=%016llx; %d extra pool(s) checked) canonical pair presented; swaps=%llu places=%llu other-pool ticks=%llu exec h/g1/g2=%llu/%llu/%llu",
                  (long long)tick, (unsigned long long)(np > 2 ? hx[2] : 0), (unsigned long long)hx[0], (unsigned long long)hx[1], np - 2, (unsigned long long)g_p3.n_swap, (unsigned long long)g_p3.n_place,
                  (unsigned long long)g_p3.n_tick_third, (unsigned long long)g_p3.n_exec[0], (unsigned long long)g_p3.n_exec[1], (unsigned long long)g_p3.n_exec[2]);
    }
}


static void mkdirs(const wchar_t *p) {
    wchar_t t[MAX_PATH]; wcsncpy(t, p, MAX_PATH - 1); t[MAX_PATH - 1] = 0;
    for (wchar_t *q = t + 3; *q; q++) if (*q == L'\\') { *q = 0; CreateDirectoryW(t, NULL); *q = L'\\'; }
    CreateDirectoryW(t, NULL);
}

// ---- log files: at most 12 files / 40 MB per log family in the log folder (oldest deleted first, at start; a file another running instance still has open cannot be deleted and stays) ----
static void log_rotate(const wchar_t *prefix) {
    static LogFile lf[512]; static wchar_t nm[512][64]; static unsigned char del[512]; int n = 0;
    wchar_t pat[MAX_PATH]; swprintf(pat, MAX_PATH, L"%ls\\%ls*.log", g_cfg.logdir, prefix);   // prefix = L"zar-multiplayer-" or L"zar-steam-observe-": each of the two log families is limited on its own (12 files / 40 MB each; stage 23), so the Steam logs of a run never push out the mod logs
    WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do { if (n < 512 && !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && wcslen(fd.cFileName) < 64) { wcscpy(nm[n], fd.cFileName); lf[n].mtime = (int64_t)(((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime); lf[n].size = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow; n++; } } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (logrot_plan(lf, n, 12, 40ull << 20, del) == 0) return;
    for (int i = 0; i < n; i++) if (del[i]) { wchar_t p[MAX_PATH]; swprintf(p, MAX_PATH, L"%ls\\%ls", g_cfg.logdir, nm[i]); DeleteFileW(p); }
}

// ---- in-process import-table patching: the EXE's own import table (data), never code. Used for (1) the command line the game's startup code reads, (2) the Steam leaderboard upload. ----
// (1) command line. The game's startup code (the CRT in the exe, before main) calls GetCommandLineA / GetCommandLineW once and caches the result; its --coop-host / --coop-join
// handling reads that. Our DLL is loaded while the exe's imports are resolved, i.e. before any of that runs: the exe's two import slots are pointed at functions returning the
// original command line plus the arguments from zar.ini. The wait below makes sure the socket hooks (init thread) are live before the game can use the arguments.
static HANDLE g_hooks_ev;                                        // manual-reset: set when the init thread has enabled the socket hooks (or given up)
static char *g_cmdA; static wchar_t *g_cmdW; static LPWSTR g_origW; static LPSTR g_origA;     // supplied command line / the game's own, unchanged one
static LPWSTR (WINAPI *o_gclW)(void); static LPSTR (WINAPI *o_gclA)(void); static int g_args_patched;   // g_args_patched: the exe's slots now point at the functions below
static void wait_hooks(void) { if (g_hooks_ev) WaitForSingleObject(g_hooks_ev, 8000); }
// Runs on the game's thread in its start-up code (never under the loader lock). The init thread decides BEFORE it sets the event whether the argument is supplied (g_args_go): withheld
// when the game's code did not verify (version differs) or, for a guest, when the host did not answer the start-up check (solo game).
static LPWSTR WINAPI h_GetCommandLineW(void) { wait_hooks(); return InterlockedCompareExchange(&g_args_go, 1, 1) ? g_cmdW : g_origW; }
static LPSTR WINAPI h_GetCommandLineA(void) { wait_hooks(); return InterlockedCompareExchange(&g_args_go, 1, 1) ? g_cmdA : g_origA; }
static void args_install(void) {
    LPWSTR ow = GetCommandLineW(); LPSTR oa = GetCommandLineA();
    char o8[4096]; WideCharToMultiByte(CP_UTF8, 0, ow, -1, o8, sizeof o8, NULL, NULL);
    char suf[160]; size_t sl = args_suffix(g_role, g_cfg.host, g_cfg.game_port, o8, suf, sizeof suf);
    if (!sl) {
        if (g_role == ROLE_HOST || g_role == ROLE_GUEST) logf_("ARGS: %s", cmd_has_coop(o8) ? "the command line already has --coop-host / --coop-join: left as it is" : "nothing to add (unusable host / port in the settings)");
        return;
    }
    size_t wl = wcslen(ow), al = strlen(oa);
    g_cmdW = (wchar_t *)calloc(wl + sl + 1, sizeof(wchar_t)); g_cmdA = (char *)calloc(al + sl + 1, 1);
    if (!g_cmdW || !g_cmdA) { logf_("ARGS: out of memory: arguments NOT supplied"); return; }
    wcscpy(g_cmdW, ow); for (size_t i = 0; i < sl; i++) g_cmdW[wl + i] = (wchar_t)(unsigned char)suf[i];
    strcpy(g_cmdA, oa); strcat(g_cmdA, suf); g_origW = ow; g_origA = oa;
    HMODULE exe = GetModuleHandleW(NULL), k32 = GetModuleHandleW(L"kernel32.dll");
    void **sw = iat_slot(exe, "KERNEL32.dll", "GetCommandLineW"), **sa = iat_slot(exe, "KERNEL32.dll", "GetCommandLineA");
    FARPROC rw = k32 ? GetProcAddress(k32, "GetCommandLineW") : NULL, ra = k32 ? GetProcAddress(k32, "GetCommandLineA") : NULL;
    // only patch a slot that holds the real, already-resolved function (otherwise the import table is not in the state this relies on)
    if (!sw || !sa || !rw || !ra || *sw != (void *)rw || *sa != (void *)ra) { logf_("ARGS: the exe's GetCommandLine import slots are not as expected (w=%p a=%p): arguments NOT supplied; use Steam launch options instead (see README)", (void *)sw, (void *)sa); return; }
    void *dummy;
    int okw = iat_patch(sw, (void *)h_GetCommandLineW, &dummy), oka = iat_patch(sa, (void *)h_GetCommandLineA, &dummy); g_args_patched = okw && oka;
    logf_("ARGS: no --coop-host / --coop-join on the command line: will supply \"%s\" from zar.ini (GetCommandLineW slot %s, GetCommandLineA slot %s) unless a later check withholds it (see the VERSION / REACH / SOLO lines)", suf + 1, okw ? "patched" : "FAILED", oka ? "patched" : "FAILED");
}

// (2) Steam leaderboards. The game uploads a score through SteamAPI_ISteamUserStats_UploadLeaderboardScore (one call site, inside the Steam callback pump; it treats a returned
// call handle of 0 as a failed upload and moves on to the next queue entry: checked in the disassembly, see README). For a session this mod has modified the exe's import slot is
// pointed at a function that returns 0 instead of calling Steam. Sessions that were not modified go straight to Steam's function. Nothing else about Steam is touched.
static uint64_t (*o_upload)(void *, uint64_t, int, int32_t, const int32_t *, int);
static uint64_t h_upload(void *iface, uint64_t lb, int method, int32_t score, const int32_t *det, int ndet) {
    if (InterlockedCompareExchange(&g_modified, 1, 1)) { logf_("LEADERBOARD: score upload BLOCKED (leaderboard %llu, score %d): this session was modified by the multiplayer mod; returned 0 (the game treats it as a failed upload)", (unsigned long long)lb, (int)score); return 0; }
    return o_upload(iface, lb, method, score, det, ndet);
}
static void leaderboard_hook_install(void) {
    HMODULE exe = GetModuleHandleW(NULL), st = GetModuleHandleW(L"steam_api64.dll");
    void **sl = iat_slot(exe, "steam_api64.dll", "SteamAPI_ISteamUserStats_UploadLeaderboardScore");
    FARPROC real = st ? GetProcAddress(st, "SteamAPI_ISteamUserStats_UploadLeaderboardScore") : NULL;
    if (!sl || !real || *sl != (void *)real) { logf_("LEADERBOARD: WARNING the upload import slot was not found / not as expected: score uploads of a modified session can NOT be blocked (do not use the mod on this game build)"); return; }
    void *old; if (!iat_patch(sl, (void *)h_upload, &old)) { logf_("LEADERBOARD: WARNING patching the upload import slot failed"); return; }
    o_upload = (uint64_t (*)(void *, uint64_t, int, int32_t, const int32_t *, int))old;
    logf_("LEADERBOARD: upload guard installed (passes through to Steam unless the session is modified)");
}

#define SL_INSTALLED_AT_START 1
static int g_sl_state; static char g_sl_why[300];    // stage 23: Steam logging inside role = menu: 0 = not requested / not running, 1 = installed (19 slots patched), 2 = refused (nothing patched; g_sl_why says why). Written once in DllMain, read later.
#include "steamnet_win.h"           // stage 24: the Steam mode (verification of the Steam functions, the SnSteam table, the socket worker)
// ---- money sharing switched off with three or more players (plan3.h): the HOST game's record of "the guest's money" (sharesw.h has the reasoning, the verification and the one write) ----
// Main-thread hook (runtime.h mt_pump, once per frame); host role only; clears the game's "guest's money is known" byte while the relay says an extra guest is joined. Faults inside shsw_step are caught here (it is NOINLINE).
static ShSw g_shsw;
static NOINLINE int share_step(int on, char *why, size_t wn) {
    ShCell c = { g_base, GA_WIN_SHARE_GUEST_REC, GA_WIN_SHARE_GUEST_REC_LEN, GA_G_SHARE_GUEST_VALID, 0x1B, GA_WIN_SHARE_GUEST_REC_FNV, fnv64 };
    return shsw_step(&g_shsw, &c, on, why, wn);
}
static void share_pump(void) {
    if (g_role != ROLE_HOST) return;
    int on = *(volatile int *)&g_R.sh_on; if (!on && g_shsw.state != 1) return;      // nothing is read or written while the switch is off (and the first check waits for the first extra guest)
    char why[300]; why[0] = 0; int r, was = g_shsw.state;
    __try { r = share_step(on, why, sizeof why); } __except (1) { g_shsw.state = 2; r = -3; }
    if (was == 0 && g_shsw.state == 1) logf_("SHARE: code window of the guest-money store (rva 0x%x, %u bytes) verified: the game's valid flag (rva 0x%x) is cleared once per frame while an extra guest is joined", (unsigned)GA_WIN_SHARE_GUEST_REC, (unsigned)GA_WIN_SHARE_GUEST_REC_LEN, (unsigned)GA_G_SHARE_GUEST_VALID);
    if (r == -1) logf_("SHARE: the host game's record of the guest's money is NOT cleared (%s). The share lines are still removed from every text, but a record set before the third player joined stays: do not use money sharing in this session", why);
    else if (r == -3) logf_("SHARE EXCEPTION in the main-thread hook: the host game's record is left alone from now on");
    else if (r == 1 && (g_shsw.clears <= 3 || (g_shsw.clears % 200) == 0)) logf_("SHARE: the host game's record of the guest's money was valid with an extra guest joined: cleared (%llu so far; code window verified)", (unsigned long long)g_shsw.clears);
}
#include "runtime.h"               // stage 18: role menu - run-time host / join / leave engine, the API (zarapi.h), settings persistence, the debug test-control pipe
#include "ovlhook.h"               // stage 19: role menu - the in-game panel (event hook, swap chain Present patch, D3D11 drawing, clipboard)
// ---- start-up: part 1 runs inside DllMain (loader lock: kernel32 only, nothing that waits), part 2 on a thread ----
static void write_off_line(const char *extra) {       // role off: at most one short line, overwritten at every start (the file never grows)
    mkdirs(g_cfg.logdir);
    wchar_t p[MAX_PATH]; swprintf(p, MAX_PATH, L"%ls\\zar-multiplayer-off.txt", g_cfg.logdir);
    HANDLE h = CreateFileW(p, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    char b[300]; int n = snprintf(b, sizeof b, "zar-multiplayer %s: role = off%s - nothing is hooked, no sockets are opened, the game runs as if the mod were not there. Set role = host or guest in zar.ini to use it.\r\n", MOD_VERSION, extra);
    DWORD w; WriteFile(h, b, (DWORD)n, &w, NULL); CloseHandle(h);
}
// ---- role = steam-observe (stage 13): own log file, then verify + patch the Steam import slots with the pass-through wrappers of steamobs_win.h. Nothing else is hooked. ----
static HANDLE g_so_file = INVALID_HANDLE_VALUE; static uint64_t g_so_bytes; static int g_so_capped;
static void so_file_sink(void *ud, const char *line, int n, int force) {       // called with the observer lock held
    (void)ud; if (g_so_file == INVALID_HANDLE_VALUE) return;
    uint64_t cap = (8ull << 20) + (force ? (1ull << 20) : 0); DWORD w;
    if (g_so_bytes + (uint64_t)n > cap) { if (!g_so_capped) { static const char m[] = "LOG size cap of this file reached: further lines are dropped\n"; WriteFile(g_so_file, m, sizeof m - 1, &w, NULL); g_so_capped = 1; } return; }
    WriteFile(g_so_file, line, (DWORD)n, &w, NULL); g_so_bytes += (uint64_t)n;
}
static FARPROC so_real_gp(void *ud, const char *name) { return GetProcAddress((HMODULE)ud, name); }
static void so_observe_start(int in_menu, int log_on) {      // in_menu = 1: stage 23, Steam logging inside role = menu (steamlog); 0: role = steam-observe (unchanged text). log_on = 0 (stage 24, Steam mode without steamlog): install the wrappers, write NO observer log
    if (!log_on) {
        HMODULE st64q = GetModuleHandleW(L"steam_api64.dll"); SoInstall rq; memset(&rq, 0, sizeof rq);
        if (!st64q) snprintf(rq.why, sizeof rq.why, "steam_api64.dll is not loaded in this process");
        else so_install((unsigned char *)GetModuleHandleW(NULL), "steam_api64.dll", so_real_gp, st64q, SO_SLOTS, SO_WRAP, g_so_orig, SO_NS, &rq);
        g_sl_state = rq.ok ? 1 : 2; snprintf(g_sl_why, sizeof g_sl_why, "%s", rq.why); return;
    }
    mkdirs(g_cfg.logdir); log_rotate(L"zar-steam-observe-");
    wchar_t path[MAX_PATH]; swprintf(path, MAX_PATH, L"%ls\\zar-steam-observe-%lu.log", g_cfg.logdir, GetCurrentProcessId());
    g_so_file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    so_start(so_file_sink, NULL);
    uint64_t now = so_now(); uint32_t tid = (uint32_t)GetCurrentThreadId();
    wchar_t exe[MAX_PATH]; GetModuleFileNameW(NULL, exe, MAX_PATH); const wchar_t *bn = wcsrchr(exe, L'\\'); bn = bn ? bn + 1 : exe;      // file name only: no folders in the log
    char exe8[MAX_PATH * 3]; WideCharToMultiByte(CP_UTF8, 0, bn, -1, exe8, sizeof exe8, NULL, NULL);
    SYSTEMTIME st; GetSystemTime(&st);
    so_emit(&g_so, now, tid, 1, "OBSERVE zar-multiplayer %s role=%s pid=%lu exe=%s start_utc=%04d-%02d-%02d %02d:%02d:%02d (time stamps in this file: milliseconds since this line, then the thread id)", MOD_VERSION, in_menu ? "menu (steamlog = 1)" : "steam-observe", GetCurrentProcessId(), exe8, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    if (in_menu) so_emit(&g_so, now, tid, 1, "OBSERVE Steam logging inside the normal mode (role = menu): observe only. The wrappers call the original Steam function with the same arguments and return exactly what it returned; they read memory and write this file, nothing else. They are installed at start-up; the multiplayer mod's own hooks, sockets and the leaderboard guard (a different import slot) are separate and are described in the zar-multiplayer-<pid>.log of the same run.");
    else so_emit(&g_so, now, tid, 1, "OBSERVE Stage 0: observe only. The wrappers call the original Steam function with the same arguments and return exactly what it returned; they read memory and write this file, nothing else. No Winsock hook, no command line argument, no relay, no listener, no leaderboard guard.");
    so_emit(&g_so, now, tid, 1, "OBSERVE privacy: Steam IDs are written as per-run tokens (user#N, lobby#N; self / lobby-owner marked), persona names only as byte lengths, game messages as kind, size and at most the first 24 bytes (a Hello's name and a Note's text are withheld).");
    so_emit(&g_so, now, tid, 1, "OBSERVE command line has +connect_lobby: %s (its value is not logged)", wcsstr(GetCommandLineW(), L"+connect_lobby") ? "yes" : "no");
    HMODULE st64 = GetModuleHandleW(L"steam_api64.dll"); SoInstall res; memset(&res, 0, sizeof res);
    if (!st64) snprintf(res.why, sizeof res.why, "steam_api64.dll is not loaded in this process");
    else so_install((unsigned char *)GetModuleHandleW(NULL), "steam_api64.dll", so_real_gp, st64, SO_SLOTS, SO_WRAP, g_so_orig, SO_NS, &res);
    so_emit(&g_so, now, tid, 1, "INSTALL %s: %s", res.ok ? "OK" : (in_menu ? "REFUSED (nothing was patched: no Steam wrapper is installed, the game's Steam calls are untouched and this log stays empty of Steam events)" : "REFUSED (nothing was patched, the game runs completely unmodified and this log stays empty of Steam events)"), res.why);
    if (res.ok) for (int i = 0; i < SO_NS; i++) so_emit(&g_so, now, tid, 1, "INSTALL slot rva=0x%x %s", (unsigned)SO_SLOTS[i].rva, SO_SLOTS[i].name);
    if (!res.ok) InterlockedExchange(&g_so_on, 0);
    g_sl_state = res.ok ? 1 : 2; snprintf(g_sl_why, sizeof g_sl_why, "%s", res.why);
}
static void early_init(void) {
    wchar_t dll[MAX_PATH];
    GetModuleFileNameW(g_self, dll, MAX_PATH);
    wcscpy(g_dlldir, dll);
    wchar_t *sl = wcsrchr(g_dlldir, L'\\'); if (sl) *sl = 0;
    cfg_load(GetCommandLineW());                       // zar.ini (in this folder) + environment overrides
    g_role = g_cfg.role_id;
    if (g_role == ROLE_STEAM_OBSERVE) { so_observe_start(0, 1); InitializeCriticalSection(&g_title_cs); g_title_on = 1; title_update(); return; }       // stage 13: nothing but the observer (no log file of the other kinds, no hook); stage 14: plus the title tag " [OBSERVE]" (one thread, DllMain)
    if (g_role == ROLE_OFF) { char x[80] = ""; if (!g_cfg.role_known) snprintf(x, sizeof x, " (role \"%.20s\" is not recognised: treated as off)", g_cfg.role); write_off_line(x); return; }
    g_debug = g_cfg.debug; g_log_cap = g_debug ? (64u << 20) : (8u << 20);
    mkdirs(g_cfg.logdir); log_rotate(L"zar-multiplayer-");
    wchar_t path[MAX_PATH];
    swprintf(path, MAX_PATH, L"%ls\\zar-multiplayer-%lu.log", g_cfg.logdir, GetCurrentProcessId());
    g_log = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    InitializeCriticalSection(&g_cs); InitializeCriticalSection(&g_ntc_cs); ntc_init(&g_ntc, g_role, g_cfg.key); g_ntc.enabled = 0; InitializeCriticalSection(&g_cur_cs); InitializeCriticalSection(&g_title_cs); InitializeCriticalSection(&g_rcs); InitializeCriticalSection(&g_hq_cs);
    InterlockedExchange(&g_ready, 1);
    wchar_t exe[MAX_PATH]; char exe8[MAX_PATH * 3], cmd8[4096];
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    WideCharToMultiByte(CP_UTF8, 0, exe, -1, exe8, sizeof exe8, NULL, NULL);
    WideCharToMultiByte(CP_UTF8, 0, GetCommandLineW(), -1, cmd8, sizeof cmd8, NULL, NULL);
    char exe_s[MAX_PATH], cmd_s[4096]; log_basename(exe8, exe_s, sizeof exe_s); log_cmdline(cmd8, cmd_s, sizeof cmd_s);      // mod 21.1: file name only; +connect_lobby value redacted
    logf_("zarhook zar-multiplayer %s (host + up to %d guests; pool3 + plan3 capable) loaded pid=%lu exe=%s", MOD_VERSION, NG_MAX, GetCurrentProcessId(), exe_s);
    logf_("cmdline=%s", cmd_s);
    cfg_log();
    logf_("role=%s -> %s", g_cfg.role, g_role == ROLE_HOST ? "host (relay: the one public listener + control channel)" : g_role == ROLE_GUEST ? "guest (asks the host for a slot; the host decides guest 1 / extra guest)" : g_role == ROLE_MENU ? "menu (idle: no --coop-host / --coop-join argument, no session; hosting / joining / leaving is started at run time through the API of zarapi.h)" : "passive (hook and log only)");
    g_nonce = rand64(); g_sn_cfg = g_cfg.steam && g_role == ROLE_MENU; g_sn_lobby_type = g_cfg.steam_invite_only ? 0 : 1; sns_init(&g_sns);
    if (g_role == ROLE_MENU) {                          // stage 18: no start-time work at all (no event, no argument patching); rt_menu_init (init thread) does the rest. Stage 23: except the Steam logging wrappers (steamlog), installed here exactly as role steam-observe does
        if (steamwrap_wanted(&g_cfg)) {
            so_observe_start(1, steamlog_active(&g_cfg));
            if (g_sl_state == 1) logf_("STEAMLOG: Steam import wrappers installed (%s%s): all %d Steam import slots verified and patched; %s%s", steamlog_active(&g_cfg) ? "steamlog = 1" : "steamlog = 0", g_cfg.steam ? ", steam = 1" : "", SO_NS,
                steamlog_active(&g_cfg) ? "logging into zar-steam-observe-" : "no observer log is written", steamlog_active(&g_cfg) ? "<pid>.log in the same folder" : "");
            else logf_("STEAMLOG: REFUSED, no Steam wrapper installed and nothing patched: %s", g_sl_why);
        } else logf_("STEAMLOG: off (steamlog = 0, steam = 0): no Steam wrappers, no zar-steam-observe log");
        return;
    }
    if (g_cfg.steamlog) logf_("STEAMLOG: steamlog = 1 is only used with role = menu: ignored for role %s", g_cfg.role);
    g_hooks_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    args_install();
}
// ---- stage 14: guest reachability probe (policy in status.h). Called on the init thread BEFORE any hook exists, so connect / select are the plain Winsock functions. ----
// Safe where it runs: a normal thread started after DllMain returned (the loader lock is free; ws2_32 is already loaded by the DLL's own imports), every call bounded by select() with the remaining budget.
static int probe_once(unsigned long addr, int port, int ms) {
    ULONGLONG pt0 = GetTickCount64();
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP); if (s == INVALID_SOCKET) return RP_ERROR;
    u_long nb = 1; ioctlsocket(s, FIONBIO, &nb);
    struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons((u_short)port); a.sin_addr.s_addr = addr;
    int res, cr = connect(s, (struct sockaddr *)&a, sizeof a);
    if (cr == 0) res = RP_OK;
    else if (WSAGetLastError() != WSAEWOULDBLOCK) res = WSAGetLastError() == WSAECONNREFUSED ? RP_REFUSED : RP_ERROR;
    else {
        fd_set wr, ex; FD_ZERO(&wr); FD_ZERO(&ex); FD_SET(s, &wr); FD_SET(s, &ex); struct timeval tv; tv.tv_sec = ms / 1000; tv.tv_usec = (ms % 1000) * 1000;
        int n = select(0, NULL, &wr, &ex, &tv);
        if (n == 0) res = RP_TIMEOUT; else if (n < 0) res = RP_ERROR;
        else if (FD_ISSET(s, &wr) && !FD_ISSET(s, &ex)) res = RP_OK;
        else { int se = 0, sl = sizeof se; getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&se, &sl); res = se == WSAECONNREFUSED ? RP_REFUSED : RP_ERROR; }
    }
    if (res == RP_OK) {       // stage 21: something accepted the connection - is it a host of this mod version? (preamble, then its answer; a busy host counts as a host)
        uint8_t pre[DOOR_CTL_LEN]; uint32_t pn = door_enc_ctl(pre); int sr = send(s, (const char *)pre, (int)pn, 0);
        uint8_t ack[DOOR_ACK_LEN]; size_t got = 0; int status = 0, pr = DOOR_MORE; unsigned hp = 0;
        long long left = (long long)ms - (long long)(GetTickCount64() - pt0); if (left < 400) left = 400;
        ULONGLONG t1 = GetTickCount64();
        while (sr == (int)pn && pr == DOOR_MORE && (long long)(GetTickCount64() - t1) < left) {
            int r = recv(s, (char *)ack + got, (int)(DOOR_ACK_LEN - got), 0);
            if (r > 0) { got += (size_t)r; pr = door_parse_ack(ack, got, &status, &hp); }
            else if (r == 0 || WSAGetLastError() != WSAEWOULDBLOCK) break;
            else Sleep(4);
        }
        res = pr == DOOR_OK ? RP_OK : pr == DOOR_VERSION ? RP_HOSTVER : RP_INCOMPAT;
    }
    closesocket(s); return res;
}
static int guest_probe(void) {
    unsigned long addr; if (!ipv4_parse(g_cfg.host, &addr)) return RP_SKIPPED;       // a host NAME cannot be resolved within a bound: not checked (old behaviour)
    WSADATA wd; WSAStartup(MAKEWORD(2, 2), &wd);
    ULONGLONG t0 = GetTickCount64(); int res = RP_ERROR;
    for (;;) {
        int rem = reach_budget((int)(GetTickCount64() - t0)); if (rem <= 0) break;
        res = probe_once(addr, host_port(), rem);
        int p = reach_pause(res); if (p < 0) break;
        if (reach_budget((int)(GetTickCount64() - t0) + p) <= 0) break;
        Sleep((DWORD)p);
    }
    return res;
}
// ---- stage 14: "game version differs" notice. A thread of the mod's own: waits until the game's window exists, then (once per distinct game exe fingerprint, remembered in version-notice.txt
// in the mod folder) shows ONE message box. The marker is written BEFORE the box so a killed process never repeats it. Never runs on the game's thread, never during start-up. ----
static DWORD WINAPI notice_thread(LPVOID unused) {
    (void)unused; int have = 0;
    for (int i = 0; i < 240 && !have; i++) { struct FindW f = { GetCurrentProcessId(), NULL }; EnumWindows(find_main, (LPARAM)&f); if (f.hw) have = 1; else Sleep(500); }
    if (!have) { logf_("VERSION notice: the game window never appeared: no message box"); return 0; }
    uint64_t h = 14695981039346656037ULL, size = 0; wchar_t exe[MAX_PATH]; GetModuleFileNameW(NULL, exe, MAX_PATH);
    HANDLE fh = CreateFileW(exe, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (fh != INVALID_HANDLE_VALUE) { static unsigned char buf[1 << 16]; DWORD got; while (ReadFile(fh, buf, sizeof buf, &got, NULL) && got) { for (DWORD i = 0; i < got; i++) { h ^= buf[i]; h *= 1099511628211ULL; } size += got; } CloseHandle(fh); }
    char fp[48]; vn_fingerprint(h, size, fp, sizeof fp);
    wchar_t mp[MAX_PATH + 24]; swprintf(mp, MAX_PATH + 24, L"%ls\\version-notice.txt", g_dlldir);
    static char old[2048], nw[2048]; old[0] = 0; DWORD rd = 0;
    HANDLE mh = CreateFileW(mp, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (mh != INVALID_HANDLE_VALUE) { ReadFile(mh, old, sizeof old - 1, &rd, NULL); old[rd] = 0; CloseHandle(mh); }
    if (vn_seen(old, fp)) { logf_("VERSION notice: already shown for this game version (%s): no message box", fp); return 0; }
    size_t nl = vn_add(old, fp, nw, sizeof nw);
    mh = CreateFileW(mp, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (mh != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(mh, nw, (DWORD)nl, &w, NULL); CloseHandle(mh); }
    logf_("VERSION notice: showing the message box once for game fingerprint %s", fp);
    MessageBoxW(NULL, L"This version of Zombies Aren't Real is different from the one the multiplayer mod was built for.\n\nThe multiplayer mod has switched itself off for this session: the game starts as a normal solo game and nothing is shared with other players.\n\nTo play multiplayer, install an updated mod (ask the person who gave you the mod).\n\nThis message is shown only once per game version.",
                L"Zombies Aren't Real - multiplayer mod inactive", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
    logf_("VERSION notice: message box closed");
    return 0;
}
static DWORD WINAPI init_thread2(LPVOID unused);
static DWORD WINAPI init_thread(LPVOID unused) { DWORD r = init_thread2(unused); if (g_hooks_ev) SetEvent(g_hooks_ev); return r; }
static DWORD WINAPI init_thread2(LPVOID unused) {
    (void)unused;
    if (g_role == ROLE_MENU) { rt_menu_init(); return 0; }       // stage 18: role menu: verify, install the main-thread hook only, wait for the API
    if (g_role == ROLE_HOST && !g_cfg.bind_loopback) {
        logf_("*** WARNING *** the public listener binds to %s:%d: it is reachable from other machines and parses bytes from them (only this one port; the game's own listener stays on 127.0.0.1). %s", g_cfg.bind, g_cfg.game_port,
              g_cfg.key[0] ? "A session key is set (every guest, the first included, must present it; it is sent unencrypted, so it keeps strangers out but does not stop eavesdropping)." : "NO SESSION KEY IS SET (key= in zar.ini / ZAR_KEY): ANYONE who can reach this port can join the session. Set a key.");
    }
    if (g_role == ROLE_GUEST && g_cfg.key[0] == 0) logf_("guest: no session key configured (fine if the host has none)");
    for (int g = 0; g <= NG_MAX; g++) { g_x[g].s = INVALID_SOCKET; }
    if (g_role == ROLE_HOST) InterlockedExchange(&g_game_bind_lo, 1);      // stage 21: from the first instant the game's own listener moves to 127.0.0.1 (ephemeral port); the front door owns <bind>:<game_port>
    g_title_on = g_role != ROLE_PASSIVE || g_cfg.label[0];
    if (g_title_on) { title_update(); HANDLE lt = CreateThread(NULL, 0, label_thread, NULL, 0, NULL); if (lt) CloseHandle(lt); }
    g_base = (unsigned char *)GetModuleHandleW(NULL);
    // stage 14, step 1: does the game's code match what the mod was written for? If not (a game update) the mod is INACTIVE for host and guest: no argument is supplied, no hook is
    // installed, no socket is opened (a half-working relay on unverified code could desync or corrupt a session; the plain game starts solo), the title says so and a notice is shown once.
    int sig_cmd = 0, sig_stamp = 0;
    if (g_role != ROLE_PASSIVE) {
        sig_cmd = scan_signature("lockstep_remote_cmd", CMD_SIG, CMD_RVA);
        sig_stamp = (g_role == ROLE_GUEST) ? scan_signature("lockstep_stamp", STAMP_SIG, STAMP_RVA) : 0;
#ifdef ZAR_DEV
        char fb[8]; if (env_get("ZAR_FORCE_VERSION_FAIL", fb, sizeof fb) && fb[0] == '1') { logf_("DEBUG: ZAR_FORCE_VERSION_FAIL=1 (development switch): pretending the code verification failed"); sig_cmd = 0; }
#endif
        if (!sig_cmd || (g_role == ROLE_GUEST && !sig_stamp)) {
            InterlockedExchange(&g_dormant, 1); InterlockedExchange(&g_args_go, 0);
            logf_("VERSION: the game's code differs from the build this mod was written for: the mod is INACTIVE (no --coop-host / --coop-join argument supplied, no hook installed, no socket opened); the game starts as a normal solo game. An updated mod is needed.");
            title_update();
            HANDLE nt = CreateThread(NULL, 0, notice_thread, NULL, 0, NULL); if (nt) CloseHandle(nt);
            return 0;
        }
    }
    // stage 14, step 2 (guest): is the host there? One bounded check of its public port (<= 1.5 s in all, on this thread - never under the loader lock; the game's start-up waits for the
    // answer inside GetCommandLine). No answer => no --coop-join: the game starts as a normal solo game and the mod stays out of the way (no hook, no socket).
    if (g_role == ROLE_GUEST && g_args_patched && g_cmdW) {
        int pr = guest_probe();
        logf_("REACH: host %s port %d: %s", g_cfg.host, host_port(), reach_text(pr));
        if (!reach_supply(g_cfg.solo_fallback, pr)) {
            InterlockedExchange(&g_solo, 1); InterlockedExchange(&g_args_go, 0);
            logf_("SOLO: the host did not answer (or is not a compatible host), so NO --coop-join is supplied: the game starts as a normal solo game (restart the game after the host is up to join; solo_fallback = 0 in zar.ini turns this check off)");
            if (g_cfg.messages) { MH_STATUS ms = MH_Initialize(); if (ms == MH_OK && msg_install("solo fallback: only the two message hooks exist, to say so in the game")) msg_enable_only(); }      // stage 16: the only hooks in this mode
            title_update();
            return 0;
        }
    }
    relay_init(&g_R, NULL, NULL, relay_log);
    lat_clock_us = qpc_us;
#ifdef ZAR_DEV
    {   // development switch (never documented for players): ZAR_LAT_DEBUG_DELAY="30,60,90" = artificial extra delay in ms for guests 2, 3, 4 ... (the mod's own Pong replies and its own measurement)
        char d[64];
        if (g_role == ROLE_HOST && env_get("ZAR_LAT_DEBUG_DELAY", d, sizeof d)) {
            int gi = 2; for (const char *q = d; *q && gi <= NG_MAX; gi++) { int v = atoi(q); if (v < 0) v = 0; if (v > 900) v = 900; g_R.dbg_pong_us[gi] = (int64_t)v * 1000; g_R.lat.dbg_us[gi] = (int64_t)v * 1000; const char *c = strchr(q, ','); if (!c) break; q = c + 1; }
            logf_("DEBUG: ZAR_LAT_DEBUG_DELAY active (artificial delays g2..g7 in ms: %lld %lld %lld %lld %lld %lld)", (long long)g_R.dbg_pong_us[2] / 1000, (long long)g_R.dbg_pong_us[3] / 1000, (long long)g_R.dbg_pong_us[4] / 1000, (long long)g_R.dbg_pong_us[5] / 1000, (long long)g_R.dbg_pong_us[6] / 1000, (long long)g_R.dbg_pong_us[7] / 1000);
        }
    }
#endif
    hio_init(&g_hio, &g_R, NULL, s1_real_recv, s1_real_send, gx_emit);
    { SessEnv se = { NULL, sc_send, sc_drop, sc_data_drop, sc_log, sc_pool_hash, sc_neg, sc_mode_for, sc_cur_up }; sess_init(&g_S, &se, (const uint8_t *)g_cfg.key, strlen(g_cfg.key)); }
    g_S.port = g_cfg.game_port; ctl_slots_init();
    int sig_link = scan_signature(LINK_SEND_SIG_NAME, LINK_SEND_SIG, LINK_SEND_RVA);
    (void)sig_link;
    {   // pool3 flag + runtime verification of every code window the logic assumes
        P3Env ev = { NULL, env_rd, env_wr, env_swap, env_tick, env_log }; g_p3.env = ev;
        g_p3_flag = g_cfg.pool3 && g_role != ROLE_PASSIVE;
        g_p3.lenient = !g_cfg.strict; if (g_p3_flag) logf_("POOL3 strict=%d (ZAR_POOL3_STRICT): %s", !g_p3.lenient, !g_p3.lenient ? "a failed image comparison disables substitution" : "a failed image comparison is logged with a diff and substitution continues; structural violations still disable");
        if (g_cfg.pool3 && g_role == ROLE_PASSIVE) logf_("POOL3 disabled (pool3=1 but role is unset/passive)");
        else if (!g_p3_flag) logf_("POOL3 disabled (ZAR_POOL3 is not 1): stage 4 behaviour, no pool3 hook is installed");
        else {
            char why[400];
            if (!sig_cmd || (g_role == ROLE_GUEST && !sig_stamp)) { snprintf(why, sizeof why, "the stage 4 hooks (lockstep_remote_cmd%s) did not verify", g_role == ROLE_GUEST ? "/lockstep_stamp" : ""); g_p3_verified = 0; }
            else g_p3_verified = p3_verify(why, sizeof why);
            if (!g_p3_verified) { logf_("POOL3 disabled (%s)", why); InterlockedExchange(&g_p3_mode, 0); InterlockedExchange(&g_p3_latched, 1); }
            else logf_("POOL3 runtime verification passed: pool3=1, role %s", g_role == ROLE_HOST ? "host" : "guest");
        }
    }
    g_barfix_on = g_cfg.barfix; if (g_p3_flag) logf_("BAR fix (stage 7): %s (ZAR_BARFIX); a 'BAR local=..' line is logged at every battle Start", g_barfix_on ? "ON" : "OFF");
    {   // ZAR_PLAN3 (extra guests take part in planning). Off = exactly stage 5.
        g_plan3_flag = g_cfg.plan3 && g_role != ROLE_PASSIVE;
        if (g_cfg.plan3 && g_role == ROLE_PASSIVE) logf_("PLAN3 disabled (plan3=1 but role is unset/passive)");
        else if (!g_plan3_flag) logf_("PLAN3 disabled (ZAR_PLAN3 is not 1): stage 5 behaviour in planning (extra guests' Plan_Edit frames are dropped, their loadouts are ignored; only guest 2 can take part in a battle)");
        else logf_("PLAN3 flag is ON (role %s): extra guests' planning edits, merged edit counters, Ready gating, battles with more than 2 guests%s; the separate loadouts need pool3 on all machines (ZAR_POOL3=%d, verified=%d here)", g_role == ROLE_HOST ? "host" : "guest", g_role == ROLE_HOST ? "" : " (host side)", g_p3_flag, g_p3_verified);
        if (g_role == ROLE_HOST) { g_neg.host_plan = g_plan3_flag; g_neg.host_want = g_p3_flag; g_neg.host_ok = g_p3_verified; g_neg.tag = P3_TAG; g_R.neg = &g_neg; if (g_plan3_flag) g_R.dumpf = plan_dump_cb; }
    }    HMODULE ws = LoadLibraryA("ws2_32.dll");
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
    if (g_role == ROLE_HOST || g_role == ROLE_GUEST) msg_install("host / guest");
    if (g_role == ROLE_HOST || g_role == ROLE_GUEST) { if (cursors_install() && g_role == ROLE_HOST) { g_R.cur.pub = cur_display_cb; g_R.cur.ud = NULL; g_R.cur.selftest = g_cur_selftest; } }
    st = MH_EnableHook(MH_ALL_HOOKS);
    logf_("MH_EnableHook(all)=%s", MH_StatusToString(st));
    if (g_role != ROLE_PASSIVE) leaderboard_hook_install();
    if (g_hooks_ev) SetEvent(g_hooks_ev);                 // the game may now read its (supplied) command line and connect
    logf_("link_send hook: not installed (params unknown; passive only)");
    if (g_role == ROLE_HOST) {
        g_R.allow_merge = cmd_hooked && st == MH_OK && !g_cfg.no_merge;
        logf_("host: merging of extra guests into battles %s (remote_cmd hook %s%s)", g_R.allow_merge ? "ALLOWED" : "DISABLED: extra guests can only spectate", cmd_hooked ? "ok" : "NOT installed", g_cfg.no_merge ? ", ZAR_NO_MERGE=1" : "");
        HANDLE th = CreateThread(NULL, 0, x_worker, NULL, 0, NULL); if (th) CloseHandle(th);
        HANDLE fh = CreateThread(NULL, 0, front_thread, NULL, 0, NULL); if (fh) CloseHandle(fh);
    }
#ifdef ZAR_DEV
    if (g_cur_selftest && InterlockedCompareExchange(&g_cur_state, 1, 1) == 1) { HANDLE th = CreateThread(NULL, 0, cur_selftest_thread, NULL, 0, NULL); if (th) CloseHandle(th); }
#endif
    if (g_role != ROLE_PASSIVE) {   // control channel (handshake: index assignment + key, mode negotiation, roster, pool hashes): host listens, guests connect
        HANDLE th = CreateThread(NULL, 0, g_role == ROLE_HOST ? ctl_host_thread : ctl_guest_thread, NULL, 0, NULL); if (th) CloseHandle(th);
        logf_("control channel started; pool3 hooks %s; mode is negotiated and latched at the first battle Start", g_p3_flag ? (g_p3_verified ? "installed" : "NOT installed") : "not requested");
    }    if (g_role == ROLE_GUEST && (!cmd_hooked || !stamp_hooked)) logf_("WARNING guest: remote_cmd hooked=%d stamp hooked=%d - a three-player battle needs both", cmd_hooked, stamp_hooked);
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID res) {
    (void)res;
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = h;
        DisableThreadLibraryCalls(h);
        early_init();                                  // settings, log, command line (kernel32 only). With role = off this is all that happens: no thread, no hook, no socket.
        if (g_role == ROLE_STEAM_OBSERVE && g_title_on) { HANDLE lt = CreateThread(NULL, 0, label_thread, NULL, 0, NULL); if (lt) CloseHandle(lt); }      // stage 14: the observer's title tag only
        if (g_role != ROLE_OFF && g_role != ROLE_STEAM_OBSERVE) { HANDLE t = CreateThread(NULL, 0, init_thread, NULL, 0, NULL); if (t) CloseHandle(t); else if (g_hooks_ev) SetEvent(g_hooks_ev); }   // hooks + sockets on a thread: no work under loader lock
    }
    else if (reason == DLL_PROCESS_DETACH && (g_role == ROLE_STEAM_OBSERVE || g_sl_state == 1)) { g_sn.enabled = 0; so_stop(); }     // final statistics (never blocks)
    return TRUE;
}
