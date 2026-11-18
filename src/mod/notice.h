// notice.h (stage 16) - pure (no Windows API) logic of the in-game messages: the notice queue that is drained on the game's main thread, the roster text that replaces the name
// in the game's standing status lines, name sanitising (the session key never survives into a name), the log scrubber, and the argument-array patch of the game's tr_format.
// Unit-tested offline (test\tests_s16.inc). The game-side glue (hooks, the call of the game's coop_say) is in msghook.h.
//
// PRESENTATION ONLY: nothing here reads or writes anything the simulation, the hashes or the wire protocol use. Inputs are the roster snapshots the mod already has.
//
// Rules (see README.txt "In-game messages"):
//   * A plain host + 1 guest session is never touched: no notice and no status-line change (the game announces its one partner itself). Notices exist for sessions with MORE than one
//     guest (3+ players), plus the failure states of a guest (host not reachable / wrong password / host full / host gone after a 3+ session).
//   * One notice at a time (the game's flash is a single slot). A notice waits NTC_SETTLE_MS (a joining player's name arrives a moment after the slot is taken), is shown for at least
//     NTC_MIN_SHOW_MS before the next one, bursts of joins / leaves are merged, and a notice never replaces a flash of the game itself that is still on screen.
#ifndef NOTICE_H
#define NOTICE_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include "modcore.h"
#include "session.h"
#include "status.h"

#define NQ_CAP 8                 // queued notices (merged bursts count as one)
#define NTC_TXT 112              // longest notice text incl. the terminator (the game's flash holds 256 bytes and wraps to 3 lines)
#define NTC_NAME 20              // longest player name shown (display only; the wire / roster keep their own limit)
#define NTC_SETTLE_MS 1200       // a join notice waits this long so that the player's own name can arrive
#define NTC_SELF_SETTLE_MS 2500  // the joining guest's own notice waits this long: the game's own "CO-OP: <host> joined" (sent right after the link is up) is then shown first and is not what replaces ours
#define NTC_MIN_SHOW_MS 4000     // a notice stays at least this long before the next one replaces it
#define NTC_STOMP_AGE_MS 2000    // a game flash may be replaced only once it has been on screen this long ...
#define NTC_STOMP_WAIT_MS 6000   // ... and only if the oldest queued notice has waited at least this long
#define NTC_EXPIRE_MS 300000     // a notice that could not be shown within this time (e.g. the player never left a screen that cannot show it) is dropped
#define SL_MAX 44                // longest roster text in the status lines (characters)

enum { NK_JOIN = 1, NK_LEAVE, NK_SELF, NK_FAIL };
enum { NF_SOLO = 1, NF_BADKEY, NF_FULL, NF_GONE };
#define NI_MAX 8
typedef struct {
    int kind, fail, n, self_idx; int idx[NI_MAX]; char nm[NI_MAX][NTC_NAME + 1]; int64_t t_enq, ready;
} NqItem;
typedef struct {
    int enabled, role, my_idx; char key[KEY_MAX + 1];
    int have_prev, p_present[NG_MAX + 1], p_count; char p_name[NG_MAX + 1][NTC_NAME + 1];
    int big_seen, last_state;
    NqItem q[NQ_CAP]; int qn;
    int64_t last_shown; int has_shown;
    char sl[SL_MAX + 1]; unsigned sl_ver;
    uint64_t n_shown, n_merged, n_dropped, n_expired, n_stomp_wait, n_rejected_names;
} Ntc;

// ------------------------------------------------------------------ names
static int ntc_stristr(const char *h, const char *n) {
    size_t hl = strlen(h), nl = strlen(n); if (!nl || nl > hl) return 0;
    for (size_t i = 0; i + nl <= hl; i++) { size_t j = 0; while (j < nl && tolower((unsigned char)h[i + j]) == tolower((unsigned char)n[j])) j++; if (j == nl) return 1; }
    return 0;
}
// A player name for display: printable ASCII only (a run of other bytes becomes one '?'), no braces, single spaces, trimmed, at most NTC_NAME characters; empty -> the default name.
// A name that IS the session key (any length, any case) or CONTAINS it (key of 4+ characters) is replaced by the default name: the key must never reach the screen or a log. Returns 1 if masked.
static int ntc_name(char *o, const char *raw, int idx, const char *key) {
    char t[3 * NAME_MAX + 4]; size_t k = 0; int sp = 1, q = 0;
    for (const unsigned char *p = (const unsigned char *)(raw ? raw : ""); *p && k < sizeof t - 2; p++) {
        unsigned char c = *p;
        if (c >= 0x80) { if (!q) { t[k++] = '?'; q = 1; } sp = 0; continue; }
        q = 0;
        if (c == ' ' || c == '\t') { if (!sp) { t[k++] = ' '; sp = 1; } continue; }
        if (c < 0x20 || c == 0x7F) continue;
        if (c == '{' || c == '}') c = '?';
        t[k++] = (char)c; sp = 0;
    }
    while (k && t[k - 1] == ' ') k--;
    t[k] = 0;
    int masked = 0;
    if (key && key[0] && k && (!_stricmp(t, key) || (strlen(key) >= 4 && ntc_stristr(t, key)))) masked = 1;
    if (masked || !k) { if (idx == 0) strcpy(o, "Host"); else snprintf(o, NTC_NAME + 1, "Guest %d", idx); return masked; }
    if (k > NTC_NAME) { k = NTC_NAME; while (k && t[k - 1] == ' ') k--; }
    memcpy(o, t, k); o[k] = 0; return 0;
}
// Log scrubber: every occurrence of the session key (4+ characters) in a log line, as text or as hex bytes "6b 65 79" (the mod's own dumps), becomes "***". Returns the new length.
static size_t ntc_scrub(char *b, size_t n, size_t cap, const char *key) {
    size_t kl = key ? strlen(key) : 0; if (kl < 4 || n == 0) return n; (void)cap;
    size_t o = 0; char hx[KEY_MAX * 3 + 1]; size_t hl = 0; for (size_t i = 0; i < kl; i++) hl += (size_t)snprintf(hx + hl, sizeof hx - hl, "%02x%s", (unsigned char)key[i], i + 1 < kl ? " " : "");
    for (size_t i = 0; i < n;) {
        if (i + kl <= n && !memcmp(b + i, key, kl)) { b[o++] = '*'; b[o++] = '*'; b[o++] = '*'; i += kl; continue; }
        if (i + hl <= n && !_strnicmp(b + i, hx, hl)) { b[o++] = '*'; b[o++] = '*'; b[o++] = '*'; i += hl; continue; }
        b[o++] = b[i++];
    }
    b[o] = 0; return o;
}

// ------------------------------------------------------------------ the roster text of the status lines
static void ntc_sl_build(Ntc *E, int self) {
    char s[SL_MAX + 1]; s[0] = 0;
    if (E->p_count >= 3) {
        int others[NG_MAX + 1], k = 0; for (int i = 0; i <= NG_MAX; i++) if (E->p_present[i] && i != self) others[k++] = i;
        int n = snprintf(s, sizeof s, "%d players:", E->p_count), added = 0;
        for (int j = 0; j < k; j++) {
            const char *nm = E->p_name[others[j]]; int rem_after = k - (added + 1);
            int need = (added ? 2 : 1) + (int)strlen(nm), suf = rem_after > 0 ? 4 : 0;
            if (n + need + suf > SL_MAX) break;
            n += snprintf(s + n, sizeof s - n, "%s%s", added ? ", " : " ", nm); added++;
        }
        if (added < k) snprintf(s + n, sizeof s - n, " +%d", k - added);
    }
    if (strcmp(s, E->sl)) { strcpy(E->sl, s); E->sl_ver++; }
}
// copy the current roster text; returns its length (0 = leave the game's own text alone)
static size_t ntc_sl_get(const Ntc *E, char *o, size_t cap) { size_t n = strlen(E->sl); if (!cap) return 0; if (n >= cap) n = cap - 1; memcpy(o, E->sl, n); o[n] = 0; return n; }

// ------------------------------------------------------------------ queue
static void ntc_init(Ntc *E, int role, const char *key) {
    memset(E, 0, sizeof *E); E->role = role; E->enabled = 1; if (key) { strncpy(E->key, key, KEY_MAX); E->key[KEY_MAX] = 0; }
}
static void ntc_remove(Ntc *E, int i) { memmove(E->q + i, E->q + i + 1, (size_t)(E->qn - i - 1) * sizeof E->q[0]); E->qn--; }
static NqItem *ntc_push(Ntc *E, int kind, int64_t now, int64_t settle) {       // drops the oldest join / leave notice when full (failure notices are kept)
    if (E->qn == NQ_CAP) {
        int v = -1; for (int i = 0; i < E->qn; i++) if (E->q[i].kind != NK_FAIL) { v = i; break; }
        if (v < 0) v = 0;
        ntc_remove(E, v); E->n_dropped++;
    }
    NqItem *it = &E->q[E->qn++]; memset(it, 0, sizeof *it); it->kind = kind; it->t_enq = now; it->ready = now + settle; return it;
}
static int ntc_item_find(const NqItem *it, int idx) { for (int i = 0; i < it->n; i++) if (it->idx[i] == idx) return i; return -1; }
static void ntc_item_del(NqItem *it, int j) { for (int i = j; i + 1 < it->n; i++) { it->idx[i] = it->idx[i + 1]; memcpy(it->nm[i], it->nm[i + 1], sizeof it->nm[i]); } it->n--; }
// a join / leave of player idx. A pending opposite notice for the same player is cancelled (joined and left again before anything was shown); otherwise it is merged into the last queued notice of the same kind.
static void ntc_event(Ntc *E, int kind, int idx, const char *nm, int64_t now) {
    int opp = kind == NK_JOIN ? NK_LEAVE : NK_JOIN;
    for (int i = 0; i < E->qn; i++) if (E->q[i].kind == opp) { int j = ntc_item_find(&E->q[i], idx); if (j >= 0) { ntc_item_del(&E->q[i], j); if (E->q[i].n == 0) ntc_remove(E, i); E->n_merged++; return; } }
    NqItem *t = E->qn ? &E->q[E->qn - 1] : NULL;
    if (t && t->kind == kind && t->n < NI_MAX) { int j = ntc_item_find(t, idx); if (j < 0) { j = t->n++; t->idx[j] = idx; } strncpy(t->nm[j], nm, NTC_NAME); t->nm[j][NTC_NAME] = 0; if (kind == NK_JOIN && now + NTC_SETTLE_MS > t->ready) t->ready = now + NTC_SETTLE_MS; E->n_merged++; return; }
    NqItem *it = ntc_push(E, kind, now, kind == NK_JOIN ? NTC_SETTLE_MS : 0);
    it->n = 1; it->idx[0] = idx; strncpy(it->nm[0], nm, NTC_NAME); it->nm[0][NTC_NAME] = 0;
}
// The roster changed (host: from the session table; guest: from the host's control frame). self = this machine's roster index (0 for the host).
static void ntc_roster(Ntc *E, int self, const Roster *r, int64_t now) {
    int cur[NG_MAX + 1], cc = 0; char nm[NG_MAX + 1][NTC_NAME + 1];
    for (int i = 0; i <= NG_MAX; i++) { cur[i] = r->present[i] != 0; if (cur[i]) { cc++; if (ntc_name(nm[i], r->name[i], i, E->key)) E->n_rejected_names++; } else nm[i][0] = 0; }
    E->my_idx = self;
    int first = !E->have_prev || (self > 0 && !E->p_present[self]);        // initial snapshot: do not announce every player one by one
    if (E->enabled) {
        if (self > 0 && cur[self] && first) { if (cc >= 3) { NqItem *it = ntc_push(E, NK_SELF, now, NTC_SELF_SETTLE_MS); it->self_idx = self; it->n = 1; it->idx[0] = 0; strncpy(it->nm[0], nm[0], NTC_NAME); it->nm[0][NTC_NAME] = 0; } }
        else if (!first) {
            for (int i = 1; i <= NG_MAX; i++) {
                if (i == self) continue;
                if (cur[i] && !E->p_present[i] && cc >= 3) ntc_event(E, NK_JOIN, i, nm[i], now);
                else if (!cur[i] && E->p_present[i] && E->p_count >= 3) ntc_event(E, NK_LEAVE, i, E->p_name[i], now);
            }
        }
    }
    for (int i = 0; i <= NG_MAX; i++) { E->p_present[i] = cur[i]; memcpy(E->p_name[i], nm[i], sizeof E->p_name[i]); }
    E->p_count = cc; E->have_prev = 1; if (cc >= 3) E->big_seen = 1;
    ntc_sl_build(E, self);
}
// the guest's / host's status state (status.h ST_*), derived from the same snapshot as the window title; a notice per state ENTRY (not per poll)
static void ntc_state(Ntc *E, int st, int64_t now) {
    if (!E->enabled || st == E->last_state) return;          // (while disabled nothing is remembered: the state is "entered" for the first time once the messages are installed)
    E->last_state = st;
    int f = 0;
    if (st == ST_G_SOLO) f = NF_SOLO; else if (st == ST_G_BADKEY) f = NF_BADKEY; else if (st == ST_G_FULL) f = NF_FULL;
    else if (st == ST_G_LEFT) { if (E->big_seen) f = NF_GONE; E->have_prev = 0; E->big_seen = 0; E->p_count = 0; memset(E->p_present, 0, sizeof E->p_present); ntc_sl_build(E, E->my_idx); }
    if (!f) return;
    for (int i = 0; i < E->qn; i++) if (E->q[i].kind == NK_FAIL && E->q[i].fail == f) return;      // the same notice is already waiting
    NqItem *it = ntc_push(E, NK_FAIL, now, 0); it->fail = f;
}
static int ntc_plural(char *o, size_t cap, int n) { return snprintf(o, cap, "%d player%s", n, n == 1 ? "" : "s"); }
static void ntc_compose(const Ntc *E, const NqItem *it, char *o, size_t cap) {
    char pl[24]; ntc_plural(pl, sizeof pl, E->p_count);
    char names[3 * (NTC_NAME + 2) + 8]; names[0] = 0;
    if (it->kind == NK_JOIN || it->kind == NK_LEAVE) {
        int live = 0; char nm[NI_MAX][NTC_NAME + 1];
        for (int j = 0; j < it->n; j++) { int i = it->idx[j]; if (it->kind == NK_JOIN && i >= 0 && i <= NG_MAX && E->p_present[i]) strcpy(nm[j], E->p_name[i]); else strcpy(nm[j], it->nm[j]); live++; }
        const char *verb = it->kind == NK_JOIN ? "joined" : "left";
        if (live == 1) snprintf(o, cap, "CO-OP: %s %s - %s", nm[0], verb, pl);
        else if (live == 2) snprintf(o, cap, "CO-OP: %s, %s %s - %s", nm[0], nm[1], verb, pl);
        else snprintf(o, cap, "CO-OP: %d players %s - %s", live, verb, pl);
    } else if (it->kind == NK_SELF) {
        snprintf(o, cap, "CO-OP: joined as Guest %d - host %s, %s", it->self_idx, E->p_name[0][0] ? E->p_name[0] : "Host", pl);
    } else {
        switch (it->fail) {
        case NF_SOLO:   snprintf(o, cap, "CO-OP: host not reachable - playing solo"); break;
        case NF_BADKEY: snprintf(o, cap, "CO-OP: host refused - wrong password"); break;
        case NF_FULL:   snprintf(o, cap, "CO-OP: host is full - will keep trying"); break;
        default:        snprintf(o, cap, "CO-OP: lost the host - the session has ended"); break;
        }
    }
    (void)names; if (cap) o[cap - 1] = 0;
}
// Called every frame on the game's main thread. game_age_ms: how long a flash of the game itself has been on screen (-1 = none on screen; ignored on the menu screens, where a notice becomes the
// persistent menu status line instead of a flash). Returns 1 and the text when a notice is to be shown NOW.
static int ntc_pump(Ntc *E, int64_t now, int64_t game_age_ms, int menu, char *out, size_t cap) {
    for (int i = 0; i < E->qn;) { if (now - E->q[i].t_enq > NTC_EXPIRE_MS) { ntc_remove(E, i); E->n_expired++; } else i++; }
    if (!E->qn) return 0;
    NqItem *h = &E->q[0];
    if (now < h->ready) return 0;
    if (E->has_shown && now - E->last_shown < NTC_MIN_SHOW_MS) return 0;
    if (!menu && game_age_ms >= 0 && !(game_age_ms >= NTC_STOMP_AGE_MS && now - h->t_enq >= NTC_STOMP_WAIT_MS)) { E->n_stomp_wait++; return 0; }
    ntc_compose(E, h, out, cap); ntc_remove(E, 0); E->last_shown = now; E->has_shown = 1; E->n_shown++; return 1;
}

// ------------------------------------------------------------------ the game's tr_format argument array (Odin: slice of named arguments, 32 bytes each: {key string, value string})
typedef struct { uint64_t kptr; int64_t klen; uint64_t vptr; int64_t vlen; } TrArg;
typedef struct { TrArg *ptr; int64_t len; } TrArgs;
// the pair named "name" among the first four arguments, or NULL (anything unexpected -> NULL: the game's own text stays)
static TrArg *tr_find_name(const TrArgs *a) {
    if (!a || !a->ptr || a->len < 1 || a->len > 4 || ((uintptr_t)a->ptr & 7)) return NULL;
    for (int64_t i = 0; i < a->len; i++) { TrArg *p = &a->ptr[i]; if (p->klen == 4 && p->kptr && !memcmp((const void *)(uintptr_t)p->kptr, "name", 4)) return p; }
    return NULL;
}
#endif
