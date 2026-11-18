// tests_s13.inc (stage 13): unit tests of steamobs.h (role = steam-observe, pure parts) and of the role setting. Included at the end of test.c.
#include "../mod/steamobs.h"
#include <windows.h>

static char s13b[1 << 26]; static size_t s13n; static int s13_lines, s13_force_lines;
static void s13_sink(void *ud, const char *l, int n, int force) { (void)ud; if (s13n + (size_t)n + 1 < sizeof s13b) { memcpy(s13b + s13n, l, (size_t)n); s13n += (size_t)n; s13b[s13n] = 0; } s13_lines++; if (force) s13_force_lines++; if (n < 2 || l[n - 1] != '\n') { fails++; printf("FAIL: observer line without newline\n"); } }
static void s13_reset(SoCtx *c) { s13n = 0; s13b[0] = 0; s13_lines = s13_force_lines = 0; so_init(c, s13_sink, NULL, 1000000ull); }
static int s13_cnt(const char *s) { int k = 0; size_t L = strlen(s); for (const char *p = s13b; (p = strstr(p, s)); p += L) k++; return k; }
static int s13_has(const char *s) { return s13_cnt(s) > 0; }
static const char *s13_line(const char *needle, char *out, size_t cap) { const char *p = strstr(s13b, needle); out[0] = 0; if (!p) return out; const char *e = strchr(p, '\n'); size_t L = e ? (size_t)(e - p) : strlen(p); if (L >= cap) L = cap - 1; memcpy(out, p, L); out[L] = 0; return out; }
#define T0 1000000ull
#define MS(x) (T0 + (uint64_t)((x) * 1000.0))
static const uint64_t S_ME = 0x0110000100000000ull + 1234567u, S_FR = 0x0110000100000000ull + 9876543u, S_FR2 = 0x0110000100000000ull + 5550001u, S_LOB = 0x0186000000000000ull + 0x00ABCDEFu;
static int s13_leaks(uint64_t id) {      // does the log text contain this id in decimal, hex (either case) or as its 8 little-endian bytes in hex ("aa bb ...")?
    char a[64]; int bad = 0;
    snprintf(a, sizeof a, "%llu", (unsigned long long)id); if (strstr(s13b, a)) bad = 1;
    snprintf(a, sizeof a, "%llx", (unsigned long long)id); if (strstr(s13b, a)) bad = 1;
    snprintf(a, sizeof a, "%llX", (unsigned long long)id); if (strstr(s13b, a)) bad = 1;
    char h[40]; int k = 0; for (int i = 0; i < 8; i++) k += snprintf(h + k, sizeof h - (size_t)k, "%s%02x", i ? " " : "", (unsigned)((id >> (8 * i)) & 0xFF)); if (strstr(s13b, h)) bad = 1;
    return bad;
}
static void s13_w32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void s13_w64(uint8_t *p, uint64_t v) { s13_w32(p, (uint32_t)v); s13_w32(p + 4, (uint32_t)(v >> 32)); }
static void s13_ident(uint8_t *p, uint64_t id) { memset(p, 0, 136); s13_w32(p, 16); s13_w32(p + 4, 8); s13_w64(p + 8, id); }
static void s13_fr_seal(uint8_t *f, int64_t A, int64_t B) { f[0] = 3; s13_w64(f + 1, (uint64_t)A); s13_w64(f + 9, (uint64_t)B); }
static void s13_send(SoCtx *c, uint64_t now, uint64_t peer, uint32_t size, int kind, int result, const uint8_t *body) {
    uint8_t id[136]; s13_ident(id, peer); uint8_t h[24]; memset(h, 0xAB, sizeof h); h[0] = (uint8_t)kind; if (body) memcpy(h, body, 24); SoIdent in; so_ident(id, 136, &in);
    size_t hl = size < 24 ? size : 24; if (hl < 1) hl = 1; so_ev_send(c, now, 7, &in, 1, size, 0x28, 0, result, h, hl);
}
static void s13_recv(SoCtx *c, uint64_t now, uint64_t peer, int32_t size, int kind, const uint8_t *body, int64_t msgno, int chan) {
    uint8_t id[136]; s13_ident(id, peer); uint8_t h[24]; memset(h, 0xCD, sizeof h); h[0] = (uint8_t)kind; if (body) memcpy(h, body, 24); SoIdent in; so_ident(id, 136, &in);
    uint8_t ms[216]; memset(ms, 0, sizeof ms); s13_w64(ms + 0xa0, 5000000ull + now); s13_w64(ms + 0xa8, (uint64_t)msgno); s13_w32(ms + 0xc0, (uint32_t)chan); s13_w32(ms + 0xc4, 8); SoMsgX mx; so_msgx(ms, sizeof ms, &mx);
    size_t hl = size < 24 ? (size_t)(size < 0 ? 0 : size) : 24; so_ev_recvmsg(c, now, 9, 0, 1, 1, 0, &in, 1, size, h, hl, &mx);
}

static const char *s13_env_role; static int s13_env(const char *n, char *o, size_t cap) { if (!strcmp(n, "ZAR_ROLE") && s13_env_role) { snprintf(o, cap, "%s", s13_env_role); return 1; } return 0; }
static void t_s13a_role(void) {
    Cfg c; s13_env_role = NULL; modcfg_load(&c, NULL, s13_env, NULL, 0); CHECK(c.role_id == ROLE_OFF && c.role_known, "default role must stay off");
    modcfg_load(&c, "role = steam-observe\r\n", s13_env, NULL, 0); CHECK(c.role_id == ROLE_STEAM_OBSERVE && c.role_known, "ini role = steam-observe");
    s13_env_role = "STEAM-OBSERVE"; modcfg_load(&c, "role = off\n", s13_env, NULL, 0); CHECK(c.role_id == ROLE_STEAM_OBSERVE, "ZAR_ROLE=steam-observe (case-insensitive, environment beats the ini)");
    s13_env_role = "steam_observe"; modcfg_load(&c, NULL, s13_env, NULL, 0); CHECK(c.role_id == ROLE_STEAM_OBSERVE, "underscore spelling");
    s13_env_role = "steam-observer"; modcfg_load(&c, NULL, s13_env, NULL, 0); CHECK(c.role_id == ROLE_OFF && !c.role_known, "a near miss is treated as off");
    s13_env_role = "host"; modcfg_load(&c, NULL, s13_env, NULL, 0); CHECK(c.role_id == ROLE_HOST, "host unchanged");
    s13_env_role = "guest"; modcfg_load(&c, NULL, s13_env, NULL, 0); CHECK(c.role_id == ROLE_GUEST, "guest unchanged");
    s13_env_role = "passive"; modcfg_load(&c, NULL, s13_env, NULL, 0); CHECK(c.role_id == ROLE_PASSIVE, "passive unchanged");
    s13_env_role = "off"; modcfg_load(&c, NULL, s13_env, NULL, 0); CHECK(c.role_id == ROLE_OFF, "off unchanged");
    char suf[100]; CHECK(args_suffix(ROLE_STEAM_OBSERVE, "h", 27015, "x.exe", suf, sizeof suf) == 0 && !suf[0], "steam-observe supplies NO command-line arguments");
    s13_env_role = NULL;
}
static void t_s13b_tokens(void) {
    SoCtx c; s13_reset(&c); char a[64], b[64], d[64], e[64];
    so_tok_u(&c, S_ME, a, sizeof a); so_tok_u(&c, S_FR, b, sizeof b); so_tok_l(&c, S_LOB, d, sizeof d); so_tok_u(&c, S_ME, e, sizeof e);
    CHECK(!strcmp(a, "user#1") && !strcmp(b, "user#2") && !strcmp(d, "lobby#1") && !strcmp(e, "user#1"), "token numbering is by first appearance and stable (%s %s %s %s)", a, b, d, e);
    so_tok_u(&c, 0, a, sizeof a); CHECK(!strcmp(a, "none"), "id 0 = none");
    so_ev_self(&c, MS(1), 1, S_ME); so_tok_u(&c, S_ME, a, sizeof a); CHECK(!strcmp(a, "user#1(self)"), "self mark: %s", a);
    so_ev_getowner(&c, MS(2), 1, S_LOB, S_FR); so_tok_u(&c, S_FR, a, sizeof a); CHECK(!strcmp(a, "user#2(lobby-owner)"), "owner mark: %s", a);
    so_ev_getowner(&c, MS(3), 1, S_LOB, S_ME); so_tok_u(&c, S_ME, a, sizeof a); CHECK(!strcmp(a, "user#1(self,lobby-owner)"), "self and owner: %s", a);
    CHECK(!s13_leaks(S_ME) && !s13_leaks(S_FR) && !s13_leaks(S_LOB), "tokens / self / owner lines contain no raw id");
    char many[64]; SoCtx c2; s13_reset(&c2); for (int i = 0; i < 200; i++) so_tok_u(&c2, 0x0110000100000000ull + 1000u + (uint64_t)i, many, sizeof many); CHECK(!strcmp(many, "user#?"), "table overflow is bounded: %s", many);
    CHECK(c2.nids == SO_MAXIDS, "ids table capped at %d", SO_MAXIDS);
    // lobby and user counters are separate
    SoCtx c3; s13_reset(&c3); so_tok_l(&c3, S_LOB, a, sizeof a); so_tok_u(&c3, S_ME, b, sizeof b); CHECK(!strcmp(a, "lobby#1") && !strcmp(b, "user#1"), "separate counters");
}
static void t_s13c_hex(void) {
    SoCtx c; s13_reset(&c); char o[400]; uint8_t p[40]; for (int i = 0; i < 40; i++) p[i] = (uint8_t)(0x10 + i);
    so_hex(&c, o, sizeof o, p, 6, 32); CHECK(!strcmp(o, "10 11 12 13 14 15"), "plain hex: %s", o);
    so_hex(&c, o, sizeof o, p, 40, 4); CHECK(!strcmp(o, "10 11 12 13"), "maxn limits the output: %s", o);
    memcpy(p + 3, &S_FR, 8); so_hex(&c, o, sizeof o, p, 24, 24); CHECK(!strncmp(o, "10 11 12 <user#1> ", 18) && strstr(o, "1e"), "id window at offset 3 masked: %s", o);
    { char h[40]; int k = 0; for (int i = 0; i < 8; i++) k += snprintf(h + k, sizeof h - (size_t)k, "%s%02x", i ? " " : "", (unsigned)(((S_FR) >> (8 * i)) & 0xFF)); CHECK(!strstr(o, h), "raw id bytes absent"); }
    for (int i = 0; i < 40; i++) p[i] = (uint8_t)(0x10 + i); memcpy(p + 28, &S_FR2, 8);       // straddles the 32-byte print limit: must be masked as a whole, not half printed
    so_hex(&c, o, sizeof o, p, 40, 32); { char h[40]; int k = 0; for (int i = 0; i < 4; i++) k += snprintf(h + k, sizeof h - (size_t)k, "%s%02x", i ? " " : "", (unsigned)(((S_FR2) >> (8 * i)) & 0xFF)); CHECK(!strstr(o, h) && strstr(o, "<user#"), "id straddling the limit masked whole: %s", o); }
    for (int i = 0; i < 40; i++) p[i] = (uint8_t)(0x10 + i); memcpy(p + 5, &S_LOB, 8); so_hex(&c, o, sizeof o, p, 24, 24); CHECK(strstr(o, "<lobby#1>"), "a lobby id is tokenised as lobby: %s", o);
    { uint8_t q[16] = { 1, 2, 'A', 'l', 'i', 'c', 'e', 0, 'a', 'b', 'c', 'd', 9, 'x', 'y', 'z' }; so_hex(&c, o, sizeof o, q, 16, 16); CHECK(!strcmp(o, "01 02 <text:5> 00 61 62 63 64 09 78 79 7a"), "text runs of 5+ printable characters are masked, shorter ones are not: %s", o); so_hex(&c, o, sizeof o, q, 16, 6); CHECK(!strcmp(o, "01 02 <text:4>") , "a run cut by the print limit is still masked: %s", o); }
    so_hex(&c, o, sizeof o, NULL, 5, 8); CHECK(o[0] == 0, "NULL input"); so_hex(&c, o, 1, p, 20, 20); CHECK(o[0] == 0, "cap 1");
    for (size_t cap = 2; cap < 20; cap++) { char t[32]; memset(t, 'x', sizeof t); so_hex(&c, t, cap, p, 20, 20); CHECK(strlen(t) < cap, "so_hex never writes past cap %zu", cap); }
}
static void t_s13d_callbacks(void) {
    SoCtx c; s13_reset(&c); uint8_t b[700]; char l[400];
    memset(b, 0, sizeof b); s13_w32(b, 1); s13_w64(b + 8, S_LOB);                       // LobbyCreated
    so_decode_callback(&c, MS(10), 3, 513, b, 16, 16); CHECK(s13_has("CB id=513 LobbyCreated size=16 result=1 lobby=lobby#1"), "513: %s", s13b);
    memset(b, 0, sizeof b); s13_w64(b, S_LOB); s13_w32(b + 8, 0x3); b[12] = 0; s13_w32(b + 0x10, 1);          // LobbyEnter
    so_decode_callback(&c, MS(20), 3, 504, b, 20, 20); s13_line("CB id=504", l, sizeof l); CHECK(strstr(l, "lobby=lobby#1") && strstr(l, "response=1") && strstr(l, "locked=0") && strstr(l, "chat_permissions=0x3"), "504: %s", l);
    CHECK(c.has_entered && c.entered_us == MS(20), "entered time recorded");
    memset(b, 0, sizeof b); s13_w64(b, S_LOB); s13_w64(b + 8, S_FR);                                            // GameLobbyJoinRequested
    so_decode_callback(&c, MS(30), 3, 333, b, 16, 16); s13_line("CB id=333", l, sizeof l); CHECK(strstr(l, "lobby=lobby#1") && strstr(l, "friend=user#1"), "333: %s", l);
    memset(b, 0, sizeof b); s13_w64(b, S_LOB); s13_w64(b + 8, S_FR); s13_w64(b + 16, S_FR2); s13_w32(b + 0x18, 1);   // LobbyChatUpdate entered
    so_decode_callback(&c, MS(40), 3, 506, b, 28, 28); s13_line("CB id=506", l, sizeof l); CHECK(strstr(l, "user_changed=user#1") && strstr(l, "making_change=user#2") && strstr(l, "state_flags=0x1(entered)"), "506: %s", l);
    s13_w32(b + 0x18, 2 | 4); so_decode_callback(&c, MS(41), 3, 506, b, 28, 28); CHECK(s13_has("state_flags=0x6(left|disconnected)"), "506 left|disconnected");
    s13_w32(b + 0x18, 8 | 16 | 0x40); so_decode_callback(&c, MS(42), 3, 506, b, 28, 28); CHECK(s13_has("state_flags=0x58(kicked|banned|other)"), "506 kicked|banned|other");
    memset(b, 0, sizeof b); s13_ident(b, S_FR);                                                                  // SessionRequest
    so_decode_callback(&c, MS(50), 3, 1251, b, 136, 136); s13_line("CB id=1251", l, sizeof l); CHECK(strstr(l, "remote=user#1"), "1251: %s", l);
    memset(b, 0, sizeof b); s13_ident(b, S_FR); s13_w32(b + 0xb0, 4); s13_w32(b + 0xb4, 5003); memcpy(b + 0xb8, "Closed by peer 192.168.1.77 code 4711", 38); memset(b + 148, 0xEE, 18); // SessionFailed (the address field is full of 0xEE)
    so_decode_callback(&c, MS(60), 3, 1252, b, 696, 696); s13_line("CB id=1252", l, sizeof l);
    CHECK(strstr(l, "remote=user#1") && strstr(l, "state=4 end_reason=5003") && strstr(l, "end_debug=\"Closed by peer ###.###.#.## code ####\""), "1252: %s", l);
    CHECK(!s13_has("ee ee") && !s13_has("192.168"), "the connection-info address is never read or logged");
    memset(b, 0, sizeof b); s13_w64(b, 0x123456789ull); s13_w32(b + 8, 513); s13_w32(b + 12, 16);                   // SteamAPICallCompleted
    so_decode_callback(&c, MS(70), 3, 703, b, 16, 16); s13_line("CB id=703", l, sizeof l); CHECK(strstr(l, "api_call=0x123456789") && strstr(l, "completed_callback_id=513") && strstr(l, "completed_size=16"), "703: %s", l);
    for (int i = 0; i < 40; i++) so_decode_callback(&c, MS(71 + i), 3, 703, b, 12, 16); CHECK(s13_cnt("CB id=703") == 30, "703 logged individually only 30 times (%d)", s13_cnt("CB id=703"));
    // unknown ids: first 5 individually (id, size, first 32 bytes), then counted
    for (int i = 0; i < 40; i++) b[i] = (uint8_t)i; memcpy(b + 8, &S_FR, 8);
    for (int i = 0; i < 9; i++) so_decode_callback(&c, MS(200 + i), 3, 304, b, 100, 100);
    CHECK(s13_cnt("CB id=304 size=100 unknown first32=") == SO_CB_FIRST, "unknown id logged %d times (%d)", SO_CB_FIRST, s13_cnt("CB id=304 size=100 unknown"));
    s13_line("CB id=304", l, sizeof l); CHECK(strstr(l, "first32=00 01 02 03 04 05 06 07 <user#") && strstr(l, "> 10 11 12 13 14 15 16 17 18 19 1a 1b 1c 1d 1e 1f"), "unknown id: size, first 32 bytes, id masked: %s", l);
    CHECK(c.cbn[so_cb_slot(&c, 304)] == 9, "all 9 counted");
    CHECK(!s13_leaks(S_FR) && !s13_leaks(S_FR2) && !s13_leaks(S_LOB), "decoded callbacks leak no id");
    // short / odd inputs
    SoCtx c2; s13_reset(&c2);
    so_decode_callback(&c2, MS(1), 3, 513, b, 8, 8); so_decode_callback(&c2, MS(1), 3, 504, b, 12, 12); so_decode_callback(&c2, MS(1), 3, 506, b, 24, 24); so_decode_callback(&c2, MS(1), 3, 333, b, 15, 15);
    so_decode_callback(&c2, MS(1), 3, 1251, b, 5, 5); so_decode_callback(&c2, MS(1), 3, 1252, b, 100, 100); so_decode_callback(&c2, MS(1), 3, 703, b, 4, 4);
    so_decode_callback(&c2, MS(1), 3, 513, NULL, 16, 0); so_decode_callback(&c2, MS(1), 3, 504, b, -5, 20); so_decode_callback(&c2, MS(1), 3, 999, b, 2000000000, 10); so_decode_callback(&c2, MS(1), 3, 999, NULL, 50, 0);
    CHECK(s13_cnt("(short:") >= 6, "short blocks reported (%d)", s13_cnt("(short:"));
    SoCtx c3; s13_reset(&c3); memset(b, 0, sizeof b); s13_w64(b, S_LOB); s13_w32(b + 0x10, 2);                                      // LobbyEnter failure response
    so_decode_callback(&c3, MS(5), 3, 504, b, 20, 20); CHECK(s13_has("response=2 (1 = success)"), "enter failure code shown");
}
static void t_s13e_calls(void) {
    SoCtx c; s13_reset(&c); char l[400];
    so_ev_init(&c, MS(1), 1, 0); so_ev_pump(&c, MS(2), 1, 0, 0); so_ev_pump(&c, MS(3), 1, 1, 0); so_ev_pump(&c, MS(4), 1, 1, 0); so_ev_pump(&c, MS(5), 1, 2, 0); so_ev_pump(&c, MS(6), 1, 2, 1); so_ev_pump(&c, MS(7), 1, 3, 0);
    CHECK(s13_has("PUMP ManualDispatch_Init called") && s13_cnt("PUMP first ManualDispatch_RunFrame") == 1 && s13_cnt("PUMP first GetNextCallback") == 1 && c.pump_runframe == 2 && c.pump_getnext == 2 && c.pump_getnext_true == 1 && c.pump_free == 1, "pump counters");
    so_ev_createlobby(&c, MS(10), 1, 1, 2, 0xABCDull); s13_line("LOBBY CreateLobby", l, sizeof l); CHECK(strstr(l, "type=1(friends-only") && strstr(l, "max_members=2") && strstr(l, "api_call=0xabcd"), "CreateLobby: %s", l);
    so_ev_joinlobby(&c, MS(11), 1, S_LOB, 0x55); so_ev_leavelobby(&c, MS(12), 1, S_LOB); so_ev_getowner(&c, MS(13), 1, S_LOB, S_FR); so_ev_numembers(&c, MS(14), 1, S_LOB, 2); so_ev_memberbyidx(&c, MS(15), 1, S_LOB, 1, S_FR2); so_ev_invite(&c, MS(16), 1, S_LOB);
    CHECK(s13_has("LOBBY JoinLobby lobby=lobby#1 -> api_call=0x55") && s13_has("LOBBY LeaveLobby lobby=lobby#1") && s13_has("LOBBY GetLobbyOwner lobby=lobby#1 -> user#1(lobby-owner) (marked lobby-owner from now on)") && s13_has("LOBBY GetNumLobbyMembers lobby=lobby#1 -> 2")
          && s13_has("LOBBY GetLobbyMemberByIndex lobby=lobby#1 index=1 -> user#2") && s13_has("LOBBY ActivateGameOverlayInviteDialog lobby=lobby#1"), "lobby call lines:\n%s", s13b);
    so_ev_createlobby(&c, MS(17), 1, 99, -3, S_ME); CHECK(s13_has("api_call=<masked>") && s13_has("type=99(?"), "a call handle that looks like an id is masked");
    SoIdent in; uint8_t id[136]; s13_ident(id, S_FR); so_ident(id, 136, &in);
    so_ev_accept(&c, MS(20), 1, &in, 1, 1); CHECK(s13_has("NET AcceptSessionWithUser user=user#1(lobby-owner) -> 1 (no session request callback seen for this user)"), "accept without request: %s", s13b);
    so_ev_close(&c, MS(21), 1, &in, 1, 0); CHECK(s13_has("NET CloseSessionWithUser user=user#1(lobby-owner) -> 0"), "close");
    so_ev_config(&c, MS(22), 1, 10, 0x100000, 1); so_ev_config(&c, MS(22), 1, 11, 0x100000, 1); so_ev_config(&c, MS(22), 1, 12, -1, 0);
    CHECK(s13_has("CFG SetGlobalConfigValueInt32 value=10(SendRateMin, enum name recalled) int_value=1048576 (0x100000) -> 1") && s13_has("value=11(SendRateMax") && s13_has("value=12(NagleTime, enum name recalled) int_value=-1 (0xffffffff) -> 0"), "config lines:\n%s", s13b);
    s13_ident(id, 0); s13_w32(id, 4); s13_w32(id + 4, 16); so_ident(id, 136, &in); so_ev_accept(&c, MS(23), 1, &in, 1, 0); CHECK(s13_has("user=identity(type=4,size=16) -> 0"), "non-SteamID identity shown by type and size only");
    so_ev_accept(&c, MS(24), 1, &in, 0, 0); CHECK(s13_has("user=unreadable"), "unreadable identity");
    CHECK(!s13_leaks(S_ME) && !s13_leaks(S_FR) && !s13_leaks(S_FR2) && !s13_leaks(S_LOB), "call lines leak no id");
    so_ev_apicallresult(&c, MS(30), 1, 0xABCD, 513, 16, 1, 1, 0, (const uint8_t *)memcpy((uint8_t[16]){0}, &(uint64_t[2]){ 1, S_LOB }, 16), 16);
    CHECK(s13_has("PUMP GetAPICallResult api_call=0xabcd expected_id=513 size=16 -> 1 failed=0 LobbyCreated result=1 lobby=lobby#1") && c.has_created, "api call result: %s", s13b);
    for (int i = 0; i < 30; i++) so_ev_apicallresult(&c, MS(31 + i), 1, 0x77, 700, 8, 0, 0, 0, NULL, 0); CHECK(s13_cnt("expected_id=700") == 20, "other api call results capped at 20 lines (%d)", s13_cnt("expected_id=700"));
}
static void t_s13f_rate(void) {
    SoCtx c; s13_reset(&c); uint8_t f[24]; s13_fr_seal(f, 100, 94);
    for (int i = 0; i < 1000; i++) s13_send(&c, MS(1000 + i * 0.4), S_FR, 17, 3, 1, f);                         // 1000 Seals within 400 ms
    CHECK(s13_cnt("SEND to=user#1 size=17 flags=0x28 ch=0 result=1 kind=Seal(3)") == SO_FIRST_N, "only the first %d Seals logged individually (%d)", SO_FIRST_N, s13_cnt("kind=Seal(3)"));
    CHECK(!s13_has("SUM tx"), "no summary before the second is over");
    s13_send(&c, MS(2100), S_FR, 17, 3, 1, f);
    char l[800]; s13_line("SUM tx", l, sizeof l); CHECK(strstr(l, "Seal 1000x/17000B max17;") && strstr(l, "all kinds 1000x/17000B, individually logged 5") && strstr(l, "send results other than success: 0"), "SUM tx: %s", l);
    CHECK(s13_cnt("SUM tx") == 1, "one summary line");
    // second window: Hash + Cursor + Cmd + Ping + Pong, other kinds not in the summary
    for (int i = 0; i < 20; i++) { s13_send(&c, MS(3000 + i), S_FR, 17, 5, 1, NULL); s13_send(&c, MS(3000 + i), S_FR, 33, 19, 1, NULL); s13_send(&c, MS(3000 + i), S_FR, 25, 4, 1, NULL); }
    s13_send(&c, MS(3050), S_FR, 100, 7, 1, NULL); s13_send(&c, MS(4200), S_FR, 17, 3, 1, f); so_tick(&c, MS(4300), 1);
    s13_line("SUM tx 1", l, sizeof l); { const char *p = s13b; int found = 0; while ((p = strstr(p, "SUM tx"))) { const char *e = strchr(p, '\n'); char z[800]; size_t L = (size_t)(e - p); if (L > 799) L = 799; memcpy(z, p, L); z[L] = 0; if (strstr(z, "Hash 20x/340B max17;")) { found = 1; CHECK(strstr(z, "Cursor 20x/660B max33;") && strstr(z, "Cmd 20x/500B max25;") && !strstr(z, "Start"), "second summary: %s", z); } p = e; } CHECK(found, "second window summary present:\n%s", s13b); }
    // always-individual kinds
    SoCtx d; s13_reset(&d); int always[] = { 1, 2, 6, 7, 12, 13, 14, 15, 16, 17, 18, 22, 23, 24, 25 };
    for (size_t i = 0; i < sizeof always / sizeof *always; i++) for (int j = 0; j < 50; j++) { s13_send(&d, MS(1 + j), S_FR, 40, always[i], 1, NULL); s13_recv(&d, MS(1 + j), S_FR, 40, always[i], NULL, j + 1, 0); }
    for (size_t i = 0; i < sizeof always / sizeof *always; i++) { char k[64], k2[64]; snprintf(k, sizeof k, "result=1 kind=%s(%d)", so_kind_name(always[i]), always[i]); snprintf(k2, sizeof k2, "size=40 kind=%s(%d)", so_kind_name(always[i]), always[i]); CHECK(s13_cnt(k) == 50 && s13_cnt(k2) == 50, "%s logged individually in both directions: %d + %d of 50 + 50", k, s13_cnt(k), s13_cnt(k2)); }
    s13_send(&d, MS(300), S_FR, 20, 99, 1, NULL); s13_send(&d, MS(301), S_FR, 20, 0, 1, NULL); s13_send(&d, MS(302), S_FR, 20, 255, 1, NULL); s13_recv(&d, MS(303), S_FR, 20, 31, NULL, 1, 0); s13_recv(&d, MS(304), S_FR, 20, 26, NULL, 1, 0);
    CHECK(s13_cnt("kind=?(99)") == 1 && s13_cnt("kind=None(0)") == 1 && s13_cnt("kind=?(255)") == 1 && s13_cnt("kind=?(31)") == 1 && s13_cnt("kind=?(26)") == 1, "unknown kinds always logged");
    { SoCtx e; s13_reset(&e); so_ev_send(&e, MS(1), 1, &(SoIdent){ .ok = 1, .id = S_FR }, 1, 0, 0x28, 0, 1, NULL, 0); CHECK(s13_has("kind=none(-1)"), "empty send logged"); }
    // > 64 KiB always, exact size; summarised kinds too; > 512 KiB and > game limit flagged
    SoCtx g; s13_reset(&g); for (int i = 0; i < 10; i++) s13_send(&g, MS(1 + i), S_FR, 65536u + (uint32_t)i, 3, 1, f);
    CHECK(s13_cnt("BIG size=655") == 10 && s13_has("size=65536 ") && s13_has("size=65545 "), "every message >= 64 KiB logged with its exact size (%d)", s13_cnt("BIG size="));
    for (int i = 0; i < 9; i++) s13_send(&g, MS(20 + i), S_FR, 65535, 3, 1, f); CHECK(s13_cnt("size=65535") == SO_FIRST_N, "65535 bytes follows the normal rule (%d lines)", s13_cnt("size=65535"));
    s13_send(&g, MS(30), S_FR, 600000, 24, 1, NULL); s13_send(&g, MS(31), S_FR, 1100000, 24, 1, NULL); s13_recv(&g, MS(32), S_FR, 1100000, 3, NULL, 1, 0); s13_recv(&g, MS(33), S_FR, 70000, 3, NULL, 2, 0);
    CHECK(s13_has("size=600000 flags=0x28 ch=0 result=1 kind=Map_Part(24) head=") && s13_cnt(">512KiB") == 3 && s13_cnt(">game-limit") == 2, "size flags (>512KiB %d, >game-limit %d)", s13_cnt(">512KiB"), s13_cnt(">game-limit"));
    CHECK(g.dir[SO_TX].ge64k == 12 && g.dir[SO_TX].ge512k == 2 && g.dir[SO_TX].ge1m == 1 && g.dir[SO_TX].max_size == 1100000, "size buckets tx");
    // non-success results: every one (up to the cap per code) individually, distribution counted
    SoCtx h; s13_reset(&h); for (int i = 0; i < 5; i++) s13_send(&h, MS(1 + i), S_FR, 17, 3, 1, f); s13_send(&h, MS(10), S_FR, 17, 3, 25, f); s13_send(&h, MS(11), S_FR, 100, 13, 2, NULL);
    CHECK(s13_cnt("result=25 kind=Seal(3)") == 1 && s13_cnt("NON-SUCCESS") == 2, "non-success logged: %s", s13b);
    for (int i = 0; i < 300; i++) s13_send(&h, MS(20 + i), S_FR, 17, 3, 25, f);
    CHECK(s13_cnt("NON-SUCCESS") == SO_FAIL_LINES + 1 && s13_cnt("further failing sends with result 25 are only counted") == 1, "failure lines capped per code: %d", s13_cnt("NON-SUCCESS"));
    int idx25 = -1; for (int i = 0; i < h.ncodes; i++) if (h.code[i] == 25) idx25 = i; CHECK(idx25 >= 0 && h.codecnt[idx25] == 301, "301 failures counted");
    // receive calls: returned 0 counted and summarised
    SoCtx r; s13_reset(&r); for (int i = 0; i < 200; i++) so_ev_recvcall(&r, MS(1 + i * 4), 5, 0, 1, 0); so_ev_recvcall(&r, MS(1200), 5, 0, 1, 0); s13_recv(&r, MS(1250), S_FR, 17, 3, f, 5, 0); so_ev_recvcall(&r, MS(2300), 5, 0, 1, 0);
    s13_line("SUM rx", l, sizeof l); CHECK(strstr(l, "receive calls 200, returned 0: 200"), "SUM rx: %s", l);
    CHECK(s13_cnt("RECVCALL") == 0, "empty receive calls are never individual lines");
    so_ev_recvcall(&r, MS(2400), 5, 0, 1, 3); CHECK(s13_has("RECVCALL ch=0 max=1 returned 3"), "a call returning more than requested / unusual is logged");
}
static void t_s13g_privacy(void) {
    SoCtx c; s13_reset(&c); uint8_t hello[24]; memset(hello, 0, sizeof hello); hello[0] = 1; s13_w32(hello + 1, 9); s13_w64(hello + 5, 0x1122334455667788ull); s13_w32(hello + 13, 8); memcpy(hello + 17, "Alice123", 7);
    s13_send(&c, MS(5), S_FR, 25, 1, 1, hello); s13_recv(&c, MS(6), S_FR, 25, 1, hello, 1, 0);
    char l[400]; s13_line("SEND ", l, sizeof l); CHECK(strstr(l, "kind=Hello(1) name_len=8 head=01 09 00 00 00 88 <text:6> 11 08 00 00 00 (name bytes withheld)"), "Hello send line: %s", l);
    s13_line("RECV ", l, sizeof l); CHECK(strstr(l, "name_len=8") && strstr(l, "(name bytes withheld)"), "Hello recv line: %s", l);
    CHECK(!s13_has("Alice") && !s13_has("41 6c 69") && !s13_has(" 41 6c"), "the Hello's name bytes are not in the log");
    uint8_t note[24]; memset(note, 0, sizeof note); note[0] = 18; memcpy(note + 1, "secret text!", 12); s13_send(&c, MS(7), S_FR, 13, 18, 1, note);
    s13_line("kind=Note(18)", l, sizeof l); CHECK(strstr(l, "head=12 <text:4> (note text withheld)") && !strstr(l, "65 74") && !strstr(l, "secr"), "Note text withheld beyond 5 bytes (and masked as text): %s", l);
    CHECK(!s13_leaks(S_FR) && !s13_leaks(S_ME), "no ids");
    // message with an id inside the first 24 bytes of a normal frame
    uint8_t m[24]; memset(m, 0, sizeof m); m[0] = 13; memcpy(m + 9, &S_FR2, 8); s13_send(&c, MS(8), S_FR, 100, 13, 1, m); CHECK(!s13_leaks(S_FR2) && s13_has("<user#"), "an id inside a game frame's first bytes is masked");
}
static void t_s13h_stats(void) {
    SoCtx c; s13_reset(&c); uint8_t b[300]; memset(b, 0, sizeof b);
    so_ev_self(&c, MS(1), 1, S_ME);
    s13_ident(b, S_FR); so_decode_callback(&c, MS(100), 1, 1251, b, 136, 136);                    // session request at +100 ms
    memset(b, 0, sizeof b); s13_w64(b, S_LOB); s13_w32(b + 0x10, 1); so_decode_callback(&c, MS(50), 1, 504, b, 20, 20);   // lobby entered at +50 ms (recorded when decoded)
    SoIdent in; uint8_t id[136]; s13_ident(id, S_FR); so_ident(id, 136, &in); so_ev_accept(&c, MS(112.5), 1, &in, 1, 1);
    CHECK(s13_has("(12.5 ms after its session request)"), "request -> accept time: %s", s13b);
    uint8_t hello[24] = { 1, 9, 0, 0, 0 }; s13_recv(&c, MS(130), S_FR, 25, 1, hello, 1, 0);
    CHECK(s13_has("TIMING first message from user#2: kind=Hello(1) message_number=1") && s13_has("TIMING that is 17.5 ms after AcceptSessionWithUser(user#2)") , "first rx after accept: %s", s13b);
    CHECK(s13_has("TIMING first message RECEIVED") && s13_has("TIMING that is 80.0 ms after the first LobbyEnter callback"), "first message vs entered");
    s13_send(&c, MS(140), S_FR, 25, 1, 1, hello); CHECK(s13_has("TIMING first message to user#2: kind=Hello(1)") && s13_has("TIMING that is 27.5 ms after AcceptSessionWithUser"), "first tx");
    // ping / pong
    uint8_t ping[24] = { 10 }; s13_w64(ping + 1, 0x77); s13_send(&c, MS(2000), S_FR, 9, 10, 1, ping);
    uint8_t pong[24] = { 11 }; s13_w64(pong + 1, 0x77); s13_recv(&c, MS(2045), S_FR, 9, 11, pong, 2, 0);
    uint8_t pong2[24] = { 11 }; s13_w64(pong2 + 1, 0x99); s13_recv(&c, MS(2050), S_FR, 9, 11, pong2, 3, 0);
    CHECK(c.rtt_n == 1 && c.rtt_min == 45000 && c.ping_nomatch == 1, "rtt %llu us, n=%llu, unmatched %llu", (unsigned long long)c.rtt_min, (unsigned long long)c.rtt_n, (unsigned long long)c.ping_nomatch);
    // seal ahead: tx Seals with A-B = 6..9 over 2 s, B advancing 120 ticks
    for (int i = 0; i <= 8; i++) { uint8_t s[24]; s13_fr_seal(s, 1000 + 15 * i + 6 + (i % 4), 1000 + 15 * i); s13_send(&c, MS(3000 + i * 250), S_FR, 17, 3, 1, s); }
    // big frame + failure
    s13_send(&c, MS(5500), S_FR, 300000, 24, 1, NULL); s13_send(&c, MS(5501), S_FR, 200, 13, 25, NULL); for (int i = 0; i < 3; i++) so_ev_recvcall(&c, MS(5502 + i), 5, 0, 1, 0);
    so_stats(&c, MS(6000), 2, 1);
    CHECK(s13_has("STATS ---- FINAL at 6 s ----") && s13_has("STATS tx (game -> Steam): 13 msgs") && s13_has("largest 300000 B (Map_Part)"), "stats header: %s", s13b);
    CHECK(s13_has("Hello n=1 B=25 max=25;") && s13_has("Seal n=9 B=153 max=17;") && s13_has("Map_Part n=1 B=300000 max=300000;"), "per kind:\n%s", s13b);
    CHECK(s13_has("sizes: >=64KiB 1, >=256KiB 1, >=512KiB 0, >=1MiB 0"), "size buckets");
    CHECK(s13_has("STATS send results: 1=") && s13_has(" 25=1") && s13_has("(1 = success)"), "result distribution: %s", s13b);
    CHECK(s13_has("STATS ping->pong round trip (game-level, frame to frame): n=1 min=45.0 avg=45.0 max=45.0 ms, p50<=50 ms, p95<=50 ms") && s13_has("pongs without a matching ping: 1"), "rtt line:\n%s", s13b);
    char l[500]; s13_line("STATS Seal tx", l, sizeof l); CHECK(strstr(l, "n=9") && strstr(l, "min=6") && strstr(l, "max=9") && strstr(l, "advanced 120 in 2.0 s (60.0 ticks/s)"), "seal stats: %s", l);
    CHECK(s13_has("STATS receive calls: 3, returned 0: 3") && s13_has("STATS message struct layout self-check: channel field equal to the requested channel in 3 of 3"), "receive stats / layout check:\n%s", s13b);
    s13_line("STATS user user#2", l, sizeof l); CHECK(strstr(l, "session_request@100.0ms") && strstr(l, "accept@112.5ms") && strstr(l, "request->accept 12.5 ms") && strstr(l, "first_rx@130.0ms(msg_no=1)") && strstr(l, "entered->first_rx 80.0 ms"), "user stats: %s", l);
    CHECK(s13_has("STATS callbacks pulled by the game (id=count): 1251=1 504=1"), "callback counts");
    CHECK(s13_has("STATS timing (ms since start): lobby_created=- first_LobbyEnter=50.0"), "timing line");
    CHECK(!s13_leaks(S_ME) && !s13_leaks(S_FR) && !s13_leaks(S_LOB), "stats leak no id");
    // periodic: only through so_tick, every 60 s
    SoCtx p; s13_reset(&p); so_tick(&p, MS(59000), 1); CHECK(!s13_has("STATS ----"), "no stats before 60 s"); so_tick(&p, MS(60001), 1); CHECK(s13_cnt("STATS ---- periodic at 60 s") == 1, "periodic stats at 60 s"); so_tick(&p, MS(100000), 1); CHECK(s13_cnt("STATS ----") == 1, "not again before 120 s"); so_tick(&p, MS(120100), 1); CHECK(s13_cnt("STATS ----") == 2, "again at 120 s");
    // message struct fields
    SoCtx q; s13_reset(&q); uint8_t big[216]; memset(big, 0, sizeof big); s13_w64(big + 0xa8, S_FR); SoMsgX mx; so_msgx(big, sizeof big, &mx); CHECK(mx.have && mx.msgno == -1, "a message number that looks like an id is not printed");
    uint8_t sm[100]; memset(sm, 1, sizeof sm); so_msgx(sm, sizeof sm, &mx); CHECK(!mx.have && !mx.full, "short struct: nothing decoded"); so_msgx(sm, 0x98, &mx); CHECK(!mx.have, "0x98 bytes: conn only");
    // a wrong layout is visible in the self-check
    s13_recv(&q, MS(1), S_FR, 17, 3, NULL, 1, 7); so_stats(&q, MS(2), 1, 1); CHECK(s13_has("channel field equal to the requested channel in 0 of 1"), "channel self-check mismatch visible");
}
// ---- fuzz: bounded reads (the buffer ends exactly at a page whose successor is PAGE_NOACCESS), random ids / sizes / kinds, secrets planted in the data ----
static uint8_t *s13_guard_base; static size_t s13_ps;
static uint8_t *s13_gbuf(size_t n) { if (!s13_guard_base) { SYSTEM_INFO si; GetSystemInfo(&si); s13_ps = si.dwPageSize; s13_guard_base = (uint8_t *)VirtualAlloc(NULL, 2 * s13_ps, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); DWORD o; VirtualProtect(s13_guard_base + s13_ps, s13_ps, PAGE_NOACCESS, &o); } return s13_guard_base + s13_ps - n; }
static uint64_t s13_rng = 88172645463325252ull; static uint64_t s13_r(void) { s13_rng ^= s13_rng << 13; s13_rng ^= s13_rng >> 7; s13_rng ^= s13_rng << 17; return s13_rng; }
static void t_s13i_fuzz(void) {
    SoCtx c; s13_reset(&c); const uint64_t secrets[4] = { S_ME, S_FR, S_FR2, S_LOB }; int known[] = { 703, 513, 504, 333, 506, 1251, 1252, 304, 999, 0, -1, 1 << 30 }; long iters = 40000, lines0;
    for (long it = 0; it < iters; it++) {
        size_t n = (size_t)(s13_r() % 720); uint8_t *p = s13_gbuf(n); for (size_t i = 0; i < n; i++) p[i] = (uint8_t)s13_r();
        if (n >= 8 && (s13_r() & 3)) { size_t off = (size_t)(s13_r() % (n - 7)); uint64_t s = secrets[s13_r() & 3]; memcpy(p + off, &s, 8); }
        if (n >= 16 && (s13_r() & 3) == 0) { s13_w32(p, 16); s13_w32(p + 4, (s13_r() & 1) ? 8 : (uint32_t)s13_r()); }
        int id = known[s13_r() % (sizeof known / sizeof *known)]; int32_t cub; switch (s13_r() % 6) { case 0: cub = (int32_t)n; break; case 1: cub = (int32_t)n + (int32_t)(s13_r() % 400); break; case 2: cub = -(int32_t)(s13_r() % 50); break; case 3: cub = (int32_t)(s13_r() % 700); break; case 4: cub = 0x7fffffff; break; default: cub = (int32_t)(n ? s13_r() % n : 0); }
        uint64_t now = MS(1 + (it % 50000) * 0.05); so_decode_callback(&c, now, 4, id, n ? p : p, cub, n);
        SoIdent in; so_ident(p, n, &in); SoMsgX mx; so_msgx(p, n, &mx); char hx[300]; so_hex(&c, hx, sizeof hx, p, n, (size_t)(s13_r() % 100)); char tx[200]; so_clean_text(p, n, (size_t)(s13_r() % 150), tx, sizeof tx);
        int kind = n ? p[0] : -1; size_t hl = n < 24 ? n : 24; uint32_t sz = (uint32_t)(s13_r() % 3 == 0 ? s13_r() : s13_r() % 200000);
        so_ev_send(&c, now, 4, &in, n >= 16, sz, (int)s13_r(), (int)(s13_r() % 5), (int)(s13_r() % 3 ? 1 : (int)(s13_r() % 40)), p + (n - hl), hl);
        so_ev_recvmsg(&c, now, 4, 0, 1, 1, 0, &in, n >= 16, (int32_t)(s13_r() % 4 == 0 ? (int32_t)s13_r() : (int32_t)(sz % 100000)), p + (n - hl), hl, &mx); (void)kind;
        so_ev_recvcall(&c, now, 4, 0, (int)(s13_r() % 4), (int)(s13_r() % 5) - 1);
        so_ev_apicallresult(&c, now, 4, s13_r(), (int)(s13_r() % 800), cub, (int)(s13_r() & 1), 1, (int)(s13_r() & 1), p, n < 64 ? n : 64);
        if ((it % 1500) == 0) so_stats(&c, now, 4, 0);
        if ((it % 7) == 0) so_ev_getowner(&c, now, 4, secrets[s13_r() & 3], secrets[s13_r() & 3]);
    }
    so_stats(&c, MS(5000), 4, 1);
    CHECK(s13n < sizeof s13b - 4096, "fuzz output fits the capture buffer (so no truncation hid a leak)");
    for (int i = 0; i < 4; i++) CHECK(!s13_leaks(secrets[i]), "fuzz: secret id %d never appears in the output", i);
    lines0 = s13_lines; CHECK(lines0 > 1000, "fuzz produced %ld lines", lines0);
    // every line stays within the line buffer
    size_t maxl = 0; for (const char *q = s13b; *q;) { const char *e = strchr(q, '\n'); size_t L = e ? (size_t)(e - q) : strlen(q); if (L > maxl) maxl = L; q = e ? e + 1 : q + L; } CHECK(maxl < 1200, "longest line %zu < 1200", maxl);
}
static void t_s13j_misc(void) {
    CHECK(so_head_len(1, 100) == 17 && so_head_len(18, 100) == 5 && so_head_len(3, 100) == 24 && so_head_len(3, 10) == 10 && so_head_len(1, 5) == 5, "head lengths");
    CHECK(so_kind_class(3) == 1 && so_kind_class(5) == 1 && so_kind_class(10) == 1 && so_kind_class(11) == 1 && so_kind_class(19) == 1 && so_kind_class(1) == 0 && so_kind_class(7) == 0 && so_kind_class(24) == 0 && so_kind_class(99) == 0 && so_kind_class(-1) == 0, "kind classes");
    char o[32]; uint8_t t[] = { 'a', '1', '"', 0x01, 'Z', 0 }; so_clean_text(t, 6, 40, o, sizeof o); CHECK(!strcmp(o, "a#??Z"), "clean text: %s", o);
    so_clean_text(t, 6, 40, o, 3); CHECK(strlen(o) <= 2, "clean text honours cap");
    SoCtx c; s13_reset(&c); c.sink = NULL; so_emit(&c, MS(1), 1, 0, "nothing"); CHECK(s13n == 0, "no sink: nothing");
}
static void t_s13_all(void) {
    t_s13a_role(); t_s13b_tokens(); t_s13c_hex(); t_s13d_callbacks(); t_s13e_calls(); t_s13f_rate(); t_s13g_privacy(); t_s13h_stats(); t_s13i_fuzz(); t_s13j_misc();
    puts("T-S13 steamobs: role setting (steam-observe, near misses, host/guest/passive/off unchanged, no arguments), ID tokeniser (stable, self / lobby-owner marks, bounded), hex masking of id-looking windows (also straddling the limit), every callback decoder on synthetic structs (short / negative / NULL inputs), lobby / net / config lines, per-kind rate limiting (first 5, 1 s summaries, always-individual kinds, >64 KiB rule with exact size, failure cap), Hello name / Note text withheld, statistics (RTT, seal-ahead, timing, size buckets, result distribution, 60 s cadence), fuzz with a guard page after every input and planted ids");
}
