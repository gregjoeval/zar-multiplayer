// included by test.c: merged-stream tests (G2 joined)

// ------------------------------------------------------------------ stream checkers
// seq consecutive per Start epoch, Seal A monotonic, no Cmd at a tick <= an already delivered Seal A. foreign_ok: bit31/ORIGIN allowed.
typedef struct { long cmds, foreign, seals, origin_frames; int64_t lastA; uint32_t expect; } StreamStat;
static void check_stream(const char *label, Fr *v, int n, int foreign_ok, StreamStat *st) {
    memset(st, 0, sizeof *st); st->lastA = -1; int pend_origin = 0;
    for (int i = 0; i < n; i++) {
        uint8_t k = v[i].p[0];
        if (k == K_START) { st->lastA = -1; st->expect = 0; }
        if (k == K_ORIGIN) { CHECK(foreign_ok && v[i].n == 6, "%s: unexpected ORIGIN frame", label); CHECK(!pend_origin, "%s: two ORIGIN frames in a row", label); pend_origin = 1; st->origin_frames++; continue; }
        if (k == K_SEAL && v[i].n >= 17) { int64_t A = (int64_t)rd64(v[i].p + 1); st->seals++;
            CHECK(A >= st->lastA, "%s: Seal A went backwards %lld -> %lld (frame %d)", label, (long long)st->lastA, (long long)A, i); st->lastA = A; }
        if (k == K_CMD) {
            uint32_t seq = rd32(v[i].p + 9); int fo = (seq & FOREIGN_BIT) != 0; seq &= ~FOREIGN_BIT; st->cmds++; st->foreign += fo;
            CHECK(!fo || foreign_ok, "%s: foreign bit where not allowed", label);
            CHECK(fo == pend_origin, "%s: foreign Cmd / ORIGIN pairing broken (frame %d fo=%d origin=%d)", label, i, fo, pend_origin);
            CHECK(seq == st->expect, "%s: seq %u expected %u (frame %d)", label, seq, st->expect, i); st->expect = seq + 1;
            CHECK((int64_t)rd64(v[i].p + 1) > st->lastA, "%s: Cmd tick %lld not after previous Seal A=%lld (frame %d)", label, (long long)rd64(v[i].p + 1), (long long)st->lastA, i);
            pend_origin = 0;
        } else CHECK(!pend_origin, "%s: ORIGIN not followed by Cmd", label);
    }
}
// frames of v with kinds not in the skip list, as a flat comparable list
static int is_skip(uint8_t k) { return k == K_SEAL || k == K_CMD || k == K_ORIGIN || k == K_MENU_OFF || k == K_FOREIGN_MENU_OFF || k == K_SPEED || k == K_RESUME || k == K_RETRY; }
static void check_same_others(const char *label, Fr *a, int na, Fr *b, int nb) {   // `a` = DLL output, `b` = reference (original stream)
    int i = 0, j = 0, cmp = 0;
    for (;;) {
        while (i < na && is_skip(a[i].p[0])) i++;
        while (j < nb && is_skip(b[j].p[0])) j++;
        if (i >= na || j >= nb) break;
        if (a[i].n != b[j].n || memcmp(a[i].p, b[j].p, a[i].n)) { CHECK(0, "%s: non-Seal/Cmd frame #%d differs (kind %u vs %u, len %u vs %u)", label, cmp, a[i].p[0], b[j].p[0], a[i].n, b[j].n); return; }
        i++; j++; cmp++;
    }
    CHECK(i >= na && j >= nb, "%s: different number of other frames (%d/%d vs %d/%d)", label, i, na, j, nb);
}

// ------------------------------------------------------------------ G2 emulator reacting to what the relay sends it
typedef struct { size_t pos; int64_t sealA; uint32_t seq, idctr; int started; long nseal; int inject; long hashes; int hello_sent; } G2Emu;
static void g2emu_react(G2Emu *E, int fmode) {
    while (E->pos + 4 <= SM.g2out.len) {
        uint32_t n = rd32(SM.g2out.p + E->pos); const uint8_t *f = SM.g2out.p + E->pos + 4; E->pos += 4 + n;
        RBuf out; memset(&out, 0, sizeof out);
        if (f[0] == K_START) E->started = 1;
        else if (f[0] == K_SEAL && E->started) {
            int64_t A = (int64_t)rd64(f + 1), B = (int64_t)rd64(f + 9); E->nseal++;
            if (E->inject && E->nseal % 11 == 5) mk_cmd(&out, E->sealA + 1, E->seq++, 0x20000 + E->idctr++);
            if (E->inject && E->nseal == 40) mk_simple(&out, K_MENU_OFF, 40);
            if (E->inject && E->nseal == 60) { uint8_t sp[5] = { K_SPEED, 2, 0, 0, 0 }; put_frame(&out, sp, 5); }
            if (E->inject && E->nseal == 80) mk_simple(&out, K_RESUME, 80);
            if (A > E->sealA) E->sealA = A;
            mk_seal(&out, E->sealA, B);
        } else if (f[0] == K_HASH && E->started && n >= 17) { mk_hash(&out, (int64_t)rd64(f + 1), rd64(f + 9)); E->hashes++; }
        if (out.len) { sim_g2_feed(out.p, out.len, fmode); rb_free(&out); }
    }
}
static const uint8_t G2_HELLO[] = { 22, 0, 0, 0, K_HELLO, 9, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 4, 0, 0, 0, 'G', 'u', 'e', 's', 't' };

// ------------------------------------------------------------------ T2: captured session, G2 joins before Start and follows/acts
static void run_capture_merged(int rc, int sm, int rb, int g2mode, int inject) {
    sim_setup(rc, sm, rb, 1, 4242 + rc * 31 + sm * 7 + rb);
    G2Emu E; memset(&E, 0, sizeof E); E.inject = inject; E.sealA = 0;
    int joined = 0, saw_engaged = 0;
    for (int i = 0; i < nev; i++) {
        Ev *e = &evs[i];
        if (e->is_send) sim_game_send(S_ref.p + e->off, e->len);
        else { rb_add(&SM.kin, R_ref.p + e->off, e->len); sim_drain(); }
        if (!joined && RL->have_where && RL->have_rules && RL->have_plan) {
            joined = 1; sim_g2_feed(G2_HELLO, sizeof G2_HELLO, g2mode);
            CHECK(RL->joined[2], "G2 not joined");
        }
        sim_flush(); g2emu_react(&E, g2mode); sim_drain(); sim_flush();
        if (RL->rx_eng && RL->tx_eng) saw_engaged = 1;
        if (fails > 30) return;
    }
    for (int k = 0; k < 4; k++) { sim_drain(); sim_flush(); g2emu_react(&E, g2mode); }
    CHECK(saw_engaged && RL->merge && RL->live[2], "never engaged (merge=%d live=%d)", RL->merge, RL->live[2]);
    Fr *rx, *tx, *g2, *rr, *rs; int nrx, ntx, ng2, nrr, nrs;
    CHECK(parse_all(SM.game_rx.p, SM.game_rx.len, &rx, &nrx), "merged RX stream does not parse as whole frames");
    CHECK(parse_all(SM.kout.p, SM.kout.len, &tx, &ntx), "G1-bound TX stream does not parse as whole frames");
    CHECK(parse_all(SM.g2out.p, SM.g2out.len, &g2, &ng2), "G2-bound stream does not parse");
    parse_all(R_ref.p, R_ref.len, &rr, &nrr); parse_all(S_ref.p, S_ref.len, &rs, &nrs);
    StreamStat a, b, c;
    check_stream("host-bound", rx, nrx, 0, &a); check_stream("G1-bound", tx, ntx, 1, &b); check_stream("G2-bound", g2, ng2, 1, &c);
    check_same_others("host-bound", rx, nrx, rr, nrr); check_same_others("G1-bound", tx, ntx, rs, nrs);
    int ref_g1cmds = 0; for (int i = 0; i < nrr; i++) ref_g1cmds += rr[i].p[0] == K_CMD;
    long g2cmds = E.idctr;
    CHECK(a.cmds == ref_g1cmds + g2cmds, "host-bound Cmd count %ld, expected %d + %ld", a.cmds, ref_g1cmds, g2cmds);
    CHECK(b.cmds == g2cmds && b.foreign == g2cmds, "G1-bound: %ld cmds (%ld foreign), expected %ld foreign G2 cmds", b.cmds, b.foreign, g2cmds);
    CHECK(c.cmds == ref_g1cmds && c.foreign == ref_g1cmds, "G2-bound: %ld cmds (%ld foreign), expected %d", c.cmds, c.foreign, ref_g1cmds);
    // G2's input kinds were spliced to host (plain Menu_Off) and G1 (private 0xF5) exactly once each
    int mo_h = 0, mo_g1 = 0, sp_h = 0, sp_g1 = 0, re_h = 0, re_g1 = 0;
    for (int i = 0; i < nrx; i++) { mo_h += rx[i].p[0] == K_MENU_OFF; sp_h += rx[i].p[0] == K_SPEED; re_h += rx[i].p[0] == K_RESUME; CHECK(rx[i].p[0] != K_FOREIGN_MENU_OFF && rx[i].p[0] != K_ORIGIN, "private kind in host-bound stream"); }
    for (int i = 0; i < ntx; i++) { mo_g1 += tx[i].p[0] == K_FOREIGN_MENU_OFF; sp_g1 += tx[i].p[0] == K_SPEED; re_g1 += tx[i].p[0] == K_RESUME; CHECK(tx[i].p[0] != K_MENU_OFF, "plain Menu_Off from G2 leaked to G1"); }
    if (inject) CHECK(mo_h == 1 && mo_g1 == 1 && sp_h == 1 && sp_g1 == 1 && re_h == 1 && re_g1 == 1, "spliced kinds host(mo,sp,re)=%d,%d,%d g1=%d,%d,%d", mo_h, sp_h, re_h, mo_g1, sp_g1, re_g1);
    // the last merged seals never exceed min(G1 A, G2 A) and G2 is released with Start first
    CHECK(a.lastA <= RL->gA[1] && a.lastA <= RL->gA[2], "merged seal A=%lld exceeds gA[1]=%lld / gA[2]=%lld", (long long)a.lastA, (long long)RL->gA[1], (long long)RL->gA[2]);
    CHECK(a.lastA >= (RL->gA[1] < RL->gA[2] ? RL->gA[1] : RL->gA[2]) - 1, "merged seal A=%lld lags min(gA[1],gA[2])=%lld", (long long)a.lastA, (long long)(RL->gA[1] < RL->gA[2] ? RL->gA[1] : RL->gA[2]));
    int st = -1, ph = -1; for (int i = 0; i < ng2; i++) { if (g2[i].p[0] == K_START && st < 0) st = i; if (g2[i].p[0] == K_PLAN) ph = i; }
    CHECK(st > ph && st >= 0, "G2 stream: Start at %d, last Plan at %d", st, ph);
    CHECK(RL->mismatch == 0 && RL->mismatch_g1 == 0, "hash mismatch g2=%ld g1=%ld", RL->mismatch, RL->mismatch_g1);
    CHECK(RL->match_g1 >= 50 && RL->match >= 50, "hash matches g1=%ld g2=%ld", RL->match_g1, RL->match);
    CHECK(!RL->reject[2], "G2 rejected");
    if (rc == 0 && sm == 0 && rb == 0 && inject) printf("  merged capture: host-bound frames %d (cmds %ld, seals %ld), G1-bound %d (cmds %ld foreign %ld), G2-bound %d; hash matches g1=%ld g2=%ld; final merged A=%lld (gA[1]=%lld gA[2]=%lld)\n",
        nrx, a.cmds, a.seals, ntx, b.cmds, b.foreign, ng2, RL->match_g1, RL->match, (long long)a.lastA, (long long)RL->gA[1], (long long)RL->gA[2]);
    free_frs(rx, nrx); free_frs(tx, ntx); free_frs(g2, ng2); free_frs(rr, nrr); free_frs(rs, nrs);
}

