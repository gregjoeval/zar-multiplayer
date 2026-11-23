// tests_s25.inc (mod 21.1): the review fixes - privacy of the log (A), relay input checks (D), control-channel send queue (C), extra guests' loadout validation (E).
// Included at the end of test.c.
static void t_s25_privacy(void) {
    // ---- A3: peer address tokens ----
    { AddrTok t; memset(&t, 0, sizeof t); char o[40]; const uint8_t a[4] = { 203, 0, 113, 9 }, b[4] = { 198, 51, 100, 7 }, lo[4] = { 127, 0, 0, 1 }, tun[4] = { 127, 77, 0, 10 };
      at_text(&t, a, 4, 0, "203.0.113.9:5", o, sizeof o); CHECK(!strcmp(o, "addr#1"), "S25 first address -> addr#1 (got %s)", o);
      at_text(&t, b, 4, 0, "198.51.100.7:6", o, sizeof o); CHECK(!strcmp(o, "addr#2"), "S25 second address -> addr#2 (got %s)", o);
      at_text(&t, a, 4, 0, "203.0.113.9:99", o, sizeof o); CHECK(!strcmp(o, "addr#1"), "S25 the same address keeps its token (port does not matter)");
      at_text(&t, lo, 4, 0, "127.0.0.1:1", o, sizeof o); CHECK(!strcmp(o, "loopback") && t.n == 2, "S25 127.0.0.1 -> loopback, no token used");
      at_text(&t, tun, 4, 0, "127.77.0.10:1", o, sizeof o); CHECK(!strcmp(o, "127.77.0.10") && t.n == 2, "S25 the Steam tunnel's pseudo source 127.77.0.x is shown as it is (this PC's own)");
      { uint8_t v6[16] = { 0 }; v6[15] = 1; at_text(&t, v6, 16, 0, "[::1]:1", o, sizeof o); CHECK(!strcmp(o, "loopback"), "S25 ::1 -> loopback");
        uint8_t w6[16] = { 0x20, 0x01, 0xd, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 5 }; at_text(&t, w6, 16, 0, "[2001:db8::5]:1", o, sizeof o); CHECK(!strcmp(o, "addr#3"), "S25 an IPv6 address gets a token too");
        at_text(&t, w6, 16, 0, "x", o, sizeof o); CHECK(!strcmp(o, "addr#3"), "S25 ... and keeps it"); }
      at_text(&t, a, 4, 1, "203.0.113.9:5", o, sizeof o); CHECK(!strcmp(o, "203.0.113.9:5"), "S25 debug = 1 shows the real address");
      at_text(&t, a, 4, 0, "203.0.113.9:5", o, sizeof o); CHECK(!strstr(o, "203"), "S25 debug = 0 never contains the real address");
      at_text(&t, NULL, 0, 0, "family=99", o, sizeof o); CHECK(!strcmp(o, "addr#?"), "S25 an unknown family gets no real text");
      char tiny[4]; at_text(&t, a, 4, 0, "x", tiny, sizeof tiny); CHECK(strlen(tiny) == 3, "S25 a small buffer is respected (%s)", tiny);
      AddrTok *big = (AddrTok *)calloc(1, sizeof *big); int allhave = 1;
      for (int i = 0; i < AT_MAX + 5; i++) { uint8_t k[4] = { 10, (uint8_t)(i >> 8), (uint8_t)i, 1 }; at_text(big, k, 4, 0, "r", o, sizeof o); if (i < AT_MAX) { char w[24]; snprintf(w, sizeof w, "addr#%d", i + 1); if (strcmp(o, w)) allhave = 0; } else if (strcmp(o, "addr#many")) allhave = 0; }
      CHECK(allhave && big->n == AT_MAX, "S25 token table: %d tokens, then addr#many", AT_MAX); free(big); }
    // ---- A1: the command line ----
    { char o[300];
      log_cmdline("\"E:\\Home\\someone\\Games\\zombies-arent-real.exe\" +connect_lobby 109775241234567890 --foo", o, sizeof o);
      CHECK(!strcmp(o, "zombies-arent-real.exe +connect_lobby *** --foo"), "S25 cmdline: exe name only, lobby id redacted (got %s)", o);
      log_cmdline("E:\\Home\\me\\g\\x.exe --a b", o, sizeof o); CHECK(!strcmp(o, "x.exe --a b"), "S25 cmdline: an unquoted program path is cut to its name (got %s)", o);
      log_cmdline("\"D:\\g\\z.exe\" +connect_lobby=123456 --coop-join 192.168.1.5:27015", o, sizeof o); CHECK(!strcmp(o, "z.exe +connect_lobby=*** --coop-join 192.168.1.5:27015"), "S25 cmdline: name=value form; --coop-join is kept as it is (got %s)", o);
      log_cmdline("\"D:\\g\\z.exe\" +connect_lobby \"12 34\" x", o, sizeof o); CHECK(!strcmp(o, "z.exe +connect_lobby *** x"), "S25 cmdline: a quoted value is redacted whole (got %s)", o);
      log_cmdline("\"D:\\g\\z.exe\" +connect_lobby", o, sizeof o); CHECK(!strcmp(o, "z.exe +connect_lobby"), "S25 cmdline: the argument without a value stays visible as present (got %s)", o);
      log_cmdline("\"D:\\g\\z.exe\" +CONNECT_LOBBY 55 +connect_lobby 66", o, sizeof o); CHECK(!strstr(o, "55") && !strstr(o, "66") && strstr(o, "***"), "S25 cmdline: case-insensitive, every occurrence (got %s)", o);
      log_cmdline("\"D:\\g\\z.exe\" a+connect_lobby 77 --x+connect_lobbyy 88", o, sizeof o); CHECK(strstr(o, "77") && strstr(o, "88"), "S25 cmdline: only a whole argument counts (got %s)", o);
      log_cmdline("", o, sizeof o); CHECK(!o[0], "S25 cmdline: empty"); log_cmdline(NULL, o, sizeof o); CHECK(!o[0], "S25 cmdline: NULL");
      char t8[8]; size_t n = log_cmdline("\"D:\\g\\zombies.exe\" +connect_lobby 1234567", t8, sizeof t8); CHECK(n == strlen(t8) && n <= 7, "S25 cmdline: a small buffer is never overrun"); }
    // ---- A2: paths ----
    { char o[200];
      log_basename("E:\\Home\\someone\\Games\\zombies-arent-real.exe", o, sizeof o); CHECK(!strcmp(o, "zombies-arent-real.exe"), "S25 exe -> file name only");
      log_basename("zombies.exe", o, sizeof o); CHECK(!strcmp(o, "zombies.exe"), "S25 a bare name stays");
      log_path_short("E:\\Home\\someone\\Games\\z\\mods\\zar-multiplayer\\logs", "E:\\Home\\someone\\Games\\z", o, sizeof o); CHECK(!strcmp(o, "mods\\zar-multiplayer\\logs"), "S25 log folder inside the game folder -> relative (got %s)", o);
      log_path_short("e:/home/someone/games/z/mods/zar-multiplayer/logs", "E:\\Home\\Someone\\Games\\z\\", o, sizeof o); CHECK(!strcmp(o, "mods\\zar-multiplayer\\logs"), "S25 slash style / case / trailing slash do not matter (got %s)", o);
      log_path_short("D:\\Other\\place\\zlogs", "E:\\Home\\someone\\Games\\z", o, sizeof o); CHECK(!strcmp(o, "place\\zlogs"), "S25 outside the game folder -> last two components (got %s)", o);
      log_path_short("E:\\Home\\someone\\Games\\zebra\\logs", "E:\\Home\\someone\\Games\\z", o, sizeof o); CHECK(!strcmp(o, "zebra\\logs"), "S25 a folder that only shares a name prefix is NOT inside (got %s)", o);
      log_path_short("E:\\Home\\someone\\Games\\z", "E:\\Home\\someone\\Games\\z", o, sizeof o); CHECK(!strcmp(o, "."), "S25 the game folder itself -> .");
      log_path_short("logs", "C:\\g", o, sizeof o); CHECK(!strcmp(o, "logs"), "S25 a one-component path stays");
      log_path_short("D:\\", "C:\\g", o, sizeof o); CHECK(!strstr(o, "Home"), "S25 a drive root: no profile path");
      log_path_short("", "C:\\g", o, sizeof o); CHECK(!o[0], "S25 empty path"); log_path_short("E:\\Home\\me\\a\\b", NULL, o, sizeof o); CHECK(!strcmp(o, "a\\b"), "S25 no base -> last two components"); }
}
// ---- D: relay input checks ----
static char s25_gl[600]; static void s25_glog(const char *f, ...) { char t[300]; va_list ap; va_start(ap, f); vsnprintf(t, sizeof t, f, ap); va_end(ap); strncat(s25_gl, t, sizeof s25_gl - strlen(s25_gl) - 2); strcat(s25_gl, "\n"); }
static void t_s25_relay(void) {
    // D1: a zero-length frame in the guest's inbound stream is passed on exactly as before and never looks at a byte outside it
    for (int mode = 0; mode < 3; mode++) {
        GRx *x = (GRx *)calloc(1, sizeof *x); RBuf s = {0}; uint8_t body[300]; memset(body, 0x5a, sizeof body);
        uint8_t z[4] = { 0, 0, 0, 0 }; rb_add(&s, z, 4);                                  // zero-length frame ...
        body[0] = K_PONG; uint8_t h[4]; wr32(h, K_ORIGIN); rb_add(&s, h, 4); rb_add(&s, body, K_ORIGIN);     // ... followed by a frame whose LENGTH byte equals K_ORIGIN: the old code read it as the zero frame's kind and refused the stream
        rb_add(&s, z, 4); wr32(h, K_P3_LOADOUT); rb_add(&s, h, 4); body[0] = K_PONG; rb_add(&s, body, K_P3_LOADOUT);  // same with the LOADOUT kind
        rb_add(&s, z, 4);                                                                                          // and a zero-length frame at the very end of the data
        size_t off = 0;
        while (off < s.len) { size_t k = mode == 0 ? s.len - off : mode == 1 ? 1 : 5; if (k > s.len - off) k = s.len - off; grx_feed(x, s.p + off, k); off += k; }
        RBuf got = {0}; uint8_t tmp[64]; int r; while ((r = grx_take(x, tmp, sizeof tmp)) > 0) rb_add(&got, tmp, (size_t)r);
        CHECK(!x->in.bad && got.len == s.len && !memcmp(got.p, s.p, s.len), "S25 D1 mode %d: zero-length frames are passed through byte for byte (%zu of %zu bytes, bad=%d)", mode, got.len, s.len, x->in.bad);
        rb_free(&got); rb_free(&s); rb_free(&x->in.b); rb_free(&x->outq); free(x);
    }
    // D2: an extra guest's Cmd far beyond the session's progress is dropped, counted and logged; the boundary is exact
    { NW *w = nw_new(2, 1, 1, 1); Relay *R = &w->R; RBuf b = {0};
      mk_start(&b); nw_feed_host(w, &b); b.len = 0; mk_seal(&b, 20, 10); nw_feed_host(w, &b); b.len = 0;       // host sealed tick A=20
      mk_seal(&b, 25, 12); nw_feed_g(w, 1, &b); b.len = 0;                                                       // guest 1 A=25: the reference is max(20, 25)
      int64_t ref = 25, lim = ref + GX_AHEAD_MAX; uint64_t n0 = R->n_cmd_g[2]; loglen = 0; logbuf[0] = 0;
      mk_cmd(&b, lim, 0, 1); nw_feed_g(w, 2, &b); b.len = 0; CHECK(R->n_cmd_g[2] == n0 + 1 && R->n_gx_far[2] == 0, "S25 D2 a Cmd exactly at the bound is accepted");
      mk_cmd(&b, lim + 1, 1, 2); nw_feed_g(w, 2, &b); b.len = 0; CHECK(R->n_cmd_g[2] == n0 + 1 && R->n_gx_far[2] == 1 && R->n_g_dropped == 1, "S25 D2 one tick beyond the bound: dropped and counted");
      CHECK(strstr(logbuf, "G2 Cmd tick=326 DROPPED: more than 300 ticks beyond"), "S25 D2 the drop is logged: %s", logbuf);
      mk_cmd(&b, 9000000000LL, 2, 3); nw_feed_g(w, 2, &b); b.len = 0; mk_cmd(&b, INT64_MAX, 3, 4); nw_feed_g(w, 2, &b); b.len = 0; CHECK(R->n_cmd_g[2] == n0 + 1 && R->n_gx_far[2] == 3, "S25 D2 huge ticks are dropped too");
      mk_cmd(&b, 26, 4, 5); nw_feed_g(w, 2, &b); b.len = 0; CHECK(R->n_cmd_g[2] == n0 + 2, "S25 D2 normal commands (tick 6..13 ahead and more) still flow after drops");
      mk_cmd(&b, 25 + 90, 5, 6); nw_feed_g(w, 2, &b); b.len = 0; CHECK(R->n_cmd_g[2] == n0 + 3, "S25 D2 the game's largest input delay (90 ticks) is accepted");
      // the log is rate limited like its neighbours
      loglen = 0; logbuf[0] = 0; for (int i = 0; i < 50; i++) { mk_cmd(&b, lim + 100 + i, 10 + i, 7); nw_feed_g(w, 2, &b); b.len = 0; } { int cnt = 0; for (const char *p = logbuf; (p = strstr(p, "beyond the host")); p++) cnt++; CHECK(cnt <= 3, "S25 D2 drop log is rate limited (%d lines for 50 drops)", cnt); }
      rb_free(&b); nw_free(w); }
    // D3: out of memory: one line per session
    { NW *w = nw_new(2, 1, 1, 1); Relay *R = &w->R; loglen = 0; logbuf[0] = 0;
      relay_tick(R, 5000); CHECK(!strstr(logbuf, "OUT OF MEMORY"), "S25 D3 no warning without a failure");
      g_rl_oom = 2; relay_tick(R, 6000); CHECK(strstr(logbuf, "WARN OUT OF MEMORY: 2 buffer allocation(s) failed"), "S25 D3 the failure is logged: %s", logbuf);
      loglen = 0; logbuf[0] = 0; g_rl_oom = 9; relay_tick(R, 7000); relay_tick(R, 20000); CHECK(!strstr(logbuf, "OUT OF MEMORY"), "S25 D3 only ONE line per session");
      CHECK(log_class("WARN OUT OF MEMORY: 2 buffer allocation(s) failed") == LC_KEEP, "S25 D3 the line is kept without debug");
      relay_init(R, w, nw_emit, log_cb); CHECK(g_rl_oom == 0 && !R->oom_logged, "S25 D3 a new session starts clean"); g_rl_oom = 1; relay_tick(R, 5000); CHECK(strstr(logbuf, "OUT OF MEMORY"), "S25 D3 ... and warns again");
      { GRx *gx = (GRx *)calloc(1, sizeof *gx); s25_gl[0] = 0; gx->logf = s25_glog; g_rl_oom = 4; grx_feed(gx, "", 0); grx_feed(gx, "", 0);
        const char *p1 = strstr(s25_gl, "OUT OF MEMORY"); CHECK(p1 && !strstr(p1 + 1, "OUT OF MEMORY"), "S25 D3 the guest side warns once too: %s", s25_gl); rb_free(&gx->in.b); rb_free(&gx->outq); free(gx); }
      g_rl_oom = 0; nw_free(w); }
}
#include "tests_s25c.inc"
#include "tests_s25e.inc"
static void t_s25_all(void) {
    printf("-- mod 21.1 tests (review fixes) --\n");
    t_s25_privacy();
    t_s25_relay();
    t_s25_ctlq();
    t_s25_loadout();
}
