// included by test.c: randomized three-machine battles (sort-key consistency), transitions, hook corner cases, GRx
#include <stdlib.h>
#include "../mod/pool3.h"
static int G_P3, G_P3_MUTANT;                       // stage 5: attribution mode of the random battles (0 = stage 4 tags)
static int deploy_of(uint32_t id) { return ((id * 2654435761u) >> 7) % 3 != 0; }   // which synthetic commands count as Deploy (op 0)
static long compare_orders_p3(long *groups, long *viol);
static void t_pool3(void);
static void t_plan3(void);
static void t_bar7(void);

// ------------------------------------------------------------------ machine views for the same-tick ordering test
typedef struct { int64_t tick; int side; uint32_t key; uint32_t naive; uint32_t id; int dep, org; } Ent;
static Ent ents[3][8192]; static int nent[3];
static int ent_cmp(const void *a, const void *b) {
    const Ent *x = (const Ent *)a, *y = (const Ent *)b;
    if (x->tick != y->tick) return x->tick < y->tick ? -1 : 1;
    if (x->side != y->side) return x->side < y->side ? -1 : 1;
    if (x->key != y->key) return x->key < y->key ? -1 : 1;
    return 0;
}
static int ent_cmp_naive(const void *a, const void *b) {
    const Ent *x = (const Ent *)a, *y = (const Ent *)b;
    if (x->tick != y->tick) return x->tick < y->tick ? -1 : 1;
    if (x->side != y->side) return x->side < y->side ? -1 : 1;
    if (x->naive != y->naive) return x->naive < y->naive ? -1 : 1;
    return 0;
}
static void add_ent(int m, int64_t tick, int side, uint32_t key, uint32_t naive, uint32_t id) {
    if (nent[m] >= 8192) return; Ent *e = &ents[m][nent[m]++]; e->tick = tick; e->side = side; e->key = key; e->naive = naive; e->id = id; e->dep = deploy_of(id); e->org = id >= 0x20000 ? 2 : id >= 0x10000 ? 1 : 0;
}
// what a guest machine does with the bytes it receives from its host-side link: GRx + foreign lookup, exactly as the hooks do
static void guest_machine_receive(int m, const uint8_t *bytes, size_t len) {
    GRx *x = (GRx *)calloc(1, sizeof *x); FrameAsm out; memset(&out, 0, sizeof out);
    size_t off = 0; uint8_t buf[512];
    while (off < len || x->outq.len > x->opos || x->nact) {
        size_t k = off < len ? (len - off < 700 ? len - off : 700) : 0; if (k) { grx_feed(x, bytes + off, k); off += k; }
        int64_t mt; while (grx_pop_action(x, &mt)) {}
        int r, got = 0;
        while ((r = grx_take(x, buf, (int)sizeof buf)) > 0) {
            fa_feed(&out, buf, (size_t)r); const uint8_t *f; uint32_t n;
            while (fa_next(&out, &f, &n) == 1) {
                if (f[0] != K_CMD) continue;
                int64_t tick = (int64_t)rd64(f + 1); uint32_t seq = rd32(f + 9), id = rd32(f + 17);
                unsigned idx; uint32_t orig;
                if (grx_is_foreign(x, tick, (int32_t)seq, &idx, &orig)) {
                    int ps = G_P3 ? p3_foreign_side(m, (int)idx, deploy_of(id)) : -1;
                    if (G_P3 && G_P3_MUTANT && m == 1 && ps == 2) ps = 0;                    // control: a wrong attribution must be detected
                    add_ent(m, tick, ps >= 0 ? ps : 1, canon_key(idx, orig), seq, id);
                }
                else add_ent(m, tick, 0, seq, seq, id);
            }
            got = 1;
        }
        if (!got && off >= len) break;
    }
    rb_free(&x->in.b); rb_free(&x->outq); rb_free(&out.b); free(x);
}
static void host_machine_receive(void) {
    Fr *v; int n; parse_all(SM.game_rx.p, SM.game_rx.len, &v, &n);
    for (int i = 0; i < n; i++) if (v[i].p[0] == K_CMD) {
        int64_t tick = (int64_t)rd64(v[i].p + 1); uint32_t mseq = rd32(v[i].p + 9), id = rd32(v[i].p + 17); unsigned g = 1; uint32_t o = mseq;
        if (!relay_origin_lookup(RL, tick, mseq, &g, &o)) { CHECK(0, "host: no origin map entry for merged seq %u", mseq); }
        add_ent(0, tick, 1, canon_key(g, o), mseq, id);
    }
    free_frs(v, n);
}
static long compare_orders(int naive, long *groups) {     // returns number of tick groups whose command order differs between machines
    for (int m = 0; m < 3; m++) qsort(ents[m], nent[m], sizeof(Ent), naive ? ent_cmp_naive : ent_cmp);
    long bad = 0, g = 0;
    if (nent[0] != nent[1] || nent[0] != nent[2]) { CHECK(0, "machines hold different command counts: %d %d %d", nent[0], nent[1], nent[2]); return 1; }
    int i = 0;
    while (i < nent[0]) {
        int j = i; while (j < nent[0] && ents[0][j].tick == ents[0][i].tick) j++;
        int diff = 0; for (int k = i; k < j; k++) if (ents[0][k].id != ents[1][k].id || ents[0][k].id != ents[2][k].id) diff = 1;
        for (int k = i; k < j; k++) if (ents[1][k].tick != ents[0][k].tick || ents[2][k].tick != ents[0][k].tick) diff = 1;
        if (j - i > 1) g++;
        bad += diff; i = j;
    }
    *groups = g; return bad;
}

// ------------------------------------------------------------------ random three-machine battle
typedef struct { long cmds; long same_tick_groups; long bad_patched, bad_naive; } BattleStat;
static void send_in_pieces(const uint8_t *b, size_t n) { size_t off = 0; while (off < n) { size_t k = 1 + rnd() % (n - off > 40 ? 40 : n - off); sim_game_send(b + off, k); off += k; } }
static void handshake_and_start(int fmode) {
    RBuf o; memset(&o, 0, sizeof o);
    uint8_t hello[22]; memset(hello, 1, sizeof hello); hello[0] = K_HELLO; put_frame(&o, hello, 22);
    mk_blob(&o, K_WHERE, 65); mk_blob(&o, K_RULES, 5); mk_blob(&o, K_PLAN, 266);
    sim_game_send(o.p, o.len); rb_free(&o);
    sim_g2_feed(G2_HELLO, sizeof G2_HELLO, fmode);
    CHECK(RL->joined[2], "G2 not joined (synthetic)");
    mk_start(&o); sim_game_send(o.p, o.len); rb_free(&o);
    sim_drain();
}
static BattleStat run_random_battle(uint64_t seed, int steps, int rc, int sm, int rb, int fmode, int g2_active) {
    sim_setup(rc, sm, rb, 1, seed); memset(nent, 0, sizeof nent);
    handshake_and_start(fmode);
    CHECK(RL->merge && RL->rx_eng && RL->tx_eng, "random battle: not engaged after Start (merge=%d rx=%d tx=%d)", RL->merge, RL->rx_eng, RL->tx_eng);
    int64_t sealA[3] = { 5, 5, 5 }; uint32_t seq[3] = { 0, 0, 0 }, ids = 1; BattleStat bs; memset(&bs, 0, sizeof bs);
    for (int s = 0; s < steps + 3; s++) {
        int p = s >= steps ? s - steps : (int)(rnd() % 3); if (!g2_active && p == 2) p = 1 - (int)(rnd() % 2);
        if (s >= steps && !g2_active && p == 2) continue;
        RBuf o; memset(&o, 0, sizeof o);
        int64_t minseal = sealA[0] < sealA[1] ? sealA[0] : sealA[1]; if (sealA[2] < minseal && g2_active) minseal = sealA[2];
        int ncmd = s >= steps ? 0 : (int)(rnd() % 3 == 0) + (int)(rnd() % 5 == 0);
        for (int c = 0; c < ncmd; c++) {
            int64_t tick = minseal + 2 + (int64_t)(rnd() % 2); if (tick <= sealA[p]) tick = sealA[p] + 1;
            uint32_t id = ids++; if (p == 2) id += 0x20000; else if (p == 1) id += 0x10000; mk_cmd(&o, tick, seq[p], id);
            if (p == 0) add_ent(0, tick, 0, seq[0], seq[0], id);
            else add_ent(p, tick, 1, canon_key((unsigned)p, seq[p]), seq[p], id);
            seq[p]++; bs.cmds++;
        }
        sealA[p]++; mk_seal(&o, sealA[p], sealA[p] - 6);
        if (p == 0) send_in_pieces(o.p, o.len);
        else if (p == 1) rb_add(&SM.kin, o.p, o.len);
        else sim_g2_feed(o.p, o.len, fmode);
        rb_free(&o);
        if (rnd() % 3 == 0) sim_drain();
        if (rnd() % 4 == 0) sim_flush();
    }
    for (int k = 0; k < 6; k++) { sim_drain(); sim_flush(); }
    // views of the three machines
    host_machine_receive();
    guest_machine_receive(1, SM.kout.p, SM.kout.len);
    if (g2_active) guest_machine_receive(2, SM.g2out.p, SM.g2out.len);
    Fr *rx, *tx, *g2; int nrx, ntx, ng2;
    CHECK(parse_all(SM.game_rx.p, SM.game_rx.len, &rx, &nrx), "random: host-bound stream not whole frames");
    CHECK(parse_all(SM.kout.p, SM.kout.len, &tx, &ntx), "random: G1-bound stream not whole frames");
    CHECK(parse_all(SM.g2out.p, SM.g2out.len, &g2, &ng2), "random: G2-bound stream not whole frames");
    StreamStat a, b, c; check_stream("host-bound", rx, nrx, 0, &a); check_stream("G1-bound", tx, ntx, 1, &b); check_stream("G2-bound", g2, ng2, 1, &c);
    if (g2_active) {
        CHECK(a.cmds == bs.cmds - (long)seq[0], "host-bound cmds %ld, expected G1+G2 cmds %ld", a.cmds, bs.cmds - (long)seq[0]);
        long hostn = 0, g1n = 0, g2n = 0; for (int i = 0; i < nent[0]; i++) { if (ents[0][i].side == 0) hostn++; }
        (void)g1n; (void)g2n;
        CHECK(b.cmds == bs.cmds - 0 - (long)(seq[1]), "G1-bound cmds %ld, expected host+G2 cmds %ld", b.cmds, bs.cmds - (long)seq[1]);
        CHECK(c.cmds == bs.cmds - (long)seq[2], "G2-bound cmds %ld, expected host+G1 cmds %ld", c.cmds, bs.cmds - (long)seq[2]);
        (void)hostn;
    }
    free_frs(rx, nrx); free_frs(tx, ntx); free_frs(g2, ng2);
    if (g2_active) {
        long g = 0, viol = 0;
        if (G_P3) { bs.bad_patched = compare_orders_p3(&g, &viol); bs.same_tick_groups = g; bs.bad_naive = viol; }
        else { bs.bad_patched = compare_orders(0, &g); bs.same_tick_groups = g; bs.bad_naive = compare_orders(1, &g); }
    }
    return bs;
}

// ------------------------------------------------------------------ transitions
static int tail_equals(const RBuf *got, size_t from, const RBuf *want) { return got->len - from == want->len && !memcmp(got->p + from, want->p, want->len); }
static void t_transitions(void) {
    // A: G2 never acts, disconnects mid-battle -> both paths return to passthrough at a frame boundary, tails byte-identical
    sim_setup(0, 0, 0, 1, 99); handshake_and_start(0);
    int64_t sA[3] = { 5, 5, 5 };
    for (int i = 0; i < 40; i++) {
        RBuf o; memset(&o, 0, sizeof o); mk_seal(&o, ++sA[0], sA[0] - 6); sim_game_send(o.p, o.len); rb_free(&o);
        mk_seal(&o, ++sA[1], sA[1] - 6); if (i == 10) mk_cmd(&o, sA[1] + 3, 0, 0x10001); rb_add(&SM.kin, o.p, o.len); rb_free(&o);
        mk_seal(&o, ++sA[2], sA[2] - 6); sim_g2_feed(o.p, o.len, 1); rb_free(&o);
        sim_drain();
    }
    CHECK(RL->rx_eng && RL->tx_eng && RL->live[2], "A: not engaged before the disconnect");
    relay_g2_reset(RL);                      // what the worker does when S2 dies
    RBuf o; memset(&o, 0, sizeof o);
    mk_seal(&o, ++sA[0], sA[0] - 6); sim_game_send(o.p, o.len); rb_free(&o);
    mk_seal(&o, ++sA[1], sA[1] - 6); rb_add(&SM.kin, o.p, o.len); rb_free(&o); sim_drain();
    CHECK(!RL->rx_eng && !RL->tx_eng, "A: paths did not return to passthrough after G2 left with equal seq counters (rx=%d tx=%d)", RL->rx_eng, RL->tx_eng);
    size_t rx0 = SM.game_rx.len, tx0 = SM.kout.len; RBuf wantrx, wanttx; memset(&wantrx, 0, sizeof wantrx); memset(&wanttx, 0, sizeof wanttx);
    for (int i = 0; i < 20; i++) {
        RBuf x; memset(&x, 0, sizeof x);
        mk_seal(&x, ++sA[0], sA[0] - 6); if (i == 4) mk_cmd(&x, sA[0] + 5, 0, 0x555); rb_add(&wanttx, x.p, x.len);     // host Cmd seq 0 (host never sent one before)
        sim_game_send(x.p, x.len); rb_free(&x);
        mk_seal(&x, ++sA[1], sA[1] - 6); if (i == 6) mk_cmd(&x, sA[1] + 5, 1, 0x666); rb_add(&wantrx, x.p, x.len); rb_add(&SM.kin, x.p, x.len); rb_free(&x);
        sim_drain();
    }
    CHECK(tail_equals(&SM.game_rx, rx0, &wantrx), "A: host-bound tail after disconnect is not byte-identical to G1's bytes");
    CHECK(tail_equals(&SM.kout, tx0, &wanttx), "A: G1-bound tail after disconnect is not byte-identical to the host's bytes");
    rb_free(&wantrx); rb_free(&wanttx);

    // B: G2 acted (seq counters now differ) -> disconnect keeps renumbering (consecutive seqs), next Start without G2 -> passthrough, seq reset
    sim_setup(0, 0, 0, 1, 100); memset(nent, 0, sizeof nent); handshake_and_start(0);
    sA[0] = sA[1] = sA[2] = 5; uint32_t g2s = 0, g1s = 0, hs = 0;
    for (int i = 0; i < 30; i++) {
        RBuf x; memset(&x, 0, sizeof x);
        if (i % 7 == 3) mk_cmd(&x, sA[0] + 2, hs++, 0x100 + i); mk_seal(&x, ++sA[0], sA[0] - 6); send_in_pieces(x.p, x.len); rb_free(&x);
        if (i % 5 == 1) mk_cmd(&x, sA[1] + 2, g1s++, 0x10000 + i); mk_seal(&x, ++sA[1], sA[1] - 6); rb_add(&SM.kin, x.p, x.len); rb_free(&x);
        if (i % 4 == 2) mk_cmd(&x, sA[2] + 2, g2s++, 0x20000 + i); mk_seal(&x, ++sA[2], sA[2] - 6); sim_g2_feed(x.p, x.len, 3); rb_free(&x);
        sim_drain();
    }
    relay_g2_reset(RL);
    for (int i = 0; i < 30; i++) {
        RBuf x; memset(&x, 0, sizeof x);
        if (i % 7 == 3) mk_cmd(&x, sA[0] + 2, hs++, 0x300 + i); mk_seal(&x, ++sA[0], sA[0] - 6); send_in_pieces(x.p, x.len); rb_free(&x);
        if (i % 5 == 1) mk_cmd(&x, sA[1] + 2, g1s++, 0x10100 + i); mk_seal(&x, ++sA[1], sA[1] - 6); rb_add(&SM.kin, x.p, x.len); rb_free(&x);
        sim_drain();
    }
    CHECK(RL->rx_eng && RL->tx_eng && !RL->live[2], "B: paths should stay engaged (renumbering offset) after G2 left (rx=%d tx=%d)", RL->rx_eng, RL->tx_eng);
    { Fr *rx, *tx; int nrx, ntx; parse_all(SM.game_rx.p, SM.game_rx.len, &rx, &nrx); parse_all(SM.kout.p, SM.kout.len, &tx, &ntx);
      StreamStat a, b; check_stream("B host-bound", rx, nrx, 0, &a); check_stream("B G1-bound", tx, ntx, 1, &b);
      CHECK(a.cmds == (long)(g1s + g2s) && b.cmds == (long)(hs + g2s), "B: cmd counts after disconnect host-bound %ld/%u G1-bound %ld/%u", a.cmds, g1s + g2s, b.cmds, hs + g2s);
      // after the disconnect the seals are no longer capped by G2's stale A
      CHECK(a.lastA == RL->gA[1] && b.lastA == RL->hostA, "B: seals still gated by G2 after it left: host-bound A=%lld gA[1]=%lld, G1-bound A=%lld hostA=%lld", (long long)a.lastA, (long long)RL->gA[1], (long long)b.lastA, (long long)RL->hostA);
      free_frs(rx, nrx); free_frs(tx, ntx); }
    // new battle without G2: Start resets everything and the paths return to passthrough
    { RBuf x; memset(&x, 0, sizeof x); mk_start(&x); sim_game_send(x.p, x.len); rb_free(&x); sim_drain(); }
    CHECK(!RL->merge, "B: merge still on after a Start without G2");
    CHECK(!RL->rx_eng && !RL->tx_eng, "B: paths still engaged after the Start without G2 (rx=%d tx=%d)", RL->rx_eng, RL->tx_eng);
    size_t rx1 = SM.game_rx.len, tx1 = SM.kout.len; RBuf wr, wt; memset(&wr, 0, sizeof wr); memset(&wt, 0, sizeof wt);
    { RBuf x; memset(&x, 0, sizeof x); mk_cmd(&x, 40, 0, 0x777); mk_seal(&x, 45, 39); rb_add(&wr, x.p, x.len); rb_add(&SM.kin, x.p, x.len); rb_free(&x);
      mk_cmd(&x, 41, 0, 0x778); mk_seal(&x, 46, 40); rb_add(&wt, x.p, x.len); sim_game_send(x.p, x.len); rb_free(&x); sim_drain(); }
    CHECK(tail_equals(&SM.game_rx, rx1, &wr), "B: after the Start the host-bound bytes are not the raw G1 bytes");
    CHECK(tail_equals(&SM.kout, tx1, &wt), "B: after the Start the G1-bound bytes are not the raw host bytes");
    rb_free(&wr); rb_free(&wt);
    // C: second battle with G2 still in: all counters restart at 0 on every path
    sim_setup(0, 0, 0, 1, 102); handshake_and_start(0);
    for (int battle = 0; battle < 2; battle++) {
        sA[0] = sA[1] = sA[2] = 5; hs = g1s = g2s = 0;
        size_t rxm = SM.game_rx.len, txm = SM.kout.len, g2m = SM.g2out.len;
        for (int i = 0; i < 40; i++) {
            RBuf x; memset(&x, 0, sizeof x);
            if (i % 6 == 2) mk_cmd(&x, sA[0] + 2, hs++, 0x100 + i); mk_seal(&x, ++sA[0], sA[0] - 6); send_in_pieces(x.p, x.len); rb_free(&x);
            if (i % 5 == 1) mk_cmd(&x, sA[1] + 2, g1s++, 0x10000 + i); mk_seal(&x, ++sA[1], sA[1] - 6); rb_add(&SM.kin, x.p, x.len); rb_free(&x);
            if (i % 4 == 2) mk_cmd(&x, sA[2] + 2, g2s++, 0x20000 + i); mk_seal(&x, ++sA[2], sA[2] - 6); sim_g2_feed(x.p, x.len, 3); rb_free(&x);
            sim_drain();
        }
        Fr *rx, *tx, *g2; int nrx, ntx, ng2; StreamStat a, b, c;
        CHECK(parse_all(SM.game_rx.p + rxm, SM.game_rx.len - rxm, &rx, &nrx), "C: host-bound tail not whole frames");
        parse_all(SM.kout.p + txm, SM.kout.len - txm, &tx, &ntx); parse_all(SM.g2out.p + g2m, SM.g2out.len - g2m, &g2, &ng2);
        check_stream(battle ? "C2 host-bound" : "C1 host-bound", rx, nrx, 0, &a); check_stream(battle ? "C2 G1-bound" : "C1 G1-bound", tx, ntx, 1, &b); check_stream("C G2-bound", g2, ng2, 1, &c);
        CHECK(a.cmds == (long)(g1s + g2s) && b.cmds == (long)(hs + g2s) && c.cmds == (long)(hs + g1s), "C battle %d: cmd counts %ld/%ld/%ld expected %u/%u/%u", battle, a.cmds, b.cmds, c.cmds, g1s + g2s, hs + g2s, hs + g1s);
        free_frs(rx, nrx); free_frs(tx, ntx); free_frs(g2, ng2);
        if (battle == 0) { RBuf x; memset(&x, 0, sizeof x); mk_start(&x); sim_game_send(x.p, x.len); rb_free(&x); sim_drain();
            CHECK(RL->merge && RL->rx_eng && RL->tx_eng && RL->live[2], "C: second Start with G2 present must keep the merge engaged"); }
    }
    printf("T4 transitions done\n");
}

// ------------------------------------------------------------------ hook corner cases
static void t_corner(void) {
    // engaged, kernel empty, a G2 frame must be handed to the game (a real recv would return WSAEWOULDBLOCK)
    sim_setup(0, 0, 0, 1, 5); handshake_and_start(0);
    RBuf x; memset(&x, 0, sizeof x); mk_seal(&x, 6, 0); rb_add(&SM.kin, x.p, x.len); rb_free(&x); sim_drain();
    mk_seal(&x, 6, 0); sim_g2_feed(x.p, x.len, 0); rb_free(&x);
    mk_cmd(&x, 9, 0, 0x2A); sim_g2_feed(x.p, x.len, 0); rb_free(&x);
    CHECK(SM.kin.len == SM.kin_pos, "kernel queue not empty");
    size_t before = SM.game_rx.len; int err; int r = hio_recv(&HI, gbuf, 16384, &err);
    CHECK(r > 0, "WB case: recv returned %d (err %d) instead of the spliced G2 frame", r, err);
    if (r > 0) rb_add(&SM.game_rx, gbuf, (size_t)r);
    Fr *v; int n; parse_all(SM.game_rx.p + before, SM.game_rx.len - before, &v, &n);
    CHECK(n >= 1 && v[n - 1].p[0] == K_CMD, "WB case: spliced bytes are not the G2 Cmd (n=%d)", n); free_frs(v, n);
    // caller buffer of 3 bytes: the frame comes out in pieces, never more than asked
    mk_cmd(&x, 11, 0, 0x2B); sim_g2_feed(x.p, x.len, 0); size_t fl = x.len; rb_free(&x); before = SM.game_rx.len; int calls = 0, tot = 0;
    for (;;) { r = hio_recv(&HI, gbuf, 3, &err); if (r <= 0) break; CHECK(r <= 3, "3-byte buffer overrun %d", r); tot += r; calls++; rb_add(&SM.game_rx, gbuf, (size_t)r); }
    CHECK(tot >= (int)fl && calls >= (int)fl / 3, "3-byte buffer: %d bytes in %d calls (frame %zu)", tot, calls, fl);
    // partial G1 frame in flight + G2 frame spliced: game must get whole frames only
    sim_setup(0, 0, 0, 1, 6); handshake_and_start(0);
    mk_cmd(&x, 20, 0, 0x11); size_t half = x.len / 2; rb_add(&SM.kin, x.p, half); sim_drain();
    RBuf y; memset(&y, 0, sizeof y); mk_seal(&y, 6, 0); sim_g2_feed(y.p, y.len, 0); rb_free(&y);
    mk_cmd(&y, 21, 0, 0x22); sim_g2_feed(y.p, y.len, 0); rb_free(&y); sim_drain();
    rb_add(&SM.kin, x.p + half, x.len - half); sim_drain(); rb_free(&x);
    { Fr *w; int m; CHECK(parse_all(SM.game_rx.p, SM.game_rx.len, &w, &m), "partial carry-over: stream not whole frames");
      int idx_g1 = -1, idx_g2 = -1; for (int i = 0; i < m; i++) if (w[i].p[0] == K_CMD) { uint32_t id = rd32(w[i].p + 17); if (id == 0x11) idx_g1 = i; if (id == 0x22) idx_g2 = i; }
      CHECK(idx_g1 >= 0 && idx_g2 >= 0 && idx_g2 < idx_g1, "partial carry-over: G2 frame must precede the still-incomplete G1 frame (g1 at %d, g2 at %d)", idx_g1, idx_g2);
      if (idx_g1 >= 0 && idx_g2 >= 0) CHECK(rd32(w[idx_g1].p + 9) == 1 && rd32(w[idx_g2].p + 9) == 0, "carry-over seq numbers %u %u", rd32(w[idx_g1].p + 9), rd32(w[idx_g2].p + 9));
      free_frs(w, m); }
    // EOF with queued data: data first, then 0
    sim_setup(0, 0, 0, 1, 7); handshake_and_start(0);
    mk_seal(&x, 6, 0); rb_add(&SM.kin, x.p, x.len); rb_free(&x); sim_drain();
    mk_seal(&x, 6, 0); sim_g2_feed(x.p, x.len, 0); rb_free(&x); mk_cmd(&x, 9, 0, 1); sim_g2_feed(x.p, x.len, 0); rb_free(&x);
    SM.recv_eof = 1; before = SM.game_rx.len; int got0 = 0;
    for (int i = 0; i < 100; i++) { r = hio_recv(&HI, gbuf, 16384, &err); if (r > 0) rb_add(&SM.game_rx, gbuf, (size_t)r); else if (r == 0) { got0 = 1; break; } else break; }
    CHECK(got0 && SM.game_rx.len > before, "EOF: queued G2 bytes must be delivered before EOF (got0=%d, bytes=%zu)", got0, SM.game_rx.len - before);
    r = hio_recv(&HI, gbuf, 16384, &err); CHECK(r == 0, "EOF must be sticky (%d)", r);
    // send path: always told the full length; G2-origin frame reaches S1 although the game does not send; partial real sends drained later
    sim_setup(0, 3, 0, 1, 8); handshake_and_start(0);
    { RBuf z; memset(&z, 0, sizeof z); for (int i = 0; i < 50; i++) { mk_seal(&z, 6 + i, i); mk_hash(&z, 30 * i, 0xabc0 + i); }
      size_t off = 0; while (off < z.len) { size_t k = 1 + rnd() % 200; if (k > z.len - off) k = z.len - off; int e; int rr = hio_send(&HI, (const char *)z.p + off, (int)k, &e); CHECK(rr == (int)k, "engaged send told %d of %zu", rr, k); off += k; }
      rb_free(&z); }
    size_t pending = HI.txq.len - HI.txpos; CHECK(pending > 0 || SM.kout.len > 0, "send path produced nothing");
    sim_flush(); CHECK(HI.txq.len == HI.txpos, "out-queue not drained after flushes");
    size_t kb = SM.kout.len; mk_seal(&x, 6, 0); sim_g2_feed(x.p, x.len, 0); rb_free(&x); mk_cmd(&x, 100, 0, 0x33); sim_g2_feed(x.p, x.len, 0); rb_free(&x);   // mod 21.1: tick 100 (was 1000): the host sealed up to tick 55 and an extra guest's Cmd may be at most GX_AHEAD_MAX ticks beyond that
    SM.send_mode = 0; for (int i = 0; i < 3 && HI.txq.len > HI.txpos; i++) hio_flush_tx(&HI);
    { Fr *w; int m; parse_all(SM.kout.p + kb, SM.kout.len - kb, &w, &m); int found = 0; for (int i = 0; i < m; i++) if (w[i].p[0] == K_CMD && (rd32(w[i].p + 9) & FOREIGN_BIT)) found = 1;
      CHECK(found, "G2-origin Cmd did not reach S1 without a game send"); free_frs(w, m); }
    // back-pressure and hard errors
    sim_setup(0, 0, 0, 1, 9); handshake_and_start(0); SM.send_mode = 4; size_t base4 = SM.kout.len;
    { uint8_t ping[13] = { 9, 0, 0, 0, K_PING, 1, 2, 3, 4, 5, 6, 7, 8 }; size_t acc = 0; int wb = 0;
      for (int i = 0; i < 3000000 && !wb; i++) { int e; int rr = hio_send(&HI, (const char *)ping, 13, &e); if (rr == 13) acc += 13; else { CHECK(rr == -1 && e == HIO_WOULDBLOCK, "backpressure result %d/%d", rr, e); wb = 1; } }
      CHECK(wb && acc >= (8u << 20) && acc < (9u << 20), "backpressure after %zu bytes", acc);
      SM.send_mode = 0; sim_flush(); CHECK(SM.kout.len - base4 == acc, "queued bytes lost: %zu vs %zu", SM.kout.len, acc);
      int e; int rr = hio_send(&HI, (const char *)ping, 13, &e); CHECK(rr == 13, "send after drain %d", rr); }
    printf("T5/T6 hook corner cases done\n");
}

// ------------------------------------------------------------------ guest rx (GRx) tests: both guests
static void t_grx(void) {
    for (int mode = 0; mode < 4; mode++) {
        GRx *x = (GRx *)calloc(1, sizeof *x); RBuf s; memset(&s, 0, sizeof s);
        uint8_t fr[40];
        { memset(fr, 0, sizeof fr); fr[0] = K_CMD; wr64(fr + 1, 5); wr32(fr + 9, 0); wr32(fr + 13, 1); fr[17] = 0xAA; put_frame(&s, fr, 18); }                      // host Cmd tick5 seq0
        { uint8_t o[6] = { K_ORIGIN, 2 }; wr32(o + 2, 77); put_frame(&s, o, 6); }
        { memset(fr, 0, sizeof fr); fr[0] = K_CMD; wr64(fr + 1, 9); wr32(fr + 9, 1 | FOREIGN_BIT); wr32(fr + 13, 1); fr[17] = 0xBB; put_frame(&s, fr, 18); }          // foreign tick9 seq1 from g2 orig 77
        mk_start(&s);
        { uint8_t o[6] = { K_ORIGIN, 1 }; wr32(o + 2, 5); put_frame(&s, o, 6); }
        { memset(fr, 0, sizeof fr); fr[0] = K_CMD; wr64(fr + 1, 9); wr32(fr + 9, 1 | FOREIGN_BIT); wr32(fr + 13, 1); fr[17] = 0xCC; put_frame(&s, fr, 18); }          // new battle
        uint8_t got[600]; int gn = 0; size_t off = 0;
        SM.rng = 1234 + mode;
        for (;;) {
            size_t k = off < s.len ? (mode == 0 ? s.len - off : mode == 1 ? 1 : mode == 2 ? (s.len - off > 3 ? 3 : s.len - off) : 1 + rnd() % 7) : 0; if (k > s.len - off) k = s.len - off;
            if (k) { grx_feed(x, s.p + off, k); off += k; }
            int r = grx_take(x, got + gn, 2 + mode); if (r > 0) gn += r; else if (off >= s.len) break;
        }
        CHECK((size_t)gn == s.len - 20, "GRx mode %d delivered %d of %zu (two ORIGIN frames stripped: -20)", mode, gn, s.len);
        FrameAsm a; memset(&a, 0, sizeof a); fa_feed(&a, got, gn); const uint8_t *f; uint32_t n; int nf = 0;
        while (fa_next(&a, &f, &n) == 1) { nf++; CHECK(f[0] != K_ORIGIN, "ORIGIN leaked"); if (f[0] == K_CMD) CHECK(!(rd32(f + 9) & FOREIGN_BIT), "bit31 still set"); }
        CHECK(nf == 4, "GRx frames delivered %d", nf);
        unsigned idx = 9; uint32_t orig = 0;
        CHECK(grx_is_foreign(x, 9, 1, &idx, &orig) == 1 && idx == 1 && orig == 5, "mode %d: foreign (9,1) -> g%u orig %u (the second battle's mark must win after the Start clear)", mode, idx, orig);
        CHECK(grx_is_foreign(x, 9, 1, &idx, &orig) == 0, "foreign consumed twice");
        CHECK(grx_is_foreign(x, 5, 0, &idx, &orig) == 0, "host cmd wrongly foreign");
        rb_free(&s); rb_free(&x->in.b); rb_free(&x->outq); free(x);
    }
    // origin of the first battle's foreign cmd is delivered before the Start clears it: simulate the guest consuming it right away
    { GRx *x = (GRx *)calloc(1, sizeof *x); RBuf s; memset(&s, 0, sizeof s); uint8_t fr[40];
      { uint8_t o[6] = { K_ORIGIN, 2 }; wr32(o + 2, 77); put_frame(&s, o, 6); }
      memset(fr, 0, sizeof fr); fr[0] = K_CMD; wr64(fr + 1, 9); wr32(fr + 9, 1 | FOREIGN_BIT); wr32(fr + 13, 1); put_frame(&s, fr, 18);
      grx_feed(x, s.p, s.len); unsigned idx = 0; uint32_t orig = 0;
      CHECK(grx_is_foreign(x, 9, 1, &idx, &orig) && idx == 2 && orig == 77, "origin lookup g%u/%u", idx, orig); free(x); rb_free(&s); }
    // Menu_Off private kind: stripped, release action deferred until earlier frames were handed over
    for (int mode = 0; mode < 4; mode++) {
        GRx *x = (GRx *)calloc(1, sizeof *x); RBuf s; memset(&s, 0, sizeof s); uint8_t fr[40];
        memset(fr, 0, sizeof fr); fr[0] = K_CMD; wr64(fr + 1, 5); wr32(fr + 9, 0); wr32(fr + 13, 1); fr[17] = 2; put_frame(&s, fr, 18);
        mk_simple(&s, K_FOREIGN_MENU_OFF, 0x35a); mk_simple(&s, K_RESUME, 9);
        uint8_t got[200]; int gn = 0; size_t off = 0; int64_t mt = -1; int fired_at = -1; SM.rng = 99 + mode;
        for (int it = 0; it < 1000 && (off < s.len || x->outq.len > x->opos || gn == 0); it++) {
            int64_t t2; if (grx_pop_action(x, &t2)) { mt = t2; fired_at = gn; }
            size_t k = off < s.len ? (mode == 0 ? s.len - off : mode == 1 ? 1 : mode == 2 ? (s.len - off > 3 ? 3 : s.len - off) : 1 + rnd() % 7) : 0; if (k > s.len - off) k = s.len - off;
            if (k) { grx_feed(x, s.p + off, k); off += k; }
            int r = grx_take(x, got + gn, 2 + mode); if (r > 0) gn += r;
        }
        { int64_t t2; if (grx_pop_action(x, &t2)) { mt = t2; fired_at = gn; } }
        FrameAsm a; memset(&a, 0, sizeof a); fa_feed(&a, got, gn); const uint8_t *f; uint32_t n; int nf = 0, ok = 1;
        while (fa_next(&a, &f, &n) == 1) { nf++; if (f[0] == K_FOREIGN_MENU_OFF || f[0] == K_MENU_OFF) ok = 0; }
        CHECK(nf == 2 && ok, "mode %d: frames delivered %d (private kind must be stripped)", mode, nf);
        CHECK(mt == 0x35a, "mode %d: release tick %lld", mode, (long long)mt);
        CHECK(fired_at >= 22, "mode %d: release fired before the preceding Cmd frame was delivered (at %d)", mode, fired_at);
        rb_free(&s); free(x);
    }
    printf("T7 guest rx tests done\n");
}

// ------------------------------------------------------------------ stall diagnostics, stale seals, late cmds, no-hooks fallback
static void t_misc(void) {
    // stall: G2's seal is the minimum
    sim_setup(0, 0, 0, 1, 11); handshake_and_start(0);
    RBuf x; memset(&x, 0, sizeof x);
    for (int i = 0; i < 20; i++) { mk_seal(&x, 6 + i, i); sim_game_send(x.p, x.len); rb_free(&x); mk_seal(&x, 6 + i, i); rb_add(&SM.kin, x.p, x.len); rb_free(&x); sim_drain();
        if (i < 5) { mk_seal(&x, 6 + i, i); sim_g2_feed(x.p, x.len, 0); rb_free(&x); } }
    loglen = 0; logbuf[0] = 0; relay_tick(RL, RL->now_ms + 500); CHECK(!strstr(logbuf, "STALL"), "stall logged too early");
    relay_tick(RL, RL->now_ms + 2600);
    CHECK(strstr(logbuf, "STALL host tick=") && strstr(logbuf, "minimum seal is from G2"), "stall line missing/wrong: %s", logbuf);
    loglen = 0; logbuf[0] = 0; relay_tick(RL, RL->now_ms + 3000); CHECK(!strstr(logbuf, "STALL"), "stall log not rate limited");
    // G1 is the slow one
    sim_setup(0, 0, 0, 1, 12); handshake_and_start(0);
    for (int i = 0; i < 20; i++) { mk_seal(&x, 6 + i, i); sim_game_send(x.p, x.len); rb_free(&x); if (i < 4) { mk_seal(&x, 6 + i, i); rb_add(&SM.kin, x.p, x.len); rb_free(&x); } sim_drain(); mk_seal(&x, 6 + i, i); sim_g2_feed(x.p, x.len, 0); rb_free(&x); }
    loglen = 0; logbuf[0] = 0; relay_tick(RL, RL->now_ms + 2600);
    CHECK(strstr(logbuf, "minimum seal is from G1"), "stall should blame G1: %s", logbuf);
    // stale G2 seal ignored, late G2 Cmd dropped
    sim_setup(0, 0, 0, 1, 13); handshake_and_start(0);
    mk_seal(&x, 6, 0); sim_game_send(x.p, x.len); rb_free(&x); mk_seal(&x, 6, 0); rb_add(&SM.kin, x.p, x.len); rb_free(&x); sim_drain();
    mk_seal(&x, 5000, 4990); sim_g2_feed(x.p, x.len, 0); rb_free(&x); CHECK(RL->gA[2] == 0, "stale G2 seal accepted (gA[2]=%lld)", (long long)RL->gA[2]);
    mk_seal(&x, 8, 2); sim_g2_feed(x.p, x.len, 0); rb_free(&x); CHECK(RL->gA[2] == 8, "valid G2 seal rejected");
    size_t n0 = SM.game_rx.len; mk_cmd(&x, 8, 0, 1); sim_g2_feed(x.p, x.len, 0); rb_free(&x); sim_drain();
    CHECK(RL->n_g_dropped == 1 && RL->n_cmd_g[2] == 0 && n0 == n0, "late G2 Cmd (tick <= its own seal) not dropped");
    // no verified hooks -> merge never starts, G2 stays a spectator, paths stay in passthrough, G2 input dropped
    sim_setup(0, 0, 0, 0, 14); handshake_and_start(0);
    CHECK(!RL->merge && !RL->rx_eng && !RL->tx_eng, "merge started although host hooks are not verified");
    mk_seal(&x, 6, 0); sim_g2_feed(x.p, x.len, 0); rb_free(&x); mk_cmd(&x, 9, 0, 1); sim_g2_feed(x.p, x.len, 0); rb_free(&x); sim_drain();
    CHECK(SM.game_rx.len == 0 && RL->n_cmd_g[2] == 0, "G2 input reached the host with merge disabled");
    // G2 hello with no cached host Hello is rejected
    sim_setup(0, 0, 0, 1, 15); sim_g2_feed(G2_HELLO, sizeof G2_HELLO, 0); CHECK(RL->reject[2] && !RL->joined[2], "early G2 not rejected");
    // Start whose following bytes leave a partial frame: the TX path engages only at the next frame boundary, G2 gets nothing before that
    sim_setup(0, 0, 0, 1, 16);
    { RBuf o; memset(&o, 0, sizeof o); uint8_t hello[22]; memset(hello, 1, 22); hello[0] = K_HELLO; put_frame(&o, hello, 22); mk_blob(&o, K_WHERE, 65); mk_blob(&o, K_RULES, 5); mk_blob(&o, K_PLAN, 266); sim_game_send(o.p, o.len); rb_free(&o); }
    sim_g2_feed(G2_HELLO, sizeof G2_HELLO, 0); size_t g2n = SM.g2out.len;
    { RBuf o; memset(&o, 0, sizeof o); mk_start(&o); mk_seal(&o, 6, 0); size_t k = o.len - 5; int e; int rr = hio_send(&HI, (const char *)o.p, (int)k, &e); CHECK(rr == (int)k, "passthrough partial");
      CHECK(RL->merge && !RL->tx_eng && SM.g2out.len == g2n, "engaged inside a partial frame / G2 got frames early (tx=%d, g2 bytes %zu)", RL->tx_eng, SM.g2out.len - g2n);
      rr = hio_send(&HI, (const char *)o.p + k, 5, &e); CHECK(rr == 5 && RL->tx_eng, "tx not engaged at the boundary");
      sim_drain(); CHECK(RL->rx_eng && SM.g2out.len > g2n, "rx/G2 release missing"); rb_free(&o); }
    printf("T8/T9 stall, stale seal, hook-less fallback, boundary engage done\n");
}

static void run_all_tests(void) {
    int n = 0;
    for (int rc = 0; rc < 4; rc++) for (int sm = 0; sm < 4; sm++) for (int rb = 0; rb < 4; rb++) { run_capture_plain(rc, sm, rb); n++; }
    printf("T1 passthrough: %d split/partial-send/buffer patterns over the captured session: RX and TX bytes identical, never engaged\n", n);
    logfile = fopen("relay-test-log.txt", "w");
    run_capture_merged(0, 0, 0, 0, 1);
    fclose(logfile); logfile = NULL;
    int pats[][5] = { {1, 1, 1, 1, 1}, {3, 2, 3, 3, 1}, {2, 3, 2, 0, 1}, {3, 3, 3, 3, 1}, {0, 0, 1, 1, 0} };
    for (unsigned i = 0; i < sizeof pats / sizeof *pats; i++) run_capture_merged(pats[i][0], pats[i][1], pats[i][2], pats[i][3], pats[i][4]);
    printf("T2 merged captured session (host+G1 from the capture, synthetic G2 follower/actor) under 6 split patterns done\n");
    long tot_bad = 0, tot_naive = 0, tot_groups = 0, tot_cmds = 0; int runs = 0;
    for (uint64_t seed = 1; seed <= 300; seed++) {
        int rc = (int)(seed % 4), sm = (int)((seed / 4) % 4), rb = (int)((seed / 16) % 4), fm = (seed % 3) == 0 ? 0 : (seed % 3) == 1 ? 1 : 3;
        BattleStat bs = run_random_battle(seed * 7919, 450, rc, sm, rb, fm, 1);
        tot_bad += bs.bad_patched; tot_naive += bs.bad_naive; tot_groups += bs.same_tick_groups; tot_cmds += bs.cmds; runs++;
        if (fails > 20) break;
    }
    printf("T3 %d random three-machine battles: %ld commands, %ld same-tick groups with >1 command; tick groups ordered differently between machines: canonical keys %ld, naive (unpatched) keys %ld\n", runs, tot_cmds, tot_groups, tot_bad, tot_naive);
    CHECK(tot_bad == 0, "canonical key order differs between machines in %ld tick groups", tot_bad);
    CHECK(tot_naive > 0, "control: the unpatched keys never diverged - the test would not detect a missing patch");
    for (uint64_t seed = 1; seed <= 40; seed++) run_random_battle(seed * 104729, 300, (int)(seed % 4), (int)(seed % 4), (int)(seed % 4), 0, 0);   // G2 joined but silent
    printf("T3b 40 battles with an idle (sealing-only) G2 done\n");
    t_transitions(); t_corner(); t_grx(); t_misc();
    t_pool3();
    t_plan3();
    t_bar7();
}



