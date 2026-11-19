// fakesteam-hub.c (stage 24, development only) - a FAKE STEAM for LIVE tests with several real game windows on one PC (a real Steam account cannot connect to itself).
// It hosts the in-process fake of fakesteam.h (lobbies, callbacks, ISteamNetworkingMessages-like sessions, delay) behind two local TCP ports:
//   RPC port: binary requests from the mod DLL of each game window when it runs with the environment variable ZAR_STEAM_FAKE=<rpc port>:<node index>  (steamnet_fake.h)
//   CONTROL port (text lines): "invite <host node> <guest node>" (a Steam invite from the host's lobby arrives at the guest), "kill <node>" (that PC vanishes), "delay <ms>", "stats"
// Usage: fakesteam-hub.exe <rpc port> <control port> [delay ms]      Everything is loopback only. NOT shipped.
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include "fakesteam.h"
static Fs hubfs; static CRITICAL_SECTION cs;
static int rd_exact(SOCKET s, void *b, int n) { char *p = (char *)b; while (n > 0) { int r = recv(s, p, n, 0); if (r <= 0) return 0; p += r; n -= r; } return 1; }
static int wr_all(SOCKET s, const void *b, int n) { const char *p = (const char *)b; while (n > 0) { int r = send(s, p, n, 0); if (r <= 0) return 0; p += r; n -= r; } return 1; }
typedef struct { uint8_t *p; size_t n, cap; } Out;
static void o_put(Out *o, const void *d, size_t n) { if (o->n + n > o->cap) { o->cap = (o->n + n) * 2 + 256; o->p = (uint8_t *)realloc(o->p, o->cap); } memcpy(o->p + o->n, d, n); o->n += n; }
static void o_u32(Out *o, uint32_t v) { uint8_t b[4]; sn_wr32(b, v); o_put(o, b, 4); }
static void o_u64(Out *o, uint64_t v) { uint8_t b[8]; sn_wr64(b, v); o_put(o, b, 8); }
typedef struct { Out *o; int cnt; } PollAcc;
static void poll_cb(void *ctx, uint64_t peer, const uint8_t *d, uint32_t n) { PollAcc *a = (PollAcc *)ctx; o_u64(a->o, peer); o_u32(a->o, n); o_put(a->o, d, n); a->cnt++; }
static const char *cstr(const uint8_t *p, uint32_t n, char *tmp, size_t cap) { size_t k = n < cap - 1 ? n : cap - 1; memcpy(tmp, p, k); tmp[k] = 0; return tmp; }
static void handle(FsNode *me, int op, const uint8_t *in, uint32_t n, Out *o) {
    FS->now = (int64_t)GetTickCount64(); char k[40], v[40];
    switch (op) {
    case 2: o_u64(o, fsa_create(me, (int)sn_rd32(in), (int)sn_rd32(in + 4))); break;
    case 3: o_u64(o, fsa_join(me, sn_rd64(in))); break;
    case 4: fsa_leave(me, sn_rd64(in)); break;
    case 5: { uint32_t kl = sn_rd32(in + 8); o_u32(o, (uint32_t)fsa_set_data(me, sn_rd64(in), cstr(in + 12, kl, k, sizeof k), cstr(in + 12 + kl, n - 12 - kl, v, sizeof v))); break; }
    case 6: { char out[16]; int r = fsa_get_data(me, sn_rd64(in), cstr(in + 8, n - 8, k, sizeof k), out, sizeof out); o_u32(o, (uint32_t)r); o_put(o, out, (size_t)r); break; }
    case 7: o_u32(o, (uint32_t)fsa_request_data(me, sn_rd64(in))); break;
    case 8: o_u32(o, (uint32_t)fsa_joinable(me, sn_rd64(in), (int)sn_rd32(in + 8))); break;
    case 9: o_u32(o, (uint32_t)fsa_nmem(me, sn_rd64(in))); break;
    case 10: o_u64(o, fsa_member(me, sn_rd64(in), (int)sn_rd32(in + 8))); break;
    case 11: o_u64(o, fsa_owner(me, sn_rd64(in))); break;
    case 12: { uint64_t peer = sn_rd64(in); int ch = (int)sn_rd32(in + 8), fl = (int)sn_rd32(in + 12); uint32_t dl = sn_rd32(in + 16); o_u32(o, (uint32_t)fsa_send(me, peer, in + 20, dl, fl, ch)); break; }
    case 13: { PollAcc a = { 0, 0 }; Out body = { 0 }; a.o = &body; fsa_poll(me, (int)sn_rd32(in), poll_cb, &a, (int)sn_rd32(in + 4)); o_u32(o, (uint32_t)a.cnt); o_put(o, body.p, body.n); free(body.p); break; }
    case 14: o_u32(o, (uint32_t)fsa_accept(me, sn_rd64(in))); break;
    case 15: o_u32(o, (uint32_t)fsa_close(me, sn_rd64(in))); break;
    case 16: { uint8_t b[16]; int r = fsa_apires(me, sn_rd64(in), b, 16, 0); o_u32(o, (uint32_t)r); o_put(o, b, 16); break; }
    case 17: { int cnt = 0; Out body = { 0 }; uint8_t m[24]; (void)m; while (cnt < 16 && me->cbr != me->cbw && me->cbq[me->cbr].due <= FS->now) { FsCb *c = &me->cbq[me->cbr]; o_u32(&body, (uint32_t)c->id); o_u32(&body, (uint32_t)c->cub); o_put(&body, c->b, (size_t)c->cub); me->cbr = (me->cbr + 1) % FS_CBQ; cnt++; } o_u32(o, (uint32_t)cnt); o_put(o, body.p, body.n); free(body.p); break; }
    case 18: fs_invites++; break;
    default: break;
    }
}
static DWORD WINAPI client(LPVOID p) {
    SOCKET s = (SOCKET)(uintptr_t)p; FsNode *me = NULL; int idx = -1;
    for (;;) {
        uint8_t h[5]; if (!rd_exact(s, h, 5)) break; uint32_t len = sn_rd32(h); int op = h[4]; if (len > (1u << 22)) break;
        uint8_t *in = (uint8_t *)malloc(len + 1); if (len && !rd_exact(s, in, (int)len)) { free(in); break; }
        Out o = { 0 };
        EnterCriticalSection(&cs);
        if (op == 1) { idx = (int)sn_rd32(in); if (idx >= 0 && idx < FS_NODES) { me = &FS->n[idx]; me->alive = 1; o_u64(&o, me->id); printf("node %d connected\n", idx); fflush(stdout); } }
        else if (me) handle(me, op, in, len, &o);
        LeaveCriticalSection(&cs);
        uint8_t rl[4]; sn_wr32(rl, (uint32_t)o.n); int ok = wr_all(s, rl, 4) && (o.n == 0 || wr_all(s, o.p, (int)o.n)); free(o.p); free(in); if (!ok) break;
    }
    if (idx >= 0) { EnterCriticalSection(&cs); fs_kill(idx); LeaveCriticalSection(&cs); printf("node %d gone (killed in the fake: its lobby membership ended, sessions failed)\n", idx); fflush(stdout); }
    closesocket(s); return 0;
}
static DWORD WINAPI control(LPVOID p) {
    SOCKET s = (SOCKET)(uintptr_t)p; char line[200]; int n = 0; char c;
    while (recv(s, &c, 1, 0) == 1) { if (c == '\r') continue; if (c != '\n' && n < 198) { line[n++] = c; continue; } line[n] = 0; n = 0; char reply[200] = "ERR\n"; int a, b;
        EnterCriticalSection(&cs); FS->now = (int64_t)GetTickCount64();
        if (sscanf(line, "invite %d %d", &a, &b) == 2 && a >= 0 && b >= 0 && a < FS_NODES && b < FS_NODES && FS->n[a].in_lobby) { uint8_t d[16]; sn_wr64(d, FS->n[a].in_lobby); sn_wr64(d + 8, FS->n[a].id); fs_push(&FS->n[b], SNCB_JOIN_REQ, d, 16, 1); snprintf(reply, sizeof reply, "OK invite sent\n"); }
        else if (sscanf(line, "kill %d", &a) == 1 && a >= 0 && a < FS_NODES) { fs_kill(a); snprintf(reply, sizeof reply, "OK killed\n"); }
        else if (sscanf(line, "delay %d", &a) == 1) { FS->delay_ms = a; snprintf(reply, sizeof reply, "OK\n"); }
        else if (!strncmp(line, "stats", 5)) snprintf(reply, sizeof reply, "OK msgs=%llu max_msg=%u max_pending=%u invites_dialogs=%d\n", (unsigned long long)FS->total_msgs, FS->max_msg_seen, FS->max_pending, fs_invites);
        LeaveCriticalSection(&cs); send(s, reply, (int)strlen(reply), 0); }
    closesocket(s); return 0;
}
static SOCKET listen_on(int port) { SOCKET L = socket(AF_INET, SOCK_STREAM, 0); struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons((u_short)port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); int one = 1; setsockopt(L, SOL_SOCKET, SO_REUSEADDR, (char *)&one, sizeof one); if (bind(L, (struct sockaddr *)&a, sizeof a) || listen(L, 8)) { printf("cannot listen on %d\n", port); exit(2); } return L; }
static DWORD WINAPI ctl_acceptor(LPVOID p) { SOCKET L = (SOCKET)(uintptr_t)p; for (;;) { SOCKET s = accept(L, NULL, NULL); if (s == INVALID_SOCKET) break; CreateThread(NULL, 0, control, (LPVOID)(uintptr_t)s, 0, NULL); } return 0; }
int main(int argc, char **argv) {
    if (argc < 3) { printf("usage: fakesteam-hub <rpc port> <control port> [delay ms]\n"); return 1; }
    WSADATA wd; WSAStartup(MAKEWORD(2, 2), &wd); InitializeCriticalSection(&cs); fs_init(&hubfs); FS->delay_ms = argc > 3 ? atoi(argv[3]) : 0;
    for (int i = 0; i < FS_NODES; i++) FS->n[i].alive = 0;
    SOCKET L = listen_on(atoi(argv[1])), C = listen_on(atoi(argv[2])); CreateThread(NULL, 0, ctl_acceptor, (LPVOID)(uintptr_t)C, 0, NULL);
    printf("fake Steam hub: rpc %s control %s delay %d ms\n", argv[1], argv[2], FS->delay_ms); fflush(stdout);
    for (;;) { SOCKET s = accept(L, NULL, NULL); if (s == INVALID_SOCKET) break; int one = 1; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (char *)&one, sizeof one); CreateThread(NULL, 0, client, (LPVOID)(uintptr_t)s, 0, NULL); }
    return 0;
}
