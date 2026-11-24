// own3.h - pure helpers for who owns which guest-seat placement (host side; no Windows, no game memory; used by relay.h and test\).
//
// Why: the game knows two seats, host and "the guest". Every guest of the mod sits on that one guest seat, so with the unmodified texts every guest game believes it owns EVERY guest-seat
// placement (the host writes them as `g ...` instead of `p ...` in each Plan) and its Refund All removes them all. The host relay therefore remembers which guest really placed each
// guest-seat line, shows every guest only its own lines as `g ` (the others as `p `, i.e. the partner's) and keeps a guest's edit away from the host game when it removes a line the guest does not own.
//
// Line identity [decompiled 35BA80 / 3719A0 / 3508E0, confirmed on the captured v0.44.0 frames]: the game keeps the owned set as a list of line TEXTS; a board line is "<mark> <text>" with mark `p` (host) or `g` (guest seat) in a
// Plan / Start, and a guest's Plan_Edit carries the diff lines "+ p <text>" / "- p <text>" (the mark in a diff is `p` even for a line the guest owns). Identity = <text> byte for byte (without the mark, without a trailing CR).
//
// Model: the table holds one entry per `g ` line of the LAST host Plan, in text order (entry i = the i-th `g ` line), with its owner (1..NG_MAX; 0 = nobody: the owner left). It is rebuilt from every host Plan:
// a line keeps the owner it had in the previous table (matched by text, one entry per occurrence), otherwise it is the owner of a pending add (a `+ p` line of an accepted guest edit whose merged id the host has acknowledged
// by now), otherwise it is unknown and counts as guest 1's (what the unmodified game means). Pending adds are resolved (taken or forgotten) as soon as the host ack reaches their merged id: an edit the host game refused
// never produces the line, so its pending entry is simply forgotten. Everything is bounded: OW_ENT_MAX lines, OW_LINE_MAX bytes per tracked line, OW_PEND_MAX pending adds, OW_DIFF_MAX diff lines examined per edit.
#ifndef OWN3_H
#define OWN3_H
#include "plan3.h"

#define OW_ENT_MAX 1536u          // guest-seat lines tracked (more: owner = guest 1, counted)
#define OW_ARENA_MAX (192u * 1024u)
#define OW_LINE_MAX 1024u         // longest line text tracked / accepted in a removal (the longest real line, a 14 point zone, is about 350 bytes)
#define OW_PEND_MAX 256u          // unresolved adds of accepted edits
#define OW_PARENA_MAX (32u * 1024u)
#define OW_DIFF_MAX 4096u         // diff lines of one edit that are examined; the rest are dropped
#define OW_UNTRACKED 0xFFFFu      // OwEnt.len of a line whose text is not stored

typedef struct { uint32_t off; uint16_t len; uint8_t owner; uint8_t pad; } OwEnt;
typedef struct { OwEnt e[OW_ENT_MAX]; uint32_t n, alen; } OwTab;
typedef struct { uint32_t off, merged; uint16_t len; uint8_t owner; uint8_t pad; } OwPend;
typedef struct {
    OwTab t[2]; int cur; uint8_t *ar[2], *par;
    OwPend p[OW_PEND_MAX]; uint32_t np, palen;
    int broken;                                  // the arenas could not be allocated: every guest-seat line counts as guest 1's, every removal of an extra guest is dropped
    uint64_t n_unknown, n_over, n_pend_full, n_rewritten;     // lines taken as guest 1's without evidence / lines beyond the bounds / adds that could not be remembered / lines shown to a guest as the partner's
    uint64_t n_drop[NG_MAX + 1][4];              // per guest: removals dropped because [0] another guest owns the line [1] the host owns it or it is unknown [2] malformed diff line [3] beyond OW_DIFF_MAX
} Own;

static int ow_ensure(Own *o) {
    if (o->broken) return 0;
    if (!o->ar[0]) {
        o->ar[0] = (uint8_t *)malloc(OW_ARENA_MAX); o->ar[1] = (uint8_t *)malloc(OW_ARENA_MAX); o->par = (uint8_t *)malloc(OW_PARENA_MAX);
        if (!o->ar[0] || !o->ar[1] || !o->par) { free(o->ar[0]); free(o->ar[1]); free(o->par); o->ar[0] = o->ar[1] = o->par = NULL; o->broken = 1; g_rl_oom++; return 0; }
    }
    return 1;
}
static void ow_reset(Own *o) { o->t[0].n = o->t[0].alen = o->t[1].n = o->t[1].alen = 0; o->cur = 0; o->np = o->palen = 0; }
static void ow_free(Own *o) { free(o->ar[0]); free(o->ar[1]); free(o->par); memset(o, 0, sizeof *o); }
static void ow_pend_clear(Own *o) { o->np = o->palen = 0; }

// next line of a text: s..e = the line without LF and without a trailing CR; *st = offset of its first byte; *i advances past the terminator. 0 at the end.
static int ow_line(const uint8_t *t, uint32_t n, uint32_t *i, const uint8_t **s, const uint8_t **e, uint32_t *st) {
    if (*i >= n) return 0;
    uint32_t a = *i, j = a; while (j < n && t[j] != '\n') j++;
    *st = a; *s = t + a; *e = t + j; if (*e > *s && (*e)[-1] == '\r') (*e)--;
    *i = j < n ? j + 1 : j; return 1;
}
static int ow_is_g(const uint8_t *s, const uint8_t *e) { return e - s >= 2 && s[0] == 'g' && s[1] == ' '; }
// strict diff line: "+ p <x>" / "- p <x>" / "+ g <x>" / "- g <x>" with a non-empty <x>
static int ow_is_diff(const uint8_t *s, const uint8_t *e) { return e - s > 4 && (s[0] == '+' || s[0] == '-') && s[1] == ' ' && (s[2] == 'p' || s[2] == 'g') && s[3] == ' '; }
static int ow_same(const uint8_t *a, uint32_t al, const uint8_t *b, uint32_t bl) { return al == bl && !memcmp(a, b, al); }

// ---- the table from a host Plan / Start text -------------------------------------------------------------------------------------
// ack = the host ack of the Plan (pending adds with merged id <= ack are resolved); all = resolve every pending add (Start). Lines are matched in text order.
static void ow_apply(Own *o, const uint8_t *text, uint32_t n, uint32_t ack, int all) {
    if (!ow_ensure(o)) return;
    OwTab *old = &o->t[o->cur], *nw = &o->t[o->cur ^ 1]; const uint8_t *oar = o->ar[o->cur]; uint8_t *nar = o->ar[o->cur ^ 1];
    uint8_t used[OW_ENT_MAX], pused[OW_PEND_MAX]; memset(used, 0, old->n); memset(pused, 0, o->np);
    nw->n = 0; nw->alen = 0;
    uint32_t i = 0, st; const uint8_t *s, *e;
    while (ow_line(text, n, &i, &s, &e, &st)) {
        if (!ow_is_g(s, e)) continue;
        const uint8_t *lt = s + 2; uint32_t ll = (uint32_t)(e - lt); int owner = -1;
        if (ll <= OW_LINE_MAX) {
            for (uint32_t k = 0; k < old->n && owner < 0; k++) if (!used[k] && old->e[k].len == ll && !memcmp(oar + old->e[k].off, lt, ll)) { used[k] = 1; owner = old->e[k].owner; }
            for (uint32_t k = 0; k < o->np && owner < 0; k++) if (!pused[k] && (all || o->p[k].merged <= ack) && o->p[k].len == ll && !memcmp(o->par + o->p[k].off, lt, ll)) { pused[k] = 1; owner = o->p[k].owner; }
        }
        if (owner < 0) { owner = 1; o->n_unknown++; }
        if (nw->n >= OW_ENT_MAX) { o->n_over++; continue; }                // beyond the table: unknown = guest 1's (ow_owner_at)
        OwEnt *x = &nw->e[nw->n++]; x->owner = (uint8_t)owner; x->pad = 0;
        if (ll <= OW_LINE_MAX && nw->alen + ll <= OW_ARENA_MAX) { x->off = nw->alen; x->len = (uint16_t)ll; memcpy(nar + nw->alen, lt, ll); nw->alen += ll; }
        else { x->off = 0; x->len = OW_UNTRACKED; o->n_over++; }
    }
    o->cur ^= 1;
    {   uint32_t k2 = 0, dst = 0;                                            // forget the resolved adds (compact in place; text only moves down)
        for (uint32_t k = 0; k < o->np; k++) {
            if (all || o->p[k].merged <= ack) continue;
            OwPend q = o->p[k]; memmove(o->par + dst, o->par + q.off, q.len); q.off = dst; dst += q.len; o->p[k2++] = q;
        }
        o->np = k2; o->palen = dst; }
}
static int ow_owner_at(const Own *o, uint32_t idx) { if (o->broken) return 1; const OwTab *t = &o->t[o->cur]; return idx < t->n ? t->e[idx].owner : 1; }

// copy of `text` for guest `who`: the i-th `g ` line stays `g ` when its owner is `who`, otherwise it becomes `p ` (same length). Returns the number of lines changed.
static int ow_rewrite(const Own *o, const uint8_t *text, uint32_t n, int who, PBuf *out) {
    out->len = 0; pb_add(out, text, n); if (out->len != n) return 0;
    int ch = 0; uint32_t i = 0, st, gi = 0; const uint8_t *s, *e;
    while (ow_line(text, n, &i, &s, &e, &st)) if (ow_is_g(s, e)) { if (ow_owner_at(o, gi++) != who) { out->p[st] = 'p'; ch++; } }
    return ch;
}
// departure of guest g: its lines stay guest-seat lines for the host game, but belong to nobody (owner 0): every remaining guest sees them as the partner's
static void ow_owner_left(Own *o, int g) {
    for (int c = 0; c < 2; c++) for (uint32_t k = 0; k < o->t[c].n; k++) if (o->t[c].e[k].owner == g) o->t[c].e[k].owner = 0;
    for (uint32_t k = 0; k < o->np; k++) if (o->p[k].owner == g) o->p[k].owner = 0;
}

// ---- a guest's edit ----------------------------------------------------------------------------------------------------------------
typedef struct { int n_add, n_del, n_drop[4], kept; char first[64]; } OwEdit;      // n_drop as Own.n_drop; kept = bytes written to `out`; first = the first dropped line (at most 60 bytes)
// Filters the text of guest g's Plan_Edit and remembers its `+` lines as pending adds (merged = the id the host game will see). With enforce, a `-` diff line is kept only when g owns that line
// (a line of the table with owner g, or an add of g not resolved yet); every other `-` line, every `+`/`-` line that is not exactly "+ p x" / "- p x" / "+ g x" / "- g x" and every raw board line ("p x" / "g x") is dropped.
// All other lines (money, item, gift, gtook ...) and the terminators of the kept lines are copied byte for byte. out may be NULL.
static void ow_edit(Own *o, unsigned g, uint32_t merged, const uint8_t *text, uint32_t n, int enforce, PBuf *out, OwEdit *r) {
    memset(r, 0, sizeof *r);
    if (!ow_ensure(o)) { if (!enforce) { if (out) pb_add(out, text, n); r->kept = (int)n; return; } }
    uint8_t tused[OW_ENT_MAX], pused[OW_PEND_MAX]; if (!o->broken) { memset(tused, 0, o->t[o->cur].n); memset(pused, 0, sizeof pused); }
    const OwTab *tb = &o->t[o->cur]; const uint8_t *tar = o->ar[o->cur];
    uint32_t i = 0, st, nd = 0; const uint8_t *s, *e;
    while (ow_line(text, n, &i, &s, &e, &st)) {
        uint32_t jt = (uint32_t)(i);                                                      // end of the line including its terminator
        int drop = -1;                                                                    // -1 keep, else the n_drop class
        if (ow_is_diff(s, e)) {
            const uint8_t *lt = s + 4; uint32_t ll = (uint32_t)(e - lt);
            if (++nd > OW_DIFF_MAX && enforce) drop = 3;
            else if (s[0] == '+') {
                r->n_add++;
                if (!o->broken && ll <= OW_LINE_MAX && o->np < OW_PEND_MAX && o->palen + ll <= OW_PARENA_MAX) {
                    OwPend *q = &o->p[o->np++]; q->off = o->palen; q->len = (uint16_t)ll; q->owner = (uint8_t)g; q->merged = merged; q->pad = 0; memcpy(o->par + o->palen, lt, ll); o->palen += ll;
                } else o->n_pend_full++;
            } else if (enforce) {
                int mine = 0, other = 0;
                if (ll > OW_LINE_MAX || o->broken) drop = o->broken ? 1 : 2;
                else {
                    for (uint32_t k = 0; k < tb->n && !mine; k++) if (tb->e[k].len == ll && !memcmp(tar + tb->e[k].off, lt, ll)) { if (tb->e[k].owner == g && !tused[k]) { tused[k] = 1; mine = 1; } else if (tb->e[k].owner != g) other = 1; }
                    for (uint32_t k = 0; k < o->np && !mine; k++) if (o->p[k].len == ll && !memcmp(o->par + o->p[k].off, lt, ll)) { if (o->p[k].owner == g && !pused[k]) { pused[k] = 1; mine = 1; } else if (o->p[k].owner != g) other = 1; }
                    if (!mine) drop = other ? 0 : 1;
                }
            }
            if (s[0] == '-' && enforce && drop < 0) r->n_del++;
        } else if (enforce) {
            const uint8_t *q = s; while (q < e && pl_is_sp(*q)) q++;
            if ((q < e && (*q == '+' || *q == '-')) || (e - q >= 2 && (q[0] == 'p' || q[0] == 'g') && q[1] == ' ')) drop = 2;
        }
        if (drop >= 0) {
            r->n_drop[drop]++;
            if (!r->first[0]) { uint32_t k = (uint32_t)(e - s); if (k > 60) k = 60; for (uint32_t j = 0; j < k; j++) r->first[j] = (s[j] >= 32 && s[j] < 127) ? (char)s[j] : '?'; r->first[k] = 0; if (!k) r->first[0] = '?'; }
        } else { if (out) pb_add(out, text + st, jt - st); r->kept += (int)(jt - st); }
    }
}
#endif
