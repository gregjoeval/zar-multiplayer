// tests_s17.inc (stage 17): unit tests of lat.h (latency table, smoothing, caps, the K_P3_LAT frame, old-peer behaviour of the control parser), of the in-game status-line builder and the
// roster-summary timing of notice.h, and of the Ping / Pong handling in relay.h. Included at the end of test.c.
static int64_t s17_clock;
static int64_t s17_fake_clock(void) { return s17_clock; }
static void s17_lat_setup(Ntc *E, int self, int mask, const int *lat, int64_t now) {      // roster of "Carol (host), Guest 1.." + latency table (index 1.. = ms, -1 unknown)
    Roster r; memset(&r, 0, sizeof r);
    for (int i = 0; i <= NG_MAX; i++) if (mask >> i & 1) { r.present[i] = 1; r.count++; if (i == 0) strcpy(r.name[i], "Carol"); else snprintf(r.name[i], sizeof r.name[i], "Guest %d", i); }
    ntc_init(E, self ? ROLE_GUEST : ROLE_HOST, "sekrit-key"); ntc_roster(E, self, &r, now);
    if (lat) { int m[NG_MAX + 1]; for (int i = 0; i <= NG_MAX; i++) m[i] = i ? lat[i] : -1; ntc_lat_set(E, m, now); }
}
static void t_s17_lat(void) {
    Lat L; memset(&L, 0, sizeof L); int64_t t = 10000000;
    CHECK(lat_get_ms(&L, 2, t) == -1, "nothing measured: unknown");
    lat_sample(&L, 2, 100000, t); CHECK(lat_get_ms(&L, 2, t) == 100, "first sample is taken as is (100 ms): %d", lat_get_ms(&L, 2, t));
    lat_sample(&L, 2, 200000, t + 500000); CHECK(lat_get_ms(&L, 2, t + 500000) == 130, "smoothed: 0.3*200 + 0.7*100 = 130: %d", lat_get_ms(&L, 2, t + 500000));
    for (int i = 0; i < 60; i++) lat_sample(&L, 2, 200000, t + 600000 + i * 500000); CHECK(lat_get_ms(&L, 2, t + 600000 + 59 * 500000) == 200, "converges to the steady value");
    lat_sample(&L, 3, 5000000, t); CHECK(lat_get_ms(&L, 3, t) == LAT_CAP_MS, "5 s round trip: capped at %d", LAT_CAP_MS);
    CHECK(lat_get_ms(&L, 2, t + 600000 + 59 * 500000 + LAT_STALE_US - 1) == 200 && lat_get_ms(&L, 2, t + 600000 + 59 * 500000 + LAT_STALE_US + 1) == -1, "older than %d s: unknown", LAT_STALE_US / 1000000);
    uint64_t rej = L.n_rejected; lat_sample(&L, 4, -5, t); lat_sample(&L, 4, 31e6, t); lat_sample(&L, 0, 1000, t); lat_sample(&L, NG_MAX + 1, 1000, t); lat_sample(&L, 4, (double)NAN, t);
    CHECK(L.n_rejected == rej + 5 && lat_get_ms(&L, 4, t) == -1, "negative / huge / NaN samples and guest 0 / 8 are rejected (%llu)", (unsigned long long)(L.n_rejected - rej));
    CHECK(lat_get_ms(&L, 0, t) == -1 && lat_get_ms(&L, NG_MAX + 1, t) == -1 && lat_get_ms(&L, -1, t) == -1, "out of range index: unknown");
    // after a long gap the new sample replaces the old value (no smoothing against stale data)
    Lat M; memset(&M, 0, sizeof M); lat_sample(&M, 2, 900000, 0); lat_sample(&M, 2, 10000, LAT_STALE_US + 1000); CHECK(lat_get_ms(&M, 2, LAT_STALE_US + 1000) == 10, "after a gap: fresh value");
    // Ping / Pong
    uint8_t p[9]; CHECK(lat_enc_ping(p, 123456) == 9 && p[0] == K_PING && rd64(p + 1) == 123456, "Ping frame: kind + 8-byte stamp");
    Lat P; memset(&P, 0, sizeof P); uint8_t po[9]; memcpy(po, p, 9); po[0] = K_PONG;
    lat_pong(&P, 3, po, 9, 123456 + 42000); CHECK(lat_get_ms(&P, 3, 123456 + 42000) == 42, "Pong: round trip = now - stamp = 42 ms: %d", lat_get_ms(&P, 3, 123456 + 42000));
    Lat Q; memset(&Q, 0, sizeof Q);
    lat_pong(&Q, 3, po, 9, 100); CHECK(Q.n_rejected == 1 && lat_get_ms(&Q, 3, 100) == -1, "a stamp from the future is rejected");
    uint8_t z[9] = { K_PONG }; lat_pong(&Q, 3, z, 9, 5000); CHECK(Q.n_rejected == 2, "stamp 0 rejected");
    lat_pong(&Q, 3, po, 8, 200000); po[0] = K_PING; lat_pong(&Q, 3, po, 9, 200000); lat_pong(&Q, 3, po, 9, 0); CHECK(lat_get_ms(&Q, 3, 200000) == -1, "short frame / wrong kind / no clock: ignored");
    // development delay is added to the measurement
    Lat D; memset(&D, 0, sizeof D); D.dbg_us[2] = 30000; lat_sample(&D, 2, 1000, 0); CHECK(lat_get_ms(&D, 2, 0) == 31, "debug delay added: %d", lat_get_ms(&D, 2, 0));
    // the game's own value: float seconds * factor
    CHECK(lat_game_ms(0.0421f, 1000.f) == 42 && lat_game_ms(0.0f, 1000.f) == 0 && lat_game_ms(0.0425f, 1000.f) == 42, "game value: truncated like its status line");
    CHECK(lat_game_ms(-1.f, 1000.f) == -1 && lat_game_ms((float)NAN, 1000.f) == -1 && lat_game_ms(1e9f, 1000.f) == -1 && lat_game_ms(0.1f, 0.f) == -1 && lat_game_ms(0.1f, 1e9f) == -1, "game value: negative / NaN / huge / bad factor -> unknown");
    CHECK(lat_game_ms(5.f, 1000.f) == LAT_CAP_MS, "game value capped at %d", LAT_CAP_MS);
}
static void t_s17_frame(void) {
    uint8_t f[LAT_FRAME_MAX]; int ms[NG_MAX + 1], o[NG_MAX + 1];
    for (int i = 0; i <= NG_MAX; i++) ms[i] = -1;
    uint32_t n = lat_enc(f, ms); CHECK(n == 3 && f[0] == K_P3_LAT && f[1] == 1 && f[2] == 0 && lat_parse(f, n, o), "empty table");
    ms[1] = 0; ms[3] = 38; ms[7] = 5000; n = lat_enc(f, ms); CHECK(n == 12 && n <= LAT_FRAME_MAX, "3 entries: 12 bytes");
    CHECK(lat_parse(f, n, o) && o[0] == -1 && o[1] == 0 && o[2] == -1 && o[3] == 38 && o[7] == LAT_CAP_MS && o[4] == -1, "round trip (values over the cap are sent as %d)", LAT_CAP_MS);
    for (int i = 1; i <= NG_MAX; i++) ms[i] = i * 11; n = lat_enc(f, ms); CHECK(n == LAT_FRAME_MAX && lat_parse(f, n, o) && o[7] == 77, "full table = %d bytes", LAT_FRAME_MAX);
    uint8_t g[LAT_FRAME_MAX]; int pre[NG_MAX + 1];
    #define BAD(desc, mod) memcpy(g, f, n); { mod; } CHECK(!lat_parse(g, g_n, pre), desc); for (int i = 0; i <= NG_MAX; i++) CHECK(pre[i] == -1, "malformed: table left empty (%s)", desc)
    uint32_t g_n = n;
    BAD("wrong version", g[1] = 2);
    BAD("wrong kind", g[0] = K_P3_ROSTER);
    BAD("count above the maximum", g[2] = NG_MAX + 1);
    BAD("count larger than the data", g[2] = 7; g_n = n - 3);
    BAD("trailing bytes", g_n = n + 1; g[n] = 0);
    BAD("index 0", g[3] = 0);
    BAD("index above the maximum", g[3] = NG_MAX + 1);
    BAD("duplicate index", g[6] = g[3]);
    BAD("value above the wire maximum", g[4] = 0x11; g[5] = 0x27 + 1);
    g_n = 2; BAD("short", (void)0);
    g_n = 0; BAD("empty", (void)0);
    #undef BAD
    // fuzz: random bytes never crash and whatever is accepted is within the limits
    uint32_t sd = 4242; int acc = 0;
    for (int it = 0; it < 200000; it++) {
        uint8_t b[40]; uint32_t l = 0; sd = sd * 1664525u + 1013904223u; l = (sd >> 12) % 30;
        for (uint32_t i = 0; i < l; i++) { sd = sd * 1664525u + 1013904223u; b[i] = (uint8_t)(sd >> 16); }
        if (l >= 3 && (sd & 1)) { b[0] = K_P3_LAT; b[1] = 1; b[2] = (uint8_t)((sd >> 5) % 8); if (sd & 2) l = 3 + 3u * b[2]; }
        int r[NG_MAX + 1]; if (lat_parse(b, l, r)) { acc++; for (int i = 1; i <= NG_MAX; i++) if (r[i] > LAT_WIRE_MAX || r[i] < -1) { CHECK(0, "fuzz: out-of-range value accepted"); break; } CHECK(r[0] == -1, "index 0 never set"); }
    }
    CHECK(acc > 0, "fuzz: some random frames were valid (%d), the rest rejected without a fault", acc);
    // the guest's control parser
    GCtl G; memset(&G, 0, sizeof G); CHECK(gctl_frame(&G, f, n) == 1 && G.lat_ver == 1 && G.lat_ms[2] == 22 && G.lat_ms[0] == -1, "guest: table received");
    uint8_t badf[4] = { K_P3_LAT, 1, 5, 0 }; CHECK(gctl_frame(&G, badf, 4) == 0, "guest: a malformed table frame is a malformed control frame (as for every private kind)");
    GCtl G2; memset(&G2, 0, sizeof G2); uint8_t unk[3] = { 0x7E, 1, 2 }; CHECK(gctl_frame(&G2, unk, 3) == 1 && G2.lat_ver == 0, "guest: an unknown kind is still ignored");
}
static void t_s17_line(void) {
    char o[200]; Ntc E;
    // plain host + 1 guest, and any 2-player session: the game's own text
    int lat[NG_MAX + 1]; for (int i = 0; i <= NG_MAX; i++) lat[i] = 10 * i;
    s17_lat_setup(&E, 0, 1 | 2, lat, 1000); CHECK(ntc_line_build(&E, 12, 1500, o, sizeof o) == 0 && !o[0], "host + 1 guest: passthrough (nothing replaced)");
    s17_lat_setup(&E, 1, 1 | 2, lat, 1000); CHECK(ntc_line_build(&E, 12, 1500, o, sizeof o) == 0, "guest 1 of 2 players: passthrough");
    s17_lat_setup(&E, 0, 1 | 4, lat, 1000); CHECK(ntc_line_build(&E, 12, 1500, o, sizeof o) == 0, "host with guest 2 only (the game's partner guest 1 is not there): passthrough");
    // host + guests 1..2 (3 players): the example of the feedback
    int l2[NG_MAX + 1] = { -1, 12, 38, 45, 0, 0, 0, 0 };
    s17_lat_setup(&E, 0, 1 | 2 | 4 | 8, l2, 1000);
    size_t n = ntc_line_build(&E, 12, 1500, o, sizeof o); CHECK(n && !strcmp(o, "Guest 2 38 ms, Guest 3 45 ms, Guest 1"), "host: '%s'  -> game prints 'CO-OP  with %s  12 ms'", o, o);
    printf("   LINE host (4 players):   CO-OP  with %s  12 ms\n", o);
    s17_lat_setup(&E, 2, 1 | 2 | 4 | 8, l2, 1000);
    n = ntc_line_build(&E, 20, 1500, o, sizeof o); CHECK(n && !strcmp(o, "Guest 1 32 ms, Guest 3 65 ms, Carol"), "guest 2 with its own 20 ms: others = own + theirs: '%s'", o);
    printf("   LINE guest 2 (own 20):   CO-OP  with %s  20 ms\n", o);
    s17_lat_setup(&E, 3, 1 | 2 | 4 | 8, l2, 1000);
    n = ntc_line_build(&E, 7, 1500, o, sizeof o); CHECK(n && !strcmp(o, "Guest 1 19 ms, Guest 2 45 ms, Carol"), "guest 3 with its own 7 ms: '%s'", o);
    n = ntc_line_build(&E, -1, 1500, o, sizeof o); CHECK(n && !strcmp(o, "Guest 1 57 ms, Guest 2 83 ms, Carol"), "guest 3, own value unknown: falls back to the host's entry for it (45): '%s'", o);
    // missing values
    int l3[NG_MAX + 1] = { -1, 12, -1, 45, 0, 0, 0, 0 };
    s17_lat_setup(&E, 0, 1 | 2 | 4 | 8, l3, 1000); ntc_line_build(&E, 12, 1500, o, sizeof o); CHECK(!strcmp(o, "Guest 2, Guest 3 45 ms, Guest 1"), "host: a guest without a value is shown by name only: '%s'", o);
    s17_lat_setup(&E, 2, 1 | 2 | 4 | 8, l3, 1000); ntc_line_build(&E, -1, 1500, o, sizeof o); CHECK(!strcmp(o, "Guest 1, Guest 3, Carol"), "guest with no own value and none for itself: names only: '%s'", o);
    s17_lat_setup(&E, 0, 1 | 2 | 4, NULL, 0); ntc_line_build(&E, 12, 1500, o, sizeof o); CHECK(!strcmp(o, "Guest 2, Guest 1"), "no table at all: names only: '%s'", o);
    s17_lat_setup(&E, 0, 1 | 2 | 4, l2, 1000); ntc_line_build(&E, 12, 1000 + NTC_LAT_FRESH_MS + 1, o, sizeof o); CHECK(!strcmp(o, "Guest 2, Guest 1"), "a table older than %d s counts as unknown: '%s'", NTC_LAT_FRESH_MS / 1000, o);
    // caps
    int l4[NG_MAX + 1] = { -1, 900, 990, 999, 0, 0, 0, 0 };
    s17_lat_setup(&E, 2, 1 | 2 | 4 | 8, l4, 1000); ntc_line_build(&E, 500, 1500, o, sizeof o); CHECK(!strcmp(o, "Guest 1 999+ ms, Guest 3 999+ ms, Carol"), "sums are capped at %d and shown as '999+': '%s'", LAT_CAP_MS, o);
    s17_lat_setup(&E, 0, 1 | 2 | 4, l4, 1000); ntc_line_build(&E, 12, 1500, o, sizeof o); CHECK(!strcmp(o, "Guest 2 990 ms, Guest 1"), "a host value below the cap is shown plainly: '%s'", o);
    // names: sanitised, the key never appears
    Roster r; memset(&r, 0, sizeof r); const char *nm[3] = { "Carol", "hunter2", "Dan {x}" };
    for (int i = 0; i < 3; i++) { r.present[i] = 1; r.count++; strcpy(r.name[i], nm[i]); }
    ntc_init(&E, ROLE_HOST, "hunter2"); ntc_roster(&E, 0, &r, 0); ntc_line_build(&E, 5, 1, o, sizeof o); CHECK(!strstr(o, "hunter2") && !strchr(o, '{') && !strchr(o, '}') && strstr(o, "Guest 1"), "the session key / braces cannot reach the line: '%s'", o);
    // lengths for N = 2..7 guests (3..8 players), host and a guest, with the longest names and 3-digit values
    printf("   lengths (limit %d; the game adds 12 characters before and up to 8 after):\n", LN_MAX);
    for (int ng = 2; ng <= 7; ng++) for (int pass = 0; pass < 3; pass++) {
        Roster q; memset(&q, 0, sizeof q); int mask = 1; for (int g = 1; g <= ng; g++) mask |= 1 << g;
        for (int i = 0; i <= ng; i++) { q.present[i] = 1; q.count++; if (pass == 0) { if (i == 0) strcpy(q.name[i], "Carol"); else snprintf(q.name[i], sizeof q.name[i], "Guest %d", i); } else snprintf(q.name[i], sizeof q.name[i], "Player%dLongName", i); }
        int lt[NG_MAX + 1]; for (int i = 0; i <= NG_MAX; i++) lt[i] = pass == 2 ? 600 + i : 30 + 7 * i;
        int self = pass == 0 ? 0 : 1 + (ng - 1) % ng; Ntc X; ntc_init(&X, self ? ROLE_GUEST : ROLE_HOST, "k"); ntc_roster(&X, self, &q, 0); int m2[NG_MAX + 1]; for (int i = 0; i <= NG_MAX; i++) m2[i] = i ? lt[i] : -1; ntc_lat_set(&X, m2, 0);
        size_t l = ntc_line_build(&X, 12, 100, o, sizeof o);
        CHECK(l > 0 && l == strlen(o) && l <= LN_MAX && s16_ascii(o) && !strchr(o, '{') && !strstr(o, "coop.status") && !strstr(o, "globe."), "N=%d pass %d: length %zu <= %d, ASCII, no key text: '%s'", ng, pass, l, LN_MAX, o);
        if (pass != 1) printf("   N=%d guests, %s, %s: %2zu  CO-OP  with %s  12 ms\n", ng, self ? "guest view" : "host view ", pass == 2 ? "long values" : "default names", l, o);
        // the buffer limit of the caller is respected exactly
        char b[16]; memset(b, 'X', sizeof b); size_t l2b = ntc_line_build(&X, 12, 100, b, 8); CHECK(strlen(b) < 8 && l2b < 8 && b[8] == 'X', "capacity 8: NUL-terminated, nothing beyond");
    }
    // fuzz: random rosters, tables, names, own values, capacities
    uint32_t sd = 99; const char *key = "sekrit-key";
    for (int it = 0; it < 30000; it++) {
        Roster q; memset(&q, 0, sizeof q); sd = sd * 1664525u + 1013904223u; int mask = ((int)(sd >> 8) & 255) | 1;
        for (int i = 0; i <= NG_MAX; i++) if (mask >> i & 1) { q.present[i] = 1; q.count++; sd = sd * 1664525u + 1013904223u; int k = (int)(sd >> 10) % 5; char *w = q.name[i];
            if (k == 0) strcpy(w, key); else { int l = (int)(sd >> 14) % (NAME_MAX + 1); for (int j = 0; j < l; j++) { sd = sd * 1664525u + 1013904223u; w[j] = (char)(sd >> 17); if (!w[j]) w[j] = 'a'; } w[l] = 0; } }
        sd = sd * 1664525u + 1013904223u; int self = (int)(sd >> 9) % (NG_MAX + 1); if (!q.present[self]) self = 0;
        Ntc X; ntc_init(&X, self ? ROLE_GUEST : ROLE_HOST, key); ntc_roster(&X, self, &q, 0);
        int mm[NG_MAX + 1]; for (int i = 0; i <= NG_MAX; i++) { sd = sd * 1664525u + 1013904223u; mm[i] = ((sd >> 11) & 7) == 0 ? -1 : (int)(sd >> 15) % 1200; }
        if (sd & 1) ntc_lat_set(&X, mm, 0);
        sd = sd * 1664525u + 1013904223u; int own = ((sd >> 3) & 3) == 0 ? -1 : (int)(sd >> 8) % 1500;
        size_t cap = 1 + (sd >> 20) % 90; char b[100]; memset(b, 'X', sizeof b); size_t l = ntc_line_build(&X, own, 100, b, cap);
        CHECK(l < cap && strlen(b) == l && b[cap] == 'X' && s16_ascii(b) && !strstr(b, key) && !strchr(b, '{') && (cap < LN_MAX + 8 || l <= LN_MAX), "fuzz: '%s' (cap %zu)", b, cap);
    }
}
static void t_s17_args(void) {
    char ms[8] = "42", nm[8] = "Bob"; TrArg a[2] = { { (uint64_t)(uintptr_t)"name", 4, (uint64_t)(uintptr_t)nm, 3 }, { (uint64_t)(uintptr_t)"ms", 2, (uint64_t)(uintptr_t)ms, 2 } }; TrArgs s = { a, 2 };
    CHECK(tr_find_arg(&s, "ms") == &a[1] && tr_find_arg(&s, "name") == &a[0] && !tr_find_arg(&s, "nam") && !tr_find_arg(&s, "msx"), "tr_find_arg: exact key match");
    CHECK(tr_arg_int(&a[1]) == 42, "ms = 42");
    strcpy(ms, "0"); a[1].vlen = 1; CHECK(tr_arg_int(&a[1]) == 0, "ms = 0");
    strcpy(ms, "123456"); a[1].vlen = 6; CHECK(tr_arg_int(&a[1]) == 123456, "6 digits");
    strcpy(ms, "1234567"); a[1].vlen = 7; CHECK(tr_arg_int(&a[1]) == -1, "7 characters: not accepted");
    strcpy(ms, "-5"); a[1].vlen = 2; CHECK(tr_arg_int(&a[1]) == -1, "negative: not a plain number");
    strcpy(ms, "4x"); a[1].vlen = 2; CHECK(tr_arg_int(&a[1]) == -1, "garbage");
    a[1].vlen = 0; CHECK(tr_arg_int(&a[1]) == -1 && tr_arg_int(NULL) == -1, "empty / NULL");
    a[1].vlen = 2; a[1].vptr = 0; CHECK(tr_arg_int(&a[1]) == -1, "NULL text");
}
// the roster summary on the persistent menu line: when it is due, and when it is not
static void t_s17_summary(void) {
    Ntc E; ntc_init(&E, ROLE_HOST, ""); Roster r; char o[SM_MAX + 40], nt[NTC_TXT]; int64_t t = 1000;
    r = s16_n(1 | 2); ntc_roster(&E, 0, &r, t); CHECK(!ntc_summary(&E, t + 100000, 1, o, sizeof o), "2 players: no summary, ever");
    r = s16_n(1 | 2 | 4); ntc_roster(&E, 0, &r, t += 2000);                          // guest 2 joins at t
    CHECK(!ntc_summary(&E, t + 100, 1, o, sizeof o), "right after the roster change: not yet (the join notice goes first)");
    CHECK(ntc_pump(&E, t + NTC_SETTLE_MS, -1, 1, nt, sizeof nt), "the join notice is shown after its settle time");
    int64_t shown = t + NTC_SETTLE_MS;
    CHECK(!ntc_summary(&E, shown + NTC_SUM_DELAY_MS - 1, 1, o, sizeof o), "a notice keeps the line for its display time (%d ms)", NTC_SUM_DELAY_MS);
    CHECK(!ntc_summary(&E, shown + NTC_SUM_DELAY_MS + 1, 0, o, sizeof o), "never in a HUD mode (flash, not the menu line)");
    CHECK(ntc_summary(&E, shown + NTC_SUM_DELAY_MS + 1, 1, o, sizeof o) && !strcmp(o, "MULTIPLAYER: 3 players - Carol (host), Bob, Dan"), "then the line settles on the roster summary: '%s'", o);
    CHECK(ntc_summary(&E, shown + NTC_SUM_DELAY_MS + 1, 1, o, sizeof o), "(still due until the caller confirms it was written: it may have been blocked by a game message)");
    ntc_summary_done(&E); CHECK(!ntc_summary(&E, shown + 10 * NTC_SUM_DELAY_MS, 1, o, sizeof o), "written once, then left alone");
    // a new join: notice first, summary after it
    r = s16_n(1 | 2 | 4 | 8); ntc_roster(&E, 0, &r, t += 60000);
    CHECK(!ntc_summary(&E, t + NTC_SUM_DELAY_MS + 100, 1, o, sizeof o) , "a queued notice always goes before the summary (%d queued)", E.qn);
    CHECK(ntc_pump(&E, t + NTC_SETTLE_MS, -1, 1, nt, sizeof nt) && strstr(nt, "joined"), "notice shown");
    shown = t + NTC_SETTLE_MS; CHECK(!ntc_summary(&E, shown + 1000, 1, o, sizeof o) && ntc_summary(&E, shown + NTC_SUM_DELAY_MS, 1, o, sizeof o) && strstr(o, "4 players") && strstr(o, "Eve"), "summary again, now with 4 players: '%s'", o);
    ntc_summary_done(&E);
    // join + leave of the same player back to the same text: the notice still replaced the line, so the summary is due again
    r = s16_n(1 | 2 | 4 | 8 | 16); ntc_roster(&E, 0, &r, t += 60000); ntc_pump(&E, t + NTC_SETTLE_MS, -1, 1, nt, sizeof nt); shown = t + NTC_SETTLE_MS;
    r = s16_n(1 | 2 | 4 | 8); ntc_roster(&E, 0, &r, t += 10000); ntc_pump(&E, t + 5000, -1, 1, nt, sizeof nt); shown = t + 5000;
    CHECK(strstr(nt, "left") && ntc_summary(&E, shown + NTC_SUM_DELAY_MS, 1, o, sizeof o) && strstr(o, "4 players"), "after a 'left' notice the summary is due again even though its text is the old one: '%s'", o);
    ntc_summary_done(&E);
    // the session ends: nothing more is written
    r = s16_n(1 | 2); ntc_roster(&E, 0, &r, t += 60000); CHECK(E.sum[0] == 0, "back to 2 players: no summary text");
    ntc_pump(&E, t + 5000, -1, 1, nt, sizeof nt);
    CHECK(!ntc_summary(&E, t + 100000, 1, o, sizeof o), "session over (2 players): the persistent line is not touched any more");
    // a guest that lost the host
    Ntc G; ntc_init(&G, ROLE_GUEST, ""); r = s16_n(1 | 2 | 4); ntc_roster(&G, 1, &r, 0); ntc_pump(&G, NTC_SELF_SETTLE_MS, -1, 1, nt, sizeof nt);
    CHECK(ntc_summary(&G, NTC_SELF_SETTLE_MS + NTC_SUM_DELAY_MS, 1, o, sizeof o), "guest: summary after its own join notice"); ntc_summary_done(&G);
    ntc_state(&G, ST_G_JOINED, 100); ntc_state(&G, ST_G_LEFT, 30000); ntc_pump(&G, 30000, -1, 1, nt, sizeof nt);
    CHECK(G.sum[0] == 0 && !ntc_summary(&G, 100000, 1, o, sizeof o), "guest lost the host: summary cleared, line left to the failure notice");
    // messages = 0
    Ntc Z; ntc_init(&Z, ROLE_HOST, ""); Z.enabled = 0; r = s16_n(7); ntc_roster(&Z, 0, &r, 0); CHECK(!ntc_summary(&Z, 100000, 1, o, sizeof o), "disabled: nothing");
    // fuzz: never longer than the limit
    uint32_t sd = 5; Ntc F; ntc_init(&F, ROLE_HOST, "kk"); int64_t tt = 0;
    for (int it = 0; it < 20000; it++) { sd = sd * 1664525u + 1013904223u; int mask = ((int)(sd >> 8) & 255) | 1; Roster q = s16_n(mask); ntc_roster(&F, 0, &q, tt += 300); if (ntc_summary(&F, tt += 7000, 1, o, sizeof o)) { CHECK(strlen(o) <= SM_MAX && s16_ascii(o), "fuzz: '%s'", o); ntc_summary_done(&F); } while (ntc_pump(&F, tt += 5000, -1, 1, nt, sizeof nt)) {} }
}
// relay: the Pong handling of the mod's own Ping and the held-back replies of the development switch
typedef struct { int n; uint8_t last[16]; int sink[8]; uint8_t kind[8]; } S17Cap;
static void s17_emit(void *ud, int sink, const uint8_t *f, uint32_t n) { S17Cap *c = (S17Cap *)ud; if (c->n < 8) { c->sink[c->n] = sink; c->kind[c->n] = f[0]; } c->n++; if (n <= 16) memcpy(c->last, f, n); }
static void t_s17_relay(void) {
    S17Cap cap; memset(&cap, 0, sizeof cap); static Relay R; relay_init(&R, &cap, s17_emit, NULL); lat_clock_us = s17_fake_clock;
    s17_clock = 5000000; uint8_t p[9]; lat_enc_ping(p, s17_clock); p[0] = K_PONG; s17_clock += 25000;
    r_gx_frame(&R, 3, p, 9); CHECK(lat_get_ms(&R.lat, 3, s17_clock) == 25 && cap.n == 0, "a Pong from guest 3 = 25 ms round trip, nothing forwarded (%d)", lat_get_ms(&R.lat, 3, s17_clock));
    // the guest's own Ping is answered at once (as in stage 16)
    uint8_t q[9]; q[0] = K_PING; wr64(q + 1, 777); r_gx_frame(&R, 3, q, 9); CHECK(cap.n == 1 && cap.sink[0] == 3 && cap.kind[0] == K_PONG && rd64(cap.last + 1) == 777, "a guest's Ping is answered with a Pong echoing its body");
    // development switch: reply held back
    R.dbg_pong_us[4] = 30000; cap.n = 0; r_gx_frame(&R, 4, q, 9); CHECK(cap.n == 0, "debug delay: the reply is held back");
    relay_dbg_flush(&R); CHECK(cap.n == 0, "...not yet due"); s17_clock += 29000; relay_dbg_flush(&R); CHECK(cap.n == 0, "...29 ms: not yet");
    s17_clock += 2000; relay_dbg_flush(&R); CHECK(cap.n == 1 && cap.sink[0] == 4 && cap.kind[0] == K_PONG && rd64(cap.last + 1) == 777, "...due: sent to guest 4, body intact");
    relay_dbg_flush(&R); CHECK(cap.n == 1, "sent only once");
    for (int i = 0; i < 10; i++) r_gx_frame(&R, 4, q, 9); s17_clock += 100000; relay_dbg_flush(&R); CHECK(cap.n <= 1 + 4, "the held-back queue is bounded (%d)", cap.n);
    // no clock: nothing measured, nothing breaks
    Relay *R2 = &R; lat_clock_us = NULL; p[0] = K_PONG; wr64(p + 1, 5); r_gx_frame(R2, 5, p, 9); CHECK(lat_get_ms(&R2->lat, 5, 100) == -1, "no clock: Pong ignored"); lat_clock_us = s17_fake_clock;
    // a guest joining resets the value of its slot
    lat_sample(&R.lat, 6, 50000, s17_clock); CHECK(lat_get_ms(&R.lat, 6, s17_clock) == 50, "value present"); lat_reset(&R.lat, 6); CHECK(lat_get_ms(&R.lat, 6, s17_clock) == -1, "reset");
}
static void t_s17_log(void) {
    CHECK(log_class("LAT table received from the host (#1, round trip host<->player, ms): g1=12") == LC_KEEP && log_class("LAT table (host, round trip host<->guest, ms): g1=1") == LC_KEEP, "the latency table lines are written (KEEP)");
}
static void t_s17_all(void) {
    printf("-- stage 17: latency table, K_P3_LAT frame, in-game line builder, roster summary timing, relay Pong\n");
    t_s17_lat(); t_s17_frame(); t_s17_line(); t_s17_args(); t_s17_summary(); t_s17_relay(); t_s17_log();
    printf("T-S17 latency/frame/line/args/summary/relay done\n");
}
