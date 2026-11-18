// included by test.c: stage 20 tests (mod 18.0) - the hosting view and host form after the simplification: no address box / list / DETECT / address COPY / invite text / "This PC only" mode;
// the one calm reachability line shows the ACTUAL ports; the JOIN form has no invite tip; the password rules are untouched.
static void s20_flat(char *t) { for (; *t; t++) if (*t == '\n') *t = ' '; }
static void s20_view(Ui *u, ZarSnapshot *s, int state, int gp, int dp, int cp, int w, int h) {
    ui_init(u, "18.0"); u->open = 1; u->page = PG_HOST; strcpy(u->host_key, "Zx9Secr3tKey"); *s = s19_snap(state, 4); s->game_port = gp; s->data_port = dp; s->ctl_port = cp; s19_build(u, s, w, h);
}
static void t_s20_all(void) {
    printf("-- stage 20 tests (simplified host views, mod 18.0) --\n");
    Ui u; ZarSnapshot s; char t[4000];
    s20_view(&u, &s, ZS_HOSTING_WAIT, 27015, 27016, 27017, 1280, 720); s19_alltext(&s19_draw, t, sizeof t); s20_flat(t);
    CHECK(strstr(t, "forward TCP ports 27015-27017") && strstr(t, "no forwarding needed"), "S20 hosting view: port line with the default ports: %s", t);
    CHECK(!strstr(t, "INVITE") && !strstr(t, "Your address") && !strstr(t, "DETECT") && !strstr(t, "This PC only") && !strstr(t, "192.168.1.20") && !strstr(t, "10.0.0.5") && !strstr(t, "public address"), "S20 hosting view: nothing about addresses / invites / modes: %s", t);
    CHECK(u.nw == 4 && s19_w(&u, W_CLOSE) && s19_w(&u, W_SHOWKEY) && s19_w(&u, W_COPYKEY) && s19_w(&u, W_STOP), "S20 hosting view widgets: close, show, copy password, stop only (%d)", u.nw);
    CHECK(strstr(t, "Password") && strstr(t, "PLAYERS") && strstr(t, "waiting"), "S20 hosting view has status, password, players");
    s20_view(&u, &s, ZS_HOSTING_WAIT, 28015, 28016, 28017, 1280, 720); s19_alltext(&s19_draw, t, sizeof t); s20_flat(t); CHECK(strstr(t, "forward TCP ports 28015-28017") && !strstr(t, "27015"), "S20 hosting view follows a non-default game port: %s", t);
    s20_view(&u, &s, ZS_HOSTING_WAIT, 30000, 31000, 31001, 1280, 720); s19_alltext(&s19_draw, t, sizeof t); s20_flat(t); CHECK(strstr(t, "30000, 31000 and 31001"), "S20 hosting view with non-consecutive ports lists them: %s", t);
    // the form: its own ports (from the engine's settings via the glue), no mode choice
    ui_init(&u, "18.0"); u.open = 1; u.page = PG_HOST; u.form_game = 28015; u.form_data = 28016; u.form_ctl = 28017; s = s19_snap(ZS_IDLE, 4); s19_build(&u, &s, 1280, 720); s19_alltext(&s19_draw, t, sizeof t); s20_flat(t);
    CHECK(u.view == V_HOST_FORM && strstr(t, "forward TCP ports 28015-28017") && !strstr(t, "This PC only") && !strstr(t, "Friends on other PCs") && !s19_w(&u, W_LAN0) && !s19_w(&u, W_LAN1) && s19_w(&u, W_HPASS) && s19_w(&u, W_HSHOW) && s19_w(&u, W_NEWKEY) && s19_w(&u, W_START) && s19_w(&u, W_BACK), "S20 host form: %s", t);
    ui_init(&u, "18.0"); u.open = 1; u.page = PG_HOST; s19_build(&u, &s, 1280, 720); s19_alltext(&s19_draw, t, sizeof t); s20_flat(t); CHECK(strstr(t, "forward TCP ports 27015-27017") != NULL, "S20 host form default ports");
    // the join form has no invite tip and no invite parsing; pasting is plain text into that field
    ui_init(&u, "18.0"); u.open = 1; u.page = PG_JOIN; s19_build(&u, &s, 1280, 720); s19_alltext(&s19_draw, t, sizeof t); s20_flat(t); CHECK(!strstr(t, "invite") && !strstr(t, "Tip"), "S20 join form without invite tip: %s", t);
    { const char *why; UiField f; memset(&f, 0, sizeof f); f.max = 63; f.mode = 0; CHECK(!uf_paste(&f, "Join my game, address 1.2.3.4, password abc", &why) && f.len == 0, "S20 an invite-like text is not parsed (rejected as a plain address paste)"); }
    // 8 players at 800x600: everything fits, unclipped (also at 1280x720, 1920x1080)
    static const int sz[][2] = { { 800, 600 }, { 1280, 720 }, { 1920, 1080 }, { 1024, 768 } };
    for (int i = 0; i < 4; i++) { s20_view(&u, &s, ZS_HOSTING, 27015, 27016, 27017, sz[i][0], sz[i][1]); s.players = 8; for (int k = 0; k < 8; k++) { s.roster[k].present = 1; s.roster[k].index = k; snprintf(s.roster[k].name, sizeof s.roster[k].name, "Player %d", k); s.roster[k].latency_ms = 20; } s.modified = 1; s19_build(&u, &s, sz[i][0], sz[i][1]);
        CHECK(!u.clipped && !s19_draw.overflow && u.px >= 0 && u.px + u.pw <= sz[i][0] && u.py >= 0 && u.py + u.ph <= sz[i][1], "S20 hosting with 8 players + leaderboard note at %dx%d: clipped=%d", sz[i][0], sz[i][1], u.clipped); s19_alltext(&s19_draw, t, sizeof t); s20_flat(t); CHECK(strstr(t, "Player 7") && strstr(t, "uploaded") && strstr(t, "forward TCP ports"), "S20 %dx%d shows all 8 players, the note and the port line", sz[i][0], sz[i][1]); }
    // password rules unchanged: masked unless Show
    for (int show = 0; show < 2; show++) { s20_view(&u, &s, ZS_HOSTING_WAIT, 27015, 27016, 27017, 1280, 720); u.show_k = show; s19_build(&u, &s, 1280, 720); s19_alltext(&s19_draw, t, sizeof t); s20_flat(t); CHECK((strstr(t, "Zx9Secr3tKey") != NULL) == show, "S20 password drawn only with Show (show=%d)", show); }
}
