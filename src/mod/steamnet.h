// steamnet.h (stage 24, mod 21.0) - pure core of the STEAM mode: a tunnel that carries the mod's ordinary TCP connections (control + data of every guest) over
// ISteamNetworkingMessages, plus the lobby state machine around it and the filter that keeps the mod's Steam traffic away from the game.
// NO Windows API, no Steam header, no game memory in this file: everything it needs comes through two small tables (SnSteam = the Steam calls, SnSock = local TCP sockets), so
// the very same code runs in the DLL (steamnet_win.h) and in the offline harness against a fake Steam (test\steamnet-harness.c).
//
// THREADS. Every Steam call is made on the game's MAIN thread only: sn_main_tick() (once per frame, from the existing main-thread hook) and the manual-dispatch wrappers
// (sn_wrap_next / sn_wrap_free, which run inside the game's own callback pump). Sockets are served by ONE worker thread (sn_sock_pump). The two share the state under c->lock (one lock;
// nothing in this file calls out while holding it except the two tables below, and neither table ever calls back into this file).
//
// WIRE (tunnel; one tunnel frame = one Steam message, channel SN_CH, flags 9 = reliable + no-nagle; all integers little endian). The game itself only polls channel 0.
//   HELLO   1 | proto u16 | nonce u64                         guest -> host, first message (exactly 11 bytes)
//   WELCOME 2 | proto u16 | status u8 | keylen u8 | key       host -> guest (status 0 ok, 1 protocol differs, 2 full, 3 refused); key = the per-session key of the front door (never logged)
//   OPEN    3 | sid u32                                       guest -> host: a new local connection (the host connects to its own front door)
//   DATA    4 | sid u32 | seq u32 | bytes (1..SN_CHUNK)        either way; seq counts per stream and direction from 0 and must be exactly the next one
//   CLOSE   5 | sid u32 | flag u8                             flag 0 = FIN (no more data from me), 1 = RESET (drop the stream now)
//   CREDIT  6 | sid u32 | bytes u32                           receiver -> sender: the local socket took this many bytes (flow control, window SN_WINDOW per stream and direction)
//   PING 7 / PONG 8 | token u32                               liveness + round trip
// Anything else, any wrong length, wrong direction, wrong sequence, window overrun or unknown stream is a protocol error: the frame is dropped and counted; a peer that sends more than
// SN_BAD_MAX of them is dropped. Nothing here allocates more than the window per stream, SN_MAX_STREAMS streams per peer.
#ifndef STEAMNET_H
#define STEAMNET_H
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

#define SN_PROTO 21                     // tunnel protocol = the mod's major version; also the value of the lobby data key "zmpl"
#define SN_LOBBY_KEY "zmpl"
#define SN_CH 21                        // Steam messages channel (the game polls channel 0 only)
#define SN_SEND_FLAGS 9                 // k_nSteamNetworkingSend_Reliable (8) | NoNagle (1); NOT AutoRestartBrokenSession: a broken session must end the tunnel (ordering would be lost)
#define SN_MAX_PEERS 8
#define SN_MAX_STREAMS 16
#define SN_CHUNK 16384                  // payload of one DATA frame (Steam's own limit per message is far above)
#define SN_WINDOW 262144                // flow-control window per stream and direction
#define SN_CREDIT_STEP 16384
#define SN_MAX_FRAME (SN_CHUNK + 16)    // larger Steam messages are rejected unread
#define SN_CTLQ 64
#define SN_KEY_MAX 64
#define SN_BAD_MAX 16
#define SN_PING_MS 4000
#define SN_IDLE_MS 25000                // no message at all from a peer for this long: the peer is lost
#define SN_SENDFAIL_MS 8000             // sends keep failing for this long: the peer is lost
#define SN_CREATE_MS 12000
#define SN_CHECK_MS 2500                // how long an invite is held while the lobby's data is fetched
#define SN_JOIN_MS 15000
#define SN_HELLO_MS 10000
#define SN_TICK_MSGS 64                 // messages received per tick
#define SN_TICK_SEND_BYTES (1 << 20)
#define SN_INV_MAX 4
#define SN_INJ_MAX 8
#define SN_TOK_MAX 64
#define SN_STATS_MS 10000
#define SN_PREQ_MS 8000

enum { SNT_HELLO = 1, SNT_WELCOME = 2, SNT_OPEN = 3, SNT_DATA = 4, SNT_CLOSE = 5, SNT_CREDIT = 6, SNT_PING = 7, SNT_PONG = 8 };
enum { SNW_OK = 0, SNW_VERSION = 1, SNW_FULL = 2, SNW_REFUSED = 3 };
enum { SNCB_JOIN_REQ = 333, SNCB_LOBBY_ENTER = 504, SNCB_LOBBY_DATA = 505, SNCB_LOBBY_CHAT = 506, SNCB_LOBBY_KICKED = 512, SNCB_LOBBY_CREATED = 513, SNCB_CALL_DONE = 703, SNCB_SESS_REQ = 1251, SNCB_SESS_FAIL = 1252 };

static uint32_t sn_rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t sn_rd64(const uint8_t *p) { return (uint64_t)sn_rd32(p) | (uint64_t)sn_rd32(p + 4) << 32; }
static void sn_wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void sn_wr64(uint8_t *p, uint64_t v) { sn_wr32(p, (uint32_t)v); sn_wr32(p + 4, (uint32_t)(v >> 32)); }

// ---------------------------------------------------------------- frames (pure, fuzzed)
typedef struct { int type; uint32_t sid, seq, val; uint16_t proto; uint8_t status, flag, keylen; const uint8_t *body; uint32_t blen; uint64_t nonce; } SnFrame;
static uint32_t sn_enc_hello(uint8_t *f, uint64_t nonce) { f[0] = SNT_HELLO; f[1] = SN_PROTO & 255; f[2] = SN_PROTO >> 8; sn_wr64(f + 3, nonce); return 11; }
static uint32_t sn_enc_welcome(uint8_t *f, int status, const char *key) {
    size_t kl = key && status == SNW_OK ? strlen(key) : 0; if (kl > SN_KEY_MAX) kl = SN_KEY_MAX;
    f[0] = SNT_WELCOME; f[1] = SN_PROTO & 255; f[2] = SN_PROTO >> 8; f[3] = (uint8_t)status; f[4] = (uint8_t)kl; if (kl) memcpy(f + 5, key, kl); return (uint32_t)(5 + kl);
}
static uint32_t sn_enc_open(uint8_t *f, uint32_t sid) { f[0] = SNT_OPEN; sn_wr32(f + 1, sid); return 5; }
static uint32_t sn_enc_close(uint8_t *f, uint32_t sid, int reset) { f[0] = SNT_CLOSE; sn_wr32(f + 1, sid); f[5] = reset ? 1 : 0; return 6; }
static uint32_t sn_enc_credit(uint8_t *f, uint32_t sid, uint32_t bytes) { f[0] = SNT_CREDIT; sn_wr32(f + 1, sid); sn_wr32(f + 5, bytes); return 9; }
static uint32_t sn_enc_ping(uint8_t *f, int pong, uint32_t tok) { f[0] = pong ? SNT_PONG : SNT_PING; sn_wr32(f + 1, tok); return 5; }
static uint32_t sn_enc_data_hdr(uint8_t *f, uint32_t sid, uint32_t seq) { f[0] = SNT_DATA; sn_wr32(f + 1, sid); sn_wr32(f + 5, seq); return 9; }
// 1 = a well-formed frame; 0 = malformed. Never reads outside [d, d + n). DATA's payload is returned in body / blen.
static int sn_parse(const uint8_t *d, size_t n, SnFrame *f) {
    memset(f, 0, sizeof *f); if (!d || n < 1 || n > SN_MAX_FRAME) return 0;
    f->type = d[0];
    switch (d[0]) {
    case SNT_HELLO: if (n != 11) return 0; f->proto = (uint16_t)(d[1] | d[2] << 8); f->nonce = sn_rd64(d + 3); return 1;
    case SNT_WELCOME: if (n < 5) return 0; f->proto = (uint16_t)(d[1] | d[2] << 8); f->status = d[3]; f->keylen = d[4]; if (f->keylen > SN_KEY_MAX || n != (size_t)5 + f->keylen || f->status > SNW_REFUSED) return 0; f->body = d + 5; f->blen = f->keylen; return 1;
    case SNT_OPEN: if (n != 5) return 0; f->sid = sn_rd32(d + 1); return f->sid != 0;
    case SNT_DATA: if (n < 10) return 0; f->sid = sn_rd32(d + 1); f->seq = sn_rd32(d + 5); f->body = d + 9; f->blen = (uint32_t)(n - 9); return f->sid != 0 && f->blen <= SN_CHUNK;
    case SNT_CLOSE: if (n != 6 || d[5] > 1) return 0; f->sid = sn_rd32(d + 1); f->flag = d[5]; return f->sid != 0;
    case SNT_CREDIT: if (n != 9) return 0; f->sid = sn_rd32(d + 1); f->val = sn_rd32(d + 5); return f->sid != 0 && f->val != 0 && f->val <= SN_WINDOW;
    case SNT_PING: case SNT_PONG: if (n != 5) return 0; f->val = sn_rd32(d + 1); return 1;
    default: return 0;
    }
}

// ---------------------------------------------------------------- the two tables the glue provides
typedef void (*SnRxFn)(void *ctx, uint64_t peer, const uint8_t *d, uint32_t n);
typedef struct SnSteam {            // all calls on the game's main thread; 'peek' reads game / Steam memory without ever faulting
    void *ud;
    uint64_t (*self_id)(void *ud);
    uint64_t (*create_lobby)(void *ud, int type, int max);                  // SteamAPICall_t, 0 = failed
    uint64_t (*join_lobby)(void *ud, uint64_t lobby);
    void (*leave_lobby)(void *ud, uint64_t lobby);
    int (*set_lobby_data)(void *ud, uint64_t lobby, const char *k, const char *v);
    int (*get_lobby_data)(void *ud, uint64_t lobby, const char *k, char *out, int cap);   // length written (0 = no such key / no data)
    int (*request_lobby_data)(void *ud, uint64_t lobby);
    int (*set_joinable)(void *ud, uint64_t lobby, int on);
    int (*num_members)(void *ud, uint64_t lobby);
    uint64_t (*member_by_index)(void *ud, uint64_t lobby, int idx);
    uint64_t (*owner)(void *ud, uint64_t lobby);
    int (*overlay_enabled)(void *ud);
    void (*invite_dialog)(void *ud, uint64_t lobby);
    int (*send)(void *ud, uint64_t peer, const void *d, uint32_t n, int flags, int ch);   // EResult, 1 = OK
    int (*poll)(void *ud, int ch, SnRxFn fn, void *ctx, int max);          // delivers (and releases) up to max messages of the channel; returns how many
    int (*accept)(void *ud, uint64_t peer);
    int (*close)(void *ud, uint64_t peer);
    int (*api_result)(void *ud, uint64_t call, void *buf, int cap, int expected_cb);      // 1 = the call result was fetched into buf
    size_t (*peek)(void *ud, void *dst, const void *src, size_t n);
} SnSteam;
// local sockets (non-blocking). recv: >0 bytes, 0 = nothing now, -1 = the peer closed gracefully (end of stream), -2 = error. send: bytes taken (0 = full), -2 = error.
typedef struct SnSock {
    void *ud;
    int (*connect_door)(void *ud, int slot);        // host: a connection to the mod's own front door from source address #slot (non-blocking; failure shows up as an error on use). -1 = failed
    int (*accept)(void *ud);                        // guest: next connection to the local listener, -1 = none
    int (*recv)(void *ud, int h, uint8_t *b, int cap);
    int (*send)(void *ud, int h, const uint8_t *b, int n);
    void (*shutdown_send)(void *ud, int h);
    void (*close)(void *ud, int h);
} SnSock;

// ---------------------------------------------------------------- buffers, streams, peers
typedef struct { uint8_t *p; size_t len, pos, cap; } SnBuf;       // data = p[pos .. len)
static size_t snb_avail(const SnBuf *b) { return b->len - b->pos; }
static int snb_add(SnBuf *b, const void *d, size_t n) {
    if (b->pos == b->len) b->pos = b->len = 0;
    if (b->len + n > b->cap) {
        if (b->pos && b->len - b->pos + n <= b->cap) { memmove(b->p, b->p + b->pos, b->len - b->pos); b->len -= b->pos; b->pos = 0; }
        else { size_t nc = b->cap ? b->cap : 4096; while (nc < b->len - b->pos + n) nc *= 2; uint8_t *np = (uint8_t *)malloc(nc); if (!np) return 0; if (b->len > b->pos) memcpy(np, b->p + b->pos, b->len - b->pos); b->len -= b->pos; b->pos = 0; free(b->p); b->p = np; b->cap = nc; }
    }
    memcpy(b->p + b->len, d, n); b->len += n; return 1;
}
static void snb_take(SnBuf *b, size_t n) { b->pos += n; if (b->pos >= b->len) b->pos = b->len = 0; }
static void snb_free(SnBuf *b) { free(b->p); memset(b, 0, sizeof *b); }

enum { SSS_FREE = 0, SSS_CONNECTING, SSS_ACTIVE };
typedef struct {
    int state; uint32_t sid; int h;
    uint32_t tx_seq, rx_seq; int64_t credit; uint32_t consumed;
    SnBuf up, dn;                                   // up: read from the local socket, not yet sent; dn: received from the peer, not yet written to the local socket
    uint8_t local_eof, fin_tx_sent, fin_rx, shut_done;
    uint64_t b_up, b_dn; int64_t t0;
} SnStream;
typedef struct { uint8_t n; uint8_t b[80]; } SnCtl;
enum { SP_FREE = 0, SP_HELLO, SP_READY, SP_REFUSED };
typedef struct {
    int state; uint64_t id; int slot; uint64_t nonce;
    int64_t t_rx, t_tx, t_ping, ping_sent, fail_since; uint32_t ping_tok; int rtt_ms;
    SnCtl ctl[SN_CTLQ]; int ctl_r, ctl_n;
    SnStream st[SN_MAX_STREAMS]; uint32_t next_sid; int rr;
    uint32_t bad; uint64_t tx_msgs, tx_bytes, rx_msgs, rx_bytes; int refuse_after;
} SnPeer;

enum { SNM_NONE = 0, SNM_HOST = 1, SNM_GUEST = 2 };
// SNST_G_AFTERGO (appended last): tentative join confirmed a mod lobby and the engine said go: the next main tick sends the hello
enum { SNST_IDLE = 0, SNST_H_REQ, SNST_H_CREATING, SNST_H_OPEN, SNST_H_CLOSING, SNST_G_WAITGO, SNST_G_JOIN_REQ, SNST_G_JOINING, SNST_G_HELLO, SNST_G_READY, SNST_FAILED, SNST_G_AFTERGO, SNST_G_LEAVING };
enum { SNF_NONE = 0, SNF_UNAVAILABLE, SNF_CREATE, SNF_JOIN, SNF_VERSION, SNF_FULL, SNF_LOST, SNF_REFUSED, SNF_TIMEOUT, SNF_BUSY };
enum { SNI_NONE = 0, SNI_MOD, SNI_VERSION, SNI_BUSY };      // result of an invite check that the glue must act on
typedef struct { uint64_t lobby, friend_; int32_t user; int cl; int64_t t0; int req_sent, data_ready, ans; } SnInv;      // ans: 0 = no answer to RequestLobbyData, 1 = Steam answered with data, 2 = Steam answered "failed"
typedef struct { int32_t id, user, cub; uint8_t b[32]; } SnInj;
typedef struct {
    int mode, st, members, ready_peers, streams, overlay_ok, fail_kind, avail;
    char fail[160], text[120]; uint64_t tx_msgs, rx_msgs, tx_bytes, rx_bytes; int rtt_ms; uint32_t bad_frames;
} SnStatus;
typedef void (*SnLogFn)(void *ud, const char *line);

typedef struct SnCore {
    SnSteam steam; SnSock sock; SnLogFn log; void *log_ud; void (*lock)(void *); void (*unlock)(void *); void *lock_ud;
    int enabled;                                     // the wrappers / main tick only act when this is set (role menu, Steam API verified, steam = 1)
    int mode, st, fail_kind; char fail[160]; char key[SN_KEY_MAX + 1];
    uint64_t self, lobby, call_create, call_join, owner; int32_t pipe;
    int64_t t_state; int overlay_ok, want_invite, want_stop, listener_ok; int lobby_type, lobby_max, members_seen;
    uint64_t nonce; int64_t g_hello_t;
    SnPeer peer[SN_MAX_PEERS];
    SnInv inv[SN_INV_MAX]; SnInj inj[SN_INJ_MAX]; int inj_n, inj_active;
    int pend_inv_kind; uint64_t pend_inv_lobby; int pend_restore_set; uint64_t restore_lobby;
    uint64_t toks[SN_TOK_MAX]; uint8_t tok_l[SN_TOK_MAX]; int ntok;
    uint64_t tx_msgs, tx_bytes, rx_msgs, rx_bytes, tx_fail, rx_drop, bad_total; uint32_t fail_codes[16]; uint32_t fail_shown[16];
    int64_t t_stats; uint64_t s_tx_msgs, s_tx_bytes, s_rx_msgs, s_rx_bytes; int64_t s_t;
    uint64_t n_streams_total, n_cb_consumed, n_cb_passed, n_cb_injected;
    int leave_pass; int64_t leave_until;          // SNST_G_LEAVING: the mod has just left a lobby it looked into / was dropped from; for a short grace its trailing lobby callbacks are still the mod's; then (leave_pass) the invite goes to the game
    int tentative, entered; SnInv tent;          // tentative: no usable lobby data for an invite, so the mod joined the lobby to look (it leaves again at once when it is not a mod lobby); entered: in the lobby, waiting for the engine
    int sess_failed_reason; char dbg_flags; int64_t now; uint64_t recent[8]; unsigned recent_n; struct { uint64_t id; int64_t t0; } preq[8];      // recent: peers dropped lately (their late 'session failed' callbacks are still the mod's)
} SnCore;

// ---------------------------------------------------------------- small utilities
static void sn_lock(SnCore *c) { if (c->lock) c->lock(c->lock_ud); }
static void sn_unlock(SnCore *c) { if (c->unlock) c->unlock(c->lock_ud); }
static void sn_log(SnCore *c, const char *fmt, ...) {
    if (!c->log) return;
    char b[480]; int k = snprintf(b, sizeof b, "STEAMNET "); va_list ap; va_start(ap, fmt); vsnprintf(b + k, sizeof b - (size_t)k, fmt, ap); va_end(ap);
    c->log(c->log_ud, b);
}
// "user#N" / "lobby#N" per-run tokens (the observer's scheme, steamobs.h); never a number
static const char *sn_tok(SnCore *c, uint64_t id, int lobby, char *out, size_t cap) {
    if (!id) { snprintf(out, cap, "none"); return out; }
    int i; for (i = 0; i < c->ntok; i++) if (c->toks[i] == id) break;
    if (i == c->ntok) { if (c->ntok >= SN_TOK_MAX) { snprintf(out, cap, "%s#?", lobby ? "lobby" : "user"); return out; } c->toks[i] = id; c->tok_l[i] = (uint8_t)(lobby ? 1 : 0); c->ntok++; }
    int idx = 0; for (int j = 0; j <= i; j++) if (c->tok_l[j] == c->tok_l[i]) idx++;
    int s = c->self && id == c->self, o = c->owner && id == c->owner && !c->tok_l[i];
    snprintf(out, cap, "%s#%d%s", c->tok_l[i] ? "lobby" : "user", idx, s && o ? "(self,lobby-owner)" : s ? "(self)" : o ? "(lobby-owner)" : "");
    return out;
}
#define TOKU(c, id) sn_tok((c), (id), 0, (char[48]){ 0 }, 48)
#define TOKL(c, id) sn_tok((c), (id), 1, (char[48]){ 0 }, 48)

static void sn_set_fail(SnCore *c, int kind, const char *fmt, ...) {
    c->fail_kind = kind; va_list ap; va_start(ap, fmt); vsnprintf(c->fail, sizeof c->fail, fmt, ap); va_end(ap);
    c->st = SNST_FAILED; sn_log(c, "FAILED (%s): %s", kind == SNF_UNAVAILABLE ? "unavailable" : kind == SNF_CREATE ? "lobby" : kind == SNF_JOIN ? "join" : kind == SNF_VERSION ? "version" : kind == SNF_FULL ? "full" : kind == SNF_LOST ? "lost" : kind == SNF_REFUSED ? "refused" : kind == SNF_TIMEOUT ? "timeout" : "busy", c->fail);
}
static SnPeer *sn_peer_find(SnCore *c, uint64_t id) { for (int i = 0; i < SN_MAX_PEERS; i++) if (c->peer[i].state && c->peer[i].id == id) return &c->peer[i]; return NULL; }

static void sn_core_clear_streams(SnPeer *p, SnSock *sk);
static void sn_init(SnCore *c, const SnSteam *st, const SnSock *sk, SnLogFn log, void *log_ud, void (*lock)(void *), void (*unlock)(void *), void *lock_ud) {
    memset(c, 0, sizeof *c); c->steam = *st; c->sock = *sk; c->log = log; c->log_ud = log_ud; c->lock = lock; c->unlock = unlock; c->lock_ud = lock_ud;
}

// ---------------------------------------------------------------- streams
static SnStream *sn_stream_find(SnPeer *p, uint32_t sid) { for (int i = 0; i < SN_MAX_STREAMS; i++) if (p->st[i].state && p->st[i].sid == sid) return &p->st[i]; return NULL; }
static void sn_stream_free(SnCore *c, SnPeer *p, SnStream *s, const char *why) {
    sn_log(c, "stream %s sid=%u closed (%s): up %llu B, down %llu B, open %lld ms", TOKU(c, p->id), (unsigned)s->sid, why, (unsigned long long)s->b_up, (unsigned long long)s->b_dn, (long long)(c->now - s->t0));
    if (s->h >= 0) c->sock.close(c->sock.ud, s->h);
    snb_free(&s->up); snb_free(&s->dn); memset(s, 0, sizeof *s); s->h = -1;
}
static int sn_ctl_push(SnCore *c, SnPeer *p, const uint8_t *f, uint32_t n) {
    (void)c; if (p->ctl_n >= SN_CTLQ || n > sizeof p->ctl[0].b) return 0;
    SnCtl *q = &p->ctl[(p->ctl_r + p->ctl_n) % SN_CTLQ]; q->n = (uint8_t)n; memcpy(q->b, f, n); p->ctl_n++; return 1;
}
static void sn_reset_stream(SnCore *c, SnPeer *p, SnStream *s, const char *why) {      // we drop it and tell the peer
    uint8_t f[8]; uint32_t n = sn_enc_close(f, s->sid, 1); sn_ctl_push(c, p, f, n); sn_stream_free(c, p, s, why);
}
static SnStream *sn_stream_new(SnPeer *p, uint32_t sid, int64_t now) {
    for (int i = 0; i < SN_MAX_STREAMS; i++) if (!p->st[i].state) { SnStream *s = &p->st[i]; memset(s, 0, sizeof *s); s->h = -1; s->sid = sid; s->credit = SN_WINDOW; s->t0 = now; s->state = SSS_CONNECTING; return s; }
    return NULL;
}
static void sn_peer_drop(SnCore *c, SnPeer *p, const char *why) {
    int ns = 0; for (int i = 0; i < SN_MAX_STREAMS; i++) if (p->st[i].state) ns++;
    c->steam.close(c->steam.ud, p->id); c->recent[c->recent_n++ & 7] = p->id;
    sn_log(c, "peer %s gone (%s): %d stream(s) closed; tx %llu msgs / %llu B, rx %llu msgs / %llu B", TOKU(c, p->id), why, ns, (unsigned long long)p->tx_msgs, (unsigned long long)p->tx_bytes, (unsigned long long)p->rx_msgs, (unsigned long long)p->rx_bytes);
    for (int i = 0; i < SN_MAX_STREAMS; i++) if (p->st[i].state) sn_stream_free(c, p, &p->st[i], "peer gone");
    memset(p, 0, sizeof *p);
}

// ---------------------------------------------------------------- lobby helpers (main thread)
static int sn_is_member(SnCore *c, uint64_t lobby, uint64_t id) {
    if (!lobby || !id) return 0;
    int n = c->steam.num_members(c->steam.ud, lobby); if (n < 0 || n > 64) return 0;
    for (int i = 0; i < n; i++) if (c->steam.member_by_index(c->steam.ud, lobby, i) == id) return 1;
    return 0;
}

// ---------------------------------------------------------------- receive path (main thread)
static void sn_bad(SnCore *c, SnPeer *p, const char *what) {
    p->bad++; c->bad_total++;
    char t[48]; if (p->bad <= 3 || p->bad % 100 == 0) sn_log(c, "protocol error from %s: %s (%u so far)", sn_tok(c, p->id, 0, t, sizeof t), what, (unsigned)p->bad);
}
static void sn_welcome(SnCore *c, SnPeer *p, int status) {
    uint8_t f[80]; uint32_t n = sn_enc_welcome(f, status, c->key); sn_ctl_push(c, p, f, n);
    if (status != SNW_OK) { p->state = SP_REFUSED; p->refuse_after = 1; }
}
static void sn_rx_frame(SnCore *c, SnPeer *p, const SnFrame *f, int64_t now) {
    int host = c->mode == SNM_HOST; char t[48];
    switch (f->type) {
    case SNT_HELLO:
        if (!host || p->state != SP_HELLO) { sn_bad(c, p, "unexpected HELLO"); return; }
        p->nonce = f->nonce;
        if (f->proto != SN_PROTO) { sn_log(c, "hello from %s: tunnel protocol %u (ours %d): refused", sn_tok(c, p->id, 0, t, sizeof t), (unsigned)f->proto, SN_PROTO); sn_welcome(c, p, SNW_VERSION); return; }
        p->state = SP_READY; sn_welcome(c, p, SNW_OK);
        sn_log(c, "hello from %s: protocol %d ok, welcome sent (tunnel ready)", sn_tok(c, p->id, 0, t, sizeof t), SN_PROTO);
        return;
    case SNT_WELCOME:
        if (host || c->st != SNST_G_HELLO) { sn_bad(c, p, "unexpected WELCOME"); return; }
        if (f->status != SNW_OK) {
            int k = f->status == SNW_VERSION ? SNF_VERSION : f->status == SNW_FULL ? SNF_FULL : SNF_REFUSED;
            sn_set_fail(c, k, "the host answered: %s", f->status == SNW_VERSION ? "a different mod version" : f->status == SNW_FULL ? "no free place" : "refused"); return;
        }
        if (f->proto != SN_PROTO) { sn_set_fail(c, SNF_VERSION, "the host's tunnel protocol is %u (ours %d)", (unsigned)f->proto, SN_PROTO); return; }
        memcpy(c->key, f->body, f->blen); c->key[f->blen] = 0; p->state = SP_READY; c->st = SNST_G_READY; c->t_state = now;
        sn_log(c, "welcome received from %s: tunnel ready (session key received, %u chars)", sn_tok(c, p->id, 0, t, sizeof t), (unsigned)f->blen); return;
    case SNT_PING: { uint8_t o[8]; uint32_t n = sn_enc_ping(o, 1, f->val); sn_ctl_push(c, p, o, n); return; }
    case SNT_PONG: if (f->val == p->ping_tok && p->ping_sent) { p->rtt_ms = (int)(now - p->ping_sent); p->ping_sent = 0; } return;
    default: break;
    }
    if (p->state != SP_READY) { sn_bad(c, p, "stream frame before the handshake"); return; }
    if (f->type == SNT_OPEN) {
        if (!host) { sn_bad(c, p, "OPEN sent to a guest"); return; }
        if (sn_stream_find(p, f->sid)) { sn_bad(c, p, "OPEN for a stream that exists"); return; }
        SnStream *s = sn_stream_new(p, f->sid, now);
        if (!s) { uint8_t o[8]; uint32_t n = sn_enc_close(o, f->sid, 1); sn_ctl_push(c, p, o, n); sn_log(c, "stream %s sid=%u refused: too many streams", sn_tok(c, p->id, 0, t, sizeof t), (unsigned)f->sid); return; }
        c->n_streams_total++; sn_log(c, "stream %s sid=%u open (host side connects to the front door)", sn_tok(c, p->id, 0, t, sizeof t), (unsigned)f->sid); return;
    }
    SnStream *s = sn_stream_find(p, f->sid);
    if (!s) { if (f->type != SNT_CLOSE) { sn_bad(c, p, "frame for an unknown stream"); } return; }      // (a CLOSE for a stream we already freed is normal)
    switch (f->type) {
    case SNT_DATA:
        if (f->seq != s->rx_seq) { sn_bad(c, p, "DATA out of sequence"); sn_reset_stream(c, p, s, "sequence error"); return; }
        if (s->fin_rx) { sn_bad(c, p, "DATA after FIN"); sn_reset_stream(c, p, s, "data after fin"); return; }
        if (snb_avail(&s->dn) + f->blen > (size_t)SN_WINDOW) { sn_bad(c, p, "window overrun"); sn_reset_stream(c, p, s, "window overrun"); return; }
        if (!snb_add(&s->dn, f->body, f->blen)) { sn_reset_stream(c, p, s, "out of memory"); return; }
        s->rx_seq++; s->b_dn += f->blen; return;
    case SNT_CLOSE:
        if (f->flag) { sn_stream_free(c, p, s, "reset by the peer"); return; }
        s->fin_rx = 1; return;
    case SNT_CREDIT:
        s->credit += f->val; if (s->credit > 2 * (int64_t)SN_WINDOW) { sn_bad(c, p, "credit overflow"); sn_reset_stream(c, p, s, "credit overflow"); } return;
    default: sn_bad(c, p, "unexpected frame type"); return;
    }
}
typedef struct { SnCore *c; int64_t now; } SnRxCtx;
static void sn_rx_msg(void *ctx, uint64_t peer, const uint8_t *d, uint32_t n) {
    SnRxCtx *rc = (SnRxCtx *)ctx; SnCore *c = rc->c; int64_t now = rc->now; char t[48];
    c->rx_msgs++; c->rx_bytes += n;
    SnPeer *p = sn_peer_find(c, peer);
    SnFrame f; int ok = sn_parse(d, n, &f);
    if (!p) {
        if (c->mode != SNM_HOST || c->st != SNST_H_OPEN) { c->rx_drop++; return; }
        if (!ok || f.type != SNT_HELLO) { c->rx_drop++; if (c->rx_drop <= 5) sn_log(c, "message from %s without a hello: dropped", sn_tok(c, peer, 0, t, sizeof t)); return; }
        if (!sn_is_member(c, c->lobby, peer)) { c->rx_drop++; sn_log(c, "hello from %s who is NOT a member of the lobby: dropped (never accepted)", sn_tok(c, peer, 0, t, sizeof t)); return; }
        for (int i = 0; i < SN_MAX_PEERS; i++) if (!c->peer[i].state) { p = &c->peer[i]; memset(p, 0, sizeof *p); p->state = SP_HELLO; p->id = peer; p->slot = i; p->next_sid = 1; p->t_rx = p->t_tx = now; break; }
        if (!p) {
            SnPeer tmp; memset(&tmp, 0, sizeof tmp); uint8_t o[80]; uint32_t k = sn_enc_welcome(o, SNW_FULL, NULL); c->steam.send(c->steam.ud, peer, o, k, SN_SEND_FLAGS, SN_CH);
            sn_log(c, "hello from %s: no free tunnel place: refused", sn_tok(c, peer, 0, t, sizeof t)); return;
        }
    }
    p->rx_msgs++; p->rx_bytes += n; p->t_rx = now;
    if (!ok) { sn_bad(c, p, "malformed frame"); return; }
    if (p->state == SP_REFUSED) return;
    sn_rx_frame(c, p, &f, now);
}

// ---------------------------------------------------------------- send path (main thread)
static int sn_send_raw(SnCore *c, SnPeer *p, const uint8_t *d, uint32_t n, int64_t now) {
    int r = c->steam.send(c->steam.ud, p->id, d, n, SN_SEND_FLAGS, SN_CH);
    if (r == 1) { c->tx_msgs++; c->tx_bytes += n; p->tx_msgs++; p->tx_bytes += n; p->t_tx = now; p->fail_since = 0; return 1; }
    c->tx_fail++; int k = r >= 0 && r < 16 ? r : 15; c->fail_codes[k]++;
    if (c->fail_shown[k] < 8) { c->fail_shown[k]++; char t[48]; sn_log(c, "send to %s failed: result %d (%u bytes; retried next frame)", sn_tok(c, p->id, 0, t, sizeof t), r, (unsigned)n); }
    if (!p->fail_since) p->fail_since = now;
    return 0;
}
static void sn_peer_lost(SnCore *c, SnPeer *p, const char *why);
static void sn_tx_pump(SnCore *c, int64_t now) {
    uint8_t buf[SN_CHUNK + 16]; size_t budget = SN_TICK_SEND_BYTES;
    for (int pi = 0; pi < SN_MAX_PEERS; pi++) {
        SnPeer *p = &c->peer[pi]; if (!p->state) continue;
        while (p->ctl_n > 0) {
            SnCtl *q = &p->ctl[p->ctl_r]; if (!sn_send_raw(c, p, q->b, q->n, now)) goto next_peer;
            p->ctl_r = (p->ctl_r + 1) % SN_CTLQ; p->ctl_n--;
        }
        if (p->state == SP_REFUSED && p->refuse_after) { c->steam.close(c->steam.ud, p->id); sn_peer_drop(c, p, "refused after the answer was sent"); continue; }
        if (p->state != SP_READY) continue;
        for (int k = 0; k < SN_MAX_STREAMS; k++) {
            SnStream *s = &p->st[(p->rr + k) % SN_MAX_STREAMS]; if (s->state != SSS_ACTIVE && s->state != SSS_CONNECTING) continue;
            while (snb_avail(&s->up) > 0 && s->credit > 0 && budget > 0) {
                size_t n = snb_avail(&s->up); if (n > SN_CHUNK) n = SN_CHUNK; if ((int64_t)n > s->credit) n = (size_t)s->credit; if (n > budget) n = budget;
                uint32_t h = sn_enc_data_hdr(buf, s->sid, s->tx_seq); memcpy(buf + h, s->up.p + s->up.pos, n);
                if (!sn_send_raw(c, p, buf, h + (uint32_t)n, now)) goto next_peer;
                snb_take(&s->up, n); s->tx_seq++; s->credit -= (int64_t)n; s->b_up += n; budget -= n;
            }
            if (s->local_eof && !s->fin_tx_sent && snb_avail(&s->up) == 0) {
                uint8_t f[8]; uint32_t n = sn_enc_close(f, s->sid, 0); if (!sn_send_raw(c, p, f, n, now)) goto next_peer; s->fin_tx_sent = 1;
            }
        }
        p->rr = (p->rr + 1) % SN_MAX_STREAMS;
        next_peer:;
        if (p->state && p->fail_since && now - p->fail_since > SN_SENDFAIL_MS) sn_peer_lost(c, p, "sends kept failing");
    }
}

// a peer is gone (session failed, lobby left, idle, repeated errors): host = free the slot (the front door sees every connection drop); guest = the whole tunnel is down
static void sn_peer_lost(SnCore *c, SnPeer *p, const char *why) {
    if (!p->state) return;
    int was_guest = c->mode == SNM_GUEST;
    sn_peer_drop(c, p, why);
    if (was_guest && (c->st == SNST_G_READY || c->st == SNST_G_HELLO)) sn_set_fail(c, SNF_LOST, "the connection to the host was lost (%s)", why);
}

// ---------------------------------------------------------------- socket worker (own thread; takes the lock)
static void sn_sock_pump_l(SnCore *c, int64_t now) {
    uint8_t tmp[SN_CHUNK];
    for (int pi = 0; pi < SN_MAX_PEERS; pi++) {
        SnPeer *p = &c->peer[pi]; if (p->state != SP_READY) continue;
        if (c->mode == SNM_GUEST && c->listener_ok) {      // new local connections -> new streams
            for (int guard = 0; guard < 8; guard++) {
                int h = c->sock.accept(c->sock.ud); if (h < 0) break;
                uint32_t sid = p->next_sid++; if (!sid) sid = p->next_sid++;
                SnStream *s = sn_stream_new(p, sid, now);
                if (!s) { c->sock.close(c->sock.ud, h); sn_log(c, "a local connection was closed: too many streams"); continue; }
                s->h = h; s->state = SSS_ACTIVE; c->n_streams_total++;
                uint8_t f[8]; uint32_t n = sn_enc_open(f, sid); sn_ctl_push(c, p, f, n);
                char t[48]; sn_log(c, "stream %s sid=%u open (local connection accepted)", sn_tok(c, p->id, 0, t, sizeof t), (unsigned)sid);
            }
        }
        for (int k = 0; k < SN_MAX_STREAMS; k++) {
            SnStream *s = &p->st[k]; if (!s->state) continue;
            if (s->state == SSS_CONNECTING) {
                if (c->mode != SNM_HOST) { sn_stream_free(c, p, s, "bad state"); continue; }
                int h = c->sock.connect_door(c->sock.ud, p->slot);
                if (h < 0) { sn_reset_stream(c, p, s, "could not connect to the front door"); continue; }
                s->h = h; s->state = SSS_ACTIVE;
            }
            // local -> tunnel
            for (int rd = 0; rd < 4 && !s->local_eof && snb_avail(&s->up) < (size_t)SN_WINDOW; rd++) {
                int r = c->sock.recv(c->sock.ud, s->h, tmp, (int)sizeof tmp);
                if (r > 0) { if (!snb_add(&s->up, tmp, (size_t)r)) { sn_reset_stream(c, p, s, "out of memory"); break; } }
                else if (r == 0) break;
                else if (r == -1) { s->local_eof = 1; break; }
                else { sn_reset_stream(c, p, s, "local socket error"); break; }
            }
            if (!s->state) continue;
            // tunnel -> local
            while (snb_avail(&s->dn) > 0) {
                int w = c->sock.send(c->sock.ud, s->h, s->dn.p + s->dn.pos, (int)(snb_avail(&s->dn) > 65536 ? 65536 : snb_avail(&s->dn)));
                if (w > 0) { snb_take(&s->dn, (size_t)w); s->consumed += (uint32_t)w; }
                else if (w == 0) break;
                else { sn_reset_stream(c, p, s, "local socket error"); break; }
            }
            if (!s->state) continue;
            if (s->consumed >= SN_CREDIT_STEP || (s->consumed && snb_avail(&s->dn) == 0)) { uint8_t f[12]; uint32_t n = sn_enc_credit(f, s->sid, s->consumed); if (sn_ctl_push(c, p, f, n)) s->consumed = 0; }
            if (s->fin_rx && snb_avail(&s->dn) == 0 && !s->shut_done) { c->sock.shutdown_send(c->sock.ud, s->h); s->shut_done = 1; }
            if (s->fin_tx_sent && s->fin_rx && s->shut_done && snb_avail(&s->dn) == 0 && snb_avail(&s->up) == 0) sn_stream_free(c, p, s, "finished");
        }
    }
}
static void sn_sock_pump(SnCore *c, int64_t now) { sn_lock(c); c->now = now; if (c->enabled && c->mode) sn_sock_pump_l(c, now); sn_unlock(c); }

// ---------------------------------------------------------------- invites (guest side decision: is this lobby ours?)
static void sn_inj_push(SnCore *c, const SnInv *v) {
    if (c->inj_n >= SN_INJ_MAX) return;
    SnInj *j = &c->inj[c->inj_n++]; memset(j, 0, sizeof *j); j->id = SNCB_JOIN_REQ; j->user = v->user; j->cub = 16; sn_wr64(j->b, v->lobby); sn_wr64(j->b + 8, v->friend_);
    c->n_cb_injected++;
}
static void sn_guest_reset(SnCore *c) { c->mode = SNM_NONE; c->st = SNST_IDLE; c->lobby = 0; c->owner = 0; c->tentative = 0; c->entered = 0; c->call_join = 0; memset(c->key, 0, sizeof c->key); }
// a look-into-the-lobby join is over (not a mod lobby / could not tell / another version): leave (if joined), keep swallowing the mod's own trailing callbacks of that lobby for a short grace, then (pass) hand the invite to the game
static void sn_look_done(SnCore *c, int leave, int pass, const char *why, int64_t now) {
    char t[48]; sn_log(c, "invite for %s: %s%s after %lld ms", sn_tok(c, c->tent.lobby, 1, t, sizeof t), why, pass ? (c->tent.cl ? ": the launch argument goes back to the game unchanged" : ": passed to the game unchanged") : "", (long long)(now - c->tent.t0));
    if (leave && c->lobby) c->steam.leave_lobby(c->steam.ud, c->lobby);
    c->tentative = 0; c->entered = 0; c->call_join = 0; c->leave_pass = pass; c->leave_until = now + (pass ? 400 : 1500); c->st = SNST_G_LEAVING;
}
static void sn_leaving_done(SnCore *c) {
    if (c->leave_pass) { if (c->tent.cl) { c->pend_restore_set = 1; c->restore_lobby = c->tent.lobby; } else sn_inj_push(c, &c->tent); }
    memset(&c->tent, 0, sizeof c->tent); c->leave_pass = 0; sn_guest_reset(c);
}
static void sn_inv_decide(SnCore *c, SnInv *v, int64_t now) {
    char val[16]; val[0] = 0; int n = c->steam.get_lobby_data(c->steam.ud, v->lobby, SN_LOBBY_KEY, val, (int)sizeof val); if (n < 0) n = 0; if (n >= (int)sizeof val) n = (int)sizeof val - 1; val[n] = 0;
    char t[48]; const char *tk = sn_tok(c, v->lobby, 1, t, sizeof t);
    if (!val[0] && v->ans != 1 && c->enabled && c->mode == SNM_NONE && c->st == SNST_IDLE) {
        // Steam gave no usable answer (no answer in time, or "failed"): we cannot tell a mod lobby from the game's own. Rather than guess, the mod joins the lobby to read its data as a member
        // (members always see it); if it is not a mod lobby the mod leaves at once and the invite goes to the game unchanged.
        sn_log(c, "invite for %s: no usable lobby data (%s): joining the lobby to look at it (left again at once if it is not a mod lobby)", tk, v->ans == 2 ? "Steam answered: failed" : "no answer");
        c->mode = SNM_GUEST; c->st = SNST_G_JOIN_REQ; c->lobby = v->lobby; c->tentative = 1; c->entered = 0; c->tent = *v; c->t_state = now; c->fail[0] = 0; c->fail_kind = SNF_NONE; c->owner = 0; c->key[0] = 0;
        memset(v, 0, sizeof *v); return;
    }
    if (!val[0]) {
        sn_log(c, "invite for %s: not a mod lobby (no \"%s\" data after %lld ms): passed to the game unchanged%s", tk, SN_LOBBY_KEY, (long long)(now - v->t0), v->cl ? " (launch argument restored)" : "");
        if (v->cl) { c->pend_restore_set = 1; c->restore_lobby = v->lobby; } else sn_inj_push(c, v);
    } else if (atoi(val) != SN_PROTO) {
        sn_log(c, "invite for %s: a mod lobby of another version (\"%s\" = %s, ours %d): not joined, not passed to the game", tk, SN_LOBBY_KEY, val, SN_PROTO);
        if (!c->pend_inv_kind) { c->pend_inv_kind = SNI_VERSION; c->pend_inv_lobby = v->lobby; }
    } else if (c->mode != SNM_NONE || c->st != SNST_IDLE) {
        sn_log(c, "invite for %s: a mod lobby, but this mod is busy (already hosting / joined / connecting): ignored, not passed to the game", tk);
        if (!c->pend_inv_kind) { c->pend_inv_kind = SNI_BUSY; c->pend_inv_lobby = v->lobby; }
    } else {
        sn_log(c, "invite for %s: a mod lobby (\"%s\" = %s): waiting for the multiplayer engine to take it", tk, SN_LOBBY_KEY, val);
        c->mode = SNM_GUEST; c->st = SNST_G_WAITGO; c->lobby = v->lobby; c->t_state = now; c->fail[0] = 0; c->fail_kind = SNF_NONE; c->owner = 0; c->key[0] = 0;
        c->pend_inv_kind = SNI_MOD; c->pend_inv_lobby = v->lobby;
    }
    memset(v, 0, sizeof *v);
}
static int sn_inv_add(SnCore *c, uint64_t lobby, uint64_t friend_, int32_t user, int cl, int64_t now) {
    for (int i = 0; i < SN_INV_MAX; i++) if (!c->inv[i].lobby) { SnInv *v = &c->inv[i]; memset(v, 0, sizeof *v); v->lobby = lobby; v->friend_ = friend_; v->user = user; v->cl = cl; v->t0 = now; return 1; }
    return 0;
}

// the mod is in the lobby (normal flow: right after the join; tentative flow: after the engine said go): find the owner and queue the hello
static void sn_guest_entered(SnCore *c, uint64_t lobby, int64_t now) {
    char t[48], t2[48];
    c->owner = c->steam.owner(c->steam.ud, lobby);
    if (!c->owner || c->owner == c->self) { sn_set_fail(c, SNF_JOIN, "the lobby has no usable owner"); return; }
    SnPeer *pr = &c->peer[0]; memset(pr, 0, sizeof *pr); pr->state = SP_HELLO; pr->id = c->owner; pr->slot = 0; pr->next_sid = 1; pr->t_rx = pr->t_tx = now;
    c->nonce = c->nonce ? c->nonce : (uint64_t)now * 0x9E3779B97F4A7C15ull ^ c->self; uint8_t f[16]; uint32_t n = sn_enc_hello(f, c->nonce); sn_ctl_push(c, pr, f, n);
    c->st = SNST_G_HELLO; c->t_state = now; c->g_hello_t = now;
    sn_log(c, "entered %s (owner %s): hello queued for the owner", sn_tok(c, lobby, 1, t, sizeof t), sn_tok(c, c->owner, 0, t2, sizeof t2));
}
// ---------------------------------------------------------------- callback filter (main thread, inside the game's manual-dispatch pump)
// 1 = the callback is the mod's: the wrapper frees it and the game never sees it; 0 = pass it on unchanged
static int sn_cb_filter_l(SnCore *c, int32_t id, int32_t user, const uint8_t *p, size_t have, int64_t now) {
    char t[48], t2[48];
    switch (id) {
    case SNCB_JOIN_REQ: {
        if (have < 16) return 0;
        uint64_t lobby = sn_rd64(p), fr = sn_rd64(p + 8);
        if (!lobby) return 0;
        if (!sn_inv_add(c, lobby, fr, user, 0, now)) return 0;          // table full: pass it on (the game handles it as before)
        sn_log(c, "invite accepted in Steam: %s (from %s): held for up to %d ms while the lobby's data is fetched", sn_tok(c, lobby, 1, t, sizeof t), sn_tok(c, fr, 0, t2, sizeof t2), SN_CHECK_MS);
        return 1; }
    case SNCB_LOBBY_DATA: {
        if (have < 17) return 0; uint64_t lobby = sn_rd64(p);
        for (int i = 0; i < SN_INV_MAX; i++) if (c->inv[i].lobby == lobby && c->inv[i].req_sent) { c->inv[i].data_ready = 1; c->inv[i].ans = p[16] ? 1 : 2; return 1; }
        if (lobby && lobby == c->lobby) return 1;
        return 0; }
    case SNCB_LOBBY_ENTER: {
        if (have < 20) return 0; uint64_t lobby = sn_rd64(p); uint32_t resp = sn_rd32(p + 16);
        if (c->mode == SNM_HOST && c->st == SNST_H_CREATING && (c->lobby == 0 || c->lobby == lobby)) { if (!c->lobby && resp == 1) c->lobby = lobby; return 1; }      // (the creator's own LobbyEnter may arrive before the call result)
        if (c->mode == SNM_HOST && lobby == c->lobby) return 1;
        if (c->mode == SNM_GUEST && lobby == c->lobby) {
            if (c->st == SNST_G_JOINING) {
                if (c->tentative) {
                    if (resp != 1) { sn_look_done(c, 0, 1, "Steam refused the look-in join", now); return 1; }
                    char val[16]; val[0] = 0; int n = c->steam.get_lobby_data(c->steam.ud, lobby, SN_LOBBY_KEY, val, (int)sizeof val); if (n < 0) n = 0; if (n >= (int)sizeof val) n = (int)sizeof val - 1; val[n] = 0;
                    if (!val[0]) { sn_look_done(c, 1, 1, "joined, and it is not a mod lobby (left again)", now); return 1; }
                    if (atoi(val) != SN_PROTO) { sn_look_done(c, 1, 0, "a mod lobby of another version (left again, not passed to the game)", now); if (!c->pend_inv_kind) { c->pend_inv_kind = SNI_VERSION; c->pend_inv_lobby = lobby; } return 1; }
                    sn_log(c, "invite for %s: a mod lobby (\"%s\" = %s, read as a member): waiting for the multiplayer engine to take it", sn_tok(c, lobby, 1, t, sizeof t), SN_LOBBY_KEY, val);
                    c->tentative = 0; c->entered = 1; c->st = SNST_G_WAITGO; c->t_state = now; c->pend_inv_kind = SNI_MOD; c->pend_inv_lobby = lobby; return 1;
                }
                if (resp != 1) { sn_set_fail(c, SNF_JOIN, "Steam refused the lobby join (response %u)", (unsigned)resp); return 1; }
                sn_guest_entered(c, lobby, now);
            }
            return 1;
        }
        return 0; }
    case SNCB_CALL_DONE: {
        if (have < 16) return 0; uint64_t call = sn_rd64(p); int32_t cb = (int32_t)sn_rd32(p + 8);
        if (call && call == c->call_create) {
            c->call_create = 0; uint8_t b[32]; memset(b, 0, sizeof b);
            if (!c->steam.api_result(c->steam.ud, call, b, 16, SNCB_LOBBY_CREATED)) { if (!c->lobby) sn_set_fail(c, SNF_CREATE, "the lobby create result could not be read"); return 1; }
            uint32_t res = sn_rd32(b); uint64_t lobby = sn_rd64(b + 8); (void)cb;
            if (c->st == SNST_H_CREATING) {
                if (res != 1 || !lobby) sn_set_fail(c, SNF_CREATE, "Steam could not create the lobby (result %u)", (unsigned)res);
                else c->lobby = lobby;
            }
            return 1;
        }
        if (call && call == c->call_join) { c->call_join = 0; return 1; }
        return 0; }
    case SNCB_LOBBY_CHAT: {
        if (have < 28) return 0; uint64_t lobby = sn_rd64(p), who = sn_rd64(p + 8); uint32_t sc = sn_rd32(p + 24);
        if (!lobby || lobby != c->lobby) return 0;
        if (sc & 1) { sn_log(c, "member joined: %s (%d member(s) now)", sn_tok(c, who, 0, t, sizeof t), c->steam.num_members(c->steam.ud, lobby)); }
        if (sc & 0x1e) {
            sn_log(c, "member left: %s (%s; %d member(s) now)", sn_tok(c, who, 0, t, sizeof t), sc & 2 ? "left" : sc & 4 ? "disconnected" : sc & 8 ? "kicked" : "banned", c->steam.num_members(c->steam.ud, lobby));
            SnPeer *pr = sn_peer_find(c, who); if (pr) sn_peer_lost(c, pr, "left the lobby");
            if (c->mode == SNM_GUEST && who == c->owner && c->st != SNST_FAILED) sn_set_fail(c, SNF_LOST, "the host left the lobby");
        }
        return 1; }
    case SNCB_LOBBY_KICKED: {
        if (have < 8) return 0; uint64_t lobby = sn_rd64(p); if (!lobby || lobby != c->lobby) return 0;
        if (c->mode == SNM_GUEST) sn_set_fail(c, SNF_LOST, "removed from the lobby"); return 1; }
    case SNCB_SESS_REQ: {
        if (have < 16 || (int32_t)sn_rd32(p) != 16 || sn_rd32(p + 4) != 8) return 0;
        uint64_t who = sn_rd64(p + 8);
        if (c->mode == SNM_HOST && c->lobby && (c->st == SNST_H_OPEN || c->st == SNST_H_CREATING)) {
            if (sn_is_member(c, c->lobby, who)) { int ok = c->steam.accept(c->steam.ud, who); sn_log(c, "session request from lobby member %s: accepted (%d)", sn_tok(c, who, 0, t, sizeof t), ok); return 1; }
            // not (yet) a member as far as this PC knows: the joining guest's first message can overtake the lobby update. The request is passed on unchanged (the game's own handler ignores it:
            // it is in a direct session) and remembered for SN_PREQ_MS; if the sender shows up in the member list meanwhile it is accepted then.
            for (int i = 0; i < 8; i++) if (!c->preq[i].id || c->preq[i].id == who) { c->preq[i].id = who; c->preq[i].t0 = now; break; }
            sn_log(c, "session request from %s, not in the lobby (yet): passed to the game, watched for %d ms", sn_tok(c, who, 0, t, sizeof t), SN_PREQ_MS);
            return 0;
        }
        if (c->mode == SNM_GUEST && c->owner && who == c->owner) { int ok = c->steam.accept(c->steam.ud, who); sn_log(c, "session request from the host %s: accepted (%d)", sn_tok(c, who, 0, t, sizeof t), ok); return 1; }
        return 0; }
    case SNCB_SESS_FAIL: {
        if (have < 16 || (int32_t)sn_rd32(p) != 16 || sn_rd32(p + 4) != 8) return 0;
        uint64_t who = sn_rd64(p + 8); SnPeer *pr = sn_peer_find(c, who);
        if (!pr) { int rec = 0; for (int i = 0; i < 8; i++) if (c->recent[i] == who && who) rec = 1; if (rec) { sn_log(c, "session failed for %s (a peer that was already dropped): consumed", sn_tok(c, who, 0, t, sizeof t)); return 1; } }
        if (!pr && !(c->mode == SNM_GUEST && who == c->owner)) return 0;
        int state = have >= 180 ? (int)sn_rd32(p + 176) : -1, reason = have >= 184 ? (int)sn_rd32(p + 180) : -1;
        sn_log(c, "session failed for %s: Steam state %d, end reason %d (offsets recalled, not verified)", sn_tok(c, who, 0, t, sizeof t), state, reason);
        c->sess_failed_reason = reason;
        if (pr) sn_peer_lost(c, pr, "Steam reported the session failed");
        else if (c->st != SNST_FAILED) sn_set_fail(c, SNF_LOST, "Steam reported the session to the host failed (reason %d)", reason);
        return 1; }
    default: return 0;
    }
}
static int sn_cb_filter(SnCore *c, int32_t id, int32_t user, const uint8_t *p, size_t have, int64_t now) {
    if (!c->enabled) return 0;
    int r = sn_cb_filter_l(c, id, user, p, have, now); if (r) c->n_cb_consumed++; else c->n_cb_passed++; return r;
}

// manual-dispatch wrappers: the same code runs in the DLL (steamobs_win.h) and in the harness. msg = the game's CallbackMsg_t { i32 user; i32 callback; u8 *param; i32 cub } (24 bytes)
typedef uint8_t (*SnFnNext)(void *ud, int32_t pipe, void *msg);
typedef void (*SnFnFree)(void *ud, int32_t pipe);
static uint8_t sn_wrap_next(SnCore *c, int32_t pipe, void *msg, SnFnNext orig_next, SnFnFree orig_free, void *ud, int64_t now) {
    if (!c->enabled) return orig_next(ud, pipe, msg);
    sn_lock(c); c->pipe = pipe; c->now = now;
    if (c->inj_n > 0 && !c->inj_active) {
        SnInj *j = &c->inj[0]; uint8_t *m = (uint8_t *)msg;
        sn_wr32(m, (uint32_t)j->user); sn_wr32(m + 4, (uint32_t)j->id); uint8_t *pp = j->b; memcpy(m + 8, &pp, sizeof pp); sn_wr32(m + 16, (uint32_t)j->cub);
        c->inj_active = 1; sn_log(c, "a held invite is handed to the game now (callback %d)", (int)j->id); sn_unlock(c); return 1;
    }
    uint8_t r;
    for (;;) {
        r = orig_next(ud, pipe, msg); if (!r) break;
        uint8_t m[24]; uint8_t pb[512]; size_t pn = 0; int32_t id = 0, usr = 0;
        if (c->steam.peek(c->steam.ud, m, msg, sizeof m) != sizeof m) break;
        usr = (int32_t)sn_rd32(m); id = (int32_t)sn_rd32(m + 4); int32_t cub = (int32_t)sn_rd32(m + 16);
        const uint8_t *pp = NULL; { uint64_t a = sn_rd64(m + 8); memcpy(&pp, &a, sizeof pp); }
        size_t want = cub > 0 ? (size_t)(cub < (int32_t)sizeof pb ? cub : (int32_t)sizeof pb) : 0; pn = want ? c->steam.peek(c->steam.ud, pb, pp, want) : 0;
        if (!sn_cb_filter(c, id, usr, pb, pn, now)) break;
        orig_free(ud, pipe);
    }
    sn_unlock(c); return r;
}
// 1 = the game's FreeLastCallback belongs to an injected callback: do NOT call Steam's
static int sn_wrap_free(SnCore *c) {
    if (!c->enabled) return 0;
    sn_lock(c); int r = 0;
    if (c->inj_active) { c->inj_active = 0; if (c->inj_n > 0) { memmove(c->inj, c->inj + 1, (size_t)(c->inj_n - 1) * sizeof c->inj[0]); c->inj_n--; } r = 1; }
    sn_unlock(c); return r;
}
// the game's own CloseSessionWithUser must never reach a tunnel peer (it could only be a reaction to a session request it should not have seen): 1 = swallow
static int sn_guard_close(SnCore *c, uint64_t peer) {
    if (!c->enabled) return 0;
    sn_lock(c); int r = peer && (sn_peer_find(c, peer) != NULL || (c->mode == SNM_GUEST && peer == c->owner)); if (r) { char t[48]; sn_log(c, "the GAME tried to close the session with %s: blocked", sn_tok(c, peer, 0, t, sizeof t)); } sn_unlock(c); return r;
}

// ---------------------------------------------------------------- the main tick (main thread, once per frame)
static void sn_stats_line(SnCore *c, int64_t now) {
    if (!c->s_t) { c->s_t = now; return; }
    if (now - c->s_t < SN_STATS_MS) return;
    int64_t dt = now - c->s_t; uint64_t dm = c->tx_msgs - c->s_tx_msgs, db = c->tx_bytes - c->s_tx_bytes, rm = c->rx_msgs - c->s_rx_msgs, rb = c->rx_bytes - c->s_rx_bytes;
    int ns = 0, np = 0, rtt = 0; for (int i = 0; i < SN_MAX_PEERS; i++) if (c->peer[i].state == SP_READY) { np++; if (c->peer[i].rtt_ms > rtt) rtt = c->peer[i].rtt_ms; for (int k = 0; k < SN_MAX_STREAMS; k++) if (c->peer[i].st[k].state) ns++; }
    if (dm || rm || ns) sn_log(c, "stats %llds: tx %llu msg/s %llu B/s, rx %llu msg/s %llu B/s, %d peer(s), %d stream(s), worst round trip %d ms, send failures %llu, dropped %llu, protocol errors %llu",
        (long long)(dt / 1000), (unsigned long long)(dm * 1000 / (uint64_t)dt), (unsigned long long)(db * 1000 / (uint64_t)dt), (unsigned long long)(rm * 1000 / (uint64_t)dt), (unsigned long long)(rb * 1000 / (uint64_t)dt), np, ns, rtt, (unsigned long long)c->tx_fail, (unsigned long long)c->rx_drop, (unsigned long long)c->bad_total);
    c->s_t = now; c->s_tx_msgs = c->tx_msgs; c->s_tx_bytes = c->tx_bytes; c->s_rx_msgs = c->rx_msgs; c->s_rx_bytes = c->rx_bytes;
}
static void sn_main_tick_l(SnCore *c, int64_t now) {
    char t[48];
    // 1. invites being checked
    for (int i = 0; i < SN_INV_MAX; i++) {
        SnInv *v = &c->inv[i]; if (!v->lobby) continue;
        if (!v->req_sent) {
            char val[8]; if (c->steam.get_lobby_data(c->steam.ud, v->lobby, SN_LOBBY_KEY, val, (int)sizeof val) > 0) { sn_inv_decide(c, v, now); continue; }
            v->req_sent = 1; if (!c->steam.request_lobby_data(c->steam.ud, v->lobby)) { sn_log(c, "RequestLobbyData failed for %s", sn_tok(c, v->lobby, 1, t, sizeof t)); sn_inv_decide(c, v, now); }
            continue;
        }
        if (v->data_ready || now - v->t0 >= SN_CHECK_MS) { if (!v->data_ready) sn_log(c, "no lobby data answer for %s within %d ms", sn_tok(c, v->lobby, 1, t, sizeof t), SN_CHECK_MS); sn_inv_decide(c, v, now); }
    }
    // 2. host
    if (c->mode == SNM_HOST) {
        if (c->st == SNST_H_REQ) {
            c->call_create = c->steam.create_lobby(c->steam.ud, c->lobby_type, c->lobby_max); c->t_state = now; c->st = SNST_H_CREATING;
            if (!c->call_create) sn_set_fail(c, SNF_CREATE, "CreateLobby returned no call");
            else sn_log(c, "creating a lobby (type %d, max %d members)", c->lobby_type, c->lobby_max);
        } else if (c->st == SNST_H_CREATING) {
            if (c->lobby) {
                if (c->steam.set_lobby_data(c->steam.ud, c->lobby, SN_LOBBY_KEY, "21") <= 0) sn_log(c, "SetLobbyData failed for %s", sn_tok(c, c->lobby, 1, t, sizeof t));
                c->steam.set_joinable(c->steam.ud, c->lobby, 1);
                char chk[8]; int n = c->steam.get_lobby_data(c->steam.ud, c->lobby, SN_LOBBY_KEY, chk, (int)sizeof chk);
                sn_log(c, "lobby created: %s (max %d), data %s=21 %s", sn_tok(c, c->lobby, 1, t, sizeof t), c->lobby_max, SN_LOBBY_KEY, n > 0 ? "set (read back)" : "NOT readable back");
                c->st = SNST_H_OPEN; c->t_state = now; c->overlay_ok = c->steam.overlay_enabled(c->steam.ud); c->want_invite = 1;
                c->members_seen = c->steam.num_members(c->steam.ud, c->lobby);
            } else if (now - c->t_state > SN_CREATE_MS) sn_set_fail(c, SNF_TIMEOUT, "Steam did not create the lobby within %d s", SN_CREATE_MS / 1000);
        } else if (c->st == SNST_H_OPEN) {
            if (c->want_invite) {
                c->want_invite = 0; c->overlay_ok = c->steam.overlay_enabled(c->steam.ud);
                if (!c->overlay_ok) sn_log(c, "invite dialog NOT opened: the Steam overlay is not available");
#ifdef ZAR_DEV
                else if (c->dbg_flags & 1) sn_log(c, "invite dialog skipped (test flag: the overlay call is not made)");
#endif
                else { c->steam.invite_dialog(c->steam.ud, c->lobby); sn_log(c, "invite dialog opened for %s", sn_tok(c, c->lobby, 1, t, sizeof t)); }
            }
        }
        if (c->want_stop && c->st != SNST_H_CLOSING) { c->want_stop = 0; c->st = SNST_H_CLOSING; }
    }
    // 3. guest
    if (c->mode == SNM_GUEST) {
        if (c->st == SNST_G_JOIN_REQ) {
            c->call_join = c->steam.join_lobby(c->steam.ud, c->lobby); c->t_state = now; c->st = SNST_G_JOINING;
            if (!c->call_join) sn_set_fail(c, SNF_JOIN, "JoinLobby returned no call"); else sn_log(c, "joining %s", sn_tok(c, c->lobby, 1, t, sizeof t));
        } else if (c->st == SNST_G_AFTERGO) sn_guest_entered(c, c->lobby, now);
        else if (c->st == SNST_G_JOINING && c->tentative && now - c->t_state > SN_JOIN_MS / 3) sn_look_done(c, 1, 1, "the look-in join did not complete", now);
        else if (c->st == SNST_G_LEAVING && now >= c->leave_until) sn_leaving_done(c);
        else if (c->st == SNST_G_JOINING && now - c->t_state > SN_JOIN_MS) sn_set_fail(c, SNF_TIMEOUT, "joining the lobby took longer than %d s", SN_JOIN_MS / 1000);
        else if (c->st == SNST_G_HELLO && now - c->g_hello_t > SN_HELLO_MS) sn_set_fail(c, SNF_TIMEOUT, "the host did not answer the hello within %d s", SN_HELLO_MS / 1000);
        else if (c->st == SNST_G_WAITGO && now - c->t_state > 15000) { sn_log(c, "the multiplayer engine did not take the invite: dropped"); if (c->entered && c->lobby) c->steam.leave_lobby(c->steam.ud, c->lobby); sn_guest_reset(c); }
        if (c->want_stop) { c->want_stop = 0; if (c->lobby) { c->steam.leave_lobby(c->steam.ud, c->lobby); sn_log(c, "left %s", sn_tok(c, c->lobby, 1, t, sizeof t)); } for (int i = 0; i < SN_MAX_PEERS; i++) if (c->peer[i].state) { c->steam.close(c->steam.ud, c->peer[i].id); sn_peer_drop(c, &c->peer[i], "stopped"); }
            sn_guest_reset(c); }
    }
    if (c->mode == SNM_HOST && c->st == SNST_H_CLOSING) {
        for (int i = 0; i < SN_MAX_PEERS; i++) if (c->peer[i].state) { c->steam.close(c->steam.ud, c->peer[i].id); sn_peer_drop(c, &c->peer[i], "hosting stopped"); }
        if (c->lobby) { c->steam.leave_lobby(c->steam.ud, c->lobby); sn_log(c, "lobby left: %s", sn_tok(c, c->lobby, 1, t, sizeof t)); }
        c->mode = SNM_NONE; c->st = SNST_IDLE; c->lobby = 0; c->call_create = 0; memset(c->key, 0, sizeof c->key); memset(c->preq, 0, sizeof c->preq);
    }
    // 3b. session requests that arrived before their sender was in the lobby list
    if (c->mode == SNM_HOST && c->lobby && (c->st == SNST_H_OPEN)) for (int i = 0; i < 8; i++) if (c->preq[i].id) {
        uint64_t who = c->preq[i].id;
        if (sn_is_member(c, c->lobby, who)) { int ok = c->steam.accept(c->steam.ud, who); sn_log(c, "session request from %s accepted late (it is in the lobby now) (%d)", sn_tok(c, who, 0, t, sizeof t), ok); c->preq[i].id = 0; }
        else if (now - c->preq[i].t0 > SN_PREQ_MS) { sn_log(c, "%s never appeared in the lobby: its session request stays unanswered", sn_tok(c, who, 0, t, sizeof t)); c->preq[i].id = 0; }
    }
    // 4. messages
    if (c->mode && (c->st == SNST_H_OPEN || c->st == SNST_G_HELLO || c->st == SNST_G_READY)) {
        SnRxCtx rc = { c, now }; c->steam.poll(c->steam.ud, SN_CH, sn_rx_msg, &rc, SN_TICK_MSGS);
        // peers: liveness, pings
        for (int i = 0; i < SN_MAX_PEERS; i++) {
            SnPeer *p = &c->peer[i]; if (!p->state) continue;
            if (p->state == SP_READY && now - p->t_ping >= SN_PING_MS) { uint8_t f[8]; p->ping_tok = (uint32_t)now; p->ping_sent = now; p->t_ping = now; uint32_t n = sn_enc_ping(f, 0, p->ping_tok); sn_ctl_push(c, p, f, n); }
            if (p->state != SP_REFUSED && now - p->t_rx > SN_IDLE_MS) { sn_log(c, "no message from %s for %d ms", sn_tok(c, p->id, 0, t, sizeof t), SN_IDLE_MS); sn_peer_lost(c, p, "idle"); continue; }
            if (p->bad > SN_BAD_MAX) { c->steam.close(c->steam.ud, p->id); sn_peer_lost(c, p, "too many protocol errors"); }
        }
        sn_tx_pump(c, now);
    }
    if (c->mode == SNM_HOST && c->st == SNST_H_OPEN && c->lobby) c->members_seen = c->steam.num_members(c->steam.ud, c->lobby);
    if (c->mode) sn_stats_line(c, now);
}
static void sn_main_tick(SnCore *c, int64_t now) { if (!c->enabled) return; sn_lock(c); c->now = now; sn_main_tick_l(c, now); sn_unlock(c); }

// ---------------------------------------------------------------- control from the engine (any thread; nothing here touches Steam: the next main tick does)
static int sn_host_begin(SnCore *c, const char *key, int lobby_type, int max_members, uint64_t self) {
    sn_lock(c); int r = 0;
    if (c->enabled && c->mode == SNM_NONE && c->st != SNST_G_WAITGO) {
        memset(c->peer, 0, sizeof c->peer); c->mode = SNM_HOST; c->st = SNST_H_REQ; c->lobby = 0; c->call_create = 0; c->fail[0] = 0; c->fail_kind = SNF_NONE; c->self = self; c->owner = self;
        snprintf(c->key, sizeof c->key, "%s", key ? key : ""); c->lobby_type = lobby_type; c->lobby_max = max_members; c->want_stop = 0; c->want_invite = 0; c->s_t = 0; r = 1;
    }
    sn_unlock(c); return r;
}
static void sn_host_invite(SnCore *c) { sn_lock(c); if (c->mode == SNM_HOST && c->st == SNST_H_OPEN) c->want_invite = 1; sn_unlock(c); }
static void sn_stop(SnCore *c) {             // hosting or guest: leave the lobby, drop every peer and stream (completes in the next main tick, or at once with sn_stop_now when no main thread runs)
    sn_lock(c);
    if (c->mode) c->want_stop = 1; else if (c->st == SNST_FAILED) { c->st = SNST_IDLE; c->fail_kind = SNF_NONE; c->fail[0] = 0; }
    sn_unlock(c);
}
static int sn_stopped(SnCore *c) { sn_lock(c); int r = c->mode == SNM_NONE; sn_unlock(c); return r; }
static void sn_clear_failed(SnCore *c) { sn_lock(c); if (c->mode == SNM_NONE || c->st == SNST_FAILED) { c->tentative = c->entered = 0; c->mode = SNM_NONE; c->st = SNST_IDLE; c->fail_kind = SNF_NONE; c->fail[0] = 0; c->lobby = 0; c->owner = 0; c->call_join = c->call_create = 0; memset(c->key, 0, sizeof c->key); } sn_unlock(c); }
// guest: the engine takes (go) or refuses the waiting invite
static void sn_guest_go(SnCore *c) { sn_lock(c); if (c->mode == SNM_GUEST && c->st == SNST_G_WAITGO) { c->st = c->entered ? SNST_G_AFTERGO : SNST_G_JOIN_REQ; } sn_unlock(c); }
static void sn_guest_drop(SnCore *c, const char *why) { sn_lock(c); if (c->mode == SNM_GUEST && c->st == SNST_G_WAITGO) { sn_log(c, "invite dropped: %s", why); if (c->entered) c->want_stop = 1; else { c->mode = SNM_NONE; c->st = SNST_IDLE; c->lobby = 0; } } sn_unlock(c); }
static void sn_set_listener(SnCore *c, int ok) { sn_lock(c); c->listener_ok = ok; sn_unlock(c); }
static int sn_pop_invite(SnCore *c, int *kind, uint64_t *lobby) { sn_lock(c); int r = 0; if (c->pend_inv_kind) { *kind = c->pend_inv_kind; *lobby = c->pend_inv_lobby; c->pend_inv_kind = 0; c->pend_inv_lobby = 0; r = 1; } sn_unlock(c); return r; }
static int sn_take_restore(SnCore *c, uint64_t *lobby) { sn_lock(c); int r = c->pend_restore_set; if (r) { *lobby = c->restore_lobby; c->pend_restore_set = 0; } sn_unlock(c); return r; }
// +connect_lobby: the glue read the game's pending-join global and zeroed it; it comes back through sn_take_restore when the lobby is not ours
static int sn_cl_take(SnCore *c, uint64_t lobby, int64_t now) { sn_lock(c); int r = c->enabled && lobby && sn_inv_add(c, lobby, 0, 0, 1, now); if (r) { char t[48]; sn_log(c, "launch argument +connect_lobby: %s held while its data is fetched", sn_tok(c, lobby, 1, t, sizeof t)); } sn_unlock(c); return r; }
static int sn_key_copy(SnCore *c, char *out, size_t cap) { sn_lock(c); snprintf(out, cap, "%s", c->key); int n = (int)strlen(out); sn_unlock(c); return n; }
static void sn_status(SnCore *c, SnStatus *o) {
    memset(o, 0, sizeof *o); sn_lock(c);
    o->mode = c->mode; o->st = c->st; o->avail = c->enabled; o->overlay_ok = c->overlay_ok; o->fail_kind = c->fail_kind; snprintf(o->fail, sizeof o->fail, "%s", c->fail);
    for (int i = 0; i < SN_MAX_PEERS; i++) if (c->peer[i].state == SP_READY) { o->ready_peers++; if (c->peer[i].rtt_ms > o->rtt_ms) o->rtt_ms = c->peer[i].rtt_ms; for (int k = 0; k < SN_MAX_STREAMS; k++) if (c->peer[i].st[k].state) o->streams++; }
    o->tx_msgs = c->tx_msgs; o->rx_msgs = c->rx_msgs; o->tx_bytes = c->tx_bytes; o->rx_bytes = c->rx_bytes; o->bad_frames = (uint32_t)c->bad_total; o->members = c->members_seen;
    sn_unlock(c);
}
// the member count of the lobby for the panel (main thread only; the glue calls it from its tick and caches it)
static void sn_update_members(SnCore *c) { sn_lock(c); if (c->mode == SNM_HOST && c->st == SNST_H_OPEN && c->lobby) c->members_seen = c->steam.num_members(c->steam.ud, c->lobby); sn_unlock(c); }
// the main thread did not complete a stop: drop everything locally WITHOUT any Steam call (safe from any thread)
static void sn_force_reset(SnCore *c) {
    sn_lock(c);
    for (int i = 0; i < SN_MAX_PEERS; i++) if (c->peer[i].state) { SnPeer *p = &c->peer[i]; for (int k = 0; k < SN_MAX_STREAMS; k++) if (p->st[k].state) { SnStream *s = &p->st[k]; if (s->h >= 0) c->sock.close(c->sock.ud, s->h); snb_free(&s->up); snb_free(&s->dn); } memset(p, 0, sizeof *p); }
    c->tentative = c->entered = 0; c->mode = SNM_NONE; c->st = SNST_IDLE; c->lobby = 0; c->owner = 0; c->call_create = c->call_join = 0; c->want_stop = 0; c->want_invite = 0; memset(c->key, 0, sizeof c->key); memset(c->inv, 0, sizeof c->inv); c->pend_inv_kind = 0;
    sn_unlock(c);
}
static void sn_core_free(SnCore *c) { sn_lock(c); for (int i = 0; i < SN_MAX_PEERS; i++) if (c->peer[i].state) sn_peer_drop(c, &c->peer[i], "freed"); sn_unlock(c); }
#endif
