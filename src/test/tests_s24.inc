// tests_s24.inc (stage 24, mod 21.0): the Steam mode's pure parts: settings (steam, steam_lobby), the log policy for STEAMNET lines, the API additions (fail codes, debug commands), the tunnel frame format.
// The core's behaviour over a fake Steam (handshake, byte-exact streams, loss, fuzz, callback filtering) is in steamnet-harness.c. Included at the end of test.c.
#include "../mod/steamnet.h"
static const char *s24_role, *s24_steam, *s24_lobby; static int s24_env(const char *n, char *o, size_t cap) {
    if (!strcmp(n, "ZAR_ROLE") && s24_role) { snprintf(o, cap, "%s", s24_role); return 1; }
    if (!strcmp(n, "ZAR_STEAM") && s24_steam) { snprintf(o, cap, "%s", s24_steam); return 1; }
    if (!strcmp(n, "ZAR_STEAM_LOBBY") && s24_lobby) { snprintf(o, cap, "%s", s24_lobby); return 1; }
    return 0; }
static Cfg s24_load(const char *ini, const char *role, const char *st, const char *lobby) { Cfg c; s24_role = role; s24_steam = st; s24_lobby = lobby; modcfg_load(&c, ini, s24_env, NULL, 0); s24_role = s24_steam = s24_lobby = NULL; return c; }
static void t_s24_all(void) {
    printf("-- stage 24 tests (Steam mode, mod 21.0) --\n");
    Cfg c;
    c = s24_load("role = menu\n", NULL, NULL, NULL);                    CHECK(c.steam == 1 && !c.steam_invite_only && steamwrap_wanted(&c), "S24 role menu: steam defaults to 1, lobby friends-only, wrappers wanted");
    c = s24_load("role = menu\nsteam = 0\nsteamlog = 0\n", NULL, NULL, NULL); CHECK(c.steam == 0 && !steamwrap_wanted(&c), "S24 steam = 0 and steamlog = 0: no Steam wrapper at all");
    c = s24_load("role = menu\nsteam = 0\n", NULL, NULL, NULL);         CHECK(c.steam == 0 && steamwrap_wanted(&c) && steamlog_active(&c), "S24 steam = 0 but steamlog on: the observer wrappers stay (logging only)");
    c = s24_load("role = menu\nsteamlog = 0\n", NULL, NULL, NULL);      CHECK(c.steam == 1 && steamwrap_wanted(&c) && !steamlog_active(&c), "S24 steamlog = 0 with the Steam mode on: wrappers installed, no observer log");
    c = s24_load("role = menu\nsteam_lobby = invite\n", NULL, NULL, NULL); CHECK(c.steam_invite_only == 1, "S24 steam_lobby = invite");
    c = s24_load("role = menu\nsteam_lobby = Private\n", NULL, NULL, NULL); CHECK(c.steam_invite_only == 1, "S24 steam_lobby = private is invite-only too");
    c = s24_load("role = menu\nsteam_lobby = whatever\n", NULL, NULL, NULL); CHECK(c.steam_invite_only == 0, "S24 an unknown steam_lobby value stays friends-only");
    c = s24_load("role = menu\nsteam = 1\n", NULL, "0", NULL);          CHECK(c.steam == 0 && !strcmp(c.src[23], "env"), "S24 ZAR_STEAM=0 beats the ini");
    static const char *const others[] = { "host", "guest", "passive", "off", "steam-observe" };
    for (int i = 0; i < 5; i++) { c = s24_load("steam = 1\nsteamlog = 1\n", others[i], NULL, NULL); CHECK(!steamwrap_wanted(&c), "S24 role %s never installs the Steam wrappers", others[i]); }
    c = s24_load("role = menu\n", NULL, NULL, NULL);                    CHECK(c.overlay == 1 && c.game_port == 27015 && c.messages == 1 && c.src[22][0] && c.src[23][0] && c.src[24][0], "S24 other settings unchanged, source tags in range");
    // log policy: every STEAMNET line is a kept diagnostic
    CHECK(log_class("STEAMNET lobby created: lobby#1 (max 8)") == LC_KEEP && log_class("STEAMNET stats 10s: tx 3 msg/s") == LC_KEEP && log_class("STEAMNET stream user#1 sid=2 open") == LC_KEEP, "S24 STEAMNET log lines are always kept");
    // API additions
    CHECK(!strcmp(ap_fail_name(ZF_STEAM_UNAVAILABLE), "steam-unavailable") && !strcmp(ap_fail_name(ZF_STEAM_LOBBY), "steam-lobby") && !strcmp(ap_fail_name(ZF_STEAM_JOIN), "steam-join") && !strcmp(ap_fail_name(ZF_HOST_VERSION), "host-version") && !strcmp(ap_fail_name(ZF_STEAM_JOIN + 1), "?"), "S24 fail names for the new codes");
    CHECK(ap_fail_text(ZF_STEAM_UNAVAILABLE)[0] && ap_fail_text(ZF_STEAM_LOBBY)[0] && ap_fail_text(ZF_STEAM_JOIN)[0] && strstr(ap_fail_text(ZF_INCOMPATIBLE), "(21)") && strstr(ap_fail_text(ZF_HOST_VERSION), "(21)"), "S24 fail texts exist; the version number in the old texts is 21");
    { ApiSm s; ap_init(&s); ap_set_failed(&s, ZF_HOST_VERSION); CHECK(s.st == AS_FAILED && s.fail == ZF_HOST_VERSION && ap_public(&s) == ZS_FAILED, "S24 an idle failure (invite of another mod version) shows as failed");
      ap_req_host(&s); ap_set_failed(&s, ZF_STEAM_LOBBY); CHECK(s.st == AS_HOST_STARTING, "S24 ap_set_failed does nothing while a session is starting");
      ap_init(&s); ap_req_join(&s); ap_ev_fail(&s, ZF_STEAM_JOIN); ap_ev_left(&s); CHECK(s.st == AS_FAILED && s.fail == ZF_STEAM_JOIN, "S24 a Steam join failure ends as failed(steam-join)"); }
    { TcCmd tc; char why[80]; CHECK(tc_parse("hoststeam", &tc, why, sizeof why) && tc.cmd == TC_HOST_STEAM, "S24 test command hoststeam");
      CHECK(tc_parse("steaminvite", &tc, why, sizeof why) && tc.cmd == TC_STEAM_INVITE && tc_parse("steamstate", &tc, why, sizeof why) && tc.cmd == TC_STEAM_STATE, "S24 test commands steaminvite / steamstate");
      CHECK(!tc_parse("hoststeam 5", &tc, why, sizeof why) && !tc_parse("steamstate x", &tc, why, sizeof why), "S24 the Steam commands take no arguments");
      CHECK(tc_parse("host 28015 lan", &tc, why, sizeof why) && tc.cmd == TC_HOST && tc.port == 28015 && tc.lan, "S24 the direct host command is unchanged"); }
    // tunnel frames: every encoder's output parses back, every malformed shape is refused
    { uint8_t f[160]; SnFrame p; uint32_t n;
      n = sn_enc_hello(f, 0x0102030405060708ull); CHECK(n == 11 && sn_parse(f, n, &p) && p.type == SNT_HELLO && p.proto == SN_PROTO && p.nonce == 0x0102030405060708ull, "S24 hello round trip (11 bytes)");
      n = sn_enc_welcome(f, SNW_OK, "AbC123xyz"); CHECK(sn_parse(f, n, &p) && p.type == SNT_WELCOME && p.status == 0 && p.keylen == 9 && !memcmp(p.body, "AbC123xyz", 9), "S24 welcome with a key");
      n = sn_enc_welcome(f, SNW_FULL, "secret"); CHECK(sn_parse(f, n, &p) && p.status == SNW_FULL && p.keylen == 0 && n == 5, "S24 a refusal never carries the key");
      n = sn_enc_open(f, 7); CHECK(sn_parse(f, n, &p) && p.type == SNT_OPEN && p.sid == 7, "S24 open");
      n = sn_enc_close(f, 7, 1); CHECK(sn_parse(f, n, &p) && p.type == SNT_CLOSE && p.flag == 1 && sn_parse(f, 6, &p), "S24 close / reset");
      n = sn_enc_credit(f, 9, 16384); CHECK(sn_parse(f, n, &p) && p.val == 16384, "S24 credit");
      n = sn_enc_ping(f, 0, 77); CHECK(sn_parse(f, n, &p) && p.type == SNT_PING && p.val == 77 && (n = sn_enc_ping(f, 1, 78), sn_parse(f, n, &p) && p.type == SNT_PONG), "S24 ping / pong");
      uint8_t d[SN_CHUNK + 16]; n = sn_enc_data_hdr(d, 5, 3); memset(d + n, 0xAB, SN_CHUNK); CHECK(sn_parse(d, n + SN_CHUNK, &p) && p.blen == SN_CHUNK && p.seq == 3 && p.sid == 5, "S24 a data frame of the maximum chunk");
      CHECK(!sn_parse(d, n + SN_CHUNK + 1, &p) && !sn_parse(d, n, &p) && !sn_parse(d, 9, &p), "S24 data frames: one byte too many, empty, truncated: refused");
      uint8_t bad[][9] = { { SNT_OPEN, 0, 0, 0, 0 }, { SNT_CLOSE, 1, 0, 0, 0, 2 }, { SNT_CREDIT, 1, 0, 0, 0, 0, 0, 0, 0 }, { 0 }, { 99 } };
      CHECK(!sn_parse(bad[0], 5, &p) && !sn_parse(bad[1], 6, &p) && !sn_parse(bad[2], 9, &p) && !sn_parse(bad[3], 1, &p) && !sn_parse(bad[4], 1, &p) && !sn_parse(NULL, 5, &p) && !sn_parse(bad[0], 0, &p), "S24 sid 0, bad close flag, credit 0, unknown types, null / empty: refused");
      n = sn_enc_welcome(f, SNW_OK, "k"); f[4] = 70; CHECK(!sn_parse(f, n, &p), "S24 a key longer than 64 / a length that does not match is refused");
      uint8_t big[SN_MAX_FRAME + 1]; memset(big, 0, sizeof big); big[0] = SNT_DATA; CHECK(!sn_parse(big, sizeof big, &p), "S24 a message larger than the frame limit is refused unread"); }
    // the panel: the Steam choice next to the direct Host / Join, the host view, the guest views, no password in Steam mode
    { Ui u; char all[8192]; ui_init(&u, "21.0"); u.open = 1; ZarSnapshot s = s19_snap(ZS_IDLE, 4); s.steam_avail = 1; s19_build(&u, &s, 1280, 800); s19_alltext(&s19_draw, all, sizeof all);
      const UiW *w = ui_find(&u, W_HOSTSTEAM); CHECK(w && w->enabled && ui_find(&u, W_HOST) && ui_find(&u, W_JOIN) && strstr(all, "HOST WITH STEAM") && strstr(all, "HOST A GAME") && strstr(all, "JOIN A GAME"), "S24 home view: HOST WITH STEAM sits next to HOST A GAME / JOIN A GAME");
      ui_activate(&u, W_HOSTSTEAM, 0); UiAct a; CHECK(ui_pop_act(&u, &a) && a.kind == UA_HOST_STEAM, "S24 the Steam button queues UA_HOST_STEAM");
      ui_activate(&u, W_HOST, 0); CHECK(u.page == PG_HOST && !ui_pop_act(&u, &a), "S24 the direct HOST button still opens the host form (flow unchanged)");
      ui_init(&u, "21.0"); u.open = 1; s.steam_avail = 0; snprintf(s.steam_why, sizeof s.steam_why, "Steam is not ready yet."); s19_build(&u, &s, 1280, 800); s19_alltext(&s19_draw, all, sizeof all);
      w = ui_find(&u, W_HOSTSTEAM); CHECK(w && !w->enabled && strstr(all, "Steam is not ready yet."), "S24 Steam unavailable: the button is disabled and the reason is shown");
      ui_activate(&u, W_HOSTSTEAM, 0); CHECK(!ui_pop_act(&u, &a), "S24 a disabled Steam button does nothing"); }
    { Ui u; char all[8192]; ui_init(&u, "21.0"); u.open = 1; ZarSnapshot s = s19_snap(ZS_HOSTING_WAIT, 4); s.steam_avail = 1; s.steam_mode = 1; s.steam_overlay = 1; s.players = 1; strcpy(s.steam_status, "lobby open"); s19_build(&u, &s, 1280, 800); s19_alltext(&s19_draw, all, sizeof all);
      CHECK(strstr(all, "Steam: lobby open, 1 player") && !strstr(all, "1 players") && ui_find(&u, W_INVITE) && ui_find(&u, W_INVITE)->enabled && ui_find(&u, W_STOP), "S24 Steam host view: 'Steam: lobby open, 1 player', INVITE FRIENDS, STOP HOSTING");
      CHECK(!ui_find(&u, W_COPYKEY) && !ui_find(&u, W_SHOWKEY) && !strstr(all, "Password") && !strstr(all, "27015") && !strstr(all, "192.168"), "S24 Steam host view: no password field, no port, no address");
      CHECK(strstr(all, "HostName"), "S24 Steam host view: the roster is shown");
      ui_activate(&u, W_INVITE, 0); UiAct a; CHECK(ui_pop_act(&u, &a) && a.kind == UA_STEAM_INVITE, "S24 INVITE FRIENDS queues UA_STEAM_INVITE");
      s = s19_snap(ZS_HOSTING, 4); s.steam_avail = 1; s.steam_mode = 1; s.steam_overlay = 0; ui_init(&u, "21.0"); u.open = 1; s19_build(&u, &s, 1280, 800); s19_alltext(&s19_draw, all, sizeof all);
      CHECK(strstr(all, "Steam: lobby open, 3 players") && ui_find(&u, W_INVITE) && !ui_find(&u, W_INVITE)->enabled && strstr(all, "Steam overlay is not available"), "S24 without the Steam overlay the invite button is disabled and the panel says so");
      s = s19_snap(ZS_HOSTING_WAIT, 4); ui_init(&u, "21.0"); u.open = 1; s19_build(&u, &s, 1280, 800); s19_alltext(&s19_draw, all, sizeof all);
      CHECK(ui_find(&u, W_COPYKEY) && !ui_find(&u, W_INVITE) && strstr(all, "Password"), "S24 a direct host view is unchanged (password, no invite button)");
      s = s19_snap(ZS_JOINED, 4); s.steam_avail = 1; s.steam_mode = 2; strcpy(s.peer, "Steam"); ui_init(&u, "21.0"); u.open = 1; s19_build(&u, &s, 1280, 800); s19_alltext(&s19_draw, all, sizeof all);
      CHECK(strstr(all, "CONNECTED THROUGH STEAM") && strstr(all, "Connected through Steam") && ui_find(&u, W_LEAVE), "S24 Steam guest view: connected through Steam, LEAVE");
      s = s19_snap(ZS_CONNECTING, 4); s.steam_avail = 1; s.steam_mode = 2; strcpy(s.steam_status, "joining the Steam lobby"); ui_init(&u, "21.0"); u.open = 1; s19_build(&u, &s, 1280, 800); s19_alltext(&s19_draw, all, sizeof all);
      CHECK(strstr(all, "Joining through Steam") && strstr(all, "Steam: joining the Steam lobby") && ui_find(&u, W_CANCEL), "S24 Steam guest connecting view shows the Steam status and CANCEL");
      s = s19_snap(ZS_FAILED, 4); s.fail = ZF_STEAM_JOIN; ui_init(&u, "21.0"); u.open = 1; s19_build(&u, &s, 1280, 800); s19_alltext(&s19_draw, all, sizeof all);
      CHECK(strstr(all, "Joining through Steam did not work"), "S24 a Steam join failure is shown in plain words");
      for (int f = 0; f <= ZF_STEAM_JOIN; f++) CHECK(ui_fail_text(f) != NULL && (f == ZF_NONE || f == ZF_CANCELLED || ui_fail_text(f)[0]), "S24 fail text %d exists", f); }
    { // the same checks for no letter of the key / address ever appearing in a Steam host snapshot render
      Ui u; char all[8192]; ui_init(&u, "21.0"); u.open = 1; strcpy(u.host_key, "SECRETKEY99"); ZarSnapshot s = s19_snap(ZS_HOSTING_WAIT, 4); s.steam_avail = 1; s.steam_mode = 1; s.steam_overlay = 1; s19_build(&u, &s, 1280, 800); s19_alltext(&s19_draw, all, sizeof all);
      CHECK(!strstr(all, "SECRETKEY99") && !strstr(all, "*"), "S24 the key never appears in a Steam host panel"); }    // the lobby key and numbers other code relies on
    CHECK(SN_PROTO == 21 && !strcmp(SN_LOBBY_KEY, "zmpl") && SN_CH != 0 && SN_CHUNK <= 65536 && SN_MAX_PEERS >= 8 && (SN_SEND_FLAGS & 8), "S24 protocol 21, lobby key zmpl, channel != 0 (the game polls channel 0), chunk <= 64 KiB, reliable flag set");
    CHECK(DOOR_PROTO == 20, "S24 the direct-mode door protocol is still 20: direct mode is wire-compatible with version 20");
}
