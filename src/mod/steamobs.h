// steamobs.h (stage 13, mod version 12.0) - pure (no Windows API) core of role = steam-observe: Stage 0 of the "run the co-op over the game's own Steam path" evaluation.
// The observer only LOGS what the game and Steam do during a normal, unmodified 2-player Steam co-op session. It changes nothing: the Windows glue (steamobs_win.h) puts pass-through
// wrappers on the game's Steam import slots and hands what it read (never wrote) to the functions below, which decode, tokenise, rate-limit and format the log lines.
// Used by zarhook.c (in the game) and by test\tests_s13.inc / test\steamobs-harness.c (offline).
//
// Privacy rules built into this file (hex dumps also replace every run of 5+ printable characters by <text:N>): Steam IDs never reach the log (so_tok: per-run tokens user#N / lobby#N, marks "self" / "lobby-owner"; so_hex masks every 8-byte window that
// looks like a SteamID64), persona names are never decoded (only the Hello's name LENGTH), the Hello's name bytes and the end-reason text digits are masked, IP addresses (inside a
// SessionFailed info struct) are never read.
//
// Layout sources (tagged in the notes): [disasm] = read in steam_api64.dll / the exe (SteamNetworkingIdentity: i32 type @0 (16 = SteamID), i32 size @4, u64 id @8; message struct: m_pData @0, m_cbSize @8,
// identity @0x10, m_pfnRelease @0xb8 (SteamAPI_SteamNetworkingMessage_t_Release = jmp [rcx+0xb8]); callback ids 0x2bf/0x1f8/0x14d/0x1fa/0x4e3/0x4e4 and the field offsets the game itself reads
// (LobbyEnter response @0x10, LobbyChatUpdate flags @0x18, LobbyCreated result/lobby from the 0x10-byte GetAPICallResult buffer)); [recalled] = from memory of the Steamworks SDK headers
// (the remaining fields: SteamNetworkingMessage_t m_conn @0xc, m_nConnUserData @0x98, m_usecTimeReceived @0xa0, m_nMessageNumber @0xa8, m_nChannel @0xc0, m_nFlags @0xc4; SessionFailed
// connection-info state @0xb0 / end reason @0xb4 / end debug @0xb8). Every [recalled] field is only LOGGED, never acted on, and a self-check line says whether the channel field matched.
#ifndef STEAMOBS_H
#define STEAMOBS_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

#define SO_FIRST_N 5                 // first messages of a summarised kind (per direction) that are still logged individually
#define SO_BIG 65536u                // any message at least this large is always logged individually
#define SO_NKIND 27                  // kinds 0..25 + one bucket for everything else
#define SO_MAXIDS 64
#define SO_MAXUSERS 16
#define SO_PINGS 128
#define SO_CBIDS 48
#define SO_CODES 16
#define SO_FAIL_LINES 60             // individually logged non-success send results per result code, then only counted
#define SO_CB_FIRST 5                // unknown callback ids: individually logged this many times per id, then counted
#define SO_CB_COPY 512               // bytes of a callback parameter block the glue copies for decoding
#define SO_HEAD_BYTES 24             // payload bytes the glue copies of every message (at most these are ever logged)
#define SO_MSG_COPY 216              // bytes of a SteamNetworkingMessage_t the glue copies
#define SO_PROTOCOL_CAP 0x100040u    // the game's own receive limit (1 MiB + 64)

enum { SO_TX = 0, SO_RX = 1 };
typedef void (*SoSink)(void *ud, const char *line, int len, int force);   // force = a summary / statistics line (may exceed the file cap a little)

typedef struct { uint64_t n, bytes, max, wn, wbytes, wmax; uint32_t logged; } SoKS;
typedef struct {
    SoKS k[SO_NKIND];
    uint64_t total_n, total_bytes, max_size; int max_kind;
    uint64_t ge64k, ge256k, ge512k, ge1m;
    int win_active; uint64_t win_start_us, win_calls, win_empty, win_fail, win_indiv, win_n, win_bytes;
    uint64_t calls, empty;                                   // receive: calls / calls that returned 0
} SoDir;
typedef struct { uint64_t id, req_us, acc_us, first_rx_us, first_tx_us; int64_t first_rx_no; int has_req, has_acc, has_rx, has_tx; } SoUser;
typedef struct { uint64_t t, us; int used; } SoPing;
typedef struct { uint64_t n; int64_t dmin, dmax, dsum; int have; int64_t b0, b1; uint64_t us0, us1; } SoSeal;

typedef struct {
    SoSink sink; void *ud;
    uint64_t ids[SO_MAXIDS]; uint8_t idl[SO_MAXIDS]; int nids, nuser, nlobby; uint64_t self, owner;
    SoDir dir[2];
    int32_t code[SO_CODES]; uint64_t codecnt[SO_CODES]; uint32_t codeshown[SO_CODES]; int ncodes;
    int cbid[SO_CBIDS]; uint64_t cbn[SO_CBIDS]; uint32_t cbshown[SO_CBIDS]; int ncb; uint64_t cb_other;
    SoUser user[SO_MAXUSERS]; int nusers;
    SoPing ping[SO_PINGS]; int pingpos;
    uint64_t rtt_n, rtt_sum, rtt_min, rtt_max; uint32_t rtt_h[102]; uint64_t ping_nomatch;
    SoSeal seal[2];
    uint64_t entered_us; int has_entered; uint64_t created_us; int has_created;
    uint64_t first_tx_us, first_rx_us; int has_ftx, has_frx;
    uint64_t pump_runframe, pump_getnext, pump_getnext_true, pump_free, pump_apires, pump_init, apires_shown;
    uint64_t cfg_calls, lobby_calls, big_events;
    uint64_t layout_chan_ok, layout_chan_bad, layout_msgs; uint64_t rx_gap_msgno;
    int64_t last_msgno[2]; uint64_t msgno_jumps;
    uint64_t rx_ts_first; int has_rx_ts;
    uint64_t next_stats_us; uint64_t t0_us;
    uint64_t dropped;                                        // events not logged because the observer was busy on another thread (set by the glue)
} SoCtx;

// ------------------------------------------------------------------------------------------------------------------------------------------------------------------
// small helpers
static uint32_t so_rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t so_rd64(const uint8_t *p) { return (uint64_t)so_rd32(p) | (uint64_t)so_rd32(p + 4) << 32; }

static const char *so_kind_name(int k) {
    static const char *n[] = { "None", "Hello", "Ready", "Seal", "Cmd", "Hash", "Bye", "Start", "Speed", "Resume", "Ping", "Pong", "Retry", "Plan", "Plan_Edit", "Plan_Want",
        "Where", "Rules", "Note", "Cursor", "Mark", "Menu_Off", "Map_Want", "Map_Head", "Map_Part", "Map_Ack" };
    return k >= 0 && k < (int)(sizeof n / sizeof *n) ? n[k] : "?";
}
// 0 = always logged individually, 1 = summarised (first SO_FIRST_N individually, then one line per second and direction). Unknown / empty = always.
static int so_kind_class(int kind) {
    switch (kind) { case 3: case 4: case 5: case 8: case 9: case 10: case 11: case 19: case 20: case 21: return 1; default: return 0; }
}
static int so_kslot(int kind) { return kind >= 1 && kind <= 25 ? kind : kind == 0 ? 0 : SO_NKIND - 1; }

typedef struct { char b[1200]; int n; } SoBuf;
static void so_cat(SoBuf *s, const char *fmt, ...) {
    if (s->n >= (int)sizeof s->b - 8) return;
    va_list ap; va_start(ap, fmt); int r = vsnprintf(s->b + s->n, sizeof s->b - (size_t)s->n, fmt, ap); va_end(ap);
    if (r < 0) return; s->n += r; if (s->n > (int)sizeof s->b - 2) s->n = (int)sizeof s->b - 2;
}
static void so_emit(SoCtx *c, uint64_t now_us, uint32_t tid, int force, const char *fmt, ...) {
    if (!c->sink) return;
    SoBuf s; s.n = 0; uint64_t t = now_us - (now_us < c->t0_us ? now_us : c->t0_us);
    so_cat(&s, "%llu.%03llu t%lu ", (unsigned long long)(t / 1000), (unsigned long long)(t % 1000), (unsigned long)tid);
    va_list ap; va_start(ap, fmt); int r = vsnprintf(s.b + s.n, sizeof s.b - (size_t)s.n - 2, fmt, ap); va_end(ap);
    if (r < 0) r = 0; s.n += r; if (s.n > (int)sizeof s.b - 2) s.n = (int)sizeof s.b - 2;
    s.b[s.n++] = '\n'; s.b[s.n] = 0;
    c->sink(c->ud, s.b, s.n, force);
}

// ---- Steam ID tokens ----
static int so_is_sid(uint64_t v) {            // looks like a SteamID64: universe 1 in the top byte, account type 1..10, non-zero account number
    return (v >> 56) == 1 && ((v >> 52) & 0xF) >= 1 && ((v >> 52) & 0xF) <= 10 && (v & 0xFFFFFFFFull) != 0;
}
// writes "user#N" / "lobby#N" (+ "(self)" / "(lobby-owner)"); 0 -> "none". Never the number itself.
static void so_tok(SoCtx *c, uint64_t id, int lobby, char *out, size_t cap) {
    if (!id) { snprintf(out, cap, "none"); return; }
    int i; for (i = 0; i < c->nids; i++) if (c->ids[i] == id) break;
    if (i == c->nids) {
        if (c->nids >= SO_MAXIDS) { snprintf(out, cap, "%s#?", lobby ? "lobby" : "user"); return; }
        c->ids[i] = id; c->idl[i] = (uint8_t)(lobby ? 1 : 0); c->nids++;
        if (lobby) c->nlobby++; else c->nuser++;
    }
    int idx = 0; for (int j = 0; j <= i; j++) if (c->idl[j] == c->idl[i]) idx++;
    const char *m = "";
    int s = c->self && id == c->self, o = c->owner && id == c->owner;
    if (s && o) m = "(self,lobby-owner)"; else if (s) m = "(self)"; else if (o) m = "(lobby-owner)";
    snprintf(out, cap, "%s#%d%s", c->idl[i] ? "lobby" : "user", idx, m);
}
static void so_tok_u(SoCtx *c, uint64_t id, char *out, size_t cap) { so_tok(c, id, 0, out, cap); }
static void so_tok_l(SoCtx *c, uint64_t id, char *out, size_t cap) { so_tok(c, id, 1, out, cap); }

// hex of the first min(n, maxn) bytes (maxn <= 64). Two kinds of content never reach the log: (1) every 8-byte window of the WHOLE input that looks like a SteamID64 (also one that starts inside
// the printed part and ends beyond it, or that overlaps another such window) is printed as one <user#N> / <lobby#N>; (2) every run of 5 or more printable ASCII characters (text: a persona name,
// a chat line, a status message) is printed as <text:N> (N = its length). Output always NUL-terminated, never more than cap bytes.
static void so_hex(SoCtx *c, char *out, size_t cap, const uint8_t *p, size_t n, size_t maxn) {
    static const char hx[] = "0123456789abcdef"; size_t k = 0; if (cap == 0) return; out[0] = 0;
    if (!p) return; if (maxn > 64) maxn = 64; size_t lim = n > maxn ? maxn : n;
    uint8_t mk[80]; memset(mk, 0, sizeof mk);
    for (size_t i = 0; i < lim + 7 && i + 8 <= n; i++) if (so_is_sid(so_rd64(p + i))) for (size_t j = 0; j < 8 && i + j < sizeof mk; j++) mk[i + j] = 1;
    for (size_t i = 0; i < lim;) {
        if (mk[i] || p[i] < 0x20 || p[i] > 0x7e) { i++; continue; }
        size_t j = i; while (j < n && j < sizeof mk && !mk[j] && p[j] >= 0x20 && p[j] <= 0x7e) j++;      // the run is measured on the whole input: a run that goes on beyond the print limit is text too
        if (j - i >= 5) for (size_t q = i; q < j && q < lim; q++) mk[q] = 2;
        i = j;
    }
    for (size_t i = 0; i < lim && k + 48 < cap;) {
        if (mk[i] == 2) { size_t j = i; while (j < lim && mk[j] == 2) j++; k += (size_t)snprintf(out + k, cap - k, "%s<text:%u>", k ? " " : "", (unsigned)(j - i)); i = j; continue; }
        if (mk[i] == 1) {
            uint64_t v = 0; size_t j = i >= 7 ? i - 7 : 0; for (; j <= i; j++) if (j + 8 <= n && so_is_sid(so_rd64(p + j)) && j + 8 > i) { v = so_rd64(p + j); break; }
            char t[48]; so_tok(c, v, ((v >> 52) & 0xF) == 8, t, sizeof t); k += (size_t)snprintf(out + k, cap - k, "%s<%s>", k ? " " : "", t);
            while (i < lim && mk[i] == 1) i++;
            continue;
        }
        if (k) out[k++] = ' ';
        out[k++] = hx[p[i] >> 4]; out[k++] = hx[p[i] & 15]; i++;
    }
    out[k] = 0;
}
// printable ASCII only, digits replaced by '#', at most maxc characters (text from Steam's end-reason field: may contain addresses or ids)
static void so_clean_text(const uint8_t *p, size_t avail, size_t maxc, char *out, size_t cap) {
    size_t k = 0; if (!cap) return;
    for (size_t i = 0; i < avail && i < maxc && p[i] && k + 2 < cap; i++) { uint8_t ch = p[i]; out[k++] = (ch >= 32 && ch < 127 && ch != '"') ? (ch >= '0' && ch <= '9' ? '#' : (char)ch) : '?'; }
    out[k] = 0;
}

// a SteamAPICall_t handle: printed as hex unless it happens to look like a SteamID64 (then masked: nothing that looks like an id is ever written)
static void so_call_str(uint64_t v, char *out, size_t cap) { if (so_is_sid(v)) snprintf(out, cap, "<masked>"); else snprintf(out, cap, "0x%llx", (unsigned long long)v); }

// ---- decoders of Steam structures (pure; read only inside [p, p + avail)) ----
typedef struct { int ok; int32_t type, cb; uint64_t id; } SoIdent;
static void so_ident(const uint8_t *p, size_t avail, SoIdent *o) {      // SteamNetworkingIdentity: i32 type @0, i32 size @4, u64 steam id @8 [disasm: GetSteamID64]
    memset(o, 0, sizeof *o); if (!p || avail < 16) return;
    o->type = (int32_t)so_rd32(p); o->cb = (int32_t)so_rd32(p + 4);
    if (o->type == 16 && o->cb == 8) { o->id = so_rd64(p + 8); o->ok = 1; }
}
static void so_ident_str(SoCtx *c, const SoIdent *i, int have, char *out, size_t cap) {
    if (!have) snprintf(out, cap, "unreadable");
    else if (i->ok) so_tok_u(c, i->id, out, cap);
    else snprintf(out, cap, "identity(type=%d,size=%d)", (int)i->type, (int)i->cb);
}
typedef struct { int have; int32_t conn; uint64_t ts_us; int64_t msgno; int32_t chan, flags; int full; } SoMsgX;
static void so_msgx(const uint8_t *m, size_t avail, SoMsgX *x) {          // SteamNetworkingMessage_t extra fields [recalled layout, self-checked]
    memset(x, 0, sizeof *x); if (!m || avail < 0x98) return;
    x->conn = (int32_t)so_rd32(m + 0xc);
    if (avail >= 0xb0) { x->ts_us = so_rd64(m + 0xa0); x->msgno = (int64_t)so_rd64(m + 0xa8); x->have = 1; if (so_is_sid(x->ts_us)) x->ts_us = 0; if (so_is_sid((uint64_t)x->msgno)) x->msgno = -1; }   // (a value that looks like a SteamID64 is never printed)
    if (avail >= 0xc8) { x->chan = (int32_t)so_rd32(m + 0xc0); x->flags = (int32_t)so_rd32(m + 0xc4); x->full = 1; }
}

// frame header helpers: how many leading bytes of a frame may be written to the log (the Hello's name and the Note's text are never)
static size_t so_head_len(int kind, size_t have) {
    size_t n = 24; if (kind == 1) n = 17; else if (kind == 18) n = 5;
    return have < n ? have : n;
}

// ---- init ----
static void so_init(SoCtx *c, SoSink sink, void *ud, uint64_t t0_us) { memset(c, 0, sizeof *c); c->sink = sink; c->ud = ud; c->t0_us = t0_us; c->next_stats_us = t0_us + 60ull * 1000000ull; }

static SoUser *so_user(SoCtx *c, uint64_t id, int create) {
    for (int i = 0; i < c->nusers; i++) if (c->user[i].id == id) return &c->user[i];
    if (!create || c->nusers >= SO_MAXUSERS) return NULL;
    SoUser *u = &c->user[c->nusers++]; memset(u, 0, sizeof *u); u->id = id; return u;
}

// ---- self / lobby / pump events ----
static void so_ev_self(SoCtx *c, uint64_t now, uint32_t tid, uint64_t id) {
    if (!id || id == c->self) return;
    int first = c->self == 0; c->self = id; char t[48]; so_tok_u(c, id, t, sizeof t);
    so_emit(c, now, tid, 0, "ID %s is this machine's Steam user (%s)", t, first ? "first GetSteamID result" : "CHANGED");
}
static const char *so_lobby_type(int t) { switch (t) { case 0: return "private"; case 1: return "friends-only"; case 2: return "public"; case 3: return "invisible"; case 4: return "private-unique"; default: return "?"; } }
static void so_ev_createlobby(SoCtx *c, uint64_t now, uint32_t tid, int type, int max, uint64_t call) {
    char h[32]; so_call_str(call, h, sizeof h); c->lobby_calls++; so_emit(c, now, tid, 0, "LOBBY CreateLobby type=%d(%s, enum names recalled) max_members=%d -> api_call=%s", type, so_lobby_type(type), max, h);
}
static void so_ev_joinlobby(SoCtx *c, uint64_t now, uint32_t tid, uint64_t lobby, uint64_t call) {
    char t[48], h[32]; so_tok_l(c, lobby, t, sizeof t); so_call_str(call, h, sizeof h); c->lobby_calls++; so_emit(c, now, tid, 0, "LOBBY JoinLobby lobby=%s -> api_call=%s", t, h);
}
static void so_ev_leavelobby(SoCtx *c, uint64_t now, uint32_t tid, uint64_t lobby) {
    char t[48]; so_tok_l(c, lobby, t, sizeof t); c->lobby_calls++; so_emit(c, now, tid, 0, "LOBBY LeaveLobby lobby=%s", t);
}
static void so_ev_getowner(SoCtx *c, uint64_t now, uint32_t tid, uint64_t lobby, uint64_t owner) {
    char tl[48], to[48]; so_tok_l(c, lobby, tl, sizeof tl); int newo = owner && owner != c->owner; if (owner) c->owner = owner; so_tok_u(c, owner, to, sizeof to);
    c->lobby_calls++; so_emit(c, now, tid, 0, "LOBBY GetLobbyOwner lobby=%s -> %s%s", tl, to, newo ? " (marked lobby-owner from now on)" : "");
}
static void so_ev_numembers(SoCtx *c, uint64_t now, uint32_t tid, uint64_t lobby, int n) {
    char t[48]; so_tok_l(c, lobby, t, sizeof t); c->lobby_calls++; so_emit(c, now, tid, 0, "LOBBY GetNumLobbyMembers lobby=%s -> %d", t, n);
}
static void so_ev_memberbyidx(SoCtx *c, uint64_t now, uint32_t tid, uint64_t lobby, int idx, uint64_t id) {
    char t[48], u[48]; so_tok_l(c, lobby, t, sizeof t); so_tok_u(c, id, u, sizeof u); c->lobby_calls++; so_emit(c, now, tid, 0, "LOBBY GetLobbyMemberByIndex lobby=%s index=%d -> %s", t, idx, u);
}
static void so_ev_invite(SoCtx *c, uint64_t now, uint32_t tid, uint64_t lobby) {
    char t[48]; so_tok_l(c, lobby, t, sizeof t); c->lobby_calls++; so_emit(c, now, tid, 0, "LOBBY ActivateGameOverlayInviteDialog lobby=%s", t);
}
static void so_ev_init(SoCtx *c, uint64_t now, uint32_t tid, int result) { so_emit(c, now, tid, 0, "STEAM SteamAPI_InitFlat returned %d (0 = ok)", result); }
// what: 0 ManualDispatch_Init, 1 RunFrame, 2 GetNextCallback (ret = returned bool), 3 FreeLastCallback
static void so_ev_pump(SoCtx *c, uint64_t now, uint32_t tid, int what, int ret) {
    switch (what) {
    case 0: c->pump_init++; so_emit(c, now, tid, 0, "PUMP ManualDispatch_Init called"); break;
    case 1: if (!c->pump_runframe++) so_emit(c, now, tid, 0, "PUMP first ManualDispatch_RunFrame"); break;
    case 2: c->pump_getnext++; if (ret) c->pump_getnext_true++; if (c->pump_getnext == 1) so_emit(c, now, tid, 0, "PUMP first GetNextCallback (returned %d)", ret); break;
    case 3: c->pump_free++; break;
    }
}

// ---- callbacks ----
static const char *so_cb_name(int id) {
    switch (id) { case 703: return "SteamAPICallCompleted"; case 513: return "LobbyCreated"; case 504: return "LobbyEnter"; case 333: return "GameLobbyJoinRequested"; case 506: return "LobbyChatUpdate";
                  case 1251: return "NetMessagesSessionRequest"; case 1252: return "NetMessagesSessionFailed"; default: return NULL; }
}
static int so_cb_slot(SoCtx *c, int id) {
    for (int i = 0; i < c->ncb; i++) if (c->cbid[i] == id) return i;
    if (c->ncb >= SO_CBIDS) return -1;
    c->cbid[c->ncb] = id; return c->ncb++;
}
static void so_chat_flags(int32_t f, char *o, size_t cap) {
    size_t k = 0; o[0] = 0;
    static const struct { int32_t b; const char *n; } fl[] = { { 1, "entered" }, { 2, "left" }, { 4, "disconnected" }, { 8, "kicked" }, { 16, "banned" } };
    for (size_t i = 0; i < 5; i++) if (f & fl[i].b) k += (size_t)snprintf(o + k, cap - k, "%s%s", k ? "|" : "", fl[i].n);
    if (f & ~31) k += (size_t)snprintf(o + k, cap - k, "%sother", k ? "|" : "");
}
// decodes the parameter block of one callback (p valid for avail bytes, cub = size the callback reported). Every field is read only when avail covers it.
static void so_decode_callback(SoCtx *c, uint64_t now, uint32_t tid, int id, const uint8_t *p, int32_t cub, size_t avail) {
    int slot = so_cb_slot(c, id); uint32_t seen = 0;
    if (slot >= 0) { c->cbn[slot]++; seen = ++c->cbshown[slot]; } else c->cb_other++;
    const char *nm = so_cb_name(id); size_t cu = cub < 0 ? 0 : (size_t)cub; size_t have = !p ? 0 : avail < cu ? avail : cu;
    char a[48], b[48], d[48], f[64];
    if (!nm) {
        if (slot >= 0 && seen > SO_CB_FIRST) return;
        char hx[200]; so_hex(c, hx, sizeof hx, p, have, 32);
        so_emit(c, now, tid, 0, "CB id=%d size=%d unknown first32=%s%s", id, (int)cub, hx, slot >= 0 && seen == SO_CB_FIRST ? " (further ones of this id only counted)" : ""); return;
    }
    switch (id) {
    case 703: {   // SteamAPICallCompleted_t { u64 call; i32 callback; u32 cub }
        if (slot >= 0 && seen > 30) return;
        if (have < 16) { so_emit(c, now, tid, 0, "CB id=703 %s size=%d (short: %zu bytes readable)", nm, (int)cub, have); return; }
        so_call_str(so_rd64(p), a, sizeof a);
        so_emit(c, now, tid, 0, "CB id=703 %s size=%d api_call=%s completed_callback_id=%d completed_size=%u", nm, (int)cub, a, (int)so_rd32(p + 8), (unsigned)so_rd32(p + 12)); return; }
    case 513: {   // LobbyCreated_t { i32 result; u64 lobby }
        if (have < 16) { so_emit(c, now, tid, 0, "CB id=513 %s size=%d (short: %zu bytes readable)", nm, (int)cub, have); return; }
        so_tok_l(c, so_rd64(p + 8), a, sizeof a);
        so_emit(c, now, tid, 0, "CB id=513 %s size=%d result=%d lobby=%s", nm, (int)cub, (int)so_rd32(p), a); return; }
    case 504: {   // LobbyEnter_t { u64 lobby; u32 chat permissions; u8 locked; u32 response @0x10 }
        if (have < 0x14) { so_emit(c, now, tid, 0, "CB id=504 %s size=%d (short: %zu bytes readable)", nm, (int)cub, have); return; }
        so_tok_l(c, so_rd64(p), a, sizeof a);
        int32_t resp = (int32_t)so_rd32(p + 0x10);
        if (!c->has_entered) { c->has_entered = 1; c->entered_us = now; }
        so_emit(c, now, tid, 0, "CB id=504 %s size=%d lobby=%s chat_permissions=0x%x locked=%u response=%d (1 = success)", nm, (int)cub, a, (unsigned)so_rd32(p + 8), (unsigned)p[12], (int)resp); return; }
    case 333: {   // GameLobbyJoinRequested_t { u64 lobby; u64 friend }
        if (have < 16) { so_emit(c, now, tid, 0, "CB id=333 %s size=%d (short: %zu bytes readable)", nm, (int)cub, have); return; }
        so_tok_l(c, so_rd64(p), a, sizeof a); so_tok_u(c, so_rd64(p + 8), b, sizeof b);
        so_emit(c, now, tid, 0, "CB id=333 %s size=%d lobby=%s friend=%s", nm, (int)cub, a, b); return; }
    case 506: {   // LobbyChatUpdate_t { u64 lobby; u64 user changed; u64 making change; u32 state flags @0x18 }
        if (have < 0x1c) { so_emit(c, now, tid, 0, "CB id=506 %s size=%d (short: %zu bytes readable)", nm, (int)cub, have); return; }
        so_tok_l(c, so_rd64(p), a, sizeof a); so_tok_u(c, so_rd64(p + 8), b, sizeof b); so_tok_u(c, so_rd64(p + 16), d, sizeof d);
        int32_t fl = (int32_t)so_rd32(p + 0x18); so_chat_flags(fl, f, sizeof f);
        so_emit(c, now, tid, 0, "CB id=506 %s size=%d lobby=%s user_changed=%s making_change=%s state_flags=0x%x(%s)", nm, (int)cub, a, b, d, (unsigned)fl, f); return; }
    case 1251: {  // SteamNetworkingMessagesSessionRequest_t { SteamNetworkingIdentity remote }
        SoIdent in; so_ident(p, have, &in); so_ident_str(c, &in, have >= 16, a, sizeof a);
        if (in.ok) { SoUser *u = so_user(c, in.id, 1); if (u && !u->has_req) { u->has_req = 1; u->req_us = now; } }
        so_emit(c, now, tid, 0, "CB id=1251 %s size=%d remote=%s", nm, (int)cub, a); return; }
    case 1252: {  // SteamNetworkingMessagesSessionFailed_t { SteamNetConnectionInfo_t info }: identity @0, [recalled] state @0xb0, end reason @0xb4, end debug text @0xb8
        SoIdent in; so_ident(p, have, &in); so_ident_str(c, &in, have >= 16, a, sizeof a);
        SoBuf s; s.n = 0; so_cat(&s, "CB id=1252 %s size=%d remote=%s", nm, (int)cub, a);
        if (have >= 0xb8) so_cat(&s, " state=%d end_reason=%d", (int)so_rd32(p + 0xb0), (int)so_rd32(p + 0xb4)); else so_cat(&s, " (info struct short: %zu bytes readable)", have);
        if (have > 0xb8) { char tx[96]; size_t room = have - 0xb8; so_clean_text(p + 0xb8, room < 128 ? room : 128, 64, tx, sizeof tx); so_cat(&s, " end_debug=\"%s\" (digits masked)", tx); }
        so_emit(c, now, tid, 0, "%s", s.b); return; }
    }
}

// GetAPICallResult(call, buf, cub, expected, &failed): called by the game for its own SteamAPICall_t handles. ok = the function returned true.
static void so_ev_apicallresult(SoCtx *c, uint64_t now, uint32_t tid, uint64_t call, int expected, int32_t cub, int ok, int failed_known, int failed, const uint8_t *buf, size_t avail) {
    c->pump_apires++;
    int lobby = expected == 513 || expected == 504;
    if (!lobby && c->apires_shown >= 20) return;
    c->apires_shown += lobby ? 0 : 1;
    char h[32]; so_call_str(call, h, sizeof h);
    SoBuf s; s.n = 0; so_cat(&s, "PUMP GetAPICallResult api_call=%s expected_id=%d size=%d -> %d failed=%s", h, expected, (int)cub, ok, failed_known ? (failed ? "1" : "0") : "?");
    if (ok && expected == 513 && buf && avail >= 16 && cub >= 16) { char a[48]; so_tok_l(c, so_rd64(buf + 8), a, sizeof a); so_cat(&s, " LobbyCreated result=%d lobby=%s", (int)so_rd32(buf), a); if (!c->has_created) { c->has_created = 1; c->created_us = now; } }
    so_emit(c, now, tid, 0, "%s", s.b);
}

// ---- networking ----
static void so_ev_accept(SoCtx *c, uint64_t now, uint32_t tid, const SoIdent *i, int have, int result) {
    char t[64]; so_ident_str(c, i, have, t, sizeof t); SoBuf s; s.n = 0; so_cat(&s, "NET AcceptSessionWithUser user=%s -> %d", t, result);
    if (have && i->ok) { SoUser *u = so_user(c, i->id, 1); if (u) {
        if (!u->has_acc) { u->has_acc = 1; u->acc_us = now; }
        if (u->has_req) so_cat(&s, " (%.1f ms after its session request)", (double)(now - u->req_us) / 1000.0); else so_cat(&s, " (no session request callback seen for this user)"); } }
    so_emit(c, now, tid, 0, "%s", s.b);
}
static void so_ev_close(SoCtx *c, uint64_t now, uint32_t tid, const SoIdent *i, int have, int result) {
    char t[64]; so_ident_str(c, i, have, t, sizeof t); so_emit(c, now, tid, 0, "NET CloseSessionWithUser user=%s -> %d", t, result);
}
static const char *so_cfg_name(int v) { switch (v) { case 9: return "SendBufferSize"; case 10: return "SendRateMin"; case 11: return "SendRateMax"; case 12: return "NagleTime"; default: return "?"; } }
static void so_ev_config(SoCtx *c, uint64_t now, uint32_t tid, int value, int32_t val, int result) {
    c->cfg_calls++; so_emit(c, now, tid, 0, "CFG SetGlobalConfigValueInt32 value=%d(%s, enum name recalled) int_value=%d (0x%x) -> %d", value, so_cfg_name(value), (int)val, (unsigned)val, result);
}

static void so_code_count(SoCtx *c, int32_t r, uint32_t *shown) {
    int i; for (i = 0; i < c->ncodes; i++) if (c->code[i] == r) break;
    if (i == c->ncodes) { if (c->ncodes >= SO_CODES) { *shown = 0xFFFFFFFFu; return; } c->code[i] = r; c->codecnt[i] = 0; c->codeshown[i] = 0; c->ncodes++; }
    c->codecnt[i]++; *shown = ++c->codeshown[i];
}

// ---- per-kind accounting and the once-per-second summaries ----
static void so_flush_window(SoCtx *c, int dir, uint64_t now, uint32_t tid, int force_now) {
    SoDir *d = &c->dir[dir]; if (!d->win_active) return;
    if (!force_now && now - d->win_start_us < 1000000ull) return;
    SoBuf s; s.n = 0; int any = 0;
    so_cat(&s, "SUM %s %.0fms:", dir == SO_TX ? "tx" : "rx", (double)(now - d->win_start_us) / 1000.0);
    for (int k = 0; k < SO_NKIND; k++) { SoKS *q = &d->k[k]; if (!q->wn) continue; if (k > 0 && k < SO_NKIND - 1 && so_kind_class(k) == 0) { q->wn = q->wbytes = q->wmax = 0; continue; }
        so_cat(&s, " %s %llux/%lluB max%llu;", k < SO_NKIND - 1 ? so_kind_name(k) : "other", (unsigned long long)q->wn, (unsigned long long)q->wbytes, (unsigned long long)q->wmax); any = 1; q->wn = q->wbytes = q->wmax = 0; }
    if (!any) so_cat(&s, " (no summarised kinds)");
    so_cat(&s, " | all kinds %llux/%lluB, individually logged %llu", (unsigned long long)d->win_n, (unsigned long long)d->win_bytes, (unsigned long long)d->win_indiv);
    if (dir == SO_TX) so_cat(&s, " | send results other than success: %llu", (unsigned long long)d->win_fail);
    else so_cat(&s, " | receive calls %llu, returned 0: %llu", (unsigned long long)d->win_calls, (unsigned long long)d->win_empty);
    so_emit(c, now, tid, 1, "%s", s.b);
    d->win_active = 0; d->win_calls = d->win_empty = d->win_fail = d->win_indiv = d->win_n = d->win_bytes = 0;
}
static void so_win_touch(SoDir *d, uint64_t now) { if (!d->win_active) { d->win_active = 1; d->win_start_us = now; } }
// accounts one message; returns 1 when it must be logged as its own line
static int so_account(SoCtx *c, int dir, int kind, uint32_t size, uint64_t now, uint32_t tid) {
    SoDir *d = &c->dir[dir]; so_flush_window(c, dir, now, tid, 0); so_win_touch(d, now);
    SoKS *q = &d->k[so_kslot(kind)];
    q->n++; q->bytes += size; if (size > q->max) q->max = size; q->wn++; q->wbytes += size; if (size > q->wmax) q->wmax = size;
    d->total_n++; d->total_bytes += size; d->win_n++; d->win_bytes += size;
    if (size > d->max_size) { d->max_size = size; d->max_kind = kind; }
    if (size >= SO_BIG) d->ge64k++; if (size >= 256u * 1024u) d->ge256k++; if (size >= 512u * 1024u) d->ge512k++; if (size >= 1024u * 1024u) d->ge1m++;
    int indiv = size >= SO_BIG || kind < 0 || so_kind_class(kind) == 0 || ++q->logged <= SO_FIRST_N;
    if (indiv) d->win_indiv++;
    return indiv;
}
static void so_first_msg(SoCtx *c, int dir, uint64_t now, uint32_t tid, uint64_t peer, int peer_ok, int kind, int64_t msgno, int has_no) {
    char t[56] = "?"; if (peer_ok) so_tok_u(c, peer, t, sizeof t);
    int *has = dir == SO_TX ? &c->has_ftx : &c->has_frx; uint64_t *us = dir == SO_TX ? &c->first_tx_us : &c->first_rx_us;
    if (!*has) { *has = 1; *us = now; so_emit(c, now, tid, 0, "TIMING first message %s: %s kind=%s(%d)%s%s", dir == SO_TX ? "SENT" : "RECEIVED", t, so_kind_name(kind), kind,
                                               c->has_entered ? "" : " (no LobbyEnter callback seen yet)", ""); if (c->has_entered) so_emit(c, now, tid, 0, "TIMING that is %.1f ms after the first LobbyEnter callback", (double)(now - c->entered_us) / 1000.0); }
    if (peer_ok) { SoUser *u = so_user(c, peer, 1); if (u) {
        if (dir == SO_TX && !u->has_tx) { u->has_tx = 1; u->first_tx_us = now; so_emit(c, now, tid, 0, "TIMING first message to %s: kind=%s(%d)%s", t, so_kind_name(kind), kind, u->has_acc ? "" : " (AcceptSessionWithUser was NOT called for this user before)"); if (u->has_acc) so_emit(c, now, tid, 0, "TIMING that is %.1f ms after AcceptSessionWithUser(%s)", (double)(now - u->acc_us) / 1000.0, t); }
        if (dir == SO_RX && !u->has_rx) { u->has_rx = 1; u->first_rx_us = now; u->first_rx_no = has_no ? msgno : -1;
            so_emit(c, now, tid, 0, "TIMING first message from %s: kind=%s(%d) message_number=%lld%s", t, so_kind_name(kind), kind, (long long)(has_no ? msgno : -1), u->has_acc ? "" : " (AcceptSessionWithUser was NOT called for this user before)");
            if (u->has_acc) so_emit(c, now, tid, 0, "TIMING that is %.1f ms after AcceptSessionWithUser(%s)", (double)(now - u->acc_us) / 1000.0, t); } } }
}
static void so_rtt_add(SoCtx *c, uint64_t us) {
    if (!c->rtt_n || us < c->rtt_min) c->rtt_min = us; if (us > c->rtt_max) c->rtt_max = us;
    c->rtt_n++; c->rtt_sum += us; uint64_t b = us / 10000ull; if (b > 101) b = 101; c->rtt_h[b]++;
}
static uint64_t so_rtt_pct(const SoCtx *c, int pct) {         // upper edge (us) of the 10 ms bucket holding the percentile
    uint64_t need = (c->rtt_n * (uint64_t)pct + 99) / 100, acc = 0; if (!need) need = 1;
    for (int i = 0; i < 102; i++) { acc += c->rtt_h[i]; if (acc >= need) return (uint64_t)(i + 1) * 10000ull; }
    return c->rtt_max;
}
static void so_seal_note(SoCtx *c, int dir, const uint8_t *f, size_t have, uint64_t now) {
    if (!f || have < 17 || f[0] != 3) return;
    int64_t A = (int64_t)so_rd64(f + 1), B = (int64_t)so_rd64(f + 9); int64_t dl = A - B; if (dl < 0 || dl > 100000) return;
    SoSeal *s = &c->seal[dir]; if (!s->have) { s->have = 1; s->dmin = s->dmax = dl; s->b0 = B; s->us0 = now; }
    if (dl < s->dmin) s->dmin = dl; if (dl > s->dmax) s->dmax = dl; s->dsum += dl; s->n++; s->b1 = B; s->us1 = now;
}

// one SendMessageToUser call (result = what Steam returned; head = the first bytes of the payload actually readable, hlen of them)
static void so_ev_send(SoCtx *c, uint64_t now, uint32_t tid, const SoIdent *peer, int peer_read, uint32_t size, int flags, int ch, int result, const uint8_t *head, size_t hlen) {
    int kind = hlen >= 1 ? head[0] : -1;
    int indiv = so_account(c, SO_TX, kind, size, now, tid);
    uint32_t shown = 0; so_code_count(c, result, &shown);
    if (result != 1) c->dir[SO_TX].win_fail++;
    if (kind == 10 && hlen >= 9) { SoPing *p = &c->ping[c->pingpos++ % SO_PINGS]; p->t = so_rd64(head + 1); p->us = now; p->used = 1; }
    so_seal_note(c, SO_TX, head, hlen, now);
    so_first_msg(c, SO_TX, now, tid, peer->id, peer_read && peer->ok, kind, 0, 0);
    int fail = result != 1; if (fail && shown > SO_FAIL_LINES) { if (shown == SO_FAIL_LINES + 1) so_emit(c, now, tid, 0, "SEND further failing sends with result %d are only counted (see STATS)", result); fail = 0; if (!indiv) return; }
    if (!indiv && !fail) return;
    char t[64], hx[160]; so_ident_str(c, peer, peer_read, t, sizeof t); so_hex(c, hx, sizeof hx, head, hlen, so_head_len(kind, hlen));
    SoBuf s; s.n = 0; so_cat(&s, "SEND to=%s size=%u flags=0x%x ch=%d result=%d kind=%s(%d)", t, (unsigned)size, (unsigned)flags, ch, result, kind >= 0 ? so_kind_name(kind) : "none", kind);
    if (kind == 1 && hlen >= 17) so_cat(&s, " name_len=%u", (unsigned)so_rd32(head + 13));
    so_cat(&s, " head=%s%s", hx, kind == 1 ? " (name bytes withheld)" : kind == 18 ? " (note text withheld)" : "");
    if (result != 1) so_cat(&s, " NON-SUCCESS"); if (size >= SO_BIG) so_cat(&s, " BIG size=%u%s", (unsigned)size, size > 512u * 1024u ? " >512KiB" : ""); if (size > SO_PROTOCOL_CAP) so_cat(&s, " >game-limit");
    so_emit(c, now, tid, 0, "%s", s.b);
}
// one ReceiveMessagesOnChannel call
static void so_ev_recvcall(SoCtx *c, uint64_t now, uint32_t tid, int ch, int maxreq, int n) {
    SoDir *d = &c->dir[SO_RX]; so_flush_window(c, SO_RX, now, tid, 0); so_win_touch(d, now);
    d->calls++; d->win_calls++; if (n <= 0) { d->empty++; d->win_empty++; }
    if (n < 0) so_emit(c, now, tid, 0, "RECVCALL ch=%d max=%d returned %d (negative)", ch, maxreq, n);
    if (n > 1 || (n == 1 && maxreq != 1)) so_emit(c, now, tid, 0, "RECVCALL ch=%d max=%d returned %d", ch, maxreq, n);
}
// one message returned by ReceiveMessagesOnChannel. size = m_cbSize, head = first payload bytes (hlen readable), mx = the struct's extra fields
static void so_ev_recvmsg(SoCtx *c, uint64_t now, uint32_t tid, int ch, int maxreq, int n, int index, const SoIdent *peer, int peer_read, int32_t size, const uint8_t *head, size_t hlen, const SoMsgX *mx) {
    uint32_t usz = size < 0 ? 0u : (uint32_t)size; int kind = hlen >= 1 && size > 0 ? head[0] : -1;
    int indiv = so_account(c, SO_RX, kind, usz, now, tid);
    so_win_touch(&c->dir[SO_RX], now);
    if (kind == 11 && hlen >= 9) { uint64_t t = so_rd64(head + 1); int hit = 0;
        for (int i = 0; i < SO_PINGS; i++) if (c->ping[i].used && c->ping[i].t == t) { so_rtt_add(c, now - c->ping[i].us); c->ping[i].used = 0; hit = 1; break; }
        if (!hit) c->ping_nomatch++; }
    so_seal_note(c, SO_RX, head, hlen, now);
    int has_no = mx && mx->have;
    so_first_msg(c, SO_RX, now, tid, peer->id, peer_read && peer->ok, kind, has_no ? mx->msgno : 0, has_no);
    if (mx && mx->full) { c->layout_msgs++; if (mx->chan == ch) c->layout_chan_ok++; else c->layout_chan_bad++; }
    if (has_no) { if (c->last_msgno[1] && mx->msgno != c->last_msgno[1] + 1) c->msgno_jumps++; c->last_msgno[1] = mx->msgno; if (!c->has_rx_ts) { c->has_rx_ts = 1; c->rx_ts_first = mx->ts_us; } }
    if (!indiv) return;
    char t[64], hx[160]; so_ident_str(c, peer, peer_read, t, sizeof t); so_hex(c, hx, sizeof hx, head, hlen, so_head_len(kind, hlen));
    SoBuf s; s.n = 0; so_cat(&s, "RECV ch=%d max=%d n=%d i=%d from=%s size=%d kind=%s(%d)", ch, maxreq, n, index, t, (int)size, kind >= 0 ? so_kind_name(kind) : "none", kind);
    if (kind == 1 && hlen >= 17) so_cat(&s, " name_len=%u", (unsigned)so_rd32(head + 13));
    if (mx && mx->have) so_cat(&s, " msg_no=%lld rx_t=+%lldus", (long long)mx->msgno, (long long)(mx->ts_us - c->rx_ts_first));
    if (mx && mx->full) so_cat(&s, " msg_ch=%d msg_flags=0x%x", (int)mx->chan, (unsigned)mx->flags);
    so_cat(&s, " head=%s%s", hx, kind == 1 ? " (name bytes withheld)" : kind == 18 ? " (note text withheld)" : "");
    if (usz >= SO_BIG) so_cat(&s, " BIG size=%u%s", (unsigned)usz, usz > 512u * 1024u ? " >512KiB" : ""); if (usz > SO_PROTOCOL_CAP) so_cat(&s, " >game-limit(the game drops it)"); if (size < 0) so_cat(&s, " NEGATIVE-SIZE");
    so_emit(c, now, tid, 0, "%s", s.b);
}

// ---- statistics: every 60 s and at exit ----
static void so_dir_stats(SoCtx *c, int dir, uint64_t now, uint32_t tid, const char *lab) {
    SoDir *d = &c->dir[dir]; SoBuf s; s.n = 0;
    so_cat(&s, "STATS %s: %llu msgs, %llu B, largest %llu B (%s)", lab, (unsigned long long)d->total_n, (unsigned long long)d->total_bytes, (unsigned long long)d->max_size, d->total_n ? (d->max_kind >= 0 ? so_kind_name(d->max_kind) : "none") : "-");
    so_emit(c, now, tid, 1, "%s", s.b);
    s.n = 0; so_cat(&s, "STATS %s per kind:", lab);
    for (int k = 0; k < SO_NKIND; k++) { SoKS *q = &d->k[k]; if (!q->n) continue; so_cat(&s, " %s n=%llu B=%llu max=%llu;", k < SO_NKIND - 1 ? so_kind_name(k) : "other", (unsigned long long)q->n, (unsigned long long)q->bytes, (unsigned long long)q->max); }
    so_emit(c, now, tid, 1, "%s", s.b);
    so_emit(c, now, tid, 1, "STATS %s sizes: >=64KiB %llu, >=256KiB %llu, >=512KiB %llu, >=1MiB %llu (the game accepts up to 0x100040 = 1MiB+64; Steam's own send limit is recalled as 512KiB)", lab, (unsigned long long)d->ge64k, (unsigned long long)d->ge256k, (unsigned long long)d->ge512k, (unsigned long long)d->ge1m);
}
static void so_stats(SoCtx *c, uint64_t now, uint32_t tid, int final) {
    so_flush_window(c, SO_TX, now, tid, 1); so_flush_window(c, SO_RX, now, tid, 1);
    uint64_t t = now - (now < c->t0_us ? now : c->t0_us);
    so_emit(c, now, tid, 1, "STATS ---- %s at %llu s ----", final ? "FINAL" : "periodic", (unsigned long long)(t / 1000000ull));
    so_dir_stats(c, SO_TX, now, tid, "tx (game -> Steam)"); so_dir_stats(c, SO_RX, now, tid, "rx (Steam -> game)");
    SoBuf s; s.n = 0; so_cat(&s, "STATS send results:"); for (int i = 0; i < c->ncodes; i++) so_cat(&s, " %d=%llu", (int)c->code[i], (unsigned long long)c->codecnt[i]); if (!c->ncodes) so_cat(&s, " (no sends)");
    so_cat(&s, " (1 = success)"); so_emit(c, now, tid, 1, "%s", s.b);
    so_emit(c, now, tid, 1, "STATS receive calls: %llu, returned 0: %llu; message_number jumps (gaps, rx): %llu", (unsigned long long)c->dir[SO_RX].calls, (unsigned long long)c->dir[SO_RX].empty, (unsigned long long)c->msgno_jumps);
    so_emit(c, now, tid, 1, "STATS message struct layout self-check: channel field equal to the requested channel in %llu of %llu messages (field offsets recalled; a mismatch means do not trust msg_flags / msg_no)", (unsigned long long)c->layout_chan_ok, (unsigned long long)c->layout_msgs);
    if (c->rtt_n) so_emit(c, now, tid, 1, "STATS ping->pong round trip (game-level, frame to frame): n=%llu min=%.1f avg=%.1f max=%.1f ms, p50<=%.0f ms, p95<=%.0f ms (10 ms buckets); pongs without a matching ping: %llu",
        (unsigned long long)c->rtt_n, c->rtt_min / 1000.0, (double)c->rtt_sum / (double)c->rtt_n / 1000.0, c->rtt_max / 1000.0, so_rtt_pct(c, 50) / 1000.0, so_rtt_pct(c, 95) / 1000.0, (unsigned long long)c->ping_nomatch);
    else so_emit(c, now, tid, 1, "STATS ping->pong round trip: no matching Ping/Pong pair seen (pongs without ping: %llu)", (unsigned long long)c->ping_nomatch);
    for (int dir = 0; dir < 2; dir++) { SoSeal *q = &c->seal[dir]; if (!q->have) continue;
        double secs = q->us1 > q->us0 ? (double)(q->us1 - q->us0) / 1e6 : 0;
        so_emit(c, now, tid, 1, "STATS Seal %s: n=%llu sealed-ahead (A-B, ticks = the game's input delay when tx) min=%lld avg=%.1f max=%lld; current tick advanced %lld in %.1f s (%.1f ticks/s)", dir == SO_TX ? "tx" : "rx", (unsigned long long)q->n,
               (long long)q->dmin, q->n ? (double)q->dsum / (double)q->n : 0.0, (long long)q->dmax, (long long)(q->b1 - q->b0), secs, secs > 0 ? (double)(q->b1 - q->b0) / secs : 0.0); }
    { SoBuf q; q.n = 0; so_cat(&q, "STATS timing (ms since start):");
      if (c->has_created) so_cat(&q, " lobby_created=%.1f", (double)(c->created_us - c->t0_us) / 1000.0); else so_cat(&q, " lobby_created=-");
      if (c->has_entered) so_cat(&q, " first_LobbyEnter=%.1f", (double)(c->entered_us - c->t0_us) / 1000.0); else so_cat(&q, " first_LobbyEnter=-");
      if (c->has_ftx) so_cat(&q, " first_message_sent=%.1f", (double)(c->first_tx_us - c->t0_us) / 1000.0); else so_cat(&q, " first_message_sent=-");
      if (c->has_frx) so_cat(&q, " first_message_received=%.1f", (double)(c->first_rx_us - c->t0_us) / 1000.0); else so_cat(&q, " first_message_received=-");
      so_emit(c, now, tid, 1, "%s", q.b); }
    for (int i = 0; i < c->nusers; i++) { SoUser *u = &c->user[i]; char tk[56]; so_tok_u(c, u->id, tk, sizeof tk); SoBuf q; q.n = 0; so_cat(&q, "STATS user %s:", tk);
        if (u->has_req) so_cat(&q, " session_request@%.1fms", (double)(u->req_us - c->t0_us) / 1000.0); if (u->has_acc) so_cat(&q, " accept@%.1fms", (double)(u->acc_us - c->t0_us) / 1000.0);
        if (u->has_req && u->has_acc) so_cat(&q, " (request->accept %.1f ms)", (double)(u->acc_us - u->req_us) / 1000.0);
        if (u->has_tx) so_cat(&q, " first_tx@%.1fms", (double)(u->first_tx_us - c->t0_us) / 1000.0); if (u->has_rx) so_cat(&q, " first_rx@%.1fms(msg_no=%lld)", (double)(u->first_rx_us - c->t0_us) / 1000.0, (long long)u->first_rx_no);
        if (c->has_entered && u->has_tx) so_cat(&q, " entered->first_tx %.1f ms", (double)((int64_t)(u->first_tx_us - c->entered_us)) / 1000.0); if (c->has_entered && u->has_rx) so_cat(&q, " entered->first_rx %.1f ms", (double)((int64_t)(u->first_rx_us - c->entered_us)) / 1000.0);
        so_emit(c, now, tid, 1, "%s", q.b); }
    { SoBuf q; q.n = 0; so_cat(&q, "STATS callbacks pulled by the game (id=count):"); for (int i = 0; i < c->ncb; i++) so_cat(&q, " %d=%llu", c->cbid[i], (unsigned long long)c->cbn[i]); if (c->cb_other) so_cat(&q, " other=%llu", (unsigned long long)c->cb_other); so_emit(c, now, tid, 1, "%s", q.b); }
    so_emit(c, now, tid, 1, "STATS pump: Init=%llu RunFrame=%llu GetNextCallback=%llu (returned true %llu) FreeLastCallback=%llu GetAPICallResult=%llu; lobby calls=%llu config calls=%llu; events not logged (observer busy on another thread)=%llu",
        (unsigned long long)c->pump_init, (unsigned long long)c->pump_runframe, (unsigned long long)c->pump_getnext, (unsigned long long)c->pump_getnext_true, (unsigned long long)c->pump_free, (unsigned long long)c->pump_apires,
        (unsigned long long)c->lobby_calls, (unsigned long long)c->cfg_calls, (unsigned long long)c->dropped);
    c->next_stats_us = now + 60ull * 1000000ull;
}
static void so_tick(SoCtx *c, uint64_t now, uint32_t tid) {
    so_flush_window(c, SO_TX, now, tid, 0); so_flush_window(c, SO_RX, now, tid, 0);
    if (now >= c->next_stats_us) so_stats(c, now, tid, 0);
}
#endif
