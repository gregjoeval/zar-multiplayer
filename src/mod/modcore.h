// modcore.h (stage 9) - pure (no Windows API) helpers of zar-multiplayer.dll, unit-tested offline (test\tests_s9.inc):
//   * settings: zar.ini parsing + environment overrides + defaults (role off unless the file says otherwise)
//   * synthesis of the game's --coop-host / --coop-join arguments from the settings
//   * what goes into the log file (verbose per-packet traffic only with debug = 1) and log-file rotation planning
#ifndef MODCORE_H
#define MODCORE_H
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include <wchar.h>

enum { ROLE_PASSIVE = 0, ROLE_HOST = 1, ROLE_GUEST = 2, ROLE_OFF = 3, ROLE_STEAM_OBSERVE = 4, ROLE_MENU = 5 };   // 5 (stage 18): idle until the run-time API (rtapi.h / zarapi.h) starts a session; the session then runs as host or guest   // 4 (stage 13): pass-through logging of the game's own Steam path, see steamobs.h
#ifndef KEY_MAX
#define KEY_MAX 64
#endif

typedef struct {
    char role[16], host[128], bind[64], label[64], key[KEY_MAX + 1], logdir_s[520], last_host[128];
    int solo_fallback, role_id, role_known, legacy_ports, game_port, pool3, strict, plan3, barfix, no_merge, debug, link, cursors, cursor_selftest, messages;   // link: 0 = auto (host assigns), 1 / 2 = forced (development)
    int overlay, steamlog, steam, steam_invite_only; char menu_key[32];     // stage 24: steam = the Steam mode is allowed (default 1); steam_invite_only = the lobby is invite-only instead of friends-only                   // stage 19: the in-game panel (role menu): overlay on/off, hotkey text
    int bind_loopback; unsigned long bind_addr;       // network order (set by the Windows glue)
    wchar_t logdir[260]; char logdir8[780];
    char join_host[128]; int join_port;              // --coop-join <addr>:<port> given by the player on the command line, if any
    char src[28][24];                                // where each value came from (for the log): env / ini / default
} Cfg;

// environment lookup supplied by the caller: returns 1 and fills out if the variable is set and not empty
typedef int (*EnvFn)(const char *name, char *out, size_t n);

// ---- zar.ini: "key = value" per line, ';' or '#' at the start of a line = comment, [sections] ignored, value may be in double quotes ----
static int ini_find(const char *ini, const char *key, char *out, size_t n) {
    if (!ini) return 0;
    for (const char *p = ini; *p;) {
        const char *e = strchr(p, '\n'); size_t ll = e ? (size_t)(e - p) : strlen(p);
        char ln[512]; if (ll >= sizeof ln) ll = sizeof ln - 1; memcpy(ln, p, ll); ln[ll] = 0; p = e ? e + 1 : p + strlen(p);
        char *s = ln; while (*s == ' ' || *s == '\t' || *s == '\r') s++;
        if (*s == ';' || *s == '#' || !*s || *s == '[') continue;
        char *eq = strchr(s, '='); if (!eq) continue;
        char *ke = eq; while (ke > s && (ke[-1] == ' ' || ke[-1] == '\t')) ke--; *ke = 0;
        if (_stricmp(s, key)) continue;
        char *v = eq + 1; while (*v == ' ' || *v == '\t') v++; size_t vl = strlen(v); while (vl && (v[vl - 1] == ' ' || v[vl - 1] == '\t' || v[vl - 1] == '\r')) v[--vl] = 0;
        if (vl >= 2 && v[0] == '"' && v[vl - 1] == '"') { v[vl - 1] = 0; v++; }
        strncpy(out, v, n - 1); out[n - 1] = 0; return 1;
    }
    return 0;
}
static int mc_str(Cfg *c, EnvFn envf, const char *ini, int slot, const char *env, const char *key, const char *def, char *out, size_t n) {   // env > ini > default; 1 = set explicitly
    char b[512];
    if (envf && envf(env, b, sizeof b)) { strncpy(out, b, n - 1); out[n - 1] = 0; strcpy(c->src[slot], "env"); return 1; }
    if (ini_find(ini, key, b, sizeof b)) { strncpy(out, b, n - 1); out[n - 1] = 0; strcpy(c->src[slot], "ini"); return 1; }
    strncpy(out, def, n - 1); out[n - 1] = 0; strcpy(c->src[slot], "default"); return 0;
}
static int mc_int(Cfg *c, EnvFn envf, const char *ini, int slot, const char *env, const char *key, int def, int lo, int hi) {
    char b[64], dd[24]; snprintf(dd, sizeof dd, "%d", def); mc_str(c, envf, ini, slot, env, key, dd, b, sizeof b);
    char *e; long v = strtol(b, &e, 10); if (e == b || *e || v < lo || v > hi) { v = def; strcpy(c->src[slot], "default (bad value ignored)"); } return (int)v;
}
static int role_parse(const char *s, int *known) {      // unknown text = off (never guess a role that opens sockets)
    *known = 1;
    if (!_stricmp(s, "off")) return ROLE_OFF;
    if (!_stricmp(s, "host")) return ROLE_HOST;
    if (!_stricmp(s, "guest") || !_stricmp(s, "guest1") || !_stricmp(s, "guest2")) return ROLE_GUEST;
    if (!_stricmp(s, "passive")) return ROLE_PASSIVE;
    if (!_stricmp(s, "menu")) return ROLE_MENU;
    if (!_stricmp(s, "steam-observe") || !_stricmp(s, "steam_observe")) return ROLE_STEAM_OBSERVE;
    *known = 0; return ROLE_OFF;
}
static int steamlog_active(const Cfg *c) { return c->role_id == ROLE_MENU && c->steamlog; }
static int steamwrap_wanted(const Cfg *c) { return c->role_id == ROLE_MENU && (c->steamlog || c->steam); }      // stage 24: the Steam import wrappers are installed when the log OR the Steam mode wants them (logging only when steamlog)      // the observer runs inside role = menu only (role steam-observe always runs it; every other role never)
static int flag_on(const char *b, int def_on) { return def_on ? b[0] != '0' : b[0] == '1'; }
// Fills c from the ini text (may be NULL) and the environment. Defaults: role off; with role host/guest pool3, plan3 and barfix are ON, debug OFF.
// Keys / environment: role ZAR_ROLE, host ZAR_HOST, bind ZAR_BIND, game_port ZAR_GAME_PORT (the ONE port of a session since mod 19.0; data_port / control_port are ignored: legacy_ports tells the caller to log it), label ZAR_LABEL, key ZAR_KEY,
// log_dir ZAR_LOG_DIR, cursors ZAR_CURSORS, messages ZAR_MESSAGES (default on), solo_fallback ZAR_SOLO_FALLBACK (default on), pool3 ZAR_POOL3, pool3_strict ZAR_POOL3_STRICT, plan3 ZAR_PLAN3, barfix ZAR_BARFIX, no_merge ZAR_NO_MERGE, debug ZAR_DEBUG, link ZAR_LINK (auto|1|2).
static void modcfg_load(Cfg *c, const char *ini, EnvFn envf, const char *cmdline_join_host, int cmdline_join_port) {
    memset(c, 0, sizeof *c); char b[64];
    mc_str(c, envf, ini, 0, "ZAR_ROLE", "role", "off", c->role, sizeof c->role);
    c->role_id = role_parse(c->role, &c->role_known);
    if (cmdline_join_host) { strncpy(c->join_host, cmdline_join_host, sizeof c->join_host - 1); c->join_port = cmdline_join_port; }
    mc_str(c, envf, ini, 1, "ZAR_HOST", "host", c->join_host[0] ? c->join_host : "127.0.0.1", c->host, sizeof c->host);
    if (!strcmp(c->src[1], "default") && c->join_host[0]) strcpy(c->src[1], "--coop-join");
    mc_str(c, envf, ini, 2, "ZAR_BIND", "bind", "127.0.0.1", c->bind, sizeof c->bind);
    strcpy(c->src[3], "unused"); strcpy(c->src[4], "unused");       // stage 21: data_port / control_port no longer exist (one port); only their presence is noted
    { char t1[8]; c->legacy_ports = (envf && (envf("ZAR_DATA_PORT", t1, sizeof t1) || envf("ZAR_CTL_PORT", t1, sizeof t1))) || ini_find(ini, "data_port", t1, sizeof t1) || ini_find(ini, "control_port", t1, sizeof t1); }
    c->game_port = mc_int(c, envf, ini, 5, "ZAR_GAME_PORT", "game_port", 27015, 1, 65535);
    mc_str(c, envf, ini, 6, "ZAR_LABEL", "label", "", c->label, sizeof c->label);
    mc_str(c, envf, ini, 7, "ZAR_KEY", "key", "", c->key, sizeof c->key);
    mc_str(c, envf, ini, 8, "ZAR_POOL3", "pool3", "1", b, sizeof b); c->pool3 = flag_on(b, 1);
    mc_str(c, envf, ini, 9, "ZAR_POOL3_STRICT", "pool3_strict", "1", b, sizeof b); c->strict = flag_on(b, 1);
    mc_str(c, envf, ini, 10, "ZAR_PLAN3", "plan3", "1", b, sizeof b); c->plan3 = flag_on(b, 1);
    mc_str(c, envf, ini, 11, "ZAR_BARFIX", "barfix", "1", b, sizeof b); c->barfix = flag_on(b, 1);
    mc_str(c, envf, ini, 12, "ZAR_NO_MERGE", "no_merge", "0", b, sizeof b); c->no_merge = flag_on(b, 0);
    mc_str(c, envf, ini, 13, "ZAR_LOG_DIR", "log_dir", "", c->logdir_s, sizeof c->logdir_s);
    mc_str(c, envf, ini, 14, "ZAR_DEBUG", "debug", "0", b, sizeof b); c->debug = flag_on(b, 0);
    mc_str(c, envf, ini, 15, "ZAR_LINK", "link", "auto", b, sizeof b); c->link = b[0] == '1' ? 1 : b[0] == '2' ? 2 : 0;
    mc_str(c, envf, ini, 16, "ZAR_CURSORS", "cursors", "1", b, sizeof b); c->cursors = flag_on(b, 1);     // stage 10: every player sees every other player's cursor, name plate and pings (needs role host/guest)
    mc_str(c, envf, ini, 17, "ZAR_SOLO_FALLBACK", "solo_fallback", "1", b, sizeof b); c->solo_fallback = flag_on(b, 1);     // stage 14: guest only - if the host's control port does not answer at start, the game starts solo (no --coop-join)
    mc_str(c, envf, ini, 18, "ZAR_MESSAGES", "messages", "1", b, sizeof b); c->messages = flag_on(b, 1);     // stage 16: join / leave / failure notices and the roster in the status lines, through the game's own message system (needs role host/guest)
    mc_str(c, envf, ini, 19, "ZAR_LAST_HOST", "last_host", "", c->last_host, sizeof c->last_host);     // stage 18 (role menu): the join address used last (remembered by the menu to prefill the panel)
    mc_str(c, envf, ini, 20, "ZAR_OVERLAY", "overlay", "1", b, sizeof b); c->overlay = flag_on(b, 1);          // stage 19: the in-game multiplayer panel (role menu only); 0 = no hook, nothing drawn
    mc_str(c, envf, ini, 21, "ZAR_MENU_KEY", "menu_key", "ctrl+shift+o", c->menu_key, sizeof c->menu_key);      // stage 19: hotkey that opens / closes the panel (examples: Ctrl+Shift+O, F9, Insert, off)
    mc_str(c, envf, ini, 22, "ZAR_STEAMLOG", "steamlog", c->role_id == ROLE_MENU ? "1" : "0", b, sizeof b); c->steamlog = flag_on(b, c->role_id == ROLE_MENU);   // stage 23 (mod 20.0): Steam logging wrappers (steamobs_win.h) inside the normal mode; default ON with role menu, OFF otherwise
    mc_str(c, envf, ini, 23, "ZAR_STEAM", "steam", "1", b, sizeof b); c->steam = flag_on(b, 1);          // stage 24 (mod 21.0): the Steam mode (host with Steam / join through a Steam invite; role menu only); 0 = no consuming Steam wrappers, no Steam mode
    mc_str(c, envf, ini, 24, "ZAR_STEAM_LOBBY", "steam_lobby", "friends", b, sizeof b); c->steam_invite_only = !_stricmp(b, "invite") || !_stricmp(b, "invite-only") || !_stricmp(b, "private");
#ifdef ZAR_DEV
    c->cursor_selftest = envf && envf("ZAR_CURSOR_SELFTEST", b, sizeof b) && b[0] == '1';                  // development only (environment only, never read from the ini): synthetic cursors through the private path
#endif
}

// dotted-quad IPv4 literal -> address bytes in network order (as in_addr.s_addr on a little-endian host); 1 = ok
static int ipv4_parse(const char *s, unsigned long *out) {
    unsigned v[4]; int n = 0; const char *p = s;
    while (n < 4) {
        if (!isdigit((unsigned char)*p)) return 0;
        unsigned x = 0; int d = 0; while (isdigit((unsigned char)*p)) { x = x * 10 + (unsigned)(*p - '0'); if (++d > 3 || x > 255) return 0; p++; }
        v[n++] = x; if (n < 4) { if (*p != '.') return 0; p++; }
    }
    if (*p) return 0;
    *out = (unsigned long)(v[0] | v[1] << 8 | v[2] << 16 | (unsigned long)v[3] << 24); return 1;
}
// ---- command-line synthesis ----
static int cmd_has_coop(const char *cl) { return cl && (strstr(cl, "--coop-host") || strstr(cl, "--coop-join")); }
static int host_text_ok(const char *h) {              // IPv4 literal / host name / bracket-free text only: nothing that could alter the argument split
    size_t n = strlen(h); if (!n || n > 120) return 0;
    for (size_t i = 0; i < n; i++) { char ch = h[i]; if (!(isalnum((unsigned char)ch) || ch == '.' || ch == '-' || ch == '_')) return 0; }
    return 1;
}
// text to APPEND to the game's command line (starts with a space), or "" when nothing is to be added: role is not host/guest, the player already
// passed --coop-host / --coop-join themselves, or the settings are unusable. Returns the length of the suffix.
static size_t args_suffix(int role, const char *host, int game_port, const char *orig_cmdline, char *out, size_t cap) {
    out[0] = 0;
    if (role != ROLE_HOST && role != ROLE_GUEST) return 0;
    if (cmd_has_coop(orig_cmdline)) return 0;
    if (game_port < 1 || game_port > 65535) return 0;
    int k;
    if (role == ROLE_HOST) k = snprintf(out, cap, " --coop-host %d", game_port);
    else { if (!host_text_ok(host)) return 0; k = snprintf(out, cap, " --coop-join %s:%d", host, game_port); }
    if (k < 0 || (size_t)k >= cap) { out[0] = 0; return 0; }
    return (size_t)k;
}

// ---- log policy ----
enum { LC_DROP = 0, LC_KEEP = 1, LC_SAMPLE = 2 };
static int has_any(const char *m, const char *const *w) { for (; *w; w++) if (strstr(m, *w)) return 1; return 0; }
static int has_prefix_any(const char *m, const char *const *w) { for (; *w; w++) if (!strncmp(m, *w, strlen(*w))) return 1; return 0; }
// Class of one log message (text without the time stamp). KEEP = one-line diagnostic events (always written), SAMPLE = periodic check lines that say MATCH (the
// caller keeps the first few and every 500th), DROP = per-packet / per-command / per-frame detail (written only with debug = 1).
static int log_class(const char *m) {
    static const char *const kw[] = { "MISMATCH", "VIOLATION", "EXCEPTION", "WARN", "FAIL", "REFUSED", "refused", "DISABLED", "disabled", "NOT active", "NOT installed", "NOT SENT",
        "FALLBACK", "cannot", "error", "dropped", "STALL", "rejected", "LEADERBOARD", "SKIPPED", "NOT queued", "desync", "bypassed", "lost", NULL };
    static const char *const pre[] = { "SESSION", "STEAMLOG", "ROSTER", "SUMMARY", "CONFIG", "role=", "zarhook", "ARGS", "SLOT", "LOG ", "POOL3 enabled", "POOL3 INIT", "POOL3 runtime", "POOL3 strict", "POOL3 CTL", "POOL3 swap self-test",
        "POOL3 hooks", "CURSORS", "POOL3 HASH", "PLAN3 flag", "PLAN3 loadouts", "PLAN3 G2 loadout at Start", "PLAN3 P_g2", "PLAN3: planning paths", "PLAN3 LOADOUT frame NOT", "RX path", "TX path", "RELAY: S1",
        "DLL data listener", "DLL control listener", "DLL public listener", "FRONT", "relay worker", "hook ", "MH_", "host:", "control channel", "GRX: game socket", "GRX: join preamble", "GRX: connection closed", "window label", "NAME ", "cmdline", "image base",
        "BAR ", "G1 relay", "G2 relay", "G3 relay", "G4 relay", "G5 relay", "G6 relay", "G7 relay", "guest:", "lockstep_", "link_send", "scan:", "multi", "MENU_OFF_FIXUP", "REACH", "SOLO", "VERSION", "DEBUG:", "MSG", "LAT ", "API", "MENU", "OVL", "MT ", "MT:", "SETTINGS", 
#ifdef ZAR_DEV
        "TESTCTL",
#endif
        "RT ", "STEAMNET", NULL };
    if (has_any(m, kw) || has_prefix_any(m, pre)) return LC_KEEP;
    if ((!strncmp(m, "HASHCHECK", 9) || !strncmp(m, "POOLCHECK", 9)) && strstr(m, "MATCH")) return LC_SAMPLE;
    return LC_DROP;
}
static int sample_keep(unsigned long n) { return n <= 3 || n % 500 == 0; }       // n counts from 1

// ---- log rotation: which existing log files to delete so that (with room for the one about to be created) at most max_keep files and max_bytes remain.
// Newest files are kept first. del[i] = 1 for files to delete. Returns how many.
typedef struct { int64_t mtime; uint64_t size; } LogFile;
static int logrot_plan(const LogFile *f, int n, int max_keep, uint64_t max_bytes, unsigned char *del) {
    int used[512]; int cnt = 0; uint64_t bytes = 0; int dels = 0;
    if (n > 512) n = 512;
    for (int i = 0; i < n; i++) { used[i] = 0; del[i] = 1; }
    for (int round = 0; round < n; round++) {
        int best = -1; for (int i = 0; i < n; i++) if (!used[i] && (best < 0 || f[i].mtime > f[best].mtime)) best = i;
        used[best] = 1;
        if (cnt + 1 < max_keep && bytes + f[best].size <= max_bytes) { del[best] = 0; cnt++; bytes += f[best].size; }
    }
    for (int i = 0; i < n; i++) dels += del[i];
    return dels;
}

// ---- mod 21.1: privacy of the mod log (pure, unit-tested in tests_s25.inc) ----
// 1. Peer addresses. By default the log shows a per-run token (addr#1, addr#2, ...; the same address always gets the same token within one run); the real address is written only with debug = 1.
//    127.0.0.1 (and ::1) is shown as "loopback"; other 127.x.x.x addresses (the Steam tunnel's pseudo sources 127.77.0.x) are this PC's own and are shown as they are.
#define AT_MAX 128
typedef struct { uint8_t k[16]; int n; } AtEnt;
typedef struct { AtEnt e[AT_MAX]; int n; } AddrTok;
// key = the raw address bytes (4 = IPv4 in network order, 16 = IPv6); real = the text to show when debug is on.
static const char *at_text(AddrTok *t, const uint8_t *key, int klen, int debug, const char *real, char *out, size_t cap) {
    static const uint8_t v6lo[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
    if (cap == 0) return out;
    if (debug) { snprintf(out, cap, "%s", real ? real : ""); return out; }
    if (klen == 4 && key[0] == 127) {
        if (key[1] == 0 && key[2] == 0 && key[3] == 1) snprintf(out, cap, "loopback"); else snprintf(out, cap, "%u.%u.%u.%u", key[0], key[1], key[2], key[3]);
        return out;
    }
    if (klen == 16 && !memcmp(key, v6lo, 16)) { snprintf(out, cap, "loopback"); return out; }
    if (klen != 4 && klen != 16) { snprintf(out, cap, "addr#?"); return out; }
    for (int i = 0; i < t->n; i++) if (t->e[i].n == klen && !memcmp(t->e[i].k, key, (size_t)klen)) { snprintf(out, cap, "addr#%d", i + 1); return out; }
    if (t->n >= AT_MAX) { snprintf(out, cap, "addr#many"); return out; }
    memcpy(t->e[t->n].k, key, (size_t)klen); t->e[t->n].n = klen; t->n++;
    snprintf(out, cap, "addr#%d", t->n); return out;
}
// 2. The command line. The program (argv[0]) is cut to its file name (it is a full path in the player's profile folder) and the value of +connect_lobby (the Steam lobby the player was invited to) becomes ***.
//    Every other argument is kept as it is. Returns the length written (always NUL terminated).
static size_t log_cmdline(const char *in, char *out, size_t cap) {
    size_t k = 0; if (cap == 0) return 0;
#define LC_PUT(ch) do { if (k + 1 < cap) out[k++] = (ch); } while (0)
    const char *p = in ? in : ""; while (*p == ' ') p++;
    const char *a0 = p, *a1; if (*p == '"') { a0 = ++p; while (*p && *p != '"') p++; a1 = p; if (*p == '"') p++; } else { while (*p && *p != ' ') p++; a1 = p; }
    for (const char *q = a0; q < a1; q++) if (*q == '\\' || *q == '/') a0 = q + 1;
    for (const char *q = a0; q < a1; q++) LC_PUT(*q);
    while (*p) {
        int bound = p[-1] == ' ' || p[-1] == '"';
        if (bound && !_strnicmp(p, "+connect_lobby", 14) && (p[14] == ' ' || p[14] == '=' || p[14] == 0)) {
            for (int i = 0; i < 14; i++) LC_PUT(p[i]); p += 14;
            if (*p == '=') { LC_PUT('='); p++; } else while (*p == ' ') { LC_PUT(*p); p++; }
            const char *vs = p;
            if (*p == '"') { p++; while (*p && *p != '"') p++; if (*p == '"') p++; } else while (*p && *p != ' ') p++;
            if (p > vs) { LC_PUT('*'); LC_PUT('*'); LC_PUT('*'); } continue;
        }
        LC_PUT(*p); p++;
    }
    out[k] = 0; return k;
#undef LC_PUT
}
// 3. Paths. The log never shows a full path: the exe by its file name, a folder relative to base when it lies inside base, otherwise its last two components.
static void log_path_short(const char *path, const char *base, char *out, size_t cap) {
    char a[1024], b[1024]; size_t n = 0, bn = 0; if (cap == 0) return;
    for (const char *q = path ? path : ""; *q && n + 1 < sizeof a; q++) a[n++] = *q == '/' ? '\\' : *q;
    while (n > 0 && a[n - 1] == '\\') n--; a[n] = 0;
    for (const char *q = base ? base : ""; *q && bn + 1 < sizeof b; q++) b[bn++] = *q == '/' ? '\\' : *q;
    while (bn > 0 && b[bn - 1] == '\\') bn--; b[bn] = 0;
    if (bn > 0 && n >= bn && !_strnicmp(a, b, bn) && (a[bn] == '\\' || a[bn] == 0)) { if (a[bn] == 0) snprintf(out, cap, "."); else snprintf(out, cap, "%s", a + bn + 1); return; }
    const char *last = a, *prev = a; for (const char *q = a; *q; q++) if (*q == '\\' && q[1]) { prev = last; last = q + 1; }
    snprintf(out, cap, "%s", prev);
}
static void log_basename(const char *path, char *out, size_t cap) { const char *b = path ? path : ""; for (const char *q = b; *q; q++) if (*q == '\\' || *q == '/') b = q + 1; snprintf(out, cap, "%s", b); }
#endif
