// session.h (stage 8) - pure (no Windows) DLL-handshake logic: host-side session table (guest index assignment, shared key, control channel parser, roster) and the
// guest-side parser of the host's control frames. Every function here parses UNTRUSTED bytes (a non-loopback listener hears other machines): strict lengths, ranges
// checked, caps everywhere, no allocation proportional to a wire value. A parser that returns 0 means "malformed: drop the connection".
//
// Stage 21 (mod 19.0): ONE public port P owned by the mod (see portmux.h); two connections per guest, both to P, told apart by their preamble:
//   control link guest DLL  -> host P: preamble (control) -> ack -> K_P3_HELLO (key + nonce) -> K_P3_SLOT / K_P3_ASSIGN / K_P3_MODE / K_P3_ROSTER ...   (the key is checked HERE, for every guest)
//   data link    guest game -> host P: preamble (data, carries the nonce of an authenticated control link) then the game's own frames, untouched
// Guest 1's data link is handed to the host game (accept substitution, zarhook.c); extra guests' (index >= 2) data links go to the relay (relay.h).
#ifndef SESSION_H
#define SESSION_H
#include "relay.h"

#define KEY_MAX 64
#define CTL_UNAUTH_HEADROOM 4       // stage 21: room for control connections that have not yet sent a valid hello (portmux.h caps them at this many)
#define CTL_SLOTS (NG_MAX + CTL_UNAUTH_HEADROOM)   // control connections: one per guest at most plus the unauthenticated ones (the guest limit itself is enforced by sess_pick_link / the data slots)
#define XCONN_SLOTS (NG_MAX - 1)    // data connections: extra guests 2..NG_MAX
#define PRE_TIMEOUT_MS 5000         // a new connection must send its first frame (preamble / hello) within this
#define PEND_TIMEOUT_MS 15000       // a control hello waiting for its data link (or vice versa)

// constant-time equality of two byte strings of length <= KEY_MAX (no early exit on the content; the length difference is folded in)
static int ct_eq(const uint8_t *a, size_t an, const uint8_t *b, size_t bn) {
    uint32_t d = (uint32_t)(an ^ bn);
    for (size_t i = 0; i < KEY_MAX; i++) { uint8_t x = i < an ? a[i] : 0, y = i < bn ? b[i] : 0; d |= (uint32_t)(x ^ y); }
    return d == 0;
}

// ---- wire: control hello (guest -> host) ----
typedef struct { int link, want, ok, plan; uint32_t tag; uint64_t nonce; uint8_t key[KEY_MAX]; size_t keylen; } CtlHello;
static uint32_t ctl_enc_hello(uint8_t *f, int link, int want, int ok, uint32_t tag, int plan, uint64_t nonce, const uint8_t *key, size_t keylen) {   // f: 18 + KEY_MAX
    if (keylen > KEY_MAX) keylen = KEY_MAX;
    f[0] = K_P3_HELLO; f[1] = (uint8_t)link; f[2] = (uint8_t)want; f[3] = (uint8_t)ok; wr32(f + 4, tag); f[8] = (uint8_t)plan; wr64(f + 9, nonce); f[17] = (uint8_t)keylen;
    if (keylen) memcpy(f + 18, key, keylen);
    return (uint32_t)(18 + keylen);
}
static int ctl_parse_hello(const uint8_t *f, uint32_t n, CtlHello *h) {
    memset(h, 0, sizeof *h);
    if (n < 18 || f[0] != K_P3_HELLO) return 0;
    size_t kl = f[17];
    if (kl > KEY_MAX || n != 18 + kl) return 0;
    if (f[1] > 2 || f[2] > 1 || f[3] > 1 || f[8] > 1) return 0;      // link 0 = auto (stage 9): the host picks the link and answers with K_P3_SLOT
    h->link = f[1]; h->want = f[2]; h->ok = f[3]; h->tag = rd32(f + 4); h->plan = f[8]; h->nonce = rd64(f + 9); h->keylen = kl; memcpy(h->key, f + 18, kl);
    return 1;
}
// ---- wire: host -> guest control frames ----
static uint32_t ctl_enc_assign(uint8_t *f, int idx, int count, int reason) { f[0] = K_P3_ASSIGN; f[1] = 1; f[2] = (uint8_t)idx; f[3] = (uint8_t)count; f[4] = idx ? NG_MAX : (uint8_t)reason; return 5; }
typedef struct { int idx, count, maxg, reason; } CtlAssign;
static int ctl_parse_assign(const uint8_t *f, uint32_t n, CtlAssign *a) {
    memset(a, 0, sizeof *a);
    if (n != 5 || f[0] != K_P3_ASSIGN || f[1] != 1 || f[2] > NG_MAX || f[3] > NG_MAX) return 0;
    a->idx = f[2]; a->count = f[3];
    if (a->idx) { if (f[4] < 1 || f[4] > NG_MAX || a->idx > f[4]) return 0; a->maxg = f[4]; } else a->reason = f[4];
    return 1;
}
// K_P3_SLOT (stage 9): the host's answer to a hello with link 0. link 1 = guest 1 (its game's connection reaches the host game), 2 = extra guest (relay), the port is always the one public port (stage 21), 0 = no slot (reason 1 full, 2 wrong key, 3 busy: ask again)
#define SLOT_FULL 1
#define SLOT_BADKEY 2
#define SLOT_BUSY 3
#define G1_WAIT_MS 20000        // a reserved guest-1 link whose game has not connected within this time no longer holds up the other guests
static uint32_t ctl_enc_slot(uint8_t *f, int link, int reason_or_count, int port) { f[0] = K_P3_SLOT; f[1] = 1; f[2] = (uint8_t)link; f[3] = (uint8_t)reason_or_count; f[4] = (uint8_t)(port & 255); f[5] = (uint8_t)((port >> 8) & 255); return 6; }
typedef struct { int link, reason, count, port; } CtlSlot;
static int ctl_parse_slot(const uint8_t *f, uint32_t n, CtlSlot *s) {
    memset(s, 0, sizeof *s);
    if (n != 6 || f[0] != K_P3_SLOT || f[1] != 1 || f[2] > 2) return 0;
    int port = f[4] | f[5] << 8;
    if (f[2] == 0) { if (f[3] < 1 || f[3] > 3 || port != 0) return 0; s->reason = f[3]; }
    else { if (f[3] > NG_MAX || port < 1) return 0; s->count = f[3]; s->port = port; }
    s->link = f[2]; return 1;
}
typedef struct { int present[NG_MAX + 1]; char name[NG_MAX + 1][NAME_MAX + 1]; int count; } Roster;
static uint32_t roster_enc(uint8_t *f, const Roster *r) {       // f: 2 + (NG_MAX+1) * (2 + NAME_MAX)
    uint32_t k = 2; int c = 0;
    for (int i = 0; i <= NG_MAX; i++) if (r->present[i]) {
        size_t l = strlen(r->name[i]); if (l > NAME_MAX) l = NAME_MAX;
        f[k++] = (uint8_t)i; f[k++] = (uint8_t)l; memcpy(f + k, r->name[i], l); k += (uint32_t)l; c++;
    }
    f[0] = K_P3_ROSTER; f[1] = (uint8_t)c; return k;
}
static int roster_parse(const uint8_t *f, uint32_t n, Roster *r) {
    memset(r, 0, sizeof *r);
    if (n < 2 || f[0] != K_P3_ROSTER || f[1] > NG_MAX + 1) return 0;
    uint32_t k = 2;
    for (int c = 0; c < f[1]; c++) {
        if (k + 2 > n) return 0;
        unsigned idx = f[k++], l = f[k++];
        if (idx > NG_MAX || l > NAME_MAX || k + l > n || r->present[idx]) return 0;
        r->present[idx] = 1; r->count++;
        for (unsigned i = 0; i < l; i++) { uint8_t ch = f[k + i]; r->name[idx][i] = (ch < 0x20 || ch == 0x7f) ? '?' : (char)ch; }
        r->name[idx][l] = 0; k += l;
    }
    return k == n;
}
// ---- guest-side control state (what the host told this guest) ----
typedef struct { int have_assign, idx, count, maxg, refused, reason, mode_final, mode_val; Roster roster; int have_roster; unsigned roster_ver; int slot_ver, slot_link, slot_reason, slot_port, slot_count;
    void (*cur_cb)(void *ud, int origin, int is_mark, int vis, float x, float y); void *cur_ud;      // stage 10: the host relays another guest's cursor / ping (cursors.h); NULL = ignore (cursors off)
    uint64_t n_cur, n_mark;
    int lat_ms[NG_MAX + 1]; unsigned lat_ver; uint64_t n_lat; } GCtl;      // stage 17: the host's latency table (round trip host <-> guest idx, ms, -1 unknown), lat_ver counts the frames received
static int gctl_frame(GCtl *g, const uint8_t *f, uint32_t n) {       // 1 = ok, 0 = malformed (drop the control connection)
    if (n < 1) return 0;
    if (f[0] == K_P3_MODE) { if (n != 3 || f[1] > 1 || f[2] > 1) return 0; g->mode_val = f[2]; if (f[1]) g->mode_final = 1; return 1; }
    if (f[0] == K_P3_ASSIGN) { CtlAssign a; if (!ctl_parse_assign(f, n, &a)) return 0; g->have_assign = 1; g->refused = a.idx == 0; g->idx = a.idx; g->count = a.count; g->maxg = a.maxg; g->reason = a.reason; return 1; }
    if (f[0] == K_P3_ROSTER) { Roster r; if (!roster_parse(f, n, &r)) return 0; g->roster = r; g->have_roster = 1; g->roster_ver++; return 1; }
    if (f[0] == K_P3_CUR) { int o, v; float x, y; if (!cur_parse_ctl_cur(f, n, CUR_LIM_DEFAULT, &o, &v, &x, &y)) return 0; g->n_cur++; if (g->cur_cb) g->cur_cb(g->cur_ud, o, 0, v, x, y); return 1; }
    if (f[0] == K_P3_MARK) { int o; float x, y; if (!cur_parse_ctl_mark(f, n, CUR_LIM_DEFAULT, &o, &x, &y)) return 0; g->n_mark++; if (g->cur_cb) g->cur_cb(g->cur_ud, o, 1, 0, x, y); return 1; }
    if (f[0] == K_P3_SLOT) { CtlSlot s; if (!ctl_parse_slot(f, n, &s)) return 0; g->slot_link = s.link; g->slot_reason = s.reason; g->slot_port = s.port; g->slot_count = s.count; g->slot_ver++; return 1; }
    if (f[0] == K_P3_LAT) { int m[NG_MAX + 1]; if (!lat_parse(f, n, m)) return 0; memcpy(g->lat_ms, m, sizeof m); g->lat_ver++; g->n_lat++; return 1; }      // stage 17 (a build that does not know this kind falls into the line below and ignores it)
    return 1;     // unknown kinds from a newer host are ignored
}

// ---- host-side session table ----
typedef struct SessEnv {
    void *ud;
    void (*ctl_send)(void *ud, int cslot, const uint8_t *f, uint32_t n);      // frame without length prefix
    void (*ctl_drop)(void *ud, int cslot, const char *why);                    // caller closes the connection, then calls sess_ctl_closed
    void (*data_drop)(void *ud, int g, const char *why);                       // caller closes the connection, then calls sess_data_closed
    void (*logf)(void *ud, const char *fmt, ...);
    void (*pool_hash)(void *ud, int who, int pool, int64_t tick, uint64_t hash);
    void (*neg)(void *ud, int idx, int present, int want, int ok, uint32_t tag, int plan);    // negotiation table update (present=0: guest gone)
    void (*mode_for)(void *ud, int idx, int *final_, int *mode);              // optional: the pool3 mode to tell guest idx right after the assignment
    void (*cur_up)(void *ud, int idx, int is_mark, int vis, float x, float y);   // stage 10, self-test only: guest idx sent a synthetic cursor / ping on the control link (NULL = accept and ignore)
} SessEnv;
typedef struct Session {
    SessEnv env;
    uint8_t key[KEY_MAX]; size_t keylen;       // keylen 0 = no key required
    int mode_final, mode_val;                  // latched pool3 mode, sent to a guest on bind
    struct { int used; int pre_ok; uint64_t nonce; int bound; int64_t t0; } x[NG_MAX + 1];                  // extra guests' data links, indexed by guest index (2..)
    struct { int used; int hello; int bound_idx; int pending; uint64_t nonce; int link; int64_t t0; CtlHello h; } c[CTL_SLOTS];   // control links
    int64_t now_ms;
    int s1_up;                                 // the host game's connection to guest 1 (S1) exists (set by the glue)
    int port;                                  // the one public port, told to guests in K_P3_SLOT (set by the glue)
    int g1_data;                               // stage 21: guest 1's authenticated data connection has been attached (handed to the glue, then to the game); cleared when S1 goes / the control link goes before S1 exists
    int64_t g1_t0;                             // when the current guest-1 link was bound
    unsigned roster_sent_ver; uint8_t roster_last[2 + (NG_MAX + 1) * (2 + NAME_MAX)]; uint32_t roster_last_n;
    uint64_t n_refused, n_dropped_malformed, n_bad_key, n_bad_nonce;
} Session;
#define SLOG(S, ...) do { if ((S)->env.logf) (S)->env.logf((S)->env.ud, __VA_ARGS__); } while (0)
static void sess_init(Session *S, const SessEnv *env, const uint8_t *key, size_t keylen) {
    memset(S, 0, sizeof *S); S->env = *env; if (keylen > KEY_MAX) keylen = KEY_MAX; if (keylen) memcpy(S->key, key, keylen); S->keylen = keylen;
    for (int i = 0; i < CTL_SLOTS; i++) S->c[i].bound_idx = 0;
}
static int sess_connected(const Session *S, int idx) {            // is guest idx currently part of the session (bound control link; for extras also the data link)?
    for (int i = 0; i < CTL_SLOTS; i++) if (S->c[i].used && S->c[i].bound_idx == idx) return idx == 1 || S->x[idx].used;
    return 0;
}
static int sess_count(const Session *S) { int n = 0; for (int g = 1; g <= NG_MAX; g++) n += sess_connected(S, g); return n; }
static int sess_g1_slot(const Session *S) { for (int i = 0; i < CTL_SLOTS; i++) if (S->c[i].used && S->c[i].bound_idx == 1) return i; return -1; }
// stage 9: which link does a guest that did not say (hello link 0) get? 1 = the game's own port (guest 1), 2 = the DLL data port (extra guest),
// 0 = none now (*reason = SLOT_FULL or SLOT_BUSY). Guest 1 goes first: while a guest-1 link is reserved but its game is not connected yet, others are told to ask again.
static int sess_pick_link(const Session *S, int64_t now_ms, int *reason) {
    int g1 = sess_g1_slot(S) >= 0;
    if (!g1 && !S->s1_up) return 1;
    if (g1 && !S->s1_up && now_ms - S->g1_t0 < G1_WAIT_MS) { *reason = SLOT_BUSY; return 0; }
    int used = 0; for (int g = 2; g <= NG_MAX; g++) used += S->x[g].used != 0;
    for (int i = 0; i < CTL_SLOTS; i++) if (S->c[i].used && S->c[i].hello && S->c[i].pending && S->c[i].link == 2) used++;
    if (used >= NG_MAX - 1) { *reason = SLOT_FULL; return 0; }
    return 2;
}
static void sess_send_assign(Session *S, int cs, int idx) {
    uint8_t f[8]; uint32_t n = ctl_enc_assign(f, idx, sess_count(S), 0); S->env.ctl_send(S->env.ud, cs, f, n);
    int fin = S->mode_final, md = S->mode_final ? S->mode_val : 0; if (S->env.mode_for) S->env.mode_for(S->env.ud, idx, &fin, &md);
    uint8_t m[3]; n = p3_enc_mode(m, fin, md); S->env.ctl_send(S->env.ud, cs, m, n);
}
static void sess_bind(Session *S, int cs, int idx) {
    S->c[cs].bound_idx = idx; S->c[cs].pending = 0;
    if (idx == 1) S->g1_t0 = S->now_ms;
    if (idx >= 2) S->x[idx].bound = 1;
    const CtlHello *h = &S->c[cs].h;
    if (S->env.neg) S->env.neg(S->env.ud, idx, 1, h->want, h->ok, h->tag, h->plan);
    SLOG(S, "SESSION: control link %d bound to guest %d (link %d, want=%d verified=%d tag=%08x plan3=%d); %d guest(s) connected", cs, idx, h->link, h->want, h->ok, h->tag, h->plan, sess_count(S));
    sess_send_assign(S, cs, idx);
}
// stage 21: a data connection whose preamble (portmux.h) carried this nonce. It is bound to the AUTHENTICATED control link that sent the same nonce in its hello (the key was checked there):
//   link 1 (guest 1): the control link must be bound to index 1, S1 must not exist yet and no data link was attached before -> returns 1 (the glue hands the socket to the game);
//   link 2 (extra guest): the control link must be waiting for its data link -> the lowest free extra index is reserved and the control link is bound to it -> returns that index (>= 2).
// 0 = no authenticated control link with that nonce / nothing free: the caller closes the connection (no byte of it reaches the game or the relay).
static int sess_data_attach(Session *S, uint64_t nonce, int64_t now_ms) {
    S->now_ms = now_ms;
    for (int i = 0; i < CTL_SLOTS; i++) {
        if (!S->c[i].used || !S->c[i].hello || S->c[i].nonce != nonce) continue;
        if (S->c[i].link == 1) {
            if (S->c[i].bound_idx != 1 || S->g1_data || S->s1_up) continue;
            S->g1_data = 1; SLOG(S, "SESSION: guest 1's data connection attached (control link %d)", i); return 1;
        }
        if (S->c[i].link == 2) {
            if (!S->c[i].pending) continue;
            for (int g = 2; g <= NG_MAX; g++) if (!S->x[g].used) { memset(&S->x[g], 0, sizeof S->x[g]); S->x[g].used = 1; S->x[g].pre_ok = 1; S->x[g].nonce = nonce; S->x[g].t0 = now_ms; sess_bind(S, i, g); return g; }
            S->n_refused++; return 0;
        }
    }
    S->n_bad_nonce++; return 0;
}
static void sess_data_closed(Session *S, int g) {
    if (g < 2 || g > NG_MAX || !S->x[g].used) return;
    for (int i = 0; i < CTL_SLOTS; i++) if (S->c[i].used && S->c[i].bound_idx == g) { S->env.ctl_drop(S->env.ud, i, "its data link closed"); }
    memset(&S->x[g], 0, sizeof S->x[g]);
}
static int sess_ctl_accept(Session *S, int64_t now_ms) {
    S->now_ms = now_ms;
    for (int i = 0; i < CTL_SLOTS; i++) if (!S->c[i].used) { memset(&S->c[i], 0, sizeof S->c[i]); S->c[i].used = 1; S->c[i].t0 = now_ms; return i; }
    S->n_refused++; return -1;
}
static void sess_ctl_closed(Session *S, int cs) {
    if (cs < 0 || cs >= CTL_SLOTS || !S->c[cs].used) return;
    int idx = S->c[cs].bound_idx;
    if (idx >= 2) S->x[idx].bound = 0;
    if (idx == 1 && !S->s1_up) S->g1_data = 0;
    if (idx && S->env.neg) S->env.neg(S->env.ud, idx, 0, 0, 0, 0, 0);
    if (idx) SLOG(S, "SESSION: control link of guest %d closed", idx);
    memset(&S->c[cs], 0, sizeof S->c[cs]);
}
// one control frame from a guest (already length-validated by the assembler). 1 = ok, 0 = malformed: drop.
static int sess_ctl_frame(Session *S, int cs, const uint8_t *f, uint32_t n) {
    if (cs < 0 || cs >= CTL_SLOTS || !S->c[cs].used || n < 1) return 0;
    if (!S->c[cs].hello) {
        CtlHello h;
        if (!ctl_parse_hello(f, n, &h)) { S->n_dropped_malformed++; SLOG(S, "SESSION: control link %d: first frame is not a valid hello (kind %u, %u bytes): dropped", cs, f[0], n); return 0; }
        if (S->keylen && !ct_eq(h.key, h.keylen, S->key, S->keylen)) {
            S->n_bad_key++; SLOG(S, "SESSION: control link %d presented a wrong/missing session key: dropped", cs);
            if (h.link == 0) { uint8_t a[8]; uint32_t k = ctl_enc_slot(a, 0, SLOT_BADKEY, 0); S->env.ctl_send(S->env.ud, cs, a, k); }
            return 0;
        }
        if (h.link == 0) {        // stage 9: the guest does not say whether it is the first one: the host picks and tells it which port its game must connect to
            int reason = 0, pl = sess_pick_link(S, S->now_ms, &reason);
            if (!pl) {
                uint8_t a[8]; uint32_t k = ctl_enc_slot(a, 0, reason, 0); S->env.ctl_send(S->env.ud, cs, a, k);
                if (reason == SLOT_FULL) S->n_refused++;
                SLOG(S, "SLOT: control link %d gets no slot now (%s)", cs, reason == SLOT_FULL ? "all guest slots in use" : "guest 1 is still joining: asked to retry");
                return 0;
            }
            h.link = pl;
            uint8_t a[8]; uint32_t k = ctl_enc_slot(a, pl, sess_count(S), S->port); S->env.ctl_send(S->env.ud, cs, a, k);
            SLOG(S, "SLOT: control link %d gets link %d (%s, port %d)", cs, pl, pl == 1 ? "guest 1: its game's data connection goes to the host game" : "extra guest: its game's data connection goes to the relay", S->port);
        }
        S->c[cs].hello = 1; S->c[cs].h = h; S->c[cs].nonce = h.nonce; S->c[cs].link = h.link;
        if (h.link == 1) {
            if (sess_g1_slot(S) >= 0) { SLOG(S, "SESSION: a second guest-1 control link: refused"); S->n_refused++; uint8_t a[8]; uint32_t k = ctl_enc_assign(a, 0, sess_count(S), 1); S->env.ctl_send(S->env.ud, cs, a, k); return 0; }
            sess_bind(S, cs, 1);
        } else {
            S->c[cs].pending = 1; S->c[cs].t0 = S->now_ms;
            for (int g = 2; g <= NG_MAX; g++) if (S->x[g].used && S->x[g].pre_ok && !S->x[g].bound && S->x[g].nonce == h.nonce) { sess_bind(S, cs, g); break; }
            if (S->c[cs].pending) SLOG(S, "SESSION: control link %d waits for its data link (nonce %016llx)", cs, (unsigned long long)h.nonce);
        }
        return 1;
    }
    if (f[0] == K_P3_HASH) {
        if (n != 18 || !S->c[cs].bound_idx) return 0;
        int pool = f[9]; if (pool < 2 || pool > NG_MAX) return 0;
        if (S->env.pool_hash) S->env.pool_hash(S->env.ud, S->c[cs].bound_idx, pool, (int64_t)rd64(f + 1), rd64(f + 10));
        return 1;
    }
    if (f[0] == K_P3_CURUP) { int v; float x, y; if (!S->c[cs].bound_idx || !cur_parse_ctl_curup(f, n, CUR_LIM_DEFAULT, &v, &x, &y)) return 0; if (S->env.cur_up) S->env.cur_up(S->env.ud, S->c[cs].bound_idx, 0, v, x, y); return 1; }
    if (f[0] == K_P3_MARKUP) { float x, y; if (!S->c[cs].bound_idx || !cur_parse_ctl_markup(f, n, CUR_LIM_DEFAULT, &x, &y)) return 0; if (S->env.cur_up) S->env.cur_up(S->env.ud, S->c[cs].bound_idx, 1, 0, x, y); return 1; }
    if (f[0] == K_P3_FAULT) { if (n != 2) return 0; SLOG(S, "POOL3 FAULT reported by guest %d: code %u (see that guest's log)", S->c[cs].bound_idx, f[1]); return 1; }
    S->n_dropped_malformed++; SLOG(S, "SESSION: control link %d sent unknown kind 0x%02x: dropped", cs, f[0]);
    return 0;
}
// housekeeping (call every few 100 ms): slow / silent connections are dropped
static void sess_tick(Session *S, int64_t now_ms) {
    S->now_ms = now_ms;
    for (int i = 0; i < CTL_SLOTS; i++) if (S->c[i].used) {
        if (!S->c[i].hello && now_ms - S->c[i].t0 > PRE_TIMEOUT_MS) S->env.ctl_drop(S->env.ud, i, "no hello within the time limit");
        else if (S->c[i].pending && now_ms - S->c[i].t0 > PEND_TIMEOUT_MS) S->env.ctl_drop(S->env.ud, i, "no matching data link within the time limit");
    }
    for (int g = 2; g <= NG_MAX; g++) if (S->x[g].used) {
        if (!S->x[g].pre_ok && now_ms - S->x[g].t0 > PRE_TIMEOUT_MS) S->env.data_drop(S->env.ud, g, "no join preamble within the time limit");
        else if (S->x[g].pre_ok && !S->x[g].bound && now_ms - S->x[g].t0 > PEND_TIMEOUT_MS) S->env.data_drop(S->env.ud, g, "no matching control link (handshake) within the time limit");
    }
}
// roster: host (always) + connected guests; names from the relay (default "Host" / "Guest <index>"). Returns 1 and the encoded frame if it changed since the last call.
static void sess_default_name(int idx, char *o) { if (idx == 0) strcpy(o, "Host"); else snprintf(o, NAME_MAX + 1, "Guest %d", idx); }
static void sess_roster_fill(const Session *S, const Relay *R, Roster *r) {
    memset(r, 0, sizeof *r);
    for (int i = 0; i <= NG_MAX; i++) {
        int pres = i == 0 || sess_connected(S, i); if (!pres) continue;
        r->present[i] = 1; r->count++;
        if (R && R->named[i]) { strncpy(r->name[i], R->name[i], NAME_MAX); r->name[i][NAME_MAX] = 0; } else sess_default_name(i, r->name[i]);
    }
}
static int sess_roster_changed(Session *S, const Relay *R, uint8_t *out, uint32_t *outn, Roster *rr) {
    Roster r; sess_roster_fill(S, R, &r);
    uint8_t f[2 + (NG_MAX + 1) * (2 + NAME_MAX)]; uint32_t n = roster_enc(f, &r);
    if (n == S->roster_last_n && !memcmp(f, S->roster_last, n)) return 0;
    memcpy(S->roster_last, f, n); S->roster_last_n = n; memcpy(out, f, n); *outn = n; if (rr) *rr = r;
    return 1;
}
#endif
