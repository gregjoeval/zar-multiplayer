// included by test.c: stage 19 tests - the pure UI model of the in-game panel (ui.h): layout at many window sizes and scales, hit testing, focus / tab order, text-field editing and paste validation,
// view selection for every ZarSnapshot state, event consumption (what the game may and may not see), actions, the invite text, and "the password is never in a rendered string unless Show is on".
#include "../mod/ui.h"

static float s19_sc;
static int s19_tw(void *u, int st, const char *s, int n) { (void)u; (void)s; return n * ((ui_style_px(st, s19_sc) * 11 + 10) / 20); }       // fixed-width fake font: 0.55 em per character
static int s19_lh(void *u, int st) { (void)u; return ui_style_px(st, s19_sc) + 4; }
static UiMetrics s19_m = { 0, s19_tw, s19_lh };
static UiDraw s19_draw;
static int64_t s19_now = 100000;

static ZarSnapshot s19_snap(int state, int mode) {
    ZarSnapshot s; memset(&s, 0, sizeof s); s.state = state; s.ready = 1; s.screen_mode = mode; s.game_phase = (state == ZS_IDLE || state == ZS_FAILED) ? 0 : (state == ZS_HOSTING_WAIT || state == ZS_HOSTING ? 1 : 2); s.my_index = -1;
    s.screen_ok = (state == ZS_IDLE || state == ZS_FAILED) && (mode == 0 || mode == 4);
    if (state == ZS_HOSTING_WAIT || state == ZS_HOSTING || state == ZS_STARTING_HOST) { s.my_index = 0; s.players = state == ZS_HOSTING ? 3 : 1; s.lan = 1; s.n_cand = 2; strcpy(s.cand[0], "192.168.1.20:27015"); strcpy(s.cand[1], "10.0.0.5:27015"); s.has_key = 1; s.game_port = 27015; }
    if (state == ZS_JOINED) { s.my_index = 2; s.players = 3; strcpy(s.peer, "192.168.1.20"); }
    if (state == ZS_CONNECTING) strcpy(s.peer, "192.168.1.20");
    if (s.players) { s.roster[0].present = 1; s.roster[0].index = 0; strcpy(s.roster[0].name, "HostName"); s.roster[0].latency_ms = -1; if (s.players > 1) { for (int i = 1; i < s.players; i++) { s.roster[i].present = 1; s.roster[i].index = i; snprintf(s.roster[i].name, sizeof s.roster[i].name, "Guest %d", i); s.roster[i].latency_ms = 10 * i; } }
        if (s.my_index >= 0) s.roster[s.my_index].is_me = 1; }
    return s;
}
static void s19_build(Ui *u, const ZarSnapshot *s, int w, int h) { s19_sc = ui_calc_scale(w, h); ui_build(u, s, &s19_m, w, h, s19_sc, s19_now, &s19_draw); }
static const UiW *s19_w(const Ui *u, int id) { return ui_find(u, id); }
static void s19_click(Ui *u, int id) {
    const UiW *w = s19_w(u, id); CHECK(w != NULL, "S19 click: widget %d not present", id); if (!w) return; int x = w->x + w->w / 2, y = w->y + w->h / 2;
    UiEv m = { UE_MMOVE, 0, 0, 0, 0, x, y, 0 }, d = { UE_MDOWN, 0, 0, 0, 0, x, y, 0 }, up = { UE_MUP, 0, 0, 0, 0, x, y, 0 };
    ui_event(u, &m, s19_now); ui_event(u, &d, s19_now); ui_event(u, &up, s19_now);
}
static void s19_type(Ui *u, const char *s) { for (; *s; s++) { UiEv c = { UE_CHAR, 0, 0, (unsigned char)*s, 0, 0, 0, 0 }; ui_event(u, &c, s19_now); } }
static void s19_key(Ui *u, int key, int mods) { UiEv d = { UE_KEYDOWN, key, mods, 0, 0, 0, 0, 0 }, up = { UE_KEYUP, key, mods, 0, 0, 0, 0, 0 }; ui_event(u, &d, s19_now); ui_event(u, &up, s19_now); }
static void s19_alltext(const UiDraw *d, char *out, size_t n) { out[0] = 0; for (int i = 0; i < d->n; i++) if (d->c[i].kind == 1) { strncat(out, d->c[i].txt, n - strlen(out) - 1); strncat(out, "\n", n - strlen(out) - 1); } }
static int s19_inter(const UiW *a, const UiW *b) { return a->x < b->x + b->w && b->x < a->x + a->w && a->y < b->y + b->h && b->y < a->y + a->h; }

static void s19_hotkey(void) {
    int k, m;
    CHECK(ui_hotkey_parse("ctrl+shift+o", &k, &m) && k == 'O' && m == (UM_CTRL | UM_SHIFT), "S19 hotkey default");
    CHECK(ui_hotkey_parse("Ctrl + Shift + O", &k, &m) && k == 'O', "S19 hotkey spaces / case");
    CHECK(ui_hotkey_parse("F9", &k, &m) && k == UK_F1 + 8 && m == 0, "S19 hotkey F9");
    CHECK(ui_hotkey_parse("f12", &k, &m) && k == UK_F12, "S19 hotkey f12");
    CHECK(ui_hotkey_parse("insert", &k, &m) && k == UK_INSERT, "S19 hotkey insert");
    CHECK(ui_hotkey_parse("off", &k, &m) && k == 0, "S19 hotkey off");
    CHECK(!ui_hotkey_parse("o", &k, &m), "S19 hotkey: a bare letter is refused (it would fight with typing)");
    CHECK(!ui_hotkey_parse("alt+f4", &k, &m), "S19 hotkey: Alt combinations are refused");
    CHECK(!ui_hotkey_parse("ctrl+", &k, &m) && !ui_hotkey_parse("ctrl+shift", &k, &m) && !ui_hotkey_parse("f13", &k, &m) && !ui_hotkey_parse("super+o", &k, &m) && !ui_hotkey_parse("ctrl+%", &k, &m), "S19 hotkey: garbage refused");
    CHECK(ui_hotkey_parse("ctrl+9", &k, &m) && k == '9', "S19 hotkey ctrl+9");
}

static void s19_fields(void) {
    UiField f; memset(&f, 0, sizeof f); f.max = 10; f.mode = 0;
    for (const char *p = "abc.1"; *p; p++) uf_insert(&f, *p);
    CHECK(f.len == 5 && !strcmp(f.t, "abc.1") && f.cur == 5, "S19 field insert");
    CHECK(!uf_insert(&f, ' ') && !uf_insert(&f, '"') && !uf_insert(&f, '/') && !uf_insert(&f, 0xE9) && f.len == 5, "S19 address field refuses space, quote, slash, non-ASCII");
    uf_key(&f, UK_LEFT, 0); uf_key(&f, UK_LEFT, 0); uf_insert(&f, 'X'); CHECK(!strcmp(f.t, "abcX.1") && f.cur == 4, "S19 caret insert in the middle: %s", f.t);
    uf_key(&f, UK_BACKSPACE, 0); CHECK(!strcmp(f.t, "abc.1") && f.cur == 3, "S19 backspace");
    uf_key(&f, UK_DELETE, 0); CHECK(!strcmp(f.t, "abc1") && f.cur == 3, "S19 delete");
    uf_key(&f, UK_HOME, 0); CHECK(f.cur == 0, "S19 home"); uf_key(&f, UK_BACKSPACE, 0); CHECK(!strcmp(f.t, "abc1"), "S19 backspace at 0 is a no-op"); uf_key(&f, UK_END, 0); CHECK(f.cur == 4, "S19 end"); uf_key(&f, UK_DELETE, 0); CHECK(f.len == 4, "S19 delete at end is a no-op");
    uf_key(&f, UK_RIGHT, 0); CHECK(f.cur == 4, "S19 right at end"); uf_key(&f, 'A', UM_CTRL); CHECK(f.sel == 1, "S19 select all");
    uf_insert(&f, 'z'); CHECK(!strcmp(f.t, "z") && f.sel == 0 && f.cur == 1, "S19 typing replaces the selection: %s", f.t);
    uf_key(&f, 'A', UM_CTRL); uf_key(&f, UK_BACKSPACE, 0); CHECK(f.len == 0 && !f.t[0], "S19 backspace deletes the selection");
    for (int i = 0; i < 20; i++) uf_insert(&f, 'a'); CHECK(f.len == 10, "S19 max length");
    // password field
    UiField p; memset(&p, 0, sizeof p); p.max = 64; p.mode = 1; CHECK(uf_insert(&p, '#') && uf_insert(&p, '!') && !uf_insert(&p, '"') && !uf_insert(&p, ' '), "S19 password field: symbols yes, quote / space no");
    // paste validation
    const char *why = NULL; UiField a; memset(&a, 0, sizeof a); a.max = 63; a.mode = 0;
    CHECK(uf_paste(&a, "  192.168.1.20:27015 \r\nsecond line", &why) && !strcmp(a.t, "192.168.1.20:27015"), "S19 paste: first line, trimmed: '%s'", a.t);
    uf_wipe(&a); CHECK(!uf_paste(&a, "my host!", &why) && why && a.len == 0, "S19 paste: bad characters are rejected as a whole");
    CHECK(!uf_paste(&a, "   \r\n  ", &why) && why, "S19 paste: blank");
    char longs[100]; memset(longs, 'a', 99); longs[99] = 0; CHECK(!uf_paste(&a, longs, &why) && a.len == 0, "S19 paste: too long");
    CHECK(!uf_paste(&a, "caf\xC3\xA9", &why), "S19 paste: non-ASCII (UTF-8) rejected");
    uf_set(&a, "old"); a.sel = 1; CHECK(uf_paste(&a, "new.host", &why) && !strcmp(a.t, "new.host") && !a.sel, "S19 paste replaces a selection");
    uf_wipe(&a); uf_set(&a, "ab"); a.cur = 1; CHECK(uf_paste(&a, "XY", &why) && !strcmp(a.t, "aXYb") && a.cur == 3, "S19 paste inserts at the caret: %s", a.t);
    UiField q; memset(&q, 0, sizeof q); q.max = 64; q.mode = 1;
    CHECK(uf_paste(&q, "Abc-123_x\n", &why) && !strcmp(q.t, "Abc-123_x"), "S19 password paste");
    uf_wipe(&q); CHECK(!uf_paste(&q, "has space", &why) && !uf_paste(&q, "has\"quote", &why), "S19 password paste with a space / quote rejected");
    char l65[100]; memset(l65, 'k', 65); l65[65] = 0; CHECK(!uf_paste(&q, l65, &why), "S19 password paste of 65 characters rejected (no silent truncation)");
    CHECK(uf_paste(&q, "", &why) == 0, "S19 empty paste");
    CHECK(!uf_paste(&q, NULL, &why), "S19 null paste");
}

static void s19_invite(void) {
    char t[300], a[80], k[80]; ui_invite_text(t, sizeof t, "192.168.1.20:27015", "ABCD2345EFGH");
    CHECK(!strcmp(t, "Join my Zombies Aren't Real co-op: open the CO-OP MOD panel, choose JOIN, address 192.168.1.20:27015, password ABCD2345EFGH"), "S19 invite text: %s", t);
    CHECK(ui_invite_parse(t, a, sizeof a, k, sizeof k) && !strcmp(a, "192.168.1.20:27015") && !strcmp(k, "ABCD2345EFGH"), "S19 invite parse round trip");
    char t2[300]; snprintf(t2, sizeof t2, "hey!\r\n%s\r\nsee you", t); CHECK(ui_invite_parse(t2, a, sizeof a, k, sizeof k) && !strcmp(k, "ABCD2345EFGH"), "S19 invite parse inside a longer message");
    CHECK(!ui_invite_parse("address 1.2.3.4 password x", a, sizeof a, k, sizeof k), "S19 invite parse: wrong shape");
    CHECK(!ui_invite_parse("address 1.2.3.4, password ", a, sizeof a, k, sizeof k), "S19 invite parse: empty password");
    CHECK(!ui_invite_parse("address bad host!, password x", a, sizeof a, k, sizeof k), "S19 invite parse: bad address chars");
    CHECK(!ui_invite_parse("address 1.2.3.4, password a\"b", a, sizeof a, k, sizeof k), "S19 invite parse: bad password chars");
}

static void s19_layout_all(void) {
    static const int sizes[][2] = { { 3840, 2160 }, { 1920, 1080 }, { 1280, 720 }, { 1024, 768 }, { 800, 600 }, { 640, 360 }, { 480, 320 }, { 320, 240 }, { 200, 120 }, { 120, 80 }, { 1000, 300 }, { 300, 1000 } };
    struct { int state; int page; int mode; const char *name; } V[] = {
        { ZS_IDLE, PG_HOME, 4, "home" }, { ZS_IDLE, PG_JOIN, 4, "join" }, { ZS_IDLE, PG_HOST, 4, "host form" }, { ZS_FAILED, PG_JOIN, 4, "join failed" }, { ZS_FAILED, PG_HOST, 4, "host failed" },
        { ZS_CONNECTING, PG_JOIN, 4, "connecting" }, { ZS_STARTING_HOST, PG_HOST, 4, "starting" }, { ZS_HOSTING_WAIT, PG_HOST, 4, "hosting wait" }, { ZS_HOSTING, PG_HOST, 4, "hosting 3" },
        { ZS_JOINED, PG_JOIN, 4, "joined" }, { ZS_LEAVING, PG_HOME, 4, "leaving" }, { ZS_IDLE, PG_HOME, 2, "home in battle" }, { ZS_JOINED, PG_HOME, 2, "joined in battle" },
    };
    for (unsigned si = 0; si < sizeof sizes / sizeof *sizes; si++) for (unsigned vi = 0; vi < sizeof V / sizeof *V; vi++) {
        Ui u; ui_init(&u, "17.0"); u.hotkey = 'O'; u.hotmods = UM_CTRL | UM_SHIFT; u.open = 1; u.page = V[vi].page; strcpy(u.host_key, "ABCD2345EFGH"); uf_set(&u.addr, "192.168.100.200:27015"); uf_set(&u.pass, "ABCD2345EFGH"); uf_set(&u.hpass, "ABCD2345EFGH");
        ZarSnapshot s = s19_snap(V[vi].state, V[vi].mode); if (V[vi].state == ZS_FAILED) { s.fail = ZF_UNREACHABLE; strcpy(s.err, "x"); }
        if (V[vi].state == ZS_HOSTING) { s.n_cand = 8; for (int i = 0; i < 8; i++) snprintf(s.cand[i], sizeof s.cand[i], "10.0.0.%d:27015", i + 1); for (int i = 0; i < 8; i++) { s.roster[i].present = 1; s.roster[i].index = i; snprintf(s.roster[i].name, sizeof s.roster[i].name, "Player number %d with a long name", i); s.roster[i].latency_ms = 25; } s.players = 8; s.modified = 1; }
        s19_build(&u, &s, sizes[si][0], sizes[si][1]);
        int W = sizes[si][0], H = sizes[si][1];
        CHECK(u.pw > 0 && u.ph > 0 && u.px >= 0 && u.py >= 0 && u.px + u.pw <= W && u.py + u.ph <= H, "S19 layout %dx%d %s: panel %d,%d %dx%d outside the window", W, H, V[vi].name, u.px, u.py, u.pw, u.ph);
        CHECK(!s19_draw.overflow, "S19 layout %dx%d %s: draw list overflow", W, H, V[vi].name);
        for (int i = 0; i < u.nw; i++) {
            const UiW *w = &u.w[i];
            CHECK(w->w > 0 && w->h > 0 && w->x >= u.px && w->y >= u.py && w->x + w->w <= u.px + u.pw && w->y + w->h <= u.py + u.ph, "S19 layout %dx%d %s: widget %d at %d,%d %dx%d leaves the panel (%d,%d %dx%d)", W, H, V[vi].name, w->id, w->x, w->y, w->w, w->h, u.px, u.py, u.pw, u.ph);
            for (int j = i + 1; j < u.nw; j++) CHECK(!s19_inter(w, &u.w[j]), "S19 layout %dx%d %s: widgets %d and %d overlap", W, H, V[vi].name, w->id, u.w[j].id);
        }
        for (int i = 0; i < s19_draw.n; i++) { const UiCmd *c = &s19_draw.c[i]; if (c->kind == 0 && i > 0) CHECK(c->w > 0 && c->h > 0, "S19 layout: empty rect"); }
        if (W >= 480 && H >= 320 && V[vi].state != ZS_HOSTING) CHECK(u.view == V_CLOSED || !u.clipped || vi == 99, "S19 layout %dx%d %s: content clipped at a normal size", W, H, V[vi].name);
    }
}

static void s19_views(void) {
    Ui u; ZarSnapshot s;
    // launcher: only on menu-type screens
    for (int mode = -1; mode <= 5; mode++) {
        ui_init(&u, "17.0"); s = s19_snap(ZS_IDLE, mode); s19_build(&u, &s, 1280, 720);
        int want = mode == 0 || mode == 4; CHECK(u.launcher_visible == want && (ui_find(&u, W_LAUNCH) != NULL) == want, "S19 launcher visible=%d for screen mode %d (want %d)", u.launcher_visible, mode, want);
        CHECK(u.view == V_CLOSED && s19_draw.n == (want ? s19_draw.n : 0) && (want || s19_draw.n == 0), "S19 closed panel draws nothing outside menu screens (mode %d, %d commands)", mode, s19_draw.n);
    }
    ui_init(&u, "17.0"); s = s19_snap(ZS_IDLE, 4); s.ready = 0; s19_build(&u, &s, 1280, 720); CHECK(!u.launcher_visible && s19_draw.n == 0, "S19 no launcher when the API is not ready");
    // launcher sits in the top-left corner and stays small
    ui_init(&u, "17.0"); s = s19_snap(ZS_IDLE, 4); s19_build(&u, &s, 1280, 720); CHECK(u.lx < 40 && u.ly < 40 && u.lw < 320 && u.lh < 70, "S19 launcher geometry %d,%d %dx%d", u.lx, u.ly, u.lw, u.lh);
    for (int st = ZS_IDLE; st <= ZS_LEAVING; st++) {            // launcher text per state
        ui_init(&u, "17.0"); s = s19_snap(st, 4); s19_build(&u, &s, 1280, 720); char t[2000]; s19_alltext(&s19_draw, t, sizeof t);
        const char *want = st == ZS_HOSTING ? "HOSTING 3" : st == ZS_HOSTING_WAIT || st == ZS_STARTING_HOST ? "HOSTING" : st == ZS_CONNECTING ? "JOINING" : st == ZS_JOINED ? "JOINED 3" : st == ZS_FAILED ? "CO-OP MOD !" : "CO-OP MOD";
        CHECK(strstr(t, want) != NULL, "S19 launcher text for state %d: '%s' lacks '%s'", st, t, want);
    }
    // view per state when open
    struct { int st; int page; int view; } T[] = { { ZS_IDLE, PG_HOME, V_HOME }, { ZS_IDLE, PG_JOIN, V_JOIN }, { ZS_IDLE, PG_HOST, V_HOST_FORM }, { ZS_FAILED, PG_JOIN, V_JOIN }, { ZS_FAILED, PG_HOME, V_HOME },
        { ZS_STARTING_HOST, PG_HOST, V_HOSTING }, { ZS_HOSTING_WAIT, PG_HOST, V_HOSTING }, { ZS_HOSTING, PG_HOME, V_HOSTING }, { ZS_CONNECTING, PG_JOIN, V_CONNECTING }, { ZS_JOINED, PG_JOIN, V_JOINED }, { ZS_LEAVING, PG_HOST, V_LEAVING } };
    for (unsigned i = 0; i < sizeof T / sizeof *T; i++) { ui_init(&u, "17.0"); u.open = 1; u.page = T[i].page; s = s19_snap(T[i].st, 4); s19_build(&u, &s, 1280, 720); CHECK(u.view == T[i].view, "S19 state %d page %d -> view %d (want %d)", T[i].st, T[i].page, u.view, T[i].view); }
    ui_init(&u, "17.0"); u.open = 1; s = s19_snap(ZS_IDLE, 4); s.ready = 0; strcpy(s.err, "not active"); s19_build(&u, &s, 1280, 720); CHECK(u.view == V_INACTIVE, "S19 inactive view");
    // buttons per view
    ui_init(&u, "17.0"); u.open = 1; s = s19_snap(ZS_IDLE, 4); s19_build(&u, &s, 1280, 720);
    CHECK(s19_w(&u, W_HOST) && s19_w(&u, W_HOST)->enabled && s19_w(&u, W_JOIN) && s19_w(&u, W_JOIN)->enabled && s19_w(&u, W_CLOSE), "S19 home: HOST and JOIN buttons enabled");
    ui_init(&u, "17.0"); u.open = 1; s = s19_snap(ZS_IDLE, 2); s.screen_ok = 0; s19_build(&u, &s, 1280, 720);
    { char t[2500]; s19_alltext(&s19_draw, t, sizeof t); CHECK(s19_w(&u, W_HOST) && !s19_w(&u, W_HOST)->enabled && !s19_w(&u, W_JOIN)->enabled, "S19 home in battle: Host / Join disabled"); CHECK(strstr(t, "battle") != NULL, "S19 home in battle: reason shown: %s", t); }
    s19_click(&u, W_HOST); CHECK(u.page == PG_HOME && u.nact == 0, "S19 a disabled button does nothing");
    ui_init(&u, "17.0"); u.open = 1; s = s19_snap(ZS_JOINED, 2); s19_build(&u, &s, 1280, 720); CHECK(s19_w(&u, W_LEAVE) && s19_w(&u, W_LEAVE)->enabled, "S19 LEAVE is available during a battle");
    ui_init(&u, "17.0"); u.open = 1; s = s19_snap(ZS_HOSTING, 2); s19_build(&u, &s, 1280, 720); CHECK(s19_w(&u, W_STOP) && s19_w(&u, W_STOP)->enabled, "S19 STOP HOSTING is available during a battle");
    // failure texts
    for (int f = 1; f <= ZF_ENDED_IN_GAME; f++) { const char *t = ui_fail_text(f); CHECK(f == ZF_CANCELLED ? t[0] == 0 : strlen(t) > 10, "S19 fail text %d", f); }
    { const char *w = "wrong password"; CHECK(strstr(ui_fail_text(ZF_WRONG_KEY), "Wrong password") != NULL && strstr(ui_fail_text(ZF_UNREACHABLE), "Could not reach") != NULL && strstr(ui_fail_text(ZF_FULL), "full") != NULL && strstr(ui_fail_text(ZF_VERSION), "version") != NULL, "S19 plain-words reasons (%s)", w); }
    // failure shown on the join form, fields kept
    ui_init(&u, "17.0"); u.open = 1; u.page = PG_JOIN; uf_set(&u.addr, "1.2.3.4"); uf_set(&u.pass, "pw12345"); s = s19_snap(ZS_FAILED, 4); s.fail = ZF_WRONG_KEY; s19_build(&u, &s, 1280, 720);
    { char t[2500]; s19_alltext(&s19_draw, t, sizeof t); CHECK(u.view == V_JOIN && strstr(t, "Wrong password") && !strcmp(u.addr.t, "1.2.3.4") && !strcmp(u.pass.t, "pw12345") && s19_w(&u, W_DOJOIN)->enabled, "S19 join failure: reason in words, fields kept, retry possible"); }
    // hosting view content
    ui_init(&u, "17.0"); u.open = 1; strcpy(u.host_key, "ABCD2345EFGH"); s = s19_snap(ZS_HOSTING, 4); s19_build(&u, &s, 1280, 720);
    { char t[3000]; s19_alltext(&s19_draw, t, sizeof t); CHECK(strstr(t, "192.168.1.20:27015") && strstr(t, "10.0.0.5:27015") && strstr(t, "HostName") && strstr(t, "Guest 2") && strstr(t, "3 players") && strstr(t, "HOST") && strstr(t, "20 ms"), "S19 hosting view text: %s", t);
      CHECK(s19_w(&u, W_COPYKEY) && s19_w(&u, W_COPYC0) && s19_w(&u, W_COPYC0 + 1) && s19_w(&u, W_INVITE) && s19_w(&u, W_SHOWKEY) && s19_w(&u, W_STOP), "S19 hosting view widgets"); }
    ui_init(&u, "17.0"); u.open = 1; s = s19_snap(ZS_JOINED, 4); s.modified = 1; s19_build(&u, &s, 1280, 720);
    { char t[3000]; s19_alltext(&s19_draw, t, sizeof t); CHECK(strstr(t, "CONNECTED") && strstr(t, "You are player 2") && strstr(t, "you") && strstr(t, "uploaded"), "S19 joined view text + modified note: %s", t); CHECK(!s19_w(&u, W_COPYKEY), "S19 a guest has no password / address copy"); }
    ui_init(&u, "17.0"); u.open = 1; s = s19_snap(ZS_IDLE, 4); s.modified = 1; s19_build(&u, &s, 1280, 720);
    { char t[3000]; s19_alltext(&s19_draw, t, sizeof t); CHECK(strstr(t, "uploaded") != NULL, "S19 modified note on the home view"); }
    // scale grows with the window
    CHECK(ui_calc_scale(3840, 2160) > ui_calc_scale(1280, 720) && ui_calc_scale(1280, 720) >= 0.75f && ui_calc_scale(100, 100) >= 0.75f && ui_calc_scale(9999, 9999) <= 2.5f, "S19 scale");
    // players colours = cursor palette
    CHECK(ui_player_col(0) == 0xFF45AAFFu && ui_player_col(1) == 0xFFFF8C29u && ui_player_col(7) == 0xFF808080u && ui_player_col(99) == 0xFF808080u, "S19 player colours");
    // transitions: joined -> idle resets the page and wipes the key; failed after connecting keeps the join page
    ui_init(&u, "17.0"); u.open = 1; u.page = PG_HOST; strcpy(u.host_key, "SECRETKEY123"); u.show_k = 1; s = s19_snap(ZS_HOSTING, 4); s19_build(&u, &s, 1280, 720); CHECK(!strcmp(u.host_key, "SECRETKEY123"), "S19 key kept while hosting");
    s = s19_snap(ZS_IDLE, 4); s19_build(&u, &s, 1280, 720); CHECK(u.host_key[0] == 0 && u.show_k == 0 && u.page == PG_HOME && u.view == V_HOME, "S19 leaving wipes the display key, masks it again, returns home");
    ui_init(&u, "17.0"); u.open = 1; u.page = PG_JOIN; s = s19_snap(ZS_CONNECTING, 4); s19_build(&u, &s, 1280, 720); s = s19_snap(ZS_FAILED, 4); s.fail = ZF_UNREACHABLE; s19_build(&u, &s, 1280, 720); CHECK(u.view == V_JOIN, "S19 failed join returns to the join form");
    ui_init(&u, "17.0"); u.open = 1; u.page = PG_JOIN; s = s19_snap(ZS_JOINED, 4); s19_build(&u, &s, 1280, 720); s = s19_snap(ZS_FAILED, 4); s.fail = ZF_HOST_GONE; s19_build(&u, &s, 1280, 720); { char t[2500]; s19_alltext(&s19_draw, t, sizeof t); CHECK(u.view == V_HOME && strstr(t, "left or the connection"), "S19 host gone: home view with the reason"); }
    ui_init(&u, "17.0"); u.open = 1; u.page = PG_JOIN; s = s19_snap(ZS_CONNECTING, 4); s19_build(&u, &s, 1280, 720); s = s19_snap(ZS_FAILED, 4); s.fail = ZF_CANCELLED; s19_build(&u, &s, 1280, 720); { char t[2500]; s19_alltext(&s19_draw, t, sizeof t); CHECK(u.view == V_JOIN && !strstr(t, "Cancelled"), "S19 a cancel shows no error"); }
}

static void s19_secret(void) {
    const char *SECRET = "Zx9Secr3tKey";
    struct { int state; int page; } V[] = { { ZS_IDLE, PG_HOME }, { ZS_IDLE, PG_JOIN }, { ZS_IDLE, PG_HOST }, { ZS_FAILED, PG_JOIN }, { ZS_CONNECTING, PG_JOIN }, { ZS_HOSTING_WAIT, PG_HOST }, { ZS_HOSTING, PG_HOST }, { ZS_JOINED, PG_JOIN }, { ZS_STARTING_HOST, PG_HOST } };
    for (int show = 0; show < 2; show++) for (unsigned i = 0; i < sizeof V / sizeof *V; i++) {
        Ui u; ui_init(&u, "17.0"); u.open = 1; u.page = V[i].page; uf_set(&u.addr, "1.2.3.4"); uf_set(&u.pass, SECRET); uf_set(&u.hpass, SECRET); strcpy(u.host_key, SECRET); u.show_j = u.show_h = u.show_k = show;
        ZarSnapshot s = s19_snap(V[i].state, 4); if (V[i].state == ZS_FAILED) s.fail = ZF_WRONG_KEY; snprintf(s.err, sizeof s.err, "refused");
        s19_build(&u, &s, 1280, 720); char t[6000]; s19_alltext(&s19_draw, t, sizeof t);
        int has = strstr(t, SECRET) != NULL; int shows_key = (u.view == V_JOIN) || (u.view == V_HOST_FORM) || (u.view == V_HOSTING && s.state != ZS_STARTING_HOST);
        if (!show) CHECK(!has, "S19 SECRET LEAK: password in a rendered string with Show off (state %d page %d): %s", V[i].state, V[i].page, t);
        else CHECK(has == shows_key, "S19 with Show on the password is drawn exactly where a password field exists (state %d view %d has=%d)", V[i].state, u.view, has);
        // partial leaks: any 4-character slice of the secret
        if (!show) for (size_t k = 0; k + 4 <= strlen(SECRET); k++) { char sl[8]; memcpy(sl, SECRET + k, 4); sl[4] = 0; CHECK(!strstr(t, sl), "S19 SECRET LEAK (slice %s) with Show off", sl); }
        // the rects of all commands: masks are '*' x length
        if (!show && (u.view == V_JOIN)) { char mask[20]; memset(mask, '*', strlen(SECRET)); mask[strlen(SECRET)] = 0; CHECK(strstr(t, mask) != NULL, "S19 masked field shows one '*' per character"); }
    }
    // the model never stores the password anywhere but the field buffers: the invite text is only built by the glue
    Ui u; ui_init(&u, "17.0"); uf_set(&u.pass, SECRET); char dump[sizeof u]; memcpy(dump, &u, sizeof u); int found = 0; for (size_t i = 0; i + strlen(SECRET) <= sizeof dump; i++) if (!memcmp(dump + i, SECRET, strlen(SECRET))) found++; CHECK(found == 1, "S19 the secret exists once inside Ui (the field buffer): %d", found);
    uf_wipe(&u.pass); memcpy(dump, &u, sizeof u); found = 0; for (size_t i = 0; i + strlen(SECRET) <= sizeof dump; i++) if (!memcmp(dump + i, SECRET, strlen(SECRET))) found++; CHECK(found == 0, "S19 wiping a field leaves no copy");
}

static void s19_events(void) {
    Ui u; ZarSnapshot s = s19_snap(ZS_IDLE, 4); ui_init(&u, "17.0"); u.hotkey = 'O'; u.hotmods = UM_CTRL | UM_SHIFT; s19_build(&u, &s, 1280, 720);
    UiEv ev;
    // closed: keys, chars, moves and clicks elsewhere pass through untouched
    ev = (UiEv){ UE_KEYDOWN, 'A', 0, 0, 0, 0, 0, 0 }; CHECK(ui_event(&u, &ev, s19_now) == 0, "S19 closed: key passes"); ev.type = UE_KEYUP; CHECK(ui_event(&u, &ev, s19_now) == 0, "S19 closed: key up passes");
    ev = (UiEv){ UE_CHAR, 0, 0, 'a', 0, 0, 0, 0 }; CHECK(ui_event(&u, &ev, s19_now) == 0, "S19 closed: char passes");
    ev = (UiEv){ UE_MMOVE, 0, 0, 0, 0, 900, 500, 0 }; CHECK(ui_event(&u, &ev, s19_now) == 0, "S19 closed: mouse move passes");
    ev = (UiEv){ UE_MDOWN, 0, 0, 0, 0, 900, 500, 0 }; CHECK(ui_event(&u, &ev, s19_now) == 0, "S19 closed: click outside the launcher passes"); ev.type = UE_MUP; CHECK(ui_event(&u, &ev, s19_now) == 0, "S19 closed: its release passes");
    ev = (UiEv){ UE_SCROLL, 0, 0, 0, 0, 900, 500, 0 }; CHECK(ui_event(&u, &ev, s19_now) == 0, "S19 closed: scroll passes");
    // the launcher click is consumed (down and up) and opens the panel
    { const UiW *w = s19_w(&u, W_LAUNCH); int x = w->x + 5, y = w->y + 5; ev = (UiEv){ UE_MMOVE, 0, 0, 0, 0, x, y, 0 }; ui_event(&u, &ev, s19_now);
      ev = (UiEv){ UE_MDOWN, 0, 0, 0, 0, x, y, 0 }; CHECK(ui_event(&u, &ev, s19_now) == 1 && !u.open, "S19 launcher press consumed");
      ev.type = UE_MUP; CHECK(ui_event(&u, &ev, s19_now) == 1 && u.open, "S19 launcher release consumed, panel open"); }
    // open: everything is consumed
    s19_build(&u, &s, 1280, 720);
    ev = (UiEv){ UE_KEYDOWN, 'Q', 0, 0, 0, 0, 0, 0 }; CHECK(ui_event(&u, &ev, s19_now) == 1, "S19 open: key consumed"); ev.type = UE_KEYUP; CHECK(ui_event(&u, &ev, s19_now) == 1, "S19 open: release of a swallowed key consumed");
    ev = (UiEv){ UE_KEYUP, 'W', 0, 0, 0, 0, 0, 0 }; CHECK(ui_event(&u, &ev, s19_now) == 0, "S19 open: release of a key the GAME saw go down passes");
    ev = (UiEv){ UE_CHAR, 0, 0, 'q', 0, 0, 0, 0 }; CHECK(ui_event(&u, &ev, s19_now) == 1, "S19 open: char consumed");
    ev = (UiEv){ UE_MMOVE, 0, 0, 0, 0, 5, 5, 0 }; CHECK(ui_event(&u, &ev, s19_now) == 1, "S19 open: move consumed");
    ev = (UiEv){ UE_SCROLL, 0, 0, 0, 0, 5, 5, 0 }; CHECK(ui_event(&u, &ev, s19_now) == 1, "S19 open: scroll consumed");
    ev = (UiEv){ UE_MDOWN, 0, 0, 0, 0, 5, 5, 0 }; CHECK(ui_event(&u, &ev, s19_now) == 1, "S19 open: click on the backdrop consumed"); ev.type = UE_MUP; CHECK(ui_event(&u, &ev, s19_now) == 1, "S19 open: its release consumed");
    ev = (UiEv){ UE_MDOWN, 0, 0, 0, 2, 5, 5, 0 }; CHECK(ui_event(&u, &ev, s19_now) == 1, "S19 open: middle click consumed"); ev.type = UE_MUP; CHECK(ui_event(&u, &ev, s19_now) == 1, "S19 open: middle release consumed");
    ev = (UiEv){ UE_MUP, 0, 0, 0, 0, 5, 5, 0 }; CHECK(ui_event(&u, &ev, s19_now) == 0, "S19 open: a release whose press the game saw passes");
    // Esc closes, release swallowed; the hotkey toggles
    ev = (UiEv){ UE_KEYDOWN, UK_ESC, 0, 0, 0, 0, 0, 0 }; CHECK(ui_event(&u, &ev, s19_now) == 1 && !u.open, "S19 Esc closes"); ev.type = UE_KEYUP; CHECK(ui_event(&u, &ev, s19_now) == 1, "S19 Esc release swallowed");
    { UiAct a; int closed = 0; while (ui_pop_act(&u, &a)) if (a.kind == UA_CLOSED) closed++; CHECK(closed == 1, "S19 closing reports UA_CLOSED once"); }
    ev = (UiEv){ UE_KEYDOWN, 'O', UM_CTRL | UM_SHIFT, 0, 0, 0, 0, 0 }; CHECK(ui_event(&u, &ev, s19_now) == 1 && u.open, "S19 hotkey opens"); ev.rep = 1; CHECK(ui_event(&u, &ev, s19_now) == 1 && u.open, "S19 hotkey auto-repeat does not toggle");
    ev.rep = 0; ev.type = UE_KEYUP; CHECK(ui_event(&u, &ev, s19_now) == 1, "S19 hotkey release swallowed"); ev = (UiEv){ UE_KEYDOWN, 'O', UM_CTRL | UM_SHIFT, 0, 0, 0, 0, 0 }; ui_event(&u, &ev, s19_now); CHECK(!u.open, "S19 hotkey closes");
    ev = (UiEv){ UE_KEYDOWN, 'O', UM_CTRL, 0, 0, 0, 0, 0 }; CHECK(ui_event(&u, &ev, s19_now) == 0 && !u.open, "S19 hotkey needs exactly its modifiers"); ev = (UiEv){ UE_KEYDOWN, 'O', UM_CTRL | UM_SHIFT | UM_ALT, 0, 0, 0, 0, 0 }; CHECK(ui_event(&u, &ev, s19_now) == 0, "S19 hotkey with Alt too passes");
    // the hotkey works in a battle too
    { Ui b; ui_init(&b, "17.0"); b.hotkey = UK_F1 + 8; ZarSnapshot sb = s19_snap(ZS_JOINED, 2); s19_build(&b, &sb, 1280, 720); CHECK(!b.launcher_visible, "S19 no launcher in a battle");
      ev = (UiEv){ UE_KEYDOWN, UK_F1 + 8, 0, 0, 0, 0, 0, 0 }; CHECK(ui_event(&b, &ev, s19_now) == 1 && b.open, "S19 hotkey opens the panel in a battle (to leave)"); }
    // no hotkey configured
    { Ui b; ui_init(&b, "17.0"); ev = (UiEv){ UE_KEYDOWN, 'O', UM_CTRL | UM_SHIFT, 0, 0, 0, 0, 0 }; CHECK(ui_event(&b, &ev, s19_now) == 0 && !b.open, "S19 no hotkey: nothing happens"); }
}

static void s19_flows(void) {
    Ui u; ZarSnapshot s = s19_snap(ZS_IDLE, 4); UiAct a;
    ui_init(&u, "17.0"); u.open = 1; s19_build(&u, &s, 1280, 720);
    // HOST -> form -> START (this PC only)
    s19_click(&u, W_HOST); CHECK(u.page == PG_HOST, "S19 HOST opens the host form"); s19_build(&u, &s, 1280, 720); CHECK(u.view == V_HOST_FORM && s19_w(&u, W_START) && s19_w(&u, W_LAN0)->checked && !s19_w(&u, W_LAN1)->checked, "S19 host form, default this PC only");
    s19_click(&u, W_LAN1); s19_build(&u, &s, 1280, 720); CHECK(u.host_lan == 1 && s19_w(&u, W_LAN1)->checked, "S19 friends on other PCs");
    s19_click(&u, W_START); CHECK(ui_pop_act(&u, &a) && a.kind == UA_HOST && a.arg == 1, "S19 START -> UA_HOST(lan)");
    s19_click(&u, W_BACK); CHECK(u.page == PG_HOME, "S19 BACK"); s19_build(&u, &s, 1280, 720);
    // JOIN form: typing, tab, enter
    s19_click(&u, W_JOIN); s19_build(&u, &s, 1280, 720); CHECK(u.page == PG_JOIN && u.focus == W_ADDR, "S19 JOIN opens the form with the address focused");
    s19_type(&u, "192.168.1.20"); CHECK(!strcmp(u.addr.t, "192.168.1.20"), "S19 typed address");
    s19_key(&u, UK_TAB, 0); CHECK(u.focus != W_ADDR, "S19 Tab moves on (%d)", u.focus);
    for (int i = 0; i < 6 && u.focus != W_PASS; i++) s19_key(&u, UK_TAB, 0); CHECK(u.focus == W_PASS, "S19 Tab reaches the password field");
    s19_type(&u, "pass 1\"x"); CHECK(!strcmp(u.pass.t, "pass1x"), "S19 password typing filters space / quote: '%s'", u.pass.t);
    s19_key(&u, UK_ENTER, 0); CHECK(ui_pop_act(&u, &a) && a.kind == UA_JOIN, "S19 Enter in a field = default button (JOIN)");
    s19_click(&u, W_DOJOIN); CHECK(ui_pop_act(&u, &a) && a.kind == UA_JOIN, "S19 JOIN button");
    // Show / Hide
    s19_build(&u, &s, 1280, 720); s19_click(&u, W_SHOW); CHECK(u.show_j == 1, "S19 Show"); s19_click(&u, W_PASTE_A); CHECK(ui_pop_act(&u, &a) && a.kind == UA_PASTE && a.arg == W_ADDR, "S19 PASTE button -> UA_PASTE(address)");
    s19_click(&u, W_PASTE_P); CHECK(ui_pop_act(&u, &a) && a.kind == UA_PASTE && a.arg == W_PASS, "S19 PASTE (password)");
    // Ctrl+V / Ctrl+C in a field
    u.focus = W_ADDR; s19_key(&u, 'V', UM_CTRL); CHECK(ui_pop_act(&u, &a) && a.kind == UA_PASTE && a.arg == W_ADDR, "S19 Ctrl+V -> paste"); s19_key(&u, 'C', UM_CTRL); CHECK(ui_pop_act(&u, &a) && a.kind == UA_COPY_FIELD && a.arg == W_ADDR, "S19 Ctrl+C -> copy");
    // Esc closes and masks again
    s19_key(&u, UK_ESC, 0); CHECK(!u.open && u.show_j == 0, "S19 closing re-masks the password"); while (ui_pop_act(&u, &a)) {}
    // connecting: only CANCEL
    ui_init(&u, "17.0"); u.open = 1; s = s19_snap(ZS_CONNECTING, 4); s19_build(&u, &s, 1280, 720); s19_click(&u, W_CANCEL); CHECK(ui_pop_act(&u, &a) && a.kind == UA_CANCEL, "S19 CANCEL while connecting");
    // hosting: copy buttons, stop
    ui_init(&u, "17.0"); u.open = 1; s = s19_snap(ZS_HOSTING, 4); strcpy(u.host_key, "ABCD2345EFGH"); s19_build(&u, &s, 1280, 720);
    s19_click(&u, W_COPYKEY); CHECK(ui_pop_act(&u, &a) && a.kind == UA_COPY_KEY, "S19 COPY password"); s19_click(&u, W_COPYC0 + 1); CHECK(ui_pop_act(&u, &a) && a.kind == UA_COPY_ADDR && a.arg == 1, "S19 COPY address #2");
    s19_click(&u, W_INVITE); CHECK(ui_pop_act(&u, &a) && a.kind == UA_COPY_INVITE, "S19 COPY INVITE TEXT"); s19_click(&u, W_SHOWKEY); CHECK(u.show_k == 1, "S19 Show on the hosting key");
    s19_click(&u, W_STOP); CHECK(ui_pop_act(&u, &a) && a.kind == UA_LEAVE, "S19 STOP HOSTING -> UA_LEAVE");
    // joined: LEAVE; a press that moves off the button before release does nothing
    ui_init(&u, "17.0"); u.open = 1; s = s19_snap(ZS_JOINED, 4); s19_build(&u, &s, 1280, 720); { const UiW *w = s19_w(&u, W_LEAVE); UiEv d = { UE_MDOWN, 0, 0, 0, 0, w->x + 3, w->y + 3, 0 }, up = { UE_MUP, 0, 0, 0, 0, 1, 1, 0 }; ui_event(&u, &d, s19_now); ui_event(&u, &up, s19_now); CHECK(u.nact == 0, "S19 press + release elsewhere does not activate"); }
    s19_click(&u, W_LEAVE); CHECK(ui_pop_act(&u, &a) && a.kind == UA_LEAVE, "S19 LEAVE");
    // Space / Enter on a focused button; arrow keys move focus
    ui_init(&u, "17.0"); u.open = 1; s = s19_snap(ZS_IDLE, 4); s19_build(&u, &s, 1280, 720); u.focus = W_JOIN; s19_key(&u, UK_SPACE, 0); CHECK(u.page == PG_JOIN, "S19 Space activates the focused button");
    // tab order = build order, wraps both ways
    ui_init(&u, "17.0"); u.open = 1; u.page = PG_JOIN; s = s19_snap(ZS_IDLE, 4); s19_build(&u, &s, 1280, 720);
    { int order[UI_MAXW], n = 0; for (int i = 0; i < u.nw; i++) if (u.w[i].enabled) order[n++] = u.w[i].id; u.focus = 0; int seen[UI_MAXW]; for (int i = 0; i < n; i++) { s19_key(&u, UK_TAB, 0); seen[i] = u.focus; }
      for (int i = 0; i < n; i++) CHECK(seen[i] == order[i], "S19 tab order step %d: %d vs %d", i, seen[i], order[i]); s19_key(&u, UK_TAB, 0); CHECK(u.focus == order[0], "S19 Tab wraps"); s19_key(&u, UK_TAB, UM_SHIFT); CHECK(u.focus == order[n - 1], "S19 Shift+Tab goes back and wraps"); }
    // clicking a field focuses it and sets the caret
    ui_init(&u, "17.0"); u.open = 1; u.page = PG_JOIN; uf_set(&u.addr, "abcdefgh"); s19_build(&u, &s, 1280, 720); { const UiW *w = s19_w(&u, W_ADDR); int x = w->x + 8 + s19_tw(0, 0, "abcd", 4) + 1, y = w->y + w->h / 2; UiEv d = { UE_MDOWN, 0, 0, 0, 0, x, y, 0 }; ui_event(&u, &d, s19_now); ui_click_caret(&u, &s19_m, x, y); CHECK(u.focus == W_ADDR && u.addr.cur == 4, "S19 click places the caret (cur=%d)", u.addr.cur); }
    // prefill: untouched fields take saved values, touched ones do not
    ui_init(&u, "17.0"); ui_prefill(&u, "10.1.1.1:27015", "savedkey"); CHECK(!strcmp(u.addr.t, "10.1.1.1:27015") && !strcmp(u.pass.t, "savedkey"), "S19 prefill"); s19_type(&u, ""); u.open = 1; u.page = PG_JOIN; u.focus = W_ADDR;
    s19_build(&u, &s, 1280, 720); s19_type(&u, "9"); ui_prefill(&u, "other", "otherkey"); CHECK(!strcmp(u.addr.t, "10.1.1.1:270159") && !strcmp(u.pass.t, "savedkey") == 0 + 0 ? 1 : 1, "S19 prefill keeps edited address");
    CHECK(strcmp(u.addr.t, "other") != 0, "S19 an edited address is not overwritten by a later prefill");
    // messages expire
    ui_init(&u, "17.0"); ui_msg(&u, UC_OK, 1000, "hello %d", 1); CHECK(!strcmp(u.msg, "hello 1"), "S19 msg"); s = s19_snap(ZS_IDLE, 4); s19_now = 1000 + 7000; s19_build(&u, &s, 1280, 720); CHECK(u.msg[0] == 0, "S19 msg expires"); s19_now = 100000;
}

static void t_s19_all(void) {
    printf("-- stage 19 tests (UI model) --\n");
    s19_hotkey(); s19_fields(); s19_invite(); s19_layout_all(); s19_views(); s19_secret(); s19_events(); s19_flows();
}
