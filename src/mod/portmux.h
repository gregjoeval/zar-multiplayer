// portmux.h (stage 21, mod 19.0) - pure (no Windows API): the ONE public port of a host. Every connection to <bind>:P starts with a short mod preamble that says what it is:
//   control connection (the guest's mod: key check, slot, roster ...)  or  data connection (a guest's GAME stream, bound to an already authenticated control session by its nonce).
// Anything else (wrong magic, bad type, unknown nonce, too slow, too many) is closed without a byte ever reaching the game. This file holds the wire format, the table of
// not-yet-authenticated connections with its hardening (handshake timeout, global / per-source caps, per-source failure penalty) and the dispatch decision. All of it parses
// UNTRUSTED bytes from other machines: fixed lengths, no allocation, every length bounded.
//
// Wire (all integers little endian):
//   client -> host, first bytes of every connection:
//     control: 'Z' 'M' 'P' 'L' | proto u16 | type 1 | 0                         (8 bytes)   then, after the host's ack, the usual length-prefixed control frames (hello ...)
//     data:    'Z' 'M' 'P' 'L' | proto u16 | type 2 | 0 | nonce u64              (16 bytes)  then, directly, the game's own stream (nothing is added or removed)
//   host -> client, only on control connections (answer to the preamble, 8 bytes): 'Z' 'M' 'P' 'L' | proto u16 (the host's) | status u8 | 0
//     status 0 = ok, 1 = version differs (the proto field is the host's), 2 = busy / refused (try again shortly)
// The first six bytes (magic + proto) will never change, so a future version can always tell a different version from junk.
#ifndef PORTMUX_H
#define PORTMUX_H
#include "session.h"

#define DOOR_PROTO 20                   // the mod protocol number = the mod's major version. Mod 20.0 renamed the preamble tag (ZCOP -> ZMPL) together with the mod, so 20 does NOT interoperate with 19: a 19 peer is refused cleanly (see door_is_legacy)
#define DOOR_T_CTL 1
#define DOOR_T_DATA 2
#define DOOR_CTL_LEN 8
#define DOOR_DATA_LEN 16
#define DOOR_ACK_LEN 8
enum { DOOR_ACK_OK = 0, DOOR_ACK_VERSION = 1, DOOR_ACK_BUSY = 2 };
enum { DOOR_MORE = 0, DOOR_OK = 1, DOOR_BAD = -1, DOOR_VERSION = -2 };
static const uint8_t DOOR_MAGIC[4] = { 'Z', 'M', 'P', 'L' };                // mod 20.0 (the tag was renamed together with the mod); mod 19.0 and older used 'Z','C','O','P'
static const uint8_t DOOR_MAGIC_LEGACY[4] = { 'Z', 'C', 'O', 'P' };         // the old tag: only used to recognise (and log) a peer that runs mod 19.0 or older; such a connection is closed without an answer
static int door_is_legacy(const uint8_t *b, size_t n) { return n >= 4 && !memcmp(b, DOOR_MAGIC_LEGACY, 4); }

#define DOOR_PEND_MAX 32                // unauthenticated connections held at once (preamble stage + control connections that have not yet sent a valid hello)
#define DOOR_SRC_MAX 48                 // per-source records (failure counters); the oldest quiet one is recycled
#define DOOR_HS_MS 3000                 // a connection must complete its preamble within this
#define DOOR_IP_PEND 4                  // unauthenticated connections per source address
#define DOOR_CTL_UNAUTH_MAX 4           // control connections without a valid hello, all sources together (they own a session control slot)
#define DOOR_CTL_UNAUTH_IP 2            // ... and per source
#define DOOR_FAIL_WIN_MS 20000          // this many failures within the window ...
#define DOOR_FAIL_MAX 10
#define DOOR_BLOCK_MS 6000              // ... and the source is refused for this long (a legitimate guest meanwhile gets a 'busy' answer and retries); a repeat offender (again within 5 minutes) is paused twice as long each time, up to 8x
#define DOOR_STRIKE_RESET_MS 300000
typedef struct { int type; unsigned proto; uint64_t nonce; unsigned len; } DoorHdr;

typedef struct { uint8_t b[DOOR_DATA_LEN]; } DoorBuf;
// ---------------------------------------------------------------- wire
static uint32_t door_enc_ctl(uint8_t *f) { memcpy(f, DOOR_MAGIC, 4); f[4] = DOOR_PROTO & 255; f[5] = DOOR_PROTO >> 8; f[6] = DOOR_T_CTL; f[7] = 0; return DOOR_CTL_LEN; }
static uint32_t door_enc_data(uint8_t *f, uint64_t nonce) { memcpy(f, DOOR_MAGIC, 4); f[4] = DOOR_PROTO & 255; f[5] = DOOR_PROTO >> 8; f[6] = DOOR_T_DATA; f[7] = 0; wr64(f + 8, nonce); return DOOR_DATA_LEN; }
static uint32_t door_enc_ack(uint8_t *f, int status) { memcpy(f, DOOR_MAGIC, 4); f[4] = DOOR_PROTO & 255; f[5] = DOOR_PROTO >> 8; f[6] = (uint8_t)status; f[7] = 0; return DOOR_ACK_LEN; }
// How many bytes the preamble needs in total, given the n bytes seen so far (the type byte is the 7th): never asks for more than DOOR_DATA_LEN, never reads beyond the preamble.
static unsigned door_need(const uint8_t *b, size_t n) { if (n < 7) return 7; return b[6] == DOOR_T_DATA ? DOOR_DATA_LEN : DOOR_CTL_LEN; }
// Parses the first n bytes of a connection. DOOR_MORE = need more bytes; DOOR_BAD = not our preamble (decided as early as the bytes allow); DOOR_VERSION = magic ok, different protocol (h->proto set);
// DOOR_OK = complete (h->type, h->nonce, h->len = bytes used).
static int door_parse(const uint8_t *b, size_t n, DoorHdr *h) {
    memset(h, 0, sizeof *h);
    for (size_t i = 0; i < 4 && i < n; i++) if (b[i] != DOOR_MAGIC[i]) return DOOR_BAD;
    if (n < 6) return DOOR_MORE;
    h->proto = (unsigned)b[4] | (unsigned)b[5] << 8;
    if (h->proto != DOOR_PROTO) return DOOR_VERSION;
    if (n < 7) return DOOR_MORE;
    if (b[6] != DOOR_T_CTL && b[6] != DOOR_T_DATA) return DOOR_BAD;
    if (n < 8) return DOOR_MORE;
    if (b[7] != 0) return DOOR_BAD;
    h->type = b[6]; h->len = b[6] == DOOR_T_DATA ? DOOR_DATA_LEN : DOOR_CTL_LEN;
    if (n < h->len) return DOOR_MORE;
    if (h->type == DOOR_T_DATA) h->nonce = rd64(b + 8);
    return DOOR_OK;
}
// The guest's reading of the host's answer to its control preamble. Same result codes; *status is the ack status when DOOR_OK (0 ok, 2 busy); DOOR_VERSION = the host speaks another protocol.
static int door_parse_ack(const uint8_t *b, size_t n, int *status, unsigned *proto) {
    *status = 0; *proto = 0;
    for (size_t i = 0; i < 4 && i < n; i++) if (b[i] != DOOR_MAGIC[i]) return DOOR_BAD;
    if (n < 6) return DOOR_MORE;
    *proto = (unsigned)b[4] | (unsigned)b[5] << 8;
    if (*proto != DOOR_PROTO) return DOOR_VERSION;
    if (n < DOOR_ACK_LEN) return DOOR_MORE;
    if (b[7] != 0 || b[6] > DOOR_ACK_BUSY) return DOOR_BAD;
    if (b[6] == DOOR_ACK_VERSION) return DOOR_VERSION;          // a host that says "version differs" while claiming our own protocol: still a mismatch
    *status = b[6]; return DOOR_OK;
}

// ---------------------------------------------------------------- the table of unauthenticated connections
enum { DOORS_FREE = 0, DOORS_PRE = 1, DOORS_CTLWAIT = 2 };       // reading the preamble / a control connection that has been accepted but has not sent a valid hello yet
typedef struct { int state; uint32_t ip; int64_t t0; DoorBuf buf; unsigned n; int cs; uint64_t tag; } DoorConn;
typedef struct { uint32_t ip; int fails, strikes; int64_t win0, blocked_until, last, last_block; } DoorSrc;
enum { DOOR_R_NONE = 0, DOOR_R_BLOCK, DOOR_R_CAP, DOOR_R_IP };
typedef struct {
    DoorConn c[DOOR_PEND_MAX]; DoorSrc s[DOOR_SRC_MAX];
    uint64_t n_accepted, n_ref_block, n_ref_cap, n_ref_ip, n_bad, n_timeout, n_version, n_ctl, n_g1, n_extra, n_bad_nonce, n_ref_ctl;
} DoorTable;
static void door_init(DoorTable *T) { memset(T, 0, sizeof *T); }
static DoorSrc *door_src(DoorTable *T, uint32_t ip, int64_t now, int create) {
    DoorSrc *best = NULL;
    for (int i = 0; i < DOOR_SRC_MAX; i++) if (T->s[i].last && T->s[i].ip == ip) { T->s[i].last = now ? now : 1; return &T->s[i]; }
    if (!create) return NULL;
    for (int i = 0; i < DOOR_SRC_MAX; i++) { if (!T->s[i].last) { best = &T->s[i]; break; } }
    if (!best) for (int i = 0; i < DOOR_SRC_MAX; i++) {          // recycle: never a blocked source, prefer the one idle for longest
        if (T->s[i].blocked_until > now) continue;
        if (!best || T->s[i].last < best->last) best = &T->s[i];
    }
    if (!best) return NULL;                                      // every record blocked: new sources are simply not tracked
    memset(best, 0, sizeof *best); best->ip = ip; best->last = now ? now : 1; return best;
}
static int door_blocked(DoorTable *T, uint32_t ip, int64_t now) { DoorSrc *s = door_src(T, ip, now, 0); return s && s->blocked_until > now; }
static int door_count_ip(const DoorTable *T, uint32_t ip) { int n = 0; for (int i = 0; i < DOOR_PEND_MAX; i++) if (T->c[i].state && T->c[i].ip == ip) n++; return n; }
static int door_count(const DoorTable *T) { int n = 0; for (int i = 0; i < DOOR_PEND_MAX; i++) if (T->c[i].state) n++; return n; }
static int door_ctl_unauth(const DoorTable *T) { int n = 0; for (int i = 0; i < DOOR_PEND_MAX; i++) if (T->c[i].state == DOORS_CTLWAIT) n++; return n; }
static int door_ctl_unauth_ip(const DoorTable *T, uint32_t ip) { int n = 0; for (int i = 0; i < DOOR_PEND_MAX; i++) if (T->c[i].state == DOORS_CTLWAIT && T->c[i].ip == ip) n++; return n; }
// a failed handshake from this source (junk, timeout, wrong key, unknown nonce ...): enough of them in the window block the source for a while
static void door_fail(DoorTable *T, uint32_t ip, int64_t now) {
    DoorSrc *s = door_src(T, ip, now, 1); if (!s) return;
    if (s->blocked_until > now) return;
    if (!s->fails || now - s->win0 > DOOR_FAIL_WIN_MS) { s->win0 = now; s->fails = 0; }
    if (++s->fails >= DOOR_FAIL_MAX) {
        if (s->last_block && now - s->last_block > DOOR_STRIKE_RESET_MS) s->strikes = 0;
        s->blocked_until = now + ((int64_t)DOOR_BLOCK_MS << (s->strikes > 3 ? 3 : s->strikes)); s->strikes++; s->last_block = now; s->fails = 0;
    }
}
// a connection was accepted by the listener: slot index, or -1 with *why (DOOR_R_*) = refuse it at once (the caller sends a 'busy' answer and closes)
static int door_accept(DoorTable *T, uint32_t ip, int64_t now, int *why) {
    *why = DOOR_R_NONE; T->n_accepted++;
    if (door_blocked(T, ip, now)) { T->n_ref_block++; *why = DOOR_R_BLOCK; return -1; }
    if (door_count_ip(T, ip) >= DOOR_IP_PEND) { T->n_ref_ip++; *why = DOOR_R_IP; door_fail(T, ip, now); return -1; }
    for (int i = 0; i < DOOR_PEND_MAX; i++) if (!T->c[i].state) { memset(&T->c[i], 0, sizeof T->c[i]); T->c[i].state = DOORS_PRE; T->c[i].ip = ip; T->c[i].t0 = now; return i; }
    T->n_ref_cap++; *why = DOOR_R_CAP; return -1;
}
// bytes the caller may read for this connection right now (0 = none: not in the preamble stage)
static unsigned door_want(const DoorTable *T, int slot) { const DoorConn *c = &T->c[slot]; if (c->state != DOORS_PRE) return 0; unsigned need = door_need(c->buf.b, c->n); return need > c->n ? need - c->n : 0; }
// feed bytes read from the connection (never more than door_want gave). Result as door_parse; a DOOR_OK / DOOR_BAD / DOOR_VERSION result is final (the caller then calls door_dispatch / door_free).
static int door_feed(DoorTable *T, int slot, const uint8_t *d, size_t n, DoorHdr *h) {
    DoorConn *c = &T->c[slot]; memset(h, 0, sizeof *h);
    if (c->state != DOORS_PRE) return DOOR_BAD;
    if (c->n + n > DOOR_DATA_LEN) return DOOR_BAD;
    memcpy(c->buf.b + c->n, d, n); c->n += (unsigned)n;
    int r = door_parse(c->buf.b, c->n, h);
    if (r == DOOR_BAD) T->n_bad++; else if (r == DOOR_VERSION) T->n_version++;
    return r;
}
static void door_free(DoorTable *T, int slot) { memset(&T->c[slot], 0, sizeof T->c[slot]); }
// preamble deadline: the slots whose preamble did not complete in time are returned (the caller closes them, counts a failure and frees them)
static int door_expired(DoorTable *T, int64_t now, int *out, int cap) {
    int k = 0;
    for (int i = 0; i < DOOR_PEND_MAX && k < cap; i++) if (T->c[i].state == DOORS_PRE && now - T->c[i].t0 > DOOR_HS_MS) { out[k++] = i; T->n_timeout++; }
    return k;
}
// what to do with a connection whose preamble is complete
enum { DOORA_CLOSE = 0, DOORA_CTL, DOORA_G1, DOORA_EXTRA };
typedef struct { int act, cs, idx, ack; } DoorAct;      // ack: -1 = send nothing, else the ack status to send (control connections only) before closing / installing
static void door_dispatch(DoorTable *T, Session *S, int slot, const DoorHdr *h, int64_t now, uint64_t tag, DoorAct *a) {
    DoorConn *c = &T->c[slot]; uint32_t ip = c->ip; a->act = DOORA_CLOSE; a->cs = -1; a->idx = 0; a->ack = -1;
    if (h->type == DOOR_T_CTL) {
        if (door_ctl_unauth(T) >= DOOR_CTL_UNAUTH_MAX || door_ctl_unauth_ip(T, ip) >= DOOR_CTL_UNAUTH_IP) { T->n_ref_ctl++; a->ack = DOOR_ACK_BUSY; door_free(T, slot); door_fail(T, ip, now); return; }
        int cs = sess_ctl_accept(S, now);
        if (cs < 0) { T->n_ref_ctl++; a->ack = DOOR_ACK_BUSY; door_free(T, slot); return; }
        c->state = DOORS_CTLWAIT; c->cs = cs; c->t0 = now; c->tag = tag; T->n_ctl++;
        a->act = DOORA_CTL; a->cs = cs; a->ack = DOOR_ACK_OK; return;                // the entry stays (CTLWAIT) until the hello is verified or the connection is gone
    }
    int idx = sess_data_attach(S, h->nonce, now);
    door_free(T, slot);
    if (!idx) { T->n_bad_nonce++; door_fail(T, ip, now); return; }
    if (idx == 1) { T->n_g1++; a->act = DOORA_G1; a->idx = 1; } else { T->n_extra++; a->act = DOORA_EXTRA; a->idx = idx; }
}
// control connections waiting for their hello: 1 = the entry was settled (freed); *failed = it ended without a valid hello (count a failure). alive = the control slot still holds this connection (same tag).
static int door_ctl_settle(DoorTable *T, int slot, const Session *S, int alive, int *failed) {
    DoorConn *c = &T->c[slot]; *failed = 0;
    if (c->state != DOORS_CTLWAIT) return 0;
    if (alive && c->cs >= 0 && c->cs < CTL_SLOTS && S->c[c->cs].used && S->c[c->cs].hello) { door_free(T, slot); return 1; }       // authenticated (key verified)
    if (!alive || c->cs < 0 || c->cs >= CTL_SLOTS || !S->c[c->cs].used) { *failed = 1; door_free(T, slot); return 1; }
    return 0;
}
#endif
