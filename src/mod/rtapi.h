// rtapi.h (stage 18) - pure (no Windows API, no game memory) logic of the run-time co-op API, unit-tested offline (test\tests_s18.inc):
//   * the API state machine (every legal / illegal transition, cancellation, failure persistence)
//   * the decisions with time limits (join handshake wait, join completion wait, session monitor)
//   * the address / key / port checks, the screen policy
//   * the zar.ini merge (replace or append "key = value" lines, keep every other byte) used for the atomic settings write
//   * the parser of the debug-only test-control commands (ZAR_TEST_CONTROL=1)
#ifndef RTAPI_H
#define RTAPI_H
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include "zarapi.h"
#ifndef KEY_MAX
#define KEY_MAX 64
#endif

// ------------------------------------------------------------------ state machine
// Internal states. The public ZarState is derived (ap_public): HOSTING splits into waiting / with guests by the player count.
enum { AS_IDLE = 0, AS_FAILED, AS_HOST_STARTING, AS_HOSTING, AS_CONNECTING, AS_JOINED, AS_LEAVING };
typedef struct ApiSm {
    int st;             // AS_*
    int fail;           // ZarFail of the last failure (kept in AS_FAILED and shown until the next start)
    int pend_fail;      // while AS_LEAVING: the failure to show once the teardown is done (ZF_NONE = plain leave -> AS_IDLE)
    int players;        // players in the session (host included), meaningful while hosting / joined
    int my_index;       // joined: the guest index
    uint32_t seq;       // changes whenever anything visible changes
} ApiSm;
static void ap_init(ApiSm *s) { memset(s, 0, sizeof *s); s->st = AS_IDLE; s->my_index = -1; }
static int ap_idle(const ApiSm *s) { return s->st == AS_IDLE || s->st == AS_FAILED; }
static int ap_public(const ApiSm *s) {
    switch (s->st) {
    case AS_IDLE: return ZS_IDLE; case AS_FAILED: return ZS_FAILED; case AS_HOST_STARTING: return ZS_STARTING_HOST;
    case AS_HOSTING: return s->players >= 2 ? ZS_HOSTING : ZS_HOSTING_WAIT;
    case AS_CONNECTING: return ZS_CONNECTING; case AS_JOINED: return ZS_JOINED; default: return ZS_LEAVING;
    }
}
static const char *ap_state_name(int zs) {
    static const char *n[] = { "idle", "failed", "starting-host", "hosting-waiting", "hosting", "connecting", "joined", "leaving" };
    return zs >= 0 && zs < (int)(sizeof n / sizeof *n) ? n[zs] : "?";
}
static const char *ap_fail_name(int f) {
    static const char *n[] = { "none", "unreachable", "wrong-key", "full", "version-differs", "host-gone", "cancelled", "busy", "bad-address", "bad-key", "bad-port", "wrong-screen",
                               "game-busy", "listen-failed", "rejected", "timeout", "wrong-state", "not-menu", "internal", "ended-in-game", "not-compatible", "host-version", "steam-unavailable", "steam-lobby", "steam-join" };
    return f >= 0 && f < (int)(sizeof n / sizeof *n) ? n[f] : "?";
}
static const char *ap_fail_text(int f) {
    switch (f) {
    case ZF_NONE: return "";
    case ZF_UNREACHABLE: return "Nothing answers at that address. Check the address, that the host is running, and that the host's PC accepts connections (firewall / router).";
    case ZF_WRONG_KEY: return "The host refused the key. Check the key with the host.";
    case ZF_FULL: return "The host has no free place.";
    case ZF_VERSION: return "The game version differs from the one this mod was built for: the mod is inactive.";
    case ZF_HOST_GONE: return "The host left or the connection was lost.";
    case ZF_CANCELLED: return "Cancelled.";
    case ZF_BUSY: return "The host is busy admitting another player. Try again in a few seconds.";
    case ZF_BAD_ADDRESS: return "The address is not usable.";
    case ZF_BAD_KEY: return "The key is not usable (1 to 64 visible characters, no space, no quotation mark).";
    case ZF_BAD_PORT: return "The port must be between 1 and 65535.";
    case ZF_SCREEN: return "Hosting or joining is only possible from the start menu / globe screen, not during a battle or planning.";
    case ZF_GAME_BUSY: return "The game is already in a co-op session of its own. Leave it in the game first.";
    case ZF_LISTEN: return "Could not listen on that port (is it in use by another program or another game window?).";
    case ZF_REJECTED: return "The host's game closed the connection at once (most likely a different game version).";
    case ZF_TIMEOUT: return "The host did not complete the connection in time.";
    case ZF_WRONG_STATE: return "Not possible in the current state.";
    case ZF_NOT_MENU: return "The multiplayer menu is not active (role = menu is not set in zar.ini).";
    case ZF_INTERNAL: return "The mod could not set itself up (see its log).";
    case ZF_INCOMPATIBLE: return "Not a compatible host (older mod version?): whatever answers on that port does not speak this mod's protocol. The host and every guest need the same mod version (21).";
    case ZF_HOST_VERSION: return "The host uses a different mod version. The host and every guest need the same mod version (21).";
    case ZF_STEAM_UNAVAILABLE: return "The Steam mode is not available.";
    case ZF_STEAM_LOBBY: return "Steam could not create the multiplayer lobby.";
    case ZF_STEAM_JOIN: return "Joining through Steam did not work.";
    case ZF_ENDED_IN_GAME: return "The multiplayer session ended: the game itself ends it when its own partner (the first guest) leaves, or when it is ended from the game's own menu. Host again to continue.";
    default: return "";
    }
}
// requests. 0 = accepted, else the ZarFail refusal. The state machine itself never looks at the game: screen / game-phase checks are made by the caller first.
static int ap_req_host(ApiSm *s) { if (!ap_idle(s)) return ZF_WRONG_STATE; s->st = AS_HOST_STARTING; s->fail = ZF_NONE; s->pend_fail = ZF_NONE; s->players = 0; s->my_index = -1; s->seq++; return 0; }
static int ap_req_join(ApiSm *s) { if (!ap_idle(s)) return ZF_WRONG_STATE; s->st = AS_CONNECTING; s->fail = ZF_NONE; s->pend_fail = ZF_NONE; s->players = 0; s->my_index = -1; s->seq++; return 0; }
// leave: hosting / starting / joined -> LEAVING (plain). connecting -> LEAVING, ends as FAILED(cancelled).
static int ap_req_leave(ApiSm *s) {
    if (s->st == AS_HOST_STARTING || s->st == AS_HOSTING || s->st == AS_JOINED) { s->st = AS_LEAVING; s->pend_fail = ZF_NONE; s->seq++; return 0; }
    if (s->st == AS_CONNECTING) { s->st = AS_LEAVING; s->pend_fail = ZF_CANCELLED; s->seq++; return 0; }
    return ZF_WRONG_STATE;
}
static int ap_req_cancel(ApiSm *s) { if (s->st != AS_CONNECTING) return ZF_WRONG_STATE; return ap_req_leave(s); }
// events from the engine
static int ap_ev_host_ready(ApiSm *s) { if (s->st != AS_HOST_STARTING) return 0; s->st = AS_HOSTING; s->players = 1; s->my_index = 0; s->seq++; return 1; }
static int ap_ev_joined(ApiSm *s, int idx) { if (s->st != AS_CONNECTING || idx < 1) return 0; s->st = AS_JOINED; s->my_index = idx; s->seq++; return 1; }
static void ap_ev_players(ApiSm *s, int n) { if ((s->st == AS_HOSTING || s->st == AS_JOINED) && s->players != n) { s->players = n; s->seq++; } }
// a failure or a loss: setup failures (starting / connecting) and later losses (hosting / joined) all end in LEAVING (the engine tears down) and then FAILED(reason).
// Returns 1 if a teardown is now needed. A failure while already LEAVING only keeps the first reason.
static int ap_ev_fail(ApiSm *s, int reason) {
    if (s->st == AS_HOST_STARTING || s->st == AS_CONNECTING || s->st == AS_HOSTING || s->st == AS_JOINED) { s->st = AS_LEAVING; s->pend_fail = reason; s->seq++; return 1; }
    if (s->st == AS_LEAVING && s->pend_fail == ZF_NONE && reason != ZF_NONE && reason != ZF_ENDED_IN_GAME) { s->pend_fail = reason; s->seq++; }
    return 0;
}
static void ap_set_failed(ApiSm *s, int reason) { if (ap_idle(s)) { s->st = AS_FAILED; s->fail = reason; s->seq++; } }      // stage 24: a failure that happens while idle (a Steam invite for a mod of another version)
static void ap_ev_left(ApiSm *s) {       // teardown finished
    if (s->st != AS_LEAVING) return;
    s->players = 0; s->my_index = -1; s->seq++;
    if (s->pend_fail != ZF_NONE) { s->st = AS_FAILED; s->fail = s->pend_fail; } else s->st = AS_IDLE;
    s->pend_fail = ZF_NONE;
}
// ------------------------------------------------------------------ decisions with time limits
#define JOIN_HS_MS 9000           // the whole probe + control handshake + slot answer (host not answering, host busy)
#define JOIN_UNREACH_MS 2500      // a control port that stays unreachable this long = unreachable (one or two attempts)
#define JOIN_GAME_MS 10000        // after the game's own join: the host's assignment + roster must arrive within this
#define JOIN_REJECT_MIN_MS 300    // the game's phase back to 0 earlier than this after its join call is not a verdict (the call itself may still be settling)
#define MT_WAIT_MS 6000           // how long the controller waits for the game's main thread to run a queued action
#define HOST_GONE_CTL_MS 3500     // a joined guest's control link down this long = host gone
enum { JD_WAIT = 0, JD_GO, JD_FAIL };
typedef struct { int d; int fail; } JDec;
// slot_state: 0 asking, 1 slot received, 2 refused for good, 3 control port not reachable (so far), 4 whatever answers is not a compatible host (stage 21), 5 the host uses another mod version (stage 21). slot_reason: 1 full, 2 wrong key. busy_seen: the host said "still admitting another guest".
static JDec join_hs_decide(int elapsed_ms, int slot_state, int slot_reason, int busy_seen, int cancelled) {
    JDec r = { JD_WAIT, ZF_NONE };
    if (cancelled) { r.d = JD_FAIL; r.fail = ZF_CANCELLED; return r; }
    if (slot_state == 1) { r.d = JD_GO; return r; }
    if (slot_state == 2) { r.d = JD_FAIL; r.fail = slot_reason == 2 ? ZF_WRONG_KEY : ZF_FULL; return r; }
    if (slot_state == 4) { r.d = JD_FAIL; r.fail = ZF_INCOMPATIBLE; return r; }
    if (slot_state == 5) { r.d = JD_FAIL; r.fail = ZF_HOST_VERSION; return r; }
    if (elapsed_ms >= JOIN_HS_MS) { r.d = JD_FAIL; r.fail = busy_seen ? ZF_BUSY : ZF_UNREACHABLE; return r; }
    if (slot_state == 3 && elapsed_ms >= JOIN_UNREACH_MS) { r.d = JD_FAIL; r.fail = ZF_UNREACHABLE; return r; }
    return r;
}
// after the game's join call: JD_GO = joined (the game's link is up, assignment + roster there), JD_FAIL: rejected (the game dropped the link) / timeout / cancelled.
static JDec join_done_decide(int elapsed_ms, int assigned, int have_roster, int game_phase, int cancelled) {
    JDec r = { JD_WAIT, ZF_NONE };
    if (cancelled) { r.d = JD_FAIL; r.fail = ZF_CANCELLED; return r; }
    if (assigned && have_roster && game_phase == 2) { r.d = JD_GO; return r; }      // phase 2 = the game's own link is up (guest 1's control handshake can finish before the game has even dialled)
    if (game_phase == 0 && elapsed_ms >= JOIN_REJECT_MIN_MS) { r.d = JD_FAIL; r.fail = ZF_REJECTED; return r; }
    if (elapsed_ms >= JOIN_GAME_MS) { r.d = JD_FAIL; r.fail = ZF_TIMEOUT; return r; }
    return r;
}
// the controller's periodic look at a running session. role_host: 1 = hosting, 0 = joined. game_phase: the game's phase byte (-1 unknown). since_ms: time since the session reached hosting / joined
// (a phase of 0 right after the start is not a verdict). ctl_down_ms: how long the guest's control link has been down (0 = up). Returns 0 = nothing, else the ZarFail to end the session with.
static int monitor_decide(int role_host, int game_phase, int since_ms, int ever_joined, int ctl_down_ms) {
    if (since_ms < 1500) return ZF_NONE;
    if (game_phase == 0) return role_host ? ZF_ENDED_IN_GAME : ZF_HOST_GONE;
    if (!role_host && ever_joined && ctl_down_ms >= HOST_GONE_CTL_MS) return ZF_HOST_GONE;
    return ZF_NONE;
}
// ------------------------------------------------------------------ checks
#define API_DEFAULT_PORT 27015
#define API_MAX_PORT 65535        // one port per session (mod 19.0)
static int api_port_ok(int p) { return p >= 1 && p <= API_MAX_PORT; }
static int api_key_ok(const char *k) {
    if (!k) return 0; size_t n = strlen(k); if (n < 1 || n > KEY_MAX) return 0;
    for (size_t i = 0; i < n; i++) { unsigned char c = (unsigned char)k[i]; if (c < 0x21 || c > 0x7e || c == '"') return 0; }
    return 1;
}
// "host", "host:port", "a.b.c.d:port" -> host text (IPv4 literal or a DNS name: letters, digits, '.', '-', '_') and port (default API_DEFAULT_PORT). 0 = unusable (why filled).
static int api_addr_parse(const char *in, char *host, size_t hn, int *port, char *why, size_t wn) {
    if (why && wn) why[0] = 0; if (hn) host[0] = 0; *port = API_DEFAULT_PORT;
    if (!in) { if (why) snprintf(why, wn, "no address"); return 0; }
    while (*in == ' ' || *in == '\t') in++;
    size_t n = strlen(in); while (n && (in[n - 1] == ' ' || in[n - 1] == '\t' || in[n - 1] == '\r' || in[n - 1] == '\n')) n--;
    if (n == 0) { if (why) snprintf(why, wn, "the address is empty"); return 0; }
    if (n > 120) { if (why) snprintf(why, wn, "the address is too long"); return 0; }
    char t[128]; memcpy(t, in, n); t[n] = 0;
    for (size_t i = 0; i < n; i++) { unsigned char c = (unsigned char)t[i]; if (c <= 0x20 || c > 0x7e) { if (why) snprintf(why, wn, "the address contains a space or an unusable character"); return 0; } }
    if (t[0] == '[') { if (why) snprintf(why, wn, "IPv6 addresses are not supported: use the host's IPv4 address"); return 0; }
    char *c = strchr(t, ':');
    if (c) {
        if (strchr(c + 1, ':')) { if (why) snprintf(why, wn, "IPv6 addresses are not supported: use the host's IPv4 address"); return 0; }
        *c = 0; const char *ps = c + 1;
        if (!*ps) { if (why) snprintf(why, wn, "the port after ':' is missing"); return 0; }
        long v = 0; for (const char *q = ps; *q; q++) { if (!isdigit((unsigned char)*q)) { if (why) snprintf(why, wn, "the port is not a number"); return 0; } v = v * 10 + (*q - '0'); if (v > 99999) break; }
        if (!api_port_ok((int)v)) { if (why) snprintf(why, wn, "the port must be between 1 and %d", API_MAX_PORT); return 0; }
        *port = (int)v;
    }
    size_t hl = strlen(t);
    if (hl == 0 || hl >= hn) { if (why) snprintf(why, wn, "the host part is empty or too long"); return 0; }
    for (size_t i = 0; i < hl; i++) { unsigned char ch = (unsigned char)t[i]; if (!(isalnum(ch) || ch == '.' || ch == '-' || ch == '_')) { if (why) snprintf(why, wn, "the host name contains an unusable character"); return 0; } }
    if (t[0] == '.' || t[hl - 1] == '.' || strstr(t, "..")) { if (why) snprintf(why, wn, "the host name is malformed"); return 0; }
    // all digits and dots = it must be a valid dotted quad
    int numeric = 1; for (size_t i = 0; i < hl; i++) if (!(isdigit((unsigned char)t[i]) || t[i] == '.')) numeric = 0;
    if (numeric) {
        unsigned v[4]; int k = 0; const char *p = t;
        while (k < 4) { if (!isdigit((unsigned char)*p)) { k = 9; break; } unsigned x = 0; int d = 0; while (isdigit((unsigned char)*p)) { x = x * 10 + (unsigned)(*p - '0'); if (++d > 3 || x > 255) { k = 9; break; } p++; } if (k == 9) break; v[k++] = x; if (k < 4) { if (*p != '.') { k = 9; break; } p++; } }
        if (k != 4 || *p) { if (why) snprintf(why, wn, "not a valid IPv4 address"); return 0; }
        if (v[0] == 0) { if (why) snprintf(why, wn, "0.x.x.x is not a host address"); return 0; }
    }
    strcpy(host, t); return 1;
}
// host / join only on menu-type screens (0 and 4 = the welcome screen, the start menu and the globe, all of which report mode 4), never during battle / planning (2) or the unknown modes 1 / 3
static int api_screen_ok(int64_t mode) { return mode == 0 || mode == 4; }
// ------------------------------------------------------------------ zar.ini merge
// new ini text = old text with each "key = value" line replaced in place (the first assignment line of that key, case-insensitive, keeping its indentation and line ending), or appended
// at the end when the key has no assignment line. Every other byte is kept. Values must not contain CR / LF (caller checks). Returns the new length (NUL-terminated), 0 = out of space / bad input.
static size_t ini_merge(const char *old, size_t oldn, const char *const *keys, const char *const *vals, int nk, char *out, size_t cap) {
    if (!out || cap < 2) return 0;
    for (int k = 0; k < nk; k++) { if (!keys[k] || !vals[k]) return 0; for (const char *p = vals[k]; *p; p++) if (*p == '\r' || *p == '\n' || *p == 0) return 0; if (strpbrk(keys[k], "=\r\n \t")) return 0; }
    int eol_crlf = 0; for (size_t i = 0; i + 1 < oldn; i++) if (old[i] == '\r' && old[i + 1] == '\n') { eol_crlf = 1; break; }
    int done[16]; memset(done, 0, sizeof done); if (nk > 16) return 0;
    size_t o = 0;
#define PUT(p, n) do { size_t n_ = (n); if (o + n_ + 1 > cap) return 0; memcpy(out + o, (p), n_); o += n_; } while (0)
    size_t i = 0;
    while (i < oldn) {
        size_t e = i; while (e < oldn && old[e] != '\n') e++;
        size_t le = e;                                            // line content end (before '\n')
        int has_nl = e < oldn; size_t body = le; int has_cr = 0; if (body > i && old[body - 1] == '\r') { body--; has_cr = 1; }
        size_t s = i; while (s < body && (old[s] == ' ' || old[s] == '\t')) s++;
        int replaced = 0;
        if (s < body && old[s] != ';' && old[s] != '#' && old[s] != '[') {
            const char *eq = memchr(old + s, '=', body - s);
            if (eq) {
                size_t ke = (size_t)(eq - old); while (ke > s && (old[ke - 1] == ' ' || old[ke - 1] == '\t')) ke--;
                for (int k = 0; k < nk && !replaced; k++) {
                    size_t kl = strlen(keys[k]);
                    if (!done[k] && ke - s == kl) { int same = 1; for (size_t q = 0; q < kl; q++) if (tolower((unsigned char)old[s + q]) != tolower((unsigned char)keys[k][q])) same = 0;
                        if (same) { PUT(old + i, s - i); PUT(keys[k], kl); PUT(" = ", 3); PUT(vals[k], strlen(vals[k])); if (has_cr) PUT("\r", 1); done[k] = 1; replaced = 1; } }
                }
            }
        }
        if (!replaced) PUT(old + i, body - i + (has_cr ? 1 : 0));
        if (has_nl) PUT("\n", 1);
        i = has_nl ? e + 1 : e;
    }
    for (int k = 0; k < nk; k++) if (!done[k]) {
        if (o > 0 && out[o - 1] != '\n') { if (eol_crlf) PUT("\r\n", 2); else PUT("\n", 1); }
        PUT(keys[k], strlen(keys[k])); PUT(" = ", 3); PUT(vals[k], strlen(vals[k])); if (eol_crlf) PUT("\r\n", 2); else PUT("\n", 1);
    }
#undef PUT
    out[o] = 0; return o;
}
// ------------------------------------------------------------------ debug-only test-control commands (ZAR_TEST_CONTROL=1): one text line per command
enum { TC_ERR = 0, TC_HOST, TC_JOIN, TC_LEAVE, TC_CANCEL, TC_STATE, TC_STALL, TC_PING, TC_OVL, TC_HOST_STEAM, TC_STEAM_INVITE, TC_STEAM_STATE };      // stage 24: "hoststeam", "steaminvite", "steamstate"      // TC_OVL (stage 19): "ovl ..." lines go to the overlay's own debug commands (ovlhook.h), the text is kept in addr
typedef struct { int cmd; int port; int lan; char addr[128]; char key[KEY_MAX + 1]; int reset; } TcCmd;
// "host [port] [lan] [key=K]" | "join <addr> [key]" | "leave" | "cancel" | "state" | "stall [reset]" | "ping". Returns 1 and fills c, or 0 with why.
static int tc_parse(const char *line, TcCmd *c, char *why, size_t wn) {
    memset(c, 0, sizeof *c); c->port = 0; if (why && wn) why[0] = 0;
    if (!line) { snprintf(why, wn, "empty"); return 0; }
    size_t n = strlen(line); if (n > 300) { snprintf(why, wn, "line too long"); return 0; }
    char t[320], t0[130]; size_t k = 0;
    for (size_t i = 0; i < n; i++) { unsigned char ch = (unsigned char)line[i]; if (ch == '\r' || ch == '\n') continue; if (ch < 0x20 || ch > 0x7e) { snprintf(why, wn, "control or non-ASCII character"); return 0; } t[k++] = (char)ch; }
    t[k] = 0; snprintf(t0, sizeof t0, "%s", t);
    char *tok[8]; int nt = 0; for (char *p = t; *p;) { while (*p == ' ' || *p == '\t') p++; if (!*p) break; if (nt == 8) { snprintf(why, wn, "too many words"); return 0; } tok[nt++] = p; while (*p && *p != ' ' && *p != '\t') p++; if (*p) *p++ = 0; }
    if (nt == 0) { snprintf(why, wn, "empty"); return 0; }
    if (!_stricmp(tok[0], "ovl")) { c->cmd = TC_OVL; snprintf(c->addr, sizeof c->addr, "%s", t0); return 1; }
    if (!_stricmp(tok[0], "host")) {
        c->cmd = TC_HOST;
        for (int i = 1; i < nt; i++) {
            if (!_stricmp(tok[i], "lan")) c->lan = 1;
            else if (!_strnicmp(tok[i], "key=", 4)) { if (strlen(tok[i] + 4) > KEY_MAX) { snprintf(why, wn, "key too long"); return 0; } strcpy(c->key, tok[i] + 4); }
            else { char *e; long v = strtol(tok[i], &e, 10); if (e == tok[i] || *e || v < 1 || v > API_MAX_PORT) { snprintf(why, wn, "bad word '%.20s'", tok[i]); return 0; } c->port = (int)v; }
        }
        return 1;
    }
    if (!_stricmp(tok[0], "join")) {
        if (nt < 2 || nt > 3) { snprintf(why, wn, "usage: join <addr> [key]"); return 0; }
        if (strlen(tok[1]) >= sizeof c->addr) { snprintf(why, wn, "address too long"); return 0; }
        strcpy(c->addr, tok[1]); if (nt == 3) { if (strlen(tok[2]) > KEY_MAX) { snprintf(why, wn, "key too long"); return 0; } strcpy(c->key, tok[2]); }
        c->cmd = TC_JOIN; return 1;
    }
    if (nt == 1 && !_stricmp(tok[0], "leave")) { c->cmd = TC_LEAVE; return 1; }
    if (nt == 1 && !_stricmp(tok[0], "hoststeam")) { c->cmd = TC_HOST_STEAM; return 1; }
    if (nt == 1 && !_stricmp(tok[0], "steaminvite")) { c->cmd = TC_STEAM_INVITE; return 1; }
    if (nt == 1 && !_stricmp(tok[0], "steamstate")) { c->cmd = TC_STEAM_STATE; return 1; }
    if (nt == 1 && !_stricmp(tok[0], "cancel")) { c->cmd = TC_CANCEL; return 1; }
    if (nt == 1 && !_stricmp(tok[0], "state")) { c->cmd = TC_STATE; return 1; }
    if (nt == 1 && !_stricmp(tok[0], "ping")) { c->cmd = TC_PING; return 1; }
    if (!_stricmp(tok[0], "stall") && nt <= 2) { c->cmd = TC_STALL; if (nt == 2) { if (_stricmp(tok[1], "reset")) { snprintf(why, wn, "usage: stall [reset]"); return 0; } c->reset = 1; } return 1; }
    snprintf(why, wn, "unknown command '%.20s'", tok[0]); return 0;
}
#endif
