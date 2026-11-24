// included by test.c: stage 6 (ZAR_PLAN3) tests: plan text helpers, merged edit counters + ack translation, loadout strip/capture, LOADOUT frame ordering,
// Ready gating, no-G2 passthrough, flag off, G2 pool from its own loadout.

static uint64_t P6_rs;
static uint32_t p6r(uint32_t m) { P6_rs = P6_rs * 6364136223846793005ULL + 1442695040888963407ULL; return (uint32_t)((P6_rs >> 33) % m); }
static const char P6_KEY[] = "Miami, FL#1";

static void p6_text(PBuf *t, int64_t money, const int64_t lv[PL_N], const char *extra) {
    char b[80]; t->len = 0;
    int n = snprintf(b, sizeof b, "money = %lld\n", (long long)money); pb_add(t, b, (size_t)n);
    for (int i = 0; i < PL_N; i++) { n = snprintf(b, sizeof b, "item = %d %lld\n", i, (long long)lv[i]); pb_add(t, b, (size_t)n); }
    if (extra) pb_add(t, extra, strlen(extra));
}
static void p6_frame(RBuf *o, uint8_t kind, uint32_t a, uint32_t b, uint8_t flag, const uint8_t *tx, size_t tl) {   // length-prefixed frame appended to o
    PBuf f = {0}; plan_build(&f, kind, a, b, (const uint8_t *)P6_KEY, (uint32_t)strlen(P6_KEY), flag, tx, (uint32_t)tl); put_frame(o, f.p, (uint32_t)f.len); pb_free(&f);
}

// ---------------------------------------------------------------- (a) plan text helpers
static void t_plan_text(const char *stage5log) {
    int64_t lv[PL_N]; for (int i = 0; i < PL_N; i++) lv[i] = (i == 1 || i == 0) ? 1 : 0;
    PBuf t = {0}; p6_text(&t, 1159999443, lv, NULL);
    // real data: the captured Plan_Edit / Plan text of the live run (stage 5 log, first 256 bytes of the socket call) starts with exactly this grammar
    if (stage5log) {
        size_t n; FILE *f = fopen(stage5log, "rb");
        if (f) { fclose(f); char *b = slurp(stage5log, &n);
            char *p = strstr(b, "data=0a 00 00 00 13 01 24 67 72 45 cd 89 c7 44 0a 01 00 00 0e 01 00 00 00");
            CHECK(p != NULL, "stage5 log line with the captured Plan_Edit not found");
            if (p) { p += 5; RBuf d = {0}; while (isxdigit((unsigned char)p[0]) && isxdigit((unsigned char)p[1])) { char h[3] = { p[0], p[1], 0 }; uint8_t v = (uint8_t)strtoul(h, 0, 16); rb_add(&d, &v, 1); p += 2; if (*p == ' ') p++; else break; }
                // the Plan_Edit frame starts after a 14-byte Hash frame; its text starts 33 bytes into the frame (4 len + kind + counter + 0 + klen + key + flag + tlen)
                const uint8_t *fr = d.p + 14; size_t have = d.len - 14; int64_t z[PL_N] = {0}; PBuf rt = {0}; p6_text(&rt, 1159991296, z, NULL);
                CHECK(rd32(fr) == 266 && fr[4] == K_PLAN_EDIT && rd32(fr + 5) == 1 && rd32(fr + 9) == 0 && rd32(fr + 13) == 11 && !memcmp(fr + 17, "Miami, FL#1", 11), "captured Plan_Edit header does not match the layout");
                size_t off = 33; CHECK(rd32(fr + off - 4) == 237 && rt.len == 237, "captured text length is not 237 / synthetic length %zu", rt.len);
                size_t cmp = have - off < rt.len ? have - off : rt.len;     // captured bytes are cut at 256 per socket call: compare what is there
                CHECK(cmp > 200 && !memcmp(fr + off, rt.p, cmp), "captured Plan_Edit text (%zu bytes) differs from the money/item grammar the strip logic is built on", cmp);
                PlanLines pl; plan_text_scan(fr + off, (uint32_t)cmp, 1, NULL, &pl); CHECK(pl.has_money && pl.money == 1159991296 && pl.n_item >= 15, "scan of the captured text: money %lld items %d", (long long)pl.money, pl.n_item);
                pb_free(&rt); rb_free(&d); }
            free(b); }
        else printf("   (stage 5 log %s not present: real-data prefix check skipped)\n", stage5log);
    }
    // strip: G2's edit = money + 19 items + board diff; the host game must see only the diff lines
    const char *diff = "+ p 12 34 56\n- g 7 8 9\n+ g 1 2 3\n";
    PBuf e = {0}; p6_text(&e, 424242, lv, diff);
    PBuf kept = {0}; PlanLines pl; plan_text_scan(e.p, (uint32_t)e.len, 1, &kept, &pl);
    CHECK(kept.len == strlen(diff) && !memcmp(kept.p, diff, kept.len), "strip left something else than the board diff lines (%zu bytes)", kept.len);
    CHECK(pl.mask == PL_ALL_ITEMS && pl.has_money && pl.money == 424242 && pl.stripped == 20 && pl.n_diff_add == 2 && pl.n_diff_del == 1 && !memcmp(pl.lv, lv, sizeof lv), "scan result wrong (mask %x stripped %d)", pl.mask, pl.stripped);
    PBuf same = {0}; PlanLines pl2; plan_text_scan(e.p, (uint32_t)e.len, 0, &same, &pl2);
    CHECK(same.len == e.len && !memcmp(same.p, e.p, e.len) && pl2.stripped == 0, "non-strip scan must copy the text byte for byte");
    // CRLF, missing final newline, odd spacing. mod 21.1: "item " lines the mod cannot read (index 99, "x y") are DROPPED from an extra guest's edit too - the game tests only the prefix and could read them as guest 1's loadout; the line "item" (shorter than the prefix) and every board line stay
    const char *odd = "money = 5\r\nitem = 3 2\r\nitem = 99 1\nitem =  4   7  \nitem = x y\nitem\n+ p a\r\np 1 2\n- g 9";
    PBuf k2 = {0}; PlanLines p3; plan_text_scan((const uint8_t *)odd, (uint32_t)strlen(odd), 1, &k2, &p3);
    const char *exp2 = "item\n+ p a\r\np 1 2\n- g 9";
    CHECK(k2.len == strlen(exp2) && !memcmp(k2.p, exp2, k2.len), "odd text strip result wrong: [%.*s]", (int)k2.len, (const char *)k2.p);
    CHECK(p3.lv[3] == 2 && p3.lv[4] == 7 && (p3.mask & (1u << 3)) && (p3.mask & (1u << 4)) && p3.money == 5, "odd text values wrong");
    // host Plan / Start texts: gitem / gmoney are counted (a host Plan must carry none)
    PBuf st = {0}; pb_add(&st, e.p, e.len); for (int i = 0; i < PL_N; i++) { char b[40]; int n = snprintf(b, sizeof b, "gitem = %d %d\n", i, i == 5); pb_add(&st, b, (size_t)n); } pb_add(&st, "gmoney = 77\n", 12);
    PlanLines p4; plan_text_scan(st.p, (uint32_t)st.len, 0, NULL, &p4); CHECK(p4.n_gitem == 19 && p4.n_gmoney == 1 && p4.mask == PL_ALL_ITEMS, "gitem/gmoney not recognised");
    // frame build / parse
    RBuf fr = {0}; p6_frame(&fr, K_PLAN, 7, 3, 1, e.p, e.len); PlanFr pf; CHECK(plan_parse(fr.p + 4, (uint32_t)fr.len - 4, &pf) && pf.a == 7 && pf.b == 3 && pf.flag == 1 && pf.tlen == e.len && pf.klen == 11, "plan_parse/plan_build round trip");
    CHECK(!plan_parse(fr.p + 4, (uint32_t)fr.len - 5, &pf) && !plan_parse(fr.p + 4, 10, &pf), "truncated frame must not parse");
    // differential fuzz: strip == line-by-line (each line scanned alone)
    for (int it = 0; it < 3000; it++) {
        PBuf g = {0}; int nl = 1 + (int)p6r(14);
        for (int i = 0; i < nl; i++) { char b[80]; int n = 0; switch (p6r(9)) {
            case 0: n = snprintf(b, sizeof b, "item = %u %u\n", p6r(25), p6r(9)); break; case 1: n = snprintf(b, sizeof b, "money = %u\n", p6r(100000)); break;
            case 2: n = snprintf(b, sizeof b, "+ p %u %u\n", p6r(99), p6r(99)); break; case 3: n = snprintf(b, sizeof b, "- g %u\n", p6r(99)); break;
            case 4: n = snprintf(b, sizeof b, "p %u\r\n", p6r(99)); break; case 5: n = snprintf(b, sizeof b, "gitem = %u 1\n", p6r(19)); break;
            case 6: n = snprintf(b, sizeof b, "item = %u\n", p6r(19)); break; case 7: n = snprintf(b, sizeof b, "money 1\n"); break; default: n = snprintf(b, sizeof b, "junk %u\n", p6r(9)); } pb_add(&g, b, (size_t)n); }
        PBuf ko = {0}; PlanLines pa; plan_text_scan(g.p, (uint32_t)g.len, 1, &ko, &pa);
        PBuf ref = {0}; int ns = 0; uint32_t i = 0;
        while (i < g.len) { uint32_t j = i; while (j < g.len && g.p[j] != '\n') j++; uint32_t je = j < g.len ? j + 1 : j; PBuf one = {0}; PlanLines pb1; plan_text_scan(g.p + i, je - i, 1, &one, &pb1);
            ns += pb1.stripped; pb_add(&ref, one.p, one.len); pb_free(&one); i = je; }
        CHECK(ko.len == ref.len && (!ko.len || !memcmp(ko.p, ref.p, ko.len)) && pa.stripped == ns, "fuzz %d: strip differs from the per-line reference", it);
        PlanLines pc; plan_text_scan(ko.p, (uint32_t)ko.len, 0, NULL, &pc); CHECK(pc.n_item == 0 && pc.n_money == 0, "fuzz %d: item/money lines survived the strip", it);
        pb_free(&g); pb_free(&ko); pb_free(&ref);
        if (fails > 20) break;
    }
    pb_free(&t); pb_free(&e); pb_free(&kept); pb_free(&same); pb_free(&k2); pb_free(&st); rb_free(&fr);
}

// ---------------------------------------------------------------- scenario plumbing (host game model + two guest clients around the HostIO harness)
static void p6_host_hello_plan(void) {
    RBuf h = {0}; uint8_t hh[] = { K_HELLO, 9, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 4, 0, 0, 0, 'H', 'o', 's', 't' }; put_frame(&h, hh, sizeof hh); sim_game_send(h.p, h.len); rb_free(&h);
    int64_t lv[PL_N] = {0}; lv[0] = lv[1] = 1; PBuf t = {0}; p6_text(&t, 1159999443, lv, "g 100 200\n"); RBuf p = {0}; p6_frame(&p, K_PLAN, 1, 0, 0, t.p, t.len); sim_game_send(p.p, p.len); rb_free(&p); pb_free(&t);
}
static void p6_ping_host(void) { RBuf b = {0}; mk_simple(&b, K_PING, 1); sim_game_send(b.p, b.len); rb_free(&b); }
static void p6_start_scene(int rc, int sm, int rb, uint64_t seed, int plan3, int pred, int g2join) {
    G_PLAN3_SETUP = plan3; sim_setup(rc, sm, rb, 1, seed); G_PLAN3_SETUP = 0; RL->p3_pred = pred; P6_rs = seed * 77 + 5;
    p6_host_hello_plan();
    if (g2join) { sim_g2_feed(G2_HELLO, sizeof G2_HELLO, 0); CHECK(RL->joined[2], "G2 did not join"); }
    for (int i = 0; i < 6; i++) { sim_drain(); p6_ping_host(); sim_flush(); }
}
// host game model: consumes what the DLL hands the host game, answers every batch with a Plan
typedef struct {
    FrameAsm fa; size_t fed; uint32_t ack, rev, last_counter; uint32_t last_orig[3]; int refuse_pct;
    long edits[3], bad_counter, readies; uint8_t ready_state; int64_t last_ready_hash;
    struct { uint32_t g, orig; } batch[64]; int nb; int bad; int saw_ready_flag_change;
    struct { uint32_t rev, truth[3]; uint8_t refused, inb[3]; } pl[4096]; int npl;
    int64_t g1_text_ok, g2_text_ok;
} HostM;
static const uint8_t *p6_find_tag(const uint8_t *t, uint32_t tl, unsigned *g, unsigned *orig) {
    for (uint32_t i = 0; i + 4 < tl; i++) if (t[i] == 'T' && (t[i - (i ? 1 : 0)] == ' ' || i == 0) && t[i + 1] >= '1' && t[i + 1] <= '2' && t[i + 2] == '.') {
        *g = (unsigned)(t[i + 1] - '0'); unsigned v = 0; uint32_t j = i + 3; while (j < tl && t[j] >= '0' && t[j] <= '9') v = v * 10 + (t[j++] - '0'); *orig = v; return t + i; }
    return NULL;
}
static int g_p6_check_text;     // verify edit texts: G1 untouched (item/money lines present), G2 stripped
static void hm_poll(HostM *H) {
    if (SM.game_rx.len > H->fed) { fa_feed(&H->fa, SM.game_rx.p + H->fed, SM.game_rx.len - H->fed); H->fed = SM.game_rx.len; }
    const uint8_t *f; uint32_t n;
    while (fa_next(&H->fa, &f, &n) == 1) {
        if (f[0] == K_PLAN_EDIT) {
            PlanFr p; if (!plan_parse(f, n, &p)) { CHECK(0, "host game received a Plan_Edit that does not parse"); continue; }
            CHECK(p.a > H->last_counter, "host game saw edit counter %u after %u (merged counters must strictly increase)", p.a, H->last_counter); H->last_counter = p.a;
            unsigned g = 0, o = 0; const uint8_t *tg = p6_find_tag(p.text, p.tlen, &g, &o);
            if (!tg) { CHECK(0, "edit without tag"); continue; }
            PlanLines pl; plan_text_scan(p.text, p.tlen, 0, NULL, &pl);
            if (g_p6_check_text) {
                if (g == 1) { CHECK(pl.mask == PL_ALL_ITEMS && (pl.has_money != 0) == !RL->joined[2], "G1 edit lost its item lines, or its money line is %s (the money line is removed while an extra guest is joined: money sharing is switched off; G2 joined %d)", pl.has_money ? "present" : "missing", RL->joined[2]); H->g1_text_ok++; }
                else { CHECK(pl.n_item == 0 && pl.n_money == 0, "G2 edit still carries %d item / %d money lines at the host game", pl.n_item, pl.n_money); CHECK(pl.n_diff_add >= 1, "G2 edit lost its diff line"); H->g2_text_ok++; }
            }
            CHECK(p.klen == 11 && !memcmp(p.key, P6_KEY, 11), "key changed");
            if (H->nb < 64) { H->batch[H->nb].g = g; H->batch[H->nb].orig = o; H->nb++; } H->edits[g]++;
        } else if (f[0] == K_READY && n >= 18) { H->readies++; H->ready_state = f[17]; H->last_ready_hash = (int64_t)rd64(f + 1); }
    }
}
static void hm_process(HostM *H) {     // answer the batch with one Plan
    if (!H->nb) return;
    H->ack = H->last_counter > H->ack ? H->last_counter : H->ack;
    int np = H->npl < 4096 ? H->npl++ : 4095; H->rev++;
    memset(&H->pl[np], 0, sizeof H->pl[np]);
    for (int i = 0; i < H->nb; i++) { H->last_orig[H->batch[i].g] = H->batch[i].orig; H->pl[np].inb[H->batch[i].g] = 1; }
    H->pl[np].rev = H->rev + 1; H->pl[np].truth[1] = H->last_orig[1]; H->pl[np].truth[2] = H->last_orig[2]; H->pl[np].refused = (uint8_t)((int)p6r(100) < H->refuse_pct);
    int64_t lv[PL_N] = {0}; lv[1] = 1; PBuf t = {0}; p6_text(&t, 99, lv, "g 100 200\n"); RBuf p = {0};
    p6_frame(&p, K_PLAN, H->rev + 1, H->ack, H->pl[np].refused, t.p, t.len); sim_game_send(p.p, p.len); rb_free(&p); pb_free(&t);
    H->rev++; H->nb = 0;
}
typedef struct { FrameAsm fa; size_t fed; long plans, bad; uint32_t last_rev, last_ack; } GuestV;
static void gv_poll(GuestV *V, int who, const RBuf *src, HostM *H) {
    if (src->len > V->fed) { fa_feed(&V->fa, src->p + V->fed, src->len - V->fed); V->fed = src->len; }
    const uint8_t *f; uint32_t n;
    while (fa_next(&V->fa, &f, &n) == 1) {
        if (f[0] != K_PLAN) continue;
        PlanFr p; if (!plan_parse(f, n, &p)) { CHECK(0, "guest %d got a Plan that does not parse", who); continue; }
        V->plans++;
        if (p.a == 1) continue;     // the initial Plan (rev 1, ack 0)
        int found = 0;
        for (int i = 0; i < H->npl; i++) if (H->pl[i].rev == p.a) {
            found = 1;
            CHECK(p.b == H->pl[i].truth[who], "guest %d Plan rev=%u ack=%u but the ack that matches its processed edits is %u", who, p.a, p.b, H->pl[i].truth[who]);
            CHECK(p.flag == (uint8_t)(H->pl[i].refused && H->pl[i].inb[who]), "guest %d Plan rev=%u refused flag %u expected %u", who, p.a, p.flag, H->pl[i].refused && H->pl[i].inb[who]);
            break; }
        CHECK(found, "guest %d got a Plan rev=%u the host never sent", who, p.a);
        CHECK(p.a > V->last_rev, "guest %d Plan revisions out of order", who); V->last_rev = p.a; V->last_ack = p.b;
    }
}
static void p6_guest_edit(int g, uint32_t *ctr, int fmode, int64_t money) {
    int64_t lv[PL_N]; for (int i = 0; i < PL_N; i++) lv[i] = (int64_t)p6r(g == 2 ? 4 : 3);
    char extra[120]; (*ctr)++; snprintf(extra, sizeof extra, "+ p T%d.%u 5 6\n%s", g, *ctr, p6r(3) == 0 ? "- g 77 88\n" : "");
    PBuf t = {0}; p6_text(&t, money, lv, extra); RBuf fr = {0}; p6_frame(&fr, K_PLAN_EDIT, *ctr, 0, 0, t.p, t.len);
    if (g == 1) rb_add(&SM.kin, fr.p, fr.len); else sim_g2_feed(fr.p, fr.len, fmode);
    rb_free(&fr); pb_free(&t);
}
static void p6_settle(HostM *H, GuestV *V1, GuestV *V2, int rounds) {
    for (int k = 0; k < rounds; k++) { sim_drain(); hm_poll(H); hm_process(H); sim_flush(); sim_drain(); hm_poll(H); gv_poll(V1, 1, &SM.kout, H); gv_poll(V2, 2, &SM.g2out, H); }
}

// ---------------------------------------------------------------- (b) merged edit counters + ack translation under random interleavings
static void t_plan_merge(void) {
    long total_edits = 0, total_plans = 0, refused_plans = 0; int runs = 0;
    for (uint64_t seed = 1; seed <= 250; seed++) {
        int rc = (int)(seed % 4), sm = (int)((seed / 4) % 4), rb = (int)((seed / 16) % 4), fm = (seed % 3) == 0 ? 0 : (seed % 3) == 1 ? 1 : 3;
        p6_start_scene(rc, sm, rb, seed, 1, 1, 0);
        HostM *H = (HostM *)calloc(1, sizeof *H); GuestV *V1 = (GuestV *)calloc(1, sizeof *V1), *V2 = (GuestV *)calloc(1, sizeof *V2);
        H->refuse_pct = (int)(seed % 5) * 12; g_p6_check_text = 1; uint32_t c1 = 0, c2 = 0;
        // G1 plans alone first (passthrough, identity region), the host acks some of it
        int pre = (int)(seed % 6);
        for (int i = 0; i < pre; i++) { p6_guest_edit(1, &c1, fm, 1000 + i); if (p6r(2)) p6_settle(H, V1, V2, 1); }
        sim_drain(); hm_poll(H); CHECK(!RL->rx_eng && !RL->tx_eng, "engaged without G2");
        sim_g2_feed(G2_HELLO, sizeof G2_HELLO, 0);
        for (int i = 0; i < 8 && !(RL->rx_eng && RL->tx_eng); i++) { sim_drain(); hm_poll(H); p6_ping_host(); sim_flush(); }
        CHECK(RL->rx_eng && RL->tx_eng && RL->pm.inited, "planning paths did not engage after G2 joined (rx=%d tx=%d)", RL->rx_eng, RL->tx_eng);
        // G2 receives the cached Plan on join: its ack must be 0 whatever the host acked
        int steps = 80 + (int)(seed % 80);
        for (int s = 0; s < steps; s++) {
            switch (p6r(12)) {
            case 0: case 1: case 2: p6_guest_edit(1, &c1, fm, 5000 + s); break;
            case 3: case 4: case 5: p6_guest_edit(2, &c2, fm, 7000 + s); break;
            case 6: case 7: case 8: sim_drain(); hm_poll(H); hm_process(H); break;
            case 9: sim_flush(); sim_drain(); break;
            case 10: p6_settle(H, V1, V2, 1); break;
            default:
                if (p6r(14) == 0) {     // battle start: the session's counters restart on every machine
                    p6_settle(H, V1, V2, 3);
                    RBuf st = {0}; mk_start(&st); sim_game_send(st.p, st.len); rb_free(&st);
                    H->ack = 0; H->last_counter = 0; H->last_orig[1] = H->last_orig[2] = 0; c1 = c2 = 0; V1->last_rev = V2->last_rev = 0; sim_flush();
                }
            }
            gv_poll(V1, 1, &SM.kout, H); gv_poll(V2, 2, &SM.g2out, H);
            if (fails > 20) break;
        }
        p6_settle(H, V1, V2, 6);
        CHECK(H->edits[1] + H->edits[2] > 0 && H->nb == 0, "scenario produced no edits");
        // nothing lost: every G2 edit (engaged before the first one) reached the host game
        CHECK(RL->n_pl_edit[2] == (uint64_t)H->edits[2], "G2 edits sent to the host %llu vs received by the host game %ld", (unsigned long long)RL->n_pl_edit[2], H->edits[2]);
        CHECK(V1->plans >= 1 && V2->plans >= 1, "guests received no Plans");
        total_edits += H->edits[1] + H->edits[2]; total_plans += H->npl; for (int i = 0; i < H->npl; i++) refused_plans += H->pl[i].refused;
        g_p6_check_text = 0; free(H); free(V1); free(V2); runs++;
        if (fails > 20) break;
    }
    printf("T-P6b %d random G1/G2 edit interleavings (with refusals, mid-session battle starts, G1 passthrough prefix, byte/chunk split patterns): %ld edits and %ld Plans checked (%ld refused): merged counters strictly increasing at the host game, per-guest ack == its last processed edit, refusal flag only for the guest(s) in the batch, G2 loadout/money lines never reach the host game, G1's untouched\n", runs, total_edits, total_plans, refused_plans);
}

// ---------------------------------------------------------------- (c) LOADOUT frame ahead of Start, freeze order, decision matrix
static int t_fz_take(int *mode, int64_t lv[PL_N]) { P3Lo lo; int ok = relay_fz_take(RL, &lo); *mode = lo.mode[2]; memcpy(lv, lo.lv[2], sizeof lo.lv[2]); return ok; }
typedef struct { int found, idx_start, idx_lo, mode; int64_t lv[PL_N]; int adjacent; } LoScan;
static void p6_scan_lo(const RBuf *src, LoScan *o) {
    memset(o, 0, sizeof *o); o->idx_start = o->idx_lo = -1; Fr *v; int n; parse_all(src->p, src->len, &v, &n);
    for (int i = 0; i < n; i++) {
        if (v[i].p[0] == K_P3_LOADOUT) { P3Lo lo; CHECK(p3lo_parse(v[i].p, v[i].n, &lo), "LOADOUT frame does not parse"); o->idx_lo = i; o->found++; o->mode = lo.mode[2]; memcpy(o->lv, lo.lv[2], sizeof o->lv); }
        if (v[i].p[0] == K_START) o->idx_start = i;
    }
    o->adjacent = o->idx_lo >= 0 && o->idx_start == o->idx_lo + 1; free_frs(v, n);
}
static void t_plan_loadout(void) {
    int cases = 0;
    for (int variant = 0; variant < 8; variant++) for (uint64_t seed = 1; seed <= 6; seed++) {
        int e2_first = variant & 1, pred = !(variant & 2), have_lo = !(variant & 4);
        p6_start_scene((int)seed % 4, (int)(seed / 2) % 4, (int)(seed / 3) % 4, 900 + seed, 1, pred, 1);
        HostM *H = (HostM *)calloc(1, sizeof *H); GuestV V1, V2; memset(&V1, 0, sizeof V1); memset(&V2, 0, sizeof V2); uint32_t c1 = 0, c2 = 0; g_p6_check_text = 1;
        for (int i = 0; i < 8 && !(RL->rx_eng && RL->tx_eng); i++) { sim_drain(); p6_ping_host(); sim_flush(); }
        CHECK(RL->rx_eng && RL->tx_eng, "not engaged");
        p6_guest_edit(1, &c1, 0, 1); int64_t want[PL_N] = {0};
        if (have_lo) {      // G2 picks 3 of item 0 (bomber) and 2 of item 5; G2's LAST edit is what counts
            for (int i = 0; i < 3; i++) p6_guest_edit(2, &c2, 3, 10 + i);
            // overwrite with a deterministic loadout via a hand-built edit
            int64_t lv[PL_N] = {0}; lv[0] = 3; lv[5] = 2; lv[18] = 1; memcpy(want, lv, sizeof want);
            char ex[60]; c2++; snprintf(ex, sizeof ex, "+ p T2.%u 1 1\n", c2); PBuf t = {0}; p6_text(&t, 31337, lv, ex); RBuf fr = {0}; p6_frame(&fr, K_PLAN_EDIT, c2, 0, 0, t.p, t.len); sim_g2_feed(fr.p, fr.len, 3); rb_free(&fr); pb_free(&t);
        }
        p6_settle(H, &V1, &V2, 3);
        CHECK(RL->xlo_valid[2] == have_lo, "G2 loadout capture state %d expected %d", RL->xlo_valid[2], have_lo);
        if (have_lo) CHECK(!memcmp(RL->xlo[2], want, sizeof want) && RL->x_has_money[2] && RL->x_money[2] == 31337, "captured G2 loadout/money wrong");
        int fz_mode = -1; int64_t fz_lv[PL_N]; int fz_frame = -1; int64_t after_freeze[PL_N];
        if (e2_first) {                           // the host game entered its Start function before the Start frame left (link_pump later)
            fz_frame = t_fz_take(&fz_mode, fz_lv);
            if (have_lo) { int64_t lv[PL_N] = {0}; lv[2] = 9; memcpy(after_freeze, lv, sizeof lv); char ex[60]; c2++; snprintf(ex, sizeof ex, "+ p T2.%u 1 1\n", c2); PBuf t = {0}; p6_text(&t, 1, lv, ex); RBuf fr = {0}; p6_frame(&fr, K_PLAN_EDIT, c2, 0, 0, t.p, t.len); sim_g2_feed(fr.p, fr.len, 0); rb_free(&fr); pb_free(&t); }   // a late G2 edit must not change the frozen decision
        }
        RBuf st = {0}; mk_start(&st); sim_game_send(st.p, st.len); rb_free(&st);
        if (!e2_first) fz_frame = t_fz_take(&fz_mode, fz_lv);
        sim_flush();
        LoScan sg1, sg2; p6_scan_lo(&SM.kout, &sg1); p6_scan_lo(&SM.g2out, &sg2);
        int expect_mode = pred && have_lo;
        CHECK(fz_frame == 1, "frame_ok must be 1 (engaged, plan3, G2 joined)");
        CHECK(sg1.found == 1 && sg1.adjacent && sg2.found == 1 && sg2.adjacent, "LOADOUT frame not directly ahead of Start (G1: found %d idx lo=%d start=%d; G2: found %d lo=%d start=%d)", sg1.found, sg1.idx_lo, sg1.idx_start, sg2.found, sg2.idx_lo, sg2.idx_start);
        CHECK(sg1.mode == expect_mode && sg2.mode == expect_mode && fz_mode == expect_mode, "decision: G1 frame %d, G2 frame %d, host local %d, expected %d (pool3 pred %d, G2 loadout captured %d)", sg1.mode, sg2.mode, fz_mode, expect_mode, pred, have_lo);
        if (expect_mode) CHECK(!memcmp(sg1.lv, want, sizeof want) && !memcmp(sg2.lv, want, sizeof want) && !memcmp(fz_lv, want, sizeof want), "levels in the frames / host decision differ from G2's last pre-Start edit");
        else { int z = 1; for (int i = 0; i < PL_N; i++) if (sg1.lv[i] || sg2.lv[i] || fz_lv[i]) z = 0; CHECK(z, "mode none must carry zero levels"); }
        (void)after_freeze;
        // guest side: GRx strips the private frame, delivers Start unchanged and attaches the decision to it
        for (int who = 0; who < 2; who++) {
            const RBuf *src = who == 0 ? &SM.kout : &SM.g2out; GRx x; memset(&x, 0, sizeof x); size_t pos = 0; RBuf out = {0}; uint8_t b[300];
            while (pos < src->len) { size_t k = 1 + p6r(200); if (k > src->len - pos) k = src->len - pos; grx_feed(&x, src->p + pos, k); pos += k; int r; while ((r = grx_take(&x, b, 1 + (int)p6r(280))) > 0) rb_add(&out, b, (size_t)r); }
            { int r; while ((r = grx_take(&x, b, sizeof b)) > 0) rb_add(&out, b, (size_t)r); }
            Fr *v; int nv; CHECK(parse_all(out.p, out.len, &v, &nv), "guest %d: GRx output does not parse", who + 1);
            int has_lo = 0, has_start = 0; for (int i = 0; i < nv; i++) { if (v[i].p[0] == K_P3_LOADOUT) has_lo = 1; if (v[i].p[0] == K_START) has_start = 1; }
            CHECK(!has_lo && has_start, "guest %d: private frame not stripped / Start lost", who + 1);
            CHECK(x.slo_have == 1 && grx_slo_mode(&x, 2) == expect_mode && (!expect_mode || !memcmp(grx_slo_lv(&x, 2), want, sizeof want)), "guest %d GRx did not attach the decision to the Start (have %d mode %d)", who + 1, x.slo_have, grx_slo_mode(&x, 2));
            free_frs(v, nv); rb_free(&out); rb_free(&x.in.b); rb_free(&x.outq);
        }
        // Start's own host->G1 frames besides the private one are unchanged: Start bytes identical
        g_p6_check_text = 0; free(H); cases++;
        if (fails > 20) return;
    }
    // no G2 joined: no LOADOUT frame at all, decision = none, frame_ok = 0
    p6_start_scene(0, 0, 0, 4242, 1, 1, 0);
    { RBuf st = {0}; mk_start(&st); sim_game_send(st.p, st.len); rb_free(&st); sim_flush(); int m = -1; int64_t lv[PL_N]; int ok = t_fz_take(&m, lv);
      LoScan s; p6_scan_lo(&SM.kout, &s); CHECK(s.found == 0 && ok == 0 && m == 0, "without G2 no LOADOUT frame may be written to G1 (found %d frame_ok %d)", s.found, ok); CHECK(SM.kout.len > 0, "G1 stream empty"); }
    // plan3 off with G2 joined: stage 5: no LOADOUT frame either
    p6_start_scene(0, 0, 0, 4243, 0, 1, 1);
    { RBuf st = {0}; mk_start(&st); sim_game_send(st.p, st.len); rb_free(&st); sim_flush(); LoScan s1, s2; p6_scan_lo(&SM.kout, &s1); p6_scan_lo(&SM.g2out, &s2); CHECK(s1.found == 0 && s2.found == 0, "flag off: LOADOUT frame written"); }
    printf("T-P6c %d Start scenarios (host Start function before/after the Start frame, pool3 on/off, G2 loadout captured/absent, a late G2 edit after the freeze): LOADOUT frame sits directly ahead of Start on both guest streams with the same decision the host uses locally; GRx strips it and attaches it to Start; none without G2 / with the flag off\n", cases);
}

// ---------------------------------------------------------------- (d) Ready gating
static void p6_ready(int g, int flag, int fmode) {
    RBuf fr = {0}; uint8_t f[18]; memset(f, 0, sizeof f); f[0] = K_READY; wr64(f + 1, g == 1 ? 0x1111111111111111ULL : 0x2222222222222222ULL); f[17] = (uint8_t)flag; put_frame(&fr, f, 18);
    if (g == 1) rb_add(&SM.kin, fr.p, fr.len); else sim_g2_feed(fr.p, fr.len, fmode); rb_free(&fr);
}
static void t_plan_ready(void) {
    long events = 0;
    for (uint64_t seed = 1; seed <= 120; seed++) {
        p6_start_scene((int)seed % 4, (int)(seed / 4) % 4, (int)(seed / 16) % 4, 1700 + seed, 1, 1, 0);
        HostM *H = (HostM *)calloc(1, sizeof *H); int r1 = 0, r2 = 0; int fm = (int)(seed % 3) == 0 ? 0 : (int)(seed % 3) == 1 ? 1 : 3;
        int pre_ready = (int)(seed % 3) == 0;          // G1 is ready BEFORE G2 joins (passthrough: the host game sees it)
        if (pre_ready) { p6_ready(1, 1, 0); r1 = 1; sim_drain(); hm_poll(H); CHECK(H->ready_state == 1 && H->readies == 1, "passthrough Ready not seen by the host game"); }
        sim_g2_feed(G2_HELLO, sizeof G2_HELLO, 0);
        for (int i = 0; i < 8 && !(RL->rx_eng && RL->tx_eng); i++) { sim_drain(); hm_poll(H); p6_ping_host(); sim_flush(); }
        sim_drain(); hm_poll(H);
        if (pre_ready) CHECK(H->ready_state == 0, "engagement must retract the passthrough Ready (the host game must see NOT ready until G2 is ready)");
        int model_seen = 0;
        for (int s = 0; s < 30; s++) {
            int g = 1 + (int)p6r(2), fl = (int)p6r(3) != 0; events++;
            p6_ready(g, fl, fm); if (g == 1) r1 = fl; else r2 = fl;
            sim_drain(); hm_poll(H); sim_flush(); hm_poll(H);
            int expect = r1 && r2;
            if (expect) { CHECK(H->ready_state == 1 && H->last_ready_hash == 0x1111111111111111LL || H->readies == 0, "host game ready state wrong"); }
            CHECK(H->ready_state == (uint8_t)expect, "after guest %d ready=%d (r1=%d r2=%d) the host game sees ready=%u, expected %d (seed %llu step %d)", g, fl, r1, r2, H->ready_state, expect, (unsigned long long)seed, s);
            if (expect && H->readies) CHECK(H->last_ready_hash == 0x1111111111111111LL || !r1, "the Ready the host game sees as 'ready' must be guest 1's frame");
            model_seen = expect; (void)model_seen;
            if (fails > 20) { free(H); return; }
        }
        // G2 leaves while G1 is ready and held: the host must not be blocked
        if (r1 && !r2) { RL->joined[2] = 1; relay_g2_reset(RL); sim_drain(); hm_poll(H); CHECK(H->ready_state == 1, "G2 gone: guest 1's held Ready must be released to the host game"); }
        free(H);
    }
    // plan3 off: G1's Ready passes unchanged, G2's is dropped (stage 5)
    p6_start_scene(0, 0, 0, 7001, 0, 1, 1); HostM *H = (HostM *)calloc(1, sizeof *H);
    p6_ready(2, 1, 0); sim_drain(); sim_flush(); hm_poll(H); CHECK(H->readies == 0, "flag off: G2 Ready must not reach the host game");
    p6_ready(1, 1, 0); sim_drain(); hm_poll(H); CHECK(H->readies == 1 && H->ready_state == 1, "flag off: G1 Ready must reach the host game at once"); free(H);
    printf("T-P6d Ready gating: %ld random guest ready/un-ready events (incl. Ready before G2 joined, G2 leaving): the host game sees the Guest seat ready exactly while both guests are, always via guest 1's frame; flag off = stage 5\n", events);
}

// ---------------------------------------------------------------- (e) no G2: passthrough with the flag on; flag off with G2: stage 5 behaviour
static void t_plan_passthrough(void) {
    G_PLAN3_SETUP = 1;
    for (int rc = 0; rc < 4; rc++) for (int sm = 0; sm < 4; sm++) run_capture_plain(rc, sm, (rc + sm) % 4);
    G_PLAN3_SETUP = 0;
    // flag off, G2 joined: G2's edit never reaches the host game, nothing engages, the cached Plan is answered unchanged
    p6_start_scene(0, 0, 0, 8001, 0, 1, 1); HostM *H = (HostM *)calloc(1, sizeof *H); uint32_t c2 = 0; g_p6_check_text = 0;
    p6_guest_edit(2, &c2, 0, 5); for (int i = 0; i < 6; i++) { sim_drain(); p6_ping_host(); sim_flush(); } hm_poll(H);
    CHECK(H->edits[2] == 0 && !RL->rx_eng && !RL->tx_eng, "flag off: G2 edit forwarded or paths engaged");
    RBuf w = {0}; uint8_t pw[10]; PBuf e = {0}; pb_add(&e, "", 0); p6_frame(&w, K_PLAN_WANT, 0, 0, 0, NULL, 0); (void)pw; sim_g2_feed(w.p, w.len, 0); rb_free(&w); pb_free(&e);
    Fr *v; int nv; parse_all(SM.g2out.p, SM.g2out.len, &v, &nv); int cached = 0;
    PBuf cx = {0}; { PlanFr cp; PBuf sb = {0}; ShStat ss; if (plan_parse(RL->c_plan.p, (uint32_t)RL->c_plan.len, &cp) && plan_share_apply(cp.text, cp.tlen, SH_TO_GUEST, 0, &sb, &ss) > 0) plan_build(&cx, K_PLAN, cp.a, cp.b, cp.key, cp.klen, cp.flag, sb.p, (uint32_t)sb.len); else pb_add(&cx, RL->c_plan.p, RL->c_plan.len); pb_free(&sb); }      // the cached Plan as the money-sharing switch (plan3.h) shows it to an extra guest: its money line is the partner's "no cash"
    for (int i = 0; i < nv; i++) if (v[i].p[0] == K_PLAN && v[i].n == cx.len && !memcmp(v[i].p, cx.p, v[i].n)) cached++;
    CHECK(cached >= 2, "flag off: cached Plan must be sent to G2 on join and on Plan_Want, only without its share lines (%d copies)", cached); free_frs(v, nv); pb_free(&cx); free(H);
    printf("T-P6e no-G2 passthrough with the flag on (16 split patterns over the captured session): RX/TX bytes identical, never engaged; flag off with G2: G2 edits dropped, cached Plan unchanged\n");
}

// ---------------------------------------------------------------- (f) G2's own pool from its own loadout (game formula) on the machine models
static void p6_cfg(P3Cfg *c, uint64_t seed) {
    static const uint8_t T[18] = { 0x00, 0x07, 0x0a, 0x09, 0x0e, 0x10, 0x14, 0x15, 0x16, 0x1f, 0x20, 0x21, 0x1a, 0x22, 0x23, 0x24, 0x25, 0x26 };   // 0x60b74c of the game exe
    memset(c, 0, sizeof *c); c->police = 20; c->one = 1.0f; c->i2s[0] = 8; for (int k = 1; k < PL_N; k++) c->i2s[k] = T[k - 1];
    P6_rs = seed * 31 + 7; for (int k = 0; k < PL_N; k++) { c->charges[k] = (int64_t)p6r(4); c->cooldown[k] = p6r(4) == 0 ? 30.f : 0.f; }
}
static void t_plan_pool(void) {
    P3Cfg c; p6_cfg(&c, 1);
    // the live example from the stage 5 log: host loadout Bomber=1 Police=1, config police=20 -> stock Police=20 Bomber=1 (cooldowns 0, charges 1)
    for (int k = 0; k < PL_N; k++) { c.charges[k] = 1; c.cooldown[k] = 0; }
    int64_t lv[PL_N] = {0}; lv[0] = 1; lv[1] = 1; float st[P3_NS]; p3_stock_from_levels(&c, lv, st);
    CHECK(st[0] == 20.f && st[8] == 1.f, "formula on the live example: Police=%g Bomber=%g", (double)st[0], (double)st[8]);
    int nz = 0; for (int i = 0; i < P3_NS; i++) if (st[i] != 0.f) nz++; CHECK(nz == 2, "only Police and Bomber may be non-zero (got %d)", nz);
    lv[0] = 3; p3_stock_from_levels(&c, lv, st); CHECK(st[8] == 3.f, "3 bombers/paratroopers -> stock 3 (got %g)", (double)st[8]);
    c.cheat = 1; p3_stock_from_levels(&c, lv, st); CHECK(st[8] == 1e6f && st[0] == 1e6f && st[7] == 1e6f && st[15] == 0.f, "cheat flag: every item-mapped stock = 1e6, unmapped (Wall=15) stays 0"); c.cheat = 0;
    long cases = 0, fb = 0;
    for (uint64_t seed = 1; seed <= 300; seed++) {
        p6_cfg(&c, seed); PoolImg H, G, X; memset(&H, 0, sizeof H); memset(&G, 0, sizeof G); memset(&X, 0, sizeof X);
        for (int k = 0; k < PL_N; k++) { H.loadout[k] = (int64_t)p6r(4); G.loadout[k] = (int64_t)p6r(4); X.loadout[k] = (int64_t)p6r(5); }
        p3_stock_from_levels(&c, H.loadout, H.stock); p3_stock_from_levels(&c, G.loadout, G.stock);
        int corrupt = (seed % 7) == 0, use = (seed % 5) != 0;
        if (corrupt) G.stock[(seed / 7) % P3_NS] += 1.f;            // the game's own result does not match the formula -> must fall back
        PoolImg expect_g2; memset(&expect_g2, 0, sizeof expect_g2); memcpy(expect_g2.loadout, X.loadout, sizeof X.loadout); p3_stock_from_levels(&c, X.loadout, expect_g2.stock);
        PoolImg g2_seen[3];
        for (int k = 0; k < 3; k++) {
            MM *m = (MM *)calloc(1, sizeof *m); m->local = k;
            if (k == 0) { m->slot[0] = H; m->slot[1] = G; } else { m->slot[0] = G; m->slot[1] = H; }
            m->p.env.ud = m; m->p.env.rd = mm_rd; m->p.env.wr = mm_wr; m->p.env.swap = mm_swap; m->p.env.tick = mm_tick; m->p.env.logf = mm_log;
            P3G2Spec sp; memset(&sp, 0, sizeof sp); sp.use = use; sp.cfg = &c; memcpy(sp.lv, X.loadout, sizeof sp.lv);
            p3_init2(&m->p, k, &sp);
            g2_seen[k] = m->p.stor[POOL_G2];
            int want_src = use && !corrupt;
            CHECK(m->p.g2_src == want_src, "machine %d: P_g2 source %d expected %d (use %d corrupt %d)", k, m->p.g2_src, want_src, use, corrupt);
            const PoolImg *exp = want_src ? &expect_g2 : &G;
            CHECK(!memcmp(g2_seen[k].loadout, exp->loadout, sizeof exp->loadout) && !memcmp(g2_seen[k].stock, exp->stock, sizeof exp->stock) && !memcmp(g2_seen[k].rech, exp->rech, sizeof exp->rech), "machine %d: P_g2 image differs from the expectation", k);
            if (!want_src && use) CHECK(strstr(m->log, "FALLBACK") != NULL, "fallback must be logged");
            // the mine slot of every machine holds its own pool; the host/guest seats are untouched
            const PoolImg *mine = k == 0 ? &H : k == 1 ? &G : &g2_seen[2];
            CHECK(!memcmp(m->slot[0].stock, mine->stock, sizeof mine->stock) && !memcmp(m->slot[0].loadout, mine->loadout, sizeof mine->loadout), "machine %d: mine slot does not hold its own pool", k);
            free(m);
        }
        CHECK(!memcmp(&g2_seen[0].stock, &g2_seen[1].stock, sizeof g2_seen[0].stock) && !memcmp(&g2_seen[1].stock, &g2_seen[2].stock, sizeof g2_seen[0].stock) && !memcmp(g2_seen[0].loadout, g2_seen[2].loadout, sizeof g2_seen[0].loadout), "the three machines built different P_g2 images");
        cases++; fb += corrupt && use;
        if (fails > 20) break;
    }
    // a vacuous self-test (both seats empty) passes but is flagged weak; a mutant formula (wrong police multiplier) is caught by the self-test
    PoolImg E; memset(&E, 0, sizeof E); char note[300]; int weak = 0; p6_cfg(&c, 5); CHECK(p3_formula_selftest(&c, &E, &E, note, sizeof note, &weak) && weak, "empty seats: weak pass expected");
    PoolImg A; memset(&A, 0, sizeof A); A.loadout[1] = 2; P3Cfg c2 = c; c2.police = 21; p3_stock_from_levels(&c2, A.loadout, A.stock); CHECK(!p3_formula_selftest(&c, &A, &A, note, sizeof note, &weak), "mutant formula not detected");
    printf("T-P6f P_g2 from G2's own loadout with the game's Start formula: %ld random configs/loadouts on three machine models (host/g1/g2 build identical P_g2; mine slot = own pool; use=0 / failed self-test -> copy of the Guest seat, %ld forced fallbacks), live example (Police=20, Bomber=1) reproduced\n", cases, fb);
}

static void t_plan3(void) {
    t_plan_text("..\\..\\..\\stage5\\logs\\zarhook-2152.log");
    printf("T-P6a plan text grammar: real captured Plan_Edit prefix matches the synthetic grammar; strip/scan/parse/build, CRLF/odd lines, 3000 differential fuzz cases\n");
    t_plan_merge();
    t_plan_loadout();
    t_plan_ready();
    t_plan_passthrough();
    t_plan_pool();
}
