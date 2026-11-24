// tests_s25e.inc (mod 21.1): E - validation of an extra guest's loadout / money (plan3.h p3_lv_check / p3_money_ok, relay.h r_plan_edit / r_fz_event). Included by tests_s25.inc.
static void s25e_edit(NW *w, int g, uint32_t counter, int64_t money, const int64_t lv[PL_N], uint32_t mask, int with_money) {
    PBuf t = {0}; char b[80]; int n;
    if (with_money) { n = snprintf(b, sizeof b, "money = %lld\n", (long long)money); pb_add(&t, b, (size_t)n); }
    for (int i = 0; i < PL_N; i++) if (mask >> i & 1) { n = snprintf(b, sizeof b, "item = %d %lld\n", i, (long long)lv[i]); pb_add(&t, b, (size_t)n); }
    RBuf fr = {0}; p6_frame(&fr, K_PLAN_EDIT, counter, 0, 0, t.p, t.len); nw_feed_g(w, g, &fr); rb_free(&fr); pb_free(&t);
}
static void s25e_start(NW *w) { RBuf b = {0}; mk_start(&b); nw_feed_host(w, &b); rb_free(&b); }
static void t_s25_loadout(void) {
    // ---- the predicates ----
    CHECK(p3_lv_ok(0) && p3_lv_ok(1) && p3_lv_ok(P3_LV_MAX) && !p3_lv_ok(P3_LV_MAX + 1) && !p3_lv_ok(-1) && !p3_lv_ok(INT64_MIN) && !p3_lv_ok(INT64_MAX) && !p3_lv_ok(999999999999999999LL) && !p3_lv_ok(-999999999999999999LL), "S25 E level predicate boundaries");
    CHECK(p3_money_ok(0) && p3_money_ok(1159991296LL) && p3_money_ok(0x7F7FFFFFLL) && !p3_money_ok(0x7F800000LL) && !p3_money_ok(0x7FC00000LL) && !p3_money_ok(0x80000000LL) && !p3_money_ok(0xFFFFFFFFLL) && !p3_money_ok(0x100000000LL)
          && !p3_money_ok(-1) && !p3_money_ok(INT64_MIN) && !p3_money_ok(INT64_MAX), "S25 E money predicate boundaries (finite non-negative float bits)");
    { int64_t lv[PL_N] = {0}; int bad = 7; CHECK(p3_lv_check(lv, PL_ALL_ITEMS, &bad) && bad == -1, "S25 E all-zero loadout is fine");
      lv[18] = 1001; CHECK(!p3_lv_check(lv, PL_ALL_ITEMS, &bad) && bad == 18, "S25 E bad item index reported (%d)", bad); CHECK(p3_lv_check(lv, 0x3FFFFu, &bad), "S25 E a value outside the mask is not looked at"); }
    // ---- capture + freeze on the relay ----
    int64_t lv[PL_N]; uint32_t ctr;
    { NW *w = nw_new(2, 1, 1, 1); Relay *R = &w->R; ctr = 1; memset(lv, 0, sizeof lv); lv[0] = 3; lv[5] = 0; lv[7] = P3_LV_MAX; lv[18] = 1;
      s25e_edit(w, 2, ctr++, 31337, lv, PL_ALL_ITEMS, 1);
      CHECK(R->xlo_valid[2] && !memcmp(R->xlo[2], lv, sizeof lv) && R->x_has_money[2] && R->x_money[2] == 31337 && R->n_lo_refused[2] == 0, "S25 E a valid loadout (0, 1, 3 and exactly %d) is captured with its money", P3_LV_MAX);
      s25e_start(w); CHECK(R->fz.valid && R->fz.mode[2] == 1 && !memcmp(R->fz.lv[2], lv, sizeof lv), "S25 E ... and frozen at Start as the guest's own levels");
      nw_free(w); }
    // every item index, both sides of the bound
    for (int item = 0; item < PL_N; item++) for (int side = 0; side < 4; side++) {
        static const int64_t bad_v[4] = { P3_LV_MAX + 1, -1, INT64_MIN / 2, 999999999999999999LL };
        NW *w = nw_new(2, 1, 1, 1); Relay *R = &w->R; memset(lv, 0, sizeof lv); lv[3] = 2;
        s25e_edit(w, 2, 1, 5, lv, PL_ALL_ITEMS, 1); CHECK(R->xlo_valid[2], "S25 E item %d: valid first loadout", item);
        lv[item] = bad_v[side]; loglen = 0; logbuf[0] = 0; s25e_edit(w, 2, 2, 5, lv, PL_ALL_ITEMS, 1);
        CHECK(!R->xlo_valid[2] && R->n_lo_refused[2] == 1 && strstr(logbuf, "LOADOUT REFUSED"), "S25 E item %d level %lld refused (valid=%d refused=%llu)", item, (long long)bad_v[side], R->xlo_valid[2], (unsigned long long)R->n_lo_refused[2]);
        s25e_start(w); CHECK(R->fz.valid && R->fz.mode[2] == 0, "S25 E item %d level %lld: the frozen decision is 'copy the Guest seat'", item, (long long)bad_v[side]);
        { P3Lo lo; int fok = relay_fz_take(R, &lo); CHECK(!lo.mode[2] && !(fok && lo.mode[2]), "S25 E the host's own pool decision is no loadout either"); }
        nw_free(w);
    }
    // a refusal is not permanent: the guest's next valid loadout is used again; a valid one after an invalid one in the same session
    { NW *w = nw_new(2, 1, 1, 1); Relay *R = &w->R; memset(lv, 0, sizeof lv); lv[1] = -4; s25e_edit(w, 2, 1, 5, lv, PL_ALL_ITEMS, 1); CHECK(!R->xlo_valid[2], "S25 E negative level: refused");
      lv[1] = 4; s25e_edit(w, 2, 2, 5, lv, PL_ALL_ITEMS, 1); CHECK(R->xlo_valid[2] && R->xlo[2][1] == 4, "S25 E the next valid loadout is accepted again");
      s25e_start(w); CHECK(R->fz.mode[2] == 1 && R->fz.lv[2][1] == 4, "S25 E ... and is what is frozen");
      nw_free(w); }
    // partial edits: a bad value in a partial edit refuses; a good one still applies to the known loadout
    { NW *w = nw_new(2, 1, 1, 1); Relay *R = &w->R; memset(lv, 0, sizeof lv); s25e_edit(w, 2, 1, 5, lv, PL_ALL_ITEMS, 1); lv[4] = 6; s25e_edit(w, 2, 2, 5, lv, 1u << 4, 0);
      CHECK(R->xlo_valid[2] && R->xlo[2][4] == 6, "S25 E a partial edit with a valid level is applied");
      lv[4] = P3_LV_MAX + 1; s25e_edit(w, 2, 3, 5, lv, 1u << 4, 0); CHECK(!R->xlo_valid[2], "S25 E a partial edit with an out-of-range level refuses the loadout");
      nw_free(w); }
    // the gate at the freeze catches a value that got into the table another way
    { NW *w = nw_new(2, 1, 1, 1); Relay *R = &w->R; memset(lv, 0, sizeof lv); s25e_edit(w, 2, 1, 5, lv, PL_ALL_ITEMS, 1); R->xlo[2][9] = -7; loglen = 0; logbuf[0] = 0; s25e_start(w);
      CHECK(R->fz.valid && R->fz.mode[2] == 0 && strstr(logbuf, "LOADOUT REFUSED at Start: item 9 has level -7"), "S25 E the freeze refuses a bad table entry and logs it: %s", logbuf);
      nw_free(w); }
    // the LOADOUT frame every machine receives carries mode 0 for a refused guest and the values of a valid one
    { NW *w = nw_new(3, 1, 1, 1); Relay *R = &w->R; memset(lv, 0, sizeof lv); lv[0] = 2; s25e_edit(w, 2, 1, 5, lv, PL_ALL_ITEMS, 1); lv[0] = 5000; s25e_edit(w, 3, 1, 5, lv, PL_ALL_ITEMS, 1);
      for (int g = 0; g <= NG_MAX; g++) w->out[g].len = 0; s25e_start(w);
      P3Lo lo; int found = 0; { FrameAsm a; memset(&a, 0, sizeof a); fa_feed(&a, w->out[1].p, w->out[1].len); const uint8_t *f; uint32_t n; while (fa_next(&a, &f, &n) == 1) if (n >= 1 && f[0] == K_P3_LOADOUT && p3lo_parse(f, n, &lo)) found = 1; rb_free(&a.b); }
      CHECK(found && lo.mode[2] == 1 && lo.lv[2][0] == 2 && lo.mode[3] == 0, "S25 E the frame sent to guest 1: guest 2's validated levels, guest 3 (refused) = copy");
      nw_free(w); }
    // unreadable item / money lines: dropped from an extra guest's edit (the host game would read them as guest 1's loadout), kept for guest 1 as before (except a money line: with an extra guest joined every money line of every guest is removed, plan3.h)
    { static const char *const bad_lines[] = { "item = 3 99999999999999999999\n", "item = 19 5\n", "item = 2 3 4\n", "money = abc\n", "item = 7 1e3\n" };
      for (unsigned k = 0; k < sizeof bad_lines / sizeof bad_lines[0]; k++) for (int who = 1; who <= 2; who++) {
        NW *w = nw_new(2, 1, 1, 1); Relay *R = &w->R; memset(lv, 0, sizeof lv); lv[3] = 2; PBuf t = {0}; pb_add(&t, bad_lines[k], strlen(bad_lines[k])); pb_add(&t, "+ p T1 1 1\n", 11);
        for (int g = 0; g <= NG_MAX; g++) w->out[g].len = 0;
        RBuf fr = {0}; p6_frame(&fr, K_PLAN_EDIT, 1, 0, 0, t.p, t.len); nw_feed_g(w, who, &fr); rb_free(&fr);
        int seen = 0, board = 0; { FrameAsm a; memset(&a, 0, sizeof a); fa_feed(&a, w->out[0].p, w->out[0].len); const uint8_t *f; uint32_t n; while (fa_next(&a, &f, &n) == 1) if (n >= 1 && f[0] == K_PLAN_EDIT) { PlanFr pf; if (plan_parse(f, n, &pf)) { for (uint32_t i = 0; i + strlen(bad_lines[k]) <= pf.tlen; i++) if (!memcmp(pf.text + i, bad_lines[k], strlen(bad_lines[k]))) seen = 1; for (uint32_t i = 0; i + 8 <= pf.tlen; i++) if (!memcmp(pf.text + i, "+ p T1 1", 8)) board = 1; } } rb_free(&a.b); }
        CHECK(board && seen == (who == 1 && k != 3), "S25 E %s: unreadable line %u %s the host game (board line %s)", who == 1 ? "guest 1" : "guest 2", k, seen ? "reaches" : "is kept away from", board ? "kept" : "LOST");
        if (who == 2 && k != 3) CHECK(R->n_lo_refused[2] == 1 && !R->xlo_valid[2], "S25 E an unreadable item line refuses the guest's loadout (line %u)", k);
        pb_free(&t); nw_free(w); } }
    // money: boundaries on the wire
    { static const struct { int64_t v; int ok; } mt[] = { { 0, 1 }, { 1159991296LL, 1 }, { 0x7F7FFFFFLL, 1 }, { 0x7F800000LL, 0 }, { 0x7FC00000LL, 0 }, { 0x80000000LL, 0 }, { 4294967296LL, 0 }, { -1, 0 }, { -1159991296LL, 0 }, { 999999999999999999LL, 0 } };
      for (unsigned k = 0; k < sizeof mt / sizeof mt[0]; k++) { NW *w = nw_new(2, 1, 1, 1); Relay *R = &w->R; memset(lv, 0, sizeof lv); loglen = 0; logbuf[0] = 0; s25e_edit(w, 2, 1, mt[k].v, lv, PL_ALL_ITEMS, 1);
        CHECK(R->x_has_money[2] == mt[k].ok && (!mt[k].ok || R->x_money[2] == mt[k].v) && (mt[k].ok || (R->n_money_refused[2] == 1 && strstr(logbuf, "money value"))), "S25 E money %lld: %s", (long long)mt[k].v, mt[k].ok ? "kept" : "refused");
        CHECK(R->xlo_valid[2], "S25 E a refused money value does not refuse the loadout");
        nw_free(w); } }
    // a flood of bad edits: one log line per few (rate limited), counted
    { NW *w = nw_new(2, 1, 1, 1); Relay *R = &w->R; memset(lv, 0, sizeof lv); lv[2] = -1; loglen = 0; logbuf[0] = 0; for (uint32_t i = 1; i <= 100; i++) s25e_edit(w, 2, i, 5, lv, PL_ALL_ITEMS, 1);
      int cnt = 0; for (const char *p = logbuf; (p = strstr(p, "LOADOUT REFUSED:")); p++) cnt++; CHECK(R->n_lo_refused[2] == 100 && cnt >= 1 && cnt <= 8, "S25 E 100 bad edits: all counted, %d log lines", cnt); nw_free(w); }
    // the mod's pool arithmetic with the extreme values the old code accepted: no write outside the stock block, whatever the level (the investigation of what a negative / huge level did)
    { P3Cfg c; memset(&c, 0, sizeof c); c.police = 20; c.one = 1.f; for (int k = 0; k < PL_N; k++) { c.i2s[k] = (uint8_t)(k ? k : 8); c.charges[k] = 1; } c.i2s[1] = 7;
      static const int64_t ex[] = { -1, 0, 1, 1000, 1001 };      // (INT64_MIN / huge values are not run: signed multiplication overflow in the old formula is undefined behaviour; the validation keeps them out)
      for (unsigned e = 0; e < sizeof ex / sizeof ex[0]; e++) {
        float buf[P3_STOCK_N + 16]; for (int i = 0; i < P3_STOCK_N + 16; i++) buf[i] = 12345.f; int64_t l2[PL_N]; for (int i = 0; i < PL_N; i++) l2[i] = ex[e];
        p3_stock_from_levels(&c, l2, buf);
        int canary = 1; for (int i = P3_STOCK_N; i < P3_STOCK_N + 16; i++) if (buf[i] != 12345.f) canary = 0;
        CHECK(canary, "S25 E level %lld: nothing written beyond the stock block", (long long)ex[e]);
        if (ex[e] <= 0 && ex[e] >= -1) { int z = 1; for (int i = 0; i < P3_STOCK_N; i++) if (buf[i] != 0.f) z = 0; CHECK(z, "S25 E level %lld counts as 'absent' (stock 0) in the formula", (long long)ex[e]); }
      } }
}
