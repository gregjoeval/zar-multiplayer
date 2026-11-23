// plan3.h - stage 6: pure helpers for planning (Plan / Plan_Edit / Start text, loadout lines, edit-counter translation, G2 loadout formula).
// No Windows, no game memory: used by relay.h / zarhook.c and by test\.
//
// Wire layouts [decompiled: 2B3960 case 0xd-0xf, coop_plan_send 3238D0, coop_plan_edit_send 319140; confirmed on captured frames]:
//   Plan      (13, host -> guest) : [13][u32 plan revision][u32 ack][u32 klen][key][u8 refused][u32 tlen][text]
//   Plan_Edit (14, guest -> host) : [14][u32 edit counter ][u32 0  ][u32 klen][key][u8 flag   ][u32 tlen][text]
//   Plan_Want (15)                : same shape, empty text
// Plan_Edit text = "money = N\n" + 19 x "item = i level\n" (the SENDING guest's own money and loadout) + diff lines "+ p ..." / "- p ..." / "+ g ..."
// Plan text      = "money = N\n" + 19 x "item = i level\n" (the HOST's money/loadout) + board lines "p ..." / "g ..."   (no gitem / gmoney lines)
// Start text     = Plan-style text + 19 x "gitem = i level\n" (host record of the guest loadout, 0x6c7fa0) + "gmoney = N\n"   [decompiled: coop_try_start 2DFB10]
#ifndef PLAN3_H
#define PLAN3_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#define PL_N 19
#ifndef NG_MAX
#define NG_MAX 7                // maximum number of guests (G1 + up to 6 extra guests); guest index 1..NG_MAX, 0 = host
#endif
#define K_P3_LOADOUT 0xF8       // private frame host DLL -> every guest DLL, in-stream ahead of Start (stage 8, ver 2):
                                //   [0xF8][u8 ver=2][u8 maxidx 1..NG_MAX][for guest idx 2..maxidx: u8 mode (0 none/copy, 1 levels), 19 x i64 levels]
#define P3_LO_ENT (1 + PL_N * 8)
#define P3_LO_VER 2
typedef struct { int maxidx; int mode[NG_MAX + 1]; int64_t lv[NG_MAX + 1][PL_N]; } P3Lo;
static uint32_t p3lo_len(int maxidx) { return 3u + (uint32_t)(maxidx - 1) * P3_LO_ENT; }
static uint32_t p3lo_build(uint8_t *f, const P3Lo *l) {      // f must hold p3lo_len(NG_MAX) bytes
    f[0] = K_P3_LOADOUT; f[1] = P3_LO_VER; f[2] = (uint8_t)l->maxidx;
    uint8_t *p = f + 3;
    for (int g = 2; g <= l->maxidx; g++) { *p++ = (uint8_t)(l->mode[g] ? 1 : 0); for (int i = 0; i < PL_N; i++) { uint64_t v = (uint64_t)l->lv[g][i]; for (int b = 0; b < 8; b++) *p++ = (uint8_t)(v >> (8 * b)); } }
    return p3lo_len(l->maxidx);
}
// strict: exact length, version 2, maxidx 1..NG_MAX, modes 0/1. Untrusted input (from the host). 1 = ok.
static int p3lo_parse(const uint8_t *f, uint32_t n, P3Lo *l) {
    memset(l, 0, sizeof *l);
    if (n < 3 || f[0] != K_P3_LOADOUT || f[1] != P3_LO_VER || f[2] < 1 || f[2] > NG_MAX || n != p3lo_len(f[2])) return 0;
    l->maxidx = f[2];
    const uint8_t *p = f + 3;
    for (int g = 2; g <= l->maxidx; g++) {
        if (*p > 1) return 0;
        l->mode[g] = *p++;
        for (int i = 0; i < PL_N; i++) { uint64_t v = 0; for (int b = 0; b < 8; b++) v |= (uint64_t)*p++ << (8 * b); l->lv[g][i] = (int64_t)v; }
    }
    return 1;
}

typedef struct { uint32_t a, b; const uint8_t *key; uint32_t klen; uint8_t flag; const uint8_t *text; uint32_t tlen; } PlanFr;
// 1 = well formed with NO trailing bytes (the layout above); the game itself tolerates trailing bytes, we do not rewrite what we cannot parse exactly
static int plan_parse(const uint8_t *f, uint32_t n, PlanFr *o) {
    memset(o, 0, sizeof *o);
    if (n < 18) return 0;
    uint32_t kl = (uint32_t)f[9] | (uint32_t)f[10] << 8 | (uint32_t)f[11] << 16 | (uint32_t)f[12] << 24;
    if (kl > 0x100000u || (uint64_t)n < 18u + kl) return 0;
    uint32_t tl = (uint32_t)f[14 + kl] | (uint32_t)f[15 + kl] << 8 | (uint32_t)f[16 + kl] << 16 | (uint32_t)f[17 + kl] << 24;
    if (tl > 0x100000u || (uint64_t)n != 18u + kl + tl) return 0;
    o->a = (uint32_t)f[1] | (uint32_t)f[2] << 8 | (uint32_t)f[3] << 16 | (uint32_t)f[4] << 24;
    o->b = (uint32_t)f[5] | (uint32_t)f[6] << 8 | (uint32_t)f[7] << 16 | (uint32_t)f[8] << 24;
    o->key = f + 13; o->klen = kl; o->flag = f[13 + kl]; o->text = f + 18 + kl; o->tlen = tl;
    return 1;
}
// mod 21.1: every allocation failure of the relay's buffers (rb_add, pb_add, the Cmd emitters) is counted here; the relay logs ONE line per session when it is not 0 (r_oom_check in relay.h). The data of the failed call is dropped, as before.
static uint64_t g_rl_oom;
typedef struct { uint8_t *p; size_t len, cap; } PBuf;
static void pb_add(PBuf *b, const void *d, size_t n) {
    if (!n) return;
    if (b->len + n > b->cap) { size_t nc = b->cap ? b->cap : 256; while (nc < b->len + n) nc *= 2; uint8_t *np = (uint8_t *)realloc(b->p, nc); if (!np) { g_rl_oom++; return; } b->p = np; b->cap = nc; }
    memcpy(b->p + b->len, d, n); b->len += n;
}
static void pb_u32(PBuf *b, uint32_t v) { uint8_t x[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) }; pb_add(b, x, 4); }
static void pb_free(PBuf *b) { free(b->p); b->p = NULL; b->len = b->cap = 0; }
// frame body (kind + fields), NOT length prefixed
static void plan_build(PBuf *o, uint8_t kind, uint32_t a, uint32_t b, const uint8_t *key, uint32_t kl, uint8_t flag, const uint8_t *text, uint32_t tl) {
    o->len = 0; pb_add(o, &kind, 1); pb_u32(o, a); pb_u32(o, b); pb_u32(o, kl); pb_add(o, key, kl); pb_add(o, &flag, 1); pb_u32(o, tl); pb_add(o, text, tl);
}

// ---- text lines -----------------------------------------------------------------------------------------------------------------
typedef struct {
    int64_t lv[PL_N]; uint32_t mask;          // `item = i level` lines seen (bit i), last one wins (the game's loop does the same)
    int has_money; int64_t money;
    int n_item, n_money, n_gitem, n_gmoney, n_board, n_diff_add, n_diff_del, n_other;
    int stripped;                              // lines removed from the output
    int n_bad_item;                            // mod 21.1: "item " lines that could not be read (see plan_text_scan)
} PlanLines;
static int pl_is_sp(uint8_t c) { return c == ' ' || c == '\t'; }
static const uint8_t *pl_skip(const uint8_t *p, const uint8_t *e) { while (p < e && pl_is_sp(*p)) p++; return p; }
static int pl_int(const uint8_t **pp, const uint8_t *e, int64_t *v) {
    const uint8_t *p = pl_skip(*pp, e); int neg = 0; int64_t x = 0; int nd = 0;
    if (p < e && *p == '-') { neg = 1; p++; }
    while (p < e && *p >= '0' && *p <= '9') { x = x * 10 + (*p - '0'); p++; nd++; if (nd > 18) return 0; }
    if (!nd) return 0;
    *pp = p; *v = neg ? -x : x; return 1;
}
static int pl_starts(const uint8_t *s, const uint8_t *e, const char *w) { size_t n = strlen(w); return (size_t)(e - s) >= n && !memcmp(s, w, n); }
// ---- mod 21.1: validation of an EXTRA guest's loadout / money (host only; the values every machine then receives are the validated ones) ----
// Evidence (docs\history\stage05 / stage06, decompiled 306410 + 2E62B0, config.ini of game v0.43.1): for guest 1 the unmodified host game keeps only the index test `idx < 19` and stores the level as an unclamped signed 64-bit
// number; money is stored without a comparison (coop_gates_trespass checks gates / walls only). Everything else is enforced by the GUEST'S OWN loadout screen: a level is 0 (absent) or more, never negative; the per-item `max`
// is 0 (no cap) in every shipped block; the only limit is the stage's skill points (SP), and one level costs at least 1 SP, so a level can never exceed the SP of the stage. The shipped SP formula
// (config.ini [skill_points], base 1 + 1 x sqrt(P/10k up to 20,000) + 9 x (sqrt(P/10k) - sqrt(2)) beyond, P <= civilian.max_count 500,000) tops out at about 53 SP. The exact budget depends on the map, the item's sp_cost and the
// player's config, none of which the mod reads, so the exact rule cannot be enforced (docs\TODO.md). What IS enforced is a bound no loadout from any shipped configuration can exceed: 0 <= level <= P3_LV_MAX.
// P3_LV_MAX = 1000 is about 19 times the largest shipped SP total; the mod's own arithmetic (stock = charges x level, police x level) stays far from overflow with it.
#define P3_LV_MAX 1000
static int p3_lv_ok(int64_t v) { return v >= 0 && v <= P3_LV_MAX; }
// 1 = every level of the masked items is in range; *bad = first offending item index (or -1)
static int p3_lv_check(const int64_t lv[PL_N], uint32_t mask, int *bad) {
    if (bad) *bad = -1;
    for (int i = 0; i < PL_N; i++) if ((mask >> i & 1) && !p3_lv_ok(lv[i])) { if (bad) *bad = i; return 0; }
    return 1;
}
// The `money = <v>` line carries the planning money (one float, global 0x6bf5c0) as the integer value of its 32 bits (captured: money = 1159991296 = 0x45168000 = 2400.0f). Accepted: a finite, non-negative float:
// 0 <= v <= 0x7F7FFFFF (sign bit clear, exponent not all ones). A negative number, a value of more than 32 bits, a negative float (either way it may be printed), infinity and NaN are refused. The mod keeps the value only for the log.
static int p3_money_ok(int64_t v) { return v >= 0 && v <= 0x7F7FFFFFLL; }
// Classify and (optionally) strip the loadout/money lines of a plan text. Line grammar as the game reads it [decompiled 306410 item loop, 35C660, 34C0C0]:
//   "item" <sp>+ "=" <int idx> <int level>       (306410 tests the prefix "item " then looks for '=' and splits the remainder into exactly 2 numbers)
//   "money" "=" <int>                            ("money = %v" written by coop_plan_blob / coop_plan_diff)
// Everything else is kept byte for byte. strip=1 removes item/money lines (and only those) from the output text; out may be NULL.
static void plan_text_scan(const uint8_t *t, uint32_t n, int strip, PBuf *out, PlanLines *pl) {
    memset(pl, 0, sizeof *pl);
    uint32_t i = 0;
    while (i < n) {
        uint32_t j = i; while (j < n && t[j] != '\n') j++;
        uint32_t jt = j < n ? j + 1 : j;                       // include the terminator in the kept bytes
        const uint8_t *s = t + i, *e = t + j; if (e > s && e[-1] == '\r') e--;
        int drop = 0;
        if (e - s >= 2 && (pl_starts(s, e, "p ") || pl_starts(s, e, "g "))) pl->n_board++;
        else if (e - s >= 2 && pl_starts(s, e, "+ ")) pl->n_diff_add++;
        else if (e - s >= 2 && pl_starts(s, e, "- ")) pl->n_diff_del++;
        else if (e - s > 5 && pl_starts(s, e, "item ")) {
            const uint8_t *p = s + 4; p = pl_skip(p, e); int64_t idx = 0, lvl = 0; int ok = 0;
            if (p < e && *p == '=') { p++; if (pl_int(&p, e, &idx) && pl_int(&p, e, &lvl)) { p = pl_skip(p, e); ok = p == e; } }
            if (ok && idx >= 0 && idx < PL_N) { pl->lv[idx] = lvl; pl->mask |= 1u << idx; pl->n_item++; drop = strip; }
            else { pl->n_other++; pl->n_bad_item++; drop = strip; }      // mod 21.1: an item line the mod cannot read (more than 18 digits, an index outside 0..18, extra words) is dropped from an extra guest's edit too: the host game tests only the prefix "item " (306410) and would take it as guest 1's loadout
        } else if (pl_starts(s, e, "gitem")) pl->n_gitem++;
        else if (pl_starts(s, e, "gmoney")) pl->n_gmoney++;
        else if (pl_starts(s, e, "money")) {
            const uint8_t *p = s + 5; p = pl_skip(p, e); int64_t v = 0;
            if (p < e && *p == '=') { p++; const uint8_t *q = p; if (pl_int(&q, e, &v)) { q = pl_skip(q, e); if (q == e) { pl->has_money = 1; pl->money = v; pl->n_money++; drop = strip; goto done; } } }
            pl->n_other++; drop = strip;      // mod 21.1: same for a malformed money line
        } else pl->n_other++;
    done:
        if (drop) pl->stripped++; else if (out) pb_add(out, t + i, jt - i);
        i = jt;
    }
}
#define PL_ALL_ITEMS ((1u << PL_N) - 1u)

// ---- edit-counter merging (host side) ---------------------------------------------------------------------------------------------
// Both guests number their Plan_Edits 1,2,3,... independently (global 0x6c7ecc, reset per planning session). The host game keeps ONE counter space
// (ack = max counter seen, every accepted AND refused edit raises it) and each guest merges its pending diff once ack >= its own counter, so the host
// DLL gives every edit that reaches the game a fresh merged id and translates the Plan's ack per recipient.
typedef struct { uint32_t merged, orig; uint8_t g; } PMapEnt;
typedef struct {
    int inited; uint32_t next;            // next merged id
    uint32_t last_orig[NG_MAX + 1];       // last original counter seen per guest (index 1..NG_MAX)
    uint32_t base_g1;                     // G1's counters up to here were sent un-renumbered (identity region) before the map was started
    PMapEnt m[1024]; uint32_t n;          // n = number of entries ever added (ring)
    uint32_t prev_ack;                    // host ack of the previous Plan (for attributing a batch's refusal)
} PMap;
static void pm_reset(PMap *p) { memset(p, 0, sizeof *p); }
static void pm_init(PMap *p, uint32_t g1_last, uint32_t host_ack) {
    uint32_t base = g1_last > host_ack ? g1_last : host_ack;
    p->inited = 1; p->next = base + 1; p->base_g1 = g1_last; p->last_orig[1] = g1_last; p->prev_ack = host_ack;
}
static uint32_t pm_add(PMap *p, unsigned g, uint32_t orig) {
    uint32_t id = p->next++; PMapEnt *e = &p->m[p->n++ & 1023]; e->merged = id; e->orig = orig; e->g = (uint8_t)g; if (g <= NG_MAX) p->last_orig[g] = orig; return id;
}
// ack the guest g must see for host ack A: original counter of g's LAST edit whose merged id <= A; none -> G1 identity region (min(A, base_g1)), G2 -> 0
static uint32_t pm_translate(const PMap *p, unsigned g, uint32_t A) {
    uint32_t cnt = p->n < 1024 ? p->n : 1024;
    for (uint32_t k = 0; k < cnt; k++) {
        const PMapEnt *e = &p->m[(p->n - 1 - k) & 1023];
        if (e->g == g && e->merged <= A) return e->orig;
    }
    return g == 1 ? (A < p->base_g1 ? A : p->base_g1) : 0;
}
// did guest g have an edit with prev < merged <= A (i.e. in the batch this Plan answers)?
static int pm_in_batch(const PMap *p, unsigned g, uint32_t prev, uint32_t A) {
    if (g == 1 && (A < p->base_g1 ? A : p->base_g1) > prev) return 1;      // identity region: G1 counters up to base_g1 were forwarded un-renumbered, one per counter value
    uint32_t cnt = p->n < 1024 ? p->n : 1024;
    for (uint32_t k = 0; k < cnt; k++) { const PMapEnt *e = &p->m[(p->n - 1 - k) & 1023]; if (e->g == g && e->merged > prev && e->merged <= A) return 1; }
    return 0;
}

// ---- frame description for full dumps ---------------------------------------------------------------------------------------------
// text slice of a Plan / Plan_Edit / Plan_Want (13/14/15) or Start (7: [7][u64 id][u32 len][text]) frame
static int frame_text(const uint8_t *f, uint32_t n, const uint8_t **t, uint32_t *tl) {
    if (n >= 1 && (f[0] == 13 || f[0] == 14 || f[0] == 15)) { PlanFr p; if (plan_parse(f, n, &p)) { *t = p.text; *tl = p.tlen; return 1; } return 0; }
    if (n >= 13 && f[0] == 7) { uint32_t l = (uint32_t)f[9] | (uint32_t)f[10] << 8 | (uint32_t)f[11] << 16 | (uint32_t)f[12] << 24; if (13u + l <= n) { *t = f + 13; *tl = l; return 1; } }
    return 0;
}

// ---- G2's own loadout -> stock block: the game's formula (Start FUN_1402e62b0 partner init, decompiled lines 375-446; same code feeds both seats) ----
// stock[s] (s = Stock_Item 0..38, enum values are the identity): the Loadout_Item k whose stock index i2s[k] == s decides it:
//   level < 1 -> 0 ; Police (k=1) -> max(level,1) * max(police_per_level,1) ; cooldown[k] <= 0 -> max(charges[k],1) * level ; else 1.0
//   stock indices that no loadout item maps to stay 0; cheat flag: every mapped stock index = 1e6.
typedef struct { int64_t police; float one; float cooldown[PL_N]; int64_t charges[PL_N]; uint8_t i2s[PL_N]; int cheat; } P3Cfg;
#define P3_STOCK_N 39
static void p3_stock_from_levels(const P3Cfg *c, const int64_t lv[PL_N], float st[P3_STOCK_N]) {
    int mapped[P3_STOCK_N]; for (int i = 0; i < P3_STOCK_N; i++) { st[i] = 0.f; mapped[i] = 0; }
    for (int k = 0; k < PL_N; k++) {
        unsigned s = c->i2s[k]; if (s >= P3_STOCK_N) continue;
        mapped[s] = 1; float v = 0.f;
        if (lv[k] >= 1) {
            if (k == 1) { int64_t a = lv[1] < 1 ? 1 : lv[1], b = c->police < 1 ? 1 : c->police; v = (float)(a * b); }
            else if (c->cooldown[k] <= 0.0f) { int64_t ch = c->charges[k] < 1 ? 1 : c->charges[k]; v = (float)(ch * lv[k]); }
            else v = c->one;
        }
        st[s] = v;
    }
    if (c->cheat) for (int s = 0; s < P3_STOCK_N; s++) if (mapped[s]) st[s] = 1000000.0f;
}
#endif
