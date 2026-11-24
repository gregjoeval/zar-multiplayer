// tests_own.inc (mod 21.2): who owns which guest-seat placement - own3.h and its use in relay.h (per-guest view of the host Plan, filtering of a guest's removals).
// Line shapes are those of the captured game v0.44.0 traffic ("g garrison = X Y 1" in a Plan, "+ p garrison = X Y 1" / "- p garrison = X Y 1" in a Plan_Edit), with placeholder numbers.
#define OWT_GA "garrison = 100.000 200.000 1"
#define OWT_GB "garrison = 110.000 210.000 1"
#define OWT_ZB "zone = 3 1.000 2.000 3.000 4.000 5.000 6.000 1 1 1"
#define OWT_MH "mortar = 50.000 60.000 3"
#define OWT_PK "pick = 70.000 80.000 Radio_Tower"

typedef struct { uint8_t kind; uint32_t a, b; uint8_t flag; char *text; uint32_t tlen, flen; } OwFr;
static int own_last(NW *w, int sink, uint8_t kind, OwFr *o) {      // the last frame of `kind` that went to `sink`
    FrameAsm a; memset(&a, 0, sizeof a); memset(o, 0, sizeof *o); fa_feed(&a, w->out[sink].p, w->out[sink].len);
    const uint8_t *f; uint32_t n; int found = 0;
    while (fa_next(&a, &f, &n) == 1) if (n >= 1 && f[0] == kind) { PlanFr p; if (plan_parse(f, n, &p)) { free(o->text); o->text = (char *)malloc(p.tlen + 1); memcpy(o->text, p.text, p.tlen); o->text[p.tlen] = 0; o->a = p.a; o->b = p.b; o->flag = p.flag; o->tlen = p.tlen; o->flen = n; o->kind = kind; found = 1; } }
    rb_free(&a.b); return found;
}
static void own_clear(NW *w) { for (int g = 0; g <= NG_MAX; g++) w->out[g].len = 0; }
static void own_plan(NW *w, uint32_t rev, uint32_t ack, int flag, const char *txt) {     // the host game's Plan (what it writes: money + item lines are left out, the board lines are what matter)
    own_clear(w); RBuf fr = {0}; p6_frame(&fr, K_PLAN, rev, ack, (uint8_t)flag, (const uint8_t *)txt, strlen(txt)); nw_feed_host(w, &fr); rb_free(&fr);
}
static uint32_t own_edit(NW *w, int g, uint32_t ctr, const char *txt) {     // a guest's Plan_Edit; returns the merged id the host game gets (0 = nothing reached the host)
    own_clear(w); RBuf fr = {0}; p6_frame(&fr, K_PLAN_EDIT, ctr, 0, 0, (const uint8_t *)txt, strlen(txt)); nw_feed_g(w, g, &fr); rb_free(&fr);
    OwFr o; uint32_t m = own_last(w, 0, K_PLAN_EDIT, &o) ? o.a : 0; free(o.text); return m;
}
static char *own_txt(NW *w, int sink, uint8_t kind) { OwFr o; if (!own_last(w, sink, kind, &o)) return NULL; return o.text; }
static int own_eq(const char *a, const char *b) { return a && b && !strcmp(a, b); }
static int own_hdr_ok(NW *w, int sink, uint32_t len_expected) { OwFr o; int ok = own_last(w, sink, K_PLAN, &o) && o.flen == len_expected; free(o.text); return ok; }

static void t_own_basic(void) {
    // ---- 3 players: guest 1 and guest 2 place, the host has a mortar; every guest gets ITS OWN lines as `g ` and all others as `p `
    NW *w = nw_new(3, 1, 1, 1); Relay *R = &w->R; char *t;
    uint32_t m1 = own_edit(w, 1, 1, "money = 7\n+ p " OWT_GA "\n"); CHECK(m1 != 0, "OWN the edit of guest 1 reaches the host game");
    { OwFr o; own_last(w, 0, K_PLAN_EDIT, &o); CHECK(own_eq(o.text, "money = 7\n+ p " OWT_GA "\n"), "OWN guest 1's edit is forwarded byte for byte: [%s]", o.text); free(o.text); }
    own_plan(w, 2, m1, 0, "money = 9\np " OWT_MH "\ng " OWT_GA "\n");
    t = own_txt(w, 1, K_PLAN); CHECK(own_eq(t, "money = 9\np " OWT_MH "\ng " OWT_GA "\n"), "OWN guest 1 sees its garrison as g: [%s]", t); free(t);
    t = own_txt(w, 2, K_PLAN); CHECK(own_eq(t, "money = 9\np " OWT_MH "\np " OWT_GA "\n"), "OWN guest 2 sees guest 1's garrison as p (the bug: it was g): [%s]", t); free(t);
    t = own_txt(w, 3, K_PLAN); CHECK(own_eq(t, "money = 9\np " OWT_MH "\np " OWT_GA "\n"), "OWN guest 3 sees guest 1's garrison as p"); free(t);
    uint32_t m2 = own_edit(w, 2, 1, "money = 8\n+ p " OWT_ZB "\n+ p " OWT_GB "\n"); CHECK(m2 > m1, "OWN guest 2's edit gets the next merged id");
    own_plan(w, 3, m2, 0, "money = 9\np " OWT_MH "\ng " OWT_GA "\ng " OWT_ZB "\ng " OWT_GB "\n");
    t = own_txt(w, 1, K_PLAN); CHECK(own_eq(t, "money = 9\np " OWT_MH "\ng " OWT_GA "\np " OWT_ZB "\np " OWT_GB "\n"), "OWN guest 1 view after guest 2 placed: [%s]", t); free(t);
    t = own_txt(w, 2, K_PLAN); CHECK(own_eq(t, "money = 9\np " OWT_MH "\np " OWT_GA "\ng " OWT_ZB "\ng " OWT_GB "\n"), "OWN guest 2 view: [%s]", t); free(t);
    t = own_txt(w, 3, K_PLAN); CHECK(own_eq(t, "money = 9\np " OWT_MH "\np " OWT_GA "\np " OWT_ZB "\np " OWT_GB "\n"), "OWN guest 3 (placed nothing) sees only partner lines: [%s]", t); free(t);
    // lengths and acks: same frame length for everyone, acks are the per-guest translation (guest 1's counter 1, guest 2's counter 1, guest 3: none)
    { uint32_t L = 0; OwFr o1, o2, o3; own_last(w, 1, K_PLAN, &o1); own_last(w, 2, K_PLAN, &o2); own_last(w, 3, K_PLAN, &o3); L = o1.flen;
      CHECK(o2.flen == L && o3.flen == L && o1.a == 3 && o2.a == 3 && o3.a == 3, "OWN every recipient gets the same length (%u/%u/%u) and revision", o1.flen, o2.flen, o3.flen);
      CHECK(o1.b == 1 && o2.b == 1 && o3.b == 0, "OWN acks are per guest: g1=%u g2=%u g3=%u", o1.b, o2.b, o3.b); free(o1.text); free(o2.text); free(o3.text); }
    // the same Plan with the pending adds resolved: a second identical Plan changes nothing (idempotent), the host's own `p` line is never touched
    own_plan(w, 4, m2, 0, "money = 9\np " OWT_MH "\ng " OWT_GA "\ng " OWT_ZB "\ng " OWT_GB "\n");
    t = own_txt(w, 2, K_PLAN); CHECK(own_eq(t, "money = 9\np " OWT_MH "\np " OWT_GA "\ng " OWT_ZB "\ng " OWT_GB "\n"), "OWN a repeated Plan gives the same view"); free(t);
    CHECK(R->own.np == 0, "OWN the acknowledged adds are resolved (pending %u)", R->own.np);
    // a line the table has never seen (Continue of a saved game, a new level): guest 1's, as the unmodified game would mean
    own_plan(w, 5, m2, 0, "money = 9\ng " OWT_PK "\n");
    t = own_txt(w, 1, K_PLAN); CHECK(own_eq(t, "money = 9\ng " OWT_PK "\n"), "OWN an unknown g line stays g for guest 1"); free(t);
    t = own_txt(w, 2, K_PLAN); CHECK(own_eq(t, "money = 9\np " OWT_PK "\n"), "OWN ... and is p for guest 2"); free(t);
    CHECK(R->own.n_unknown >= 1, "OWN unknown lines are counted");
    // lines removed from the Plan leave the table
    own_plan(w, 6, m2, 0, "money = 9\np " OWT_MH "\n"); CHECK(R->own.t[R->own.cur].n == 0, "OWN the table follows the Plan (%u entries)", R->own.t[R->own.cur].n);
    nw_free(w);
}

static void t_own_bug_replay(void) {
    // the bug as observed (3 players): guest 1 places a garrison, guest 2 (placed nothing) presses REFUND ALL and its edit removes guest 1's garrison and carries a gift line
    NW *w = nw_new(3, 1, 1, 1); Relay *R = &w->R; char *t;
    uint32_t m1 = own_edit(w, 1, 2, "money = 1153180467\n+ p " OWT_GA "\n");
    own_plan(w, 2, m1, 0, "money = 1153593344\ng " OWT_GA "\n");
    t = own_txt(w, 2, K_PLAN); CHECK(own_eq(t, "money = 1153593344\np " OWT_GA "\n"), "OWN replay: guest 2's board has guest 1's garrison as p"); free(t);
    // a client that still removes it (the unmodified game no longer does, a modified one may): the line never reaches the host game; gift is kept (sharing is not part of this fix)
    uint32_t m2 = own_edit(w, 2, 2, "money = 1153801421\n- p " OWT_GA "\ngift = 1103626240\n");
    { OwFr o; CHECK(m2 != 0 && own_last(w, 0, K_PLAN_EDIT, &o) && own_eq(o.text, "gift = 1103626240\n"), "OWN replay: guest 2's removal is not forwarded, gift is: [%s]", o.text); free(o.text); }
    CHECK(R->own.n_drop[2][0] == 1 && R->own.n_drop[2][1] == 0, "OWN replay: counted as a removal of another guest's line (%llu/%llu)", (unsigned long long)R->own.n_drop[2][0], (unsigned long long)R->own.n_drop[2][1]);
    // the host Plan after it still has the garrison: guest 1 owns it, guest 2 sees it as p again
    own_plan(w, 3, m2, 0, "money = 1153798144\ng " OWT_GA "\n");
    t = own_txt(w, 1, K_PLAN); CHECK(own_eq(t, "money = 1153798144\ng " OWT_GA "\n"), "OWN replay: guest 1 still owns it"); free(t);
    t = own_txt(w, 2, K_PLAN); CHECK(own_eq(t, "money = 1153798144\np " OWT_GA "\n"), "OWN replay: guest 2 sees it as p after the dropped edit"); free(t);
    { OwFr o; own_last(w, 2, K_PLAN, &o); CHECK(o.b == 2, "OWN replay: guest 2's edit counter 2 is still acknowledged (ack %u)", o.b); free(o.text); }
    // guest 1 removes its own garrison: forwarded unchanged
    uint32_t m3 = own_edit(w, 1, 3, "money = 1153593344\n- p " OWT_GA "\n");
    { OwFr o; CHECK(m3 != 0 && own_last(w, 0, K_PLAN_EDIT, &o) && own_eq(o.text, "money = 1153593344\n- p " OWT_GA "\n"), "OWN replay: guest 1's own removal passes"); free(o.text); }
    own_plan(w, 4, m3, 0, "money = 1153798144\n");
    t = own_txt(w, 2, K_PLAN); CHECK(own_eq(t, "money = 1153798144\n"), "OWN replay: the garrison is gone for everybody"); free(t);
    nw_free(w);
}

static void t_own_edit_rules(void) {
    NW *w = nw_new(3, 1, 1, 1); Relay *R = &w->R; OwFr o;
    uint32_t m = own_edit(w, 1, 1, "+ p " OWT_GA "\n"); own_edit(w, 2, 1, "+ p " OWT_ZB "\n");
    own_plan(w, 2, m + 1, 0, "p " OWT_MH "\ng " OWT_GA "\ng " OWT_ZB "\n");
    // guest 2 removes: its own zone (kept), guest 1's garrison (dropped), the host's mortar (dropped), a line nobody has (dropped); a mixed edit keeps the rest in order, byte for byte
    own_edit(w, 2, 2, "money = 3\n- p " OWT_GA "\n- p " OWT_ZB "\n- p " OWT_MH "\n- p nothing = 1 2 3\n+ p " OWT_GB "\nitem = 1 0\ngift = 5\n");
    own_last(w, 0, K_PLAN_EDIT, &o); CHECK(own_eq(o.text, "- p " OWT_ZB "\n+ p " OWT_GB "\ngift = 5\n"), "OWN mixed edit: [%s]", o.text); free(o.text);
    CHECK(R->own.n_drop[2][0] == 1 && R->own.n_drop[2][1] == 2, "OWN mixed edit: other-owner %llu, host/unknown %llu", (unsigned long long)R->own.n_drop[2][0], (unsigned long long)R->own.n_drop[2][1]);
    // guest 1 may not touch the host's line or guest 2's line either (the host game would have taken both)
    own_edit(w, 1, 2, "- p " OWT_MH "\n- p " OWT_ZB "\n- p " OWT_GA "\n"); own_last(w, 0, K_PLAN_EDIT, &o); CHECK(own_eq(o.text, "- p " OWT_GA "\n"), "OWN guest 1: only its own removal passes: [%s]", o.text); free(o.text);
    // when nothing is left the edit is still forwarded (counter / ack) with an empty text
    own_edit(w, 2, 3, "- p " OWT_MH "\n"); CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && o.tlen == 0, "OWN an edit with nothing left is still forwarded (empty text)"); free(o.text);
    // malformed diff lines and raw board lines never reach the host game
    { static const char *const bad[] = { " - p x = 1\n", "-p x = 1\n", "- p \n", "+ x = 1\n", "- \n", "+\n", "\t+ p x = 1\n", "p x = 1\n", "g x = 1\n", " g x = 1\n", "+ q x = 1\n", "- px = 1\n" };
      for (unsigned k = 0; k < sizeof bad / sizeof bad[0]; k++) for (int who = 1; who <= 3; who++) {
        char tx[200]; snprintf(tx, sizeof tx, "money = 1\n%sgift = 2\n", bad[k]); own_edit(w, who, 10 + k, tx);
        int ok = own_last(w, 0, K_PLAN_EDIT, &o) && own_eq(o.text, who == 1 ? "money = 1\ngift = 2\n" : "gift = 2\n");
        CHECK(ok, "OWN malformed line %u from guest %d: dropped, the rest kept: [%s]", k, who, o.text ? o.text : "(none)"); free(o.text); } }
    CHECK(R->own.n_drop[1][2] + R->own.n_drop[2][2] + R->own.n_drop[3][2] >= 36, "OWN malformed lines are counted");
    // CR line ends: "- p x\r\n" matches the line "g x" of the Plan
    own_plan(w, 3, 99, 0, "g " OWT_GB "\n"); own_edit(w, 3, 1, "+ p " OWT_GA "\r\n"); { uint32_t mm = own_edit(w, 3, 2, "- p " OWT_GA "\r\n"); CHECK(mm && own_last(w, 0, K_PLAN_EDIT, &o) && own_eq(o.text, "- p " OWT_GA "\r\n"), "OWN CRLF: guest 3 removes its own pending add (not yet in a Plan): [%s]", o.text); free(o.text); }
    // another guest cannot remove a line that is only pending
    { uint32_t a = own_edit(w, 2, 20, "+ p " OWT_PK "\n"); (void)a; own_edit(w, 3, 3, "- p " OWT_PK "\n"); CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && o.tlen == 0, "OWN a pending add of guest 2 cannot be removed by guest 3"); free(o.text);
      own_edit(w, 2, 21, "- p " OWT_PK "\n"); CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && own_eq(o.text, "- p " OWT_PK "\n"), "OWN ... but by guest 2 itself"); free(o.text); }
    // `+ g` is an add like `+ p`
    own_edit(w, 3, 4, "+ g " OWT_ZB "x\n"); own_edit(w, 2, 22, "- p " OWT_ZB "x\n"); CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && o.tlen == 0, "OWN '+ g' counts as an add of guest 3"); free(o.text);
    nw_free(w);
}

static void t_own_refused(void) {
    NW *w = nw_new(3, 1, 1, 1); Relay *R = &w->R; char *t;
    uint32_t m = own_edit(w, 2, 1, "+ p " OWT_GA "\n");
    CHECK(R->own.np == 1, "OWN the add is pending");
    own_plan(w, 2, m - 1, 0, "p " OWT_MH "\n"); CHECK(R->own.np == 1, "OWN a Plan older than the edit does not resolve it");
    own_plan(w, 3, m, 1, "p " OWT_MH "\n"); CHECK(R->own.np == 0, "OWN the host's ack resolves it; the refused edit never produced the line, so it is forgotten");
    own_plan(w, 4, m, 0, "p " OWT_MH "\ng " OWT_GA "\n");
    t = own_txt(w, 2, K_PLAN); CHECK(own_eq(t, "p " OWT_MH "\np " OWT_GA "\n"), "OWN the line that appears later without evidence is guest 1's: guest 2 sees p"); free(t);
    t = own_txt(w, 1, K_PLAN); CHECK(own_eq(t, "p " OWT_MH "\ng " OWT_GA "\n"), "OWN ... guest 1 sees g"); free(t);
    // host ack going backwards (new planning state): pending adds are forgotten
    own_edit(w, 3, 1, "+ p " OWT_ZB "\n"); CHECK(R->own.np == 1, "OWN pending again");
    own_plan(w, 5, 0, 0, "p " OWT_MH "\n"); CHECK(R->own.np == 0 || R->own.np == 1, "OWN (host ack 0 is not behind the previous ack 4+): pending stays or resolves, never grows");
    nw_free(w);
}

static void t_own_leave_join(void) {
    // four guests; guest 3 places a line and leaves: it belongs to nobody, guests 2 and 4 see it as p, nobody but the host can remove it
    NW *w = nw_new(4, 1, 1, 1); Relay *R = &w->R; char *t; OwFr o;
    uint32_t m = own_edit(w, 3, 1, "+ p " OWT_GA "\n"); own_edit(w, 2, 1, "+ p " OWT_ZB "\n");
    own_plan(w, 2, m + 1, 0, "g " OWT_GA "\ng " OWT_ZB "\n");
    t = own_txt(w, 3, K_PLAN); CHECK(own_eq(t, "g " OWT_GA "\np " OWT_ZB "\n"), "OWN guest 3 sees its own line"); free(t);
    relay_gx_reset(R, 3);
    own_plan(w, 3, m + 1, 0, "g " OWT_GA "\ng " OWT_ZB "\n");
    t = own_txt(w, 1, K_PLAN); CHECK(own_eq(t, "p " OWT_GA "\np " OWT_ZB "\n"), "OWN after guest 3 left: guest 1 sees its line as p: [%s]", t); free(t);
    t = own_txt(w, 2, K_PLAN); CHECK(own_eq(t, "p " OWT_GA "\ng " OWT_ZB "\n"), "OWN ... guest 2 keeps its own"); free(t);
    t = own_txt(w, 4, K_PLAN); CHECK(own_eq(t, "p " OWT_GA "\np " OWT_ZB "\n"), "OWN ... guest 4 sees p"); free(t);
    CHECK(own_last(w, 3, K_PLAN, &o) == 0, "OWN nothing is sent to the guest that left"); free(o.text);
    own_edit(w, 2, 2, "- p " OWT_GA "\n"); CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && o.tlen == 0, "OWN nobody can remove the leaver's line"); free(o.text);
    own_edit(w, 1, 2, "- p " OWT_GA "\n"); CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && o.tlen == 0, "OWN ... not guest 1 either"); free(o.text);
    // a guest joining mid-planning gets the cached Plan in its own view (join handshake); Plan_Want too
    { RBuf b = {0}; nw_hello(&b, "Late"); own_clear(w); nw_feed_g(w, 3, &b); rb_free(&b); t = own_txt(w, 3, K_PLAN);
      CHECK(own_eq(t, "p " OWT_GA "\np " OWT_ZB "\n"), "OWN a guest joining later sees every line as the partner's: [%s]", t); free(t);
      RBuf fr = {0}; p6_frame(&fr, K_PLAN_WANT, 5, 0, 0, NULL, 0); own_clear(w); nw_feed_g(w, 2, &fr); rb_free(&fr); t = own_txt(w, 2, K_PLAN);
      CHECK(own_eq(t, "p " OWT_GA "\ng " OWT_ZB "\n"), "OWN Plan_Want is answered in the asker's view: [%s]", t); free(t); }
    // every extra guest gone: a plain two-player session again, the table is dropped and the Plan goes out as the host game wrote it
    relay_gx_reset(R, 2); relay_gx_reset(R, 3); relay_gx_reset(R, 4);
    CHECK(R->own.t[0].n == 0 && R->own.t[1].n == 0 && R->own.np == 0, "OWN the last extra guest left: table reset");
    own_plan(w, 6, m + 1, 0, "g " OWT_GA "\ng " OWT_ZB "\n"); t = own_txt(w, 1, K_PLAN); CHECK(own_eq(t, "g " OWT_GA "\ng " OWT_ZB "\n"), "OWN two-player again: guest 1 owns everything marked g"); free(t);
    nw_free(w);
}

static void t_own_start(void) {
    // the Start text goes to every machine unchanged; it settles pending adds so a placement made just before Start keeps its owner for RETRY
    NW *w = nw_new(3, 1, 1, 1); Relay *R = &w->R; char *t;
    own_edit(w, 2, 1, "+ p " OWT_GA "\n");
    { const char *st = "money = 9\ng " OWT_GA "\np " OWT_MH "\n"; PBuf f = {0}; uint8_t h[13]; memset(h, 0, 13); h[0] = K_START; h[1] = 3; wr32(h + 9, (uint32_t)strlen(st)); pb_add(&f, h, 13); pb_add(&f, st, strlen(st));
      RBuf b = {0}; put_frame(&b, f.p, (uint32_t)f.len); own_clear(w); nw_feed_host(w, &b); rb_free(&b);
      int same[NG_MAX + 1] = {0}; for (int g = 1; g <= 3; g++) { FrameAsm a; memset(&a, 0, sizeof a); fa_feed(&a, w->out[g].p, w->out[g].len); const uint8_t *fr; uint32_t n; while (fa_next(&a, &fr, &n) == 1) if (n >= 1 && fr[0] == K_START && n == f.len && !memcmp(fr, f.p, n)) same[g] = 1; rb_free(&a.b); }
      CHECK(same[1] && same[2] && same[3], "OWN the Start frame reaches every guest byte for byte (marks unchanged)"); pb_free(&f); }
    CHECK(R->own.np == 0, "OWN Start settles the pending adds");
    own_plan(w, 1, 0, 0, "g " OWT_GA "\np " OWT_MH "\n");        // the first Plan after RETRY
    t = own_txt(w, 2, K_PLAN); CHECK(own_eq(t, "g " OWT_GA "\np " OWT_MH "\n"), "OWN after RETRY guest 2 owns its garrison again: [%s]", t); free(t);
    t = own_txt(w, 1, K_PLAN); CHECK(own_eq(t, "p " OWT_GA "\np " OWT_MH "\n"), "OWN ... guest 1 sees it as p"); free(t);
    nw_free(w);
}

static void t_own_sizes(void) {
    for (int N = 2; N <= NG_MAX; N += (N == 3 ? 4 : 1)) {       // 2, 3 and 7 guests
        NW *w = nw_new(N, 1, 1, 1); static char exp[NG_MAX + 1][2048]; char plan[2048]; uint32_t last = 0;
        for (int g = 1; g <= N; g++) { char l[120]; snprintf(l, sizeof l, "+ p garrison = %d.000 %d.000 1\n", 10 * g, 20 * g); last = own_edit(w, g, 1, l); }
        strcpy(plan, "money = 5\n"); for (int r = 1; r <= N; r++) strcpy(exp[r], "money = 5\n");
        for (int g = 1; g <= N; g++) { char l[120]; snprintf(l, sizeof l, "g garrison = %d.000 %d.000 1\n", 10 * g, 20 * g); strcat(plan, l);
            for (int r = 1; r <= N; r++) { size_t k = strlen(exp[r]); strcat(exp[r], l); if (r != g) exp[r][k] = 'p'; } }
        own_plan(w, 2, last, 0, plan);
        uint32_t L = 0;
        for (int g = 1; g <= N; g++) { OwFr o; int ok = own_last(w, g, K_PLAN, &o); if (g == 1) L = o.flen; CHECK(ok && own_eq(o.text, exp[g]) && o.flen == L && o.flen == 18 + strlen(P6_KEY) + strlen(plan), "OWN N=%d guest %d view [%s] expected [%s]", N, g, o.text, exp[g]); free(o.text); }
        nw_free(w);
    }
}
static void t_own_passthrough(void) {
    // two players (no extra guest joined): the Plan and the edit go through exactly as before, nothing is tracked, nothing is dropped
    NW *w = nw_new(1, 1, 1, 1); Relay *R = &w->R; OwFr o;
    static const char *const ed = "money = 1\n- p x = 1\n -p y\n+ q\np z = 4\ng w = 5\n+ p " OWT_GA "\n- p " OWT_MH "\n";
    own_edit(w, 1, 1, ed); CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && own_eq(o.text, ed), "OWN 2 players: guest 1's edit is untouched, even a removal of an unknown line and malformed lines: [%s]", o.text); free(o.text);
    static const char *const pl = "money = 9\np " OWT_MH "\ng " OWT_GA "\ng " OWT_ZB "\n";
    own_plan(w, 2, 1, 0, pl);
    { RBuf want = {0}; p6_frame(&want, K_PLAN, 2, 1, 0, (const uint8_t *)pl, strlen(pl)); FrameAsm a; memset(&a, 0, sizeof a); fa_feed(&a, w->out[1].p, w->out[1].len); const uint8_t *f; uint32_t n; int same = 0;
      if (fa_next(&a, &f, &n) == 1) same = n == want.len - 4 && !memcmp(f, want.p + 4, n); CHECK(same, "OWN 2 players: the Plan to guest 1 is byte for byte the host's text"); rb_free(&a.b); rb_free(&want); }
    CHECK(R->own.ar[0] == NULL && R->own.np == 0 && R->own.t[0].n == 0 && R->own.t[1].n == 0 && !R->own.broken, "OWN 2 players: no tracker state, nothing allocated");
    nw_free(w);
}

static void t_own_bounds(void) {
    NW *w = nw_new(3, 1, 1, 1); Relay *R = &w->R; OwFr o; char *t;
    // more removals than OW_DIFF_MAX: the surplus is dropped and counted, nothing else happens
    { PBuf e = {0}; for (int k = 0; k < (int)OW_DIFF_MAX + 904; k++) { char l[40]; int n = snprintf(l, sizeof l, "- p u%d\n", k); pb_add(&e, l, (size_t)n); } pb_add(&e, "gift = 1\n", 9);
      char *tx = (char *)malloc(e.len + 1); memcpy(tx, e.p, e.len); tx[e.len] = 0; own_edit(w, 2, 1, tx); free(tx);
      CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && own_eq(o.text, "gift = 1\n"), "OWN a flood of removals is dropped: [%.40s]", o.text); free(o.text); pb_free(&e);
      CHECK(R->own.n_drop[2][1] == OW_DIFF_MAX && R->own.n_drop[2][3] == 904, "OWN ... %llu unknown + %llu beyond the cap", (unsigned long long)R->own.n_drop[2][1], (unsigned long long)R->own.n_drop[2][3]); }
    // a removal longer than OW_LINE_MAX is malformed
    { PBuf e = {0}; pb_add(&e, "- p ", 4); for (unsigned k = 0; k < OW_LINE_MAX + 1; k++) pb_add(&e, "x", 1); pb_add(&e, "\n", 1); char *tx = (char *)malloc(e.len + 1); memcpy(tx, e.p, e.len); tx[e.len] = 0; uint64_t before = R->own.n_drop[2][2];
      own_edit(w, 2, 2, tx); CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && o.tlen == 0 && R->own.n_drop[2][2] == before + 1, "OWN an oversized removal is dropped"); free(o.text); free(tx); pb_free(&e); }
    // more pending adds than OW_PEND_MAX: the surplus is forwarded, just not remembered (its owner will then be guest 1's when it shows up)
    { PBuf e = {0}; for (int k = 0; k < (int)OW_PEND_MAX + 10; k++) { char l[40]; int n = snprintf(l, sizeof l, "+ p a%d\n", k); pb_add(&e, l, (size_t)n); }
      char *tx = (char *)malloc(e.len + 1); memcpy(tx, e.p, e.len); tx[e.len] = 0; own_edit(w, 3, 1, tx); CHECK(own_last(w, 0, K_PLAN_EDIT, &o) && o.tlen == e.len, "OWN every add is forwarded"); free(o.text); free(tx); pb_free(&e);
      CHECK(R->own.np == OW_PEND_MAX && R->own.n_pend_full == 10, "OWN pending table is bounded (%u, %llu not remembered)", R->own.np, (unsigned long long)R->own.n_pend_full); }
    own_plan(w, 2, 1000, 0, "money = 1\n");
    // a Plan with more guest lines than the table holds, and a line longer than OW_LINE_MAX: nothing breaks, the surplus counts as guest 1's, the frame length is unchanged
    { PBuf e = {0}; pb_add(&e, "money = 1\n", 10); for (int k = 0; k < (int)OW_ENT_MAX + 20; k++) { char l[40]; int n = snprintf(l, sizeof l, "g b%d = 1\n", k); pb_add(&e, l, (size_t)n); }
      pb_add(&e, "g ", 2); for (unsigned k = 0; k < OW_LINE_MAX + 5; k++) pb_add(&e, "y", 1); pb_add(&e, "\n", 1);
      char *tx = (char *)malloc(e.len + 1); memcpy(tx, e.p, e.len); tx[e.len] = 0; own_plan(w, 3, 1000, 0, tx);
      OwFr o1, o2; own_last(w, 1, K_PLAN, &o1); own_last(w, 2, K_PLAN, &o2);
      CHECK(o1.tlen == e.len && o2.tlen == e.len && !strncmp(o1.text, tx, e.len) && o2.text[o2.tlen - 1 - (OW_LINE_MAX + 5) - 2] == 'p' && R->own.n_over >= 21, "OWN oversized plan: lengths unchanged, guest 1 keeps g, guest 2 sees p (over=%llu)", (unsigned long long)R->own.n_over);
      free(o1.text); free(o2.text); free(tx); pb_free(&e); }
    t = NULL; (void)t;
    // the tracker could not allocate: guest 1 owns everything, extra guests' removals are dropped
    { NW *x = nw_new(3, 1, 1, 1); x->R.own.broken = 1; own_plan(x, 1, 0, 0, "g " OWT_GA "\n"); char *a = own_txt(x, 1, K_PLAN), *b = own_txt(x, 2, K_PLAN);
      CHECK(own_eq(a, "g " OWT_GA "\n") && own_eq(b, "p " OWT_GA "\n"), "OWN broken tracker: guest 1 g, guest 2 p"); free(a); free(b);
      own_edit(x, 2, 1, "- p " OWT_GA "\n+ p " OWT_ZB "\n"); CHECK(own_last(x, 0, K_PLAN_EDIT, &o) && own_eq(o.text, "+ p " OWT_ZB "\n"), "OWN broken tracker: removal dropped, add kept"); free(o.text); nw_free(x); }
    nw_free(w);
}

static void t_own_fuzz(void) {
    // random texts through the three entry points: no crash, rewrite keeps the length and only turns g into p, the filter output is a sub-sequence of the input lines
    static const char *const frag[] = { "g ", "p ", "+ p ", "- p ", "+ g ", "- g ", "- ", "+ ", "money = 5", "gift = 3", "item = 2 1", " ", "\t", "x = 1 2", "\r", "garrison = 1 2 1", "zone = 3 1 2 3 4 5 6" };
    NR_rs = 99; Own *o = (Own *)calloc(1, sizeof *o); uint8_t buf[2048];
    for (int it = 0; it < 4000; it++) {
        uint32_t n = 0; int k = (int)nr(30); for (int j = 0; j < k && n < 1900; j++) { const char *f = frag[nr(17)]; size_t fl = strlen(f); memcpy(buf + n, f, fl); n += (uint32_t)fl; if (nr(3) == 0) buf[n++] = '\n'; }
        ow_apply(o, buf, n, nr(4), nr(8) == 0);
        PBuf out = {0}; int ch = ow_rewrite(o, buf, n, 1 + (int)nr(NG_MAX), &out); int sane = out.len == n || n == 0;
        for (uint32_t i = 0; i < n && sane; i++) if (out.p[i] != buf[i] && !(buf[i] == 'g' && out.p[i] == 'p')) sane = 0;
        CHECK(sane, "OWN fuzz %d: rewrite keeps length and only changes g to p", it); (void)ch; pb_free(&out);
        OwEdit oe; PBuf f2 = {0}; ow_edit(o, 1 + nr(NG_MAX), 1 + nr(50), buf, n, nr(5) != 0, &f2, &oe);
        CHECK((size_t)oe.kept == f2.len && f2.len <= n, "OWN fuzz %d: filter output bounded (%zu of %u)", it, f2.len, n); pb_free(&f2);
        if (nr(50) == 0) ow_owner_left(o, 1 + (int)nr(NG_MAX));
        if (nr(200) == 0) ow_reset(o);
    }
    ow_free(o); free(o);
}

static void t_own_all(void) {
    t_own_basic(); t_own_bug_replay(); t_own_edit_rules(); t_own_refused(); t_own_leave_join(); t_own_start(); t_own_sizes(); t_own_passthrough(); t_own_bounds(); t_own_fuzz();
}
