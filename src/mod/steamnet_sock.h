// steamnet_sock.h (stage 24, mod 21.0) - the Winsock side of the tunnel's SnSock table (steamnet.h): non-blocking loopback sockets for the tunnel streams.
//   host:  each stream = one connection to the mod's OWN front door (127.0.0.1:<front port>), made from a per-peer SOURCE address 127.77.0.<10+slot>, so the front door's per-source
//          hardening (caps, failure pauses; portmux.h) treats every Steam guest separately instead of lumping all of them under 127.0.0.1;
//   guest: a listener on 127.0.0.1:<ephemeral>; whatever connects there (the mod's own control thread, the game's own join) becomes one stream.
// The caller defines SNS_socket / SNS_connect / SNS_bind / SNS_listen / SNS_accept / SNS_recv / SNS_send / SNS_close before including this file when it must use un-hooked originals
// (the DLL does: its Winsock hooks must not see the tunnel's sockets); otherwise the plain Winsock functions are used (offline harness).
#ifndef STEAMNET_SOCK_H
#define STEAMNET_SOCK_H
#include <winsock2.h>
#include <ws2tcpip.h>
#include "steamnet.h"
#ifndef SNS_socket
#define SNS_socket socket
#define SNS_connect connect
#define SNS_bind bind
#define SNS_listen listen
#define SNS_accept accept
#define SNS_recv recv
#define SNS_send send
#define SNS_close closesocket
#endif
#define SNS_MAX 256
typedef struct { SOCKET s[SNS_MAX]; uint8_t connecting[SNS_MAX]; SOCKET lst; int lport; int front_port; int n_src_fail; uint32_t src_base; void (*logf)(const char *fmt, ...); } SnsCtx;

static int sns_alloc(SnsCtx *x, SOCKET s) { for (int i = 0; i < SNS_MAX; i++) if (x->s[i] == INVALID_SOCKET) { x->s[i] = s; x->connecting[i] = 0; return i; } return -1; }
static void sns_init(SnsCtx *x) { memset(x, 0, sizeof *x); for (int i = 0; i < SNS_MAX; i++) x->s[i] = INVALID_SOCKET; x->lst = INVALID_SOCKET; x->src_base = (127u << 24) | (77u << 16) | 10u; }
static void sns_setup(SOCKET s) { u_long nb = 1; ioctlsocket(s, FIONBIO, &nb); int one = 1; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one); }
static int sns_connect_door(void *ud, int slot) {
    SnsCtx *x = (SnsCtx *)ud; if (x->front_port <= 0) return -1;
    SOCKET s = SNS_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP); if (s == INVALID_SOCKET) return -1;
    sns_setup(s);
    struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(x->src_base + (uint32_t)slot);
    if (SNS_bind(s, (struct sockaddr *)&a, sizeof a) != 0) { if (x->n_src_fail++ < 3 && x->logf) x->logf("tunnel: could not bind the source address for peer slot %d (error %d): that peer shares 127.0.0.1 with the others", slot, WSAGetLastError()); }
    memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons((u_short)x->front_port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int r = SNS_connect(s, (struct sockaddr *)&a, sizeof a), pending = 0;
    if (r != 0) { if (WSAGetLastError() != WSAEWOULDBLOCK) { SNS_close(s); return -1; } pending = 1; }
    int h = sns_alloc(x, s); if (h < 0) { SNS_close(s); return -1; }
    x->connecting[h] = (uint8_t)pending; return h;
}
// 1 = usable now, 0 = still connecting, -1 = the connect failed
static int sns_ready(SnsCtx *x, int h) {
    if (!x->connecting[h]) return 1;
    fd_set wr, ex; FD_ZERO(&wr); FD_ZERO(&ex); FD_SET(x->s[h], &wr); FD_SET(x->s[h], &ex); struct timeval tv = { 0, 0 };
    int n = select(0, NULL, &wr, &ex, &tv);
    if (n > 0 && FD_ISSET(x->s[h], &ex)) return -1;
    if (n > 0 && FD_ISSET(x->s[h], &wr)) { x->connecting[h] = 0; return 1; }
    return 0;
}
static int sns_accept(void *ud) {
    SnsCtx *x = (SnsCtx *)ud; if (x->lst == INVALID_SOCKET) return -1;
    struct sockaddr_in pa; int pl = sizeof pa; SOCKET n = SNS_accept(x->lst, (struct sockaddr *)&pa, &pl); if (n == INVALID_SOCKET) return -1;
    if ((ntohl(pa.sin_addr.s_addr) >> 24) != 127) { SNS_close(n); return -1; }         // only this PC
    sns_setup(n); int h = sns_alloc(x, n); if (h < 0) { SNS_close(n); return -1; } return h;
}
static int sns_recv(void *ud, int h, uint8_t *b, int cap) {
    SnsCtx *x = (SnsCtx *)ud; if (h < 0 || h >= SNS_MAX || x->s[h] == INVALID_SOCKET) return -2;
    int rd = sns_ready(x, h); if (rd < 0) return -2; if (rd == 0) return 0;
    int r = SNS_recv(x->s[h], (char *)b, cap, 0);
    if (r > 0) return r; if (r == 0) return -1;
    return WSAGetLastError() == WSAEWOULDBLOCK ? 0 : -2;
}
static int sns_send(void *ud, int h, const uint8_t *b, int n) {
    SnsCtx *x = (SnsCtx *)ud; if (h < 0 || h >= SNS_MAX || x->s[h] == INVALID_SOCKET) return -2;
    int rd = sns_ready(x, h); if (rd < 0) return -2; if (rd == 0) return 0;
    int r = SNS_send(x->s[h], (const char *)b, n, 0);
    if (r >= 0) return r;
    return WSAGetLastError() == WSAEWOULDBLOCK ? 0 : -2;
}
static void sns_shutdown_send(void *ud, int h) { SnsCtx *x = (SnsCtx *)ud; if (h >= 0 && h < SNS_MAX && x->s[h] != INVALID_SOCKET && !x->connecting[h]) shutdown(x->s[h], SD_SEND); }
static void sns_close(void *ud, int h) { SnsCtx *x = (SnsCtx *)ud; if (h >= 0 && h < SNS_MAX && x->s[h] != INVALID_SOCKET) { SNS_close(x->s[h]); x->s[h] = INVALID_SOCKET; x->connecting[h] = 0; } }
// guest: the local listener on 127.0.0.1:<ephemeral>; returns the port, 0 = failed
static int sns_listen(SnsCtx *x) {
    SOCKET L = SNS_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP); if (L == INVALID_SOCKET) return 0;
    struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = 0;
    if (SNS_bind(L, (struct sockaddr *)&a, sizeof a) != 0 || SNS_listen(L, 16) != 0) { SNS_close(L); return 0; }
    int al = sizeof a; if (getsockname(L, (struct sockaddr *)&a, &al) != 0) { SNS_close(L); return 0; }
    u_long nb = 1; ioctlsocket(L, FIONBIO, &nb); x->lst = L; x->lport = ntohs(a.sin_port); return x->lport;
}
static void sns_unlisten(SnsCtx *x) { if (x->lst != INVALID_SOCKET) { SNS_close(x->lst); x->lst = INVALID_SOCKET; } x->lport = 0; }
static void sns_close_all(SnsCtx *x) { for (int i = 0; i < SNS_MAX; i++) if (x->s[i] != INVALID_SOCKET) { SNS_close(x->s[i]); x->s[i] = INVALID_SOCKET; } sns_unlisten(x); }
static SnSock sns_table(SnsCtx *x) { SnSock t; t.ud = x; t.connect_door = sns_connect_door; t.accept = sns_accept; t.recv = sns_recv; t.send = sns_send; t.shutdown_send = sns_shutdown_send; t.close = sns_close; return t; }
#endif
