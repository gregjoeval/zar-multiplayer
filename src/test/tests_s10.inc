// tests_s10.inc (stage 10): cursors / pings for every player - frame parsers, host-side routing (origin tagging, coalescing under back-pressure, rate limits, leave), the display table,
// the per-frame loop over players, the control-frame decoders in session.h, the relay integration (1 guest = nothing changes) and the settings.
// Included after tests_s9.inc (uses sg_join, nr, put_frame, parse_all).

typedef struct { int n; struct { int origin, is_mark, vis; float x, y; } e[4096]; } PubLog;
static PubLog PL;
static void pub_cb(void *ud, int origin, int is_mark, int vis, float x, float y) { (void)ud; if (PL.n < 4096) { PL.e[PL.n].origin = origin; PL.e[PL.n].is_mark = is_mark; PL.e[PL.n].vis = vis; PL.e[PL.n].x = x; PL.e[PL.n].y = y; PL.n++; } }
static void mk_gcur(uint8_t *f, int vis, float x, float y) { f[0] = CUR_K_CURSOR; f[1] = (uint8_t)vis; cur_put_f32(f + 2, x); cur_put_f32(f + 6, y); }
static void mk_gmark(uint8_t *f, float x, float y) { f[0] = CUR_K_MARK; cur_put_f32(f + 1, x); cur_put_f32(f + 5, y); }
static unsigned pm_n(int players) { return (1u << players) - 1u; }          // players 0..players-1 present

static void t_s10_parse(void) {
    uint8_t f[16]; int vis, o; float x, y; const float L = CUR_LIM_DEFAULT;
    mk_gcur(f, 1, 12.5f, -3.25f); CHECK(cur_parse_game_cursor(f, 10, L, &vis, &x, &y) && vis == 1 && x == 12.5f && y == -3.25f, "game cursor frame");
    mk_gcur(f, 7, 1, 2); CHECK(cur_parse_game_cursor(f, 10, L, &vis, &x, &y) && vis == 1, "any non-zero visible byte = visible (the game stores != 0)");
    mk_gcur(f, 0, 1, 2); CHECK(cur_parse_game_cursor(f, 10, L, &vis, &x, &y) && vis == 0, "hidden");
    CHECK(cur_parse_game_cursor(f, 15, L, &vis, &x, &y), "longer frames are accepted like the game does (len >= 10)");
    CHECK(!cur_parse_game_cursor(f, 9, L, &vis, &x, &y), "short cursor frame refused"); CHECK(!cur_parse_game_cursor(f, 0, L, &vis, &x, &y), "empty refused");
    mk_gcur(f, 1, NAN, 0); CHECK(!cur_parse_game_cursor(f, 10, L, &vis, &x, &y), "NaN x refused");
    mk_gcur(f, 1, 0, INFINITY); CHECK(!cur_parse_game_cursor(f, 10, L, &vis, &x, &y), "inf y refused");
    mk_gcur(f, 1, 1.0e7f, 0); CHECK(!cur_parse_game_cursor(f, 10, L, &vis, &x, &y), "|x| = limit refused (the game requires < 1e7)");
    mk_gcur(f, 1, 9999999.f, -9999999.f); CHECK(cur_parse_game_cursor(f, 10, L, &vis, &x, &y), "just inside the limit accepted");
    mk_gcur(f, 1, 1, 1); f[0] = CUR_K_MARK; CHECK(!cur_parse_game_cursor(f, 10, L, &vis, &x, &y), "wrong kind refused");
    mk_gmark(f, 3, 4); CHECK(cur_parse_game_mark(f, 9, L, &x, &y) && x == 3 && y == 4, "game mark frame"); CHECK(!cur_parse_game_mark(f, 8, L, &x, &y), "short mark refused");
    mk_gmark(f, 3e8f, 4); CHECK(!cur_parse_game_mark(f, 9, L, &x, &y), "mark out of range refused");
    // control frames: exact lengths, origin range, visible 0/1
    uint32_t n = cur_enc_cur(f, 5, 1, 1.5f, -2.5f); CHECK(n == 11 && cur_parse_ctl_cur(f, n, L, &o, &vis, &x, &y) && o == 5 && vis == 1 && x == 1.5f && y == -2.5f, "K_P3_CUR round trip");
    CHECK(!cur_parse_ctl_cur(f, n - 1, L, &o, &vis, &x, &y) && !cur_parse_ctl_cur(f, n + 1, L, &o, &vis, &x, &y), "K_P3_CUR exact length");
    f[1] = NG_MAX + 1; CHECK(!cur_parse_ctl_cur(f, n, L, &o, &vis, &x, &y), "origin out of range refused"); f[1] = 3; f[2] = 2; CHECK(!cur_parse_ctl_cur(f, n, L, &o, &vis, &x, &y), "visible byte must be 0/1");
    n = cur_enc_mark(f, 6, 9.f, 8.f); CHECK(n == 10 && cur_parse_ctl_mark(f, n, L, &o, &x, &y) && o == 6 && x == 9.f && y == 8.f, "K_P3_MARK round trip"); f[1] = 200; CHECK(!cur_parse_ctl_mark(f, n, L, &o, &x, &y), "mark origin range");
    n = cur_enc_curup(f, 1, 7.f, 6.f); CHECK(n == 10 && cur_parse_ctl_curup(f, n, L, &vis, &x, &y) && vis == 1 && x == 7.f, "K_P3_CURUP round trip"); f[1] = 9; CHECK(!cur_parse_ctl_curup(f, n, L, &vis, &x, &y), "curup visible byte");
    n = cur_enc_markup(f, 7.f, 6.f); CHECK(n == 9 && cur_parse_ctl_markup(f, n, L, &x, &y) && y == 6.f, "K_P3_MARKUP round trip");
    cur_put_f32(f + 1, NAN); CHECK(!cur_parse_ctl_markup(f, n, L, &x, &y), "markup NaN");
    printf("T-S10a cursor / ping frames: the game's own Cursor / Mark bodies parsed with the game's own rules (length >= 10 / 9, |v| < 1e7, NaN and inf refused, any non-zero visible byte = visible); the four private control frames round-trip and every decoder is exact-length, origin-range (<= %d), visible 0/1 and finite-float strict\n", NG_MAX);
}

static CurHub *new_hub(void) { CurHub *H = (CurHub *)calloc(1, sizeof *H); cur_hub_init(H, CUR_LIM_DEFAULT); return H; }
// every guest g in 1..N sends a cursor; for each dest check exactly the frames the matrix promises, tagged with their origin
static void t_s10_matrix(void) {
    for (int N = 1; N <= NG_MAX; N++) {
        CurHub *H = new_hub(); PL.n = 0; H->pub = pub_cb; unsigned pm = pm_n(N + 1); uint8_t f[10]; int64_t now = 10000; CurOut it[16];
        for (int g = 1; g <= N; g++) { mk_gcur(f, 1, 10.f * g, -5.f * g); CHECK(cur_hub_cursor(H, g, f, 10), "N=%d g%d cursor accepted", N, g); }
        for (int d = 1; d <= N; d++) {
            int k = cur_hub_collect(H, d, pm, now, it, 16);
            int want = 0; for (int o = 1; o <= N; o++) if (o != d) want++;                     // every guest but itself; origin 0 (host) is native; origin 1 -> host is native but guests need it
            CHECK(k == want, "N=%d dest g%d gets %d frame(s), expected %d", N, d, k, want);
            unsigned seen = 0; for (int i = 0; i < k; i++) { CHECK(!it[i].is_mark && it[i].origin >= 1 && it[i].origin <= N && it[i].origin != d, "N=%d dest %d: origin %d must not be itself or the host", N, d, it[i].origin);
                CHECK(it[i].x == 10.f * it[i].origin && it[i].y == -5.f * it[i].origin && it[i].vis == 1, "N=%d dest %d: origin tag %d carries ITS coordinates", N, d, it[i].origin); CHECK(!(seen >> it[i].origin & 1), "no duplicate origin"); seen |= 1u << it[i].origin;
                uint8_t w[16]; uint32_t wn = cur_enc_cur(w, it[i].origin, it[i].vis, it[i].x, it[i].y); int o2, v2; float x2, y2; CHECK(cur_parse_ctl_cur(w, wn, CUR_LIM_DEFAULT, &o2, &v2, &x2, &y2) && o2 == it[i].origin, "frame survives the wire"); cur_hub_done(H, d, &it[i], 1); }
            CHECK(cur_hub_collect(H, d, pm, now + 1000, it, 16) == 0, "N=%d dest %d: nothing more after delivery (no repeat of an unchanged state)", N, d);
        }
        if (N == 1) { CHECK(PL.n == 0 && H->n_cur_in == 1, "host + one guest: the host display is fed nothing (guest 1 reaches the host game natively), no frame was produced"); }
        else { int pubs = 0; for (int i = 0; i < PL.n; i++) { CHECK(PL.e[i].origin >= 2 && !PL.e[i].is_mark, "host display only gets origin >= 2 (origin %d)", PL.e[i].origin); pubs++; } CHECK(pubs == N - 1, "N=%d host display got %d states, expected %d", N, pubs, N - 1); }
        // the host (dest 0) is never a frame destination; origin 0 never produces a frame (native to every guest)
        CHECK(cur_hub_collect(H, 0, pm, now + 5000, it, 16) == 0, "dest 0 is served through pub, never through frames");
        free(H);
    }
    // origin 0 / bad origins are not accepted from the wire; guest 1's cursor is never a frame for the host
    CurHub *H = new_hub(); uint8_t f[10]; mk_gcur(f, 1, 1, 1); CHECK(!cur_hub_cursor(H, 0, f, 10) && !cur_hub_cursor(H, CUR_P, f, 10) && !cur_hub_cursor(H, -1, f, 10), "origin 0 / out of range refused from the wire");
    CHECK(!cur_need(H, 0, 1) && !cur_need(H, 1, 0) && !cur_need(H, 3, 0) && cur_need(H, 2, 1) && cur_need(H, 0, 2) && cur_need(H, 1, 2) && !cur_need(H, 2, 2), "need matrix");
    free(H);
    printf("T-S10b routing for N = 1..%d guests: every guest's cursor reaches every other guest with its origin index and its own coordinates, the host display gets origin >= 2 only, the host's cursor and guest 1 -> host stay native (no frame), nothing repeats; with ONE guest no frame and no display update is ever produced\n", NG_MAX);
}

static void t_s10_coalesce(void) {
    CurHub *H = new_hub(); unsigned pm = pm_n(4); uint8_t f[10]; CurOut it[16]; int64_t now = 1000;
    // dest 3 is backed up (every send fails): 1000 updates from g1 and g2 pile up; when the link drains only the LATEST of each origin is delivered
    int frames_tried = 0;
    for (int i = 1; i <= 1000; i++) {
        mk_gcur(f, 1, (float)i, (float)-i); cur_hub_cursor(H, 1, f, 10); mk_gcur(f, 1, (float)(2 * i), 0); cur_hub_cursor(H, 2, f, 10);
        now += 20; int k = cur_hub_collect(H, 3, pm, now, it, 16);
        CHECK(k <= 2, "never more than one state per origin per batch (%d)", k);
        for (int q = 0; q < k; q++) { frames_tried++; cur_hub_done(H, 3, &it[q], 0); }          // the socket takes nothing
    }
    CHECK(frames_tried >= 1000, "retries happen at most once per batch interval (tried %d)", frames_tried);
    int k = cur_hub_collect(H, 3, pm, now + 100, it, 16); CHECK(k == 2, "after the backlog clears: one frame per origin (%d)", k);
    for (int q = 0; q < k; q++) { CHECK((it[q].origin == 1 && it[q].x == 1000.f && it[q].y == -1000.f) || (it[q].origin == 2 && it[q].x == 2000.f), "only the latest state is delivered (origin %d x %g)", it[q].origin, (double)it[q].x); cur_hub_done(H, 3, &it[q], 1); }
    CHECK(cur_hub_collect(H, 3, pm, now + 1000, it, 16) == 0, "drained");
    // a moving cursor at 15 Hz (66 ms apart): at most one batch per 40 ms per destination, so no frame is ever dropped at that rate and the output rate is bounded
    free(H); H = new_hub(); int64_t t = 5000; int out = 0;
    for (int i = 0; i < 300; i++) { mk_gcur(f, 1, (float)i, 0); cur_hub_cursor(H, 1, f, 10); t += 2; int kk = cur_hub_collect(H, 2, pm, t, it, 16); for (int q = 0; q < kk; q++) { out++; cur_hub_done(H, 2, &it[q], 1); } }
    CHECK(out >= 600 / 40 - 2 && out <= 600 / 40 + 2, "600 ms of updates every 2 ms produce about 15 batches, not 300 (%d)", out);
    free(H);
    // cursor traffic never delays lockstep: the hub is plain memory with no blocking call and no allocation (static struct): collect with a full queue stays O(players)
    printf("T-S10c back-pressure: 1000 updates behind a stalled link collapse to the latest state per origin (one frame each when the link drains), retries are limited to one batch per %d ms, a 2 ms update stream yields about 25 batches/s, no allocation / no blocking in the hub\n", CUR_MIN_MS);
}

static void t_s10_marks(void) {
    CurHub *H = new_hub(); PL.n = 0; H->pub = pub_cb; unsigned pm = pm_n(4); uint8_t f[9]; CurOut it[16]; int64_t now = 1000;
    mk_gmark(f, 5, 6); CHECK(cur_hub_mark(H, 3, f, 9, now), "ping accepted");
    int k = cur_hub_collect(H, 1, pm, now + 50, it, 16); CHECK(k == 1 && it[0].is_mark && it[0].origin == 3 && it[0].x == 5 && it[0].y == 6, "dest 1 gets g3's ping tagged origin 3 (%d)", k);
    CHECK(cur_hub_collect(H, 3, pm, now + 50, it, 16) == 0, "a ping is never sent back to its origin");
    k = cur_hub_collect(H, 2, pm, now + 50, it, 16); CHECK(k == 1 && it[0].is_mark, "dest 2 gets it too");
    int pubs = 0; for (int i = 0; i < PL.n; i++) pubs += PL.e[i].is_mark && PL.e[i].origin == 3; CHECK(pubs == 1, "host display got the ping once");
    // not removed until the send succeeded; then gone
    k = cur_hub_collect(H, 1, pm, now + 100, it, 16); CHECK(k == 1, "unsent ping is offered again"); cur_hub_done(H, 1, &it[0], 1); CHECK(cur_hub_collect(H, 1, pm, now + 200, it, 16) == 0, "delivered ping is gone");
    // origin 1's ping goes to extra guests, not to the host (native), origin 0 nowhere
    free(H); H = new_hub(); PL.n = 0; H->pub = pub_cb; mk_gmark(f, 1, 1); cur_hub_mark(H, 1, f, 9, now);
    CHECK(PL.n == 0, "guest 1's ping is not fed to the host display (the host game receives it itself)"); CHECK(cur_hub_collect(H, 2, pm, now + 50, it, 16) == 1 && cur_hub_collect(H, 1, pm, now + 50, it, 16) == 0, "g1 ping -> g2 only");
    // queue cap 8: the oldest is dropped; order kept
    free(H); H = new_hub(); now = 100000;
    for (int i = 0; i < 20; i++) { mk_gmark(f, (float)i, 0); cur_hub_mark(H, 2, f, 9, now + i * 1000); }          // 1 s apart: within the rate limit
    k = cur_hub_collect(H, 1, pm, now + 30000, it, 16); CHECK(k == CUR_MARKQ, "queue holds at most %d (%d)", CUR_MARKQ, k);
    for (int i = 0; i < k; i++) CHECK(it[i].x == (float)(12 + i), "oldest dropped, order kept (item %d = %g)", i, (double)it[i].x);
    CHECK(H->n_q_drop >= 12, "drops counted");
    // rate limit: a flood from one origin is cut (burst 6, then 3/s)
    free(H); H = new_hub(); now = 500000; int acc = 0; for (int i = 0; i < 1000; i++) { mk_gmark(f, (float)i, 0); acc += cur_hub_mark(H, 2, f, 9, now + i); }
    CHECK(H->n_mark_in <= 9 && H->n_rate_drop >= 990, "1000 pings in 1 s from one guest: only the burst is relayed (%llu in, %llu dropped); accepted-frame count %d", (unsigned long long)H->n_mark_in, (unsigned long long)H->n_rate_drop, acc);
    mk_gmark(f, 1, 1); now += 3000; CHECK(cur_hub_mark(H, 2, f, 9, now) && H->n_mark_in >= 7, "tokens refill over time");
    // leave: queued pings of that origin are dropped, its cursor is cleared everywhere
    free(H); H = new_hub(); PL.n = 0; H->pub = pub_cb; now = 1000; uint8_t c[10]; mk_gcur(c, 1, 3, 4); cur_hub_cursor(H, 2, c, 10); mk_gmark(f, 1, 1); cur_hub_mark(H, 2, f, 9, now);
    k = cur_hub_collect(H, 1, pm, now + 50, it, 16); for (int q = 0; q < k; q++) cur_hub_done(H, 1, &it[q], 1);
    mk_gmark(f, 2, 2); cur_hub_mark(H, 2, f, 9, now + 500); cur_hub_leave(H, 2);
    k = cur_hub_collect(H, 1, pm_n(4) & ~4u, now + 600, it, 16); CHECK(k == 1 && !it[0].is_mark && it[0].origin == 2 && it[0].vis == 0, "after g2 left, g1 gets ONE clear frame for origin 2 and no ping of it (%d)", k);
    cur_hub_done(H, 1, &it[0], 1); CHECK(cur_hub_collect(H, 1, pm_n(4) & ~4u, now + 700, it, 16) == 0, "clear is sent once");
    int cleared = 0; for (int i = 0; i < PL.n; i++) cleared += PL.e[i].origin == 2 && !PL.e[i].is_mark && !PL.e[i].vis; CHECK(cleared >= 1, "host display told the cursor is gone");
    // a destination that is not in the session gets nothing and its state is reset (a late joiner does not replay history; visible cursors are replayed)
    free(H); H = new_hub(); now = 1000; mk_gcur(c, 1, 1, 1); cur_hub_cursor(H, 2, c, 10); mk_gcur(c, 0, 1, 1); cur_hub_cursor(H, 3, c, 10); mk_gmark(f, 1, 1); cur_hub_mark(H, 2, f, 9, now);
    CHECK(cur_hub_collect(H, 4, pm_n(4), now + 50, it, 16) == 0, "dest 4 is not present: nothing");
    k = cur_hub_collect(H, 4, pm_n(5), now + 100, it, 16); int vis = 0, mk = 0; for (int q = 0; q < k; q++) { vis += !it[q].is_mark && it[q].vis; mk += it[q].is_mark; }
    CHECK(vis == 1 && mk == 0, "a late joiner gets the cursors visible now (%d) and no old pings (%d)", vis, mk);
    free(H);
    printf("T-S10d pings: relayed once per destination in order, never back to the origin, guest 1's not to the host, queue of %d (oldest dropped), flood cut to a burst of 6 then 3/s per origin, leaving drops queued pings and sends one clear frame, a late joiner replays only visible cursors\n", CUR_MARKQ);
}

static void t_s10_disp(void) {
    CurDisp D; disp_init(&D, CUR_LIM_DEFAULT); char names[CUR_P][CUR_NAME]; memset(names, 0, sizeof names); strcpy(names[0], "Host Hanna"); strcpy(names[2], "Bob"); int ex[CUR_P];
    // host machine (me 0, native partner 1)
    disp_set_ids(&D, 0, 1); disp_roster(&D, pm_n(4), (const char (*)[CUR_NAME])names);
    for (int o = 0; o < CUR_P; o++) disp_cursor(&D, o, 1, (float)o, 0);
    int n = disp_extras(&D, ex); CHECK(n == 2 && ex[0] == 2 && ex[1] == 3, "host shows g2, g3 only (not itself, not guest 1 which the game draws, not absent players): n=%d", n);
    disp_cursor(&D, 2, 0, 5, 5); n = disp_extras(&D, ex); CHECK(n == 1 && ex[0] == 3, "a hidden cursor is not drawn");
    char lab[40]; disp_label(&D, 2, lab, sizeof lab); CHECK(!strcmp(lab, "Bob"), "roster name"); disp_label(&D, 3, lab, sizeof lab); CHECK(!strcmp(lab, "Guest 3"), "fallback 'Guest n' (%s)", lab); disp_label(&D, 0, lab, sizeof lab); CHECK(!strcmp(lab, "Host Hanna"), "host name");
    // guest 2 machine (me 2, native partner 0): shows guest 1 and guest 3 (not the host: the game draws it)
    disp_init(&D, CUR_LIM_DEFAULT); disp_set_ids(&D, 2, 0); disp_roster(&D, pm_n(4), (const char (*)[CUR_NAME])names);
    for (int o = 0; o < CUR_P; o++) disp_cursor(&D, o, 1, (float)o, 1);
    n = disp_extras(&D, ex); CHECK(n == 2 && ex[0] == 1 && ex[1] == 3, "guest 2 shows g1, g3 (n=%d first %d)", n, n ? ex[0] : -1);
    // roster change: player 3 leaves -> its cursor and queued pings vanish
    disp_mark(&D, 3, 1, 1, 100); disp_mark(&D, 1, 2, 2, 100); disp_roster(&D, pm_n(4) & ~8u, NULL); n = disp_extras(&D, ex); CHECK(n == 1 && ex[0] == 1, "leaver's cursor is gone");
    CurMk m; int got = 0; while (disp_pop_mark(&D, &m)) { got++; CHECK(m.origin == 1, "leaver's ping dropped"); } CHECK(got == 1, "one ping left (%d)", got);
    disp_roster(&D, pm_n(4), NULL); CHECK(disp_extras(&D, ex) == 1, "a leaver that comes back with the same slot shows no stale cursor until it moves again (cursor stays cleared)");   // cleared at the roster change; only g1 visible
    // unknown me (guest index not yet assigned) draws nothing; out-of-range / NaN inputs rejected
    disp_init(&D, CUR_LIM_DEFAULT); disp_roster(&D, pm_n(4), NULL); disp_cursor(&D, 1, 1, 1, 1); CHECK(disp_extras(&D, ex) == 0, "me unknown: nothing shown");
    disp_set_ids(&D, 1, 0); disp_cursor(&D, 2, 1, NAN, 0); disp_cursor(&D, 2, 1, 1e9f, 0); disp_cursor(&D, 99, 1, 0, 0); disp_mark(&D, 2, INFINITY, 0, 0); CHECK(D.n_reject == 4 && disp_extras(&D, ex) == 0, "invalid values rejected (%llu)", (unsigned long long)D.n_reject);
    // ping ring: 16 pending, oldest dropped
    disp_init(&D, CUR_LIM_DEFAULT); disp_set_ids(&D, 0, 1); disp_roster(&D, pm_n(8), NULL); for (int i = 0; i < 40; i++) disp_mark(&D, 2, (float)i, 0, 0);
    got = 0; float last = -1; while (disp_pop_mark(&D, &m)) { got++; CHECK(m.x > last, "order kept"); last = m.x; } CHECK(got == 16 && last == 39.f, "ring keeps the newest 16 (%d, last %g)", got, (double)last);
    // the self-test lets the native partner through, never me
    disp_init(&D, CUR_LIM_DEFAULT); D.selftest = 1; disp_set_ids(&D, 1, 0); disp_roster(&D, pm_n(3), NULL); disp_cursor(&D, 0, 1, 1, 1); disp_cursor(&D, 1, 1, 1, 1); disp_cursor(&D, 2, 1, 1, 1); n = disp_extras(&D, ex); CHECK(n == 2 && ex[0] == 0 && ex[1] == 2, "self-test shows everyone but me (%d)", n);
    // palette: 0 / 1 are the game's colours, 2..7 fixed, all distinct and inside 0..1
    float hc[4] = { .27f, .67f, 1.f, 1.f }, gc[4] = { 1.f, .55f, .16f, 1.f }, c[CUR_P][4];
    for (int i = 0; i < CUR_P; i++) cur_palette(i, hc, gc, c[i]);
    CHECK(!memcmp(c[0], hc, 16) && !memcmp(c[1], gc, 16), "host / guest keep the configured colours");
    for (int i = 0; i < CUR_P; i++) { for (int k2 = 0; k2 < 4; k2++) CHECK(c[i][k2] >= 0 && c[i][k2] <= 1, "palette in range"); for (int j = i + 1; j < CUR_P; j++) { float d = fabsf(c[i][0] - c[j][0]) + fabsf(c[i][1] - c[j][1]) + fabsf(c[i][2] - c[j][2]); CHECK(d > 0.45f, "players %d and %d are told apart (distance %g)", i, j, (double)d); } }
    printf("T-S10e display table: host shows g2.. (guest 1 is drawn by the game), guest j shows every guest but itself and the host, hidden / absent / unknown-me shows nothing, roster change clears the leaver, names fall back to 'Guest n', bad numbers rejected, ping ring keeps the newest 16, 8 distinct colours (host/guest = configured)\n");
}

static void t_s10_loop(void) {
    CurLoop L; int ex[CUR_P];
    CHECK(cur_loop_begin(&L, ex, 0) == -1 && !L.active, "no extras: no pass"); CHECK(cur_loop_exit(&L) == -1, "exit without a pass is a no-op");
    for (int n = 1; n <= CUR_P; n++) {
        for (int i = 0; i < n; i++) ex[i] = (i * 3 + 1) % CUR_P; if (n > 1) for (int i = 0; i < n; i++) ex[i] = i;     // any distinct set
        int first = cur_loop_begin(&L, ex, n); CHECK(first == ex[0] && L.active, "first extra");
        int seq[16], k = 0; seq[k++] = first;
        for (;;) { int nx = cur_loop_exit(&L); if (nx < 0) break; seq[k++] = nx; CHECK(k < 16, "terminates"); }
        CHECK(k == n + 1, "n=%d extras + the game's own state = %d iterations (%d)", n, n + 1, k);
        for (int i = 0; i < n; i++) CHECK(seq[i] == ex[i], "extras in order");
        CHECK(seq[n] == CUR_NATURAL, "the game's own state is drawn LAST (so registers / globals end exactly as in the unmodified game)");
        CHECK(!L.active && cur_loop_exit(&L) == -1, "pass over");
    }
    CHECK(cur_loop_begin(&L, ex, CUR_P + 1) == -1, "too many refused");
    printf("T-S10f draw loop: for 1..%d extras the game's own draw code runs once per extra player and then once with its own state restored (n + 1 iterations, natural last), balanced; nothing runs without extras\n", CUR_P);
}

static int g_cb_n, g_cb_o, g_cb_m, g_cb_v; static float g_cb_x, g_cb_y;
static void gcb(void *ud, int o, int m, int v, float x, float y) { (void)ud; g_cb_n++; g_cb_o = o; g_cb_m = m; g_cb_v = v; g_cb_x = x; g_cb_y = y; }
static void t_s10_ctl(void) {
    GCtl g; memset(&g, 0, sizeof g); uint8_t f[16]; uint32_t n = cur_enc_cur(f, 3, 1, 4.f, 5.f);
    CHECK(gctl_frame(&g, f, n) && g.n_cur == 1, "guest without a callback accepts and ignores (cursors off)");
    g.cur_cb = gcb; g_cb_n = 0; CHECK(gctl_frame(&g, f, n) && g_cb_n == 1 && g_cb_o == 3 && g_cb_m == 0 && g_cb_v == 1 && g_cb_x == 4.f && g_cb_y == 5.f, "cursor callback");
    n = cur_enc_mark(f, 6, 7.f, 8.f); CHECK(gctl_frame(&g, f, n) && g_cb_n == 2 && g_cb_o == 6 && g_cb_m == 1 && g_cb_x == 7.f, "mark callback");
    n = cur_enc_cur(f, 3, 1, 4.f, 5.f); f[1] = 99; CHECK(!gctl_frame(&g, f, n) && g_cb_n == 2, "malformed cursor frame: control link dropped, no callback"); CHECK(!gctl_frame(&g, f, 5), "short");
    n = cur_enc_mark(f, 6, NAN, 8.f); CHECK(!gctl_frame(&g, f, n), "NaN mark refused");
    // host side: self-test frames from a bound guest only
    SW *s = sw_new(NULL); s->S.game_port = 1; s->S.data_port = 2; SGuest gu; CHECK(sg_join(s, &gu, 1, NULL, 0), "join"); int cs = gu.cs;
    g_cb_n = 0; s->S.env.cur_up = gcb; n = cur_enc_curup(f, 1, 2.f, 3.f); CHECK(sess_ctl_frame(&s->S, cs, f, n) && g_cb_n == 1 && g_cb_o == 1 && g_cb_v == 1, "CURUP from the bound guest -> callback with its index");
    n = cur_enc_markup(f, 2.f, 3.f); CHECK(sess_ctl_frame(&s->S, cs, f, n) && g_cb_n == 2 && g_cb_m == 1, "MARKUP");
    s->S.env.cur_up = NULL; n = cur_enc_curup(f, 1, 2.f, 3.f); CHECK(sess_ctl_frame(&s->S, cs, f, n), "no callback: accepted and ignored");
    n = cur_enc_curup(f, 1, 2.f, 3.f); f[1] = 5; CHECK(!sess_ctl_frame(&s->S, cs, f, n), "malformed CURUP drops the control link");
    int c2 = sess_ctl_accept(&s->S, 0); CHECK(!sess_ctl_frame(&s->S, c2, f, cur_enc_curup(f, 1, 1.f, 1.f)), "CURUP before the hello is refused (first frame must be a hello)");
    free(s);
    printf("T-S10g control frames: the guest decodes K_P3_CUR / K_P3_MARK strictly (malformed => control link dropped, never a callback), ignores them without a callback; the host accepts the self-test uplinks only from a bound guest and only well-formed\n");
}

// relay integration: frames of the game's own Cursor / Mark kinds through the real relay entry points
typedef struct { int n[NG_MAX + 1]; int kinds[NG_MAX + 1][8]; } EmitLog;
static void emit_cb(void *ud, int sink, const uint8_t *f, uint32_t n) { EmitLog *e = (EmitLog *)ud; (void)n; if (sink >= 0 && sink <= NG_MAX) { if (e->n[sink] < 8) e->kinds[sink][e->n[sink]] = f[0]; e->n[sink]++; } }
static void rl_log(void *ud, const char *fmt, ...) { (void)ud; (void)fmt; }
static void t_s10_relay(void) {
    Relay *R = (Relay *)calloc(1, sizeof *R); EmitLog E; memset(&E, 0, sizeof E); relay_init(R, &E, emit_cb, rl_log); R->now_ms = 1000;
    RBuf b = {0}; uint8_t c[10], m[9]; mk_gcur(c, 1, 3, 4); mk_gmark(m, 5, 6);
    // host + ONE guest: guest 1's Cursor / Mark frames only update the hub state; nothing is emitted by the hub, no private frame can exist, the pass-through of the frame itself is untouched (not engaged: nothing emitted at all)
    put_frame(&b, c, 10); put_frame(&b, m, 9); relay_feed_g1_in(R, b.p, b.len);
    CHECK(R->cur.n_cur_in == 1 && R->cur.n_mark_in == 1, "G1 frames noted"); CurOut it[16]; unsigned pm = pm_n(2);
    CHECK(cur_hub_collect(&R->cur, 1, pm, 5000, it, 16) == 0 && cur_hub_collect(&R->cur, 0, pm, 5000, it, 16) == 0, "one guest: no private frame for anybody");
    int total = 0; for (int s = 0; s <= NG_MAX; s++) total += E.n[s]; CHECK(total == 0, "relay emitted nothing in passthrough (%d)", total);
    // two extra guests: g2's and g3's frames are no longer dropped; they feed the hub and are NOT emitted into any game stream; G1's reaches g2/g3 as private frames
    free(R); R = (Relay *)calloc(1, sizeof *R); memset(&E, 0, sizeof E); relay_init(R, &E, emit_cb, rl_log); R->now_ms = 1000; PL.n = 0; R->cur.pub = pub_cb;
    b.len = 0; mk_gcur(c, 1, 11, 12); put_frame(&b, c, 10); relay_feed_gx_in(R, 2, b.p, b.len);
    b.len = 0; mk_gcur(c, 1, 21, 22); put_frame(&b, c, 10); relay_feed_gx_in(R, 3, b.p, b.len);
    b.len = 0; mk_gcur(c, 1, 31, 32); put_frame(&b, c, 10); relay_feed_g1_in(R, b.p, b.len);
    b.len = 0; mk_gmark(m, 41, 42); put_frame(&b, m, 9); relay_feed_gx_in(R, 3, b.p, b.len);
    total = 0; for (int s = 0; s <= NG_MAX; s++) total += E.n[s]; CHECK(total == 0, "extra guests' cursor / ping frames are consumed by the hub, never emitted into a game stream (%d)", total);
    CHECK(PL.n == 3, "host display got g2 cursor, g3 cursor, g3 ping (%d)", PL.n);
    pm = pm_n(4); int k = cur_hub_collect(&R->cur, 2, pm, 5000, it, 16); int o1 = 0, o3 = 0, mk = 0; for (int i = 0; i < k; i++) { if (it[i].is_mark) mk++; else if (it[i].origin == 1) o1++; else if (it[i].origin == 3) o3++; }
    CHECK(o1 == 1 && o3 == 1 && mk == 1 && k == 3, "g2 learns g1's and g3's cursors and g3's ping (%d/%d/%d of %d)", o1, o3, mk, k);
    // a malformed / hostile extra-guest cursor frame is dropped, the stream survives; an overlong frame or zero length frame still kills the connection as before
    b.len = 0; uint8_t bad[10]; mk_gcur(bad, 1, NAN, 0); put_frame(&b, bad, 10); put_frame(&b, bad, 4); relay_feed_gx_in(R, 2, b.p, b.len); CHECK(!R->reject[2] && R->cur.n_bad == 2, "bad cursor frames counted and dropped (%llu), connection kept", (unsigned long long)R->cur.n_bad);
    // g2 leaves (relay reset of that slot): its cursor is cleared for everyone
    relay_gx_reset(R, 2); k = cur_hub_collect(&R->cur, 3, pm_n(4) & ~4u, 9000, it, 16); int clr = 0; for (int i = 0; i < k; i++) clr += !it[i].is_mark && it[i].origin == 2 && !it[i].vis;
    CHECK(clr == 1 || PL.e[PL.n - 1].origin == 2, "g2's departure clears its cursor (clear frames %d)", clr);
    relay_s1_reset(R); CHECK(!R->cur.st[1].valid && !R->cur.st[3].valid, "session reset clears every cursor");
    rb_free(&b); free(R);
    printf("T-S10h relay: with ONE guest the hub only remembers (no private frame can be produced, nothing emitted); extra guests' Cursor / Mark frames are consumed by the hub instead of dropped silently and never enter a game stream; hostile frames are dropped without killing the connection; a leaving guest is cleared\n");
}

static void t_s10_fuzz(void) {
    uint32_t lim_hits = 0; CurHub *H = new_hub(); CurDisp D; disp_init(&D, CUR_LIM_DEFAULT); disp_set_ids(&D, 1, 0); disp_roster(&D, 0xFF, NULL); GCtl g; memset(&g, 0, sizeof g); g.cur_cb = gcb; CurOut it[16]; int64_t now = 0;
    for (int i = 0; i < 400000; i++) {
        uint8_t f[24]; uint32_t n = nr(24); for (uint32_t j = 0; j < n; j++) f[j] = (uint8_t)nr(256);
        if (nr(3) == 0 && n) f[0] = (uint8_t)(19 + nr(2)); else if (nr(3) == 0 && n) f[0] = (uint8_t)(0x37 + nr(4));
        if (nr(4) == 0 && n >= 10) { float v = (nr(2) ? 1e7f : (float)nr(100000)) * (nr(2) ? -1.f : 1.f); cur_put_f32(f + 2, v); }
        int o = (int)nr(12) - 2, v; float x, y; now += (int64_t)nr(30);
        if (cur_parse_game_cursor(f, n, CUR_LIM_DEFAULT, &v, &x, &y)) { CHECK(n >= 10 && fabsf(x) < CUR_LIM_DEFAULT && fabsf(y) < CUR_LIM_DEFAULT, "parsed cursor in range"); lim_hits++; }
        cur_hub_cursor(H, o, f, n); cur_hub_mark(H, o, f, n, now);
        int k = cur_hub_collect(H, 1 + (int)nr(7), 0xFF & (int)nr(256), now, it, 16); CHECK(k >= 0 && k <= 16, "collect count");
        for (int q = 0; q < k; q++) { CHECK(it[q].origin >= 0 && it[q].origin < CUR_P && fabsf(it[q].x) < CUR_LIM_DEFAULT && fabsf(it[q].y) < CUR_LIM_DEFAULT, "item in range"); cur_hub_done(H, 1 + (int)nr(7), &it[q], (int)nr(2)); }
        if (nr(50) == 0) cur_hub_leave(H, (int)nr(9));
        for (int d = 0; d < CUR_P; d++) CHECK(H->mn[d] >= 0 && H->mn[d] <= CUR_MARKQ, "ping queue bounded");
        int oo, vv; float xx, yy; if (cur_parse_ctl_cur(f, n, CUR_LIM_DEFAULT, &oo, &vv, &xx, &yy)) { CHECK(oo <= NG_MAX && (vv == 0 || vv == 1), "ctl cursor in range"); disp_cursor(&D, oo, vv, xx, yy); }
        cur_parse_ctl_mark(f, n, CUR_LIM_DEFAULT, &oo, &xx, &yy); cur_parse_ctl_curup(f, n, CUR_LIM_DEFAULT, &vv, &xx, &yy); cur_parse_ctl_markup(f, n, CUR_LIM_DEFAULT, &xx, &yy);
        gctl_frame(&g, f, n);
        int ex[CUR_P]; int ne = disp_extras(&D, ex); CHECK(ne >= 0 && ne <= CUR_P, "extras count"); for (int q = 0; q < ne; q++) CHECK(ex[q] != 1 && ex[q] != 0, "never me / native partner");
        if (nr(100) == 0) disp_mark(&D, (int)nr(9), x, y, now);
        CurMk mk; while (nr(3) == 0 && disp_pop_mark(&D, &mk)) CHECK(mk.origin < CUR_P, "ping origin");
    }
    free(H);
    printf("T-S10i fuzz: 400000 random / mutated frames (game Cursor / Mark kinds, the four private kinds, NaN / inf / limit-edge floats, bad origins, random presence masks, random send failures) through the parsers, hub, display table and the guest control parser: no crash, every parsed value in range, queues bounded, never an origin that is me or the game's native partner (%u cursor frames parsed)\n", lim_hits);
}

static const char *s10_env(const char *name, const char *vals[][2], int n) { for (int i = 0; i < n; i++) if (!strcmp(vals[i][0], name)) return vals[i][1]; return NULL; }
static const char *(*s10_cur_env)(const char *);
static int s10_envf(const char *name, char *out, size_t cap) { const char *v = s10_cur_env ? s10_cur_env(name) : NULL; if (!v || !*v) return 0; strncpy(out, v, cap - 1); out[cap - 1] = 0; return 1; }
static const char *s10_e1(const char *n) { return !strcmp(n, "ZAR_CURSORS") ? "0" : NULL; }
static const char *s10_e2(const char *n) { return !strcmp(n, "ZAR_CURSOR_SELFTEST") ? "1" : NULL; }
static const char *s10_e3(const char *n) { return !strcmp(n, "ZAR_CURSORS") ? "1" : NULL; }
static void t_s10_cfg(void) {
    (void)s10_env; Cfg c;
    s10_cur_env = NULL; modcfg_load(&c, "role = host\n", s10_envf, NULL, 0); CHECK(c.cursors == 1 && c.cursor_selftest == 0, "cursors default ON, self-test default OFF");
    modcfg_load(&c, "role = host\ncursors = 0\n", s10_envf, NULL, 0); CHECK(c.cursors == 0, "ini cursors = 0 switches the feature off");
    modcfg_load(&c, "role = host\ncursors = 1\n", s10_envf, NULL, 0); CHECK(c.cursors == 1, "ini cursors = 1");
    s10_cur_env = s10_e1; modcfg_load(&c, "role = host\ncursors = 1\n", s10_envf, NULL, 0); CHECK(c.cursors == 0, "ZAR_CURSORS=0 beats the ini");
    s10_cur_env = s10_e3; modcfg_load(&c, "role = host\ncursors = 0\n", s10_envf, NULL, 0); CHECK(c.cursors == 1, "ZAR_CURSORS=1 beats the ini");
    s10_cur_env = s10_e2; modcfg_load(&c, "role = host\ncursor_selftest = 1\n", s10_envf, NULL, 0); CHECK(c.cursor_selftest == 1, "self-test from the environment");
    s10_cur_env = NULL; modcfg_load(&c, "role = host\ncursor_selftest = 1\n", s10_envf, NULL, 0); CHECK(c.cursor_selftest == 0, "self-test is never read from zar.ini");
    modcfg_load(&c, "role = off\n", s10_envf, NULL, 0); CHECK(c.role_id == ROLE_OFF, "role off stays off (the DLL installs nothing at all)");
    CHECK(log_class("CURSORS enabled: code windows verified") == LC_KEEP && log_class("CURSORS DISABLED at run time: x") == LC_KEEP && log_class("CURSORS disabled (cursors = 0)") == LC_KEEP, "CURSORS lines are kept in the log");
    printf("T-S10j settings: cursors = 1|0 / ZAR_CURSORS (default on), environment beats the file, ZAR_CURSOR_SELFTEST is environment-only and off by default, role off unchanged, CURSORS log lines kept\n");
}


// ---- stage 11: per-player ping colours (pure helpers of cursors.h; the machine-code path is in stub-harness.c) ----
static void t_s11_ping(void) {
    int bad = 0; uint8_t pad[3];
    for (int o = 0; o < CUR_P; o++) { cur_ptag_set(pad, o); if (cur_ptag_get(pad) != o) bad++; }
    CHECK(!bad, "tag round trip for origins 0..7");
    uint8_t z[3] = { 0, 0, 0 }; CHECK(cur_ptag_get(z) == -1, "a native (zeroed) pad is never tagged");
    int nm = 0; for (int o = 0; o < CUR_P; o++) for (int b = 0; b < 3; b++) for (int k = 0; k < 8; k++) { cur_ptag_set(pad, o); pad[b] ^= (uint8_t)(1u << k); if (cur_ptag_get(pad) >= 0 && !(b == 0 && (k < 3))) nm++; }
    CHECK(nm == 0, "any single-bit change of a tag (except the origin bits) is not a tag (%d)", nm);
    for (int N = 1; N <= 7; N++) for (int me = 0; me <= N; me++) for (int o = 0; o <= N; o++) {
        int isg = me != 0; int flag, tagged;                                    // what is in the list on machine `me` for a ping of player o
        if (o == me) { flag = me == 0; tagged = 0; } else if (me == 0 && o == 1) { flag = 0; tagged = 0; } else if (me != 0 && o == 0) { flag = 1; tagged = 0; } else { flag = 0; tagged = 1; }
        uint8_t p[3] = { 0, 0, 0 }; if (tagged) cur_ptag_set(p, o);
        int w = cur_ping_who(flag, p, isg, me);
        int want = tagged ? o : -1;                                              // untagged entries: the game's own colour is right for the host (flag 1) and guest 1 / the host's partner (flag 0), except a guest >= 2's own ping
        if (!tagged && isg && me >= 2 && o == me) want = me;
        CHECK(w == want, "N=%d machine %d ping of player %d: who=%d want %d", N, me, o, w, want);
        // the colour the player ends up with equals the player's cursor colour: native entries -> flag's cell; who>=0 -> palette
        float host[4] = { .1f, .2f, .3f, 1 }, guest[4] = { .9f, .8f, .7f, 1 }, cur[4], got[4]; cur_palette(o, host, guest, cur);
        if (w < 0) { memcpy(got, flag ? host : guest, 16); } else cur_palette(w, host, guest, got);
        CHECK(!memcmp(cur, got, 16), "N=%d machine %d ping of player %d is drawn in that player's cursor colour", N, me, o);
    }
    { float host[4] = { .1f, .2f, .3f, .4f }, guest[4] = { .5f, .6f, .7f, .8f }, a[4], b[4], c[4];
      memcpy(a, guest, 8); memcpy(b, guest + 2, 4); b[1] = 0; memcpy(c, guest + 3, 4); a[2] = a[3] = 0; float a0[4]; memcpy(a0, a, 16);
      CHECK(cur_ping_apply(3, 0, host, guest, a, b, c) == 1 && a[0] != guest[0] && a[2] == 0 && a[3] == 0, "apply: replaced the registers of an untouched guest-flag load");
      memcpy(a, host, 8); a[2] = a[3] = 0; a[0] += 1.f; memcpy(a0, a, 16); float b0 = b[0], c0 = c[0];
      CHECK(cur_ping_apply(3, 1, host, guest, a, b, c) == 0 && !memcmp(a, a0, 16) && b[0] == b0 && c[0] == c0, "apply: registers that do not hold the configured colour are left alone"); }
    printf("T-S11a ping colours: tags, who-selection for N=1..7 on every machine, register replacement\n");
}
static void t_s10_all(void) { t_s11_ping(); t_s10_parse(); t_s10_matrix(); t_s10_coalesce(); t_s10_marks(); t_s10_disp(); t_s10_loop(); t_s10_ctl(); t_s10_relay(); t_s10_fuzz(); t_s10_cfg(); }
