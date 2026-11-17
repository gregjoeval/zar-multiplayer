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

#define P3_N 19      // loadout items
#define P3_NS 39     // Stock_Item entries (the hashed part)
typedef struct { int64_t loadout[P3_N]; float stock[P3_NS]; int64_t rech[P3_N]; float spent[P3_N]; } PoolImg;
enum { POOL_H = 0, POOL_G1 = 1, POOL_G2 = 2 };
static const char *p3_name(int id) { return id == 0 ? "host" : id == 1 ? "g1" : id == 2 ? "g2" : "?"; }

// ---- attribution rules (pure) -------------------------------------------------------------------------------------------
// A queue entry's canonical key is (origin pool id << 24) | origin seq (host = 0 => natural seq). The game sorts a tick's batch by
// (side byte, key). Required total order on every machine: host < g1 < g2.
//   host machine : host side 0; g1,g2 side 1 (the game's "remote" side)       -> order by key: g1 < g2          (unchanged from stage 4)
//   g1 machine   : host side 0, own side 1 (== ba9, "mine path"), g2 DEPLOY tagged side 2 (> own side 1)
//   g2 machine   : host side 0, g1 DEPLOY tagged side 0 (sorts after host: key 1<<24 > any host seq), own side 1
// Only DEPLOY (op 0) commands get the new tags: they are the only ones that need a pool. Pause/Menu_Hold keep the stage 4 tag (my side)
// because the hold-flag arrays are indexed by the side byte and are only 2 wide. Returns the side to write, or -1 = keep stage 4 tag.
static int p3_foreign_side(int local, int origin, int is_deploy) {
    if (!is_deploy) return -1;
    if (local == POOL_G1 && origin == POOL_G2) return 2;
    if (local == POOL_G2 && origin == POOL_G1) return 0;
    return -1;
}
// Executor-time check of a batch entry on the PARTNER path (side != ba9): which pool must be loaded. 0 = invalid (why filled).
static int p3_exec_origin(int local, unsigned side, uint32_t key, unsigned ba9, int *origin, const char **why) {
    unsigned o = key >> 24;
    if (o > 2) { *why = "key origin index > 2"; return 0; }
    if ((int)o == local) { *why = "partner path for the local pool"; return 0; }
    if (side == ba9) { *why = "side equals my side (not a partner-path entry)"; return 0; }
    int ok = 0;
    switch (local) {
    case POOL_H:  ok = side == 1 && (o == 1 || o == 2); break;
    case POOL_G1: ok = (side == 0 && o == 0) || (side == 2 && o == 2); break;
    case POOL_G2: ok = side == 0 && (o == 0 || o == 1); break;
    }
    if (!ok) { *why = "side/origin combination not allowed for this machine"; return 0; }
    *origin = (int)o; return 1;
}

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
    int local, ready, broken;
    int mine_cur, part_cur;
    int in_tick, nest, exec_pool, hash_open, saved_part;
    PoolImg stor[3], snap;
    uint64_t n_exec[3], n_tick_third, n_place, n_hash, n_swap;
    int viol_logged, lenient, pre_mine, pre_part;   /* lenient (ZAR_POOL3_STRICT=0): a failed image comparison is only logged */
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
    if (mid < 0 || mid > 2 || pid < 0 || pid > 2 || mid == pid) { p3_violation(s, "place(%d,%d) invalid", mid, pid); return; }
    if (s->mine_cur == mid && s->part_cur == pid) return;
    PoolImg a, b; s->env.rd(s->env.ud, 0, &a); s->env.rd(s->env.ud, 1, &b);
    s->stor[s->mine_cur] = a; s->stor[s->part_cur] = b;
    s->env.wr(s->env.ud, 0, &s->stor[mid]); s->env.wr(s->env.ud, 1, &s->stor[pid]);
    s->mine_cur = mid; s->part_cur = pid; s->n_place++;
}
// G2's initial pool: an exact copy of the Guest seat's freshly initialised pool. Drop-in point for a separate G2 loadout (stage 6).
static void p3_make_g2_pool(const PoolImg *guest, PoolImg *out) { *out = *guest; }

// called after the game's Start (FUN_1402e62b0) finished: slots hold (mine, partner) = (host,guest) on the host, (guest,host) on guests
static void p3_init(P3 *s, int local) {
    PoolImg m, p, h, g;
    s->env.rd(s->env.ud, 0, &m); s->env.rd(s->env.ud, 1, &p);
    if (local == POOL_H) { h = m; g = p; } else { g = m; h = p; }
    s->local = local; s->broken = 0; s->viol_logged = 0;
    s->stor[POOL_H] = h; s->stor[POOL_G1] = g; p3_make_g2_pool(&g, &s->stor[POOL_G2]);
    int part = local == POOL_H ? POOL_G1 : POOL_H;
    s->env.wr(s->env.ud, 0, &s->stor[local]); s->env.wr(s->env.ud, 1, &s->stor[part]);
    s->mine_cur = local; s->part_cur = part; s->nest = s->in_tick = s->hash_open = 0; s->ready = 1;
    memset(s->n_exec, 0, sizeof s->n_exec); s->n_tick_third = s->n_place = s->n_hash = s->n_swap = 0;
}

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
        if (origin < 0 || origin > 2 || origin == s->local) { p3_violation(s, "exec swap-in with bad origin %d", origin); break; }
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
        int third = 3 - s->mine_cur - s->part_cur;
        p3_place(s, s->local, third);
        if (s->broken) break;
        s->env.swap(s->env.ud); p3_exchange(s);
        s->env.tick(s->env.ud);
        s->env.swap(s->env.ud); p3_exchange(s);
        s->n_tick_third++;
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
