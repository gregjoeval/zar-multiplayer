// tests_share.inc: the game's two-player money sharing is switched off while an extra guest is joined (plan3.h plan_share_off / plan_share_apply, relay.h).
// Line shapes are those of the captured game v0.44.0 traffic (out of the live 2 / 3 player and Refund All logs): "gift = 1176616960" (10352.0f), "gtook = 1176616960", "money = 1180002544", "gmoney = 1153801421"; placeholder numbers.
#define SHT_GIFT "gift = 1176616960\n"
#define SHT_GTOOK "gtook = 1176616960\n"
#define SHT_GM "gmoney = 1153801421\n"
#define SHT_NC "money = 4286578688\n"      // the host's money as a guest is shown it (SH_NO_CASH_BITS)

// number of lines with key `key` (1 money, 2 gift, 3 gtook, 4 gmoney) in the texts of all frames of `kind` (13 Plan, 14 Plan_Edit, 7 Start) that went to `sink`
static int sht_count(NW *w, int sink, uint8_t kind, int key) {
    FrameAsm a; memset(&a, 0, sizeof a); fa_feed(&a, w->out[sink].p, w->out[sink].len);
    const uint8_t *f; uint32_t n; int cnt = 0;
    while (fa_next(&a, &f, &n) == 1) {
        const uint8_t *t; uint32_t tl; if (n < 1 || f[0] != kind || !frame_text(f, n, &t, &tl)) continue;
        uint32_t i = 0; while (i < tl) { uint32_t j = i; while (j < tl && t[j] != '\n') j++; const uint8_t *s = t + i, *e = t + j; if (e > s && e[-1] == '\r') e--; const uint8_t *eq; if (sh_key(s, e, &eq) == key) cnt++; i = j < tl ? j + 1 : j; }
    }
    rb_free(&a.b); return cnt;
}
static int sht_clean(NW *w, int sink, uint8_t kind, int allow_money) { return (allow_money || !sht_count(w, sink, kind, 1)) && !sht_count(w, sink, kind, 2) && !sht_count(w, sink, kind, 3) && !sht_count(w, sink, kind, 4); }
static void sht_start(NW *w, const char *text, int id) {      // the host's Start frame: [7][u64 id][u32 len][text]
    PBuf f = {0}; uint8_t h[13]; memset(h, 0, 13); h[0] = K_START; h[1] = (uint8_t)id; wr32(h + 9, (uint32_t)strlen(text)); pb_add(&f, h, 13); pb_add(&f, text, strlen(text));
    RBuf b = {0}; put_frame(&b, f.p, (uint32_t)f.len); own_clear(w); nw_feed_host(w, &b); rb_free(&b); pb_free(&f);
}
static int sht_start_text(NW *w, int sink, char *buf, size_t bn, uint32_t *flen) {      // text of the last Start frame that went to `sink`; also checks the length field against the frame
    FrameAsm a; memset(&a, 0, sizeof a); fa_feed(&a, w->out[sink].p, w->out[sink].len); const uint8_t *f; uint32_t n; int found = 0;
    while (fa_next(&a, &f, &n) == 1) if (n >= 13 && f[0] == K_START) { uint32_t l = rd32(f + 9); if (13u + l <= n && l < bn) { memcpy(buf, f + 13, l); buf[l] = 0; if (flen) *flen = n; found = 1; } }
    rb_free(&a.b); return found;
}

static void t_share_pure(void) {
    ShStat st; PBuf o = {0}; const char *t;
    // the grammar the game reads: key = text before the first '=', trimmed of white space (also Unicode), exact match
    static const struct { const char *s; int key; } K[] = {
        { "money = 5", 1 }, { "money=5", 1 }, { " money = 5", 1 }, { "\tmoney\t=\t5", 1 }, { "gift = 5", 2 }, { "gtook = 5", 3 }, { "gmoney = 5", 4 },
        { "\xC2\xA0gift = 5", 2 }, { "gift\xC2\xA0= 5", 2 }, { "\xC2\x85gift = 5", 2 }, { "gift\xE2\x80\xAF= 5", 2 }, { "\xE3\x80\x80gtook = 5", 3 }, { "\xE1\x9A\x80gmoney\xE2\x81\x9F= 5", 4 }, { "\xE2\x80\x8A money = 5", 1 }, { "gift = ", 2 }, { "gift =", 2 }, { "gift = abc", 2 },
        { "gift = 1 2", 2 }, { "gift==", 2 }, { "money = 0x1_0", 1 }, { "gtook = +5", 3 }, { "\vgift\f= 5", 2 },
        { "gif = 5", 0 }, { "giftx = 5", 0 }, { "Gift = 5", 0 }, { "GIFT = 5", 0 }, { "p gift = 5", 0 }, { "g money = 5", 0 }, { "+ p money = 5", 0 }, { "moneyy = 5", 0 }, { "item = 1 2", 0 }, { "gitem = 1 2", 0 },
        { "gift", 0 }, { "money", 0 }, { "", 0 }, { "=", 0 }, { "= gift", 0 }, { "x = gift = 5", 0 }, { "gi\xC2\xA0" "ft = 5", 0 }, { "\xC2\xA1gift = 5", 0 }, { "\xC2" "gift = 5", 0 },
    };
    for (unsigned k = 0; k < sizeof K / sizeof K[0]; k++) { const uint8_t *s = (const uint8_t *)K[k].s; const uint8_t *eq; int r = sh_key(s, s + strlen(K[k].s), &eq); CHECK(r == K[k].key && (r == 0) == (eq == NULL), "SHARE key of [%s]: %d, expected %d", K[k].s, r, K[k].key); }
    // direction to the host: money, gift, gmoney removed, gtook removed unless it is an acknowledgement <= the limit
    t = "money = 1180001280\nitem = 0 2\n+ p g1\ngift = 1176616960\ngtook = 1176616960\ngmoney = 7\n- p g2\n";
    CHECK(plan_share_apply((const uint8_t *)t, (uint32_t)strlen(t), SH_TO_HOST, 0, &o, &st) == 1 && st.n_drop == 4 && st.n_money == 1 && st.n_gift == 1 && st.n_gtook == 1 && st.n_gmoney == 1 && st.n_pass == 0
          && o.len == strlen("item = 0 2\n+ p g1\n- p g2\n") && !memcmp(o.p, "item = 0 2\n+ p g1\n- p g2\n", o.len), "SHARE to host: money, gift, gtook, gmoney removed, the rest in order"); pb_free(&o);
    CHECK(plan_share_apply((const uint8_t *)t, (uint32_t)strlen(t), SH_TO_HOST, 1176616960LL, &o, &st) == 1 && st.n_drop == 3 && st.n_pass == 1 && o.len == strlen("item = 0 2\n+ p g1\ngtook = 1176616960\n- p g2\n"), "SHARE to host: a gtook equal to the limit passes (%zu)", o.len); pb_free(&o);
    CHECK(plan_share_apply((const uint8_t *)t, (uint32_t)strlen(t), SH_TO_HOST, 1176616959LL, &o, &st) == 1 && st.n_pass == 0, "SHARE to host: a gtook above the limit is removed"); pb_free(&o);
    { static const char *const bad[] = { "gtook = 0x10\n", "gtook = -1\n", "gtook = 5 6\n", "gtook = \n", "gtook = abc\n", "gtook = 99999999999999999999\n", "gtook = +5\n", "gtook = 5.0\n", "gtook = 1_0\n" };
      for (unsigned k = 0; k < sizeof bad / sizeof bad[0]; k++) { CHECK(plan_share_apply((const uint8_t *)bad[k], (uint32_t)strlen(bad[k]), SH_TO_HOST, 1LL << 40, &o, &st) == 1 && o.len == 0 && st.n_pass == 0, "SHARE to host: gtook spelling %u (%s) is removed, not passed", k, bad[k]); pb_free(&o); }
      CHECK(plan_share_apply((const uint8_t *)"gtook = 0\n", 10, SH_TO_HOST, 0, &o, &st) == 0 && st.n_pass == 1, "SHARE to host: gtook = 0 with limit 0 passes untouched"); pb_free(&o); }
    // direction to a guest: gift, gtook, gmoney removed, money -> no cash, line ends kept (also CRLF and a last line without a terminator)
    t = "money = 1180002544\r\nitem = 0 8\r\np garrison = 1 2 1\r\ngift = 1176616960\r\ngtook = 5\r\ngmoney = 9";
    CHECK(plan_share_apply((const uint8_t *)t, (uint32_t)strlen(t), SH_TO_GUEST, 0, &o, &st) == 1 && st.n_drop == 3 && st.n_rep == 1 && st.has_gift && st.gift == 1176616960LL
          && o.len == strlen("money = 4286578688\r\nitem = 0 8\r\np garrison = 1 2 1\r\n") && !memcmp(o.p, "money = 4286578688\r\nitem = 0 8\r\np garrison = 1 2 1\r\n", o.len), "SHARE to guest: CRLF text, last line without terminator"); pb_free(&o);
    t = "item = 0 8\nmoney = 7"; CHECK(plan_share_apply((const uint8_t *)t, (uint32_t)strlen(t), SH_TO_GUEST, 0, &o, &st) == 1 && o.len == strlen("item = 0 8\nmoney = 4286578688") && !memcmp(o.p, "item = 0 8\nmoney = 4286578688", o.len), "SHARE to guest: a money line without terminator"); pb_free(&o);
    // Start: only gmoney (every spelling, any number of lines); money, gift, gtook stay
    t = "money = 1180002544\nitem = 0 8\ngift = 5\ngtook = 6\ngitem = 0 1\ngmoney = 7\n\xC2\xA0gmoney = 8\n";
    CHECK(plan_share_apply((const uint8_t *)t, (uint32_t)strlen(t), SH_START, 0, &o, &st) == 1 && st.n_drop == 2 && o.len == strlen("money = 1180002544\nitem = 0 8\ngift = 5\ngtook = 6\ngitem = 0 1\n"), "SHARE Start: only the gmoney lines go (%zu)", o.len); pb_free(&o);
    // nothing to change: no output, the caller keeps the original bytes
    t = "money = 1\ngift = 2\ngtook = 3\ngmoney = 4\n"; CHECK(plan_share_apply((const uint8_t *)"p a = 1\nitem = 1 2\n- p x\n", 25, SH_TO_HOST, 0, &o, &st) == 0 && o.len == 0, "SHARE a text without share lines is left alone"); pb_free(&o);
    CHECK(plan_share_apply((const uint8_t *)t, 0, SH_TO_HOST, 0, &o, &st) == 0, "SHARE an empty text is left alone");
    CHECK(plan_share_apply((const uint8_t *)"money = 1\n", 10, SH_START, 0, &o, &st) == 0 && plan_share_apply((const uint8_t *)"gift = 1\ngtook = 2\n", 18, SH_START, 0, &o, &st) == 0, "SHARE Start keeps money, gift and gtook");
    // a gift line only informs the caller (has_gift / gift): the largest valid value
    t = "gift = 5\ngift = 9\ngift = abc\ngift = 7\n"; plan_share_off((const uint8_t *)t, (uint32_t)strlen(t), SH_START, 0, NULL, &st); CHECK(st.has_gift && st.gift == 9 && st.n_gift == 4, "SHARE the largest gift value (%lld)", (long long)st.gift);
    // the value printed for the partner is exactly -infinity as the game reads it (the low 32 bits of the 64 bit integer)
    { uint32_t b = (uint32_t)SH_NO_CASH_BITS; float fl; memcpy(&fl, &b, 4); CHECK(b == 0xFF800000u && fl < 0 && fl * 0 != fl * 0 && (fl + 5.0f) == fl, "SHARE the no-cash value is -infinity (0x%08X)", b);
      float own = 20000.f, x = ((own - (0.f + fl)) - 150.f) * 0.5f; CHECK(x > 3e38f, "SHARE the game's share step computes +infinity for the no-cash partner (its conversion to int64 is the indefinite value, never > 0)");
      float sur = ((300.f + (0.f + fl)) - own) * 0.5f; CHECK(sur < -1e30f, "SHARE the game's opening-notice surplus with the no-cash partner is -infinity"); }
}

static void t_share_replay(void) {
    // the bug as seen on screen with three players: one host gift of 10,352 forwarded to both guests, both took it; guest 2's gtook reached the host game as if from guest 1
    NW *w = nw_new(2, 1, 1, 1); Relay *R = &w->R; char *t; OwFr o;
    CHECK(R->sh_on == 1, "SHARE the switch is on with an extra guest joined");
    uint32_t m1 = own_edit(w, 1, 1, "money = 1180001280\nitem = 0 0\n+ p " OWT_GA "\n"); CHECK(m1 != 0 && sht_clean(w, 0, K_PLAN_EDIT, 0), "SHARE guest 1's edit reaches the host game without its money line");
    uint32_t m2 = own_edit(w, 2, 1, "money = 1180001280\n+ p " OWT_ZB "\n"); CHECK(m2 > m1 && sht_clean(w, 0, K_PLAN_EDIT, 0), "SHARE guest 2's edit reaches the host game without its money line");
    // the host game's gift (it would not make one with its record cleared, but the line must never reach a guest whatever the host says)
    own_plan(w, 2, m2, 0, "money = 1180002544\np " OWT_MH "\ng " OWT_GA "\ng " OWT_ZB "\n" SHT_GIFT);
    for (int g = 1; g <= 2; g++) { CHECK(sht_clean(w, g, K_PLAN, 1) && sht_count(w, g, K_PLAN, 1) == 1, "SHARE guest %d gets no gift / gtook / gmoney line", g); }
    t = own_txt(w, 1, K_PLAN); CHECK(own_eq(t, SHT_NC "p " OWT_MH "\ng " OWT_GA "\np " OWT_ZB "\n"), "SHARE guest 1's Plan: its own line g, the other's p, the host's money as no cash, no gift: [%s]", t); free(t);
    t = own_txt(w, 2, K_PLAN); CHECK(own_eq(t, SHT_NC "p " OWT_MH "\np " OWT_GA "\ng " OWT_ZB "\n"), "SHARE guest 2's Plan: [%s]", t); free(t);
    // both guests acknowledge (what the unmodified game would have sent after taking the gift) and offer gifts of their own: nothing reaches the host game
    for (int g = 1; g <= 2; g++) { own_edit(w, g, 2, "money = 1180001280\n" SHT_GTOOK "gift = 1153593344\n" SHT_GM "+ p " OWT_GB "\n"); CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && own_eq(o.text, "+ p " OWT_GB "\n"), "SHARE guest %d: money, gtook, gift and gmoney removed, the placement kept: [%s]", g, o.text); free(o.text); }
    CHECK(sht_clean(w, 0, K_PLAN_EDIT, 0), "SHARE the host game never sees a share line from any guest");
    CHECK(R->x_has_money[1] && R->x_money[1] == 1180001280LL && R->x_has_money[2] && R->x_money[2] == 1180001280LL, "SHARE the mod keeps the money of guest 1 and guest 2 (%lld / %lld)", (long long)R->x_money[1], (long long)R->x_money[2]);
    // the host Plan after the edits: still nothing, even though the host repeats its gift in every Plan
    own_plan(w, 3, m2 + 2, 0, "money = 1180002544\np " OWT_MH "\n" SHT_GIFT SHT_GTOOK);
    for (int g = 1; g <= 2; g++) CHECK(sht_clean(w, g, K_PLAN, 1), "SHARE guest %d: a repeated gift is not forwarded", g);
    // the Plan_Want / join path: the cached Plan is shown the same way
    { RBuf fr = {0}; p6_frame(&fr, K_PLAN_WANT, 5, 0, 0, NULL, 0); own_clear(w); nw_feed_g(w, 2, &fr); rb_free(&fr); CHECK(sht_clean(w, 2, K_PLAN, 1) && sht_count(w, 2, K_PLAN, 1) == 1, "SHARE the cached Plan sent on Plan_Want has no share line and shows no cash"); }
    nw_free(w);
}

static void t_share_start(void) {
    // the Start text: every guest keeps its own money (no gmoney), everything else byte for byte; the frame stays well formed
    NW *w = nw_new(2, 1, 1, 1); char b1[2048], b2[2048]; uint32_t fl1 = 0, fl2 = 0;
    const char *st = "money = 1180002544\nitem = 0 8\ng " OWT_GA "\np " OWT_MH "\ngitem = 0 0\ngitem = 1 2\n" SHT_GM SHT_GM;
    sht_start(w, st, 3);
    CHECK(sht_start_text(w, 1, b1, sizeof b1, &fl1) && sht_start_text(w, 2, b2, sizeof b2, &fl2), "SHARE both guests get the Start frame");
    CHECK(!strcmp(b1, "money = 1180002544\nitem = 0 8\ng " OWT_GA "\np " OWT_MH "\ngitem = 0 0\ngitem = 1 2\n") && !strcmp(b1, b2) && fl1 == fl2 && fl1 == 13 + strlen(b1), "SHARE the Start text carries no gmoney line: [%s]", b1);
    CHECK(sht_count(w, 0, K_START, 4) == 0, "SHARE nothing is sent to the host game");
    { FrameAsm a; memset(&a, 0, sizeof a); fa_feed(&a, w->out[1].p, w->out[1].len); const uint8_t *f; uint32_t n; int ok = 0; while (fa_next(&a, &f, &n) == 1) if (f[0] == K_START) ok = f[1] == 3 && rd32(f + 9) == strlen(b1); rb_free(&a.b); CHECK(ok, "SHARE the Start id is kept and the length field is the new length"); }
    // bytes after the text (a frame the game wrote with a tail) stay
    { PBuf f = {0}; uint8_t h[13]; memset(h, 0, 13); h[0] = K_START; h[1] = 9; const char *tx = "money = 5\n" SHT_GM; wr32(h + 9, (uint32_t)strlen(tx)); pb_add(&f, h, 13); pb_add(&f, tx, strlen(tx)); pb_add(&f, "TAIL", 4);
      RBuf b = {0}; put_frame(&b, f.p, (uint32_t)f.len); own_clear(w); nw_feed_host(w, &b); rb_free(&b);
      FrameAsm a; memset(&a, 0, sizeof a); fa_feed(&a, w->out[2].p, w->out[2].len); const uint8_t *fr; uint32_t n; int ok = 0; while (fa_next(&a, &fr, &n) == 1) if (fr[0] == K_START) ok = n == 13 + 10 + 4 && rd32(fr + 9) == 10 && !memcmp(fr + 13, "money = 5\n", 10) && !memcmp(fr + 23, "TAIL", 4); rb_free(&a.b); pb_free(&f); CHECK(ok, "SHARE bytes after the Start text are kept"); }
    // a Start with no gmoney goes out byte for byte (also the frame bytes: the id and the rest)
    { const char *s2 = "money = 5\nitem = 0 8\ngift = 1176616960\ngtook = 1176616960\np " OWT_MH "\n"; sht_start(w, s2, 4); CHECK(sht_start_text(w, 1, b1, sizeof b1, &fl1) && !strcmp(b1, s2), "SHARE a Start without gmoney is unchanged (gift / gtook / money stay in a Start)"); }
    // the ownership table still sees the ORIGINAL Start text (settles pending adds) and the pending adds are settled
    { own_edit(w, 2, 5, "+ p " OWT_GB "\n"); sht_start(w, "g " OWT_GB "\n" SHT_GM, 5); CHECK(w->R.own.np == 0, "SHARE the ownership table is settled by the Start text as before"); }
    nw_free(w);
    // two players: the Start frame with its gmoney goes to guest 1 byte for byte
    w = nw_new(1, 1, 1, 1); sht_start(w, st, 3); CHECK(sht_start_text(w, 1, b1, sizeof b1, &fl1) && !strcmp(b1, st), "SHARE two players: the Start text keeps its gmoney lines"); nw_free(w);
    // Continue of a co-op save with three players: the first Plan and the Start both carry the saved guest money (gmoney) - no guest takes it
    w = nw_new(2, 1, 1, 1); own_plan(w, 1, 0, 0, "money = 1180002544\ng " OWT_GA "\n" SHT_GM);
    CHECK(sht_clean(w, 1, K_PLAN, 1) && sht_clean(w, 2, K_PLAN, 1), "SHARE Continue with three players: the saved guest money (gmoney) is not handed to any guest"); nw_free(w);
}

static void t_share_compose(void) {
    // the ownership view (own3.h) and the share switch on the same Plan / edit
    NW *w = nw_new(3, 1, 1, 1); Relay *R = &w->R; char *t; OwFr o; uint32_t L[4];
    uint32_t m = own_edit(w, 1, 1, "money = 7\n+ p " OWT_GA "\n"); own_edit(w, 3, 1, "+ p " OWT_ZB "\n");
    own_plan(w, 2, m + 1, 0, "money = 1180002544\np " OWT_MH "\ng " OWT_GA "\ng " OWT_ZB "\n" SHT_GM SHT_GIFT SHT_GTOOK);
    t = own_txt(w, 1, K_PLAN); CHECK(own_eq(t, SHT_NC "p " OWT_MH "\ng " OWT_GA "\np " OWT_ZB "\n"), "SHARE+OWN guest 1: [%s]", t); free(t);
    t = own_txt(w, 2, K_PLAN); CHECK(own_eq(t, SHT_NC "p " OWT_MH "\np " OWT_GA "\np " OWT_ZB "\n"), "SHARE+OWN guest 2 (placed nothing): [%s]", t); free(t);
    t = own_txt(w, 3, K_PLAN); CHECK(own_eq(t, SHT_NC "p " OWT_MH "\np " OWT_GA "\ng " OWT_ZB "\n"), "SHARE+OWN guest 3: [%s]", t); free(t);
    for (int g = 1; g <= 3; g++) { own_last(w, g, K_PLAN, &o); L[g] = o.flen; free(o.text); }
    CHECK(L[1] == L[2] && L[2] == L[3], "SHARE+OWN every guest gets the same frame length (%u/%u/%u)", L[1], L[2], L[3]);
    // an edit with a removal of another guest's line, a gift, a money line: the removal and the share lines are dropped, the rest stays, both counters are right
    own_edit(w, 2, 2, "money = 3\n- p " OWT_GA "\ngift = 5\n+ p " OWT_GB "\ngtook = 6\n" SHT_GM "- p " OWT_ZB "\n");
    own_last(w, 0, K_PLAN_EDIT, &o); CHECK(own_eq(o.text, "+ p " OWT_GB "\n"), "SHARE+OWN a mixed edit of guest 2: [%s]", o.text); free(o.text);
    CHECK(R->own.n_drop[2][0] == 2 && R->own.n_drop[2][1] == 0, "SHARE+OWN the dropped removals are counted by the ownership filter (%llu/%llu)", (unsigned long long)R->own.n_drop[2][0], (unsigned long long)R->own.n_drop[2][1]);
    // guest 1's own removal of its line passes, its money / gift go
    own_edit(w, 1, 2, "money = 9\ngift = 4\n- p " OWT_GA "\n"); own_last(w, 0, K_PLAN_EDIT, &o); CHECK(own_eq(o.text, "- p " OWT_GA "\n"), "SHARE+OWN guest 1: own removal passes, share lines go: [%s]", o.text); free(o.text);
    // merged counters are not disturbed: ids strictly increase, acks are per guest
    { uint32_t a1 = own_edit(w, 1, 3, "money = 1\n"), a2 = own_edit(w, 2, 3, "money = 1\n"), a3 = own_edit(w, 3, 2, "money = 1\n"); CHECK(a1 != 0 && a2 == a1 + 1 && a3 == a2 + 1, "SHARE an edit that holds only share lines is still forwarded with its counter (%u %u %u)", a1, a2, a3); }
    nw_free(w);
}

static void t_share_transitions(void) {
    // two players: nothing changes, byte for byte, in both directions (the unmodified game's sharing works)
    NW *w = nw_new(1, 1, 1, 1); Relay *R = &w->R; OwFr o; char *t;
    CHECK(R->sh_on == 0, "SHARE two players: the switch is off");
    { const char *ed = "money = 1180001280\nitem = 0 0\n+ p " OWT_GA "\n" SHT_GIFT SHT_GTOOK SHT_GM; own_edit(w, 1, 1, ed); CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && own_eq(o.text, ed), "SHARE two players: guest 1's edit with money / gift / gtook / gmoney reaches the host game byte for byte"); free(o.text); }
    { const char *pl = "money = 1180002544\nitem = 0 8\ng " OWT_GA "\n" SHT_GM SHT_GIFT SHT_GTOOK; own_plan(w, 2, 1, 0, pl); t = own_txt(w, 1, K_PLAN); CHECK(own_eq(t, pl), "SHARE two players: the host Plan reaches guest 1 byte for byte, share lines and real money included: [%s]", t); free(t); }
    CHECK(R->sh_gift == 1176616960LL, "SHARE the host's gift total is remembered (%lld)", (long long)R->sh_gift);
    CHECK(!R->x_has_money[1], "SHARE two players: guest 1's money is not tracked");
    // a third player joins mid-planning after the gift was exchanged between the host and guest 1 (pending totals on both sides)
    { RBuf b = {0}; nw_hello(&b, "Late"); loglen = 0; logbuf[0] = 0; own_clear(w); nw_feed_g(w, 2, &b); rb_free(&b); }
    CHECK(R->sh_on == 1 && strstr(logbuf, "SHARE OFF (extra guest joined)"), "SHARE the join switches it on and logs it once: %s", logbuf);
    CHECK(sht_clean(w, 2, K_PLAN, 1) && sht_count(w, 2, K_PLAN, 1) == 1, "SHARE the cached Plan sent to the joining guest has no gift / gtook / gmoney and shows no cash");
    t = own_txt(w, 2, K_PLAN); CHECK(own_eq(t, SHT_NC "item = 0 8\np " OWT_GA "\n"), "SHARE ... [%s]", t); free(t);
    // guest 1's late acknowledgement of the host's gift (taken before the join) passes: the Start gate gift <= max gtook must still be able to open; one above it, or from guest 2, does not
    own_edit(w, 1, 2, "money = 1180001280\n" SHT_GTOOK); CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && own_eq(o.text, SHT_GTOOK), "SHARE guest 1's acknowledgement of the host's own gift passes: [%s]", o.text); free(o.text);
    own_edit(w, 1, 3, "gtook = 1176616961\n"); CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && o.tlen == 0, "SHARE ... one above the host's gift does not"); free(o.text);
    own_edit(w, 2, 1, SHT_GTOOK); CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && o.tlen == 0, "SHARE ... guest 2's never does"); free(o.text);
    own_edit(w, 1, 4, "gift = 1176616960\n"); CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && o.tlen == 0, "SHARE a gift from guest 1 is removed"); free(o.text);
    // guest 1 now gets the host's Plan without the share lines and with no cash; its own placement mark and counters are as before
    own_plan(w, 3, 4, 0, "money = 1180002544\ng " OWT_GA "\n" SHT_GIFT SHT_GTOOK SHT_GM); t = own_txt(w, 1, K_PLAN); CHECK(own_eq(t, SHT_NC "g " OWT_GA "\n"), "SHARE guest 1 after the join: [%s]", t); free(t);
    // the host game answers with a Plan of the NEXT phase (Start settled the old one): the remembered gift is gone, a late acknowledgement no longer passes
    sht_start(w, "money = 5\n", 1); CHECK(R->sh_gift == 0, "SHARE Start wipes the remembered gift total (the game wipes its own)");
    own_edit(w, 1, 5, SHT_GTOOK); CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && o.tlen == 0, "SHARE after Start no acknowledgement passes"); free(o.text);
    // a gift of the host's AFTER the join (cannot happen with its record cleared; the relay must not trust it): never acknowledgeable
    own_plan(w, 4, 5, 0, "money = 1180002544\n" SHT_GIFT); CHECK(R->sh_gift == 0, "SHARE a gift line that appears while the switch is on is not remembered");
    own_edit(w, 1, 6, SHT_GTOOK); CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && o.tlen == 0, "SHARE ... and its acknowledgement does not pass (the replay case)"); free(o.text);
    // the last extra guest leaves: from the next message on everything is as in the unmodified game again
    loglen = 0; logbuf[0] = 0; relay_gx_reset(R, 2);
    CHECK(R->sh_on == 0 && strstr(logbuf, "SHARE ON again (extra guest left)"), "SHARE the leave switches it off again and logs it: %s", logbuf);
    { const char *pl = "money = 1180002544\nitem = 0 8\ng " OWT_GA "\n" SHT_GM SHT_GIFT SHT_GTOOK; own_plan(w, 5, 6, 0, pl); t = own_txt(w, 1, K_PLAN); CHECK(own_eq(t, pl), "SHARE after the leave: the host Plan is byte for byte again: [%s]", t); free(t); }
    { const char *ed = "money = 1180001280\n" SHT_GIFT SHT_GTOOK SHT_GM; own_edit(w, 1, 7, ed); CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && own_eq(o.text, ed), "SHARE after the leave: guest 1's edit is byte for byte again"); free(o.text); }
    sht_start(w, "money = 5\n" SHT_GM, 2); { char b1[256]; CHECK(sht_start_text(w, 1, b1, sizeof b1, NULL) && !strcmp(b1, "money = 5\n" SHT_GM), "SHARE after the leave: the Start text keeps its gmoney"); }
    nw_free(w);
    // two extra guests: one leaving does not end it; the second does
    w = nw_new(3, 1, 1, 1); R = &w->R; relay_gx_reset(R, 3); CHECK(R->sh_on == 1, "SHARE one of two extra guests left: still off");
    own_plan(w, 1, 0, 0, "money = 5\n" SHT_GIFT); CHECK(sht_clean(w, 1, K_PLAN, 1) && sht_clean(w, 2, K_PLAN, 1), "SHARE ... and still no gift line");
    relay_gx_reset(R, 2); CHECK(R->sh_on == 0, "SHARE both left: on again"); own_plan(w, 2, 0, 0, "money = 5\n" SHT_GIFT); CHECK(sht_count(w, 1, K_PLAN, 2) == 1, "SHARE ... the gift reaches guest 1 again");
    nw_free(w);
    // the session ends: the switch and the remembered gift are forgotten
    w = nw_new(2, 1, 1, 1); R = &w->R; own_plan(w, 1, 0, 0, "money = 5\n"); relay_s1_reset(R); CHECK(R->sh_on == 0 && R->sh_gift == 0, "SHARE a session reset clears the switch");
    nw_free(w);
    // a RETRY / next level / Continue is a new planning phase after a Start: covered by the Start and Continue checks above (the same texts, nothing carries over but the switch)
}

static void t_share_unengaged(void) {
    // the planning paths are not engaged (host ZAR_PLAN3 off) but an extra guest is joined: the share lines still do not reach anybody
    NW *w = nw_new(2, 0, 0, 1); Relay *R = &w->R; OwFr o; char *t;
    CHECK(R->sh_on == 1 && !plan3_on_fn(R), "SHARE plan3 off, extra guest joined: switch on, planning paths not engaged");
    own_plan(w, 1, 0, 0, "money = 1180002544\np " OWT_MH "\n" SHT_GIFT SHT_GM SHT_GTOOK);
    t = own_txt(w, 1, K_PLAN); CHECK(own_eq(t, SHT_NC "p " OWT_MH "\n"), "SHARE (plan3 off) guest 1's Plan: [%s]", t); free(t);
    t = own_txt(w, 2, K_PLAN); CHECK(own_eq(t, SHT_NC "p " OWT_MH "\n"), "SHARE (plan3 off) guest 2's Plan: [%s]", t); free(t);
    { OwFr a, b; own_last(w, 1, K_PLAN, &a); own_last(w, 2, K_PLAN, &b); CHECK(a.a == 1 && a.b == 0 && b.a == 1 && b.b == 0 && !a.flag && !b.flag, "SHARE (plan3 off) the frame header is as the host wrote it"); free(a.text); free(b.text); }
    own_clear(w); { RBuf fr = {0}; const char *ed = "money = 5\n" SHT_GIFT SHT_GTOOK "+ p " OWT_GA "\n"; p6_frame(&fr, K_PLAN_EDIT, 4, 0, 0, (const uint8_t *)ed, strlen(ed)); nw_feed_g(w, 1, &fr); rb_free(&fr); }
    { FrameAsm a; memset(&a, 0, sizeof a); fa_feed(&a, w->out[0].p, w->out[0].len); const uint8_t *f; uint32_t n; PlanFr p; int ok = 0; while (fa_next(&a, &f, &n) == 1) if (f[0] == K_PLAN_EDIT && plan_parse(f, n, &p)) ok = p.a == 4 && p.tlen == strlen("+ p " OWT_GA "\n") && !memcmp(p.text, "+ p " OWT_GA "\n", p.tlen); rb_free(&a.b); CHECK(ok, "SHARE (plan3 off) guest 1's edit goes on with its own counter, without the share lines"); }
    own_clear(w); { RBuf fr = {0}; const char *ed = "item = 0 1\n+ p " OWT_GA "\n"; p6_frame(&fr, K_PLAN_EDIT, 5, 0, 0, (const uint8_t *)ed, strlen(ed)); nw_feed_g(w, 1, &fr); rb_free(&fr); CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && own_eq(o.text, ed), "SHARE (plan3 off) an edit without share lines is forwarded unchanged"); free(o.text); }
    // the Start frame
    { char b1[256]; sht_start(w, "money = 5\n" SHT_GM, 2); CHECK(sht_start_text(w, 1, b1, sizeof b1, NULL) && !strcmp(b1, "money = 5\n") && sht_start_text(w, 2, b1, sizeof b1, NULL) && !strcmp(b1, "money = 5\n"), "SHARE (plan3 off) the Start text has no gmoney either"); }
    nw_free(w);
    // not engaged on the host's stream (tx / rx not ours yet): nothing is sent to guest 1 by the relay, the extra guest still gets the Plan without share lines
    w = nw_new(2, 1, 1, 0); own_plan(w, 1, 0, 0, "money = 1180002544\n" SHT_GIFT);
    CHECK(w->out[1].len == 0 && sht_clean(w, 2, K_PLAN, 1), "SHARE (not engaged) the relay sends nothing to guest 1 (the game's own stream carries it); guest 2 gets no gift line"); nw_free(w);
}

static void t_share_hostile(void) {
    // an extra guest's edit with every hostile spelling of a share line: none reaches the host game
    static const char *const bad[] = {
        "money=5\n", " money = 5\n", "\tmoney\t=\t5\n", "money = 5\r\n", "\xC2\xA0money = 5\n", "money\xC2\xA0= 5\n", "\xE3\x80\x80money = 5\n", "money = 0x10\n", "money = 1_000\n", "money = 4294967295\n", "money = abc\n", "money =\n", "money = 1 2\n",
        "gift=5\n", " gift = 5\n", "gift\t=\t5\n", "\xE2\x80\xAFgift = 5\n", "gift\xE1\x9A\x80= 5\n", "gift = 0x10\n", "gift = -5\n", "gift = 1e9\n", "gift =\n", "gift = 1 2\n",
        "gtook=5\n", " gtook = 5\n", "\xC2\x85gtook = 5\n", "gtook = 0x10\n", "gtook = 5 6\n", "gmoney=5\n", " gmoney = 5\n", "gmoney\xE2\x81\x9F= 5\n", "gmoney = abc\n", "\vgmoney\f=\v5\n",
    };
    for (int who = 1; who <= 3; who++) for (unsigned k = 0; k < sizeof bad / sizeof bad[0]; k++) {
        NW *w = nw_new(3, 1, 1, 1); OwFr o; char tx[200]; snprintf(tx, sizeof tx, "%s+ p " OWT_GA "\nmarker = 1\n", bad[k]); own_edit(w, who, 1, tx);
        CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && own_eq(o.text, "+ p " OWT_GA "\nmarker = 1\n"), "SHARE hostile spelling %u from guest %d removed: [%s]", k, who, o.text ? o.text : "(none)"); free(o.text); nw_free(w);
    }
    // lines that only look like share lines stay (the game does not read them either): another key, a board line, a diff line
    { NW *w = nw_new(2, 1, 1, 1); OwFr o; const char *ed = "Gift = 5\ngiftx = 5\nGTOOK = 5\ngif = 5\nitem = 0 1\n+ p gift = 5\nmoney\ngift\n"; own_edit(w, 2, 1, ed);
      own_last(w, 0, K_PLAN_EDIT, &o); CHECK(o.text && strstr(o.text, "Gift = 5\ngiftx = 5\nGTOOK = 5\ngif = 5\n") && strstr(o.text, "+ p gift = 5\n") && strstr(o.text, "\ngift\n"), "SHARE other keys and diff lines are not touched: [%s]", o.text); free(o.text); nw_free(w); }
    // hostile Plans from the host side are scrubbed the same way for the guests
    { NW *w = nw_new(2, 1, 1, 1); own_plan(w, 1, 0, 0, " gift = 1\n\xC2\xA0gtook = 2\ngmoney\t=\t3\n\xE3\x80\x80money = 4\nmoney=5\n"); char *t = own_txt(w, 2, K_PLAN);
      CHECK(own_eq(t, SHT_NC SHT_NC), "SHARE hostile spellings in a host Plan: share lines gone, both money lines no cash: [%s]", t); free(t); nw_free(w); }
}

static void t_share_big(void) {
    // oversized and bounded input: a megabyte of share lines, a megabyte without, a very long single line, many short lines; never more than the input, linear time
    NW *w = nw_new(2, 1, 1, 1); Relay *R = &w->R; OwFr o; const uint32_t M = 0x3E000u;      // guest frames are capped at 256 KiB (XG_MAX_FRAME); the host Plan below is sent as large as the frame cap allows
    const uint32_t MH = 0x100000u - 64;
    PBuf big = {0}; while (big.len + 12 < M) pb_add(&big, "gift = 1234\n", 12);
    own_clear(w); { RBuf fr = {0}; p6_frame(&fr, K_PLAN_EDIT, 1, 0, 0, big.p, big.len); nw_feed_g(w, 2, &fr); rb_free(&fr); }
    CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && o.tlen == 0, "SHARE a quarter megabyte of gift lines: all removed, the edit still forwarded"); free(o.text); pb_free(&big);
    PBuf pl = {0}; while (pl.len + 10 < MH) pb_add(&pl, "p x = 1 2\n", 10);
    own_clear(w); { RBuf fr = {0}; p6_frame(&fr, K_PLAN, 1, 0, 0, pl.p, pl.len); nw_feed_host(w, &fr); rb_free(&fr); }
    CHECK(own_last(w, 2, K_PLAN, &o) && o.tlen == pl.len, "SHARE a megabyte of board lines goes through with its length (%u / %zu)", o.tlen, pl.len); free(o.text); pb_free(&pl);
    PBuf ln = {0}; pb_add(&ln, "gift", 4); for (uint32_t i = 0; i < M - 100; i++) pb_add(&ln, " ", 1); pb_add(&ln, "= 5\nmarker = 1\n", 15);
    own_clear(w); { RBuf fr = {0}; p6_frame(&fr, K_PLAN_EDIT, 2, 0, 0, ln.p, ln.len); nw_feed_g(w, 2, &fr); rb_free(&fr); }
    int okl = own_last(w, 0, K_PLAN_EDIT, &o); CHECK(okl && own_eq(o.text, "marker = 1\n"), "SHARE a gift line of a quarter megabyte of white space is removed (found %d, tlen %u)", okl, o.tlen); free(o.text); pb_free(&ln);
    PBuf nl = {0}; while (nl.len < 4096) pb_add(&nl, "\n\n\n\n\n\n\n\n", 8); own_clear(w); { RBuf fr = {0}; p6_frame(&fr, K_PLAN_EDIT, 3, 0, 0, nl.p, nl.len); nw_feed_g(w, 2, &fr); rb_free(&fr); }
    CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && o.tlen == nl.len, "SHARE empty lines are kept (%u)", o.tlen); free(o.text); pb_free(&nl);
    CHECK(R->x_money[2] == 0 && !R->x_has_money[2], "SHARE no money was invented"); nw_free(w);
}

static void t_share_fuzz(void) {
    // random texts out of fragments: for every direction the result holds no share line (except an allowed gtook), equals the input when it had none, never grows, and the other lines stay in order
    static const char *const frag[] = { "money = 1180002544\n", "money=5\n", " gift = 5\n", "gift = 1176616960\n", "gtook = 1176616960\n", "gtook = 3\n", "gmoney = 7\n", "\xC2\xA0gift = 1\n", "g " OWT_GA "\n", "p " OWT_MH "\n", "+ p " OWT_GB "\n", "- p " OWT_GA "\n",
        "item = 3 1\n", "marker = 2\n", "gift\n", "x = gift = 3\n", "GIFT = 3\n", "\r\n", "\n", "gift = \n", "gtook = 0x5\n", "p gift = 1\n", "gi", "ft = 1\n" };
    const int NF = (int)(sizeof frag / sizeof frag[0]); NR_rs = 424242;
    for (int it = 0; it < 4000; it++) {
        PBuf t = {0}; int nf = (int)nr(12); for (int k = 0; k < nf; k++) { const char *f = frag[nr((uint32_t)NF)]; pb_add(&t, f, strlen(f)); }
        for (int dir = SH_TO_HOST; dir <= SH_START; dir++) {
            PBuf o = {0}; ShStat st, s2; int64_t lim = nr(2) ? 1176616960LL : 0; int r = plan_share_apply(t.p, (uint32_t)t.len, dir, lim, &o, &st);
            const uint8_t *res = r ? o.p : t.p; uint32_t rl = r ? (uint32_t)o.len : (uint32_t)t.len;
            PBuf chk = {0}; plan_share_off(res, rl, dir, lim, &chk, &s2);      // a second pass over the result changes nothing more (idempotent), except the no-cash money line which is rewritten to itself
            int bad = 0; uint32_t i = 0; while (i < rl) { uint32_t j = i; while (j < rl && res[j] != '\n') j++; const uint8_t *s = res + i, *e = res + j; if (e > s && e[-1] == '\r') e--; const uint8_t *eq; int k = sh_key(s, e, &eq); int64_t v;
                if (k == 2 && dir != SH_START) bad = 1; if (k == 4) bad = 1; if (k == 1 && dir == SH_TO_HOST) bad = 1;
                if (k == 3 && dir != SH_START && !(dir == SH_TO_HOST && sh_val(eq, e, &v) && v >= 0 && v <= lim)) bad = 1;
                if (k == 1 && dir == SH_TO_GUEST && !(e - s == 18 && !memcmp(s, "money = 4286578688", 18))) bad = 1;
                i = j < rl ? j + 1 : j; }
            CHECK(!bad && rl <= t.len + 12 * (uint32_t)st.n_rep && (r != 0 || (st.n_drop == 0 && st.n_rep == 0)) && s2.n_drop + s2.n_rep == (dir == SH_TO_GUEST ? s2.n_money : 0) && (dir != SH_TO_GUEST || chk.len == rl), "SHARE fuzz %d dir %d: result %u bytes of %zu, share line left over: %d", it, dir, rl, t.len, bad);
            pb_free(&o); pb_free(&chk);
        }
        pb_free(&t);
    }
}


#include "../mod/sharesw.h"
static uint64_t sht_fnv(const uint8_t *p, size_t n) { uint64_t h = 14695981039346656037ULL; for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; } return h; }
static void t_share_sw(void) {
    // the host DLL's one game-memory write (sharesw.h) on a synthetic image: window at rva 0x100 (0x29 bytes, `mov byte [rip+rel32], 1` at +0x1B), cell at rva 0x800
    static uint8_t img[0x1000], ref[0x1000]; char why[300]; ShSw sw; ShCell c;
    memset(img, 0x90, sizeof img); for (int i = 0; i < 0x29; i++) img[0x100 + i] = (uint8_t)(0x40 + i);
    img[0x100 + 0x1B] = 0xC6; img[0x100 + 0x1B + 1] = 0x05; { int32_t rel = 0x800 - (0x100 + 0x1B + 7); memcpy(img + 0x100 + 0x1B + 2, &rel, 4); } img[0x100 + 0x1B + 6] = 0x01;
    c.base = img; c.win = 0x100; c.win_len = 0x29; c.cell = 0x800; c.store_off = 0x1B; c.fnv = sht_fnv; c.win_fnv = sht_fnv(img + 0x100, 0x29);
    memset(&sw, 0, sizeof sw); img[0x800] = 1; memcpy(ref, img, sizeof img);
    CHECK(shsw_step(&sw, &c, 0, why, sizeof why) == 0 && img[0x800] == 1 && sw.state == 0, "SHARE sw: the switch off: nothing read or written, the byte stays (%d)", img[0x800]);
    CHECK(shsw_step(&sw, &c, 1, why, sizeof why) == 1 && img[0x800] == 0 && sw.state == 1 && sw.clears == 1, "SHARE sw: switch on, window verified, the set byte is cleared");
    ref[0x800] = 0; CHECK(!memcmp(img, ref, sizeof img), "SHARE sw: that one byte is the only change of the whole image");
    CHECK(shsw_step(&sw, &c, 1, why, sizeof why) == 0 && sw.clears == 1, "SHARE sw: nothing to clear: nothing written");
    img[0x800] = 1; CHECK(shsw_step(&sw, &c, 1, why, sizeof why) == 1 && img[0x800] == 0 && sw.clears == 2, "SHARE sw: set again by the game: cleared again");
    img[0x800] = 1; CHECK(shsw_step(&sw, &c, 0, why, sizeof why) == 0 && img[0x800] == 1, "SHARE sw: switch off again (the last extra guest left): the byte is left as the game has it");
    // refusals: nothing is ever written, the refusal is final
    static const struct { const char *what; int where; uint8_t v; int cell_v; } M[] = { { "window byte", 0x100 + 5, 0x00, 1 }, { "window last byte", 0x100 + 0x28, 0xFF, 1 }, { "store opcode", 0x100 + 0x1B, 0xC7, 1 }, { "store immediate", 0x100 + 0x1B + 6, 0x00, 1 }, { "store displacement", 0x100 + 0x1B + 2, 0x55, 1 } };
    for (unsigned k = 0; k < sizeof M / sizeof M[0]; k++) {
        memcpy(img, ref, sizeof img); img[0x800] = (uint8_t)M[k].cell_v; img[M[k].where] = M[k].v; memset(&sw, 0, sizeof sw); uint8_t before[0x1000]; memcpy(before, img, sizeof img);
        CHECK(shsw_step(&sw, &c, 1, why, sizeof why) == -1 && sw.state == 2 && why[0] && !memcmp(img, before, sizeof img), "SHARE sw: a changed %s: refused, nothing written (%s)", M[k].what, why);
        img[M[k].where] = ref[M[k].where]; CHECK(shsw_step(&sw, &c, 1, why, sizeof why) == -2 && img[0x800] == (uint8_t)M[k].cell_v, "SHARE sw: the refusal is final for the session (%s)", M[k].what); }
    { memcpy(img, ref, sizeof img); memset(&sw, 0, sizeof sw); ShCell c2 = c; c2.cell = 0x808; img[0x808] = 1; CHECK(shsw_step(&sw, &c2, 1, why, sizeof why) == -1 && img[0x808] == 1, "SHARE sw: a store that points at another cell: refused"); }
    { memcpy(img, ref, sizeof img); memset(&sw, 0, sizeof sw); img[0x800] = 2; CHECK(shsw_step(&sw, &c, 1, why, sizeof why) == -1 && img[0x800] == 2, "SHARE sw: a cell that does not hold a flag (2): refused, not written"); }
    { memcpy(img, ref, sizeof img); memset(&sw, 0, sizeof sw); ShCell c3 = c; c3.store_off = 0x28; CHECK(shsw_step(&sw, &c3, 1, why, sizeof why) == -1, "SHARE sw: a store offset beyond the window: refused"); }
}

#include "../mod/gameaddr.h"
static void t_share_sw_image(void) {
    // the SAME check on the real image of the game, when the reference exe is at hand (ZAR_REFERENCE_EXE or ZAR_GAME_COPY; the exe is not part of the repository): the sections are mapped at their virtual addresses
    const char *p = getenv("ZAR_REFERENCE_EXE"); char path[600];
    if (!p || !*p) { const char *g = getenv("ZAR_GAME_COPY"); if (!g || !*g) { printf("T-SHARE sw on the game image: SKIPPED (no ZAR_REFERENCE_EXE / ZAR_GAME_COPY)\n"); return; } snprintf(path, sizeof path, "%s\\zombies-arent-real.exe", g); p = path; }
    FILE *fp = fopen(p, "rb"); if (!fp) { printf("T-SHARE sw on the game image: SKIPPED (cannot open %s)\n", p); return; }
    fseek(fp, 0, SEEK_END); long sz = ftell(fp); fseek(fp, 0, SEEK_SET); uint8_t *raw = (uint8_t *)malloc((size_t)sz); if (!raw || fread(raw, 1, (size_t)sz, fp) != (size_t)sz) { fclose(fp); free(raw); CHECK(0, "SHARE sw image: cannot read the exe"); return; } fclose(fp);
    uint32_t pe = rd32(raw + 0x3C); uint16_t ns = (uint16_t)(raw[pe + 6] | raw[pe + 7] << 8), osz = (uint16_t)(raw[pe + 20] | raw[pe + 21] << 8); uint32_t soi = rd32(raw + pe + 24 + 56), soh = rd32(raw + pe + 24 + 60);
    uint8_t *img = (uint8_t *)calloc(1, soi); if (!img) { free(raw); return; } memcpy(img, raw, soh);
    for (int i = 0; i < ns; i++) { const uint8_t *sh = raw + pe + 24 + osz + 40 * i; uint32_t vs = rd32(sh + 8), va = rd32(sh + 12), rs = rd32(sh + 16), ro = rd32(sh + 20); uint32_t n = rs < vs ? rs : vs; if (va + n <= soi && ro + n <= (uint32_t)sz) memcpy(img + va, raw + ro, n); }
    char why[300]; ShSw sw; memset(&sw, 0, sizeof sw);
    ShCell c = { img, GA_WIN_SHARE_GUEST_REC, GA_WIN_SHARE_GUEST_REC_LEN, GA_G_SHARE_GUEST_VALID, 0x1B, GA_WIN_SHARE_GUEST_REC_FNV, sht_fnv };
    uint8_t before = img[GA_G_SHARE_GUEST_VALID]; why[0] = 0;
    CHECK(shsw_verify(&c, why, sizeof why) == 1, "SHARE sw image: the window, its store and the cell verify on the real game image: %s", why);
    img[GA_G_SHARE_GUEST_VALID] = 1; CHECK(shsw_step(&sw, &c, 1, why, sizeof why) == 1 && img[GA_G_SHARE_GUEST_VALID] == 0, "SHARE sw image: the byte is cleared on the real image (it holds %d in the file)", before);
    img[GA_WIN_SHARE_GUEST_REC + 3] ^= 1; { ShSw s2; memset(&s2, 0, sizeof s2); CHECK(shsw_step(&s2, &c, 1, why, sizeof why) == -1, "SHARE sw image: one changed byte in the window refuses"); }
    free(img); free(raw);
}
static void t_share_all(void) {
    t_share_pure(); t_share_replay(); t_share_start(); t_share_compose(); t_share_transitions(); t_share_unengaged(); t_share_hostile(); t_share_big(); t_share_fuzz(); t_share_sw(); t_share_sw_image();
    printf("T-SHARE money sharing switched off with an extra guest joined: line grammar, replay of the duplicated gift, Start text, ownership composition, join / leave / Start / session transitions, planning paths not engaged, hostile spellings, megabyte input, fuzz\n");
}
