// status.h (stage 14) - pure (no Windows API) helpers of zar-multiplayer.dll, unit-tested offline (test\tests_s14.inc):
//   * the window-title status state machine (role host / guest: what the title tag says), derived from a snapshot of the mod's state, so a state change REPLACES the previous tag
//   * the guest's reachability probe policy (bounded host check before the join argument is supplied; solo fallback)
//   * the "game version differs" notice marker (at most one message box per distinct game exe fingerprint)
#ifndef STATUS_H
#define STATUS_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include "modcore.h"

// ---------------------------------------------------------------- title status
enum { ST_NONE = 0, ST_HOST_WAIT, ST_HOST_PLAYERS, ST_G_LOOKING, ST_G_SOLO, ST_G_JOINED, ST_G_BADKEY, ST_G_FULL, ST_G_LEFT, ST_VERSION, ST_OBSERVE, ST_G_INCOMPAT, ST_G_HOSTVER };
typedef struct {
    int role;                 // ROLE_*
    int dormant;              // the game's code did not verify: the mod is inactive
    int solo;                 // guest: the host did not answer the start-up check, the game was started without a co-op argument
    int slot_state;           // guest: 0 asking, 1 slot received, 2 refused, 3 host port not reachable (so far), 4 not a compatible host, 5 the host uses another mod version
    int slot_reason;          // guest: reason of the last refusal (1 = full, 2 = wrong key)
    int idx;                  // guest: index assigned by the host (0 = none yet)
    int ctl_connected;        // guest: control link to the host is up
    int ever_joined;          // guest: an index was assigned at some point
    int players;              // number of players in the last roster (host included)
} StIn;
static int st_state(const StIn *s) {
    if (s->role == ROLE_STEAM_OBSERVE) return ST_OBSERVE;
    if (s->role != ROLE_HOST && s->role != ROLE_GUEST) return ST_NONE;
    if (s->dormant) return ST_VERSION;
    if (s->role == ROLE_HOST) return s->players >= 2 ? ST_HOST_PLAYERS : ST_HOST_WAIT;
    if (s->solo) return ST_G_SOLO;
    if (s->slot_state == 2) return s->slot_reason == 2 ? ST_G_BADKEY : ST_G_FULL;
    if (s->slot_state == 4) return ST_G_INCOMPAT;
    if (s->slot_state == 5) return ST_G_HOSTVER;
    if (s->ever_joined && !s->ctl_connected) return ST_G_LEFT;
    if (s->idx > 0 && s->ctl_connected) return ST_G_JOINED;
    return ST_G_LOOKING;
}
typedef struct { int state; const char *label; int idx; const char *own; const char *host; int players; const char *names; } StTxt;
// The title suffix for a state (starts with a space; ASCII; short). label = "HOST" / "GUEST" / the player's own label from zar.ini. names = comma separated list (host included) for the host's roster.
static int st_title(char *o, size_t cap, const StTxt *t) {
    const char *l = t->label && t->label[0] ? t->label : "MOD"; int k = 0; const char *own_name = t->own;
    switch (t->state) {
    case ST_HOST_WAIT:    k = snprintf(o, cap, " [%s] hosting, waiting for players", l); break;
    case ST_HOST_PLAYERS: k = snprintf(o, cap, " [%s] hosting: %d players (%s)", l, t->players, t->names && t->names[0] ? t->names : "?"); break;
    case ST_G_LOOKING:    k = snprintf(o, cap, " [%s] looking for host...", l); break;
    case ST_G_SOLO:       k = snprintf(o, cap, " [%s] host not reachable - playing solo", l); break;
    case ST_G_JOINED:     { char dflt[16]; snprintf(dflt, sizeof dflt, "Guest %d", t->idx); if (t->own && !strcmp(t->own, dflt)) own_name = ""; }      // a name that only repeats "Guest n" is left out
                          if (own_name && own_name[0]) k = snprintf(o, cap, " [%s] joined as Guest %d (%s) - host %s", l, t->idx, own_name, t->host && t->host[0] ? t->host : "?");
                          else k = snprintf(o, cap, " [%s] joined as Guest %d - host %s", l, t->idx, t->host && t->host[0] ? t->host : "?"); break;
    case ST_G_BADKEY:     k = snprintf(o, cap, " [%s] host refused: wrong key", l); break;
    case ST_G_FULL:       k = snprintf(o, cap, " [%s] host is full", l); break;
    case ST_G_INCOMPAT:   k = snprintf(o, cap, " [%s] not a compatible host (older mod version?)", l); break;
    case ST_G_HOSTVER:    k = snprintf(o, cap, " [%s] host uses a different mod version", l); break;
    case ST_G_LEFT:       k = snprintf(o, cap, " [%s] left / host gone", l); break;
    case ST_VERSION:      k = snprintf(o, cap, " [%s] mod inactive: game version differs", l); break;
    case ST_OBSERVE:      k = snprintf(o, cap, " [OBSERVE]"); break;
    default:              if (cap) o[0] = 0; return 0;
    }
    if (k < 0 || (size_t)k >= cap) { if (cap) o[cap - 1] = 0; return cap ? (int)cap - 1 : 0; }
    return k;
}

// ---------------------------------------------------------------- guest reachability probe
// One probe = a TCP connect to the host's port plus the mod preamble exchange (stage 21), bounded by a deadline. Outcomes:
enum { RP_NOT_RUN = 0, RP_OK = 1, RP_REFUSED = 2, RP_TIMEOUT = 3, RP_ERROR = 4, RP_SKIPPED = 5, RP_INCOMPAT = 6, RP_HOSTVER = 7 };
#define REACH_CAP_MS 1500       // hard cap for the whole check (all attempts together)
#define REACH_RETRY_MS 150      // pause before another attempt after a quick failure (refused / error)
// Milliseconds the next attempt may take (0 = the budget is used up). Never more than the time left under the cap.
static int reach_budget(int elapsed_ms) { int r = REACH_CAP_MS - (elapsed_ms < 0 ? 0 : elapsed_ms); return r > 30 ? r : 0; }
// Pause before the next attempt after this outcome: -1 = stop (decided), otherwise ms (the caller also checks reach_budget).
static int reach_pause(int outcome) { return outcome == RP_OK || outcome == RP_SKIPPED || outcome == RP_TIMEOUT || outcome == RP_INCOMPAT || outcome == RP_HOSTVER ? -1 : REACH_RETRY_MS; }
// 1 = supply --coop-join (join the host), 0 = withhold it (the game starts as a normal solo game). Only a host that ANSWERED, or a check that cannot be made (a host NAME instead of an
// IPv4 literal: resolving a name cannot be bounded), keeps the old behaviour; with solo_fallback = 0 the argument is always supplied.
static int reach_supply(int solo_fallback, int outcome) { return !solo_fallback || outcome == RP_OK || outcome == RP_SKIPPED; }
static const char *reach_text(int o) { return o == RP_OK ? "the host answered" : o == RP_REFUSED ? "connection refused (nothing listens on the host's port)" : o == RP_INCOMPAT ? "something answers, but it is not a compatible host (older mod version?)" : o == RP_HOSTVER ? "the host uses a different mod version" : o == RP_TIMEOUT ? "no answer within the time limit" : o == RP_ERROR ? "network error" : o == RP_SKIPPED ? "not checked (host given as a name)" : "not run"; }

// ---------------------------------------------------------------- "game version differs" notice marker
// Marker file text: one line per fingerprint already announced ("fp=<hex>\n"), newest last, at most VN_MAX lines.
#define VN_MAX 16
static void vn_fingerprint(uint64_t fnv, uint64_t size, char *o, size_t cap) { snprintf(o, cap, "%016llx-%llx", (unsigned long long)fnv, (unsigned long long)size); }
static int vn_seen(const char *marker, const char *fp) {
    if (!marker || !fp || !fp[0]) return 0;
    size_t fl = strlen(fp);
    for (const char *p = marker; *p;) {
        const char *e = strchr(p, '\n'); size_t ll = e ? (size_t)(e - p) : strlen(p);
        if (ll && p[ll - 1] == '\r') ll--;
        if (ll == 3 + fl && !strncmp(p, "fp=", 3) && !strncmp(p + 3, fp, fl)) return 1;
        p = e ? e + 1 : p + strlen(p);
    }
    return 0;
}
// New marker text = old text (trimmed to the last VN_MAX - 1 fingerprint lines) + this one. Returns the length; out is always NUL-terminated, "" if it does not fit.
static size_t vn_add(const char *marker, const char *fp, char *out, size_t cap) {
    if (!cap) return 0; out[0] = 0;
    int n = 0; const char *p = marker ? marker : ""; const char *start[64];
    for (const char *q = p; *q && n < 64;) { const char *e = strchr(q, '\n'); if (!strncmp(q, "fp=", 3)) start[n++] = q; q = e ? e + 1 : q + strlen(q); }
    int from = n > VN_MAX - 1 ? n - (VN_MAX - 1) : 0; size_t k = 0;
    for (int i = from; i < n; i++) {
        const char *e = strchr(start[i], '\n'); size_t ll = e ? (size_t)(e - start[i]) : strlen(start[i]);
        if (ll && start[i][ll - 1] == '\r') ll--;
        if (k + ll + 2 >= cap) { out[0] = 0; return 0; }
        memcpy(out + k, start[i], ll); k += ll; out[k++] = '\n';
    }
    int w = snprintf(out + k, cap - k, "fp=%s\n", fp);
    if (w < 0 || (size_t)w >= cap - k) { out[0] = 0; return 0; }
    return k + (size_t)w;
}
#endif
