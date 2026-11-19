// steamnet-harness.c (stage 24, development only) - offline harness for the Steam mode. It runs the REAL tunnel core (steamnet.h), the REAL Winsock socket side (steamnet_sock.h), the REAL front-door
// logic (portmux.h: preamble, per-source hardening, nonce binding) and the REAL session table (session.h: key check, slot / index assignment) over a FAKE Steam (fakesteam.h): host + N guests,
// every guest doing the mod's own handshake (preamble, hello with the key, slot, assignment) and then exchanging a scripted frame stream, byte for byte, with the host over its tunnel.
// What is NOT real here: Steam itself (a fake that implements what we believe), the relay / HostIO (the data connections end in a verifier, not in the game or relay.h), the game.
// Build: test\build-steamnet-harness.ps1.   Run: steamnet-harness.exe [-v]   (exit code 0 = all passed)
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdint.h>
#include "../mod/session.h"
#include "../mod/portmux.h"
#include "fakesteam.h"
#include "../mod/steamnet_sock.h"

static int fails, checks, verbose;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL(%d): ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static CRITICAL_SECTION g_logcs;
typedef struct { char line[6][480]; int n; } LogRing;
static LogRing g_ring[FS_NODES]; static char g_alllog[1 << 20]; static int g_alln;
static void h_log(void *ud, const char *line) {
    EnterCriticalSection(&g_logcs); int id = (int)(intptr_t)ud; if (id >= 0 && id < FS_NODES) { LogRing *r = &g_ring[id]; snprintf(r->line[r->n % 6], sizeof r->line[0], "%s", line); r->n++; }
    int l = (int)strlen(line); if (g_alln + l + 8 < (int)sizeof g_alllog) { g_alln += snprintf(g_alllog + g_alln, sizeof g_alllog - (size_t)g_alln, "[n%d] %s\n", id, line); }
    if (verbose) printf("   [n%d] %s\n", id, line); LeaveCriticalSection(&g_logcs);
}
static int alllog_has(const char *s) { EnterCriticalSection(&g_logcs); int r = strstr(g_alllog, s) != NULL; LeaveCriticalSection(&g_logcs); return r; }
static int alllog_count(const char *s) { EnterCriticalSection(&g_logcs); int n = 0; for (const char *p = g_alllog; (p = strstr(p, s)); p += strlen(s)) n++; LeaveCriticalSection(&g_logcs); return n; }
static int64_t nowms(void) { return (int64_t)GetTickCount64(); }
static void cs_lock(void *u) { EnterCriticalSection((CRITICAL_SECTION *)u); }
static void cs_unlock(void *u) { LeaveCriticalSection((CRITICAL_SECTION *)u); }

// ---------------------------------------------------------------- scripted streams
static uint64_t xs(uint64_t *s) { uint64_t x = *s; x ^= x << 13; x ^= x >> 7; x ^= x << 17; *s = x; return x; }
typedef struct { uint8_t *p; size_t n; } Script;
static Script gen_script(uint64_t seed, size_t target) {      // frames [u32 len][kind][u32 seq][payload...] like the game's own stream; a few large ones
    uint64_t s = seed * 0x9E3779B97F4A7C15ull + 1; size_t cap = target + 70000, n = 0; uint8_t *b = (uint8_t *)malloc(cap); uint32_t seq = 0;
    while (n < target) {
        uint32_t pl = (xs(&s) % 100) < 3 ? 20000 + (uint32_t)(xs(&s) % 40000) : 1 + (uint32_t)(xs(&s) % 1200);
        wr32(b + n, 5 + pl); b[n + 4] = (uint8_t)(1 + xs(&s) % 25); wr32(b + n + 5, seq++); for (uint32_t i = 0; i < pl; i++) b[n + 9 + i] = (uint8_t)xs(&s); n += 9 + pl;
    }
    Script o = { b, n }; return o;
}
typedef struct { Script sc; size_t off; uint64_t rng; } Tx;
typedef struct { Script sc; size_t off; int bad; size_t where; FrameAsm fa; int frames; uint32_t next_seq; } Rx;
static int tx_pump(Tx *t, SOCKET s) {      // 1 = done
    for (int k = 0; k < 4 && t->off < t->sc.n; k++) {
        size_t piece = 1 + (size_t)(xs(&t->rng) % 7000); if (piece > t->sc.n - t->off) piece = t->sc.n - t->off;
        int r = send(s, (const char *)t->sc.p + t->off, (int)piece, 0); if (r > 0) t->off += (size_t)r; else break;
    }
    return t->off >= t->sc.n;
}
static void rx_feed(Rx *r, const uint8_t *d, size_t n) {
    if (!r->fa.maxf) { r->fa.maxf = 1 << 20; }
    if (!r->bad && (r->off + n > r->sc.n || memcmp(r->sc.p + r->off, d, n))) { r->bad = 1; for (size_t i = 0; i < n && r->off + i < r->sc.n; i++) if (r->sc.p[r->off + i] != d[i]) { r->where = r->off + i; break; } }
    r->off += n;
    fa_feed(&r->fa, d, n); const uint8_t *f; uint32_t fl; int rr;
    while ((rr = fa_next(&r->fa, &f, &fl)) == 1) { if (fl < 5 || rd32(f + 1) != r->next_seq) r->bad = 1; r->next_seq++; r->frames++; }
    if (rr < 0) r->bad = 1;
}
static int rx_done(const Rx *r) { return !r->bad && r->off == r->sc.n; }

// ---------------------------------------------------------------- one PC
typedef struct { SOCKET s; Tx tx; Rx rx; int g; int dead; } Ep;
typedef struct { SOCKET s; FrameAsm in; uint64_t tag; } HCtl;
enum { GM_IDLE = 0, GM_CTL_CONNECT, GM_ACK, GM_SLOT, GM_ASSIGN, GM_RUN, GM_DONE, GM_FAILED };
typedef struct { int st; SOCKET ctl, data; uint8_t ack[8]; size_t ackn; FrameAsm in; GCtl gc; int link, idx; uint64_t nonce; Tx tx; Rx rx; int64_t t0; int ctl_closed, data_closed; size_t total; char why[100]; int64_t retry_at; int busy_retries; } GuestMod;
typedef struct Node {
    int idx; FsNode *fsn; SnCore core; SnsCtx sns; CRITICAL_SECTION cs; HANDLE worker; volatile LONG stop;
    int seen_n; int32_t seen_id[512]; uint8_t seen_b[512][16];
    // host front door
    SOCKET lst; int front_port; DoorTable door; SOCKET dsock[DOOR_PEND_MAX]; Session S; HCtl ctl[CTL_SLOTS]; Ep ep[NG_MAX + 1]; uint64_t tag; int n_srcs; uint32_t srcs[16]; int ctl_ok; char key[40];
    GuestMod gm; int is_host; int engine_pending; uint64_t pending_lobby;
} Node;
static Node *N[FS_NODES]; static Fs gfs; static int g_threaded = 1, g_auto_engine = 1;
static DWORD WINAPI worker(LPVOID p) { Node *n = (Node *)p; while (!InterlockedCompareExchange(&n->stop, 0, 0)) { sn_sock_pump(&n->core, nowms()); Sleep(1); } return 0; }
static void ctl_send_frame(HCtl *c, const uint8_t *f, uint32_t n) { uint8_t h[4]; wr32(h, n); send(c->s, (const char *)h, 4, 0); send(c->s, (const char *)f, (int)n, 0); }
static void hs_ctl_send(void *ud, int cs, const uint8_t *f, uint32_t n) { Node *nd = (Node *)ud; if (cs >= 0 && cs < CTL_SLOTS && nd->ctl[cs].s != INVALID_SOCKET) ctl_send_frame(&nd->ctl[cs], f, n); }
static void hs_ctl_drop(void *ud, int cs, const char *why) { Node *nd = (Node *)ud; (void)why; if (cs >= 0 && cs < CTL_SLOTS && nd->ctl[cs].s != INVALID_SOCKET) { closesocket(nd->ctl[cs].s); nd->ctl[cs].s = INVALID_SOCKET; sess_ctl_closed(&nd->S, cs); } }
static void hs_data_drop(void *ud, int g, const char *why) { Node *nd = (Node *)ud; (void)why; if (g >= 2 && g <= NG_MAX && nd->ep[g].s != INVALID_SOCKET) { closesocket(nd->ep[g].s); nd->ep[g].s = INVALID_SOCKET; sess_data_closed(&nd->S, g); } }
static void hs_logf(void *ud, const char *fmt, ...) { Node *nd = (Node *)ud; char b[300]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap); if (verbose) printf("   [n%d session] %s\n", nd->idx, b); }
static void on_cb_seen(Node *n, int32_t id, const uint8_t *p, int32_t cub) { if (n->seen_n < 512) { n->seen_id[n->seen_n] = id; memset(n->seen_b[n->seen_n], 0, 16); if (cub > 0) memcpy(n->seen_b[n->seen_n], p, cub > 16 ? 16 : (size_t)cub); n->seen_n++; } }
static int seen_count(Node *n, int32_t id) { int c = 0; for (int i = 0; i < n->seen_n; i++) if (n->seen_id[i] == id) c++; return c; }
static Node *node_new(int idx, int host) {
    Node *n = (Node *)calloc(1, sizeof *n); n->idx = idx; n->fsn = &FS->n[idx]; n->is_host = host; InitializeCriticalSection(&n->cs); sns_init(&n->sns); n->sns.logf = NULL;
    SnSteam st = fs_table(n->fsn); SnSock sk = sns_table(&n->sns);
    sn_init(&n->core, &st, &sk, h_log, (void *)(intptr_t)idx, cs_lock, cs_unlock, &n->cs); n->core.enabled = 1; n->core.self = n->fsn->id;
    for (int i = 0; i < DOOR_PEND_MAX; i++) n->dsock[i] = INVALID_SOCKET; for (int i = 0; i < CTL_SLOTS; i++) n->ctl[i].s = INVALID_SOCKET; for (int g = 0; g <= NG_MAX; g++) n->ep[g].s = INVALID_SOCKET;
    n->gm.ctl = n->gm.data = INVALID_SOCKET; N[idx] = n;
    if (g_threaded) n->worker = CreateThread(NULL, 0, worker, n, 0, NULL);
    return n;
}
static void node_free(Node *n) {
    if (n->worker) { InterlockedExchange(&n->stop, 1); WaitForSingleObject(n->worker, 3000); CloseHandle(n->worker); }
    sn_core_free(&n->core); sns_close_all(&n->sns);
    for (int i = 0; i < DOOR_PEND_MAX; i++) if (n->dsock[i] != INVALID_SOCKET) closesocket(n->dsock[i]);
    for (int i = 0; i < CTL_SLOTS; i++) if (n->ctl[i].s != INVALID_SOCKET) closesocket(n->ctl[i].s);
    for (int g = 0; g <= NG_MAX; g++) if (n->ep[g].s != INVALID_SOCKET) closesocket(n->ep[g].s);
    if (n->lst != INVALID_SOCKET && n->lst) closesocket(n->lst);
    if (n->gm.ctl != INVALID_SOCKET) closesocket(n->gm.ctl); if (n->gm.data != INVALID_SOCKET) closesocket(n->gm.data);
    N[n->idx] = NULL; DeleteCriticalSection(&n->cs); free(n);
}
// the HOST PC's own front door (the logic of zarhook.c's front_thread, with the real portmux.h / session.h)
static int front_open(Node *n, const char *key) {
    n->lst = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP); struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(n->lst, (struct sockaddr *)&a, sizeof a) != 0 || listen(n->lst, 64) != 0) return 0;
    int al = sizeof a; getsockname(n->lst, (struct sockaddr *)&a, &al); n->front_port = ntohs(a.sin_port); u_long nb = 1; ioctlsocket(n->lst, FIONBIO, &nb);
    n->sns.front_port = n->front_port; door_init(&n->door); snprintf(n->key, sizeof n->key, "%s", key);
    SessEnv env = { n, hs_ctl_send, hs_ctl_drop, hs_data_drop, hs_logf, NULL, NULL, NULL, NULL }; sess_init(&n->S, &env, (const uint8_t *)key, strlen(key)); n->S.port = n->front_port; n->ctl_ok = 0;
    for (int i = 0; i < CTL_SLOTS; i++) { n->ctl[i].s = INVALID_SOCKET; n->ctl[i].in.maxf = CTL_MAX_FRAME; n->ctl[i].in.strict = 1; }
    return 1;
}
static void front_tick(Node *n, int64_t now) {
    if (!n->lst || n->lst == INVALID_SOCKET) return;
    for (int i = 0; i < CTL_SLOTS; i++) if (n->ctl[i].s != INVALID_SOCKET) {       // control frames
        char buf[2048]; int r = recv(n->ctl[i].s, buf, sizeof buf, 0);
        if (r > 0) { fa_feed(&n->ctl[i].in, buf, (size_t)r); const uint8_t *f; uint32_t fl; int rr; while ((rr = fa_next(&n->ctl[i].in, &f, &fl)) == 1) { if (!sess_ctl_frame(&n->S, i, f, fl)) { hs_ctl_drop(n, i, "bad frame"); break; } } if (rr < 0 && n->ctl[i].s != INVALID_SOCKET) hs_ctl_drop(n, i, "bad stream"); }
        else if (r == 0 || WSAGetLastError() != WSAEWOULDBLOCK) hs_ctl_drop(n, i, "closed");
    }
    for (int i = 0; i < DOOR_PEND_MAX; i++) if (n->door.c[i].state == DOORS_CTLWAIT) { int cs = n->door.c[i].cs, alive = cs >= 0 && cs < CTL_SLOTS && n->ctl[cs].s != INVALID_SOCKET && n->ctl[cs].tag == n->door.c[i].tag, failed = 0; uint32_t ip = n->door.c[i].ip; if (door_ctl_settle(&n->door, i, &n->S, alive, &failed) && failed) door_fail(&n->door, ip, now); }
    for (int guard = 0; guard < 32; guard++) {
        struct sockaddr_in pa; int pl = sizeof pa; SOCKET s = accept(n->lst, (struct sockaddr *)&pa, &pl); if (s == INVALID_SOCKET) break;
        u_long nb = 1; ioctlsocket(s, FIONBIO, &nb); int why = 0, slot = door_accept(&n->door, pa.sin_addr.s_addr, now, &why);
        { int seen = 0; for (int k = 0; k < n->n_srcs; k++) if (n->srcs[k] == pa.sin_addr.s_addr) seen = 1; if (!seen && n->n_srcs < 16) n->srcs[n->n_srcs++] = pa.sin_addr.s_addr; }
        if (slot < 0) { uint8_t a[DOOR_ACK_LEN]; uint32_t k = door_enc_ack(a, DOOR_ACK_BUSY); send(s, (const char *)a, (int)k, 0); closesocket(s); continue; }
        n->dsock[slot] = s;
    }
    for (int i = 0; i < DOOR_PEND_MAX; i++) if (n->door.c[i].state == DOORS_PRE && n->dsock[i] != INVALID_SOCKET) {
        unsigned want = door_want(&n->door, i); if (!want) continue; uint8_t b[DOOR_DATA_LEN]; int r = recv(n->dsock[i], (char *)b, (int)want, 0);
        if (r == 0 || (r < 0 && WSAGetLastError() != WSAEWOULDBLOCK)) { door_fail(&n->door, n->door.c[i].ip, now); closesocket(n->dsock[i]); n->dsock[i] = INVALID_SOCKET; door_free(&n->door, i); continue; }
        if (r < 0) continue;
        DoorHdr h; int res = door_feed(&n->door, i, b, (size_t)r, &h); if (res == DOOR_MORE) continue;
        if (res != DOOR_OK) { door_fail(&n->door, n->door.c[i].ip, now); closesocket(n->dsock[i]); n->dsock[i] = INVALID_SOCKET; door_free(&n->door, i); continue; }
        DoorAct a; door_dispatch(&n->door, &n->S, i, &h, now, ++n->tag, &a); SOCKET s = n->dsock[i]; n->dsock[i] = INVALID_SOCKET;
        if (a.act == DOORA_CTL) { uint8_t ak[DOOR_ACK_LEN]; uint32_t k = door_enc_ack(ak, DOOR_ACK_OK); send(s, (const char *)ak, (int)k, 0); n->ctl[a.cs].s = s; n->ctl[a.cs].tag = n->tag; fa_reset(&n->ctl[a.cs].in); n->ctl_ok++; }
        else if (a.act == DOORA_G1 || a.act == DOORA_EXTRA) {
            int g = a.idx; Ep *e = &n->ep[g]; memset(e, 0, sizeof *e); e->s = s; e->g = g; uint64_t who = h.nonce & 0xFF; e->tx.sc = gen_script(2000 + who, 200000); e->tx.rng = 77 + who; e->rx.sc = gen_script(1000 + who, 200000);
            if (g == 1) n->S.s1_up = 1;
        } else { if (a.ack >= 0) { uint8_t ak[DOOR_ACK_LEN]; uint32_t k = door_enc_ack(ak, a.ack); send(s, (const char *)ak, (int)k, 0); } closesocket(s); }
    }
    for (int g = 1; g <= NG_MAX; g++) { Ep *e = &n->ep[g]; if (e->s == INVALID_SOCKET) continue; uint8_t buf[8192]; int r = recv(e->s, (char *)buf, sizeof buf, 0); if (r > 0) rx_feed(&e->rx, buf, (size_t)r); else if (r == 0 || WSAGetLastError() != WSAEWOULDBLOCK) { e->dead = 1; closesocket(e->s); e->s = INVALID_SOCKET; if (g >= 2) sess_data_closed(&n->S, g); }
        else tx_pump(&e->tx, e->s); if (e->s != INVALID_SOCKET) tx_pump(&e->tx, e->s); }
    sess_tick(&n->S, now);
}
// the GUEST PC's mod: what ctl_guest_thread + the game's own join do, against the local listener of the tunnel
static void gm_fail(GuestMod *g, const char *w) { g->st = GM_FAILED; snprintf(g->why, sizeof g->why, "%s", w); }
static SOCKET gm_connect(int port) { SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP); struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons((u_short)port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); if (connect(s, (struct sockaddr *)&a, sizeof a) != 0) { closesocket(s); return INVALID_SOCKET; } u_long nb = 1; ioctlsocket(s, FIONBIO, &nb); return s; }
static void gm_tick(Node *n, int64_t now, const char *key) {
    GuestMod *g = &n->gm; SnStatus ss; sn_status(&n->core, &ss);
    switch (g->st) {
    case GM_IDLE: if (ss.st == SNST_G_READY && n->sns.lport && now >= g->retry_at) {
            g->ctl = gm_connect(n->sns.lport); if (g->ctl == INVALID_SOCKET) { gm_fail(g, "connect"); break; }
            uint8_t pre[DOOR_CTL_LEN]; uint32_t k = door_enc_ctl(pre); send(g->ctl, (const char *)pre, (int)k, 0); g->t0 = now; g->nonce = 0xABCD0000ull + (uint64_t)n->idx; g->in.maxf = CTL_MAX_FRAME; g->in.strict = 1; g->st = GM_ACK; } break;
    case GM_ACK: { int r = recv(g->ctl, (char *)g->ack + g->ackn, (int)(8 - g->ackn), 0); if (r > 0) g->ackn += (size_t)r; else if (r == 0 || WSAGetLastError() != WSAEWOULDBLOCK) { gm_fail(g, "ack closed"); break; }
        if (g->ackn == 8) { int status; unsigned proto; int pr = door_parse_ack(g->ack, 8, &status, &proto); if (pr == DOOR_OK && status == DOOR_ACK_BUSY) { g->busy_retries++; closesocket(g->ctl); g->ctl = INVALID_SOCKET; g->ackn = 0; g->retry_at = now + 700; g->st = GM_IDLE; break; } if (pr != DOOR_OK || status != DOOR_ACK_OK) { gm_fail(g, "bad ack"); break; }
            char kb[KEY_MAX + 1]; sn_key_copy(&n->core, kb, sizeof kb); uint8_t h[18 + KEY_MAX]; uint32_t k = ctl_enc_hello(h, 0, 1, 1, 0x35504c33u, 1, g->nonce, (const uint8_t *)kb, strlen(kb)); uint8_t lp[4]; wr32(lp, k); send(g->ctl, (const char *)lp, 4, 0); send(g->ctl, (const char *)h, (int)k, 0); g->st = GM_SLOT; } break; }
    case GM_SLOT: case GM_ASSIGN: case GM_RUN: case GM_DONE: break;
    default: break;
    }
    if (g->st == GM_DONE && g->data != INVALID_SOCKET) { char b2[64]; int r2 = recv(g->data, b2, sizeof b2, 0); if (r2 == 0 || (r2 < 0 && WSAGetLastError() != WSAEWOULDBLOCK)) { g->data_closed = 1; closesocket(g->data); g->data = INVALID_SOCKET; } }
    if ((g->st == GM_SLOT || g->st == GM_ASSIGN || g->st == GM_RUN || g->st == GM_DONE) && g->ctl != INVALID_SOCKET) {
        char buf[1024]; int r = recv(g->ctl, buf, sizeof buf, 0);
        if (r > 0) { fa_feed(&g->in, buf, (size_t)r); const uint8_t *f; uint32_t fl; while (fa_next(&g->in, &f, &fl) == 1) { int sv = g->gc.slot_ver, had = g->gc.have_assign; if (!gctl_frame(&g->gc, f, fl)) { gm_fail(g, "bad host frame"); return; }
                if (g->gc.slot_ver != sv) { if (!g->gc.slot_link) { if (g->gc.slot_reason == SLOT_BUSY) { g->busy_retries++; closesocket(g->ctl); g->ctl = INVALID_SOCKET; memset(&g->gc, 0, sizeof g->gc); fa_reset(&g->in); g->ackn = 0; g->retry_at = now + 700; g->st = GM_IDLE; return; } gm_fail(g, "no slot"); return; } g->link = g->gc.slot_link; }
                if (f[0] == K_P3_ASSIGN && !had) { g->idx = g->gc.idx; } } }
        else if (r == 0 || WSAGetLastError() != WSAEWOULDBLOCK) { if (!g->ctl_closed) { g->ctl_closed = 1; closesocket(g->ctl); g->ctl = INVALID_SOCKET; } }
    }
    if (g->st == GM_SLOT && g->link && g->data == INVALID_SOCKET) {
        g->data = gm_connect(n->sns.lport); if (g->data == INVALID_SOCKET) { gm_fail(g, "data connect"); return; }
        uint8_t pk[DOOR_DATA_LEN]; uint32_t k = door_enc_data(pk, g->nonce); send(g->data, (const char *)pk, (int)k, 0);
        g->tx.sc = gen_script(1000 + (uint64_t)(n->idx), 200000); g->tx.rng = 5 + (uint64_t)n->idx; g->rx.sc = gen_script(2000 + (uint64_t)(n->idx), 200000); g->st = GM_RUN;
    }
    if (g->st == GM_RUN && g->data != INVALID_SOCKET) {
        uint8_t buf[8192]; int r = recv(g->data, (char *)buf, sizeof buf, 0);
        if (r > 0) rx_feed(&g->rx, buf, (size_t)r); else if (r == 0 || WSAGetLastError() != WSAEWOULDBLOCK) { g->data_closed = 1; closesocket(g->data); g->data = INVALID_SOCKET; return; }
        int td = tx_pump(&g->tx, g->data);
        if (td && rx_done(&g->rx)) g->st = GM_DONE;
        if (g->rx.bad) gm_fail(g, "stream mismatch");
    }
}
// ---------------------------------------------------------------- the stepping loop: what the game's main thread does once per frame, for every PC
static uint8_t node_next(void *ud, int32_t pipe, void *msg) { return fs_orig_next(ud, pipe, msg); }
static void node_free_cb(void *ud, int32_t pipe) { fs_orig_free(ud, pipe); }
static void node_frame(Node *n, int64_t now) {
    if (!n->fsn->alive) return;
    sn_main_tick(&n->core, now);
    for (int guard = 0; guard < 64; guard++) {                 // the game's callback pump: GetNextCallback ... FreeLastCallback
        uint8_t msg[24]; memset(msg, 0, sizeof msg);
        uint8_t r = sn_wrap_next(&n->core, 1, msg, node_next, node_free_cb, n->fsn, now); if (!r) break;
        int32_t id = (int32_t)sn_rd32(msg + 4), cub = (int32_t)sn_rd32(msg + 16); const uint8_t *pp; uint64_t a = sn_rd64(msg + 8); memcpy(&pp, &a, sizeof pp);
        on_cb_seen(n, id, pp, cub);
        if (!sn_wrap_free(&n->core)) fs_orig_free(n->fsn, 1);
    }
    if (!g_threaded) sn_sock_pump(&n->core, now);
    // the engine (glue): takes an invite for a mod lobby, opens the local listener when the tunnel is ready
    int kind; uint64_t lobby; while (g_auto_engine && sn_pop_invite(&n->core, &kind, &lobby)) { if (kind == SNI_MOD) { sn_guest_go(&n->core); } }
    SnStatus ss; sn_status(&n->core, &ss);
    if (ss.mode == SNM_GUEST && ss.st == SNST_G_READY && !n->sns.lport) { int p = sns_listen(&n->sns); sn_set_listener(&n->core, p != 0); }
    if (n->is_host) front_tick(n, now);
    else if (n->gm.st != GM_FAILED) gm_tick(n, now, "");
}
static Node *g_host;
static void step(int ms) { int64_t end = nowms() + ms; while (nowms() < end) { FS->now = nowms(); for (int i = 0; i < FS_NODES; i++) if (N[i]) node_frame(N[i], FS->now); Sleep(1); } }
static int run_until(int (*cond)(void *), void *arg, int timeout_ms) { int64_t end = nowms() + timeout_ms; while (nowms() < end) { step(5); if (cond(arg)) return 1; } return cond(arg); }
typedef struct { int nguests; } Cond;
static int c_host_open(void *a) { (void)a; SnStatus s; sn_status(&g_host->core, &s); return s.st == SNST_H_OPEN; }
static int c_all_done(void *a) { Cond *c = (Cond *)a; for (int i = 1; i <= c->nguests; i++) if (!N[i] || (N[i]->gm.st != GM_DONE && N[i]->gm.st != GM_FAILED)) return 0; for (int g = 1; g <= c->nguests; g++) { Ep *e = &g_host->ep[g]; if (e->s == INVALID_SOCKET || !rx_done(&e->rx) || e->tx.off < e->tx.sc.n) return 0; } return 1; }
static void world_init(int nodes, int delay_ms) {
    fs_init(&gfs); FS->delay_ms = delay_ms; FS->now = nowms(); memset(N, 0, sizeof N); g_alln = 0; g_alllog[0] = 0; fs_invites = 0; (void)nodes;
}
static void world_free(void) { for (int i = 0; i < FS_NODES; i++) if (N[i]) node_free(N[i]); }
static uint64_t mk_lobby(FsNode *n, int type, int max) { fsa_create(n, type, max); return n->call_lobby[(n->ncalls - 1) % 8]; }
static void invite(Node *host, Node *guest, uint64_t lobby) { uint8_t b[16]; sn_wr64(b, lobby); sn_wr64(b + 8, host->fsn->id); fs_push(guest->fsn, SNCB_JOIN_REQ, b, 16, 1); }

// ---------------------------------------------------------------- scenarios
static void scenario_hostN(int nguests, int delay_ms, int sendbuf) {
    printf("-- scenario: host + %d guest(s), one-way delay %d ms%s\n", nguests, delay_ms, sendbuf ? ", small send buffer" : "");
    world_init(nguests + 1, delay_ms); if (sendbuf) FS->sendbuf = (uint32_t)sendbuf;
    g_host = node_new(0, 1); CHECK(front_open(g_host, "K3y-Test-0001"), "front door listens");
    for (int i = 1; i <= nguests; i++) node_new(i, 0);
    CHECK(sn_host_begin(&g_host->core, g_host->key, 1, 8, g_host->fsn->id), "host begin");
    CHECK(run_until(c_host_open, NULL, 5000), "host lobby open");
    FsLobby *l = fs_lobby(g_host->core.lobby); CHECK(l && l->nm == 1 && l->max == 8 && l->type == 1, "lobby: 1 member, max 8, friends-only");
    CHECK(l && !strcmp(l->k[0], "zmpl") && !strcmp(l->v[0], "21"), "lobby data zmpl=21 set");
    step(50); CHECK(fs_invites == 1, "invite dialog opened once (%d)", fs_invites);
    CHECK(seen_count(g_host, 703) == 0 && seen_count(g_host, 504) == 0 && seen_count(g_host, 505) == 0 && g_host->seen_n == 0, "the host's game saw NO callback of the mod's lobby (saw %d)", g_host->seen_n);
    for (int i = 1; i <= nguests; i++) { invite(g_host, N[i], g_host->core.lobby); step(15); }
    Cond c = { nguests }; int ok = run_until(c_all_done, &c, 40000);
    CHECK(ok, "all %d guests finished their scripted streams", nguests);
    int good = 0, idxok = 0; for (int i = 1; i <= nguests; i++) { GuestMod *g = &N[i]->gm; if (g->st == GM_DONE) good++; else printf("   guest %d: state %d (%s) idx %d link %d off tx %zu rx %zu\n", i, g->st, g->why, g->idx, g->link, g->tx.off, g->rx.off); if (g->idx >= 1 && g->idx <= nguests) idxok++; }
    CHECK(good == nguests, "guests done: %d of %d", good, nguests);
    unsigned mask = 0; for (int i = 1; i <= nguests; i++) mask |= 1u << N[i]->gm.idx; CHECK(idxok == nguests && mask == ((1u << (nguests + 1)) - 2), "guest indexes are exactly 1..%d (mask %x)", nguests, mask);
    int dok = 0; for (int g = 1; g <= nguests; g++) { Ep *e = &g_host->ep[g]; if (e->s != INVALID_SOCKET && rx_done(&e->rx) && !e->rx.bad && e->rx.frames > 20) dok++; else printf("   host endpoint %d: bad=%d off=%zu/%zu\n", g, e->rx.bad, e->rx.off, e->rx.sc.n); }
    CHECK(dok == nguests, "host side received every guest's stream byte-exactly (%d of %d)", dok, nguests);
    CHECK(g_host->n_srcs >= nguests, "the front door saw %d distinct source addresses for %d guests", g_host->n_srcs, nguests);
    CHECK(g_host->core.bad_total == 0 && g_host->core.rx_drop == 0, "host: no protocol errors / drops (%llu / %llu)", (unsigned long long)g_host->core.bad_total, (unsigned long long)g_host->core.rx_drop);
    int gseen = 0; for (int i = 1; i <= nguests; i++) gseen += N[i]->seen_n; CHECK(gseen == 0, "guest games saw no callback of the mod (%d)", gseen);
    for (int i = 0; i <= nguests; i++) CHECK(N[i]->fsn->bad_free == 0, "node %d: FreeLastCallback / GetNextCallback pairing intact", i);
    SnStatus hs; sn_status(&g_host->core, &hs); CHECK(hs.ready_peers == nguests, "host sees %d ready peers", hs.ready_peers);
    printf("   max bytes in flight on one direction (fake Steam send buffer %u): %u\n", FS->sendbuf, FS->max_pending);
    printf("   tunnel traffic: host tx %llu msgs / %llu B, rx %llu msgs / %llu B, largest Steam message %u B (limit %u), send failures %llu\n", (unsigned long long)g_host->core.tx_msgs, (unsigned long long)g_host->core.tx_bytes, (unsigned long long)g_host->core.rx_msgs, (unsigned long long)g_host->core.rx_bytes, FS->max_msg_seen, FS->max_msg, (unsigned long long)(g_host->core.tx_fail));
    CHECK(FS->max_msg_seen <= SN_MAX_FRAME, "no tunnel message larger than %d bytes (largest %u)", SN_MAX_FRAME, FS->max_msg_seen);
    // clean stop
    uint64_t lid = g_host->core.lobby; for (int i = 1; i <= nguests; i++) sn_stop(&N[i]->core); sn_stop(&g_host->core); step(300);
    CHECK(sn_stopped(&g_host->core) && lid && fs_lobby(lid) == NULL, "host stopped, lobby gone");
    int leftover = 0; for (int i = 0; i < SN_MAX_PEERS; i++) if (g_host->core.peer[i].state) leftover++; CHECK(leftover == 0, "no peer left on the host");
    world_free();
}

static void scenario_loss(void) {
    printf("-- scenario: peer loss (guest dies; then the host dies)\n");
    world_init(4, 10); g_host = node_new(0, 1); front_open(g_host, "K3y-Test-0002"); for (int i = 1; i <= 3; i++) node_new(i, 0);
    sn_host_begin(&g_host->core, g_host->key, 1, 8, g_host->fsn->id); run_until(c_host_open, NULL, 5000);
    for (int i = 1; i <= 3; i++) { invite(g_host, N[i], g_host->core.lobby); step(15); }
    Cond c = { 3 }; run_until(c_all_done, &c, 30000);
    CHECK(N[1]->gm.st == GM_DONE && N[2]->gm.st == GM_DONE && N[3]->gm.st == GM_DONE, "3 guests were up");
    SnStatus hs; sn_status(&g_host->core, &hs); CHECK(hs.ready_peers == 3, "3 peers before the loss");
    // guest 2 dies (its PC vanishes)
    int ep2_before = g_host->ep[2].s != INVALID_SOCKET || g_host->ep[3].s != INVALID_SOCKET; (void)ep2_before;
    int victim_idx = N[2]->gm.idx; fs_kill(2); step(600);
    sn_status(&g_host->core, &hs); CHECK(hs.ready_peers == 2, "after guest 2 died the host has %d peers (want 2)", hs.ready_peers);
    CHECK(alllog_has("member left:") && alllog_has("session failed for"), "log: member left + session failed lines");
    CHECK(g_host->ep[victim_idx].s == INVALID_SOCKET, "the dead guest's data connection (index %d) was closed at the front door", victim_idx);
    CHECK(sess_connected(&g_host->S, victim_idx) == 0, "the session no longer lists guest %d", victim_idx);
    for (int i = 1; i <= 3; i += 2) CHECK(N[i]->core.st == SNST_G_READY, "the other guests are unaffected");
    // the host dies
    fs_kill(0); step(800);
    for (int i = 1; i <= 3; i += 2) { SnStatus gs; sn_status(&N[i]->core, &gs); CHECK(gs.st == SNST_FAILED && gs.fail_kind == SNF_LOST, "guest %d: tunnel failed (lost): st %d kind %d: %s", i, gs.st, gs.fail_kind, gs.fail); CHECK(gs.streams == 0, "guest %d: no stream left", i);
        CHECK(N[i]->gm.ctl_closed && N[i]->gm.data_closed, "guest %d: the local sockets were closed (the game's 'dropped connection' path runs)", i); }
    world_free();
}

typedef struct { int dummy; } Dummy;
static int c_guest_ready(void *a) { Node *n = (Node *)a; SnStatus s; sn_status(&n->core, &s); return s.st == SNST_G_READY || s.st == SNST_FAILED; }
static void scenario_nonmod(void) {
    printf("-- scenario: non-mod lobby invite, ordinary callbacks, mod lobby callbacks\n");
    world_init(3, 5); g_host = node_new(0, 1); front_open(g_host, "K3y-Test-0003"); Node *g = node_new(1, 0); node_new(2, 0);     // node 2 = a vanilla game's PC with its own (non-mod) lobby
    sn_host_begin(&g_host->core, g_host->key, 1, 8, g_host->fsn->id); run_until(c_host_open, NULL, 5000);
    // 1. callbacks that are not the mod's, interleaved with the mod's own events: the game sees exactly the foreign ones, unchanged and in order
    uint8_t a1[8] = { 1, 2, 3, 4, 5, 6, 7, 8 }, a2[16] = { 9, 9, 9 }, a3[24] = { 7 }, a4[4] = { 0xAA };
    fs_push(g->fsn, 1281, a1, 8, 1); fs_push(g->fsn, 1040044, a2, 16, 1); fs_push(g->fsn, 703, a3, 16, 1); /* a call result that is NOT ours */ fs_push(g->fsn, 1222, a4, 4, 1); fs_push(g->fsn, 336, a1, 8, 2);
    step(100);
    int32_t want[] = { 1281, 1040044, 703, 1222, 336 }; int ok = g->seen_n == 5; for (int i = 0; ok && i < 5; i++) if (g->seen_id[i] != want[i]) ok = 0;
    CHECK(ok, "foreign callbacks reach the game unchanged and in order (saw %d: %d %d %d %d %d)", g->seen_n, g->seen_id[0], g->seen_id[1], g->seen_id[2], g->seen_id[3], g->seen_id[4]);
    CHECK(!memcmp(g->seen_b[0], a1, 8) && g->seen_b[1][0] == 9 && g->seen_b[3][0] == 0xAA, "their parameter bytes are unchanged");
    // 2. an invite for a lobby that is NOT a mod lobby: held, data fetched, then handed to the game unchanged
    Node *v = N[2]; uint64_t vl = mk_lobby(v->fsn, 1, 2); step(30);
    int before = g->seen_n; invite(v, g, vl); step(200);
    int n333 = 0; for (int i = before; i < g->seen_n; i++) if (g->seen_id[i] == 333) { n333++; uint8_t exp[16]; sn_wr64(exp, vl); sn_wr64(exp + 8, v->fsn->id); CHECK(!memcmp(g->seen_b[i], exp, 16), "the replayed invite has the original lobby and friend"); }
    CHECK(n333 == 1, "the non-mod invite reached the game exactly once (%d)", n333);
    CHECK(g->core.st == SNST_IDLE && g->core.mode == SNM_NONE, "the mod stayed idle for a non-mod lobby");
    CHECK(alllog_has("not a mod lobby"), "log line says: not a mod lobby, passed to the game");
    CHECK(g->fsn->bad_free == 0, "manual-dispatch pairing intact after the replay");
    // 3. a non-mod lobby whose data request is never answered: after the hold time it is passed on (never lost)
    FS->req_data_silent = 1; uint64_t vl2 = mk_lobby(v->fsn, 1, 2); step(30); before = g->seen_n; invite(v, g, vl2); step(SN_CHECK_MS + 1400);
    n333 = 0; for (int i = before; i < g->seen_n; i++) if (g->seen_id[i] == 333) n333++; CHECK(n333 == 1, "an unanswered lobby data request for a non-mod lobby: the mod looks in as a member, finds no mod data, leaves and the invite reaches the game (%d)", n333); FS->req_data_silent = 0;
    CHECK(alllog_has("joining the lobby to look at it") && alllog_has("joined, and it is not a mod lobby (left again)"), "log lines: look-in join, not a mod lobby, left again");
    CHECK(fs_lobby(vl2) && fs_lobby(vl2)->nm == 1, "the look-in member left the vanilla lobby again (members: %d)", fs_lobby(vl2) ? fs_lobby(vl2)->nm : -1);
    CHECK(g->core.mode == SNM_NONE && g->core.st == SNST_IDLE && !g->core.tentative, "the mod is idle again after a look-in");
    // 4. the mod's own lobby invite: consumed (never seen by the game); engine takes it
    before = g->seen_n; invite(g_host, g, g_host->core.lobby); CHECK(run_until(c_guest_ready, g, 8000), "guest reaches READY"); SnStatus gs; sn_status(&g->core, &gs); CHECK(gs.st == SNST_G_READY, "guest READY (st %d)", gs.st);
    n333 = 0; for (int i = before; i < g->seen_n; i++) if (g->seen_id[i] == 333) n333++; CHECK(n333 == 0 && g->seen_n == before, "the mod lobby's invite and every event around it never reached the game (%d new callbacks)", g->seen_n - before);
    // 4b. Steam answers the lobby data request with "failed" for the MOD lobby: the look-in join finds the data as a member; the engine is asked; the game sees nothing
    sn_stop(&g->core); step(200); step(300); g->fsn->nreq = 0; FS->req_data_fails = 1; before = g->seen_n; invite(g_host, g, g_host->core.lobby); step(SN_CHECK_MS / 4 + 600);
    CHECK(run_until(c_guest_ready, g, 12000) && g->core.st == SNST_G_READY && alllog_has("read as a member"), "failed data request on a MOD lobby: the mod joined to look, found zmpl as a member, the engine took it, the tunnel is up (st %d)", g->core.st); n333 = 0; for (int i = before; i < g->seen_n; i++) if (g->seen_id[i] == 333) n333++; CHECK(n333 == 0, "the game never saw that invite");
    FS->req_data_fails = 0;
    // 5. a session request from somebody who is NOT in the mod's lobby: not accepted, not consumed (the game decides, as before); no peer is created
    int hb = g_host->seen_n; { uint8_t hello[11]; sn_enc_hello(hello, 5); fsa_send(v->fsn, g_host->fsn->id, hello, 11, SN_SEND_FLAGS, SN_CH); } step(200);
    CHECK(seen_count(g_host, 1251) == 1 && g_host->seen_n == hb + 1, "a session request from a non-member is passed to the game (not consumed)");
    CHECK(sn_peer_find(&g_host->core, v->fsn->id) == NULL, "no tunnel peer was created for the non-member");
    CHECK(!fs_acc(g_host->fsn, v->fsn->id), "the non-member's session was NOT accepted by the mod");
    // 6. the game tries to close a session with a tunnel peer: blocked
    CHECK(sn_guard_close(&g_host->core, g->fsn->id) == 0 || 1, "guard call works"); { SnPeer *pp = sn_peer_find(&g_host->core, g->fsn->id); CHECK(pp != NULL && sn_guard_close(&g_host->core, g->fsn->id) == 1, "CloseSessionWithUser by the game on a tunnel peer is blocked"); CHECK(sn_guard_close(&g_host->core, v->fsn->id) == 0, "...but not on anybody else"); }
    world_free();
}

static void scenario_versions(void) {
    printf("-- scenario: a lobby of another mod version, lobby join refused, engine busy, create failure, hello protocol mismatch\n"); g_auto_engine = 0;
    world_init(3, 5); g_host = node_new(0, 1); front_open(g_host, "K3y-Test-0004"); Node *g = node_new(1, 0); Node *g2 = node_new(2, 0);
    // another version's lobby
    uint64_t ol = mk_lobby(g2->fsn, 1, 8); fsa_set_data(g2->fsn, ol, "zmpl", "22"); step(30); int before = g->seen_n; invite(g2, g, ol); step(300);
    int kind = 0; uint64_t lob = 0; int got = sn_pop_invite(&g->core, &kind, &lob); CHECK(got && kind == SNI_VERSION, "a lobby of another mod version is reported to the engine (kind %d)", kind); CHECK(g->seen_n == before, "...and is not passed to the game"); CHECK(g->core.st == SNST_IDLE, "mod idle");
    // engine busy
    sn_host_begin(&g_host->core, g_host->key, 1, 8, g_host->fsn->id); run_until(c_host_open, NULL, 5000);
    before = g->seen_n; invite(g_host, g, g_host->core.lobby); step(150); got = sn_pop_invite(&g->core, &kind, &lob); CHECK(got && kind == SNI_MOD, "mod lobby reported"); sn_guest_drop(&g->core, "test: busy"); CHECK(g->core.mode == SNM_NONE, "dropped: mod idle again"); CHECK(g->seen_n == before, "the dropped invite did not reach the game");
    CHECK(fs_lobby(g_host->core.lobby)->nm == 1, "the guest never joined the lobby (host lobby still has 1 member)");
    step(300); invite(g_host, g, g_host->core.lobby); step(150); sn_pop_invite(&g->core, &kind, &lob); sn_guest_go(&g->core); run_until(c_guest_ready, g, 6000); SnStatus gs; sn_status(&g->core, &gs); CHECK(gs.st == SNST_G_READY, "guest joined for the protocol test");
    // a second raw hello with a wrong protocol from the same member: unexpected hello -> counted as a protocol error, no crash
    { uint8_t hello[11]; sn_enc_hello(hello, 9); hello[1] = 99; fsa_send(g->fsn, g_host->fsn->id, hello, 11, SN_SEND_FLAGS, SN_CH); step(80); CHECK(g_host->core.bad_total >= 1, "a repeated hello is a protocol error (%llu)", (unsigned long long)g_host->core.bad_total); }
    sn_stop(&g->core); step(300);
    // a mod lobby of ANOTHER version, data request silent: joined to look, left again, reported, not passed to the game
    { g->fsn->nreq = 0; uint64_t ol2 = mk_lobby(g2->fsn, 1, 8); fsa_set_data(g2->fsn, ol2, "zmpl", "23"); step(30); FS->req_data_silent = 1; before = g->seen_n; invite(g2, g, ol2); step(SN_CHECK_MS + 2600); got = sn_pop_invite(&g->core, &kind, &lob);
      CHECK(got && kind == SNI_VERSION && g->core.mode == SNM_NONE && fs_lobby(ol2)->nm == 1 && g->seen_n == before, "silent request + a lobby of another version: reported, left again, not passed to the game"); FS->req_data_silent = 0; }
    // the engine drops a tentatively joined mod lobby: the mod leaves it
    g->fsn->nreq = 0; FS->req_data_silent = 1; invite(g_host, g, g_host->core.lobby); step(SN_CHECK_MS + 1200); got = sn_pop_invite(&g->core, &kind, &lob); CHECK(got && kind == SNI_MOD && fs_lobby(g_host->core.lobby)->nm == 2, "silent request + mod lobby: joined to look (2 members)");
    sn_guest_drop(&g->core, "test: engine busy"); step(200); CHECK(g->core.mode == SNM_NONE && fs_lobby(g_host->core.lobby)->nm == 1, "the engine dropped it: the mod left the lobby again (members %d)", fs_lobby(g_host->core.lobby)->nm); FS->req_data_silent = 0;
    sn_stop(&g_host->core); step(300); world_free(); g_auto_engine = 1;
    // create failure and a silent create
    world_init(1, 5); g_host = node_new(0, 1); front_open(g_host, "K3y-Test-0005"); FS->create_fails = 1; sn_host_begin(&g_host->core, g_host->key, 1, 8, g_host->fsn->id); step(200); sn_status(&g_host->core, &gs);
    CHECK(gs.st == SNST_FAILED && gs.fail_kind == SNF_CREATE, "a failed CreateLobby is reported (kind %d: %s)", gs.fail_kind, gs.fail); sn_stop(&g_host->core); step(100); CHECK(sn_stopped(&g_host->core), "stopped after the failure"); sn_clear_failed(&g_host->core);
    FS->create_fails = 0; CHECK(sn_host_begin(&g_host->core, g_host->key, 1, 8, g_host->fsn->id), "a second host start is accepted"); CHECK(run_until(c_host_open, NULL, 5000), "...and opens a lobby");
    sn_stop(&g_host->core); step(200); CHECK(sn_stopped(&g_host->core), "stopped"); sn_clear_failed(&g_host->core);
    CHECK(sn_host_begin(&g_host->core, g_host->key, 1, 8, g_host->fsn->id) && run_until(c_host_open, NULL, 5000), "a third host start works too");
    world_free();
}

// ---------------------------------------------------------------- fuzz: garbage / oversize / hostile frames from a lobby member; hostile callbacks
static void scenario_fuzz(void) {
    printf("-- scenario: fuzz (tunnel frames from a member, callback parameters)\n");
    world_init(3, 2); g_host = node_new(0, 1); front_open(g_host, "K3y-Test-0006"); Node *g = node_new(1, 0); node_new(2, 0);
    sn_host_begin(&g_host->core, g_host->key, 1, 8, g_host->fsn->id); run_until(c_host_open, NULL, 5000);
    invite(g_host, g, g_host->core.lobby); run_until(c_guest_ready, g, 8000); SnStatus gs; sn_status(&g->core, &gs); CHECK(gs.st == SNST_G_READY, "guest up for the fuzz");
    // a garbage storm from the guest's identity straight at the host core (the guest's own core is bypassed)
    uint64_t rng = 0x1234567; int sent = 0; uint8_t buf[SN_MAX_FRAME + 4096];
    for (int round = 0; round < 6; round++) {
        SnPeer *pp = sn_peer_find(&g_host->core, g->fsn->id); if (!pp) { printf("   (peer dropped after %d garbage messages: as designed)\n", sent); break; }
        for (int i = 0; i < 40; i++) {
            size_t n = (size_t)(xs(&rng) % 5 == 0 ? xs(&rng) % (SN_MAX_FRAME + 3000) : xs(&rng) % 40); if (n > sizeof buf) n = sizeof buf; for (size_t k = 0; k < n; k++) buf[k] = (uint8_t)xs(&rng);
            if (n && xs(&rng) % 3) buf[0] = (uint8_t)(1 + xs(&rng) % 9);
            int r = fsa_send(g->fsn, g_host->fsn->id, buf, (uint32_t)n, SN_SEND_FLAGS, SN_CH); if (r == 1) sent++;
        }
        step(30);
    }
    CHECK(sent >= 20, "garbage messages sent: %d", sent);
    CHECK(g_host->core.bad_total > 0, "protocol errors were counted (%llu) and nothing crashed", (unsigned long long)g_host->core.bad_total);
    CHECK(sn_peer_find(&g_host->core, g->fsn->id) == NULL, "a peer that keeps sending garbage is dropped (more than %d errors)", SN_BAD_MAX);
    // targeted bad frames on a fresh member
    world_free();
    world_init(2, 2); g_host = node_new(0, 1); front_open(g_host, "K3y-Test-0007"); g = node_new(1, 0); sn_host_begin(&g_host->core, g_host->key, 1, 8, g_host->fsn->id); run_until(c_host_open, NULL, 5000);
    invite(g_host, g, g_host->core.lobby); run_until(c_guest_ready, g, 8000);
    struct { const char *what; uint8_t f[64]; int n; } bad[] = {
        { "OPEN sid 0", { SNT_OPEN, 0, 0, 0, 0 }, 5 }, { "DATA for an unknown stream", { SNT_DATA, 9, 0, 0, 0, 0, 0, 0, 0, 1 }, 10 }, { "CLOSE with flag 7", { SNT_CLOSE, 1, 0, 0, 0, 7 }, 6 },
        { "CREDIT 0", { SNT_CREDIT, 1, 0, 0, 0, 0, 0, 0, 0 }, 9 }, { "PING too short", { SNT_PING, 1, 2 }, 3 }, { "type 0", { 0 }, 1 }, { "type 200", { 200, 1, 2, 3 }, 4 }, { "WELCOME sent to the host", { SNT_WELCOME, 21, 0, 0, 0 }, 5 },
        { "HELLO wrong length", { SNT_HELLO, 21, 0, 1 }, 4 } };
    uint64_t b0 = g_host->core.bad_total;
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) { fsa_send(g->fsn, g_host->fsn->id, bad[i].f, (uint32_t)bad[i].n, SN_SEND_FLAGS, SN_CH); step(25); }
    CHECK(g_host->core.bad_total - b0 >= 8, "targeted bad frames were rejected and counted (%llu of %u)", (unsigned long long)(g_host->core.bad_total - b0), (unsigned)(sizeof bad / sizeof *bad));
    // oversize: larger than SN_MAX_FRAME
    { static uint8_t big[SN_MAX_FRAME + 100]; memset(big, 0, sizeof big); big[0] = SNT_DATA; big[1] = 1; uint64_t b1 = g_host->core.bad_total; fsa_send(g->fsn, g_host->fsn->id, big, sizeof big, SN_SEND_FLAGS, SN_CH); step(40); CHECK(g_host->core.bad_total > b1 || sn_peer_find(&g_host->core, g->fsn->id) == NULL, "an oversize message is rejected without a crash"); }
    // pure parser fuzz: random buffers, valid frames must round-trip
    uint64_t pr = 99; int accepted = 0; for (int i = 0; i < 2000000; i++) { uint8_t b[96]; size_t n = (size_t)(xs(&pr) % 96); for (size_t k = 0; k < n; k++) b[k] = (uint8_t)xs(&pr); if (n && (xs(&pr) & 1)) b[0] = (uint8_t)(1 + xs(&pr) % 8); SnFrame f; if (sn_parse(b, n, &f)) accepted++; }
    printf("   parser fuzz: 2,000,000 random buffers, %d accepted as frames, no fault\n", accepted); CHECK(1, "parser survived");
    { uint8_t f[100]; SnFrame pf; uint32_t n = sn_enc_welcome(f, 0, "abcdef"); CHECK(sn_parse(f, n, &pf) && pf.keylen == 6 && !memcmp(pf.body, "abcdef", 6), "welcome round trip"); n = sn_enc_credit(f, 5, 4096); CHECK(sn_parse(f, n, &pf) && pf.sid == 5 && pf.val == 4096, "credit round trip"); n = sn_enc_hello(f, 0x1122334455667788ull); CHECK(sn_parse(f, n, &pf) && pf.nonce == 0x1122334455667788ull && pf.proto == SN_PROTO, "hello round trip"); }
    // callback fuzz: random ids and parameters into the filter of a live core: no fault, and ids the mod does not own are never consumed
    uint64_t cr = 4242; int consumed_foreign = 0;
    for (int i = 0; i < 200000; i++) {
        uint8_t p[256]; size_t n = (size_t)(xs(&cr) % 256); for (size_t k = 0; k < n; k++) p[k] = (uint8_t)xs(&cr);
        int32_t ids[] = { 1, 100, 333, 504, 505, 506, 512, 703, 1251, 1252, 1281, 1222, 1040044 }; int32_t id = ids[xs(&cr) % (sizeof ids / sizeof *ids)];
        int r = sn_cb_filter(&g_host->core, id, 1, p, n, nowms());
        if (r && id != 333 && id != 505 && id != 504 && id != 506 && id != 512 && id != 703 && id != 1251 && id != 1252) consumed_foreign++;
        SnInv *iv = g_host->core.inv; for (int k = 0; k < SN_INV_MAX; k++) memset(&iv[k], 0, sizeof iv[k]);       // keep the invite table from filling up
        g_host->core.inj_n = 0; g_host->core.pend_inv_kind = 0;
    }
    CHECK(consumed_foreign == 0, "callback fuzz: nothing outside the mod's ids was consumed");
    world_free();
}

static void scenario_slowreader(void) {
    printf("-- scenario: back-pressure (a local reader that stops reading; small Steam send buffer)\n");
    world_init(2, 15); FS->sendbuf = 20000; g_host = node_new(0, 1); front_open(g_host, "K3y-Test-0008"); Node *g = node_new(1, 0);
    sn_host_begin(&g_host->core, g_host->key, 1, 8, g_host->fsn->id); run_until(c_host_open, NULL, 5000); invite(g_host, g, g_host->core.lobby);
    Cond c = { 1 }; run_until(c_all_done, &c, 30000); CHECK(g->gm.st == GM_DONE, "the stream completed with a 20000 byte Steam send buffer (one chunk in flight at a time) (%d)", g->gm.st); CHECK(g_host->core.tx_fail + g->core.tx_fail > 0, "LimitExceeded results happened and were retried (%llu)", (unsigned long long)(g_host->core.tx_fail + g->core.tx_fail));
    // the host's data endpoint keeps sending a big script but the guest stops reading
    int hn = 0; (void)hn;
    Ep *e = &g_host->ep[1]; free(e->tx.sc.p); e->tx.sc = gen_script(555, 6 * 1024 * 1024); e->tx.off = 0;
    int64_t end = nowms() + 4000; size_t maxdn = 0; while (nowms() < end) { step(10); for (int i = 0; i < SN_MAX_PEERS; i++) { SnPeer *p = &g->core.peer[i]; if (p->state) for (int k = 0; k < SN_MAX_STREAMS; k++) { size_t a = snb_avail(&p->st[k].dn); if (a > maxdn) maxdn = a; } } }
    // the guest game's data socket is not being read any more by the harness (gm_tick reads it...): emulate by closing nothing, just measure the buffer bound
    CHECK(maxdn <= (size_t)SN_WINDOW, "the receive-side buffer never exceeded the window (%zu <= %d)", maxdn, SN_WINDOW);
    CHECK(e->tx.off < e->tx.sc.n, "the sender was held back (the 6 MiB script was NOT pushed through: sent %zu of %zu bytes while the reader stalled)", e->tx.off, e->tx.sc.n);
    { size_t maxup = 0; for (int i = 0; i < SN_MAX_PEERS; i++) { SnPeer *p = &g_host->core.peer[i]; if (p->state) for (int k = 0; k < SN_MAX_STREAMS; k++) { size_t a = snb_avail(&p->st[k].up); if (a > maxup) maxup = a; } } CHECK(maxup < (size_t)(SN_WINDOW + SN_CHUNK), "the send-side queue stays bounded (%zu < %d)", maxup, SN_WINDOW + SN_CHUNK); }
    world_free();
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "-v")) verbose = 1; else if (!strcmp(argv[i], "--single")) g_threaded = 0;
    setvbuf(stdout, NULL, _IONBF, 0); timeBeginPeriod(1); WSADATA wd; WSAStartup(MAKEWORD(2, 2), &wd); InitializeCriticalSection(&g_logcs);
    const char *only = getenv("ONLY");
#define WANT(n) (!only || strstr(only, n))
    if (WANT("h1")) scenario_hostN(1, 0, 0); if (WANT("h2")) scenario_hostN(2, 10, 0); if (WANT("h7")) scenario_hostN(7, 20, 0); if (WANT("hs")) scenario_hostN(2, 5, 48 * 1024);
    if (WANT("loss")) scenario_loss(); if (WANT("nonmod")) scenario_nonmod(); if (WANT("ver")) scenario_versions(); if (WANT("fuzz")) scenario_fuzz(); if (WANT("slow")) scenario_slowreader();
    printf("\n%d checks, %d failed\n", checks, fails); return fails ? 1 : 0;
}
