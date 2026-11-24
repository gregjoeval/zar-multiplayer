// relay.h (stage 8: host + N guests, 1 <= N <= NG_MAX) - pure (no Windows) frame logic for the relay: the host machine, guest 1 (G1, on the game's own
// connection S1) and extra guests g = 2..NG_MAX (each on one DLL-owned connection) in one lockstep battle.
// Used by zarhook.c (in the game) and by test\test.c (offline unit tests).
//
// Topology:  host game <-S1-> guest 1 game ;   host DLL <-X(g)-> guest g game   (g = 2..NG_MAX).
// Wire frame: u32 LE length (kind+body), u8 kind, body.
//
// Modes (host process):
//   * PASSTHROUGH (default, and whenever no extra guest takes part in the running battle): the recv/send hooks on S1 call the real
//     recv/send and return their result untouched; the DLL only *observes* the bytes that were really transferred.
//   * ENGAGED (a battle started while at least one extra guest was joined; entered at a frame boundary, left at a frame boundary):
//       - host game's inbound stream = merged guest stream built by the DLL (G1 frames in order + every extra guest's frames spliced in)
//       - host->G1 stream = rewritten by the DLL (extra guests' frames spliced in) and sent through a DLL-owned out-queue.
//
// Private kinds (never seen by a game; the receiving DLL strips them):
//   0xF5 FOREIGN_MENU_OFF  body = Menu_Off body (u64 tick)           "another guest released the shared Guest seat's hold"
//   0xF7 ORIGIN            body = u8 guest index, u32 original seq   precedes each foreign Cmd; carries the canonical sort key parts
//   0xF8 LOADOUT (v2)      see plan3.h                               ahead of Start: pool count + every extra guest's loadout decision
#ifndef RELAY_H
#define RELAY_H
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include "plan3.h"
#include "own3.h"
#include "cursors.h"

enum { K_NONE = 0, K_HELLO = 1, K_READY = 2, K_SEAL = 3, K_CMD = 4, K_HASH = 5, K_BYE = 6, K_START = 7, K_SPEED = 8,
       K_RESUME = 9, K_PING = 10, K_PONG = 11, K_RETRY = 12, K_PLAN = 13, K_PLAN_EDIT = 14, K_PLAN_WANT = 15,
       K_WHERE = 16, K_RULES = 17, K_NOTE = 18, K_CURSOR = 19, K_MARK = 20, K_MENU_OFF = 21, K_MAP_WANT = 22,
       K_MAP_HEAD = 23, K_MAP_PART = 24, K_MAP_ACK = 25, K_COUNT = 32 };

static const char *kind_name(unsigned k) {
    static const char *n[] = { "None", "Hello", "Ready", "Seal", "Cmd", "Hash", "Bye", "Start", "Speed", "Resume", "Ping",
        "Pong", "Retry", "Plan", "Plan_Edit", "Plan_Want", "Where", "Rules", "Note", "Cursor", "Mark", "Menu_Off",
        "Map_Want", "Map_Head", "Map_Part", "Map_Ack" };
    return k < sizeof n / sizeof *n ? n[k] : "?";
}

// DLL control channel (a separate connection guest DLL -> host DLL on the host's ONE public port since mod 19.0; never touches a game stream). All frames: u32 len, kind, body.
#define K_P3_HELLO  0x30  // guest->host: u8 link(0 = auto: the host picks and answers with K_P3_SLOT, 1 = guest 1 (the game's own seat), 2 = extra guest (relay data link)), u8 want, u8 verified, u32 tag, u8 plan, u64 nonce, u8 keylen, key[keylen]
#define K_P3_MODE   0x31  // host->guest: u8 final, u8 mode
#define K_P3_HASH   0x32  // guest->host: u64 tick, u8 pool (2..NG_MAX), u64 hash of that pool's 39 stock floats
#define K_P3_FAULT  0x33  // guest->host: u8 code (informational)
#define K_P3_ROSTER 0x34  // host->guest: u8 count, count x (u8 idx (0 = host), u8 namelen, name)
#define K_P3_ASSIGN 0x35  // host->guest: u8 ver=1, u8 idx (0 = refused), u8 guests now connected, u8 NG_MAX (reason code in idx 0 case: byte 3)
#define K_P3_SLOT   0x36  // host->guest (answer to a hello with link 0 = auto): u8 ver=1, u8 link (1 = guest 1, 2 = extra guest, 0 = no slot; both reach the one public port), u8 reason (link 0: 1 full, 2 wrong key, 3 busy: retry) or guests connected, u16 LE port to connect the game to
#define K_X_JOIN    0xF9  // RETIRED (mod 19.0: a data link starts with the ZMPL data preamble of portmux.h); the value stays so that tests can feed it as an unknown frame. Was: u8 ver=1, u64 nonce, u8 keylen, key[keylen]
#define K_FOREIGN_MENU_OFF 0xF5
#define K_ORIGIN 0xF7
#define RELAY_MAX_FRAME 0x800000u
#define XG_MAX_FRAME 0x40000u         // cap for frames read from an extra guest's DLL data link (untrusted network input): 256 KiB
#define CTL_MAX_FRAME 0x1000u         // cap for control-channel frames: 4 KiB
#define FOREIGN_BIT 0x80000000u
#define SEQ_LIMIT 0x00FFFFFFu         // canonical key keeps 24 bits of the original seq; a Cmd seq beyond this is refused (guarded below)
// mod 21.1: how far past the host game's and guest 1's own sealed tick (max of the two) an extra guest's Seal or Cmd may be before the relay refuses it. A Cmd is stamped with the sender's CURRENT tick plus its input delay, and its own
// later Seal can never be lower; the game adapts that delay from the round trip between 6 and 90 ticks (docshistorystage12-steam-transport.md: "c68, 6..90 ticks"; real captures showed 6..13) and the lockstep wait keeps every machine within
// about one delay of the others, so a legitimate guest is at most ~90 + ~90 ticks beyond the host's sealed tick. 300 ticks (the margin the Seal check always used) leaves the legitimate range more than 1.6 times inside; the bound
// only exists to stop a hostile or broken guest from planting a command far in the future that every machine would keep.
#define GX_AHEAD_MAX 300
#define HIO_WOULDBLOCK 10035   // WSAEWOULDBLOCK
#define HIO_ABORTED 10053      // WSAECONNABORTED
enum { SINK_HOST = 0, SINK_G1 = 1, SINK_G2 = 2 };      // sink g (1..NG_MAX) = guest g, 0 = the host game's inbound stream

// Canonical sort key for a Guest-side queue entry (the game sorts a tick's batch by (side, seq): see README, 3D0EC0 + comparator 0x492880).
static uint32_t canon_key(unsigned gidx, uint32_t orig) { return ((uint32_t)gidx << 24) | (orig & 0xFFFFFFu); }

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const uint8_t *p) { return (uint64_t)rd32(p) | (uint64_t)rd32(p + 4) << 32; }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void wr64(uint8_t *p, uint64_t v) { wr32(p, (uint32_t)v); wr32(p + 4, (uint32_t)(v >> 32)); }
#include "lat.h"            // stage 17: per-guest round-trip table + the private K_P3_LAT frame (needs K_PING / K_PONG, rd64 / wr64, NG_MAX)

// ---- growable byte buffer ----
typedef struct { uint8_t *p; size_t len, cap; } RBuf;
static void rb_add(RBuf *b, const void *d, size_t n) {
    if (!n) return;
    if (b->len + n > b->cap) {
        size_t nc = b->cap ? b->cap : 256;
        while (nc < b->len + n) nc *= 2;
        uint8_t *np = (uint8_t *)realloc(b->p, nc);
        if (!np) { g_rl_oom++; return; }  // out of memory: drop (never crash the game); counted, the relay logs one line per session (r_oom_check)
        b->p = np; b->cap = nc;
    }
    memcpy(b->p + b->len, d, n); b->len += n;
}
static void rb_set(RBuf *b, const void *d, size_t n) { b->len = 0; rb_add(b, d, n); }
static void rb_free(RBuf *b) { free(b->p); b->p = NULL; b->len = b->cap = 0; }

// ---- stream -> frame assembler (u32 LE length, then kind+body) ----
// maxf = per-stream frame cap (0 = RELAY_MAX_FRAME); strict = a zero-length frame is malformed (untrusted network streams). Any violation latches `bad`: the owner drops the connection.
typedef struct { RBuf b; size_t pos; int bad; uint32_t maxf; int strict; } FrameAsm;
static void fa_feed(FrameAsm *a, const void *d, size_t n) {
    if (a->bad) return;
    if (a->pos) {
        memmove(a->b.p, a->b.p + a->pos, a->b.len - a->pos);
        a->b.len -= a->pos; a->pos = 0;
    }
    uint32_t lim = a->maxf ? a->maxf : RELAY_MAX_FRAME;
    if (a->b.len + n > (size_t)lim + 4 + 65536) { a->bad = 1; return; }      // per-connection buffered-data cap: one maximal frame plus one read
    rb_add(&a->b, d, n);
}
// 1 = frame ready (*f -> kind byte, *n = length incl. kind; valid until next fa_feed), 0 = need more, -1 = stream desync
static int fa_next(FrameAsm *a, const uint8_t **f, uint32_t *n) {
    if (a->bad) return -1;
    size_t avail = a->b.len - a->pos;
    if (avail < 4) return 0;
    uint32_t L = rd32(a->b.p + a->pos);
    uint32_t lim = a->maxf ? a->maxf : RELAY_MAX_FRAME;
    if (L > lim || (a->strict && L == 0)) { a->bad = 1; return -1; }
    if (avail < 4 + (size_t)L) return 0;
    *f = a->b.p + a->pos + 4; *n = L; a->pos += 4 + (size_t)L;
    return 1;
}
static void fa_reset(FrameAsm *a) { a->b.len = 0; a->pos = 0; a->bad = 0; }
static int fa_at_boundary(const FrameAsm *a) { return !a->bad && a->b.len == a->pos; }   // no partial frame held

// ---- player names (untrusted bytes from a Hello) ----
#define NAME_MAX 32
// Hello = [1][u32 proto][u64 build][u32 namelen][name]. Returns 1 and a sanitised name (control characters dropped, <= NAME_MAX bytes, no cut UTF-8 sequence), 0 = not parseable / empty.
static int name_from_hello(const uint8_t *f, uint32_t n, char out[NAME_MAX + 1]) {
    out[0] = 0;
    if (n < 17 || f[0] != 1) return 0;
    uint32_t nl = rd32(f + 13);
    if (nl > n - 17) return 0;
    uint8_t tmp[NAME_MAX + 4]; int tn = 0;
    for (uint32_t i = 0; i < nl && tn < NAME_MAX + 3; i++) { uint8_t c = f[17 + i]; if (c < 0x20 || c == 0x7f) continue; tmp[tn++] = c; }
    int k = 0;       // keep only well-formed UTF-8: an invalid byte becomes '?', an incomplete sequence at the cap/end is dropped
    for (int i = 0; i < tn;) {
        uint8_t c = tmp[i]; int need = c < 0x80 ? 1 : (c >= 0xC2 && c <= 0xDF) ? 2 : (c >= 0xE0 && c <= 0xEF) ? 3 : (c >= 0xF0 && c <= 0xF4) ? 4 : 0;
        if (!need) { if (k < NAME_MAX) out[k++] = '?'; i++; continue; }
        if (i + need > tn) break;                                                // incomplete at the end: dropped
        int ok = 1; for (int j = 1; j < need; j++) if ((tmp[i + j] & 0xC0) != 0x80) ok = 0;
        if (!ok) { if (k < NAME_MAX) out[k++] = '?'; i++; continue; }
        if (k + need > NAME_MAX) break;
        for (int j = 0; j < need; j++) out[k++] = (char)tmp[i + j];
        i += need;
    }
    out[k] = 0;
    return k > 0;
}

// =====================================================================================
// guest receive side (EVERY guest): whole frames only, private-kind stripping, foreign-bit stripping,
// foreign (tick,seq) -> (origin guest index, original seq) set
// =====================================================================================
#define FE_N 2048      // foreign (tick,seq) ring: with up to NG_MAX-1 other guests one recv can carry several hundred foreign Cmds before the game looks them up
typedef struct { int64_t tick; int32_t seq; uint8_t idx; uint32_t orig; int used; } FEnt;
typedef struct {
    FrameAsm in; RBuf outq; size_t opos;
    int stop;               // a Start frame is queued; hold further frames until it has been delivered
    FEnt fe[FE_N]; int fe_next;
    int have_origin; uint8_t o_idx; uint32_t o_seq;
    struct { size_t at; int64_t tick; } act[16]; int nact;   // deferred Menu_Off releases: run once bytes before `at` were handed over
    uint64_t n_foreign;
    int oom_logged;         // mod 21.1: the one-line out-of-memory warning of this session was written
    // private LOADOUT frame (ahead of Start): pend_* = last one seen, slo_* = the one that belongs to the Start frame queued last
    int pend_have; P3Lo pend_lo;
    int slo_have; P3Lo slo_lo;
    void (*logf)(const char *fmt, ...);
    void (*dumpf)(const char *tag, const uint8_t *f, uint32_t n);   // full frame dump (Plan / Start as received), may be NULL
} GRx;
// the decision the Start frame carries for guest g (2..NG_MAX): mode 1 = "own levels"; 0 = none / copy of the Guest seat / frame absent
static int grx_slo_mode(const GRx *x, int g) { return x->slo_have && g >= 2 && g <= x->slo_lo.maxidx && x->slo_lo.mode[g]; }
static const int64_t *grx_slo_lv(const GRx *x, int g) { return x->slo_lo.lv[g]; }
static int grx_slo_maxidx(const GRx *x) { return x->slo_have ? x->slo_lo.maxidx : 0; }

static void grx_clear_foreign(GRx *x) { memset(x->fe, 0, sizeof x->fe); x->fe_next = 0; x->have_origin = 0; }
static void grx_process(GRx *x) {
    const uint8_t *f; uint32_t n; int r;
    while (!x->stop && (r = fa_next(&x->in, &f, &n)) == 1) {
        if (n >= 9 && f[0] == K_FOREIGN_MENU_OFF) {
            if (x->nact < 16) { x->act[x->nact].at = x->outq.len; x->act[x->nact].tick = (int64_t)rd64(f + 1); x->nact++; }
            if (x->logf) x->logf("FOREIGN_MENU_OFF tick=%lld stripped; Guest-side release deferred until the preceding frames were handed to the game", (long long)rd64(f + 1));
            continue;
        }
        if (n >= 1 && f[0] == K_ORIGIN) {
            if (n < 6 || f[1] < 1 || f[1] > NG_MAX) { if (x->logf) x->logf("GRX malformed ORIGIN frame (len %u idx %u): stream dropped", n, n >= 2 ? f[1] : 0); x->in.bad = 1; break; }
            x->have_origin = 1; x->o_idx = f[1]; x->o_seq = rd32(f + 2); continue;
        }
        if (n >= 1 && f[0] == K_P3_LOADOUT) {
            P3Lo lo;
            if (p3lo_parse(f, n, &lo)) {
                x->pend_have = 1; x->pend_lo = lo;
                if (x->logf) { char b[80]; int k = 0; for (int g = 2; g <= lo.maxidx; g++) k += snprintf(b + k, sizeof b - k, "%sg%d=%s", k ? "," : "", g, lo.mode[g] ? "levels" : "copy"); x->logf("PLAN3 GRX LOADOUT frame stripped: pools host..g%d; loadout decisions %s", lo.maxidx, k ? b : "(none)"); }
            } else { if (x->logf) x->logf("PLAN3 GRX LOADOUT frame malformed (%u bytes): stream dropped", n); x->in.bad = 1; break; }
            continue;
        }
        if (x->dumpf && n >= 1 && (f[0] == K_PLAN || f[0] == K_START)) x->dumpf("GRX<-host", f, n);
        if (x->outq.len > (32u << 20)) { x->in.bad = 1; break; }                       // the game is not reading: cap the queue
        uint8_t hdr[4]; wr32(hdr, n);
        size_t at = x->outq.len;
        rb_add(&x->outq, hdr, 4); rb_add(&x->outq, f, n);
        if (n >= 1 && f[0] == K_CMD && n >= 17) {
            uint8_t *q = x->outq.p + at + 4;
            uint32_t seq = rd32(q + 9);
            if (seq & FOREIGN_BIT) {
                seq &= ~FOREIGN_BIT; wr32(q + 9, seq);
                FEnt *e = &x->fe[x->fe_next++ & (FE_N - 1)];
                e->tick = (int64_t)rd64(q + 1); e->seq = (int32_t)seq; e->used = 1; x->n_foreign++;
                if (x->have_origin) { e->idx = x->o_idx; e->orig = x->o_seq; }
                else { e->idx = 0; e->orig = seq; if (x->logf) x->logf("FOREIGN_MARK without ORIGIN frame (relay too old?): origin unknown, key falls back to idx 0"); }
                x->have_origin = 0;
                if (x->logf) x->logf("FOREIGN_MARK tick=%lld seq=%u origin=g%u orig_seq=%u (bit31 cleared before the game sees it)", (long long)e->tick, seq, e->idx, e->orig);
            } else x->have_origin = 0;
        } else if (n >= 1 && f[0] == K_START) {
            x->slo_have = x->pend_have; x->slo_lo = x->pend_lo; x->pend_have = 0;
            if (x->logf) x->logf("PLAN3 GRX Start: LOADOUT frame %s", x->slo_have ? "present" : "ABSENT (host plan3 off / no extra guest joined): pools host,g1,g2 and no extra loadouts");
            x->stop = 1;
            if (x->logf) x->logf("GRX Start frame: delivery paused after it; foreign set cleared at next recv");
        }
    }
    if (r < 0 && x->logf) x->logf("GRX stream desync (frame length > limit / malformed private frame); no more frames will be delivered");
    if (g_rl_oom && !x->oom_logged && x->logf) { x->oom_logged = 1; x->logf("WARN OUT OF MEMORY: %llu buffer allocation(s) failed since this session began; the data of those calls was DROPPED (the session may desync or stall). Free memory and restart the game. This line is written once per session.", (unsigned long long)g_rl_oom); }
}
static void grx_feed(GRx *x, const void *d, size_t n) { fa_feed(&x->in, d, n); grx_process(x); }
// copy up to cap queued bytes (whole frames are queued, a frame may still be split across calls if cap is small)
static int grx_take(GRx *x, uint8_t *dst, int cap) {
    if (x->opos == x->outq.len) {
        for (int i = 0; i < x->nact; i++) x->act[i].at = 0;
        x->outq.len = 0; x->opos = 0;
        if (x->stop) { x->stop = 0; grx_clear_foreign(x); grx_process(x); }
    }
    size_t avail = x->outq.len - x->opos;
    if (!avail || cap <= 0) return 0;
    size_t n = avail < (size_t)cap ? avail : (size_t)cap;
    memcpy(dst, x->outq.p + x->opos, n); x->opos += n;
    return (int)n;
}
// pops one release whose preceding bytes were all handed to the game in EARLIER recv calls (call at the start of recv)
static int grx_pop_action(GRx *x, int64_t *tick) {
    if (x->nact > 0 && x->act[0].at <= x->opos) {
        *tick = x->act[0].tick; x->nact--; memmove(&x->act[0], &x->act[1], (size_t)x->nact * sizeof x->act[0]); return 1;
    }
    return 0;
}
static int grx_is_foreign(GRx *x, int64_t tick, int32_t seq, unsigned *idx, uint32_t *orig) {
    for (int i = 0; i < FE_N; i++)
        if (x->fe[i].used && x->fe[i].tick == tick && x->fe[i].seq == seq) { x->fe[i].used = 0; *idx = x->fe[i].idx; *orig = x->fe[i].orig; return 1; }
    return 0;
}

// =====================================================================================
// host side relay
// =====================================================================================
typedef struct { int64_t tick; uint64_t hash; int valid; int chk; } HEnt;
typedef struct { int64_t tick; uint32_t mseq, orig; uint8_t gidx; int used; } MapEnt;
typedef struct { int present, want, ok; uint32_t tag; int plan; } P3Peer;     // plan = the guest announced ZAR_PLAN3=1 (control hello)
typedef struct { int host_want, host_ok; uint32_t tag; int host_plan; P3Peer g[NG_MAX + 1]; } P3Neg;      // g[1..NG_MAX] used
typedef struct Relay {
    void *ud;
    void (*emit)(void *ud, int sink, const uint8_t *frame, uint32_t n);   // sink 0 = host game, g = guest g; frame = kind+body, emitter adds the length prefix
    void (*logf)(void *ud, const char *fmt, ...);
    FrameAsm host_out, gin[NG_MAX + 1];                                   // gin[1] = G1 -> host stream (S1), gin[g] = extra guest g
    RBuf c_hello, c_where, c_rules, c_plan;
    int have_hello, have_where, have_rules, have_plan;
    RBuf ghold[NG_MAX + 1]; int gholding[NG_MAX + 1];      // frames (len-prefixed) bound for extra guest g withheld from the Start frame on until both host paths are engaged
    int joined[NG_MAX + 1];     // extra guest g (2..) has said Hello and been given the cached state: live mirroring is on
    int reject[NG_MAX + 1];     // set when guest g must be disconnected (caller does it)
    int oom_logged;             // mod 21.1: the one-line "out of memory" warning of this session was written (latch; relay_init clears it together with g_rl_oom)
    int allow_merge;    // set by the host DLL once lockstep_remote_cmd hook + signature checks passed
    int merge;          // the running battle (since the last host Start) was started with >= 1 extra guest participating: sticky until the next Start
    int live[NG_MAX + 1];   // extra guest g participates in the merged battle and is still connected: its seal gates, its frames are spliced
    int rx_eng, tx_eng; // engaged-mode flags of the two S1 paths (changed only by hio_modes, at frame boundaries)
    int64_t hostA, hostB, gA[NG_MAX + 1], gB[NG_MAX + 1];
    int64_t sentA_g[NG_MAX + 1], sentB_g[NG_MAX + 1], sentA_host;      // sentA_g[1] = last A sent to G1
    uint32_t hseq;          // next Cmd seq the host game expects from the guest stream
    uint32_t gseq;          // next Cmd seq guest 1 expects from the host stream
    uint32_t xseq[NG_MAX + 1];   // next Cmd seq extra guest g expects
    uint32_t g1_raw_next;   // guest 1's own next seq (last raw G1 Cmd seq + 1)
    uint32_t host_raw_next; // host game's own next seq
    MapEnt hmap[4096];      // merged seq -> (origin guest, original seq): consumed by the host's lockstep_remote_cmd post-hook
    HEnt hostH[256], gH[NG_MAX + 1][256];
    long match, mismatch, match_g1, mismatch_g1;         // match/mismatch: extra guests (aggregate)
    int p3_on, p3_ok[NG_MAX + 1];   // pool3 latched ON for the session; guest g announced a matching pool3 setup on the control channel
    struct { int64_t tick; uint64_t h[NG_MAX + 1][NG_MAX + 1]; uint8_t have[NG_MAX + 1][NG_MAX + 1]; uint8_t done[NG_MAX + 1]; } p3h[256];   // [pool][who]
    long p3_match, p3_mismatch;
    uint64_t n_gx_far[NG_MAX + 1];      // mod 21.1: Cmds of extra guests dropped for a tick far beyond the session's progress (GX_AHEAD_MAX)
    uint64_t n_lo_refused[NG_MAX + 1], n_money_refused[NG_MAX + 1];      // mod 21.1: extra guests' loadouts / money values refused by validation (plan3.h P3_LV_MAX, p3_money_ok)
    uint64_t n_menuoff_g1, n_cmd_host, n_cmd_g1, n_cmd_g[NG_MAX + 1], n_seal_out, n_seal_host, n_seal_g1, n_starts, n_g_dropped;
    uint64_t cnt_g1[K_COUNT], cnt_g[NG_MAX + 1][K_COUNT];
    int64_t now_ms, stallB, stallT, stall_last; int stall_logs;
    // ---- planning (ZAR_PLAN3): extra guests take part in planning ----
    int plan3_ok;          // plan3 negotiated ON on all machines (set by the host DLL from the control channel; tests set it directly)
    int p3_pred;           // host's prediction that pool3 will latch ON (used only when neg == NULL; tests)
    const P3Neg *neg;      // host DLL: the control-channel negotiation state (to predict pool3), may be NULL
    PMap pm;               // merged edit counters
    Own own;               // who placed which guest-seat line (own3.h); used only while an extra guest is joined
    uint32_t pl_host_ack;  // last ack seen in a host Plan
    uint64_t n_pl_edit[NG_MAX + 1], n_pl_plan, n_pl_dropped, n_pl_refused;
    int rd_flag[NG_MAX + 1], rd_sent, g1_ready_obs; PBuf rd_frame[NG_MAX + 1];   // Ready gating: per guest flag + last Ready frame; rd_sent = the host game currently sees the Guest seat ready
    int64_t xlo[NG_MAX + 1][PL_N]; uint32_t xlo_mask[NG_MAX + 1]; int xlo_valid[NG_MAX + 1]; int64_t x_money[NG_MAX + 1]; int x_has_money[NG_MAX + 1];   // extra guest g's latest own loadout (captured from its Plan_Edits); x_money also for guest 1 while an extra guest is joined
    int64_t sh_gift;       // money-sharing switch (plan3.h): largest `gift` total of a host Plan this planning phase (guest 1 may still acknowledge it); 0 = none
    int sh_on;             // 1 while an extra guest is joined = the game's two-player money sharing is switched off (the host DLL also clears the host game's record of the guest's money, zarhook.c share_pump)
    uint64_t n_sh_edit, n_sh_plan, n_sh_start;   // share lines removed from guests' edits / host Plans / Start texts
    struct { int state, valid, frame_ok, maxidx; int mode[NG_MAX + 1]; int64_t lv[NG_MAX + 1][PL_N]; } fz;   // decision frozen at the host's Start (state bit0 = Start frame seen, bit1 = host Start function entered)
    void (*dumpf)(void *ud, const char *tag, const uint8_t *f, uint32_t n);   // full frame dump, may be NULL
    // ---- names (roster) ----
    char name[NG_MAX + 1][NAME_MAX + 1]; int named[NG_MAX + 1]; unsigned names_ver;   // name[0] = host; named[i] = a Hello carried a (non-empty, sanitised) name
    // ---- cursors / pings (stage 10): latest state per origin + per-destination coalescing for the machines that cannot see another guest natively (cursors.h) ----
    CurHub cur;
    // ---- latency (stage 17): the mod's own round trips to the extra guests (Ping / Pong on their data links); dbg_pong_us = development switch: delay the mod's own Pong replies to a guest by this much (0 = off) ----
    Lat lat; 
#ifdef ZAR_DEV
    int64_t dbg_pong_us[NG_MAX + 1]; struct { int used; int64_t due; uint8_t f[9]; } dpong[NG_MAX + 1][4];
#endif

} Relay;

#define RLOG(R, ...) do { if ((R)->logf) (R)->logf((R)->ud, __VA_ARGS__); } while (0)
static int rl_should_log(uint64_t c) { return c <= 5 || (c % 200) == 0; }
static int64_t i64min(int64_t a, int64_t b) { return a < b ? a : b; }
static int64_t i64max(int64_t a, int64_t b) { return a > b ? a : b; }

// ---- helpers over the extra-guest set ----
static int r_anyx(const Relay *R) { for (int g = 2; g <= NG_MAX; g++) if (R->joined[g]) return 1; return 0; }
static int r_anyx_ok(const Relay *R) { for (int g = 2; g <= NG_MAX; g++) if (R->joined[g] && !R->reject[g]) return 1; return 0; }
static int r_anylive(const Relay *R) { for (int g = 2; g <= NG_MAX; g++) if (R->live[g]) return 1; return 0; }
static unsigned r_jmask(const Relay *R) { unsigned m = 0; for (int g = 2; g <= NG_MAX; g++) if (R->joined[g]) m |= 1u << g; return m; }
static int r_maxjoined(const Relay *R) { int m = 0; for (int g = 2; g <= NG_MAX; g++) if (R->joined[g]) m = g; return m; }
// minimum sealed tick over the machines that gate `who` (who: 0 = host, g = guest g): host (unless who==0), G1 (unless who==1) and every live extra guest except `who`
static int64_t r_min_gate(const Relay *R, int who, int *slow) {
    int64_t m = INT64_MAX; int s = -1;
    if (who != 0) { m = R->hostA; s = 0; }
    if (who != 1 && R->gA[1] < m) { m = R->gA[1]; s = 1; }
    for (int g = 2; g <= NG_MAX; g++) if (g != who && R->live[g] && R->gA[g] < m) { m = R->gA[g]; s = g; }
    if (slow) *slow = s;
    return m;
}

static void relay_battle_reset(Relay *R) {
    R->hostA = R->hostB = 0; for (int g = 0; g <= NG_MAX; g++) { R->gA[g] = R->gB[g] = 0; R->sentA_g[g] = R->sentB_g[g] = -1; R->xseq[g] = 0; }
    R->sentA_host = -1;
    R->hseq = R->gseq = 0; R->g1_raw_next = R->host_raw_next = 0;
    memset(R->hostH, 0, sizeof R->hostH); memset(R->gH, 0, sizeof R->gH);
    memset(R->hmap, 0, sizeof R->hmap); memset(R->p3h, 0, sizeof R->p3h);
    R->stallB = -1; R->stallT = R->now_ms; R->stall_logs = 0; R->stall_last = -1000000;
}
static void relay_init(Relay *R, void *ud, void (*emit)(void *, int, const uint8_t *, uint32_t), void (*logf)(void *, const char *, ...)) {
    memset(R, 0, sizeof *R); g_rl_oom = 0; R->ud = ud; R->emit = emit; R->logf = logf; cur_hub_init(&R->cur, CUR_LIM_DEFAULT);
    for (int g = 2; g <= NG_MAX; g++) { R->gin[g].maxf = XG_MAX_FRAME; R->gin[g].strict = 1; }
    relay_battle_reset(R);
}
// stage 18: release every heap buffer the relay owns (before relay_init is run again for the next session of the same process; relay_init itself memsets and would leak them)
static void relay_free(Relay *R) {
    rb_free(&R->host_out.b); for (int g = 0; g <= NG_MAX; g++) { rb_free(&R->gin[g].b); rb_free(&R->ghold[g]); pb_free(&R->rd_frame[g]); }
    rb_free(&R->c_hello); rb_free(&R->c_where); rb_free(&R->c_rules); rb_free(&R->c_plan);
    ow_free(&R->own);
}
// development switch only: send the held-back Pong replies that are due (called by the glue's loop; cheap)
static void r_emit(Relay *R, int sink, const uint8_t *f, uint32_t n);
#ifdef ZAR_DEV
static void relay_dbg_flush(Relay *R) {
    int64_t now = lat_now();
    for (int g = 2; g <= NG_MAX; g++) for (int q = 0; q < 4; q++) if (R->dpong[g][q].used && now >= R->dpong[g][q].due) { R->dpong[g][q].used = 0; r_emit(R, g, R->dpong[g][q].f, 9); }
}
#endif
// the money-sharing switch (plan3.h) is on exactly while an extra guest is joined; one log line per change
static void r_share_note(Relay *R, const char *why) {
    int on = r_anyx(R);
    if (on == R->sh_on) return;
    R->sh_on = on;
    if (on) RLOG(R, "SHARE OFF (%s): three or more players, the game's two-player money sharing is switched off: no `gift` / `gtook` / `gmoney` line reaches any game, the host game's record of the guest's money is kept invalid, guests keep their own money at Start", why);
    else RLOG(R, "SHARE ON again (%s): no extra guest is left, the game's two-player money sharing works as in the unmodified game from the next edit on (host gift total seen this phase %lld)", why, (long long)R->sh_gift);
}
// host<->G1 socket went away: forget the session (caller also drops every extra guest and resets the HostIO)
static void relay_s1_reset(Relay *R) {
    fa_reset(&R->host_out); fa_reset(&R->gin[1]);
    for (int g = 1; g <= NG_MAX; g++) { cur_hub_leave(&R->cur, g); cur_hub_dest_reset(&R->cur, g); }
    R->c_hello.len = R->c_where.len = R->c_rules.len = R->c_plan.len = 0;
    R->have_hello = R->have_where = R->have_rules = R->have_plan = 0;
    for (int g = 2; g <= NG_MAX; g++) { R->joined[g] = 0; R->live[g] = 0; R->gholding[g] = 0; R->ghold[g].len = 0; }
    R->sh_gift = 0; r_share_note(R, "session ended");
    R->merge = R->rx_eng = R->tx_eng = 0;
    pm_reset(&R->pm); R->pl_host_ack = 0; for (int g = 0; g <= NG_MAX; g++) { R->rd_flag[g] = 0; R->xlo_valid[g] = 0; R->xlo_mask[g] = 0; R->x_has_money[g] = 0; }
    ow_reset(&R->own);
    R->rd_sent = R->g1_ready_obs = 0; memset(&R->fz, 0, sizeof R->fz);
    relay_battle_reset(R);
}

static void r_dump(Relay *R, const char *tag, const uint8_t *f, uint32_t n);
static void r_emit(Relay *R, int sink, const uint8_t *f, uint32_t n) {
    if (R->dumpf) { char t[48]; snprintf(t, sizeof t, sink == 0 ? "relay->HOST game (after rewriting)" : sink == 1 ? "relay->G1 (after rewriting)" : "relay->G%d (after rewriting)", sink); r_dump(R, t, f, n); }
    if (sink >= 2 && sink <= NG_MAX && R->gholding[sink]) {
        if (R->ghold[sink].len + n + 4 > (4u << 20)) { R->reject[sink] = 1; return; }
        uint8_t h[4]; wr32(h, n); rb_add(&R->ghold[sink], h, 4); rb_add(&R->ghold[sink], f, n); return;
    }
    if (R->emit) R->emit(R->ud, sink, f, n);
}
static void r_g_release(Relay *R, int g) {
    if (!R->gholding[g]) return;
    R->gholding[g] = 0;
    size_t p = 0, k = 0;
    while (p + 4 <= R->ghold[g].len) { uint32_t n = rd32(R->ghold[g].p + p); if (R->emit) R->emit(R->ud, g, R->ghold[g].p + p + 4, n); p += 4 + (size_t)n; k++; }
    R->ghold[g].len = 0;
    RLOG(R, "G%d released: both host paths engaged, %zu withheld frame(s) (incl. Start) delivered to G%d", g, k, g);
}
// called by the host hook layer whenever rx_eng/tx_eng may have changed
static void relay_modes_changed(Relay *R) { if (R->rx_eng && R->tx_eng) for (int g = 2; g <= NG_MAX; g++) if (R->gholding[g]) r_g_release(R, g); }

// =====================================================================================
// planning (ZAR_PLAN3). Everything below is dormant unless plan3_on_fn(R) (negotiated) and an extra guest is joined.
// =====================================================================================
// negotiation (pure): host ZAR_PLAN3=1 and every present guest (guest 1 always, extra guests once joined: bit g of jm) announced plan3 with the same tag
static int plan3neg_decide_m(const P3Neg *N, unsigned jm, char *why, size_t wn) {
    if (!N->host_plan) { if (why) snprintf(why, wn, "host has ZAR_PLAN3 off"); return 0; }
    for (int i = 1; i <= NG_MAX; i++) {
        if (i > 1 && !(jm >> i & 1)) continue;
        const P3Peer *p = &N->g[i];
        if (!p->present) { if (why) snprintf(why, wn, "guest %d sent no hello on the control channel (yet)", i); return 0; }
        if (!p->plan) { if (why) snprintf(why, wn, "guest %d has ZAR_PLAN3 off / older DLL", i); return 0; }
        if (p->tag != N->tag) { if (why) snprintf(why, wn, "guest %d runs a different build tag", i); return 0; }
    }
    if (why) snprintf(why, wn, "host and the connected guests agree"); return 1;
}
static int plan3neg_decide(const P3Neg *N, int g2_joined, char *why, size_t wn) { return plan3neg_decide_m(N, g2_joined ? 4u : 0u, why, wn); }
static int plan3_on_fn(const Relay *R) { return R->neg ? plan3neg_decide_m(R->neg, r_jmask(R), NULL, 0) : R->plan3_ok; }
static void r_to_g1(Relay *R, const uint8_t *f, uint32_t n);
static int p3neg_decide_m(const P3Neg *N, int s1_up, unsigned jm, char *why, size_t wn);
static int plan_wanted(const Relay *R) { return plan3_on_fn(R) && r_anyx_ok(R); }
static int plan_skewed(const Relay *R) { return R->pm.inited && R->pm.next != R->pm.last_orig[1] + 1; }
static void r_dump(Relay *R, const char *tag, const uint8_t *f, uint32_t n) {
    if (R->dumpf && n >= 1 && (f[0] == K_PLAN || f[0] == K_PLAN_EDIT || f[0] == K_PLAN_WANT || f[0] == K_START || f[0] == K_P3_LOADOUT)) R->dumpf(R->ud, tag, f, n);
}
// ---- pool3 prediction (the host decides the extra guests' loadout frame BEFORE the pool3 latch runs inside Start) ----
static int relay_pool3_pred(const Relay *R) {
    if (R->p3_on) return 1;
    if (R->neg) { char why[200]; return p3neg_decide_m(R->neg, 1, r_jmask(R), why, sizeof why); }
    return R->p3_pred;
}
// Decision frozen at the host's Start. Two events belong to one Start and each may come first (the host game sends the Start frame from link_pump, which
// can run before OR after it enters FUN_1402e62b0): ev 1 = the Start frame was seen in the host's outgoing stream, ev 2 = the host's Start function was entered.
// An event of a kind already seen for the current decision begins a new decision.
static void r_fz_event(Relay *R, int ev) {
    int bit = ev == 1 ? 1 : 2;
    if (R->fz.state & bit) { R->fz.state = 0; R->fz.valid = 0; }
    if (!R->fz.valid) {
        int frame_ok = plan3_on_fn(R) && r_anyx_ok(R) && R->rx_eng && R->tx_eng;
        int pred = relay_pool3_pred(R);
        R->fz.frame_ok = frame_ok; R->fz.maxidx = r_maxjoined(R);
        memset(R->fz.mode, 0, sizeof R->fz.mode); memset(R->fz.lv, 0, sizeof R->fz.lv);
        char b[600]; int k = 0;
        for (int g = 2; g <= NG_MAX; g++) {
            int lbad = -1, lo_ok = !R->xlo_valid[g] || p3_lv_check(R->xlo[g], PL_ALL_ITEMS, &lbad);      // mod 21.1: the last gate before the values go to every machine (host pools + the LOADOUT frame)
            if (!lo_ok) { R->n_lo_refused[g]++; R->xlo_valid[g] = 0; R->xlo_mask[g] = 0; if (R->joined[g]) RLOG(R, "PLAN3 WARN G%d LOADOUT REFUSED at Start: item %d has level %lld, outside 0..%d: its pool is a copy of the Guest seat", g, lbad, (long long)R->xlo[g][lbad], P3_LV_MAX); }
            R->fz.mode[g] = frame_ok && pred && R->joined[g] && !R->reject[g] && R->xlo_valid[g];
            if (R->fz.mode[g]) { memcpy(R->fz.lv[g], R->xlo[g], sizeof R->fz.lv[g]); k += snprintf(b + k, sizeof b - k, "%sg%d{", k ? " " : "", g); for (int i = 0; i < PL_N && k < 560; i++) k += snprintf(b + k, sizeof b - k, "%s%d=%lld", i ? "," : "", i, (long long)R->fz.lv[g][i]); k += snprintf(b + k, sizeof b - k, "}"); }
        }
        if (!k) b[0] = 0;
        R->fz.valid = 1;
        int nm = 0; for (int g = 2; g <= NG_MAX; g++) nm += R->fz.mode[g];
        RLOG(R, "PLAN3 G2 loadout at Start: decided %s [plan3=%d joined_mask=0x%x engaged=%d/%d pool3_pred=%d frame to guests=%s maxidx=%d] levels{%s}",
             nm ? "extra guests' loadouts = levels (their pools are built from them on every machine)" : "none: copy the Guest seat",
             plan3_on_fn(R), r_jmask(R), R->rx_eng, R->tx_eng, pred, frame_ok ? "yes" : "no", R->fz.maxidx, b);
    }
    R->fz.state |= bit;
}
// host DLL entry (called from the host's Start hook, under the relay lock): returns the frozen decision (frame_ok); fills `lo` (maxidx, mode[], lv[][])
static int relay_fz_take(Relay *R, P3Lo *lo) {
    r_fz_event(R, 2);
    memset(lo, 0, sizeof *lo); lo->maxidx = R->fz.maxidx;
    for (int g = 2; g <= NG_MAX; g++) { lo->mode[g] = R->fz.mode[g]; memcpy(lo->lv[g], R->fz.lv[g], sizeof lo->lv[g]); }
    return R->fz.frame_ok;
}
static void r_emit_loadout(Relay *R) {
    uint8_t f[3 + (NG_MAX - 1) * P3_LO_ENT]; P3Lo lo; memset(&lo, 0, sizeof lo); lo.maxidx = R->fz.maxidx < 1 ? 1 : R->fz.maxidx;
    for (int g = 2; g <= NG_MAX; g++) { lo.mode[g] = R->fz.mode[g]; memcpy(lo.lv[g], R->fz.lv[g], sizeof lo.lv[g]); }
    uint32_t n = p3lo_build(f, &lo);
    r_emit(R, SINK_G1, f, n);
    for (int g = 2; g <= NG_MAX; g++) if (R->joined[g]) r_emit(R, g, f, n);
    RLOG(R, "PLAN3 LOADOUT frame (pools host..g%d) placed in-stream ahead of Start for guest 1 and every joined extra guest (mask 0x%x)", lo.maxidx, r_jmask(R));
}
// the planning paths just engaged: start the counter map, take over Ready gating (retract a Ready the host saw in passthrough)
static void r_plan_ensure(Relay *R) {
    if (R->pm.inited) return;
    pm_init(&R->pm, R->pm.last_orig[1], R->pl_host_ack);
    RLOG(R, "PLAN3 edit-counter map started: next merged id=%u (G1 identity region <= %u, host ack seen %u)", R->pm.next, R->pm.base_g1, R->pl_host_ack);
}
static void r_plan_engaged(Relay *R) {
    r_plan_ensure(R);
    if (R->g1_ready_obs && R->rd_frame[1].len >= 18) {
        R->rd_flag[1] = 1; R->rd_sent = 0;
        PBuf t = {0}; pb_add(&t, R->rd_frame[1].p, R->rd_frame[1].len); t.p[17] = 0;
        r_emit(R, SINK_HOST, t.p, (uint32_t)t.len); pb_free(&t);
        RLOG(R, "PLAN3 READY: guest 1 was already ready (seen in passthrough); the host game is told it is NOT ready until every joined extra guest is ready too");
    }
}
static void r_plan_disengaged(Relay *R) { pm_reset(&R->pm); RLOG(R, "PLAN3: planning paths back to PASSTHROUGH (edit counters in identity)"); }

// ownership filter of one guest edit (own3.h): returns the text to forward (flt's buffer; NULL when nothing is left) and its length in *bl; counts and logs what was dropped
static const uint8_t *r_own_edit(Relay *R, unsigned g, uint32_t merged, const uint8_t *t, uint32_t n, PBuf *flt, uint32_t *bl) {
    OwEdit oe; ow_edit(&R->own, g, merged, t, n, 1, flt, &oe);
    if (flt->len != (size_t)oe.kept) { RLOG(R, "PLAN3 OWN g%u: out of memory while filtering an edit: its text is NOT forwarded (only its counter, so the guest still gets its ack)", g); *bl = 0; return NULL; }
    uint64_t tot = 0; for (int k = 0; k < 4; k++) { R->own.n_drop[g][k] += oe.n_drop[k]; tot += R->own.n_drop[g][k]; }
    if (oe.n_drop[0] + oe.n_drop[1] + oe.n_drop[2] + oe.n_drop[3] && rl_should_log(tot))
        RLOG(R, "PLAN3 OWN WARN g%u edit: dropped %d diff line(s) before the host game saw them (removal of a line another guest owns: %d, of a line the host owns or that is unknown: %d, malformed or oversized: %d, beyond %u lines: %d); first: \"%s\"; kept +%d/-%d (%llu dropped from g%u so far)",
             g, oe.n_drop[0] + oe.n_drop[1] + oe.n_drop[2] + oe.n_drop[3], oe.n_drop[0], oe.n_drop[1], oe.n_drop[2], OW_DIFF_MAX, oe.n_drop[3], oe.first, oe.n_add, oe.n_del, (unsigned long long)tot, g);
    *bl = (uint32_t)flt->len; return flt->p;
}
// guest edit -> host game: merged counter; an extra guest's loadout/money lines are kept away from the game and remembered here
static void r_plan_edit(Relay *R, unsigned g, const uint8_t *f, uint32_t n) {
    PlanFr p; int ex = g >= 2;
    if (g < 1 || g > NG_MAX) return;
    if (!plan_parse(f, n, &p)) {
        RLOG(R, "PLAN3 EDIT g%u: Plan_Edit (%u bytes) does not parse as [counter][0][key][flag][text]: %s", g, n, g == 1 ? "forwarded unchanged" : "dropped");
        if (g == 1) r_emit(R, SINK_HOST, f, n); else R->n_pl_dropped++;
        return;
    }
    r_plan_ensure(R);
    PlanLines pl; PBuf txt = {0}, out = {0};
    plan_text_scan(p.text, p.tlen, ex, ex ? &txt : NULL, &pl);
    uint32_t merged = pm_add(&R->pm, g, p.a);
    R->n_pl_edit[g]++;
    char note[260]; note[0] = 0;
    const uint8_t *bt; uint32_t bl;
    if (ex) {
        int lv_bad = -1, refuse = pl.n_bad_item || (pl.mask && !p3_lv_check(pl.lv, pl.mask, &lv_bad));      // mod 21.1: levels outside 0..P3_LV_MAX are never taken (plan3.h)
        if (refuse) {
            R->n_lo_refused[g]++; R->xlo_valid[g] = 0; R->xlo_mask[g] = 0;
            char why[120]; if (pl.n_bad_item) snprintf(why, sizeof why, "%d item line(s) could not be read (digits, index outside 0..%d, extra words)", pl.n_bad_item, PL_N - 1); else snprintf(why, sizeof why, "item %d has level %lld, outside 0..%d", lv_bad, (long long)pl.lv[lv_bad], P3_LV_MAX);
            if (rl_should_log(R->n_lo_refused[g])) RLOG(R, "PLAN3 WARN G%u LOADOUT REFUSED: %s: this guest's loadout is not used (its pool is a copy of the Guest seat, as when it sent none); its next valid loadout is accepted again (%llu refused so far)", g, why, (unsigned long long)R->n_lo_refused[g]);
            snprintf(note, sizeof note, "; PLAN3 G%u loadout REFUSED", g);
        } else if (pl.mask == PL_ALL_ITEMS) {
            int changed = !R->xlo_valid[g] || memcmp(R->xlo[g], pl.lv, sizeof R->xlo[g]);
            memcpy(R->xlo[g], pl.lv, sizeof R->xlo[g]); R->xlo_mask[g] = PL_ALL_ITEMS; R->xlo_valid[g] = 1;
            if (changed) { int k = 0; char b[300]; b[0] = 0; for (int i = 0; i < PL_N; i++) if (pl.lv[i]) k += snprintf(b + k, sizeof b - k, "%s%d=%lld", k ? "," : "", i, (long long)pl.lv[i]);
                snprintf(note, sizeof note, "; PLAN3 G%u LOADOUT captured (changed): nonzero levels {%s}", g, b); }
        } else if (pl.mask) snprintf(note, sizeof note, "; G%u loadout lines incomplete (%d of %d): %s", g, pl.n_item, PL_N, R->xlo_valid[g] ? "applied to the known loadout" : "ignored");
        if (pl.mask && pl.mask != PL_ALL_ITEMS && R->xlo_valid[g]) for (int i = 0; i < PL_N; i++) if (pl.mask >> i & 1) R->xlo[g][i] = pl.lv[i];
        if (pl.has_money) {
            if (p3_money_ok(pl.money)) { R->x_money[g] = pl.money; R->x_has_money[g] = 1; }
            else { R->n_money_refused[g]++; R->x_has_money[g] = 0; if (rl_should_log(R->n_money_refused[g])) RLOG(R, "PLAN3 WARN G%u money value %lld refused (not a finite, non-negative float): ignored (%llu refused so far)", g, (long long)pl.money, (unsigned long long)R->n_money_refused[g]); }
        }
        bt = txt.p; bl = (uint32_t)txt.len;
    } else {
        bt = p.text; bl = p.tlen;
    }
    PBuf shb = {0};
    if (r_anyx(R)) {      // money sharing is switched off (plan3.h): the host game never sees a guest's money / gift / gmoney line, nor a gtook it did not earn; the money itself is kept here for every guest
        if (!ex && pl.has_money) { if (p3_money_ok(pl.money)) { R->x_money[g] = pl.money; R->x_has_money[g] = 1; } else { R->n_money_refused[g]++; R->x_has_money[g] = 0; } }
        ShStat ss; int r = plan_share_apply(bt, bl, SH_TO_HOST, g == 1 ? R->sh_gift : 0, &shb, &ss);
        if (r < 0) { RLOG(R, "SHARE WARN g%u edit: out of memory while removing the share lines: its text is NOT forwarded (only its counter, so the guest still gets its ack)", g); bt = NULL; bl = 0; }
        else if (r > 0) { bt = shb.p; bl = (uint32_t)shb.len; }
        if (r) { R->n_sh_edit += (uint64_t)ss.n_drop;
            if (rl_should_log(R->n_sh_edit)) RLOG(R, "SHARE g%u edit: %d share line(s) removed before the host game saw them (money %d, gift %d, gtook %d of which %d passed as an acknowledgement of the host's own gift, gmoney %d; %llu so far)", g, ss.n_drop, ss.n_money, ss.n_gift, ss.n_gtook, ss.n_pass, ss.n_gmoney, (unsigned long long)R->n_sh_edit); }
    }
    PBuf flt = {0};
    if (ex || r_anyx(R)) bt = r_own_edit(R, g, merged, bt, bl, &flt, &bl);      // ownership: a guest may remove only what it placed (own3.h); with no extra guest joined guest 1's text is not looked at
    plan_build(&out, K_PLAN_EDIT, merged, p.b, p.key, p.klen, p.flag, bt, bl);
    RLOG(R, "PLAN3 EDIT g%u orig_counter=%u -> merged=%u (text %u -> %zu bytes; item lines %d, money %d, diff +%d/-%d lines, stripped %d)%s", g, p.a, merged, p.tlen, ex ? txt.len : (size_t)p.tlen,
         pl.n_item, pl.n_money, pl.n_diff_add, pl.n_diff_del, pl.stripped, note);
    if (pl.n_gitem || pl.n_gmoney) RLOG(R, "PLAN3 WARN g%u Plan_Edit text carries %d gitem / %d gmoney line(s) (not expected from a client)", g, pl.n_gitem, pl.n_gmoney);
    r_emit(R, SINK_HOST, out.p, (uint32_t)out.len);
    pb_free(&txt); pb_free(&out); pb_free(&flt); pb_free(&shb);
}
// host Plan -> every guest, ack translated per recipient, refusal attributed to the guest(s) that had an edit in the batch
static void r_share_gift(Relay *R, const PlanFr *p) {      // remembers the largest `gift` total the host game sent this phase BEFORE the switch went on (the only gtook guest 1 may still acknowledge, plan3.h)
    if (R->sh_on) return;      // a gift line that shows up while the switch is on was not given to anybody: never acknowledgeable
    ShStat st; plan_share_off(p->text, p->tlen, SH_START, 0, NULL, &st);
    if (st.has_gift && st.gift > R->sh_gift) R->sh_gift = st.gift;
}
static void r_plan_to_guest(Relay *R, int sink, const PlanFr *p, uint32_t ack, uint8_t flag) {
    PBuf o = {0}; plan_build(&o, K_PLAN, p->a, ack, p->key, p->klen, flag, p->text, p->tlen);
    r_emit(R, sink, o.p, (uint32_t)o.len); pb_free(&o);
}
// host Plan -> guest sink with the money sharing switched off (plan3.h): no gift / gtook / gmoney line, the host's `money` shown as SH_NO_CASH (the partner's money, which the guest game uses only for sharing)
static void r_plan_scrubbed(Relay *R, int sink, const PlanFr *p, uint32_t ack, uint8_t flag) {
    PBuf sb = {0}; ShStat ss; int r = plan_share_apply(p->text, p->tlen, SH_TO_GUEST, 0, &sb, &ss);
    if (r < 0) { pb_free(&sb); RLOG(R, "SHARE WARN: out of memory while removing the share lines of the Plan for G%d: this Plan is NOT sent to it (the next one is)", sink); return; }
    if (r > 0) {
        PlanFr q = *p; q.text = sb.p; q.tlen = (uint32_t)sb.len;
        R->n_sh_plan += (uint64_t)(ss.n_drop + ss.n_rep);
        if (rl_should_log(R->n_sh_plan)) RLOG(R, "SHARE Plan -> G%d: %d share line(s) removed, %d money line(s) shown as the partner's \"no cash\" (gift %d, gtook %d, gmoney %d; %llu so far)", sink, ss.n_drop, ss.n_rep, ss.n_gift, ss.n_gtook, ss.n_gmoney, (unsigned long long)R->n_sh_plan);
        r_plan_to_guest(R, sink, &q, ack, flag);
    } else r_plan_to_guest(R, sink, p, ack, flag);
    pb_free(&sb);
}
// host Plan -> guest sink as ITS view (own3.h): its own guest-seat lines stay g , every other guest's become p  (same length), then the money-sharing switch (above); the acks and the rest of the frame are untouched.
// With no extra guest joined the Plan goes out byte for byte as the host game wrote it.
static void r_plan_view(Relay *R, int sink, const PlanFr *p, uint32_t ack, uint8_t flag) {
    if (!r_anyx(R)) { r_plan_to_guest(R, sink, p, ack, flag); return; }
    PBuf v = {0}; int ch = ow_rewrite(&R->own, p->text, p->tlen, sink, &v);
    if (v.len != p->tlen) { pb_free(&v); RLOG(R, "PLAN3 OWN WARN: out of memory while rewriting the Plan for G%d: this Plan is NOT sent to it (the next one is)", sink); return; }
    PlanFr q = *p; q.text = v.p ? v.p : p->text;
    if (ch) R->own.n_rewritten += (uint64_t)ch;
    r_plan_scrubbed(R, sink, &q, ack, flag); pb_free(&v);
}
static void r_plan_from_host(Relay *R, const uint8_t *f, uint32_t n) {
    PlanFr p;
    if (!plan_parse(f, n, &p)) {
        RLOG(R, "PLAN3 host Plan (%u bytes) does not parse: forwarded unchanged to every guest (acks NOT translated)", n);
        r_to_g1(R, f, n); for (int g = 2; g <= NG_MAX; g++) if (R->joined[g]) r_emit(R, g, f, n); return;
    }
    r_plan_ensure(R);
    uint32_t A = p.b, prev = R->pm.prev_ack; if (A < prev) { RLOG(R, "PLAN3 host ack went backwards (%u -> %u): host plan state was reset", prev, A); prev = 0; ow_pend_clear(&R->own); }
    if (r_anyx(R)) ow_apply(&R->own, p.text, p.tlen, A, 0);      // who owns which guest-seat line, from this Plan (own3.h)
    PlanLines pl; plan_text_scan(p.text, p.tlen, 0, NULL, &pl);
    if (pl.n_gitem) RLOG(R, "PLAN3 WARN host Plan carries %d gitem line(s): not expected [decompiled coop_plan_send]; guests' loadouts could be overwritten", pl.n_gitem);      // (`gmoney` is normal: the host's record of the guest's money, v0.44.0; removed for the guests while an extra guest is joined)
    uint32_t ack[NG_MAX + 1]; uint8_t fl[NG_MAX + 1]; int anyfl = 0;
    for (int g = 1; g <= NG_MAX; g++) {
        if (g > 1 && !R->joined[g]) { ack[g] = 0; fl[g] = 0; continue; }
        ack[g] = pm_translate(&R->pm, (unsigned)g, A); fl[g] = p.flag && pm_in_batch(&R->pm, (unsigned)g, prev, A); anyfl |= fl[g];
    }
    R->n_pl_plan++; if (p.flag) R->n_pl_refused++;
    {   char ex[200]; int k = 0; for (int g = 3; g <= NG_MAX; g++) if (R->joined[g]) k += snprintf(ex + k, sizeof ex - k, " g%d ack=%u (flag %u)", g, ack[g], fl[g]); ex[k] = 0;
        RLOG(R, "PLAN3 PLAN rev=%u host_ack=%u (batch %u..%u) -> g1 ack=%u g2 ack=%u%s; refused flag raw=%u -> g1=%u g2=%u%s", p.a, A, prev + 1, A, ack[1], ack[2], ex, p.flag, fl[1], fl[2],
             p.flag && !anyfl ? " (no edit of any guest in the batch)" : ""); }
    if (p.flag) { char ex[100]; int k = 0; for (int g = 1; g <= NG_MAX; g++) if (fl[g]) k += snprintf(ex + k, sizeof ex - k, "g%d ", g); ex[k] = 0;
        RLOG(R, "PLAN3 REFUSAL: the host game refused an edit in the batch (%u..%u]; guest(s) flagged: %s", prev, A, k ? ex : "none"); }
    r_plan_view(R, SINK_G1, &p, ack[1], fl[1]);
    for (int g = 2; g <= NG_MAX; g++) if (R->joined[g]) r_plan_view(R, g, &p, ack[g], fl[g]);
    R->pm.prev_ack = A; R->pl_host_ack = A;
}
static void r_send_plan_gx(Relay *R, int g) {     // cached Plan -> extra guest g (join, Plan_Want): same translation, never a refusal flag
    PlanFr p;
    if (plan3_on_fn(R) && R->have_plan && plan_parse(R->c_plan.p, (uint32_t)R->c_plan.len, &p)) {
        uint32_t ack = R->pm.inited ? pm_translate(&R->pm, (unsigned)g, p.b) : 0;
        RLOG(R, "PLAN3 cached Plan (rev=%u host_ack=%u) -> G%d with ack=%u, refused flag cleared", p.a, p.b, g, ack);
        if (r_anyx(R)) ow_apply(&R->own, p.text, p.tlen, p.b, 0);      // the table must describe THIS Plan (idempotent when it is the one the table was built from)
        r_plan_view(R, g, &p, ack, 0);
    } else if (R->have_plan) {
        if (plan_parse(R->c_plan.p, (uint32_t)R->c_plan.len, &p)) r_plan_scrubbed(R, g, &p, p.b, p.flag);      // no planning paths: the cached Plan as the host sent it, only the money-sharing switch applied
        else r_emit(R, g, R->c_plan.p, (uint32_t)R->c_plan.len);
    }
}
// ---- Ready gating: the host game must see the (single) Guest seat ready only when EVERY connected guest is ----
static int r_all_ready(const Relay *R) { if (!R->rd_flag[1]) return 0; for (int g = 2; g <= NG_MAX; g++) if (R->joined[g] && !R->rd_flag[g]) return 0; return 1; }
static int r_first_unready(const Relay *R) { if (!R->rd_flag[1]) return 1; for (int g = 2; g <= NG_MAX; g++) if (R->joined[g] && !R->rd_flag[g]) return g; return 0; }
static void relay_gx_reset(Relay *R, int g) {   // new / lost connection of extra guest g. A running merged battle keeps its renumbering (merge stays) but g stops gating.
    int was_joined = R->joined[g];
    cur_hub_leave(&R->cur, g); cur_hub_dest_reset(&R->cur, g);
    fa_reset(&R->gin[g]); R->joined[g] = 0; R->reject[g] = 0; R->sentA_g[g] = R->sentB_g[g] = -1; r_share_note(R, "extra guest left");
    if (R->live[g]) RLOG(R, "G%d LOST during a merged battle: its seal no longer gates anyone, its frames are no longer spliced; renumbering continues until the paths can return to passthrough", g);
    R->live[g] = 0; R->gholding[g] = 0; R->ghold[g].len = 0;
    // forget g's planning state; a held guest-1 Ready must not block the host for ever
    R->rd_flag[g] = 0; R->rd_frame[g].len = 0; R->xlo_valid[g] = 0; R->xlo_mask[g] = 0; R->x_has_money[g] = 0;
    // placements of the guest that left: with other extra guests still joined they belong to nobody (every remaining guest sees them as the partner's, the host game still counts them as guest-seat);
    // with none left the session is a plain two-player one again and every guest-seat line is guest 1's, as in the unmodified game
    if (r_anyx(R)) ow_owner_left(&R->own, g); else ow_reset(&R->own);
    if (was_joined && R->rd_flag[1] && !R->rd_sent && R->rx_eng && R->rd_frame[1].len >= 18 && r_all_ready(R)) {
        r_emit(R, SINK_HOST, R->rd_frame[1].p, (uint32_t)R->rd_frame[1].len); R->rd_sent = 1;
        RLOG(R, "PLAN3 READY: G%d is gone and every remaining guest is ready: guest 1's held Ready is released to the host game", g);
    }
}
static void relay_g2_reset(Relay *R) { relay_gx_reset(R, 2); }
static void r_ready(Relay *R, unsigned g, const uint8_t *f, uint32_t n) {
    if (g < 1 || g > NG_MAX) return;
    if (n < 18) { RLOG(R, "PLAN3 READY g%u: malformed Ready (%u bytes): %s", g, n, g == 1 ? "forwarded unchanged" : "dropped"); if (g == 1) r_emit(R, SINK_HOST, f, n); return; }
    int fl = f[17] != 0;
    R->rd_flag[g] = fl; R->rd_frame[g].len = 0; pb_add(&R->rd_frame[g], f, n);
    if (fl) {
        if (r_all_ready(R)) {
            if (!R->rd_sent) { r_emit(R, SINK_HOST, R->rd_frame[1].p, (uint32_t)R->rd_frame[1].len); R->rd_sent = 1;
                RLOG(R, "PLAN3 READY: guest %u is ready and the other guest(s) already are: the host game now sees the Guest seat READY (guest 1's Ready frame)", g); }
            else RLOG(R, "PLAN3 READY: guest %u ready again (the host game already sees the Guest seat ready)", g);
        } else RLOG(R, "PLAN3 READY: guest %u is ready; HELD until guest %d is ready too (the host game still sees the Guest seat NOT ready)", g, r_first_unready(R));
    } else {
        if (R->rd_sent) { r_emit(R, SINK_HOST, f, n); R->rd_sent = 0; RLOG(R, "PLAN3 READY: guest %u is NOT ready any more: un-ready passed on, the host game sees the Guest seat not ready", g); }
        else RLOG(R, "PLAN3 READY: guest %u is not ready (the host game never saw the Guest seat ready: nothing to pass on)", g);
    }
}

// ---- seals ----
static void r_send_seal_gx(Relay *R, int g) {
    if (!R->joined[g]) return;
    int64_t A = r_min_gate(R, g, NULL);
    if (A < R->sentA_g[g]) { RLOG(R, "SEAL_G%d would go backwards (A=%lld sent=%lld hostA=%lld g1A=%lld): suppressed", g, (long long)A, (long long)R->sentA_g[g], (long long)R->hostA, (long long)R->gA[1]); return; }
    if (A == R->sentA_g[g] && R->hostB == R->sentB_g[g]) return;
    uint8_t f[17]; f[0] = K_SEAL; wr64(f + 1, (uint64_t)A); wr64(f + 9, (uint64_t)R->hostB);
    R->sentA_g[g] = A; R->sentB_g[g] = R->hostB; R->n_seal_out++;
    if (rl_should_log(R->n_seal_out))
        RLOG(R, "SEAL_G%d #%llu A=%lld (hostA=%lld g1A=%lld) B=%lld", g, (unsigned long long)R->n_seal_out, (long long)A, (long long)R->hostA, (long long)R->gA[1], (long long)R->hostB);
    r_emit(R, g, f, 17);
}
static void r_send_seals_x(Relay *R) { for (int g = 2; g <= NG_MAX; g++) r_send_seal_gx(R, g); }
// merged Seal for the host game: A = min(G1 A, every live extra guest's A). Never lowered below what was already sent.
static void r_seal_to_host(Relay *R) {
    int64_t A = r_min_gate(R, 0, NULL);
    if (A < R->sentA_host) A = R->sentA_host;
    R->sentA_host = A; R->n_seal_host++;
    uint8_t f[17]; f[0] = K_SEAL; wr64(f + 1, (uint64_t)A); wr64(f + 9, (uint64_t)R->gB[1]);
    if (rl_should_log(R->n_seal_host)) RLOG(R, "SEAL_HOST #%llu A=%lld (g1A=%lld g2A=%lld gate=%d) B=%lld", (unsigned long long)R->n_seal_host, (long long)A, (long long)R->gA[1], (long long)R->gA[2], r_anylive(R), (long long)R->gB[1]);
    r_emit(R, SINK_HOST, f, 17);
}
static void r_seal_to_g1(Relay *R) {
    int64_t A = r_min_gate(R, 1, NULL);
    if (A < R->sentA_g[1]) A = R->sentA_g[1];
    R->sentA_g[1] = A; R->n_seal_g1++;
    uint8_t f[17]; f[0] = K_SEAL; wr64(f + 1, (uint64_t)A); wr64(f + 9, (uint64_t)R->hostB);
    if (rl_should_log(R->n_seal_g1)) RLOG(R, "SEAL_G1 #%llu A=%lld (hostA=%lld g2A=%lld gate=%d) B=%lld", (unsigned long long)R->n_seal_g1, (long long)A, (long long)R->hostA, (long long)R->gA[2], r_anylive(R), (long long)R->hostB);
    r_emit(R, SINK_G1, f, 17);
}

// ---- Cmd emitters ----
static int cmd_ok(const uint8_t *f, uint32_t n) { return n >= 17 && (uint64_t)rd32(f + 13) + 17 <= n; }

// renumber a Cmd for extra guest g (one running counter); foreign = another guest's origin (bit 31 + ORIGIN frame)
static void r_emit_cmd_gx(Relay *R, int g, const uint8_t *f, uint32_t n, int foreign, unsigned gidx) {
    uint8_t *t = (uint8_t *)malloc(n); if (!t) { g_rl_oom++; return; }
    uint32_t oseq = rd32(f + 9), nseq = R->xseq[g]++;
    if (foreign) { uint8_t o[6]; o[0] = K_ORIGIN; o[1] = (uint8_t)gidx; wr32(o + 2, oseq); r_emit(R, g, o, 6); }
    memcpy(t, f, n);
    wr32(t + 9, nseq | (foreign ? FOREIGN_BIT : 0));
    RLOG(R, "CMD_G%d %s tick=%lld orig_seq=%u -> g%d_seq=%u%s len=%u", g, foreign ? "foreign-origin" : "host-origin", (long long)rd64(f + 1), oseq, g, nseq, foreign ? "|bit31" : "", rd32(f + 13));
    r_emit(R, g, t, n); free(t);
}
// Cmd into the host game's merged guest stream
static void r_cmd_to_host(Relay *R, const uint8_t *f, uint32_t n, unsigned gidx) {
    uint8_t *t = (uint8_t *)malloc(n); if (!t) { g_rl_oom++; return; }
    uint32_t oseq = rd32(f + 9), nseq = R->hseq++;
    MapEnt *m = &R->hmap[nseq & 4095]; m->tick = (int64_t)rd64(f + 1); m->mseq = nseq; m->orig = oseq; m->gidx = (uint8_t)gidx; m->used = 1;
    memcpy(t, f, n); wr32(t + 9, nseq);
    RLOG(R, "CMD_HOST g%u-origin tick=%lld orig_seq=%u -> merged_seq=%u len=%u", gidx, (long long)rd64(f + 1), oseq, nseq, rd32(f + 13));
    r_emit(R, SINK_HOST, t, n); free(t);
}
// Cmd into the host->G1 stream: host-origin (foreign=0) or an extra guest's origin (foreign=1: bit 31 + ORIGIN frame)
static void r_cmd_to_g1(Relay *R, const uint8_t *f, uint32_t n, int foreign, unsigned gidx) {
    uint8_t *t = (uint8_t *)malloc(n); if (!t) { g_rl_oom++; return; }
    uint32_t oseq = rd32(f + 9), nseq = R->gseq++;
    if (foreign) { uint8_t o[6]; o[0] = K_ORIGIN; o[1] = (uint8_t)gidx; wr32(o + 2, oseq); r_emit(R, SINK_G1, o, 6); }
    memcpy(t, f, n); wr32(t + 9, nseq | (foreign ? FOREIGN_BIT : 0));
    RLOG(R, "CMD_G1 %s tick=%lld orig_seq=%u -> g1_seq=%u%s len=%u", foreign ? "G2-origin" : "host-origin", (long long)rd64(f + 1), oseq, nseq, foreign ? "|bit31" : "", rd32(f + 13));
    r_emit(R, SINK_G1, t, n); free(t);
}
// lookup used by the host's lockstep_remote_cmd post-hook
static int relay_origin_lookup(Relay *R, int64_t tick, uint32_t mseq, unsigned *gidx, uint32_t *orig) {
    MapEnt *m = &R->hmap[mseq & 4095];
    if (m->used && m->mseq == mseq && m->tick == tick) { *gidx = m->gidx; *orig = m->orig; return 1; }
    return 0;
}

// ---- hash comparison: host vs G1 (HASHCHECK_G1, informational) and host vs each extra guest (HASHCHECK) ----
static void r_hash_check(Relay *R, int64_t tick) {
    HEnt *h = &R->hostH[tick & 255];
    if (!h->valid || h->tick != tick) return;
    for (int g = 1; g <= NG_MAX; g++) {
        HEnt *e = &R->gH[g][tick & 255];
        if (!(e->valid && e->tick == tick && !e->chk)) continue;
        int ok = h->hash == e->hash; e->chk = 1;
        if (g == 1) { if (ok) R->match_g1++; else R->mismatch_g1++; RLOG(R, "HASHCHECK_G1 tick=%lld host=%016llx g1=%016llx %s", (long long)tick, (unsigned long long)h->hash, (unsigned long long)e->hash, ok ? "MATCH" : "MISMATCH"); }
        else { if (ok) R->match++; else R->mismatch++; RLOG(R, "HASHCHECK tick=%lld host=%016llx g%d=%016llx %s", (long long)tick, (unsigned long long)h->hash, g, (unsigned long long)e->hash, ok ? "MATCH" : "MISMATCH"); }
    }
}

// ---- POOLCHECK. Every extra guest's pool P_gk (k >= 2) is outside the game's own hash (which sees the canonical pair P_host, P_g1), so every machine hashes
// each P_gk's 39 stock floats at the ticks the game hashes; guests send {tick,pool,hash} on the control channel; the host DLL compares host / g1 / every live guest here.
// who: 0 host, g = guest g; pool: 2..NG_MAX.
static void relay_p3_note_pool(Relay *R, int who, int pool, int64_t tick, uint64_t hash) {
    if (who < 0 || who > NG_MAX || pool < 2 || pool > NG_MAX) return;
    int ix = (int)(tick & 255);
    if (R->p3h[ix].tick != tick) { memset(&R->p3h[ix], 0, sizeof R->p3h[ix]); R->p3h[ix].tick = tick; }
    R->p3h[ix].h[pool][who] = hash; R->p3h[ix].have[pool][who] = 1;
    if (R->p3h[ix].done[pool]) return;
    int ok = 1; char line[400]; int k = 0;
    for (int w = 0; w <= NG_MAX; w++) {
        if (!(w == 0 || w == 1 || R->live[w])) continue;
        if (!R->p3h[ix].have[pool][w]) return;
        if (R->p3h[ix].h[pool][w] != R->p3h[ix].h[pool][0]) ok = 0;
        k += snprintf(line + k, sizeof line - k, "%s=%016llx ", w == 0 ? "host" : w == 1 ? "g1" : (w == 2 ? "g2" : w == 3 ? "g3" : w == 4 ? "g4" : w == 5 ? "g5" : w == 6 ? "g6" : "g7"), (unsigned long long)R->p3h[ix].h[pool][w]);
    }
    R->p3h[ix].done[pool] = 1;
    if (ok) R->p3_match++; else R->p3_mismatch++;
    RLOG(R, "POOLCHECK pool=g%d tick=%lld %s%s", pool, (long long)tick, line, ok ? "MATCH" : "MISMATCH");
}
static void relay_p3_note(Relay *R, int who, int64_t tick, uint64_t hash) { relay_p3_note_pool(R, who, 2, tick, hash); }   // stage 5-7 shape: P_g2 only

// ---- mode negotiation (pure). Every machine must agree on pool3 on/off; any disagreement => OFF on all machines (stage 4 behaviour).
// returns 1 = ON. s1_up: the host game has a guest-1 connection; jm: bit g set when extra guest g is joined. why: text for the log
static int p3neg_decide_m(const P3Neg *N, int s1_up, unsigned jm, char *why, size_t wn) {
    if (!N->host_want) { snprintf(why, wn, "host has ZAR_POOL3 off"); return 0; }
    if (!N->host_ok) { snprintf(why, wn, "host runtime verification of the game code failed"); return 0; }
    for (int i = 1; i <= NG_MAX; i++) {
        int need = i == 1 ? s1_up : (int)(jm >> i & 1);
        const P3Peer *p = &N->g[i];
        if (!need && !p->present) continue;
        if (!p->present) { snprintf(why, wn, "guest %d is connected to the game but sent no pool3 hello (its ZAR_POOL3 is off or it runs an older DLL)", i); return 0; }
        if (!p->want) { snprintf(why, wn, "guest %d has ZAR_POOL3 off", i); return 0; }
        if (!p->ok) { snprintf(why, wn, "guest %d runtime verification of the game code failed", i); return 0; }
        if (p->tag != N->tag) { snprintf(why, wn, "guest %d runs a different pool3 build (tag %08x vs %08x)", i, p->tag, N->tag); return 0; }
    }
    snprintf(why, wn, "host and %s%s agree", N->g[1].present || s1_up ? "guest 1" : "(no guest 1)", jm || N->g[2].present ? " and the extra guests" : "");
    return 1;
}
static int p3neg_decide(const P3Neg *N, int s1_up, int g2_joined, char *why, size_t wn) { return p3neg_decide_m(N, s1_up, g2_joined ? 4u : 0u, why, wn); }
static int p3neg_peer_ok(const P3Neg *N, int i) { if (i < 1 || i > NG_MAX) return 0; const P3Peer *p = &N->g[i]; return p->present && p->want && p->ok && p->tag == N->tag; }
// control frames (encoders are used by the guest DLL and by tests; every decoder below is strict)
static uint32_t p3_enc_mode(uint8_t *f, int final_, int mode) { f[0] = K_P3_MODE; f[1] = (uint8_t)final_; f[2] = (uint8_t)mode; return 3; }
static uint32_t p3_enc_hash(uint8_t *f, int64_t tick, int pool, uint64_t h) { f[0] = K_P3_HASH; wr64(f + 1, (uint64_t)tick); f[9] = (uint8_t)pool; wr64(f + 10, h); return 18; }
// ---- stall diagnostics: call periodically (any thread holding the relay lock) ----
// mod 21.1: a failed allocation drops data silently (never crash the game); this writes ONE line per session so a resulting desync is explainable
static void r_oom_check(Relay *R) { if (g_rl_oom && !R->oom_logged) { R->oom_logged = 1; RLOG(R, "WARN OUT OF MEMORY: %llu buffer allocation(s) failed since this session began; the data of those calls was DROPPED (the session may desync or stall). Free memory and restart the game. This line is written once per session.", (unsigned long long)g_rl_oom); } }
static void relay_tick(Relay *R, int64_t now_ms) {
    R->now_ms = now_ms; r_oom_check(R);
    if (!R->n_starts || (R->hostB <= 0 && R->hostA <= 0)) return;
    if (now_ms - R->stallT < 2000) return;
    if (R->stall_logs >= 6 || now_ms - R->stall_last < 5000) return;
    int slow = -1; int64_t mergedA = r_min_gate(R, 0, &slow);
    R->stall_logs++; R->stall_last = now_ms;
    if (mergedA <= R->hostB) {
        char who[40]; snprintf(who, sizeof who, "G%d", slow);
        int ties = 0; for (int g = 1; g <= NG_MAX; g++) if ((g == 1 || R->live[g]) && R->gA[g] == mergedA) ties++;
        if (ties > 1) snprintf(who, sizeof who, "G%d and %d other(s) (equal)", slow, ties - 1);
        RLOG(R, "STALL host tick=%lld has not advanced for %lldms; it waits for guest seals: merged A=%lld (g1A=%lld g1B=%lld, g2A=%lld g2B=%lld, extra guests gating=%d) -> minimum seal is from %s",
             (long long)R->hostB, (long long)(now_ms - R->stallT), (long long)mergedA, (long long)R->gA[1], (long long)R->gB[1], (long long)R->gA[2], (long long)R->gB[2], r_anylive(R), who);
    } else {
        RLOG(R, "STALL host tick=%lld has not advanced for %lldms but guest seals are not the limit (merged A=%lld > tick; host own seal A=%lld): host paused / menu hold / slow frame / battle over",
             (long long)R->hostB, (long long)(now_ms - R->stallT), (long long)mergedA, (long long)R->hostA);
    }
}

// ---- frame from the host game's outgoing (host -> G1) stream ----
static void r_to_g1(Relay *R, const uint8_t *f, uint32_t n) { if (R->tx_eng) r_emit(R, SINK_G1, f, n); }
static void r_to_x(Relay *R, const uint8_t *f, uint32_t n) { for (int g = 2; g <= NG_MAX; g++) if (R->joined[g]) r_emit(R, g, f, n); }
// the host's Start frame with the money sharing switched off (plan3.h): without its `gmoney` line(s) every guest keeps its own money across the battle. Returns 1 when it was sent (to guest 1 and every extra guest),
// 0 when there is nothing to change or the frame cannot be rebuilt (then it goes out unchanged, as before). The frame is [7][u64 id][u32 text length][text][anything after]; only the length and the text change.
static int r_start_share(Relay *R, const uint8_t *f, uint32_t n) {
    const uint8_t *st; uint32_t sl;
    if (f[0] != K_START || !frame_text(f, n, &st, &sl)) return 0;
    PBuf sb = {0}, o = {0}; ShStat ss; int r = plan_share_apply(st, sl, SH_START, 0, &sb, &ss);
    if (r < 0) { RLOG(R, "SHARE WARN: out of memory while removing the `gmoney` line from the Start text: Start goes out UNCHANGED (every guest adopts the host's record of the guest's money)"); pb_free(&sb); return 0; }
    if (r == 0) return 0;
    uint32_t rest = n - 13 - sl;
    pb_add(&o, f, 9); pb_u32(&o, (uint32_t)sb.len); pb_add(&o, sb.p, sb.len); pb_add(&o, f + 13 + sl, rest);
    if (o.len != 13u + sb.len + rest) { RLOG(R, "SHARE WARN: out of memory while rebuilding the Start frame: Start goes out UNCHANGED"); pb_free(&sb); pb_free(&o); return 0; }
    R->n_sh_start += (uint64_t)ss.n_drop;
    RLOG(R, "SHARE Start: %d `gmoney` line(s) removed from the Start text (%u -> %zu bytes): every guest keeps its own money (%llu so far)", ss.n_drop, sl, sb.len, (unsigned long long)R->n_sh_start);
    r_to_g1(R, o.p, (uint32_t)o.len); r_to_x(R, o.p, (uint32_t)o.len);
    pb_free(&sb); pb_free(&o); return 1;
}
// guest 1's Plan_Edit when the planning paths are not engaged but an extra guest is joined: the same share lines leave the text (the counter is not renumbered here); returns 1 when it was sent
static int r_g1_edit_share(Relay *R, const uint8_t *f, uint32_t n) {
    PlanFr p; if (!plan_parse(f, n, &p)) return 0;
    PBuf sb = {0}, o = {0}; ShStat ss; int r = plan_share_apply(p.text, p.tlen, SH_TO_HOST, R->sh_gift, &sb, &ss);
    if (r == 0) { return 0; }
    if (r < 0) { RLOG(R, "SHARE WARN g1 edit: out of memory while removing the share lines: its text is NOT forwarded (only its counter)"); sb.len = 0; }
    plan_build(&o, K_PLAN_EDIT, p.a, p.b, p.key, p.klen, p.flag, sb.p, (uint32_t)sb.len);
    R->n_sh_edit += (uint64_t)ss.n_drop;
    if (rl_should_log(R->n_sh_edit)) RLOG(R, "SHARE g1 edit (planning paths not engaged): %d share line(s) removed (%llu so far)", ss.n_drop, (unsigned long long)R->n_sh_edit);
    r_emit(R, SINK_HOST, o.p, (uint32_t)o.len); pb_free(&sb); pb_free(&o); return 1;
}
static void r_name_set(Relay *R, int who, const uint8_t *f, uint32_t n) {
    char nm[NAME_MAX + 1]; int has = name_from_hello(f, n, nm);
    if (!has) nm[0] = 0;
    if (R->named[who] != has || strcmp(R->name[who], nm)) { R->named[who] = has; strcpy(R->name[who], nm); R->names_ver++; RLOG(R, "NAME %s: \"%s\" (from its Hello)", who == 0 ? "host" : who == 1 ? "g1" : "gx", has ? nm : "(empty: default shown)"); }
}
static void r_host_frame(Relay *R, const uint8_t *f, uint32_t n) {
    if (n < 1) return;
    uint8_t k = f[0];
    if (R->dumpf) r_dump(R, "host->G1 (observed in the host game's outgoing stream)", f, n);
    switch (k) {
    case K_HELLO: rb_set(&R->c_hello, f, n); R->have_hello = 1; r_name_set(R, 0, f, n); RLOG(R, "cached host Hello (%u bytes)", n); r_to_g1(R, f, n); return;
    case K_WHERE: rb_set(&R->c_where, f, n); R->have_where = 1; break;
    case K_RULES: rb_set(&R->c_rules, f, n); R->have_rules = 1; break;
    case K_PLAN:
        rb_set(&R->c_plan, f, n);  R->have_plan = 1;
        { PlanFr pf; if (plan_parse(f, n, &pf)) { R->pl_host_ack = pf.b; r_share_gift(R, &pf); } }
        if ((plan3_on_fn(R) || R->pm.inited) && R->tx_eng) { r_plan_from_host(R, f, n); return; }
        if (r_anyx(R)) {      // an extra guest is joined but the planning paths are not engaged: the Plan still goes out without the share lines (guest 1 only when the host game's stream is ours)
            PlanFr pf;
            if (plan_parse(f, n, &pf)) { if (R->tx_eng) r_plan_scrubbed(R, SINK_G1, &pf, pf.b, pf.flag); for (int g = 2; g <= NG_MAX; g++) if (R->joined[g]) r_plan_scrubbed(R, g, &pf, pf.b, pf.flag); return; }
        }
        break;
    case K_PING: case K_PONG: r_to_g1(R, f, n); return;       // never mirrored to extra guests
    case K_SEAL:
        if (n >= 17) {
            int64_t A = (int64_t)rd64(f + 1), B = (int64_t)rd64(f + 9);
            R->hostA = A; R->hostB = B;
            if (B != R->stallB) { R->stallB = B; R->stallT = R->now_ms; R->stall_logs = 0; }
            if (R->tx_eng) r_seal_to_g1(R);
            r_send_seals_x(R);
        } else r_to_g1(R, f, n);
        return;
    case K_CMD:
        if (!cmd_ok(f, n)) { RLOG(R, "host Cmd malformed (n=%u): not mirrored", n); r_to_g1(R, f, n); return; }
        R->n_cmd_host++; R->host_raw_next = rd32(f + 9) + 1;
        if (R->tx_eng) r_cmd_to_g1(R, f, n, 0, 0); else R->gseq = rd32(f + 9) + 1;
        for (int g = 2; g <= NG_MAX; g++) if (R->joined[g]) r_emit_cmd_gx(R, g, f, n, 0, 0);
        return;
    case K_HASH:
        if (n >= 17) {
            int64_t t = (int64_t)rd64(f + 1); HEnt *h = &R->hostH[t & 255];
            h->tick = t; h->hash = rd64(f + 9); h->valid = 1; h->chk = 0;
            r_hash_check(R, t);
        }
        break;
    case K_START: {
        R->n_starts++;
        if (plan3_on_fn(R) && r_anyx(R)) {     // the extra guests' loadout decision, frozen now (or already at the host's Start function), goes in-stream AHEAD of Start
            r_fz_event(R, 1);
            if (R->fz.frame_ok && R->tx_eng) r_emit_loadout(R);
            else RLOG(R, "PLAN3 LOADOUT frame NOT sent (frame_ok=%d tx_eng=%d): guests copy the Guest seat for the extra pools", R->fz.frame_ok, R->tx_eng);
        }
        if (r_anyx(R)) { const uint8_t *st; uint32_t sl; if (frame_text(f, n, &st, &sl)) ow_apply(&R->own, st, sl, 0, 1); else ow_pend_clear(&R->own); }      // the Start text (forwarded unchanged to every machine) settles every pending add; the table is kept for RETRY
        pm_reset(&R->pm); R->pl_host_ack = 0; for (int g = 0; g <= NG_MAX; g++) R->rd_flag[g] = 0; R->rd_sent = R->g1_ready_obs = 0;
        R->sh_gift = 0;      // the game wipes its gift totals when planning ends (337A30)
        relay_battle_reset(R);
        R->merge = 0;
        for (int g = 2; g <= NG_MAX; g++) {
            // extra guests beyond guest 2 take part only with plan3 negotiated (the frame that tells every machine the pool count rides on the engaged planning paths)
            R->live[g] = R->allow_merge && R->joined[g] && !R->reject[g] && (!R->p3_on || R->p3_ok[g]) && (g == 2 || plan3_on_fn(R));
            if (R->live[g]) R->merge = 1;
        }
        for (int g = 2; g <= NG_MAX; g++) if (R->live[g]) R->gholding[g] = !(R->rx_eng && R->tx_eng);
        unsigned lm = 0; for (int g = 2; g <= NG_MAX; g++) if (R->live[g]) lm |= 1u << g;
        RLOG(R, "host Start #%llu: seq counters + seal/hash state reset; merge=%d (extra guests joined mask 0x%x, live mask 0x%x%s)", (unsigned long long)R->n_starts, R->merge, r_jmask(R), lm,
             r_anyx(R) && !R->allow_merge ? ", host hooks not verified -> spectators only" : (r_anyx(R) && R->p3_on ? ", pool3 is ON: a guest without a matching pool3 setup is a spectator" : ""));
        for (int g = 2; g <= NG_MAX; g++) if (R->joined[g] && !R->live[g]) RLOG(R, "G%d is not part of this battle's merge (joined too late, merge not allowed, pool3 setup mismatch or plan3 not negotiated for guests beyond 2): its input is ignored", g);
        break;
    }
    default: break;
    }
    if (k == K_START && r_anyx(R) && r_start_share(R, f, n)) return;
    r_to_g1(R, f, n);
    r_to_x(R, f, n);
}

// ---- frame from G1 -> host stream ----
static void r_g1_frame(Relay *R, const uint8_t *f, uint32_t n) {
    if (n < 1) return;
    uint8_t k = f[0];
    if (R->dumpf) r_dump(R, "G1->host (observed on the host<->G1 socket)", f, n);
    switch (k) {
    case K_HELLO: r_name_set(R, 1, f, n); goto g1_default;
    case K_CMD:
        if (!cmd_ok(f, n)) { RLOG(R, "G1 Cmd malformed (n=%u)", n); if (R->rx_eng) r_emit(R, SINK_HOST, f, n); return; }
        {   uint32_t oseq = rd32(f + 9);
            R->n_cmd_g1++; R->g1_raw_next = oseq + 1;
            RLOG(R, "G1CMD tick=%lld seq=%u len=%u (forwarded to extra guests as foreign: %s)", (long long)rd64(f + 1), oseq, rd32(f + 13), r_anyx(R) ? "yes" : "no, none joined");
            if (oseq > SEQ_LIMIT) RLOG(R, "G1 Cmd seq %u exceeds the canonical key's 24 bits: the sort key would collide (battle far longer than any supported)", oseq);
            if (R->rx_eng) r_cmd_to_host(R, f, n, 1); else R->hseq = oseq + 1;
            for (int g = 2; g <= NG_MAX; g++) if (R->joined[g]) r_emit_cmd_gx(R, g, f, n, 1, 1);
        }
        return;
    case K_SEAL:
        if (n >= 17) {
            int64_t A = (int64_t)rd64(f + 1), B = (int64_t)rd64(f + 9);
            if (A > R->gA[1]) R->gA[1] = A;
            if (B > R->gB[1]) R->gB[1] = B;
            if (R->rx_eng) r_seal_to_host(R);
            r_send_seals_x(R);
        } else if (R->rx_eng) r_emit(R, SINK_HOST, f, n);
        return;
    case K_PING: case K_PONG: break;
    case K_CURSOR: cur_hub_cursor(&R->cur, 1, f, n); goto g1_default;          // stage 10: remembered for the guests that cannot see guest 1 natively; the frame itself is forwarded exactly as before
    case K_MARK: cur_hub_mark(&R->cur, 1, f, n, R->now_ms); goto g1_default;
    case K_HASH:
        if (n >= 17) {
            int64_t t = (int64_t)rd64(f + 1); HEnt *g = &R->gH[1][t & 255];
            g->tick = t; g->hash = rd64(f + 9); g->valid = 1; g->chk = 0;
            r_hash_check(R, t);
        }
        break;
    case K_MENU_OFF:     // per-side release: G1's hold belongs to the shared Guest seat; every extra guest applies it to ITS Guest side
        if (n >= 9) {
            R->n_menuoff_g1++;
            RLOG(R, "G1 Menu_Off tick=%lld -> extra guests as private kind 0x%02X (%s)", (long long)rd64(f + 1), K_FOREIGN_MENU_OFF, r_anyx(R) ? "forwarded" : "none joined");
            uint8_t t[9]; memcpy(t, f, 9); t[0] = K_FOREIGN_MENU_OFF; r_to_x(R, t, 9);
        }
        break;
    case K_PLAN_EDIT:     // with the planning paths engaged G1's edit counter is renumbered into the merged space
        if (R->rx_eng && (R->pm.inited || plan3_on_fn(R))) { r_plan_edit(R, 1, f, n); return; }
        { PlanFr pf; if (plan_parse(f, n, &pf)) R->pm.last_orig[1] = pf.a; }        // passthrough: remember G1's counter (identity region)
        if (R->rx_eng && r_anyx(R) && r_g1_edit_share(R, f, n)) return;
        goto g1_default;
    case K_READY:
        if (n >= 18) { R->g1_ready_obs = f[17] != 0; R->rd_frame[1].len = 0; pb_add(&R->rd_frame[1], f, n); }
        if (R->rx_eng && plan3_on_fn(R) && r_anyx_ok(R)) { r_ready(R, 1, f, n); return; }
        if (n >= 18) { R->rd_flag[1] = f[17] != 0; R->rd_sent = R->rd_flag[1]; }         // not gating (no extra guest): the host game sees guest 1's own flag
        goto g1_default;
    case K_SPEED: case K_RESUME: case K_RETRY:   // side-agnostic handlers on the receiver: forwarded unchanged, in order
        RLOG(R, "G1 %s(%u) len=%u -> forwarded to extra guests unchanged (%s)", kind_name(k), k, n, r_anyx(R) ? "yes" : "none joined");
        r_to_x(R, f, n);
        break;
    default:
    g1_default:
        R->cnt_g1[k & 31]++;
        if (rl_should_log(R->cnt_g1[k & 31]) && k != K_CURSOR)
            RLOG(R, "G1_CTRL %s(%u) len=%u not forwarded to extra guests (count %llu)", kind_name(k), k, n, (unsigned long long)R->cnt_g1[k & 31]);
        break;
    }
    if (R->rx_eng) r_emit(R, SINK_HOST, f, n);
}

// ---- frame from extra guest g ----
static int gx_acting(const Relay *R, int g) { return R->live[g] && R->rx_eng && R->tx_eng; }
static void r_gx_frame(Relay *R, int g, const uint8_t *f, uint32_t n) {
    if (n < 1 || g < 2 || g > NG_MAX) return;
    uint8_t k = f[0];
    char tg[56]; snprintf(tg, sizeof tg, "G%d->relay (observed on the G%d socket)", g, g);
    if (R->dumpf) r_dump(R, tg, f, n);
    switch (k) {
    case K_HELLO:
        if (R->joined[g]) { RLOG(R, "G%d sent a second Hello: ignored", g); return; }
        RLOG(R, "G%d Hello received (%u bytes, proto=%u)", g, n, n >= 5 ? rd32(f + 1) : 0);
        r_name_set(R, g, f, n);
        if (!R->have_hello) {
            RLOG(R, "G%d REJECTED: no host<->G1 session yet (no host Hello cached). Constraint: start host, then guest 1, THEN the other guests.", g);
            R->reject[g] = 1; return;
        }
        r_emit(R, g, R->c_hello.p, (uint32_t)R->c_hello.len);
        if (R->have_where) r_emit(R, g, R->c_where.p, (uint32_t)R->c_where.len);
        if (R->have_rules) r_emit(R, g, R->c_rules.p, (uint32_t)R->c_rules.len);
        R->joined[g] = 1; lat_reset(&R->lat, g); r_share_note(R, "extra guest joined");
        int first_x = 1; for (int j = 2; j <= NG_MAX; j++) if (j != g && R->joined[j]) first_x = 0;
        if (plan3_on_fn(R) && R->rx_eng && R->rd_frame[1].len >= 18 && (first_x ? R->g1_ready_obs : R->rd_sent)) {      // a new guest who is not ready yet: the host game must not keep seeing the Guest seat ready
            PBuf t = {0}; pb_add(&t, R->rd_frame[1].p, R->rd_frame[1].len); if (t.p && t.len >= 18) { t.p[17] = 0; r_emit(R, SINK_HOST, t.p, (uint32_t)t.len); } pb_free(&t); R->rd_sent = 0; if (first_x) R->rd_flag[1] = 1;
            RLOG(R, "PLAN3 READY: G%d joined while the host game saw the Guest seat ready: retracted (the new guest is not ready)", g);
        }
        if (R->have_plan)  r_send_plan_gx(R, g);
        RLOG(R, "G%d handshake: sent cached Hello%s%s%s; live mirroring ON (G%d takes part in the NEXT battle start)", g, R->have_where ? ", Where" : " (no Where!)", R->have_rules ? ", Rules" : " (no Rules!)", R->have_plan ? ", Plan" : " (no Plan yet)", g);
        if (R->n_starts && !R->live[g]) RLOG(R, "NOTE: a battle may already be running (host Start seen earlier); G%d joined after it and will not act in it", g);
        return;
    case K_PING: {
#ifdef ZAR_DEV
        if (R->dbg_pong_us[g] > 0 && n == 9) {      // development switch (ZAR_LAT_DEBUG_DELAY): the reply is held back; relay_dbg_flush sends it when due
            for (int q = 0; q < 4; q++) if (!R->dpong[g][q].used) { R->dpong[g][q].used = 1; R->dpong[g][q].due = lat_now() + R->dbg_pong_us[g]; memcpy(R->dpong[g][q].f, f, 9); R->dpong[g][q].f[0] = K_PONG; return; }
            return;
        }
#endif
        uint8_t *t = (uint8_t *)malloc(n); if (!t) { g_rl_oom++; return; }
        memcpy(t, f, n); t[0] = K_PONG; r_emit(R, g, t, n); free(t); return;
    }
    case K_PONG: lat_pong(&R->lat, g, f, n, lat_now()); return;      // stage 17: the answer to the mod's own Ping (never forwarded anywhere, as before)
    case K_SEAL:
        if (n >= 17) {
            int64_t A = (int64_t)rd64(f + 1), B = (int64_t)rd64(f + 9);
            R->cnt_g[g][K_SEAL]++;
            if (!R->live[g]) return;     // not part of this battle: ignored
            if (A > i64max(R->hostA, R->gA[1]) + GX_AHEAD_MAX) { RLOG(R, "G%d Seal A=%lld B=%lld ignored: far ahead of host/G1 (hostA=%lld g1A=%lld): stale seal of a previous battle?", g, (long long)A, (long long)B, (long long)R->hostA, (long long)R->gA[1]); return; }
            if (A > R->gA[g]) R->gA[g] = A;
            if (B > R->gB[g]) R->gB[g] = B;
            if ((R->cnt_g[g][K_SEAL] % 300) == 1) RLOG(R, "G%d Seal #%llu A=%lld B=%lld (host A=%lld B=%lld, g1 A=%lld)", g, (unsigned long long)R->cnt_g[g][K_SEAL], (long long)R->gA[g], (long long)R->gB[g], (long long)R->hostA, (long long)R->hostB, (long long)R->gA[1]);
            // g's seal may raise the minimum for the host, for G1 and for the other extra guests (every earlier g Cmd is already queued in order)
            if (R->rx_eng && r_min_gate(R, 0, NULL) > R->sentA_host) r_seal_to_host(R);
            if (R->tx_eng && r_min_gate(R, 1, NULL) > R->sentA_g[1]) r_seal_to_g1(R);
            for (int j = 2; j <= NG_MAX; j++) if (j != g && R->joined[j] && r_min_gate(R, j, NULL) > R->sentA_g[j]) r_send_seal_gx(R, j);
        }
        return;
    case K_HASH:
        if (n >= 17) {
            int64_t t = (int64_t)rd64(f + 1); HEnt *e = &R->gH[g][t & 255];
            e->tick = t; e->hash = rd64(f + 9); e->valid = 1; e->chk = 0;
            r_hash_check(R, t);
        }
        return;
    case K_CMD:
        if (!R->live[g]) { if (!R->cnt_g[g][K_CMD]++) RLOG(R, "G%d Cmd(4) from G%d tick=%lld DROPPED: G%d is not part of this battle's merge - it will diverge", g, g, n >= 9 ? (long long)rd64(f + 1) : -1LL, g); R->n_g_dropped++; return; }
        if (!cmd_ok(f, n)) { RLOG(R, "G%d Cmd malformed (n=%u): dropped", g, n); return; }
        if (!(R->rx_eng && R->tx_eng)) { RLOG(R, "G%d Cmd tick=%lld DROPPED: host paths not engaged yet (should not happen: held back until both are) - it will diverge", g, (long long)rd64(f + 1)); R->n_g_dropped++; return; }
        if ((int64_t)rd64(f + 1) <= R->gA[g]) { RLOG(R, "G%d Cmd tick=%lld DROPPED: not after its own sealed tick %lld (protocol violation, would kill the session)", g, (long long)rd64(f + 1), (long long)R->gA[g]); R->n_g_dropped++; return; }
        if ((int64_t)rd64(f + 1) > i64max(R->hostA, R->gA[1]) + GX_AHEAD_MAX) { R->n_gx_far[g]++; if (rl_should_log(R->n_gx_far[g])) RLOG(R, "G%d Cmd tick=%lld DROPPED: more than %d ticks beyond the host's and guest 1's sealed tick (hostA=%lld g1A=%lld; protocol violation or a stale command; %llu so far)", g, (long long)rd64(f + 1), GX_AHEAD_MAX, (long long)R->hostA, (long long)R->gA[1], (unsigned long long)R->n_gx_far[g]); R->n_g_dropped++; return; }
        if (rd32(f + 9) > SEQ_LIMIT) { RLOG(R, "G%d Cmd seq %u exceeds the canonical key's 24 bits: dropped (guard)", g, rd32(f + 9)); R->n_g_dropped++; return; }
        R->n_cmd_g[g]++;
        RLOG(R, "G%dCMD tick=%lld seq=%u len=%u -> host (merged), G1 and the other guests (foreign)", g, (long long)rd64(f + 1), rd32(f + 9), rd32(f + 13));
        r_cmd_to_host(R, f, n, (unsigned)g);
        r_cmd_to_g1(R, f, n, 1, (unsigned)g);
        for (int j = 2; j <= NG_MAX; j++) if (j != g && R->joined[j]) r_emit_cmd_gx(R, j, f, n, 1, (unsigned)g);
        return;
    case K_MENU_OFF:
        if (!gx_acting(R, g)) { if (!R->cnt_g[g][k & 31]++) RLOG(R, "G%d Menu_Off dropped: not acting", g); return; }
        if (n >= 9) {
            RLOG(R, "G%d Menu_Off tick=%lld -> host (plain Menu_Off) and the other guests (private kind 0x%02X)", g, (long long)rd64(f + 1), K_FOREIGN_MENU_OFF);
            r_emit(R, SINK_HOST, f, n);
            uint8_t t[9]; memcpy(t, f, 9); t[0] = K_FOREIGN_MENU_OFF; r_emit(R, SINK_G1, t, 9);
            for (int j = 2; j <= NG_MAX; j++) if (j != g && R->joined[j]) r_emit(R, j, t, 9);
        }
        return;
    case K_SPEED: case K_RESUME: case K_RETRY:
        if (!gx_acting(R, g)) { if (!R->cnt_g[g][k & 31]++) RLOG(R, "G%d %s(%u) dropped: not acting", g, kind_name(k), k); return; }
        RLOG(R, "G%d %s(%u) len=%u -> host and the other guests unchanged", g, kind_name(k), k, n);
        r_emit(R, SINK_HOST, f, n); r_emit(R, SINK_G1, f, n);
        for (int j = 2; j <= NG_MAX; j++) if (j != g && R->joined[j]) r_emit(R, j, f, n);
        return;
    case K_CURSOR: R->cnt_g[g][K_CURSOR]++; cur_hub_cursor(&R->cur, g, f, n); return;          // stage 10: no longer dropped; relayed as private frames (cursors.h)
    case K_MARK: R->cnt_g[g][K_MARK]++; cur_hub_mark(&R->cur, g, f, n, R->now_ms); return;
    case K_PLAN_WANT:
        if (R->have_plan) { r_send_plan_gx(R, g); RLOG(R, "G%d Plan_Want: answered with cached Plan (%zu bytes)", g, R->c_plan.len); }
        else RLOG(R, "G%d Plan_Want: no Plan cached yet, no reply", g);
        return;
    case K_PLAN_EDIT:     // extra guests' planning edits reach the host game
        if (plan3_on_fn(R) && R->joined[g]) {
            if (!(R->rx_eng && R->tx_eng)) { R->n_pl_dropped++; RLOG(R, "PLAN3 G%d Plan_Edit len=%u DROPPED: planning paths not engaged yet (engagement happens at the next host game recv/send); it will retry/time out", g, n); return; }
            r_plan_edit(R, (unsigned)g, f, n); return;
        }
        goto gx_default;
    case K_READY:
        if (plan3_on_fn(R) && R->joined[g] && R->rx_eng && R->tx_eng) { r_ready(R, (unsigned)g, f, n); return; }
        goto gx_default;
    default:
    gx_default:
        R->cnt_g[g][k & 31]++;
        if (k != K_CURSOR && rl_should_log(R->cnt_g[g][k & 31]))
            RLOG(R, "G%d_DROP %s(%u) len=%u (count %llu) [planning/lobby edits from extra guests are not forwarded unless plan3 is negotiated]", g, kind_name(k), k, n, (unsigned long long)R->cnt_g[g][k & 31]);
        return;
    }
}

static void relay_feed_host_out(Relay *R, const void *d, size_t n) {
    const uint8_t *f; uint32_t fl; int r;
    fa_feed(&R->host_out, d, n);
    while ((r = fa_next(&R->host_out, &f, &fl)) == 1) r_host_frame(R, f, fl);
    if (r < 0) { RLOG(R, "host_out stream desync: parser stopped (mirroring to extra guests stops)"); for (int g = 2; g <= NG_MAX; g++) R->reject[g] = 1; }
}
static void relay_feed_g1_in(Relay *R, const void *d, size_t n) {
    const uint8_t *f; uint32_t fl; int r;
    fa_feed(&R->gin[1], d, n);
    while ((r = fa_next(&R->gin[1], &f, &fl)) == 1) r_g1_frame(R, f, fl);
    if (r < 0) { RLOG(R, "g1_in stream desync: parser stopped"); for (int g = 2; g <= NG_MAX; g++) R->reject[g] = 1; }
}
// extra guest g's bytes (untrusted network input): the stream is dropped (reject[g], the caller closes the connection) on any framing violation
static void relay_feed_gx_in(Relay *R, int g, const void *d, size_t n) {
    const uint8_t *f; uint32_t fl; int r;
    if (g < 2 || g > NG_MAX || R->reject[g]) return;
    fa_feed(&R->gin[g], d, n);
    while (!R->reject[g] && (r = fa_next(&R->gin[g], &f, &fl)) == 1) r_gx_frame(R, g, f, fl);
    if (R->gin[g].bad) { RLOG(R, "g%d_in stream desync / frame over the cap / zero-length frame: connection will be dropped", g); R->reject[g] = 1; }
}
static void relay_feed_g2_in(Relay *R, const void *d, size_t n) { relay_feed_gx_in(R, 2, d, n); }

// =====================================================================================
// HostIO: the recv/send hook logic for S1 (the socket between the host game and guest 1), independent of Winsock.
// The caller holds the relay lock around every call. real_recv/real_send are the game's own recv/send (non-blocking socket).
// =====================================================================================
typedef struct HostIO {
    Relay *R;
    void *ud;
    int (*real_recv)(void *ud, char *b, int len, int *err);          // >0 bytes, 0 = EOF, -1 + *err
    int (*real_send)(void *ud, const char *b, int len, int *err);
    void (*emit_gx)(void *ud, int g, const uint8_t *f, uint32_t n);   // frame for extra guest g (2..NG_MAX)
    RBuf rxq; size_t rxpos;        // frames (with length prefix) for the host game's recv
    RBuf txq; size_t txpos;        // bytes still to be written to S1
    int rx_eof, rx_err, tx_err;
    uint8_t tmp[16384];
    uint64_t n_spliced_calls, n_tx_partial, n_tx_wb;
} HostIO;

static void hio_emit(void *ud, int sink, const uint8_t *f, uint32_t n) {
    HostIO *H = (HostIO *)ud; uint8_t h[4]; wr32(h, n);
    if (sink >= 2) { if (H->emit_gx) H->emit_gx(H->ud, sink, f, n); }
    else if (sink == SINK_G1) { rb_add(&H->txq, h, 4); rb_add(&H->txq, f, n); }
    else { rb_add(&H->rxq, h, 4); rb_add(&H->rxq, f, n); }
}
static void hio_init(HostIO *H, Relay *R, void *ud, int (*rr)(void *, char *, int, int *), int (*rs)(void *, const char *, int, int *), void (*egx)(void *, int, const uint8_t *, uint32_t)) {
    memset(H, 0, sizeof *H); H->R = R; H->ud = ud; H->real_recv = rr; H->real_send = rs; H->emit_gx = egx;
    R->emit = hio_emit; R->ud = H;
}
static void hio_free(HostIO *H) { rb_free(&H->rxq); rb_free(&H->txq); }      // stage 18: before hio_init is run again for the next session
static void hio_reset(HostIO *H) { H->rxq.len = H->rxpos = 0; H->txq.len = H->txpos = 0; H->rx_eof = H->rx_err = H->tx_err = 0; }

// engage / disengage the two paths. Only at frame boundaries; the returning transitions need empty queues.
static void hio_modes(HostIO *H) {
    Relay *R = H->R;
    int rx_empty = H->rxq.len == H->rxpos && !H->rx_eof && !H->rx_err;
    int tx_empty = H->txq.len == H->txpos && !H->tx_err;
    int rx_b = fa_at_boundary(&R->gin[1]), tx_b = fa_at_boundary(&R->host_out);
    int pw = plan_wanted(R);                                   // an extra guest is joined and plan3 negotiated => planning paths are engaged too
    int anylive = r_anylive(R);
    if (pw && !R->rx_eng && !R->tx_eng && rx_b && tx_b && tx_empty) {       // both together: G1's counters and the Plan acks must be rewritten from the same frame boundary on
        R->rx_eng = R->tx_eng = 1;
        RLOG(R, "PLAN3: planning paths ENGAGED at frame boundary (extra guest(s) joined, plan3 negotiated; merge=%d): guest Plan_Edits are renumbered, Plans carry per-guest acks, Ready is gated", R->merge);
        r_plan_engaged(R);
    } else {
        if (!R->rx_eng && R->merge && rx_b) { R->rx_eng = 1; RLOG(R, "RX path ENGAGED at frame boundary (host game now receives the merged guest stream; next merged seq=%u)", R->hseq); }
        else if (R->rx_eng && rx_empty && rx_b && (!R->merge || (!anylive && R->hseq == R->g1_raw_next)) && !pw && !plan_skewed(R)) {
            R->rx_eng = 0; RLOG(R, "RX path back to PASSTHROUGH at frame boundary (merge=%d, seq offset 0)", R->merge); }
        if (!R->tx_eng && R->merge && tx_b && tx_empty) { R->tx_eng = 1; RLOG(R, "TX path ENGAGED at frame boundary (host->G1 stream is rewritten; next seq=%u)", R->gseq); }
        else if (R->tx_eng && tx_empty && tx_b && (!R->merge || (!anylive && R->gseq == R->host_raw_next)) && !pw && !plan_skewed(R)) {
            R->tx_eng = 0; RLOG(R, "TX path back to PASSTHROUGH at frame boundary (merge=%d, seq offset 0)", R->merge); }
        if (!R->rx_eng && !R->tx_eng && R->pm.inited) r_plan_disengaged(R);
    }
    relay_modes_changed(R);
}

static void hio_flush_tx(HostIO *H) {
    while (H->txpos < H->txq.len && !H->tx_err) {
        size_t left = H->txq.len - H->txpos; if (left > 65536) left = 65536;
        int e = 0; int r = H->real_send(H->ud, (const char *)H->txq.p + H->txpos, (int)left, &e);
        if (r > 0) { H->txpos += (size_t)r; if ((size_t)r < left) H->n_tx_partial++; }
        else { if (r < 0 && e != HIO_WOULDBLOCK) { H->tx_err = e; RLOG(H->R, "S1 send error %d while flushing the out-queue: the game will see it on its next send", e); } else H->n_tx_wb++; break; }
    }
    if (H->txpos >= H->txq.len) { H->txq.len = 0; H->txpos = 0; }
}

// The host game's recv(S1, b, len). Returns what the game must see; *err = Winsock error when -1.
static int hio_recv(HostIO *H, char *b, int len, int *err) {
    Relay *R = H->R; *err = 0;
    hio_modes(H);
    if (!R->rx_eng && H->rxq.len == H->rxpos && !H->rx_eof && !H->rx_err) {     // PASSTHROUGH: the real call, untouched
        int r = H->real_recv(H->ud, b, len, err);
        if (r > 0) { relay_feed_g1_in(R, b, (size_t)r); hio_modes(H); }
        return r;
    }
    if (len <= 0) return 0;
    size_t avail = H->rxq.len - H->rxpos;
    if (avail < (size_t)len && !H->rx_eof && !H->rx_err) {
        int e = 0; int r = H->real_recv(H->ud, (char *)H->tmp, (int)sizeof H->tmp, &e);
        if (r > 0) { relay_feed_g1_in(R, H->tmp, (size_t)r); if (R->gin[1].bad) H->rx_err = HIO_ABORTED; }
        else if (r == 0) H->rx_eof = 1;
        else if (e != HIO_WOULDBLOCK) H->rx_err = e;
        avail = H->rxq.len - H->rxpos;
    }
    if (avail) {
        size_t n = avail < (size_t)len ? avail : (size_t)len;
        memcpy(b, H->rxq.p + H->rxpos, n); H->rxpos += n; H->n_spliced_calls++;
        if (H->rxpos == H->rxq.len) { H->rxq.len = 0; H->rxpos = 0; }
        hio_modes(H);
        return (int)n;
    }
    if (H->rx_eof) return 0;
    if (H->rx_err) { *err = H->rx_err; return -1; }
    *err = HIO_WOULDBLOCK; return -1;
}

// The host game's send(S1, b, len). Engaged: the game is always told `len` (all bytes consumed) unless the out-queue is over its cap.
static int hio_send(HostIO *H, const char *b, int len, int *err) {
    Relay *R = H->R; *err = 0;
    hio_modes(H);
    if (!R->tx_eng) {                                                          // PASSTHROUGH
        int r = H->real_send(H->ud, b, len, err);
        if (r > 0) { relay_feed_host_out(R, b, (size_t)r); hio_modes(H); }
        return r;
    }
    if (H->tx_err) { *err = H->tx_err; return -1; }
    if (H->txq.len - H->txpos > (8u << 20)) { *err = HIO_WOULDBLOCK; return -1; }   // peer not reading: back-pressure like a full socket buffer
    if (len > 0) { relay_feed_host_out(R, b, (size_t)len); if (R->host_out.bad) H->tx_err = HIO_ABORTED; }
    hio_flush_tx(H);
    hio_modes(H);
    return len;
}
// extra guest g's input arrived (worker thread, relay lock held): feed it, then push anything it produced for S1 out immediately
static void hio_feed_gx(HostIO *H, int g, const void *d, size_t n) { relay_feed_gx_in(H->R, g, d, n); hio_flush_tx(H); }
static void hio_feed_g2(HostIO *H, const void *d, size_t n) { hio_feed_gx(H, 2, d, n); }
#endif
