// relay.h - pure (no Windows) frame logic for the stage-3 spectator relay.
// Used by zarhook.c (in the game) and by test\test.c (offline unit tests).
#ifndef RELAY_H
#define RELAY_H
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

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

// Private (relay -> G2 DLL only) kind: G1's Menu_Off. Body identical to Menu_Off (i64 hold tick). The G2 DLL strips it
// and applies the Guest-side release itself; the game never sees this kind.
#define K_FOREIGN_MENU_OFF 0xF5
#define RELAY_MAX_FRAME 0x800000u
#define FOREIGN_BIT 0x80000000u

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

// =====================================================================================
// guest2 receive side: whole frames only, foreign-bit stripping, foreign (tick,seq) set
// =====================================================================================
typedef struct { int64_t tick; int32_t seq; int used; } FEnt;
typedef struct {
    FrameAsm in; RBuf outq; size_t opos;
    int stop;               // a Start frame is queued; hold further frames until it has been delivered
    FEnt fe[64]; int fe_next;
    struct { size_t at; int64_t tick; } act[16]; int nact;   // deferred Menu_Off releases: run once bytes before `at` were handed over
    uint64_t n_foreign;
    void (*logf)(const char *fmt, ...);
} G2Rx;

static void g2rx_clear_foreign(G2Rx *x) { memset(x->fe, 0, sizeof x->fe); x->fe_next = 0; }
static void g2rx_process(G2Rx *x) {
    const uint8_t *f; uint32_t n; int r;
    while (!x->stop && (r = fa_next(&x->in, &f, &n)) == 1) {
        if (n >= 9 && f[0] == K_FOREIGN_MENU_OFF) {
            if (x->nact < 16) { x->act[x->nact].at = x->outq.len; x->act[x->nact].tick = (int64_t)rd64(f + 1); x->nact++; }
            if (x->logf) x->logf("FOREIGN_MENU_OFF tick=%lld stripped; Guest-side release deferred until the preceding frames were handed to the game", (long long)rd64(f + 1));
            continue;
        }
        uint8_t hdr[4]; wr32(hdr, n);
        size_t at = x->outq.len;
        rb_add(&x->outq, hdr, 4); rb_add(&x->outq, f, n);
        if (n >= 1 && f[0] == K_CMD && n >= 17) {
            uint8_t *q = x->outq.p + at + 4;
            uint32_t seq = rd32(q + 9);
            if (seq & FOREIGN_BIT) {
                seq &= ~FOREIGN_BIT; wr32(q + 9, seq);
                FEnt *e = &x->fe[x->fe_next++ & 63];
                e->tick = (int64_t)rd64(q + 1); e->seq = (int32_t)seq; e->used = 1; x->n_foreign++;
                if (x->logf) x->logf("FOREIGN_MARK tick=%lld seq=%u (bit31 cleared before the game sees it)", (long long)e->tick, seq);
            }
        } else if (n >= 1 && f[0] == K_START) {
            x->stop = 1;
            if (x->logf) x->logf("G2RX Start frame: delivery paused after it; foreign set cleared at next recv");
        }
    }
    if (r < 0 && x->logf) x->logf("G2RX stream desync (frame length > limit); no more frames will be delivered");
}
static void g2rx_feed(G2Rx *x, const void *d, size_t n) { fa_feed(&x->in, d, n); g2rx_process(x); }
// copy up to cap queued bytes (whole frames are queued, a frame may still be split across calls if cap is small)
static int g2rx_take(G2Rx *x, uint8_t *dst, int cap) {
    if (x->opos == x->outq.len) {
        for (int i = 0; i < x->nact; i++) x->act[i].at = 0;
        x->outq.len = 0; x->opos = 0;
        if (x->stop) { x->stop = 0; g2rx_clear_foreign(x); g2rx_process(x); }
    }
    size_t avail = x->outq.len - x->opos;
    if (!avail || cap <= 0) return 0;
    size_t n = avail < (size_t)cap ? avail : (size_t)cap;
    memcpy(dst, x->outq.p + x->opos, n); x->opos += n;
    return (int)n;
}
// pops one release whose preceding bytes were all handed to the game in EARLIER recv calls (call at the start of recv)
static int g2rx_pop_action(G2Rx *x, int64_t *tick) {
    if (x->nact > 0 && x->act[0].at <= x->opos) {
        *tick = x->act[0].tick; x->nact--; memmove(&x->act[0], &x->act[1], (size_t)x->nact * sizeof x->act[0]); return 1;
    }
    return 0;
}
static int g2rx_is_foreign(G2Rx *x, int64_t tick, int32_t seq) {
    for (int i = 0; i < 64; i++)
        if (x->fe[i].used && x->fe[i].tick == tick && x->fe[i].seq == seq) { x->fe[i].used = 0; return 1; }
    return 0;
}

// =====================================================================================
// host side relay
// =====================================================================================
typedef struct { int64_t tick; uint64_t hash; int valid; } HEnt;
typedef struct Relay {
    void *ud;
    void (*emit)(void *ud, const uint8_t *frame, uint32_t n);   // frame = kind+body, emitter adds the length prefix
    void (*logf)(void *ud, const char *fmt, ...);
    FrameAsm host_out, g1_in, g2_in;
    RBuf c_hello, c_where, c_rules, c_plan;
    int have_hello, have_where, have_rules, have_plan;
    int g2_joined;      // G2 has said Hello and been given the cached state: live mirroring is on
    int g2_reject;      // set when G2 must be disconnected (caller does it)
    int64_t hostA, hostB, g1A, sentA, sentB, g2A, g2B;
    uint32_t g2seq;
    HEnt hostH[256], g2H[256];
    long match, mismatch;
    uint64_t n_menuoff_g1, n_cmd_host, n_cmd_g1, n_seal_out, n_starts;
    uint64_t cnt_g1[K_COUNT], cnt_g2[K_COUNT];
} Relay;

#define RLOG(R, ...) do { if ((R)->logf) (R)->logf((R)->ud, __VA_ARGS__); } while (0)
static int rl_should_log(uint64_t c) { return c <= 5 || (c % 200) == 0; }

static void relay_battle_reset(Relay *R) {
    R->hostA = R->hostB = 0; R->g1A = 0; R->sentA = R->sentB = -1; R->g2A = R->g2B = 0;
    R->g2seq = 0;
    memset(R->hostH, 0, sizeof R->hostH); memset(R->g2H, 0, sizeof R->g2H);
}
static void relay_init(Relay *R, void *ud, void (*emit)(void *, const uint8_t *, uint32_t), void (*logf)(void *, const char *, ...)) {
    memset(R, 0, sizeof *R); R->ud = ud; R->emit = emit; R->logf = logf; relay_battle_reset(R);
}
// host<->G1 socket went away: forget the session (caller also drops G2)
static void relay_s1_reset(Relay *R) {
    fa_reset(&R->host_out); fa_reset(&R->g1_in);
    R->c_hello.len = R->c_where.len = R->c_rules.len = R->c_plan.len = 0;
    R->have_hello = R->have_where = R->have_rules = R->have_plan = 0;
    R->g2_joined = 0; relay_battle_reset(R);
}
static void relay_g2_reset(Relay *R) {   // new / lost G2 connection
    fa_reset(&R->g2_in); R->g2_joined = 0; R->g2_reject = 0; R->sentA = R->sentB = -1;
}

static void r_emit(Relay *R, const uint8_t *f, uint32_t n) { if (R->emit) R->emit(R->ud, f, n); }

static void r_send_seal(Relay *R) {
    if (!R->g2_joined) return;
    int64_t A = R->hostA < R->g1A ? R->hostA : R->g1A;
    if (A < R->sentA) { RLOG(R, "SEAL_G2 would go backwards (A=%lld sent=%lld hostA=%lld g1A=%lld): suppressed", (long long)A, (long long)R->sentA, (long long)R->hostA, (long long)R->g1A); return; }
    if (A == R->sentA && R->hostB == R->sentB) return;
    uint8_t f[17]; f[0] = K_SEAL; wr64(f + 1, (uint64_t)A); wr64(f + 9, (uint64_t)R->hostB);
    R->sentA = A; R->sentB = R->hostB; R->n_seal_out++;
    if (rl_should_log(R->n_seal_out) || (R->n_seal_out % 200) == 0)
        RLOG(R, "SEAL_G2 #%llu A=%lld (hostA=%lld g1A=%lld) B=%lld", (unsigned long long)R->n_seal_out, (long long)A, (long long)R->hostA, (long long)R->g1A, (long long)R->hostB);
    r_emit(R, f, 17);
}

// renumber a Cmd for G2 (one running counter) and optionally flag it as G1-origin (bit 31)
static void r_emit_cmd(Relay *R, const uint8_t *f, uint32_t n, int foreign) {
    uint8_t *t = (uint8_t *)malloc(n); if (!t) return;
    memcpy(t, f, n);
    uint32_t oseq = rd32(f + 9), nseq = R->g2seq++;
    wr32(t + 9, nseq | (foreign ? FOREIGN_BIT : 0));
    RLOG(R, "CMD_G2 %s tick=%lld orig_seq=%u -> g2_seq=%u%s len=%u", foreign ? "G1-origin" : "host-origin", (long long)rd64(f + 1), oseq, nseq, foreign ? "|bit31" : "", rd32(f + 13));
    r_emit(R, t, n); free(t);
}
static int cmd_ok(const uint8_t *f, uint32_t n) { return n >= 17 && (uint64_t)rd32(f + 13) + 17 <= n; }

static void r_hash_check(Relay *R, int64_t tick) {
    HEnt *h = &R->hostH[tick & 255], *g = &R->g2H[tick & 255];
    if (h->valid && h->tick == tick && g->valid && g->tick == tick) {
        int ok = h->hash == g->hash;
        if (ok) R->match++; else R->mismatch++;
        RLOG(R, "HASHCHECK tick=%lld host=%016llx g2=%016llx %s", (long long)tick, (unsigned long long)h->hash, (unsigned long long)g->hash, ok ? "MATCH" : "MISMATCH");
        h->valid = g->valid = 0;
    }
}

// ---- frame from the host game's outgoing (host -> G1) stream ----
static void r_host_frame(Relay *R, const uint8_t *f, uint32_t n) {
    if (n < 1) return;
    uint8_t k = f[0];
    switch (k) {
    case K_HELLO: rb_set(&R->c_hello, f, n); R->have_hello = 1; RLOG(R, "cached host Hello (%u bytes)", n); return;
    case K_WHERE: rb_set(&R->c_where, f, n); R->have_where = 1; break;
    case K_RULES: rb_set(&R->c_rules, f, n); R->have_rules = 1; break;
    case K_PLAN:  rb_set(&R->c_plan, f, n);  R->have_plan = 1;  break;
    case K_PING: case K_PONG: return;                         // never mirrored
    case K_SEAL:
        if (n >= 17) { R->hostA = (int64_t)rd64(f + 1); R->hostB = (int64_t)rd64(f + 9); r_send_seal(R); }
        return;
    case K_CMD:
        if (!cmd_ok(f, n)) { RLOG(R, "host Cmd malformed (n=%u): not mirrored", n); return; }
        R->n_cmd_host++;
        if (R->g2_joined) r_emit_cmd(R, f, n, 0);
        return;
    case K_HASH:
        if (n >= 17) {
            int64_t t = (int64_t)rd64(f + 1); HEnt *h = &R->hostH[t & 255];
            h->tick = t; h->hash = rd64(f + 9); h->valid = 1;
            r_hash_check(R, t);
        }
        break;
    case K_START:
        R->n_starts++;
        RLOG(R, "host Start #%llu: g2 cmd seq counter reset to 0, seal/hash state reset", (unsigned long long)R->n_starts);
        relay_battle_reset(R);
        break;
    default: break;
    }
    if (R->g2_joined) r_emit(R, f, n);
}

// ---- frame from G1 -> host stream (observed only; the host game still receives it untouched) ----
static void r_g1_frame(Relay *R, const uint8_t *f, uint32_t n) {
    if (n < 1) return;
    uint8_t k = f[0];
    switch (k) {
    case K_CMD:
        if (!cmd_ok(f, n)) { RLOG(R, "G1 Cmd malformed (n=%u)", n); return; }
        R->n_cmd_g1++;
        RLOG(R, "G1CMD tick=%lld seq=%u len=%u (forwarded to G2 as foreign: %s)", (long long)rd64(f + 1), rd32(f + 9), rd32(f + 13), R->g2_joined ? "yes" : "no, G2 not joined");
        if (R->g2_joined) r_emit_cmd(R, f, n, 1);
        return;
    case K_SEAL:
        if (n >= 17) {
            int64_t A = (int64_t)rd64(f + 1);
            if (A > R->g1A) R->g1A = A;
            r_send_seal(R);
        }
        return;
    case K_PING: case K_PONG: case K_HASH: return;
    case K_MENU_OFF:     // per-side release: G1's hold belongs to the shared Guest seat; G2 applies it to ITS Guest side
        if (n >= 9) {
            R->n_menuoff_g1++;
            RLOG(R, "G1 Menu_Off tick=%lld -> G2 as private kind 0x%02X (%s)", (long long)rd64(f + 1), K_FOREIGN_MENU_OFF, R->g2_joined ? "forwarded" : "G2 not joined");
            if (R->g2_joined) { uint8_t t[9]; memcpy(t, f, 9); t[0] = K_FOREIGN_MENU_OFF; r_emit(R, t, 9); }
        }
        return;
    case K_SPEED: case K_RESUME: case K_RETRY:   // side-agnostic handlers on the receiver: forwarded unchanged, in order
        RLOG(R, "G1 %s(%u) len=%u -> forwarded to G2 unchanged (%s)", kind_name(k), k, n, R->g2_joined ? "yes" : "G2 not joined");
        if (R->g2_joined) r_emit(R, f, n);
        return;
    default:
        R->cnt_g1[k & 31]++;
        if (rl_should_log(R->cnt_g1[k & 31]) && k != K_CURSOR)
            RLOG(R, "G1_CTRL %s(%u) len=%u not forwarded (count %llu)", kind_name(k), k, n, (unsigned long long)R->cnt_g1[k & 31]);
        return;
    }
}

// ---- frame from G2 ----
static void r_g2_frame(Relay *R, const uint8_t *f, uint32_t n) {
    if (n < 1) return;
    uint8_t k = f[0];
    switch (k) {
    case K_HELLO:
        if (R->g2_joined) { RLOG(R, "G2 sent a second Hello: ignored"); return; }
        RLOG(R, "G2 Hello received (%u bytes, proto=%u)", n, n >= 5 ? rd32(f + 1) : 0);
        if (!R->have_hello) {
            RLOG(R, "G2 REJECTED: no host<->G1 session yet (no host Hello cached). PoC constraint: start host, then guest 1, THEN guest 2.");
            R->g2_reject = 1; return;
        }
        r_emit(R, R->c_hello.p, (uint32_t)R->c_hello.len);
        if (R->have_where) r_emit(R, R->c_where.p, (uint32_t)R->c_where.len);
        if (R->have_rules) r_emit(R, R->c_rules.p, (uint32_t)R->c_rules.len);
        if (R->have_plan)  r_emit(R, R->c_plan.p, (uint32_t)R->c_plan.len);
        R->g2_joined = 1;
        RLOG(R, "G2 handshake: sent cached Hello%s%s%s; live mirroring ON", R->have_where ? ", Where" : " (no Where!)", R->have_rules ? ", Rules" : " (no Rules!)", R->have_plan ? ", Plan" : " (no Plan yet)");
        return;
    case K_PING: {
        uint8_t *t = (uint8_t *)malloc(n); if (!t) return;
        memcpy(t, f, n); t[0] = K_PONG; r_emit(R, t, n); free(t); return;
    }
    case K_PONG: return;
    case K_SEAL:
        if (n >= 17) { R->g2A = (int64_t)rd64(f + 1); R->g2B = (int64_t)rd64(f + 9); R->cnt_g2[K_SEAL]++;
            if ((R->cnt_g2[K_SEAL] % 300) == 1) RLOG(R, "G2 Seal #%llu A=%lld B=%lld (host A=%lld B=%lld)", (unsigned long long)R->cnt_g2[K_SEAL], (long long)R->g2A, (long long)R->g2B, (long long)R->hostA, (long long)R->hostB); }
        return;
    case K_HASH:
        if (n >= 17) {
            int64_t t = (int64_t)rd64(f + 1); HEnt *g = &R->g2H[t & 255];
            g->tick = t; g->hash = rd64(f + 9); g->valid = 1;
            r_hash_check(R, t);
        }
        return;
    case K_SPEED: case K_RESUME: case K_MENU_OFF: case K_RETRY:
        if (!R->cnt_g2[k & 31]++) RLOG(R, "G2 local input ignored - this will diverge G2: first %s(%u) from G2 (dropped, not forwarded)", kind_name(k), k);
        return;
    case K_PLAN_WANT:
        if (R->have_plan) { r_emit(R, R->c_plan.p, (uint32_t)R->c_plan.len); RLOG(R, "G2 Plan_Want: answered with cached Plan (%zu bytes)", R->c_plan.len); }
        else RLOG(R, "G2 Plan_Want: no Plan cached yet, no reply");
        return;
    case K_CMD:
        if (!R->cnt_g2[K_CMD]++) RLOG(R, "G2 local input ignored - this will diverge G2: first Cmd(4) from G2 tick=%lld (dropped, NOT passed to the host; G2CMD UNEXPECTED)", n >= 9 ? (long long)rd64(f + 1) : -1LL);
        return;
    default:
        R->cnt_g2[k & 31]++;
        if (k != K_CURSOR || rl_should_log(R->cnt_g2[k & 31]))
            if (rl_should_log(R->cnt_g2[k & 31]))
                RLOG(R, "G2_DROP %s(%u) len=%u (count %llu)", kind_name(k), k, n, (unsigned long long)R->cnt_g2[k & 31]);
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
#endif



