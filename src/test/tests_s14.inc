// tests_s14.inc (stage 14): unit tests of status.h (title status state machine, guest reachability policy, version-notice marker) and of the solo_fallback setting. Included at the end of test.c.
#include "../mod/status.h"
static StIn s14_in(int role) { StIn s; memset(&s, 0, sizeof s); s.role = role; return s; }
static const char *s14_title(const StIn *in, const char *label, const char *own, const char *host, const char *names, char *o, size_t cap) {
    StTxt t; memset(&t, 0, sizeof t); t.state = st_state(in); t.label = label; t.idx = in->idx; t.own = own; t.host = host; t.players = in->players; t.names = names; st_title(o, cap, &t); return o;
}
// the label thread's rule (zarhook.c label_thread), modelled: strip what we appended last, append the wanted suffix
static void s14_apply(wchar_t *title, wchar_t *applied, const wchar_t *want) {
    size_t cl = wcslen(title), al = wcslen(applied);
    if (al && cl >= al && !wcscmp(title + cl - al, applied)) title[cl - al] = 0;
    wcscat(title, want); wcscpy(applied, want);
}
static void t_s14_status(void) {
    char o[400]; StIn s;
    // host
    s = s14_in(ROLE_HOST); s.players = 1; s14_title(&s, "HOST", "", "", "", o, sizeof o); CHECK(!strcmp(o, " [HOST] hosting, waiting for players"), "host waiting: '%s'", o);
    s.players = 0; CHECK(st_state(&s) == ST_HOST_WAIT, "host with no roster yet: waiting");
    s.players = 3; s14_title(&s, "HOST", "", "", "Ann, Bob, Cy", o, sizeof o); CHECK(!strcmp(o, " [HOST] hosting: 3 players (Ann, Bob, Cy)"), "host with players: '%s'", o);
    s.players = 2; s14_title(&s, "HOST", "", "", "Ann, Bob", o, sizeof o); CHECK(!strcmp(o, " [HOST] hosting: 2 players (Ann, Bob)"), "host with one guest: '%s'", o);
    s.players = 1; CHECK(st_state(&s) == ST_HOST_WAIT, "everybody left: back to waiting");
    // guest
    s = s14_in(ROLE_GUEST); s14_title(&s, "GUEST", "", "", "", o, sizeof o); CHECK(!strcmp(o, " [GUEST] looking for host..."), "guest looking: '%s'", o);
    s.slot_state = 3; CHECK(st_state(&s) == ST_G_LOOKING, "control port not reachable (so far) after start: still looking");
    s.slot_state = 1; s.ctl_connected = 1; CHECK(st_state(&s) == ST_G_LOOKING, "slot received, no index yet: still looking");
    s.idx = 2; s14_title(&s, "GUEST", "Bob", "Carol", "", o, sizeof o); CHECK(!strcmp(o, " [GUEST] joined as Guest 2 (Bob) - host Carol"), "guest joined: '%s'", o);
    s14_title(&s, "GUEST", "Guest 2", "Carol", "", o, sizeof o); CHECK(!strcmp(o, " [GUEST] joined as Guest 2 - host Carol"), "default name Guest n is not repeated: '%s'", o);
    s14_title(&s, "GUEST", "", "Carol", "", o, sizeof o); CHECK(!strcmp(o, " [GUEST] joined as Guest 2 - host Carol"), "guest joined, own name unknown: '%s'", o);
    s.idx = 1; s.ever_joined = 1; s14_title(&s, "GUEST", "", "", "", o, sizeof o); CHECK(!strcmp(o, " [GUEST] joined as Guest 1 - host ?"), "joined, host name unknown yet: '%s'", o);
    s.ctl_connected = 0; s14_title(&s, "GUEST", "", "", "", o, sizeof o); CHECK(st_state(&s) == ST_G_LEFT && !strcmp(o, " [GUEST] left / host gone"), "control link lost after joining: '%s'", o);
    s.ctl_connected = 1; CHECK(st_state(&s) == ST_G_JOINED, "link back: joined again");
    s = s14_in(ROLE_GUEST); s.slot_state = 2; s.slot_reason = 2; s14_title(&s, "GUEST", "", "", "", o, sizeof o); CHECK(!strcmp(o, " [GUEST] host refused: wrong key"), "wrong key: '%s'", o);
    s.slot_reason = 1; s14_title(&s, "GUEST", "", "", "", o, sizeof o); CHECK(!strcmp(o, " [GUEST] host is full"), "full: '%s'", o);
    s.slot_state = 1; s.slot_reason = 1; CHECK(st_state(&s) == ST_G_LOOKING, "a later slot answer clears the refusal");
    s = s14_in(ROLE_GUEST); s.solo = 1; s14_title(&s, "GUEST", "", "", "", o, sizeof o); CHECK(!strcmp(o, " [GUEST] host not reachable - playing solo"), "solo: '%s'", o);
    s.slot_state = 2; s.ever_joined = 1; CHECK(st_state(&s) == ST_G_SOLO, "solo beats everything else");
    // version
    for (int r = 1; r <= 2; r++) { s = s14_in(r == 1 ? ROLE_HOST : ROLE_GUEST); s.dormant = 1; s.players = 3; s.idx = 2; s.ctl_connected = 1; s14_title(&s, r == 1 ? "HOST" : "GUEST", "x", "y", "n", o, sizeof o);
        CHECK(st_state(&s) == ST_VERSION && strstr(o, "mod inactive: game version differs"), "dormant overrides: '%s'", o); }
    s = s14_in(ROLE_GUEST); s.solo = 1; s.dormant = 1; CHECK(st_state(&s) == ST_VERSION, "dormant beats solo");
    // other roles
    s = s14_in(ROLE_OFF); CHECK(st_state(&s) == ST_NONE, "role off: no state"); s14_title(&s, "", "", "", "", o, sizeof o); CHECK(!o[0], "role off: empty tag");
    s.dormant = 1; CHECK(st_state(&s) == ST_NONE, "role off: never a tag, even if 'dormant' were set");
    s = s14_in(ROLE_PASSIVE); CHECK(st_state(&s) == ST_NONE, "passive: no state");
    s = s14_in(ROLE_STEAM_OBSERVE); s14_title(&s, "", "", "", "", o, sizeof o); CHECK(st_state(&s) == ST_OBSERVE && !strcmp(o, " [OBSERVE]"), "observe: '%s'", o);
    // custom label, long names, tiny buffers
    s = s14_in(ROLE_GUEST); s14_title(&s, "GUEST 1", "", "", "", o, sizeof o); CHECK(!strcmp(o, " [GUEST 1] looking for host..."), "custom label: '%s'", o);
    { char tiny[16]; s14_title(&s, "GUEST", "", "", "", tiny, sizeof tiny); CHECK(strlen(tiny) < sizeof tiny, "tiny buffer is cut and terminated"); }
    // every title is ASCII and short (without the names list)
    { StIn all[10]; for (int i = 0; i < 10; i++) all[i] = s14_in(ROLE_GUEST); all[0].solo = 1; all[1].slot_state = 2; all[1].slot_reason = 2; all[2].slot_state = 2; all[2].slot_reason = 1; all[3].dormant = 1; all[4].idx = 3; all[4].ctl_connected = 1;
      all[5].ever_joined = 1; all[6] = s14_in(ROLE_HOST); all[6].players = 8; all[7] = s14_in(ROLE_HOST);
      for (int i = 0; i < 9; i++) { s14_title(&all[i], "GUEST", "Ann", "Bob", "A, B, C", o, sizeof o); int ok = strlen(o) < 70; for (const char *p = o; *p; p++) if ((unsigned char)*p > 126 || (unsigned char)*p < 32) ok = 0; CHECK(ok, "title %d short and ASCII: '%s'", i, o); } }
    // state changes REPLACE the previous tag (they never pile up): walk through a whole guest session on a model title bar
    { wchar_t title[600] = L"Zombies Aren't Real", applied[320] = L""; const wchar_t *want[6] = { L" [GUEST] looking for host...", L" [GUEST] joined as Guest 2 (Bob) - host Carol", L" [GUEST] left / host gone", L" [GUEST] looking for host...", L" [GUEST] host is full", L" [GUEST] host refused: wrong key" };
      for (int i = 0; i < 6; i++) { s14_apply(title, applied, want[i]); wchar_t exp[600]; swprintf(exp, 600, L"Zombies Aren't Real%ls", want[i]); CHECK(!wcscmp(title, exp), "title after state %d: %ls", i, title); }
      wcscpy(title, L"Zombies Aren't Real"); /* the game reset its title: our tag is simply appended again */ s14_apply(title, applied, want[5]); CHECK(!wcscmp(title, L"Zombies Aren't Real [GUEST] host refused: wrong key"), "reset title: tag appended once"); }
    // a roster-driven host walk: waiting -> 2 -> 3 -> 1
    { StIn h = s14_in(ROLE_HOST); int seq[4] = { 1, 2, 3, 1 }; int want[4] = { ST_HOST_WAIT, ST_HOST_PLAYERS, ST_HOST_PLAYERS, ST_HOST_WAIT }; for (int i = 0; i < 4; i++) { h.players = seq[i]; CHECK(st_state(&h) == want[i], "host walk %d", i); } }
}
// simulated reachability check with a fake clock: every attempt costs `cost[outcome]` ms (a refusal returns fast, a timeout uses the whole budget); the loop is the one of guest_probe() in zarhook.c
static int s14_probe_sim(const int *outcomes, int n, int *elapsed_out, int *attempts_out) {
    int t = 0, res = RP_ERROR, a = 0;
    for (;;) {
        int rem = reach_budget(t); if (rem <= 0) break;
        res = a < n ? outcomes[a] : outcomes[n - 1]; a++;
        t += res == RP_TIMEOUT ? rem : res == RP_OK ? 3 : 20;       // refused / error: answered after ~20 ms; ok: ~3 ms; timeout: the whole budget given to select()
        int p = reach_pause(res); if (p < 0) break;
        if (reach_budget(t + p) <= 0) break;
        t += p;
    }
    *elapsed_out = t; *attempts_out = a; return res;
}
static void t_s14_reach(void) {
    int el, at;
    CHECK(reach_budget(0) == REACH_CAP_MS && reach_budget(1000) == 500 && reach_budget(REACH_CAP_MS) == 0 && reach_budget(REACH_CAP_MS - 30) == 0 && reach_budget(5000) == 0 && reach_budget(-5) == REACH_CAP_MS, "budget: the cap minus elapsed, never negative");
    CHECK(REACH_CAP_MS <= 1500, "hard cap is 1.5 s");
    CHECK(reach_pause(RP_OK) < 0 && reach_pause(RP_TIMEOUT) < 0 && reach_pause(RP_SKIPPED) < 0 && reach_pause(RP_REFUSED) > 0 && reach_pause(RP_ERROR) > 0, "pause: stop when decided, retry quick failures");
    // decisions
    CHECK(reach_supply(1, RP_OK) == 1, "host answered: join argument supplied");
    CHECK(reach_supply(1, RP_REFUSED) == 0 && reach_supply(1, RP_TIMEOUT) == 0 && reach_supply(1, RP_ERROR) == 0, "refused / timeout / error: withheld (solo)");
    CHECK(reach_supply(1, RP_SKIPPED) == 1, "host given as a name: not checked, old behaviour");
    CHECK(reach_supply(0, RP_REFUSED) == 1 && reach_supply(0, RP_TIMEOUT) == 1 && reach_supply(0, RP_ERROR) == 1, "solo_fallback = 0: always supplied (v12 behaviour)");
    CHECK(reach_supply(1, RP_NOT_RUN) == 0, "a check that did not run is not an answer");
    // simulated runs
    { int o[1] = { RP_OK }; CHECK(s14_probe_sim(o, 1, &el, &at) == RP_OK && at == 1 && el < 50, "answered at once: one attempt"); }
    { int o[1] = { RP_TIMEOUT }; CHECK(s14_probe_sim(o, 1, &el, &at) == RP_TIMEOUT && at == 1 && el <= REACH_CAP_MS, "silent host: one attempt, whole budget, total %d ms", el); }
    { int o[1] = { RP_REFUSED }; int r = s14_probe_sim(o, 1, &el, &at); CHECK(r == RP_REFUSED && at > 1 && el <= REACH_CAP_MS, "refused every time: retried within the cap (%d attempts, %d ms)", at, el); }
    { int o[3] = { RP_REFUSED, RP_REFUSED, RP_OK }; CHECK(s14_probe_sim(o, 3, &el, &at) == RP_OK && at == 3 && el < 500, "host comes up during the check: joined"); }
    { int o[2] = { RP_ERROR, RP_TIMEOUT }; CHECK(s14_probe_sim(o, 2, &el, &at) == RP_TIMEOUT && el <= REACH_CAP_MS, "error then timeout: total %d ms within the cap", el); }
    // the cap holds for every mix of outcomes (random sequences): total time never above the cap, attempts bounded
    { unsigned x = 12345; int worst = 0; for (int it = 0; it < 20000; it++) { int o[8]; for (int i = 0; i < 8; i++) { x = x * 1103515245u + 12345u; int r = (int)((x >> 16) % 4); o[i] = r == 0 ? RP_REFUSED : r == 1 ? RP_ERROR : r == 2 ? RP_TIMEOUT : RP_OK; }
        s14_probe_sim(o, 8, &el, &at); if (el > worst) worst = el; CHECK(el <= REACH_CAP_MS && at <= 12, "random mix %d: total %d ms, %d attempts", it, el, at); if (fails > 10) return; } CHECK(worst <= REACH_CAP_MS, "worst total %d ms", worst); }
    // names / ports through the existing helpers: the probe only handles IPv4 literals
    { unsigned long a; CHECK(ipv4_parse("192.168.1.20", &a) && !ipv4_parse("my-host.example.com", &a) && !ipv4_parse("", &a) && !ipv4_parse("1.2.3", &a), "IPv4 literal vs name"); }
    CHECK(reach_text(RP_OK)[0] && reach_text(RP_REFUSED)[0] && reach_text(RP_TIMEOUT)[0] && reach_text(RP_ERROR)[0] && reach_text(RP_SKIPPED)[0] && reach_text(99)[0], "texts exist");
}
static void t_s14_notice(void) {
    char fp[48], fp2[48], m[2048], m2[2048];
    vn_fingerprint(0x0123456789ABCDEFull, 0x9A0000, fp, sizeof fp); CHECK(!strcmp(fp, "0123456789abcdef-9a0000"), "fingerprint text '%s'", fp);
    vn_fingerprint(0x0123456789ABCDEFull, 0x9A0001, fp2, sizeof fp2); CHECK(strcmp(fp, fp2), "size is part of the fingerprint");
    CHECK(!vn_seen("", fp) && !vn_seen(NULL, fp) && !vn_seen("fp=abc\n", ""), "empty marker: not seen");
    size_t n = vn_add("", fp, m, sizeof m); CHECK(n == strlen(m) && !strcmp(m, "fp=0123456789abcdef-9a0000\n"), "first marker: '%s'", m);
    CHECK(vn_seen(m, fp) && !vn_seen(m, fp2), "seen: same fingerprint yes, other no");
    CHECK(!vn_seen("fp=0123456789abcdef-9a00000\n", fp) && !vn_seen("xfp=0123456789abcdef-9a0000\n", fp) && !vn_seen("fp=0123456789abcdef-9a000\n", fp), "no prefix / suffix matches");
    CHECK(vn_seen("fp=0123456789abcdef-9a0000\r\n", fp) && vn_seen("junk\nfp=0123456789abcdef-9a0000", fp), "CRLF and no trailing newline");
    vn_add(m, fp2, m2, sizeof m2); CHECK(vn_seen(m2, fp) && vn_seen(m2, fp2), "second fingerprint added, first kept");
    // at most VN_MAX lines: the oldest go first
    { char cur[2048] = "", nx[2048], f[48]; for (int i = 0; i < 40; i++) { vn_fingerprint((uint64_t)i, 1, f, sizeof f); vn_add(cur, f, nx, sizeof nx); strcpy(cur, nx); }
      int lines = 0; for (const char *p = cur; *p; p++) if (*p == '\n') lines++; CHECK(lines == VN_MAX, "marker keeps %d lines (has %d)", VN_MAX, lines);
      vn_fingerprint(39, 1, f, sizeof f); CHECK(vn_seen(cur, f), "newest kept"); vn_fingerprint(0, 1, f, sizeof f); CHECK(!vn_seen(cur, f), "oldest dropped"); }
    { char tiny[8]; CHECK(vn_add("", fp, tiny, sizeof tiny) == 0 && !tiny[0], "does not fit: empty result, terminated"); }
    // garbage in the marker file is ignored / dropped, never copied
    { char g[2048]; vn_add("hello\nfp=aaaa-1\nsecret=C:\\Users\\x\n", fp, g, sizeof g); CHECK(vn_seen(g, "aaaa-1") && vn_seen(g, fp) && !strstr(g, "secret") && !strstr(g, "hello"), "only fp= lines survive"); }
    // the "show once" decision as the notice thread makes it: show, remember, do not show again for the same exe, show for a new exe
    { char marker[2048] = "", nx[2048]; int shown = 0; const char *fps[5] = { "a-1", "a-1", "b-2", "b-2", "a-1" };
      for (int i = 0; i < 5; i++) if (!vn_seen(marker, fps[i])) { shown++; vn_add(marker, fps[i], nx, sizeof nx); strcpy(marker, nx); }
      CHECK(shown == 2, "message box decisions: shown %d times for 2 distinct fingerprints", shown); }
}
static void t_s14_cfg(void) {
    Cfg c; g_nenv = 0;
    modcfg_load(&c, NULL, envstub, NULL, 0); CHECK(c.solo_fallback == 1, "solo_fallback defaults to on");
    modcfg_load(&c, "role = guest\nsolo_fallback = 0\n", envstub, NULL, 0); CHECK(c.solo_fallback == 0 && c.role_id == ROLE_GUEST, "solo_fallback = 0 in zar.ini");
    modcfg_load(&c, "solo_fallback = 1\n", envstub, NULL, 0); CHECK(c.solo_fallback == 1, "solo_fallback = 1");
    g_envtab[0][0] = "ZAR_SOLO_FALLBACK"; g_envtab[0][1] = "0"; g_nenv = 1; modcfg_load(&c, "solo_fallback = 1\n", envstub, NULL, 0); CHECK(c.solo_fallback == 0, "environment beats the file"); g_nenv = 0;
    // the generated guest zar.ini of "Host a session.cmd" parses as intended (role guest, host address, key; everything else default)
    modcfg_load(&c, "role = guest\r\nhost = 203.0.113.7\r\nkey = AbCd1234\r\n", envstub, NULL, 0);
    CHECK(c.role_id == ROLE_GUEST && !strcmp(c.host, "203.0.113.7") && !strcmp(c.key, "AbCd1234") && c.solo_fallback && c.pool3 && c.plan3 && c.barfix && c.cursors && !c.debug && c.game_port == 27015 && c.ctl_port == 27017, "guest file as generated by the host tool");
    // arguments: unchanged by stage 14 (guest joins <host>:<game_port>, host hosts <game_port>)
    { char o[160]; args_suffix(ROLE_GUEST, "203.0.113.7", 27015, "game.exe", o, sizeof o); CHECK(!strcmp(o, " --coop-join 203.0.113.7:27015"), "guest argument '%s'", o); args_suffix(ROLE_HOST, "x", 27015, "game.exe", o, sizeof o); CHECK(!strcmp(o, " --coop-host 27015"), "host argument"); }
}
static void t_s14_logclass(void) { CHECK(log_class("REACH: host 127.0.0.1 control port 27017: the host answered") == LC_KEEP && log_class("SOLO: the host did not answer") == LC_KEEP && log_class("VERSION: the game's code differs") == LC_KEEP && log_class("VERSION notice: showing the message box once") == LC_KEEP, "stage 14 log lines are kept (not dropped as per-packet detail)"); }
static void t_s14_all(void) { t_s14_logclass(); t_s14_status(); t_s14_reach(); t_s14_notice(); t_s14_cfg(); printf("T-S14 status/reach/notice/cfg/logclass done\n"); }
