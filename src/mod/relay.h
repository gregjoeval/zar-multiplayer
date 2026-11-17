// relay.h (stage 5: + pool3 mode negotiation / control-channel frames / POOL3CHECK) - pure (no Windows) frame logic for the stage-4A relay: three machines (host, guest 1, guest 2) in one lockstep battle.
// Used by zarhook.c (in the game) and by test\test.c (offline unit tests).
//
// Topology (all on 127.0.0.1):  host game <-S1-> guest 1 game ;   host DLL <-S2-> guest 2 game.
// Wire frame: u32 LE length (kind+body), u8 kind, body.
//
// Modes (host process):
//   * PASSTHROUGH (default, and whenever no guest 2 takes part in the running battle): the recv/send hooks on S1 call the real
//     recv/send and return their result untouched; the DLL only *observes* the bytes that were really transferred.
//   * ENGAGED (a battle started while G2 was joined; entered at a frame boundary, left at a frame boundary):
//       - host game's inbound stream = merged guest stream built by the DLL (G1 frames in order + G2 frames spliced in)
//       - host->G1 stream = rewritten by the DLL (G2 frames spliced in) and sent through a DLL-owned out-queue.
//
// Private kinds (never seen by a game; the receiving DLL strips them):
//   0xF5 FOREIGN_MENU_OFF  body = Menu_Off body (u64 tick)           "the other guest released the shared Guest seat's hold"
//   0xF7 ORIGIN            body = u8 guest index, u32 original seq   precedes each foreign Cmd; carries the canonical sort key parts
#ifndef RELAY_H
#define RELAY_H
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include "plan3.h"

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

// Stage 5 control channel (separate loopback connection guest DLL -> host DLL, 127.0.0.1:27017; never touches a game stream):
#define K_P3_HELLO 0x30   // guest->host: u8 gidx, u8 want, u8 verified, u32 tag
#define K_P3_MODE  0x31   // host->guest: u8 final, u8 mode
#define K_P3_HASH  0x32   // guest->host: u64 tick, u64 hash of P_g2's 39 stock floats
#define K_P3_FAULT 0x33   // guest->host: u8 code (informational)
#define K_FOREIGN_MENU_OFF 0xF5
#define K_ORIGIN 0xF7
#define RELAY_MAX_FRAME 0x800000u
#define FOREIGN_BIT 0x80000000u
#define HIO_WOULDBLOCK 10035   // WSAEWOULDBLOCK
#define HIO_ABORTED 10053      // WSAECONNABORTED
enum { SINK_G2 = 0, SINK_G1 = 1, SINK_HOST = 2 };

// Canonical sort key for a Guest-side queue entry (the game sorts a tick's batch by (side, seq): see README, 3D0EC0 + comparator 0x492880).
static uint32_t canon_key(unsigned gidx, uint32_t orig) { return ((uint32_t)gidx << 24) | (orig & 0xFFFFFFu); }

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const uint8_t *p) { return (uint64_t)rd32(p) | (uint64_t)rd32(p + 4) << 32; }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void wr64(uint8_t *p, uint64_t v) { wr32(p, (uint32_t)v); wr32(p + 4, (uint32_t)(v >> 32)); }

// ---- growable byte buffer ----
typedef struct { uint8_t *p; size_t len, cap; } RBuf;
static void rb_add(RBuf *b, const void *d, size_t n) {
    if (!n) return;
    if (b->len + n > b->cap) {
        size_t nc = b->cap ? b->cap : 256;
        while (nc < b->len + n) nc *= 2;
        uint8_t *np = (uint8_t *)realloc(b->p, nc);
        if (!np) return;  // out of memory: drop (never crash the game)
        b->p = np; b->cap = nc;
    }
    memcpy(b->p + b->len, d, n); b->len += n;
}
static void rb_set(RBuf *b, const void *d, size_t n) { b->len = 0; rb_add(b, d, n); }
static void rb_free(RBuf *b) { free(b->p); b->p = NULL; b->len = b->cap = 0; }

// ---- stream -> frame assembler (u32 LE length, then kind+body) ----
typedef struct { RBuf b; size_t pos; int bad; } FrameAsm;
static void fa_feed(FrameAsm *a, const void *d, size_t n) {
    if (a->bad) return;
    if (a->pos) {
        memmove(a->b.p, a->b.p + a->pos, a->b.len - a->pos);
        a->b.len -= a->pos; a->pos = 0;
    }
    rb_add(&a->b, d, n);
}
// 1 = frame ready (*f -> kind byte, *n = length incl. kind; valid until next fa_feed), 0 = need more, -1 = stream desync
static int fa_next(FrameAsm *a, const uint8_t **f, uint32_t *n) {
    if (a->bad) return -1;
    size_t avail = a->b.len - a->pos;
    if (avail < 4) return 0;
    uint32_t L = rd32(a->b.p + a->pos);
    if (L > RELAY_MAX_FRAME) { a->bad = 1; return -1; }
    if (avail < 4 + (size_t)L) return 0;
    *f = a->b.p + a->pos + 4; *n = L; a->pos += 4 + (size_t)L;
    return 1;
}
static void fa_reset(FrameAsm *a) { a->b.len = 0; a->pos = 0; a->bad = 0; }
static int fa_at_boundary(const FrameAsm *a) { return !a->bad && a->b.len == a->pos; }   // no partial frame held

// =====================================================================================
// guest receive side (BOTH guests): whole frames only, private-kind stripping, foreign-bit stripping,
// foreign (tick,seq) -> (origin guest index, original seq) set
// =====================================================================================
typedef struct { int64_t tick; int32_t seq; uint8_t idx; uint32_t orig; int used; } FEnt;
typedef struct {
    FrameAsm in; RBuf outq; size_t opos;
    int stop;               // a Start frame is queued; hold further frames until it has been delivered
    FEnt fe[256]; int fe_next;
    int have_origin; uint8_t o_idx; uint32_t o_seq;
    struct { size_t at; int64_t tick; } act[16]; int nact;   // deferred Menu_Off releases: run once bytes before `at` were handed over
    uint64_t n_foreign;
    // stage 6: private LOADOUT frame (ahead of Start): pend_* = last one seen, slo_* = the one that belongs to the Start frame queued last
    int pend_have, pend_mode; int64_t pend_lv[PL_N];
    int slo_have, slo_mode; int64_t slo_lv[PL_N];
    void (*logf)(const char *fmt, ...);
    void (*dumpf)(const char *tag, const uint8_t *f, uint32_t n);   // full frame dump (Plan / Start as received), may be NULL
} GRx;

static void grx_clear_foreign(GRx *x) { memset(x->fe, 0, sizeof x->fe); x->fe_next = 0; x->have_origin = 0; }
static void grx_process(GRx *x) {
    const uint8_t *f; uint32_t n; int r;
    while (!x->stop && (r = fa_next(&x->in, &f, &n)) == 1) {
        if (n >= 9 && f[0] == K_FOREIGN_MENU_OFF) {
            if (x->nact < 16) { x->act[x->nact].at = x->outq.len; x->act[x->nact].tick = (int64_t)rd64(f + 1); x->nact++; }
            if (x->logf) x->logf("FOREIGN_MENU_OFF tick=%lld stripped; Guest-side release deferred until the preceding frames were handed to the game", (long long)rd64(f + 1));
            continue;
        }
        if (n >= 6 && f[0] == K_ORIGIN) { x->have_origin = 1; x->o_idx = f[1]; x->o_seq = rd32(f + 2); continue; }
        if (n >= 1 && f[0] == K_P3_LOADOUT) {
            if (n >= P3_LOADOUT_LEN) {
                x->pend_have = 1; x->pend_mode = f[1];
                for (int i = 0; i < PL_N; i++) x->pend_lv[i] = (int64_t)rd64(f + 3 + 8 * i);
                if (x->logf) x->logf("PLAN3 GRX LOADOUT frame stripped: mode=%u (%s)", f[1], f[1] ? "G2 loadout levels follow" : "none: copy the Guest seat");
            } else if (x->logf) x->logf("PLAN3 GRX LOADOUT frame too short (%u bytes): ignored", n);
            continue;
        }
        if (x->dumpf && n >= 1 && (f[0] == K_PLAN || f[0] == K_START)) x->dumpf("GRX<-host", f, n);
        uint8_t hdr[4]; wr32(hdr, n);
        size_t at = x->outq.len;
        rb_add(&x->outq, hdr, 4); rb_add(&x->outq, f, n);
        if (n >= 1 && f[0] == K_CMD && n >= 17) {
            uint8_t *q = x->outq.p + at + 4;
            uint32_t seq = rd32(q + 9);
            if (seq & FOREIGN_BIT) {
                seq &= ~FOREIGN_BIT; wr32(q + 9, seq);
                FEnt *e = &x->fe[x->fe_next++ & 255];
                e->tick = (int64_t)rd64(q + 1); e->seq = (int32_t)seq; e->used = 1; x->n_foreign++;
                if (x->have_origin) { e->idx = x->o_idx; e->orig = x->o_seq; }
                else { e->idx = 0; e->orig = seq; if (x->logf) x->logf("FOREIGN_MARK without ORIGIN frame (relay too old?): origin unknown, key falls back to idx 0"); }
                x->have_origin = 0;
                if (x->logf) x->logf("FOREIGN_MARK tick=%lld seq=%u origin=g%u orig_seq=%u (bit31 cleared before the game sees it)", (long long)e->tick, seq, e->idx, e->orig);
            } else x->have_origin = 0;
        } else if (n >= 1 && f[0] == K_START) {
            x->slo_have = x->pend_have; x->slo_mode = x->pend_mode; memcpy(x->slo_lv, x->pend_lv, sizeof x->slo_lv); x->pend_have = 0;
            if (x->logf) x->logf("PLAN3 GRX Start: LOADOUT frame %s", x->slo_have ? (x->slo_mode ? "present, mode=levels" : "present, mode=none") : "ABSENT (host stage 5 / plan3 off): none");
            x->stop = 1;
            if (x->logf) x->logf("GRX Start frame: delivery paused after it; foreign set cleared at next recv");
        }
    }
    if (r < 0 && x->logf) x->logf("GRX stream desync (frame length > limit); no more frames will be delivered");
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
    for (int i = 0; i < 256; i++)
        if (x->fe[i].used && x->fe[i].tick == tick && x->fe[i].seq == seq) { x->fe[i].used = 0; *idx = x->fe[i].idx; *orig = x->fe[i].orig; return 1; }
    return 0;
}

// =====================================================================================
// host side relay
// =====================================================================================
typedef struct { int64_t tick; uint64_t hash; int valid; int chk_g1, chk_g2; } HEnt;
typedef struct { int64_t tick; uint32_t mseq, orig; uint8_t gidx; int used; } MapEnt;
typedef struct { int present, want, ok; uint32_t tag; int plan; } P3Peer;     // plan = the guest announced ZAR_PLAN3=1 (control hello byte 8)
typedef struct { int host_want, host_ok; uint32_t tag; int host_plan; P3Peer g[3]; } P3Neg;      // g[1], g[2] used   (stage 6: want bit 1 = plan3, see zarhook.c)
typedef struct Relay {
    void *ud;
    void (*emit)(void *ud, int sink, const uint8_t *frame, uint32_t n);   // frame = kind+body, emitter adds the length prefix
    void (*logf)(void *ud, const char *fmt, ...);
    FrameAsm host_out, g1_in, g2_in;
    RBuf c_hello, c_where, c_rules, c_plan;
    int have_hello, have_where, have_rules, have_plan;
    RBuf g2_hold; int g2_holding;      // G2-bound frames (len-prefixed) withheld from the Start frame on until both host paths are engaged
    int g2_joined;      // G2 has said Hello and been given the cached state: live mirroring is on
    int g2_reject;      // set when G2 must be disconnected (caller does it)
    int allow_merge;    // set by the host DLL once lockstep_remote_cmd hook + signature checks passed
    int merge;          // the running battle (since the last host Start) was started with G2 joined: sticky until the next Start
    int g2_live;        // merge && G2 still connected: G2 seal gates, G2 frames are spliced
    int rx_eng, tx_eng; // engaged-mode flags of the two S1 paths (changed only by hio_modes, at frame boundaries)
    int64_t hostA, hostB, g1A, g1B, g2A, g2B;
    int64_t sentA_g2, sentB_g2, sentA_host, sentA_g1;
    uint32_t hseq;          // next Cmd seq the host game expects from the guest stream
    uint32_t gseq;          // next Cmd seq guest 1 expects from the host stream
    uint32_t g2seq;         // next Cmd seq guest 2 expects
    uint32_t g1_raw_next;   // guest 1's own next seq (last raw G1 Cmd seq + 1)
    uint32_t host_raw_next; // host game's own next seq
    MapEnt hmap[4096];      // merged seq -> (origin guest, original seq): consumed by the host's lockstep_remote_cmd post-hook
    HEnt hostH[256], g1H[256], g2H[256];
    long match, mismatch, match_g1, mismatch_g1;
    int p3_on, p3_g2_ok;   // stage 5: pool3 latched ON for the session; G2 announced a matching pool3 setup on the control channel
    struct { int64_t tick; uint64_t h[3]; int have[3]; int done; } p3h[256]; long p3_match, p3_mismatch;
    uint64_t n_menuoff_g1, n_cmd_host, n_cmd_g1, n_cmd_g2, n_seal_out, n_seal_host, n_seal_g1, n_starts, n_g2_dropped;
    uint64_t cnt_g1[K_COUNT], cnt_g2[K_COUNT];
    int64_t now_ms, stallB, stallT, stall_last; int stall_logs;
    // ---- stage 6 (ZAR_PLAN3): G2 takes part in planning ----
    int plan3_ok;          // plan3 negotiated ON on all three machines (set by the host DLL from the control channel; tests set it directly)
    int p3_pred;           // host's prediction that pool3 will latch ON (used only when neg == NULL; tests)
    const P3Neg *neg;      // host DLL: the control-channel negotiation state (to predict pool3), may be NULL
    PMap pm;               // merged edit counters
    uint32_t pl_host_ack;  // last ack seen in a host Plan
    uint64_t n_pl_edit[3], n_pl_plan, n_pl_dropped, n_pl_refused;
    int rd_flag[3], rd_sent, g1_ready_obs; PBuf rd_frame[3];   // Ready gating: per guest flag + last Ready frame; rd_sent = the host game currently sees the Guest seat ready
    int64_t g2lo[PL_N]; uint32_t g2lo_mask; int g2lo_valid; int64_t g2_money; int g2_has_money;   // G2's latest own loadout (captured from its Plan_Edits)
    struct { int state, valid, frame_ok, mode; int64_t lv[PL_N]; } fz;   // decision frozen at the host's Start (state bit0 = Start frame seen, bit1 = host Start function entered)
    void (*dumpf)(void *ud, const char *tag, const uint8_t *f, uint32_t n);   // full frame dump, may be NULL
} Relay;

#define RLOG(R, ...) do { if ((R)->logf) (R)->logf((R)->ud, __VA_ARGS__); } while (0)
static int rl_should_log(uint64_t c) { return c <= 5 || (c % 200) == 0; }
static int64_t i64min(int64_t a, int64_t b) { return a < b ? a : b; }

static void relay_battle_reset(Relay *R) {
    R->hostA = R->hostB = R->g1A = R->g1B = R->g2A = R->g2B = 0;
    R->sentA_g2 = R->sentB_g2 = R->sentA_host = R->sentA_g1 = -1;
    R->hseq = R->gseq = R->g2seq = 0; R->g1_raw_next = R->host_raw_next = 0;
    memset(R->hostH, 0, sizeof R->hostH); memset(R->g1H, 0, sizeof R->g1H); memset(R->g2H, 0, sizeof R->g2H);
    memset(R->hmap, 0, sizeof R->hmap); memset(R->p3h, 0, sizeof R->p3h);
    R->stallB = -1; R->stallT = R->now_ms; R->stall_logs = 0; R->stall_last = -1000000;
}
static void relay_init(Relay *R, void *ud, void (*emit)(void *, int, const uint8_t *, uint32_t), void (*logf)(void *, const char *, ...)) {
    memset(R, 0, sizeof *R); R->ud = ud; R->emit = emit; R->logf = logf; relay_battle_reset(R);
}
// host<->G1 socket went away: forget the session (caller also drops G2 and resets the HostIO)
static void relay_s1_reset(Relay *R) {
    fa_reset(&R->host_out); fa_reset(&R->g1_in);
    R->c_hello.len = R->c_where.len = R->c_rules.len = R->c_plan.len = 0;
    R->have_hello = R->have_where = R->have_rules = R->have_plan = 0;
    R->g2_joined = 0; R->merge = R->g2_live = R->rx_eng = R->tx_eng = 0; R->g2_holding = 0; R->g2_hold.len = 0;
    pm_reset(&R->pm); R->pl_host_ack = 0; R->rd_flag[1] = R->rd_flag[2] = R->rd_sent = R->g1_ready_obs = 0; R->g2lo_valid = 0; R->g2lo_mask = 0; R->g2_has_money = 0; memset(&R->fz, 0, sizeof R->fz);
    relay_battle_reset(R);
}

static void r_dump(Relay *R, const char *tag, const uint8_t *f, uint32_t n);
static void r_emit(Relay *R, int sink, const uint8_t *f, uint32_t n) {
    if (R->dumpf) r_dump(R, sink == SINK_G2 ? "relay->G2 (after rewriting)" : sink == SINK_G1 ? "relay->G1 (after rewriting)" : "relay->HOST game (after rewriting)", f, n);
    if (sink == SINK_G2 && R->g2_holding) {
        if (R->g2_hold.len + n + 4 > (4u << 20)) { R->g2_reject = 1; return; }
        uint8_t h[4]; wr32(h, n); rb_add(&R->g2_hold, h, 4); rb_add(&R->g2_hold, f, n); return;
    }
    if (R->emit) R->emit(R->ud, sink, f, n);
}
static void r_g2_release(Relay *R) {
    if (!R->g2_holding) return;
    R->g2_holding = 0;
    size_t p = 0, k = 0;
    while (p + 4 <= R->g2_hold.len) { uint32_t n = rd32(R->g2_hold.p + p); if (R->emit) R->emit(R->ud, SINK_G2, R->g2_hold.p + p + 4, n); p += 4 + (size_t)n; k++; }
    R->g2_hold.len = 0;
    RLOG(R, "G2 released: both host paths engaged, %zu withheld frame(s) (incl. Start) delivered to G2", k);
}
// called by the host hook layer whenever rx_eng/tx_eng may have changed
static void relay_modes_changed(Relay *R) { if (R->g2_holding && R->rx_eng && R->tx_eng) r_g2_release(R); }

static int g2_gate(const Relay *R) { return R->g2_live; }

// =====================================================================================
// stage 6: planning (ZAR_PLAN3). Everything below is dormant unless plan3_on_fn(R) (negotiated) and G2 is joined.
// =====================================================================================
// stage 6 negotiation (pure): host ZAR_PLAN3=1 and every present guest (guest 1 always, guest 2 once joined) announced plan3 with the same tag
static int plan3neg_decide(const P3Neg *N, int g2_joined, char *why, size_t wn) {
    if (!N->host_plan) { if (why) snprintf(why, wn, "host has ZAR_PLAN3 off"); return 0; }
    for (int i = 1; i <= 2; i++) {
        if (i == 2 && !g2_joined) continue;
        const P3Peer *p = &N->g[i];
        if (!p->present) { if (why) snprintf(why, wn, "guest %d sent no hello on the control channel (yet)", i); return 0; }
        if (!p->plan) { if (why) snprintf(why, wn, "guest %d has ZAR_PLAN3 off / older DLL", i); return 0; }
        if (p->tag != N->tag) { if (why) snprintf(why, wn, "guest %d runs a different build tag", i); return 0; }
    }
    if (why) snprintf(why, wn, "host and the connected guests agree"); return 1;
}
#define plan3_on_impl(R) ((R)->neg ? plan3neg_decide((R)->neg, (R)->g2_joined, NULL, 0) : (R)->plan3_ok)
static void r_to_g1(Relay *R, const uint8_t *f, uint32_t n);
static int p3neg_decide(const P3Neg *N, int s1_up, int g2_joined, char *why, size_t wn);
static int plan3_on_fn(const Relay *R) { return plan3_on_impl(R); }
static int plan_wanted(const Relay *R) { return plan3_on_fn(R) && R->g2_joined && !R->g2_reject; }
static int plan_skewed(const Relay *R) { return R->pm.inited && R->pm.next != R->pm.last_orig[1] + 1; }
static void r_dump(Relay *R, const char *tag, const uint8_t *f, uint32_t n) {
    if (R->dumpf && n >= 1 && (f[0] == K_PLAN || f[0] == K_PLAN_EDIT || f[0] == K_PLAN_WANT || f[0] == K_START || f[0] == K_P3_LOADOUT)) R->dumpf(R->ud, tag, f, n);
}
// ---- pool3 prediction (the host decides G2's loadout frame BEFORE the pool3 latch runs inside Start) ----
static int relay_pool3_pred(const Relay *R) {
    if (R->p3_on) return 1;
    if (R->neg) { char why[200]; return p3neg_decide(R->neg, 1, R->g2_joined, why, sizeof why); }
    return R->p3_pred;
}
// Decision frozen at the host's Start. Two events belong to one Start and each may come first (the host game sends the Start frame from link_pump, which
// can run before OR after it enters FUN_1402e62b0): ev 1 = the Start frame was seen in the host's outgoing stream, ev 2 = the host's Start function was entered.
// An event of a kind already seen for the current decision begins a new decision.
static void r_fz_event(Relay *R, int ev) {
    int bit = ev == 1 ? 1 : 2;
    if (R->fz.state & bit) { R->fz.state = 0; R->fz.valid = 0; }
    if (!R->fz.valid) {
        int frame_ok = plan3_on_fn(R) && R->g2_joined && R->rx_eng && R->tx_eng && !R->g2_reject;
        int pred = relay_pool3_pred(R);
        R->fz.frame_ok = frame_ok; R->fz.mode = frame_ok && pred && R->g2lo_valid;
        memset(R->fz.lv, 0, sizeof R->fz.lv); if (R->fz.mode) memcpy(R->fz.lv, R->g2lo, sizeof R->fz.lv);
        R->fz.valid = 1;
        char b[400]; int k = 0; for (int i = 0; i < PL_N && R->fz.mode; i++) k += snprintf(b + k, sizeof b - k, "%s%d=%lld", k ? "," : "", i, (long long)R->fz.lv[i]);
        if (!R->fz.mode) b[0] = 0;
        RLOG(R, "PLAN3 G2 loadout at Start: decided %s [plan3=%d g2_joined=%d engaged=%d/%d pool3_pred=%d g2_loadout_captured=%d frame to guests=%s] levels{%s}",
             R->fz.mode ? "G2 loadout = levels (P_g2 is built from them on all three machines)" : "none: copy the Guest seat",
             plan3_on_fn(R), R->g2_joined, R->rx_eng, R->tx_eng, pred, R->g2lo_valid, frame_ok ? "yes" : "no", b);
    }
    R->fz.state |= bit;
}
// host DLL entry (called from the host's Start hook, under the relay lock): returns the frozen decision
static int relay_fz_take(Relay *R, int *mode, int64_t lv[PL_N]) {
    r_fz_event(R, 2);
    *mode = R->fz.mode; memcpy(lv, R->fz.lv, sizeof R->fz.lv);
    return R->fz.frame_ok;
}
static void r_emit_loadout(Relay *R) {
    uint8_t f[P3_LOADOUT_LEN]; memset(f, 0, sizeof f);
    f[0] = K_P3_LOADOUT; f[1] = (uint8_t)R->fz.mode; f[2] = 0;
    for (int i = 0; i < PL_N; i++) wr64(f + 3 + 8 * i, (uint64_t)R->fz.lv[i]);
    r_emit(R, SINK_G1, f, P3_LOADOUT_LEN);
    r_emit(R, SINK_G2, f, P3_LOADOUT_LEN);
    RLOG(R, "PLAN3 LOADOUT frame (mode=%u) placed in-stream ahead of Start for guest 1 and guest 2", f[1]);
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
        RLOG(R, "PLAN3 READY: guest 1 was already ready (seen in passthrough); the host game is told it is NOT ready until guest 2 is ready too");
    }
}
static void r_plan_disengaged(Relay *R) { pm_reset(&R->pm); RLOG(R, "PLAN3: planning paths back to PASSTHROUGH (edit counters in identity)"); }

// guest edit -> host game: merged counter; G2's loadout/money lines are kept away from the game and remembered here
static void r_plan_edit(Relay *R, unsigned g, const uint8_t *f, uint32_t n) {
    PlanFr p;
    if (!plan_parse(f, n, &p)) {
        RLOG(R, "PLAN3 EDIT g%u: Plan_Edit (%u bytes) does not parse as [counter][0][key][flag][text]: %s", g, n, g == 1 ? "forwarded unchanged" : "dropped");
        if (g == 1) r_emit(R, SINK_HOST, f, n); else R->n_pl_dropped++;
        return;
    }
    r_plan_ensure(R);
    PlanLines pl; PBuf txt = {0}, out = {0};
    plan_text_scan(p.text, p.tlen, g == 2, g == 2 ? &txt : NULL, &pl);
    uint32_t merged = pm_add(&R->pm, g, p.a);
    R->n_pl_edit[g]++;
    char note[260]; note[0] = 0;
    if (g == 2) {
        if (pl.mask == PL_ALL_ITEMS) {
            int changed = !R->g2lo_valid || memcmp(R->g2lo, pl.lv, sizeof R->g2lo);
            memcpy(R->g2lo, pl.lv, sizeof R->g2lo); R->g2lo_mask = PL_ALL_ITEMS; R->g2lo_valid = 1;
            if (changed) { int k = 0; char b[300]; b[0] = 0; for (int i = 0; i < PL_N; i++) if (pl.lv[i]) k += snprintf(b + k, sizeof b - k, "%s%d=%lld", k ? "," : "", i, (long long)pl.lv[i]);
                snprintf(note, sizeof note, "; PLAN3 G2 LOADOUT captured (changed): nonzero levels {%s}", b); }
        } else if (pl.mask) snprintf(note, sizeof note, "; G2 loadout lines incomplete (%d of %d): %s", pl.n_item, PL_N, R->g2lo_valid ? "applied to the known loadout" : "ignored");
        if (pl.mask && pl.mask != PL_ALL_ITEMS && R->g2lo_valid) for (int i = 0; i < PL_N; i++) if (pl.mask >> i & 1) R->g2lo[i] = pl.lv[i];
        if (pl.has_money) { R->g2_money = pl.money; R->g2_has_money = 1; }
        plan_build(&out, K_PLAN_EDIT, merged, p.b, p.key, p.klen, p.flag, txt.p, (uint32_t)txt.len);
    } else {
        plan_build(&out, K_PLAN_EDIT, merged, p.b, p.key, p.klen, p.flag, p.text, p.tlen);
    }
    RLOG(R, "PLAN3 EDIT g%u orig_counter=%u -> merged=%u (text %u -> %zu bytes; item lines %d, money %d, diff +%d/-%d lines, stripped %d)%s", g, p.a, merged, p.tlen, g == 2 ? txt.len : (size_t)p.tlen,
         pl.n_item, pl.n_money, pl.n_diff_add, pl.n_diff_del, pl.stripped, note);
    if (pl.n_gitem || pl.n_gmoney) RLOG(R, "PLAN3 WARN g%u Plan_Edit text carries %d gitem / %d gmoney line(s) (not expected from a client)", g, pl.n_gitem, pl.n_gmoney);
    r_emit(R, SINK_HOST, out.p, (uint32_t)out.len);
    pb_free(&txt); pb_free(&out);
}
// host Plan -> both guests, ack translated per recipient, refusal attributed to the guest(s) that had an edit in the batch
static void r_plan_to_guest(Relay *R, int sink, unsigned g, const PlanFr *p, uint32_t ack, uint8_t flag) {
    PBuf o = {0}; plan_build(&o, K_PLAN, p->a, ack, p->key, p->klen, flag, p->text, p->tlen);
    r_emit(R, sink, o.p, (uint32_t)o.len); pb_free(&o); (void)g;
}
static void r_plan_from_host(Relay *R, const uint8_t *f, uint32_t n) {
    PlanFr p;
    if (!plan_parse(f, n, &p)) {
        RLOG(R, "PLAN3 host Plan (%u bytes) does not parse: forwarded unchanged to both guests (acks NOT translated)", n);
        r_to_g1(R, f, n); if (R->g2_joined) r_emit(R, SINK_G2, f, n); return;
    }
    r_plan_ensure(R);
    uint32_t A = p.b, prev = R->pm.prev_ack; if (A < prev) { RLOG(R, "PLAN3 host ack went backwards (%u -> %u): host plan state was reset", prev, A); prev = 0; }
    PlanLines pl; plan_text_scan(p.text, p.tlen, 0, NULL, &pl);
    if (pl.n_gitem || pl.n_gmoney) RLOG(R, "PLAN3 WARN host Plan carries %d gitem / %d gmoney line(s): not expected [decompiled coop_plan_send]; guests' loadouts could be overwritten", pl.n_gitem, pl.n_gmoney);
    uint32_t a1 = pm_translate(&R->pm, 1, A), a2 = pm_translate(&R->pm, 2, A);
    uint8_t f1 = p.flag && pm_in_batch(&R->pm, 1, prev, A), f2 = p.flag && pm_in_batch(&R->pm, 2, prev, A);
    R->n_pl_plan++; if (p.flag) R->n_pl_refused++;
    RLOG(R, "PLAN3 PLAN rev=%u host_ack=%u (batch %u..%u) -> g1 ack=%u g2 ack=%u; refused flag raw=%u -> g1=%u g2=%u%s", p.a, A, prev + 1, A, a1, a2, p.flag, f1, f2,
         p.flag && !f1 && !f2 ? " (no edit of either guest in the batch)" : "");
    if (p.flag) RLOG(R, "PLAN3 REFUSAL: the host game refused an edit in the batch (%u..%u]; guest(s) flagged: %s%s", prev, A, f1 ? "g1 " : "", f2 ? "g2" : (f1 ? "" : "none"));
    r_plan_to_guest(R, SINK_G1, 1, &p, a1, f1);
    if (R->g2_joined) r_plan_to_guest(R, SINK_G2, 2, &p, a2, f2);
    R->pm.prev_ack = A; R->pl_host_ack = A;
}
static void r_send_plan_g2(Relay *R) {     // cached Plan -> G2 (join, Plan_Want): same translation, never a refusal flag
    PlanFr p;
    if (plan3_on_fn(R) && R->have_plan && plan_parse(R->c_plan.p, (uint32_t)R->c_plan.len, &p)) {
        uint32_t ack = R->pm.inited ? pm_translate(&R->pm, 2, p.b) : 0;
        RLOG(R, "PLAN3 cached Plan (rev=%u host_ack=%u) -> G2 with ack=%u, refused flag cleared", p.a, p.b, ack);
        r_plan_to_guest(R, SINK_G2, 2, &p, ack, 0);
    } else if (R->have_plan) r_emit(R, SINK_G2, R->c_plan.p, (uint32_t)R->c_plan.len);
}
static void r_emit(Relay *R, int sink, const uint8_t *f, uint32_t n);
static void relay_g2_reset(Relay *R) {   // new / lost G2 connection. A running merged battle keeps its renumbering (merge stays) but G2 stops gating.
    int was_joined = R->g2_joined;
    fa_reset(&R->g2_in); R->g2_joined = 0; R->g2_reject = 0; R->sentA_g2 = R->sentB_g2 = -1;
    if (R->g2_live) RLOG(R, "G2 LOST during a merged battle: G2 seal no longer gates host/G1, G2 frames no longer spliced; renumbering continues until the paths can return to passthrough");
    R->g2_live = 0; R->g2_holding = 0; R->g2_hold.len = 0;
    // stage 6: forget G2's planning state; a held guest-1 Ready must not block the host for ever
    if (was_joined && R->rd_flag[1] && !R->rd_sent && R->rx_eng && R->rd_frame[1].len >= 18) {
        r_emit(R, SINK_HOST, R->rd_frame[1].p, (uint32_t)R->rd_frame[1].len); R->rd_sent = 1;
        RLOG(R, "PLAN3 READY: G2 is gone: guest 1's held Ready is released to the host game");
    }
    R->rd_flag[2] = 0; R->rd_frame[2].len = 0; R->g2lo_valid = 0; R->g2lo_mask = 0; R->g2_has_money = 0;
}
// ---- Ready gating: the host game must see the (single) Guest seat ready only when BOTH guests are ----
static void r_ready(Relay *R, unsigned g, const uint8_t *f, uint32_t n) {
    if (n < 18) { RLOG(R, "PLAN3 READY g%u: malformed Ready (%u bytes): %s", g, n, g == 1 ? "forwarded unchanged" : "dropped"); if (g == 1) r_emit(R, SINK_HOST, f, n); return; }
    int fl = f[17] != 0;
    R->rd_flag[g] = fl; R->rd_frame[g].len = 0; pb_add(&R->rd_frame[g], f, n);
    if (fl) {
        if (R->rd_flag[1] && R->rd_flag[2]) {
            if (!R->rd_sent) { r_emit(R, SINK_HOST, R->rd_frame[1].p, (uint32_t)R->rd_frame[1].len); R->rd_sent = 1;
                RLOG(R, "PLAN3 READY: guest %u is ready and the other guest already is: the host game now sees the Guest seat READY (guest 1's Ready frame)", g); }
            else RLOG(R, "PLAN3 READY: guest %u ready again (the host game already sees the Guest seat ready)", g);
        } else RLOG(R, "PLAN3 READY: guest %u is ready; HELD until guest %u is ready too (the host game still sees the Guest seat NOT ready)", g, g == 1 ? 2u : 1u);
    } else {
        if (R->rd_sent) { r_emit(R, SINK_HOST, f, n); R->rd_sent = 0; RLOG(R, "PLAN3 READY: guest %u is NOT ready any more: un-ready passed on, the host game sees the Guest seat not ready", g); }
        else RLOG(R, "PLAN3 READY: guest %u is not ready (the host game never saw the Guest seat ready: nothing to pass on)", g);
    }
}

// ---- seals ----
static void r_send_seal_g2(Relay *R) {
    if (!R->g2_joined) return;
    int64_t A = i64min(R->hostA, R->g1A);
    if (A < R->sentA_g2) { RLOG(R, "SEAL_G2 would go backwards (A=%lld sent=%lld hostA=%lld g1A=%lld): suppressed", (long long)A, (long long)R->sentA_g2, (long long)R->hostA, (long long)R->g1A); return; }
    if (A == R->sentA_g2 && R->hostB == R->sentB_g2) return;
    uint8_t f[17]; f[0] = K_SEAL; wr64(f + 1, (uint64_t)A); wr64(f + 9, (uint64_t)R->hostB);
    R->sentA_g2 = A; R->sentB_g2 = R->hostB; R->n_seal_out++;
    if (rl_should_log(R->n_seal_out))
        RLOG(R, "SEAL_G2 #%llu A=%lld (hostA=%lld g1A=%lld) B=%lld", (unsigned long long)R->n_seal_out, (long long)A, (long long)R->hostA, (long long)R->g1A, (long long)R->hostB);
    r_emit(R, SINK_G2, f, 17);
}
// merged Seal for the host game: A = min(G1 A, G2 A) while G2 gates. Never lowered below what was already sent.
static void r_seal_to_host(Relay *R) {
    int64_t A = g2_gate(R) ? i64min(R->g1A, R->g2A) : R->g1A;
    if (A < R->sentA_host) A = R->sentA_host;
    R->sentA_host = A; R->n_seal_host++;
    uint8_t f[17]; f[0] = K_SEAL; wr64(f + 1, (uint64_t)A); wr64(f + 9, (uint64_t)R->g1B);
    if (rl_should_log(R->n_seal_host)) RLOG(R, "SEAL_HOST #%llu A=%lld (g1A=%lld g2A=%lld gate=%d) B=%lld", (unsigned long long)R->n_seal_host, (long long)A, (long long)R->g1A, (long long)R->g2A, g2_gate(R), (long long)R->g1B);
    r_emit(R, SINK_HOST, f, 17);
}
static void r_seal_to_g1(Relay *R) {
    int64_t A = g2_gate(R) ? i64min(R->hostA, R->g2A) : R->hostA;
    if (A < R->sentA_g1) A = R->sentA_g1;
    R->sentA_g1 = A; R->n_seal_g1++;
    uint8_t f[17]; f[0] = K_SEAL; wr64(f + 1, (uint64_t)A); wr64(f + 9, (uint64_t)R->hostB);
    if (rl_should_log(R->n_seal_g1)) RLOG(R, "SEAL_G1 #%llu A=%lld (hostA=%lld g2A=%lld gate=%d) B=%lld", (unsigned long long)R->n_seal_g1, (long long)A, (long long)R->hostA, (long long)R->g2A, g2_gate(R), (long long)R->hostB);
    r_emit(R, SINK_G1, f, 17);
}

// ---- Cmd emitters ----
static int cmd_ok(const uint8_t *f, uint32_t n) { return n >= 17 && (uint64_t)rd32(f + 13) + 17 <= n; }

// renumber a Cmd for G2 (one running counter); foreign = G1-origin (bit 31 + ORIGIN frame)
static void r_emit_cmd_g2(Relay *R, const uint8_t *f, uint32_t n, int foreign, unsigned gidx) {
    uint8_t *t = (uint8_t *)malloc(n); if (!t) return;
    uint32_t oseq = rd32(f + 9), nseq = R->g2seq++;
    if (foreign) { uint8_t o[6]; o[0] = K_ORIGIN; o[1] = (uint8_t)gidx; wr32(o + 2, oseq); r_emit(R, SINK_G2, o, 6); }
    memcpy(t, f, n);
    wr32(t + 9, nseq | (foreign ? FOREIGN_BIT : 0));
    RLOG(R, "CMD_G2 %s tick=%lld orig_seq=%u -> g2_seq=%u%s len=%u", foreign ? "G1-origin" : "host-origin", (long long)rd64(f + 1), oseq, nseq, foreign ? "|bit31" : "", rd32(f + 13));
    r_emit(R, SINK_G2, t, n); free(t);
}
// Cmd into the host game's merged guest stream
static void r_cmd_to_host(Relay *R, const uint8_t *f, uint32_t n, unsigned gidx) {
    uint8_t *t = (uint8_t *)malloc(n); if (!t) return;
    uint32_t oseq = rd32(f + 9), nseq = R->hseq++;
    MapEnt *m = &R->hmap[nseq & 4095]; m->tick = (int64_t)rd64(f + 1); m->mseq = nseq; m->orig = oseq; m->gidx = (uint8_t)gidx; m->used = 1;
    memcpy(t, f, n); wr32(t + 9, nseq);
    RLOG(R, "CMD_HOST g%u-origin tick=%lld orig_seq=%u -> merged_seq=%u len=%u", gidx, (long long)rd64(f + 1), oseq, nseq, rd32(f + 13));
    r_emit(R, SINK_HOST, t, n); free(t);
}
// Cmd into the host->G1 stream: host-origin (foreign=0) or G2-origin (foreign=1: bit 31 + ORIGIN frame)
static void r_cmd_to_g1(Relay *R, const uint8_t *f, uint32_t n, int foreign, unsigned gidx) {
    uint8_t *t = (uint8_t *)malloc(n); if (!t) return;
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

// ---- hash comparison: host vs G1 (HASHCHECK_G1, informational) and host vs G2 (HASHCHECK) ----
static void r_hash_check(Relay *R, int64_t tick) {
    HEnt *h = &R->hostH[tick & 255];
    if (!h->valid || h->tick != tick) return;
    HEnt *g1 = &R->g1H[tick & 255], *g2 = &R->g2H[tick & 255];
    if (g1->valid && g1->tick == tick && !g1->chk_g1) {
        int ok = h->hash == g1->hash; g1->chk_g1 = 1;
        if (ok) R->match_g1++; else R->mismatch_g1++;
        RLOG(R, "HASHCHECK_G1 tick=%lld host=%016llx g1=%016llx %s", (long long)tick, (unsigned long long)h->hash, (unsigned long long)g1->hash, ok ? "MATCH" : "MISMATCH");
    }
    if (g2->valid && g2->tick == tick && !g2->chk_g2) {
        int ok = h->hash == g2->hash; g2->chk_g2 = 1;
        if (ok) R->match++; else R->mismatch++;
        RLOG(R, "HASHCHECK tick=%lld host=%016llx g2=%016llx %s", (long long)tick, (unsigned long long)h->hash, (unsigned long long)g2->hash, ok ? "MATCH" : "MISMATCH");
    }
}

// ---- stage 5: POOL3CHECK. P_g2 is outside the game's own hash, so every machine hashes P_g2's 39 stock floats at the ticks the game hashes;
// guests send {tick,hash} on the control channel; the host DLL compares host / g1 / g2 here. who: 0 host, 1 g1, 2 g2.
static void relay_p3_note(Relay *R, int who, int64_t tick, uint64_t hash) {
    if (who < 0 || who > 2) return;
    int ix = (int)(tick & 255);
    if (R->p3h[ix].tick != tick) { memset(&R->p3h[ix], 0, sizeof R->p3h[ix]); R->p3h[ix].tick = tick; }
    R->p3h[ix].h[who] = hash; R->p3h[ix].have[who] = 1;
    if (R->p3h[ix].done) return;
    int need_g2 = R->g2_live;
    if (!R->p3h[ix].have[0] || !R->p3h[ix].have[1] || (need_g2 && !R->p3h[ix].have[2])) return;
    int ok = R->p3h[ix].h[0] == R->p3h[ix].h[1] && (!need_g2 || R->p3h[ix].h[0] == R->p3h[ix].h[2]);
    R->p3h[ix].done = 1;
    if (ok) R->p3_match++; else R->p3_mismatch++;
    char g2s[24]; if (need_g2) snprintf(g2s, sizeof g2s, "%016llx", (unsigned long long)R->p3h[ix].h[2]); else snprintf(g2s, sizeof g2s, "-");
    RLOG(R, "POOL3CHECK tick=%lld host=%016llx g1=%016llx g2=%s %s", (long long)tick, (unsigned long long)R->p3h[ix].h[0], (unsigned long long)R->p3h[ix].h[1], g2s, ok ? "MATCH" : "MISMATCH");
}

// ---- stage 5: mode negotiation (pure). Every machine must agree on pool3 on/off; any disagreement => OFF on all three (stage 4 behaviour).
// returns 1 = ON. s1_up: the host game has a guest-1 connection; g2_joined: G2 is joined to the relay. why: text for the log
static int p3neg_decide(const P3Neg *N, int s1_up, int g2_joined, char *why, size_t wn) {
    if (!N->host_want) { snprintf(why, wn, "host has ZAR_POOL3 off"); return 0; }
    if (!N->host_ok) { snprintf(why, wn, "host runtime verification of the game code failed"); return 0; }
    for (int i = 1; i <= 2; i++) {
        int need = i == 1 ? s1_up : g2_joined;
        const P3Peer *p = &N->g[i];
        if (!need && !p->present) continue;
        if (!p->present) { snprintf(why, wn, "guest %d is connected to the game but sent no pool3 hello (its ZAR_POOL3 is off or it runs an older DLL)", i); return 0; }
        if (!p->want) { snprintf(why, wn, "guest %d has ZAR_POOL3 off", i); return 0; }
        if (!p->ok) { snprintf(why, wn, "guest %d runtime verification of the game code failed", i); return 0; }
        if (p->tag != N->tag) { snprintf(why, wn, "guest %d runs a different pool3 build (tag %08x vs %08x)", i, p->tag, N->tag); return 0; }
    }
    snprintf(why, wn, "host and %s%s%s agree", N->g[1].present || s1_up ? "guest 1" : "(no guest 1)", g2_joined || N->g[2].present ? " and guest 2" : "", "");
    return 1;
}
static int p3neg_peer_ok(const P3Neg *N, int i) { const P3Peer *p = &N->g[i]; return p->present && p->want && p->ok && p->tag == N->tag; }
// control frames
static uint32_t p3_enc_hello(uint8_t *f, unsigned gidx, int want, int ok, uint32_t tag) { f[0] = K_P3_HELLO; f[1] = (uint8_t)gidx; f[2] = (uint8_t)want; f[3] = (uint8_t)ok; wr32(f + 4, tag); return 8; }
static uint32_t p3_enc_hello2(uint8_t *f, unsigned gidx, int want, int ok, uint32_t tag, int plan) { uint32_t n = p3_enc_hello(f, gidx, want, ok, tag); f[8] = (uint8_t)plan; return n + 1; }   // stage 6: byte 8 = ZAR_PLAN3
static uint32_t p3_enc_mode(uint8_t *f, int final_, int mode) { f[0] = K_P3_MODE; f[1] = (uint8_t)final_; f[2] = (uint8_t)mode; return 3; }
static uint32_t p3_enc_hash(uint8_t *f, int64_t tick, uint64_t h) { f[0] = K_P3_HASH; wr64(f + 1, (uint64_t)tick); wr64(f + 9, h); return 17; }
// ---- stall diagnostics: call periodically (any thread holding the relay lock) ----
static void relay_tick(Relay *R, int64_t now_ms) {
    R->now_ms = now_ms;
    if (!R->n_starts || (R->hostB <= 0 && R->hostA <= 0)) return;
    if (now_ms - R->stallT < 2000) return;
    if (R->stall_logs >= 6 || now_ms - R->stall_last < 5000) return;
    int64_t mergedA = g2_gate(R) ? i64min(R->g1A, R->g2A) : R->g1A;
    R->stall_logs++; R->stall_last = now_ms;
    if (mergedA <= R->hostB) {
        const char *who = !g2_gate(R) ? "G1" : (R->g1A < R->g2A ? "G1" : (R->g1A > R->g2A ? "G2" : "G1 and G2 (equal)"));
        RLOG(R, "STALL host tick=%lld has not advanced for %lldms; it waits for guest seals: merged A=%lld (g1A=%lld g1B=%lld, g2A=%lld g2B=%lld, g2 gating=%d) -> minimum seal is from %s",
             (long long)R->hostB, (long long)(now_ms - R->stallT), (long long)mergedA, (long long)R->g1A, (long long)R->g1B, (long long)R->g2A, (long long)R->g2B, g2_gate(R), who);
    } else {
        RLOG(R, "STALL host tick=%lld has not advanced for %lldms but guest seals are not the limit (merged A=%lld > tick; host own seal A=%lld): host paused / menu hold / slow frame / battle over",
             (long long)R->hostB, (long long)(now_ms - R->stallT), (long long)mergedA, (long long)R->hostA);
    }
}

// ---- frame from the host game's outgoing (host -> G1) stream ----
static void r_to_g1(Relay *R, const uint8_t *f, uint32_t n) { if (R->tx_eng) r_emit(R, SINK_G1, f, n); }
static void r_host_frame(Relay *R, const uint8_t *f, uint32_t n) {
    if (n < 1) return;
    uint8_t k = f[0];
    if (R->dumpf) r_dump(R, "host->G1 (observed in the host game's outgoing stream)", f, n);
    switch (k) {
    case K_HELLO: rb_set(&R->c_hello, f, n); R->have_hello = 1; RLOG(R, "cached host Hello (%u bytes)", n); r_to_g1(R, f, n); return;
    case K_WHERE: rb_set(&R->c_where, f, n); R->have_where = 1; break;
    case K_RULES: rb_set(&R->c_rules, f, n); R->have_rules = 1; break;
    case K_PLAN:
        rb_set(&R->c_plan, f, n);  R->have_plan = 1;
        { PlanFr pf; if (plan_parse(f, n, &pf)) R->pl_host_ack = pf.b; }
        if ((plan3_on_fn(R) || R->pm.inited) && R->tx_eng) { r_plan_from_host(R, f, n); return; }
        break;
    case K_PING: case K_PONG: r_to_g1(R, f, n); return;       // never mirrored to G2
    case K_SEAL:
        if (n >= 17) {
            int64_t A = (int64_t)rd64(f + 1), B = (int64_t)rd64(f + 9);
            R->hostA = A; R->hostB = B;
            if (B != R->stallB) { R->stallB = B; R->stallT = R->now_ms; R->stall_logs = 0; }
            if (R->tx_eng) r_seal_to_g1(R);
            r_send_seal_g2(R);
        } else r_to_g1(R, f, n);
        return;
    case K_CMD:
        if (!cmd_ok(f, n)) { RLOG(R, "host Cmd malformed (n=%u): not mirrored", n); r_to_g1(R, f, n); return; }
        R->n_cmd_host++; R->host_raw_next = rd32(f + 9) + 1;
        if (R->tx_eng) r_cmd_to_g1(R, f, n, 0, 0); else R->gseq = rd32(f + 9) + 1;
        if (R->g2_joined) r_emit_cmd_g2(R, f, n, 0, 0);
        return;
    case K_HASH:
        if (n >= 17) {
            int64_t t = (int64_t)rd64(f + 1); HEnt *h = &R->hostH[t & 255];
            h->tick = t; h->hash = rd64(f + 9); h->valid = 1; h->chk_g1 = h->chk_g2 = 0;
            r_hash_check(R, t);
        }
        break;
    case K_START: {
        R->n_starts++;
        if (plan3_on_fn(R) && R->g2_joined) {     // stage 6: G2's loadout decision, frozen now (or already at the host's Start function), goes in-stream AHEAD of Start
            r_fz_event(R, 1);
            if (R->fz.frame_ok && R->tx_eng) r_emit_loadout(R);
            else RLOG(R, "PLAN3 LOADOUT frame NOT sent (frame_ok=%d tx_eng=%d): guests copy the Guest seat for P_g2", R->fz.frame_ok, R->tx_eng);
        }
        pm_reset(&R->pm); R->pl_host_ack = 0; R->rd_flag[1] = R->rd_flag[2] = R->rd_sent = R->g1_ready_obs = 0;
        relay_battle_reset(R);
        R->merge = R->allow_merge && R->g2_joined && !R->g2_reject && (!R->p3_on || R->p3_g2_ok);
        R->g2_live = R->merge;
        if (R->merge) R->g2_holding = !(R->rx_eng && R->tx_eng);
        RLOG(R, "host Start #%llu: seq counters + seal/hash state reset; merge=%d (G2 %s%s)", (unsigned long long)R->n_starts, R->merge,
             R->g2_joined ? "joined" : "not joined", R->g2_joined && !R->allow_merge ? ", but host hooks not verified -> spectator only" : (R->g2_joined && R->p3_on && !R->p3_g2_ok ? ", but pool3 is ON and G2 did not announce a matching pool3 setup -> spectator only" : ""));
        if (R->g2_joined && !R->merge) RLOG(R, "G2 is not part of this battle's merge (joined too late or merge not allowed): G2 input ignored");
        break;
    }
    default: break;
    }
    r_to_g1(R, f, n);
    if (R->g2_joined) r_emit(R, SINK_G2, f, n);
}

// ---- frame from G1 -> host stream ----
static void r_g1_frame(Relay *R, const uint8_t *f, uint32_t n) {
    if (n < 1) return;
    uint8_t k = f[0];
    if (R->dumpf) r_dump(R, "G1->host (observed on the host<->G1 socket)", f, n);
    switch (k) {
    case K_CMD:
        if (!cmd_ok(f, n)) { RLOG(R, "G1 Cmd malformed (n=%u)", n); if (R->rx_eng) r_emit(R, SINK_HOST, f, n); return; }
        {   uint32_t oseq = rd32(f + 9);
            R->n_cmd_g1++; R->g1_raw_next = oseq + 1;
            RLOG(R, "G1CMD tick=%lld seq=%u len=%u (forwarded to G2 as foreign: %s)", (long long)rd64(f + 1), oseq, rd32(f + 13), R->g2_joined ? "yes" : "no, G2 not joined");
            if (R->rx_eng) r_cmd_to_host(R, f, n, 1); else R->hseq = oseq + 1;
            if (R->g2_joined) r_emit_cmd_g2(R, f, n, 1, 1);
        }
        return;
    case K_SEAL:
        if (n >= 17) {
            int64_t A = (int64_t)rd64(f + 1), B = (int64_t)rd64(f + 9);
            if (A > R->g1A) R->g1A = A;
            if (B > R->g1B) R->g1B = B;
            if (R->rx_eng) r_seal_to_host(R);
            r_send_seal_g2(R);
        } else if (R->rx_eng) r_emit(R, SINK_HOST, f, n);
        return;
    case K_PING: case K_PONG: break;
    case K_HASH:
        if (n >= 17) {
            int64_t t = (int64_t)rd64(f + 1); HEnt *g = &R->g1H[t & 255];
            g->tick = t; g->hash = rd64(f + 9); g->valid = 1; g->chk_g1 = g->chk_g2 = 0;
            r_hash_check(R, t);
        }
        break;
    case K_MENU_OFF:     // per-side release: G1's hold belongs to the shared Guest seat; G2 applies it to ITS Guest side
        if (n >= 9) {
            R->n_menuoff_g1++;
            RLOG(R, "G1 Menu_Off tick=%lld -> G2 as private kind 0x%02X (%s)", (long long)rd64(f + 1), K_FOREIGN_MENU_OFF, R->g2_joined ? "forwarded" : "G2 not joined");
            if (R->g2_joined) { uint8_t t[9]; memcpy(t, f, 9); t[0] = K_FOREIGN_MENU_OFF; r_emit(R, SINK_G2, t, 9); }
        }
        break;
    case K_PLAN_EDIT:     // stage 6: with the planning paths engaged G1's edit counter is renumbered into the merged space
        if (R->rx_eng && (R->pm.inited || plan3_on_fn(R))) { r_plan_edit(R, 1, f, n); return; }
        { PlanFr pf; if (plan_parse(f, n, &pf)) R->pm.last_orig[1] = pf.a; }        // passthrough: remember G1's counter (identity region)
        goto g1_default;
    case K_READY:
        if (n >= 18) { R->g1_ready_obs = f[17] != 0; R->rd_frame[1].len = 0; pb_add(&R->rd_frame[1], f, n); }
        if (R->rx_eng && plan3_on_fn(R) && R->g2_joined && !R->g2_reject) { r_ready(R, 1, f, n); return; }
        goto g1_default;
    case K_SPEED: case K_RESUME: case K_RETRY:   // side-agnostic handlers on the receiver: forwarded unchanged, in order
        RLOG(R, "G1 %s(%u) len=%u -> forwarded to G2 unchanged (%s)", kind_name(k), k, n, R->g2_joined ? "yes" : "G2 not joined");
        if (R->g2_joined) r_emit(R, SINK_G2, f, n);
        break;
    default:
    g1_default:
        R->cnt_g1[k & 31]++;
        if (rl_should_log(R->cnt_g1[k & 31]) && k != K_CURSOR)
            RLOG(R, "G1_CTRL %s(%u) len=%u not forwarded to G2 (count %llu)", kind_name(k), k, n, (unsigned long long)R->cnt_g1[k & 31]);
        break;
    }
    if (R->rx_eng) r_emit(R, SINK_HOST, f, n);
}

// ---- frame from G2 ----
static int g2_acting(const Relay *R) { return R->g2_live && R->rx_eng && R->tx_eng; }
static void r_g2_frame(Relay *R, const uint8_t *f, uint32_t n) {
    if (n < 1) return;
    uint8_t k = f[0];
    if (R->dumpf) r_dump(R, "G2->relay (observed on the G2 socket)", f, n);
    switch (k) {
    case K_HELLO:
        if (R->g2_joined) { RLOG(R, "G2 sent a second Hello: ignored"); return; }
        RLOG(R, "G2 Hello received (%u bytes, proto=%u)", n, n >= 5 ? rd32(f + 1) : 0);
        if (!R->have_hello) {
            RLOG(R, "G2 REJECTED: no host<->G1 session yet (no host Hello cached). Constraint: start host, then guest 1, THEN guest 2.");
            R->g2_reject = 1; return;
        }
        r_emit(R, SINK_G2, R->c_hello.p, (uint32_t)R->c_hello.len);
        if (R->have_where) r_emit(R, SINK_G2, R->c_where.p, (uint32_t)R->c_where.len);
        if (R->have_rules) r_emit(R, SINK_G2, R->c_rules.p, (uint32_t)R->c_rules.len);
        R->g2_joined = 1;
        if (R->have_plan)  r_send_plan_g2(R);
        RLOG(R, "G2 handshake: sent cached Hello%s%s%s; live mirroring ON (G2 takes part in the NEXT battle start)", R->have_where ? ", Where" : " (no Where!)", R->have_rules ? ", Rules" : " (no Rules!)", R->have_plan ? ", Plan" : " (no Plan yet)");
        if (R->n_starts && R->merge == 0) RLOG(R, "NOTE: a battle may already be running (host Start seen earlier); G2 joined after it and will not act in it");
        return;
    case K_PING: {
        uint8_t *t = (uint8_t *)malloc(n); if (!t) return;
        memcpy(t, f, n); t[0] = K_PONG; r_emit(R, SINK_G2, t, n); free(t); return;
    }
    case K_PONG: return;
    case K_SEAL:
        if (n >= 17) {
            int64_t A = (int64_t)rd64(f + 1), B = (int64_t)rd64(f + 9);
            R->cnt_g2[K_SEAL]++;
            if (!R->g2_live) return;     // not part of this battle: ignored
            if (A > (R->hostA > R->g1A ? R->hostA : R->g1A) + 300) { RLOG(R, "G2 Seal A=%lld B=%lld ignored: far ahead of host/G1 (hostA=%lld g1A=%lld): stale seal of a previous battle?", (long long)A, (long long)B, (long long)R->hostA, (long long)R->g1A); return; }
            if (A > R->g2A) R->g2A = A;
            if (B > R->g2B) R->g2B = B;
            if ((R->cnt_g2[K_SEAL] % 300) == 1) RLOG(R, "G2 Seal #%llu A=%lld B=%lld (host A=%lld B=%lld, g1 A=%lld)", (unsigned long long)R->cnt_g2[K_SEAL], (long long)R->g2A, (long long)R->g2B, (long long)R->hostA, (long long)R->hostB, (long long)R->g1A);
            // G2's seal may raise the minimum for the host and for G1 (every earlier G2 Cmd is already queued in order)
            if (R->rx_eng && i64min(R->g1A, R->g2A) > R->sentA_host) r_seal_to_host(R);
            if (R->tx_eng && i64min(R->hostA, R->g2A) > R->sentA_g1) r_seal_to_g1(R);
        }
        return;
    case K_HASH:
        if (n >= 17) {
            int64_t t = (int64_t)rd64(f + 1); HEnt *g = &R->g2H[t & 255];
            g->tick = t; g->hash = rd64(f + 9); g->valid = 1; g->chk_g1 = g->chk_g2 = 0;
            r_hash_check(R, t);
        }
        return;
    case K_CMD:
        if (!R->g2_live) { if (!R->cnt_g2[K_CMD]++) RLOG(R, "G2 Cmd(4) from G2 tick=%lld DROPPED: G2 is not part of this battle's merge - G2 will diverge", n >= 9 ? (long long)rd64(f + 1) : -1LL); R->n_g2_dropped++; return; }
        if (!cmd_ok(f, n)) { RLOG(R, "G2 Cmd malformed (n=%u): dropped", n); return; }
        if (!(R->rx_eng && R->tx_eng)) { RLOG(R, "G2 Cmd tick=%lld DROPPED: host paths not engaged yet (should not happen: G2 is held back until both are) - G2 will diverge", (long long)rd64(f + 1)); R->n_g2_dropped++; return; }
        if ((int64_t)rd64(f + 1) <= R->g2A) { RLOG(R, "G2 Cmd tick=%lld DROPPED: not after G2's own sealed tick %lld (protocol violation, would kill the session)", (long long)rd64(f + 1), (long long)R->g2A); R->n_g2_dropped++; return; }
        R->n_cmd_g2++;
        RLOG(R, "G2CMD tick=%lld seq=%u len=%u -> host (merged) and G1 (foreign)", (long long)rd64(f + 1), rd32(f + 9), rd32(f + 13));
        r_cmd_to_host(R, f, n, 2);
        r_cmd_to_g1(R, f, n, 1, 2);
        return;
    case K_MENU_OFF:
        if (!g2_acting(R)) { if (!R->cnt_g2[k & 31]++) RLOG(R, "G2 Menu_Off dropped: G2 not acting"); return; }
        if (n >= 9) {
            RLOG(R, "G2 Menu_Off tick=%lld -> host (plain Menu_Off) and G1 (private kind 0x%02X)", (long long)rd64(f + 1), K_FOREIGN_MENU_OFF);
            r_emit(R, SINK_HOST, f, n);
            uint8_t t[9]; memcpy(t, f, 9); t[0] = K_FOREIGN_MENU_OFF; r_emit(R, SINK_G1, t, 9);
        }
        return;
    case K_SPEED: case K_RESUME: case K_RETRY:
        if (!g2_acting(R)) { if (!R->cnt_g2[k & 31]++) RLOG(R, "G2 %s(%u) dropped: G2 not acting", kind_name(k), k); return; }
        RLOG(R, "G2 %s(%u) len=%u -> host and G1 unchanged", kind_name(k), k, n);
        r_emit(R, SINK_HOST, f, n); r_emit(R, SINK_G1, f, n);
        return;
    case K_PLAN_WANT:
        if (R->have_plan) { r_send_plan_g2(R); RLOG(R, "G2 Plan_Want: answered with cached Plan (%zu bytes)", R->c_plan.len); }
        else RLOG(R, "G2 Plan_Want: no Plan cached yet, no reply");
        return;
    case K_PLAN_EDIT:     // stage 6: G2's planning edits reach the host game
        if (plan3_on_fn(R) && R->g2_joined) {
            if (!(R->rx_eng && R->tx_eng)) { R->n_pl_dropped++; RLOG(R, "PLAN3 G2 Plan_Edit len=%u DROPPED: planning paths not engaged yet (engagement happens at the next host game recv/send); G2 will retry/time out", n); return; }
            r_plan_edit(R, 2, f, n); return;
        }
        goto g2_default;
    case K_READY:
        if (plan3_on_fn(R) && R->g2_joined && R->rx_eng && R->tx_eng) { r_ready(R, 2, f, n); return; }
        goto g2_default;
    default:
    g2_default:
        R->cnt_g2[k & 31]++;
        if (k != K_CURSOR && rl_should_log(R->cnt_g2[k & 31]))
            RLOG(R, "G2_DROP %s(%u) len=%u (count %llu) [planning/lobby edits from G2 are not forwarded: stage 4B]", kind_name(k), k, n, (unsigned long long)R->cnt_g2[k & 31]);
        return;
    }
}

static void relay_feed_host_out(Relay *R, const void *d, size_t n) {
    const uint8_t *f; uint32_t fl; int r;
    fa_feed(&R->host_out, d, n);
    while ((r = fa_next(&R->host_out, &f, &fl)) == 1) r_host_frame(R, f, fl);
    if (r < 0) { RLOG(R, "host_out stream desync: parser stopped (mirroring to G2 stops)"); R->g2_reject = 1; }
}
static void relay_feed_g1_in(Relay *R, const void *d, size_t n) {
    const uint8_t *f; uint32_t fl; int r;
    fa_feed(&R->g1_in, d, n);
    while ((r = fa_next(&R->g1_in, &f, &fl)) == 1) r_g1_frame(R, f, fl);
    if (r < 0) { RLOG(R, "g1_in stream desync: parser stopped"); R->g2_reject = 1; }
}
static void relay_feed_g2_in(Relay *R, const void *d, size_t n) {
    const uint8_t *f; uint32_t fl; int r;
    fa_feed(&R->g2_in, d, n);
    while ((r = fa_next(&R->g2_in, &f, &fl)) == 1) r_g2_frame(R, f, fl);
    if (r < 0) { RLOG(R, "g2_in stream desync"); R->g2_reject = 1; }
}

// =====================================================================================
// HostIO: the recv/send hook logic for S1 (the socket between the host game and guest 1), independent of Winsock.
// The caller holds the relay lock around every call. real_recv/real_send are the game's own recv/send (non-blocking socket).
// =====================================================================================
typedef struct HostIO {
    Relay *R;
    void *ud;
    int (*real_recv)(void *ud, char *b, int len, int *err);          // >0 bytes, 0 = EOF, -1 + *err
    int (*real_send)(void *ud, const char *b, int len, int *err);
    void (*emit_g2)(void *ud, const uint8_t *f, uint32_t n);
    RBuf rxq; size_t rxpos;        // frames (with length prefix) for the host game's recv
    RBuf txq; size_t txpos;        // bytes still to be written to S1
    int rx_eof, rx_err, tx_err;
    uint8_t tmp[16384];
    uint64_t n_spliced_calls, n_tx_partial, n_tx_wb;
} HostIO;

static void hio_emit(void *ud, int sink, const uint8_t *f, uint32_t n) {
    HostIO *H = (HostIO *)ud; uint8_t h[4]; wr32(h, n);
    if (sink == SINK_G2) { if (H->emit_g2) H->emit_g2(H->ud, f, n); }
    else if (sink == SINK_G1) { rb_add(&H->txq, h, 4); rb_add(&H->txq, f, n); }
    else { rb_add(&H->rxq, h, 4); rb_add(&H->rxq, f, n); }
}
static void hio_init(HostIO *H, Relay *R, void *ud, int (*rr)(void *, char *, int, int *), int (*rs)(void *, const char *, int, int *), void (*eg2)(void *, const uint8_t *, uint32_t)) {
    memset(H, 0, sizeof *H); H->R = R; H->ud = ud; H->real_recv = rr; H->real_send = rs; H->emit_g2 = eg2;
    R->emit = hio_emit; R->ud = H;
}
static void hio_reset(HostIO *H) { H->rxq.len = H->rxpos = 0; H->txq.len = H->txpos = 0; H->rx_eof = H->rx_err = H->tx_err = 0; }

// engage / disengage the two paths. Only at frame boundaries; the returning transitions need empty queues.
static void hio_modes(HostIO *H) {
    Relay *R = H->R;
    int rx_empty = H->rxq.len == H->rxpos && !H->rx_eof && !H->rx_err;
    int tx_empty = H->txq.len == H->txpos && !H->tx_err;
    int rx_b = fa_at_boundary(&R->g1_in), tx_b = fa_at_boundary(&R->host_out);
    int pw = plan_wanted(R);                                   // stage 6: G2 joined and plan3 negotiated => planning paths are engaged too
    if (pw && !R->rx_eng && !R->tx_eng && rx_b && tx_b && tx_empty) {       // both together: G1's counters and the Plan acks must be rewritten from the same frame boundary on
        R->rx_eng = R->tx_eng = 1;
        RLOG(R, "PLAN3: planning paths ENGAGED at frame boundary (G2 joined, plan3 negotiated; merge=%d): G1/G2 Plan_Edits are renumbered, Plans carry per-guest acks, Ready is gated", R->merge);
        r_plan_engaged(R);
    } else {
        if (!R->rx_eng && R->merge && rx_b) { R->rx_eng = 1; RLOG(R, "RX path ENGAGED at frame boundary (host game now receives the merged guest stream; next merged seq=%u)", R->hseq); }
        else if (R->rx_eng && rx_empty && rx_b && (!R->merge || (!R->g2_live && R->hseq == R->g1_raw_next)) && !pw && !plan_skewed(R)) {
            R->rx_eng = 0; RLOG(R, "RX path back to PASSTHROUGH at frame boundary (merge=%d, seq offset 0)", R->merge); }
        if (!R->tx_eng && R->merge && tx_b && tx_empty) { R->tx_eng = 1; RLOG(R, "TX path ENGAGED at frame boundary (host->G1 stream is rewritten; next seq=%u)", R->gseq); }
        else if (R->tx_eng && tx_empty && tx_b && (!R->merge || (!R->g2_live && R->gseq == R->host_raw_next)) && !pw && !plan_skewed(R)) {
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
        if (r > 0) { relay_feed_g1_in(R, H->tmp, (size_t)r); if (R->g1_in.bad) H->rx_err = HIO_ABORTED; }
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
// G2 input arrived (worker thread, relay lock held): feed it, then push anything it produced for S1 out immediately
static void hio_feed_g2(HostIO *H, const void *d, size_t n) { relay_feed_g2_in(H->R, d, n); hio_flush_tx(H); }
#endif

