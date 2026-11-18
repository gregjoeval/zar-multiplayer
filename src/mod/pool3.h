// pool3.h - stage 5: third battle-ability pool. Pure bookkeeping logic (no Windows, no game memory): used by zarhook.c (in the game,
// with an Env that reads/writes the game's two slots) and by test\ (with a model Env).
//
// The game has TWO seat slots ("mine" and "partner"), exchanged by FUN_1402f0f30 (the "swap") around every partner command and
// around the partner's per-tick recharge. We have THREE pools: POOL_H (host's), POOL_G1, POOL_G2. The mine slot always holds the
// LOCAL player's pool (so the HUD / click gate / reservation logic are untouched); the partner slot is a cache that holds whichever
// foreign pool is needed next; the third pool lives in stor[]. place(m,p) rearranges residents; every hooked swap updates the tracker.
//
// Invariants (checked, violation => log once + disable all further substitution):
//   - outside a swap window mine_cur == local;  nest (exec window) is 0 or 1, never 2;  in_tick and nest never both set
//   - after an exec swap-in the mine slot holds exactly the image that was placed in the partner slot before (snapshot compare)
//   - every swap-in is matched by a swap-out (balanced), tick pair likewise
#ifndef POOL3_H
#define POOL3_H
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include "plan3.h"

#define P3_N 19      // loadout items
#define P3_NS 39     // Stock_Item entries (the hashed part)
typedef struct { int64_t loadout[P3_N]; float stock[P3_NS]; int64_t rech[P3_N]; float spent[P3_N]; } PoolImg;
#define NG_MAX 7        // maximum number of guests (G1 + up to 6 extra); pool ids 0 = host, 1..NG_MAX = guest index
#define P3_MAXP (NG_MAX + 1)
enum { POOL_H = 0, POOL_G1 = 1, POOL_G2 = 2 };
static const char *p3_name(int id) { static const char *n[P3_MAXP] = { "host", "g1", "g2", "g3", "g4", "g5", "g6", "g7" }; return id >= 0 && id < P3_MAXP ? n[id] : "?"; }

// ---- attribution rules (pure) -------------------------------------------------------------------------------------------
// A queue entry's canonical key is (origin pool id << 24) | origin seq (host = 0 => natural seq). The game sorts a tick's batch by
// (side byte, key). Required total order on every machine: host < g1 < g2 < ... < gN.   (stage 8: general N)
//   host machine : host side 0; every guest side 1 (the game's "remote" side)  -> order by key: g1 < g2 < ...  (unchanged from stage 4)
//   guest k      : host side 0 (native), foreign guests j<k DEPLOY tagged side 0 (keys j<<24|seq sort after every host seq), own side 1 (== ba9),
//                  foreign guests j>k DEPLOY tagged side 2.   => (side, key) order = host, g1..g(k-1), own, g(k+1)..gN  on every machine.
//   Only the side values 0, 1, 2 occur, exactly the ones stage 7 verified live for N=2 (g1 machine: g2 -> 2; g2 machine: g1 -> 0).
// Only DEPLOY (op 0) commands get the new tags: they are the only ones that need a pool. Pause/Menu_Hold keep the stage 4 tag (my side)
// because the hold-flag arrays are indexed by the side byte and are only 2 wide. Returns the side to write, or -1 = keep stage 4 tag.
static int p3_foreign_side(int local, int origin, int is_deploy) {
    if (!is_deploy) return -1;
    if (local < 1 || local >= P3_MAXP || origin < 1 || origin >= P3_MAXP || origin == local) return -1;
    return origin < local ? 0 : 2;
}
// Executor-time check of a batch entry on the PARTNER path (side != ba9): which pool must be loaded. 0 = invalid (why filled).
static int p3_exec_origin_n(int local, int np, unsigned side, uint32_t key, unsigned ba9, int *origin, const char **why) {
    unsigned o = key >> 24;
    if (np < 2 || np > P3_MAXP || local < 0 || local >= np) { *why = "bad pool count / local pool"; return 0; }
    if (o >= (unsigned)np) { *why = "key origin index >= number of pools"; return 0; }
    if ((int)o == local) { *why = "partner path for the local pool"; return 0; }
    if (side == ba9) { *why = "side equals my side (not a partner-path entry)"; return 0; }
    int ok = 0;
    if (local == POOL_H) ok = side == 1 && o >= 1;
    else ok = (o < (unsigned)local && side == 0) || (o > (unsigned)local && side == 2);
    if (!ok) { *why = "side/origin combination not allowed for this machine"; return 0; }
    *origin = (int)o; return 1;
}
static int p3_exec_origin(int local, unsigned side, uint32_t key, unsigned ba9, int *origin, const char **why) { return p3_exec_origin_n(local, 3, side, key, ba9, origin, why); }

// ---- bookkeeping --------------------------------------------------------------------------------------------------------
enum { SITE_NONE = 0, SITE_START1, SITE_START2, SITE_TICK_IN, SITE_TICK_OUT, SITE_EXEC_IN, SITE_EXEC_OUT };
typedef struct P3Env {
    void *ud;
    void (*rd)(void *ud, int slot, PoolImg *out);        // slot 0 = mine, 1 = partner
    void (*wr)(void *ud, int slot, const PoolImg *in);
    void (*swap)(void *ud);                              // the game's ORIGINAL swap (trampoline)
    void (*tick)(void *ud);                              // FUN_140188d00 on the mine slot
    void (*logf)(void *ud, const char *fmt, ...);
} P3Env;

typedef struct P3 {
    P3Env env;
    int local, ready, broken, np;   /* np = number of pools (ids 0..np-1, host + guests 1..np-1), 2..P3_MAXP */
    int mine_cur, part_cur;
    int in_tick, nest, exec_pool, hash_open, saved_part;
    PoolImg stor[P3_MAXP], snap;
    uint64_t n_exec[P3_MAXP], n_tick_third, n_place, n_hash, n_swap;
    int g2_src;   /* 0 = copy of the Guest seat, 1 = built from G2's own loadout (stage 6) */
    int viol_logged, lenient, pre_mine, pre_part; unsigned xsrc_mask;   /* bit k: pool k was built from guest k's own loadout */   /* lenient (ZAR_POOL3_STRICT=0): a failed image comparison is only logged */
} P3;

#define P3LOG(S, ...) do { if ((S)->env.logf) (S)->env.logf((S)->env.ud, __VA_ARGS__); } while (0)
static void p3_violation(P3 *s, const char *fmt, ...) {
    char b[600]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    if (!s->viol_logged) P3LOG(s, "POOL3 INVARIANT VIOLATION: %s (local=%s mine_cur=%s part_cur=%s nest=%d in_tick=%d) -> pool substitution DISABLED from now on; this machine will desync",
                               b, p3_name(s->local), p3_name(s->mine_cur), p3_name(s->part_cur), s->nest, s->in_tick);
    s->viol_logged = 1; s->broken = 1;
}
// field-wise compare of a slot readback against the expected image (NOT memcmp: PoolImg has 4 bytes of struct padding after stock[] that
// the field-wise env readers leave uninitialised - that was the first live battle's false violation). Fills a compact diff, returns #diffs.
static int p3_diff_range(char *o, size_t n, size_t *k, const char *nm, const void *a, const void *b, int cnt, int isf) {
    int nd = 0, shown = 0;
    for (int i = 0; i < cnt; i++) {
        int d = isf ? memcmp((const float *)a + i, (const float *)b + i, 4) : memcmp((const int64_t *)a + i, (const int64_t *)b + i, 8);
        if (!d) continue;
        nd++;
        if (shown < 16 && *k + 90 < n) {
            shown++;
            if (isf) *k += (size_t)snprintf(o + *k, n - *k, " %s[%d] slot=%g exp=%g;", nm, i, (double)((const float *)a)[i], (double)((const float *)b)[i]);
            else *k += (size_t)snprintf(o + *k, n - *k, " %s[%d] slot=%lld exp=%lld;", nm, i, (long long)((const int64_t *)a)[i], (long long)((const int64_t *)b)[i]);
        }
    }
    if (nd > shown && *k + 40 < n) *k += (size_t)snprintf(o + *k, n - *k, " (%s: %d more);", nm, nd - shown);
    return nd;
}
static int p3_img_diff(const PoolImg *slot, const PoolImg *exp, char *o, size_t n) {
    size_t k = 0; o[0] = 0;
    return p3_diff_range(o, n, &k, "loadout", slot->loadout, exp->loadout, P3_N, 0) + p3_diff_range(o, n, &k, "stock", slot->stock, exp->stock, P3_NS, 1)
         + p3_diff_range(o, n, &k, "rech", slot->rech, exp->rech, P3_N, 0) + p3_diff_range(o, n, &k, "spent", slot->spent, exp->spent, P3_N, 1);
}
static void p3_reset(P3 *s) { s->ready = 0; s->nest = s->in_tick = s->hash_open = 0; }
static void p3_exchange(P3 *s) { int t = s->mine_cur; s->mine_cur = s->part_cur; s->part_cur = t; s->n_swap++; }

// rearrange so that pool mid is in the mine slot and pool pid in the partner slot (3rd pool ends up in stor[])
static void p3_place(P3 *s, int mid, int pid) {
    if (mid < 0 || mid >= s->np || pid < 0 || pid >= s->np || mid == pid) { p3_violation(s, "place(%d,%d) invalid", mid, pid); return; }
    if (s->mine_cur == mid && s->part_cur == pid) return;
    PoolImg a, b; s->env.rd(s->env.ud, 0, &a); s->env.rd(s->env.ud, 1, &b);
    s->stor[s->mine_cur] = a; s->stor[s->part_cur] = b;
    s->env.wr(s->env.ud, 0, &s->stor[mid]); s->env.wr(s->env.ud, 1, &s->stor[pid]);
    s->mine_cur = mid; s->part_cur = pid; s->n_place++;
}
// Extra guests' initial pools (guest index >= 2). Stage 5: an exact copy of the Guest seat's freshly initialised pool. Stage 6/8: when the host's decision (the private
// LOADOUT frame, or the host's own frozen decision) says "guest g loadout = levels", that pool is built from the guest's own levels with the game's own Start formula
// (plan3.h), after the formula has been checked bit-for-bit against what the game itself just built for BOTH seats on this machine. Any doubt => the stage 5 copy (and a loud log line).
typedef struct { int np; int use[P3_MAXP]; int64_t lv[P3_MAXP][P3_N]; const P3Cfg *cfg; } P3Spec;      // np = pool count; use[g] / lv[g] for g >= 2
typedef struct { int use; int64_t lv[P3_N]; const P3Cfg *cfg; } P3G2Spec;                              // stage 6/7 shape (guest 2 only), kept for the tests
static void p3_make_g2_pool(const PoolImg *guest, PoolImg *out) { *out = *guest; }
// 1 = the formula reproduces both seats' stock blocks exactly (and the seats' recharge/spent counters are zero, as the formula assumes)
static int p3_formula_selftest(const P3Cfg *c, const PoolImg *h, const PoolImg *g, char *note, size_t nn, int *weak) {
    const PoolImg *seat[2] = { h, g }; const char *nm[2] = { "host seat", "guest seat" }; int nz = 0;
    for (int i = 0; i < 2; i++) {
        float st[P3_NS]; p3_stock_from_levels(c, seat[i]->loadout, st);
        for (int k = 0; k < P3_N; k++) { if (seat[i]->loadout[k]) nz++; if (seat[i]->rech[k] != 0 || seat[i]->spent[k] != 0.0f) { snprintf(note, nn, "%s: recharge/spent counter [%d] is not zero at Start", nm[i], k); return 0; } }
        for (int s = 0; s < P3_NS; s++) if (memcmp(&st[s], &seat[i]->stock[s], 4)) { snprintf(note, nn, "%s: stock[%d] formula=%g game=%g (loadout level of the item=%lld)", nm[i], s, (double)st[s], (double)seat[i]->stock[s], (long long)0); return 0; }
    }
    *weak = nz == 0; snprintf(note, nn, "formula reproduces the host seat and the guest seat exactly (%d non-zero loadout levels checked%s)", nz, nz ? "" : "; WEAK: both seats are empty");
    return 1;
}

// called after the game's Start (FUN_1402e62b0) finished: slots hold (mine, partner) = (host,guest) on the host, (guest,host) on guests
static void p3_initn(P3 *s, int local, const P3Spec *spec) {
    PoolImg m, p, h, g;
    int np = spec && spec->np >= 3 && spec->np <= P3_MAXP ? spec->np : 3;
    s->env.rd(s->env.ud, 0, &m); s->env.rd(s->env.ud, 1, &p);
    if (local == POOL_H) { h = m; g = p; } else { g = m; h = p; }
    s->np = np; s->local = local; s->broken = 0; s->viol_logged = 0;
    s->stor[POOL_H] = h; s->stor[POOL_G1] = g;
    for (int k = 2; k < np; k++) p3_make_g2_pool(&g, &s->stor[k]);
    s->g2_src = 0; s->xsrc_mask = 0;
    if (local >= np) { p3_violation(s, "local pool %d >= pool count %d", local, np); return; }
    if (spec && spec->cfg) {
        char note[300]; int weak = 0, fok = -1;
        for (int k = 2; k < np; k++) {
            if (!spec->use[k]) { P3LOG(s, "PLAN3 P_%s = copy of the Guest seat (the host's decision: none / no loadout of that guest)", p3_name(k)); continue; }
            if (fok < 0) fok = p3_formula_selftest(spec->cfg, &h, &g, note, sizeof note, &weak);
            if (fok) {
                PoolImg o; memset(&o, 0, sizeof o); memcpy(o.loadout, spec->lv[k], sizeof o.loadout); p3_stock_from_levels(spec->cfg, spec->lv[k], o.stock);
                s->stor[k] = o; s->xsrc_mask |= 1u << k; if (k == 2) s->g2_src = 1;
                P3LOG(s, "PLAN3 P_%s built from guest %d's own loadout: %s", p3_name(k), k, note);
            } else P3LOG(s, "PLAN3 P_%s FALLBACK to a copy of the Guest seat: the game's Start formula could not be verified on this machine (%s). The other machines may differ -> POOLCHECK will show it", p3_name(k), note);
        }
    }
    int part = local == POOL_H ? POOL_G1 : POOL_H;
    s->env.wr(s->env.ud, 0, &s->stor[local]); s->env.wr(s->env.ud, 1, &s->stor[part]);
    s->mine_cur = local; s->part_cur = part; s->nest = s->in_tick = s->hash_open = 0; s->ready = 1;
    memset(s->n_exec, 0, sizeof s->n_exec); s->n_tick_third = s->n_place = s->n_hash = s->n_swap = 0;
}
static void p3_init2(P3 *s, int local, const P3G2Spec *spec) {       // stage 6/7 entry point: exactly three pools
    P3Spec sp; memset(&sp, 0, sizeof sp); sp.np = 3;
    if (spec) { sp.cfg = spec->cfg; sp.use[2] = spec->use && spec->cfg; memcpy(sp.lv[2], spec->lv, sizeof sp.lv[2]); }
    p3_initn(s, local, spec ? &sp : NULL);
}
static void p3_init(P3 *s, int local) { p3_init2(s, local, NULL); }

static void p3_stock_of(P3 *s, int id, float out[P3_NS]) {
    PoolImg t;
    if (id == s->mine_cur) { s->env.rd(s->env.ud, 0, &t); memcpy(out, t.stock, sizeof t.stock); }
    else if (id == s->part_cur) { s->env.rd(s->env.ud, 1, &t); memcpy(out, t.stock, sizeof t.stock); }
    else memcpy(out, s->stor[id].stock, sizeof s->stor[id].stock);
}
static uint64_t p3_stock_hash(const float st[P3_NS]) {
    uint64_t h = 1469598103934665603ULL; const uint8_t *p = (const uint8_t *)st;
    for (size_t i = 0; i < P3_NS * sizeof(float); i++) { h ^= p[i]; h *= 1099511628211ULL; }
    return h;
}
static uint64_t p3_pool_hash(P3 *s, int id) { float st[P3_NS]; p3_stock_of(s, id, st); return p3_stock_hash(st); }

// ---- swap hooks (the call site is identified by the caller from the return address) ----
static void p3_swap_pre(P3 *s, int site, int origin) {
    if (!s->ready || s->broken) return;
    switch (site) {
    case SITE_TICK_IN:
        if (s->nest || s->in_tick || s->mine_cur != s->local) p3_violation(s, "tick swap-in at wrong state");
        break;
    case SITE_TICK_OUT:
        if (!s->in_tick || s->nest || s->part_cur != s->local) p3_violation(s, "tick swap-out at wrong state");
        break;
    case SITE_EXEC_IN:
        if (s->nest || s->in_tick || s->mine_cur != s->local) { p3_violation(s, "exec swap-in at wrong state"); break; }
        if (origin < 0 || origin >= s->np || origin == s->local) { p3_violation(s, "exec swap-in with bad origin %d", origin); break; }
        s->pre_mine = s->mine_cur; s->pre_part = s->part_cur;      // tracker state before the placement (for the diff report)
        p3_place(s, s->local, origin);
        s->env.rd(s->env.ud, 1, &s->snap);   // what the partner slot holds now (stor[origin] may be stale when the pool was already resident)
        s->exec_pool = origin;
        break;
    case SITE_EXEC_OUT:
        if (s->nest != 1 || s->part_cur != s->local || s->mine_cur != s->exec_pool) p3_violation(s, "exec swap-out at wrong state");
        break;
    default: break;
    }
}
static void p3_swap_post(P3 *s, int site) {
    if (!s->ready || s->broken) return;
    switch (site) {
    case SITE_TICK_IN:  p3_exchange(s); s->in_tick = 1; break;
    case SITE_TICK_OUT: {
        p3_exchange(s); s->in_tick = 0;
        if (s->mine_cur != s->local) { p3_violation(s, "after tick swap-out mine slot is not local"); break; }
        // the game ticked mine (elsewhere) and whichever pool sat in the partner slot; tick the remaining pool ourselves, once per step
        // stage 8: every pool other than local and the one in the partner slot (= the one the game ticked inside the swap window) is ticked here, once per step
        int ticked = s->part_cur;
        for (int q = 0; q < s->np && !s->broken; q++) {
            if (q == s->local || q == ticked) continue;
            p3_place(s, s->local, q);
            if (s->broken) break;
            s->env.swap(s->env.ud); p3_exchange(s);
            s->env.tick(s->env.ud);
            s->env.swap(s->env.ud); p3_exchange(s);
            s->n_tick_third++;
        }
        break; }
    case SITE_EXEC_IN: {
        p3_exchange(s); s->nest = 1;
        PoolImg now; s->env.rd(s->env.ud, 0, &now);
        char d[3000]; int nd = p3_img_diff(&now, &s->snap, d, sizeof d);
        if (nd) {
            static int nonstrict_logs;
            if (!s->lenient || nonstrict_logs++ < 20)
                P3LOG(s, "POOL3 COMPARE MISMATCH%s: after exec swap-in (origin %s) the mine slot differs from the image placed in the partner slot in %d entries; tracker before placement: mine=%s part=%s, after: mine=%s part=%s; diffs:%s",
                      !s->lenient ? "" : " (non-strict: substitution continues)", p3_name(s->exec_pool), nd, p3_name(s->pre_mine), p3_name(s->pre_part), p3_name(s->mine_cur), p3_name(s->part_cur), d);
            if (!s->lenient) p3_violation(s, "after exec swap-in the mine slot does not hold the loaded pool image (%d entries differ, see POOL3 COMPARE MISMATCH)", nd);
        }
        break; }
    case SITE_EXEC_OUT:
        p3_exchange(s); s->nest = 0; s->n_exec[s->exec_pool]++;
        if (s->mine_cur != s->local) p3_violation(s, "after exec swap-out mine slot is not local");
        break;
    default: break;
    }
}

// ---- hash presentation: every machine must feed the game's hash the canonical pair (P_host, P_g1) -> host-first order ----
// the game's hash reads (mine, partner) arranged by ba9: host (ba9 0): mine then partner; guests (ba9 1): partner then mine.
static void p3_hash_pre(P3 *s) {
    if (!s->ready || s->broken) return;
    if (s->nest || s->in_tick) { p3_violation(s, "hash inside a swap window"); return; }
    s->saved_part = s->part_cur;
    if (s->local == POOL_H) p3_place(s, POOL_H, POOL_G1); else p3_place(s, POOL_G1, POOL_H);
    s->hash_open = 1; s->n_hash++;
}
static void p3_hash_post(P3 *s) {
    if (!s->hash_open) return;
    s->hash_open = 0;
    if (s->broken) return;
    p3_place(s, s->local, s->saved_part);
}
#endif

