// tests_s9.inc (stage 9): slot negotiation (the guest no longer says whether it is guest 1), command-line synthesis, settings defaults, log policy + rotation, helpers.
#include "../mod/modcore.h"

// ---------------------------------------------------------------- slot negotiation
// a simulated guest: opens a control link with hello link 0 (auto), reads the SLOT answer, then (link 2) opens its data link with the preamble.
typedef struct { int cs; int link; int port; int reason; int idx; int g; } SGuest;
static void sg_read(SW *s, SGuest *gu, int cs) {                // parse what the host sent on control slot cs
    GCtl gc; memset(&gc, 0, sizeof gc); Fr *v; int nv; parse_all(s->ctl_out[cs].p, s->ctl_out[cs].len, &v, &nv);
    for (int i = 0; i < nv; i++) CHECK(gctl_frame(&gc, v[i].p, v[i].n), "guest rejects host control frame (kind %u)", v[i].p[0]);
    free_frs(v, nv);
    gu->link = gc.slot_link; gu->port = gc.slot_port; gu->reason = gc.slot_reason; gu->idx = gc.have_assign ? gc.idx : 0; s->ctl_out[cs].len = 0;
}
// returns 1 = joined (idx set), 0 = refused / busy (reason set)
static int sg_join(SW *s, SGuest *gu, uint64_t nonce, const char *key, int64_t now) {
    memset(gu, 0, sizeof *gu); gu->cs = -1;
    uint8_t f[100]; uint32_t n = ctl_enc_hello(f, 0, 1, 1, 0x1234, 1, nonce, (const uint8_t *)key, key ? strlen(key) : 0);
    int cs = sess_ctl_accept(&s->S, now); if (cs < 0) { gu->reason = SLOT_FULL; return 0; }
    gu->cs = cs; s->ctl_out[cs].len = 0;
    int ok = sess_ctl_frame(&s->S, cs, f, n);
    sg_read(s, gu, cs);
    if (!ok) { sess_ctl_closed(&s->S, cs); CHECK(gu->link == 0 && gu->reason >= 1 && gu->reason <= 3, "a refused hello must carry a refusal reason (got link %d reason %d)", gu->link, gu->reason); return 0; }
    CHECK(gu->link == 1 || gu->link == 2, "slot link %d", gu->link);
    CHECK(gu->port == (gu->link == 1 ? s->S.game_port : s->S.data_port), "slot port %d for link %d", gu->port, gu->link);
    if (gu->link == 1) { CHECK(gu->idx == 1, "link 1 must bind guest 1 at once (idx %d)", gu->idx); return 1; }
    int g = sess_data_accept(&s->S, now); CHECK(g >= 2, "data slot for link 2");
    uint8_t x[100]; uint32_t xn = xjoin_enc(x, nonce, (const uint8_t *)key, key ? strlen(key) : 0);
    CHECK(sess_data_first(&s->S, g, x, xn), "preamble accepted");
    int pl = gu->link, pp = gu->port; sg_read(s, gu, cs); gu->link = pl; gu->port = pp; CHECK(gu->idx == g && g >= 2, "extra guest bound idx %d (data slot %d)", gu->idx, g); gu->g = g; return 1;
}
static void t_s9_slot(void) {
    SW *s = sw_new("k3y"); s->S.game_port = 27015; s->S.data_port = 27016; SGuest gu[NG_MAX + 2]; int64_t now = 1000;
    // empty host: first guest = link 1; before its game connects (s1 not up) the next one is told to retry
    CHECK(sg_join(s, &gu[0], 1, "k3y", now) && gu[0].link == 1 && gu[0].idx == 1, "first guest must get link 1");
    CHECK(!sg_join(s, &gu[1], 2, "k3y", now + 10) && gu[1].reason == SLOT_BUSY, "second guest while guest 1's game is not connected: busy (reason %d)", gu[1].reason);
    s->S.s1_up = 1;                                          // guest 1's game connected
    CHECK(sg_join(s, &gu[1], 2, "k3y", now + 20) && gu[1].link == 2 && gu[1].idx == 2, "second guest: link 2, index 2");
    for (int k = 2; k < NG_MAX; k++) { CHECK(sg_join(s, &gu[k], 10 + (uint64_t)k, "k3y", now + 30) && gu[k].link == 2 && gu[k].idx == 1 + k, "guest %d: link 2, index %d (got %d/%d)", k + 1, 1 + k, gu[k].link, gu[k].idx); }
    CHECK(sess_count(&s->S) == NG_MAX, "all %d slots used (%d)", NG_MAX, sess_count(&s->S));
    CHECK(!sg_join(s, &gu[NG_MAX], 99, "k3y", now + 40) && gu[NG_MAX].reason == SLOT_FULL, "eighth guest must be told 'full' (reason %d)", gu[NG_MAX].reason);
    // guest 1 leaves (control link and game connection gone): the next one that asks is guest 1 again
    sess_ctl_closed(&s->S, gu[0].cs); s->S.s1_up = 0;
    CHECK(!sess_connected(&s->S, 1), "guest 1 gone");
    SGuest again; CHECK(sg_join(s, &again, 123, "k3y", now + 50) && again.link == 1 && again.idx == 1, "after guest 1 left the next guest becomes guest 1 again");
    // a middle extra guest leaves: its slot is reused by the next extra guest, lowest first
    s->S.s1_up = 1; sess_data_closed(&s->S, 4);
    SGuest re; CHECK(sg_join(s, &re, 124, "k3y", now + 60) && re.link == 2 && re.idx == 4, "freed extra slot 4 reused (got %d)", re.idx);
    // wrong / missing key -> refused with reason 'bad key' (explicit text for the player)
    free(s); s = sw_new("k3y"); s->S.game_port = 27015; s->S.data_port = 27016;
    SGuest bad; CHECK(!sg_join(s, &bad, 5, "nope", now + 70) && bad.reason == SLOT_BADKEY, "wrong key: reason %d", bad.reason);
    CHECK(!sg_join(s, &bad, 6, NULL, now + 71) && bad.reason == SLOT_BADKEY, "missing key: reason %d", bad.reason);
    free(s);
    // a guest-1 reservation whose game never connects stops blocking the others after G1_WAIT_MS
    s = sw_new(NULL); s->S.game_port = 1; s->S.data_port = 2;
    CHECK(sg_join(s, &gu[0], 1, NULL, 0) && gu[0].link == 1, "g1 reserved");
    CHECK(!sg_join(s, &gu[1], 2, NULL, G1_WAIT_MS - 1) && gu[1].reason == SLOT_BUSY, "still busy just before the wait ends");
    CHECK(sg_join(s, &gu[1], 3, NULL, G1_WAIT_MS + 1) && gu[1].link == 2, "stuck guest-1 reservation no longer holds the others up");
    free(s);
    // explicit links (development override / old behaviour) still work next to auto guests; a second explicit guest-1 is still refused
    s = sw_new(NULL); s->S.game_port = 27015; s->S.data_port = 27016;
    { uint8_t f[100]; uint32_t n = ctl_enc_hello(f, 1, 1, 1, 0x1234, 1, 0, NULL, 0); int c1 = sess_ctl_accept(&s->S, 0); CHECK(sess_ctl_frame(&s->S, c1, f, n), "explicit g1"); int c2 = sess_ctl_accept(&s->S, 0); CHECK(!sess_ctl_frame(&s->S, c2, f, n), "explicit second g1 refused"); sess_ctl_closed(&s->S, c2); }
    s->S.s1_up = 1; CHECK(sg_join(s, &gu[1], 9, NULL, 5) && gu[1].link == 2 && gu[1].idx == 2, "auto guest next to an explicit guest 1");
    free(s);
    // the host game's guest-1 connection exists but no guest-1 control link is bound (a guest-1 without this mod / dropped control link): the next auto guest is an extra guest
    s = sw_new(NULL); s->S.game_port = 1; s->S.data_port = 2; s->S.s1_up = 1;
    CHECK(sg_join(s, &gu[0], 1, NULL, 0) && gu[0].link == 2 && gu[0].idx == 2, "S1 up without a guest-1 control link: link 2 (got link %d idx %d)", gu[0].link, gu[0].idx);
    // no guest 1 at all: the extra slots (NG_MAX-1) fill up, the next one is told "full"
    free(s); s = sw_new(NULL); s->S.game_port = 1; s->S.data_port = 2; s->S.s1_up = 1;
    for (int k = 0; k < NG_MAX - 1; k++) CHECK(sg_join(s, &gu[k], 50 + (uint64_t)k, NULL, 0) && gu[k].idx == 2 + k, "extra guest %d without guest 1", k);
    CHECK(!sg_join(s, &gu[NG_MAX], 99, NULL, 0) && gu[NG_MAX].reason == SLOT_FULL, "all extra slots used: full (reason %d)", gu[NG_MAX].reason); free(s);
    // random join / leave / s1 sequences: invariants (link 1 <=> index 1, unique indices, never two guest-1 links, counts consistent)
    for (int run = 0; run < 400; run++) {
        s = sw_new(run & 1 ? "kk" : NULL); s->S.game_port = 5; s->S.data_port = 6; SGuest act[NG_MAX + 1]; memset(act, 0, sizeof act); int live[NG_MAX + 1] = { 0 }; int64_t t = 0; uint64_t nonce = 1;
        for (int step = 0; step < 60; step++) {
            t += (int64_t)nr(3000); int op = (int)nr(10);
            if (op < 6) {
                SGuest g; int ok = sg_join(s, &g, nonce++, run & 1 ? "kk" : NULL, t);
                if (ok) { CHECK(g.idx >= 1 && g.idx <= NG_MAX && !live[g.idx], "index %d handed out twice", g.idx); CHECK((g.link == 1) == (g.idx == 1), "link %d / idx %d", g.link, g.idx); live[g.idx] = 1; act[g.idx] = g; if (g.idx == 1 && nr(4)) s->S.s1_up = 1; }
                else CHECK(g.reason == SLOT_BUSY || g.reason == SLOT_FULL, "refusal reason %d", g.reason);
            } else if (op < 8) { int i = 1 + (int)nr(NG_MAX); if (live[i]) { if (i == 1) { sess_ctl_closed(&s->S, act[1].cs); s->S.s1_up = 0; } else sess_data_closed(&s->S, i); live[i] = 0; } }
            else s->S.s1_up = (int)nr(2) && live[1];
            int cnt = 0; for (int i = 1; i <= NG_MAX; i++) { cnt += live[i]; CHECK(!!sess_connected(&s->S, i) == !!live[i], "connected(%d) %d vs model %d", i, sess_connected(&s->S, i), live[i]); }
            CHECK(sess_count(&s->S) == cnt, "count");
        }
        free(s);
    }
    // the SLOT frame parser: strict
    { uint8_t f[8]; CtlSlot sl; uint32_t n = ctl_enc_slot(f, 2, 3, 27016); CHECK(ctl_parse_slot(f, n, &sl) && sl.link == 2 && sl.port == 27016 && sl.count == 3, "slot round trip");
      for (uint32_t cut = 0; cut < n; cut++) CHECK(!ctl_parse_slot(f, cut, &sl), "truncated slot accepted");
      n = ctl_enc_slot(f, 3, 0, 5); CHECK(!ctl_parse_slot(f, n, &sl), "link 3 accepted"); n = ctl_enc_slot(f, 1, 0, 0); CHECK(!ctl_parse_slot(f, n, &sl), "link 1 without port accepted");
      n = ctl_enc_slot(f, 0, 0, 0); CHECK(!ctl_parse_slot(f, n, &sl), "refusal without reason accepted"); n = ctl_enc_slot(f, 0, 2, 5); CHECK(!ctl_parse_slot(f, n, &sl), "refusal with a port accepted");
      n = ctl_enc_slot(f, 0, 2, 0); CHECK(ctl_parse_slot(f, n, &sl) && sl.link == 0 && sl.reason == 2, "refusal round trip"); n = ctl_enc_slot(f, 1, NG_MAX + 1, 5); CHECK(!ctl_parse_slot(f, n, &sl), "count over max accepted");
      for (int i = 0; i < 20000; i++) { uint8_t r[8]; rnd_bytes(r, 8); (void)ctl_parse_slot(r, nr(9), &sl); GCtl g; memset(&g, 0, sizeof g); r[0] = K_P3_SLOT; (void)gctl_frame(&g, r, nr(9)); } }
    printf("T-S9a slot negotiation: first guest = link 1 (game port), later guests = link 2 (DLL data port) in index order, busy while guest 1's game is still connecting (and after %d ms no longer), full after %d guests, guest 1 slot reusable after it leaves, freed extra slots reused lowest-first, wrong/missing key gets a 'bad key' answer, explicit links still work, 400 random join/leave/connect sequences keep link<->index, uniqueness and counts consistent; SLOT frame parser strict + fuzzed\n", G1_WAIT_MS, NG_MAX);
}

// ---------------------------------------------------------------- command-line synthesis
static void t_s9_args(void) {
    char o[200]; size_t n;
    n = args_suffix(ROLE_HOST, "ignored", 27015, "C:\\g\\zombies-arent-real.exe", o, sizeof o); CHECK(n == strlen(o) && !strcmp(o, " --coop-host 27015"), "host args '%s'", o);
    n = args_suffix(ROLE_GUEST, "192.168.1.20", 27015, "zombies-arent-real.exe", o, sizeof o); CHECK(!strcmp(o, " --coop-join 192.168.1.20:27015"), "guest args '%s'", o);
    n = args_suffix(ROLE_GUEST, "friend-pc.example.net", 30000, "x.exe -windowed", o, sizeof o); CHECK(!strcmp(o, " --coop-join friend-pc.example.net:30000"), "guest args with host name '%s'", o);
    CHECK(args_suffix(ROLE_HOST, "h", 27015, "x.exe --coop-host 27015", o, sizeof o) == 0 && !o[0], "player's own --coop-host kept as is");
    CHECK(args_suffix(ROLE_GUEST, "h", 27015, "x.exe --coop-join 1.2.3.4:27015", o, sizeof o) == 0, "player's own --coop-join kept as is");
    CHECK(args_suffix(ROLE_GUEST, "h", 27015, "x.exe --coop-host 27015", o, sizeof o) == 0, "any existing coop argument blocks synthesis");
    CHECK(args_suffix(ROLE_OFF, "h", 27015, "x.exe", o, sizeof o) == 0 && args_suffix(ROLE_PASSIVE, "h", 27015, "x.exe", o, sizeof o) == 0, "off / passive never add arguments");
    const char *badh[] = { "", "a b", "a\"b", "a;b", "a&b", "-x --coop-host 1", "host:port", "ho\tst", "a|b", "a%b", NULL };
    for (int i = 0; badh[i]; i++) CHECK(args_suffix(ROLE_GUEST, badh[i], 27015, "x.exe", o, sizeof o) == 0, "unsafe host text '%s' accepted", badh[i]);
    CHECK(args_suffix(ROLE_HOST, "h", 0, "x.exe", o, sizeof o) == 0 && args_suffix(ROLE_HOST, "h", 70000, "x.exe", o, sizeof o) == 0, "bad port");
    char tiny[8]; CHECK(args_suffix(ROLE_HOST, "h", 27015, "x.exe", tiny, sizeof tiny) == 0 && !tiny[0], "too small buffer: nothing");
    char cl[300]; snprintf(cl, sizeof cl, "x.exe%s", " "); snprintf(o, sizeof o, "x");           // the full command line = original + suffix; tokenising it gives exactly two more tokens
    n = args_suffix(ROLE_GUEST, "10.0.0.2", 27015, cl, o, sizeof o); strcat(cl, o); int tok = 0; for (char *p = strtok(cl, " "); p; p = strtok(NULL, " ")) tok++; CHECK(tok == 3 && n > 0, "tokens %d", tok);
    printf("T-S9b command line: --coop-host <game_port> / --coop-join <host>:<game_port> appended only for host/guest and only if the player gave neither; unsafe host text, bad ports and a too small buffer produce nothing\n");
}

// ---------------------------------------------------------------- settings
static const char *g_envtab[16][2]; static int g_nenv;
static int envstub(const char *name, char *out, size_t n) { for (int i = 0; i < g_nenv; i++) if (!strcmp(g_envtab[i][0], name) && g_envtab[i][1][0]) { strncpy(out, g_envtab[i][1], n - 1); out[n - 1] = 0; return 1; } return 0; }
static void t_s9_cfg(void) {
    Cfg c; g_nenv = 0;
    modcfg_load(&c, NULL, envstub, NULL, 0);
    CHECK(c.role_id == ROLE_OFF && c.role_known, "no zar.ini: role off");
    CHECK(c.pool3 && c.plan3 && c.barfix && c.strict && !c.no_merge && !c.debug && c.link == 0, "defaults: pool3/plan3/barfix on, strict on, debug off, link auto");
    CHECK(c.data_port == 27016 && c.ctl_port == 27017 && c.game_port == 27015 && !strcmp(c.bind, "127.0.0.1") && !strcmp(c.host, "127.0.0.1") && !c.key[0], "default ports / bind / host");
    modcfg_load(&c, "", envstub, NULL, 0); CHECK(c.role_id == ROLE_OFF, "empty file: off");
    modcfg_load(&c, "; role = host\n# role = host\n", envstub, NULL, 0); CHECK(c.role_id == ROLE_OFF, "commented role: off");
    modcfg_load(&c, "role = host\r\nbind = 0.0.0.0\r\nkey = \"abc-123\"\r\n[x]\r\ndata_port = 30000\r\n", envstub, NULL, 0);
    CHECK(c.role_id == ROLE_HOST && !strcmp(c.bind, "0.0.0.0") && !strcmp(c.key, "abc-123") && c.data_port == 30000 && c.pool3 && c.plan3, "host ini (CRLF, quoted key, section line ignored)");
    modcfg_load(&c, "ROLE=Guest\nhost=10.1.2.3\n", envstub, NULL, 0); CHECK(c.role_id == ROLE_GUEST && !strcmp(c.host, "10.1.2.3") && !strcmp(c.src[1], "ini"), "guest ini, case-insensitive");
    modcfg_load(&c, "role = banana\n", envstub, NULL, 0); CHECK(c.role_id == ROLE_OFF && !c.role_known, "unknown role = off, flagged");
    modcfg_load(&c, "role = host\ndata_port = 99999\ncontrol_port = abc\n", envstub, NULL, 0); CHECK(c.data_port == 27016 && c.ctl_port == 27017, "bad ports fall back to defaults");
    modcfg_load(&c, "role = guest\npool3 = 0\nplan3 = 0\nbarfix = 0\ndebug = 1\nlink = 2\n", envstub, NULL, 0); CHECK(!c.pool3 && !c.plan3 && !c.barfix && c.debug && c.link == 2, "flags from ini");
    g_envtab[0][0] = "ZAR_ROLE"; g_envtab[0][1] = "guest"; g_envtab[1][0] = "ZAR_DEBUG"; g_envtab[1][1] = "1"; g_envtab[2][0] = "ZAR_LINK"; g_envtab[2][1] = "1"; g_nenv = 3;
    modcfg_load(&c, "role = off\ndebug = 0\n", envstub, NULL, 0); CHECK(c.role_id == ROLE_GUEST && c.debug && c.link == 1 && !strcmp(c.src[0], "env"), "environment overrides the file");
    g_nenv = 0; g_envtab[0][1] = ""; g_nenv = 1; modcfg_load(&c, "role = host\n", envstub, NULL, 0); CHECK(c.role_id == ROLE_HOST, "empty environment variable = not set"); g_nenv = 0;
    modcfg_load(&c, "role = guest\n", envstub, "1.2.3.4", 27015); CHECK(!strcmp(c.host, "1.2.3.4") && c.join_port == 27015 && !strcmp(c.src[1], "--coop-join"), "--coop-join supplies the default host");
    CHECK(ROLE_OFF != ROLE_PASSIVE && ROLE_OFF != ROLE_HOST && ROLE_OFF != ROLE_GUEST, "role ids distinct");
    int k; CHECK(role_parse("OFF", &k) == ROLE_OFF && k && role_parse("passive", &k) == ROLE_PASSIVE && role_parse("guest1", &k) == ROLE_GUEST && role_parse("", &k) == ROLE_OFF && !k, "role_parse");
    unsigned long a; CHECK(ipv4_parse("127.0.0.1", &a) && (a & 0xFF) == 127 && (a >> 24) == 1, "ipv4 127.0.0.1"); CHECK(ipv4_parse("0.0.0.0", &a) && a == 0, "ipv4 0.0.0.0"); CHECK(ipv4_parse("192.168.1.20", &a) && (a & 0xFF) == 192 && (a >> 24) == 20, "ipv4 192.168.1.20");
    const char *bad[] = { "", "1.2.3", "1.2.3.4.5", "256.1.1.1", "a.b.c.d", "1.2.3.4x", "1..3.4", "1111.1.1.1", NULL }; for (int i = 0; bad[i]; i++) CHECK(!ipv4_parse(bad[i], &a), "bad ipv4 '%s' accepted", bad[i]);
    printf("T-S9c settings: role off unless the file/environment says host|guest|passive (unknown text = off), pool3/plan3/barfix default on and debug off, ports/bind/host defaults, CRLF / quotes / sections / comments, bad numbers ignored, environment beats file, empty variable = unset, IPv4 parser\n");
}

// ---------------------------------------------------------------- log policy + rotation
static void t_s9_log(void) {
    const char *keep[] = { "SESSION: control link 0 bound to guest 1", "ROSTER 2 player(s): host=\"A\", g1=\"B\"", "HASHCHECK tick=5 host=1 g2=2 MISMATCH", "POOLCHECK pool=g2 tick=1 a=1 MISMATCH",
        "STALL host tick=3 has not advanced", "POOL3 enabled (host and guest 1 agree)", "POOL3 disabled (guest 2 has ZAR_POOL3 off)", "PLAN3 flag is ON (role host)", "PLAN3 disabled (x)",
        "POOL3 INVARIANT VIOLATION: x", "EXCEPTION in hk_cmd post-processing", "LEADERBOARD: score upload BLOCKED", "SLOT: control link 0 gets link 1", "ARGS: supplying x", "CONFIG zar.ini=found role=host",
        "role=host -> host", "SUMMARY state checks so far", "G3 relay: connection closed (dropped)", "hook send: target=1 create=MH_OK", "FIXUP-SKIPPED tick=1 seq=2", "PLAN3 WARN g1 x" };
    for (unsigned i = 0; i < sizeof keep / sizeof *keep; i++) CHECK(log_class(keep[i]) == LC_KEEP, "must be kept: %s", keep[i]);
    const char *drop[] = { "CMD_G1 host-origin tick=5 orig_seq=3 -> g1_seq=4 len=8", "SEAL_G1 A=4 B=5", "FIXUP foreign cmd tick=1 seq=2 origin=g2 orig_seq=3: queue entry side 0 -> 1", "KEY_REWRITE own tick=1 seq=2 -> key=0x01000002",
        "POOL3 EXEC origin=g2 kind=3 item=4 pool=g2 side=1 key=0x01000001 stock 3 -> 2 (n=4)", "PLAN3 PLAN rev=4 host_ack=3 (batch 1..3) -> g1 ack=3", "PLAN3 EDIT g1 orig_counter=3 -> merged=9", "G1 Cmd(4) len=25 -> forwarded to extra guests unchanged (yes)",
        "PLAN3 DUMP [x] kind=Plan(13) len=40", "send sock=12 req=20 res=20 data=00" };
    for (unsigned i = 0; i < sizeof drop / sizeof *drop; i++) CHECK(log_class(drop[i]) == LC_DROP, "must be dropped without debug: %s", drop[i]);
    CHECK(log_class("HASHCHECK tick=1 host=a g2=a MATCH") == LC_SAMPLE && log_class("POOLCHECK pool=g2 tick=1 host=a g1=a MATCH") == LC_SAMPLE && log_class("HASHCHECK_G1 tick=1 host=a g1=a MATCH") == LC_SAMPLE, "MATCH lines are sampled");
    int kept = 0; for (unsigned long i = 1; i <= 10000; i++) kept += sample_keep(i); CHECK(kept == 3 + 20, "sample keeps first 3 and every 500th: %d of 10000", kept);
    // rotation: invariants over random directories
    for (int run = 0; run < 3000; run++) {
        int n = (int)nr(40); LogFile f[40]; unsigned char del[40]; int maxk = 1 + (int)nr(14); uint64_t maxb = nr(4) == 0 ? 100 : (uint64_t)nr(5000);
        for (int i = 0; i < n; i++) { f[i].mtime = (int64_t)nr(100000); f[i].size = nr(1200); }
        int d = logrot_plan(f, n, maxk, maxb, del); int kept2 = 0; uint64_t bytes = 0, newest_kept = 0; int newest = -1, dd = 0;
        for (int i = 0; i < n; i++) { if (del[i]) dd++; else { kept2++; bytes += f[i].size; } }
        CHECK(d == dd, "return value"); CHECK(kept2 <= maxk - 1 || (maxk == 1 && kept2 == 0), "kept %d with max_keep %d (one slot is for the new log)", kept2, maxk); CHECK(bytes <= maxb, "kept %llu bytes > %llu", (unsigned long long)bytes, (unsigned long long)maxb);
        // everything deleted is older-or-equal than something kept, unless nothing fits; and no kept file is older than a deleted one that would have fit before it
        int64_t oldest_kept = INT64_MAX; for (int i = 0; i < n; i++) if (!del[i] && f[i].mtime < oldest_kept) oldest_kept = f[i].mtime;
        for (int i = 0; i < n; i++) if (del[i] && kept2 > 0) { (void)newest; (void)newest_kept; if (f[i].mtime > oldest_kept) { /* a newer file was deleted: only allowed if it alone could not fit */ uint64_t b2 = 0; for (int j = 0; j < n; j++) if (!del[j] && f[j].mtime >= f[i].mtime) b2 += f[j].size; CHECK(b2 + f[i].size > maxb || kept2 >= maxk - 1, "a newer file was deleted although there was room"); } }
    }
    LogFile ex[3] = { { 10, 100 }, { 30, 100 }, { 20, 100 } }; unsigned char dl[3]; int dn = logrot_plan(ex, 3, 3, 1000, dl); CHECK(dn == 1 && dl[0] && !dl[1] && !dl[2], "max_keep 3 leaves 2 (+ the new file): the oldest goes (%d %d %d)", dl[0], dl[1], dl[2]);
    dn = logrot_plan(ex, 3, 12, 250, dl); CHECK(dn == 1 && dl[0], "byte cap 250: the oldest of three 100-byte files goes"); dn = logrot_plan(ex, 0, 12, 1, dl); CHECK(dn == 0, "empty");
    printf("T-S9d log policy: per-packet / per-command / per-frame lines dropped without debug; SESSION, ROSTER, mismatches, STALL, enable/disable, violations, LEADERBOARD, SLOT, ARGS, summaries kept; MATCH lines sampled (first 3, every 500th); rotation keeps the newest files within count (%d) and byte limits (3000 random directories)\n", 12);
}

static void t_s9_all(void) { t_s9_slot(); t_s9_args(); t_s9_cfg(); t_s9_log(); }
