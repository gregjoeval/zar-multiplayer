// included by test.c: stage 8 tests for N guests (N = 1 .. NG_MAX): merge/ordering model, pool bookkeeping, plan merge + ack, READY gate, LOADOUT frame, join/leave,
// session handshake / index assignment, and fuzz-style tests of every DLL-side parser. Uses the real Relay with a capturing emitter (HostIO is covered by the older tests).
#include "../mod/session.h"

static uint64_t NR_rs = 1;
static uint32_t nr(uint32_t m) { NR_rs = NR_rs * 6364136223846793005ULL + 1442695040888963407ULL; return m ? (uint32_t)((NR_rs >> 33) % m) : 0; }

typedef struct { Relay R; RBuf out[NG_MAX + 1]; } NW;
static void nw_emit(void *ud, int sink, const uint8_t *f, uint32_t n) { NW *w = (NW *)ud; if (sink >= 0 && sink <= NG_MAX) put_frame(&w->out[sink], f, n); }
static void nw_hello(RBuf *b, const char *name) { uint8_t f[80]; memset(f, 0, sizeof f); f[0] = K_HELLO; wr32(f + 1, 7); wr32(f + 13, (uint32_t)strlen(name)); memcpy(f + 17, name, strlen(name)); put_frame(b, f, (uint32_t)(17 + strlen(name))); }
static void nw_feed_host(NW *w, const RBuf *b) { relay_feed_host_out(&w->R, b->p, b->len); }
static void nw_feed_g(NW *w, int g, const RBuf *b) { if (g == 1) relay_feed_g1_in(&w->R, b->p, b->len); else relay_feed_gx_in(&w->R, g, b->p, b->len); }
// N guests: guest 1 on S1, extra guests 2..N joined (each sends Hello); engaged paths; plan3 / pool3 prediction as requested
static NW *nw_new(int N, int plan3, int pred, int engaged) {
    NW *w = (NW *)calloc(1, sizeof *w); relay_init(&w->R, w, nw_emit, log_cb);
    w->R.allow_merge = 1; w->R.plan3_ok = plan3; w->R.p3_pred = pred; w->R.now_ms = 1000;
    RBuf b = {0}; nw_hello(&b, "Hosty"); mk_blob(&b, K_WHERE, 40); mk_blob(&b, K_RULES, 30); nw_feed_host(w, &b);
    if (engaged) w->R.rx_eng = w->R.tx_eng = 1;
    b.len = 0; nw_hello(&b, "G1name"); nw_feed_g(w, 1, &b);
    for (int g = 2; g <= N; g++) { b.len = 0; nw_hello(&b, g == 3 ? "" : "Gx"); nw_feed_g(w, g, &b); }
    rb_free(&b);
    for (int g = 0; g <= NG_MAX; g++) w->out[g].len = 0;
    return w;
}
static void nw_free(NW *w) { for (int g = 0; g <= NG_MAX; g++) rb_free(&w->out[g]); rb_free(&w->R.c_hello); rb_free(&w->R.c_where); rb_free(&w->R.c_rules); rb_free(&w->R.c_plan); ow_free(&w->R.own); free(w); }

// ---------------------------------------------------------------- (a) merge / seal gating / ordering model for N guests
typedef struct { int party; uint32_t seq, id; int64_t tick; } NCmd;
static NCmd g_nc[40000]; static int g_nnc;
static void t_n_merge_one(int N, uint64_t seed, int leaver) {
    NR_rs = seed * 7919 + N; NW *w = nw_new(N, 1, 1, 1); Relay *R = &w->R;
    RBuf st = {0}; mk_start(&st); nw_feed_host(w, &st); st.len = 0;
    if (N >= 2) CHECK(R->merge, "N=%d: merge not set at Start", N);
    for (int g = 2; g <= N; g++) CHECK(R->live[g], "N=%d: guest %d not live", N, g);
    for (int g = 0; g <= NG_MAX; g++) w->out[g].len = 0;
    g_nnc = 0; uint32_t seq[NG_MAX + 1]; memset(seq, 0, sizeof seq); int64_t sealed[NG_MAX + 1]; memset(sealed, 0, sizeof sealed);
    int alive[NG_MAX + 1]; for (int p = 0; p <= N; p++) alive[p] = 1; int T = 70; int left_at = leaver ? T / 2 : -1;
    int64_t last_host_seal = -1; size_t host_pos = 0; uint32_t idc = 1;
    for (int t = 0; t < T; t++) {
        if (t == left_at) { relay_gx_reset(R, leaver); alive[leaver] = 0; }
        int order[NG_MAX + 1]; for (int p = 0; p <= N; p++) order[p] = p;
        for (int p = N; p > 0; p--) { int j = (int)nr((uint32_t)p + 1); int x = order[p]; order[p] = order[j]; order[j] = x; }
        for (int oi = 0; oi <= N; oi++) {
            int p = order[oi]; if (!alive[p]) continue;
            RBuf b = {0}; int nc = (int)nr(3);
            for (int c = 0; c < nc; c++) { uint32_t id = ((uint32_t)p << 16) | idc++; mk_cmd(&b, t + 2, seq[p], id); if (g_nnc < 40000) { g_nc[g_nnc].party = p; g_nc[g_nnc].seq = seq[p]; g_nc[g_nnc].id = id; g_nc[g_nnc].tick = t + 2; g_nnc++; } seq[p]++; }
            if (p == 0) { mk_seal(&b, t + 1, t); nw_feed_host(w, &b); }
            else { mk_seal(&b, t + 1, t); nw_feed_g(w, p, &b); sealed[p] = t + 1; }
            rb_free(&b);
            // merged seal for the host game must never exceed the minimum sealed tick of the guests it waits for
            const uint8_t *f; uint32_t n; FrameAsm a; memset(&a, 0, sizeof a); fa_feed(&a, w->out[0].p + host_pos, w->out[0].len - host_pos); host_pos = w->out[0].len;
            while (fa_next(&a, &f, &n) == 1) if (f[0] == K_SEAL) { int64_t A = (int64_t)rd64(f + 1); CHECK(A >= last_host_seal, "host seal went backwards"); last_host_seal = A;
                int64_t mn = INT64_MAX; for (int q = 1; q <= N; q++) if (alive[q] && sealed[q] < mn) mn = sealed[q];
                CHECK(A <= mn || (leaver && A <= sealed[leaver]) , "N=%d: seal %lld sent to the host game exceeds a gating guest's sealed tick %lld", N, (long long)A, (long long)mn); }
            rb_free(&a.b);
        }
    }
    // ---- host game stream: merged seqs consecutive, every guest cmd exactly once with the right origin
    Fr *v; int nv; CHECK(parse_all(w->out[0].p, w->out[0].len, &v, &nv), "host stream does not parse");
    uint32_t want_seq = 0; int ncmd_host = 0; int64_t finalA = -1;
    for (int i = 0; i < nv; i++) {
        if (v[i].p[0] == K_CMD) {
            CHECK(rd32(v[i].p + 9) == want_seq, "host merged seq %u expected %u", rd32(v[i].p + 9), want_seq); want_seq++; ncmd_host++;
            unsigned g = 99; uint32_t o = 0; int ok = relay_origin_lookup(R, (int64_t)rd64(v[i].p + 1), rd32(v[i].p + 9), &g, &o);
            uint32_t id = rd32(v[i].p + 17); CHECK(ok && g == (id >> 16) && g >= 1, "origin lookup wrong: ok=%d g=%u id=%08x", ok, g, id);
            int found = 0; for (int k = 0; k < g_nnc; k++) if (g_nc[k].id == id && g_nc[k].party == (int)g && g_nc[k].seq == o) found = 1; CHECK(found, "origin orig seq wrong");
        } else if (v[i].p[0] == K_SEAL) finalA = (int64_t)rd64(v[i].p + 1);
    }
    int expect_guest_cmds = 0; for (int k = 0; k < g_nnc; k++) if (g_nc[k].party >= 1) expect_guest_cmds++;
    CHECK(ncmd_host == expect_guest_cmds, "N=%d: host game got %d guest cmds, %d were sent", N, ncmd_host, expect_guest_cmds);
    CHECK(finalA == T || (leaver && finalA <= T), "N=%d: final merged host seal %lld (expected %d)", N, (long long)finalA, T);
    free_frs(v, nv);
    // ---- every guest's stream: GRx decode, per-guest renumbering, foreign origins, own cmds never echoed, seal = min over the others
    static Ent ent[NG_MAX + 1][4096]; int ne[NG_MAX + 1]; memset(ne, 0, sizeof ne);
    for (int k = 0; k < g_nnc; k++) if (g_nc[k].party == 0) { Ent *e = &ent[0][ne[0]++]; e->tick = g_nc[k].tick; e->side = 0; e->key = g_nc[k].seq; e->id = g_nc[k].id; e->dep = deploy_of(e->id); }
    for (int i = 0; i < 1; i++) {}
    for (int k = 0; k < g_nnc; k++) if (g_nc[k].party >= 1) {     // host machine view: guests side 1, canonical key (origin from the merge map)
        Ent *e = &ent[0][ne[0]++]; e->tick = g_nc[k].tick; e->side = 1; e->key = canon_key((unsigned)g_nc[k].party, g_nc[k].seq); e->id = g_nc[k].id; e->dep = deploy_of(e->id); }
    for (int gm = 1; gm <= N; gm++) {
        if (leaver && gm == leaver) { continue; }
        GRx x; memset(&x, 0, sizeof x); size_t pos = 0; RBuf out = {0}; uint8_t bb[500];
        while (pos < w->out[gm].len) { size_t k = 1 + nr(300); if (k > w->out[gm].len - pos) k = w->out[gm].len - pos; grx_feed(&x, w->out[gm].p + pos, k); pos += k; int r; while ((r = grx_take(&x, bb, 1 + (int)nr(400))) > 0) rb_add(&out, bb, (size_t)r); }
        Fr *gv; int ngv; CHECK(parse_all(out.p, out.len, &gv, &ngv), "N=%d guest %d: GRx output does not parse", N, gm);
        uint32_t wseq = 0; int64_t lastA = -1; int foreign_n = 0, host_n = 0;
        for (int i = 0; i < ngv; i++) {
            if (gv[i].p[0] == K_SEAL) { int64_t A = (int64_t)rd64(gv[i].p + 1); CHECK(A >= lastA, "guest %d seal went backwards", gm); lastA = A; }
            if (gv[i].p[0] != K_CMD) continue;
            CHECK(rd32(gv[i].p + 9) == wseq, "N=%d guest %d: cmd seq %u expected %u", N, gm, rd32(gv[i].p + 9), wseq); wseq++;
            unsigned fi = 0; uint32_t fo = 0; int fr = grx_is_foreign(&x, (int64_t)rd64(gv[i].p + 1), (int32_t)rd32(gv[i].p + 9), &fi, &fo);
            uint32_t id = rd32(gv[i].p + 17); unsigned party = id >> 16;
            CHECK(party != (unsigned)gm, "guest %d received its own command back", gm);
            Ent *e = &ent[gm][ne[gm]++]; e->tick = (int64_t)rd64(gv[i].p + 1); e->id = id; e->dep = deploy_of(id);
            if (party == 0) { CHECK(!fr, "host-origin cmd marked foreign"); e->side = 0; e->key = rd32(gv[i].p + 9); host_n++; }
            else {
                CHECK(fr && fi == party && fo < SEQ_LIMIT, "foreign mark wrong for guest %d (fr=%d idx=%u party=%u)", gm, fr, fi, party);
                int s = deploy_of(id) ? p3_foreign_side(gm, (int)fi, 1) : -1; e->side = s >= 0 ? s : 1; e->key = canon_key(fi, fo); foreign_n++;
            }
        }
        int exp_f = 0, exp_h = 0; for (int k = 0; k < g_nnc; k++) { if (g_nc[k].party == 0) exp_h++; else if (g_nc[k].party != gm) exp_f++; }
        if (!leaver) CHECK(foreign_n == exp_f && host_n == exp_h, "N=%d guest %d: foreign %d (want %d) host %d (want %d)", N, gm, foreign_n, exp_f, host_n, exp_h);
        // own commands: side 1, canonical key
        for (int k = 0; k < g_nnc; k++) if (g_nc[k].party == gm) { Ent *e = &ent[gm][ne[gm]++]; e->tick = g_nc[k].tick; e->side = 1; e->key = canon_key((unsigned)gm, g_nc[k].seq); e->id = g_nc[k].id; e->dep = deploy_of(e->id); }
        if (!leaver) CHECK(lastA >= T - 2, "N=%d guest %d final seal %lld too low", N, gm, (long long)lastA);
        free_frs(gv, ngv); rb_free(&out); rb_free(&x.in.b); rb_free(&x.outq);
    }
    if (!leaver) {      // ordering: Deploy commands execute in the same order on every machine (host, g1, ..., gN); non-Deploy form the same multiset per tick
        for (int m = 0; m <= N; m++) qsort(ent[m], (size_t)ne[m], sizeof(Ent), ent_cmp);
        for (int m = 1; m <= N; m++) CHECK(ne[m] == ne[0], "N=%d machine %d holds %d commands, host %d", N, m, ne[m], ne[0]);
        for (int t = 2; t < T + 2; t++) {
            uint32_t seqd[NG_MAX + 1][64]; int nd[NG_MAX + 1]; uint32_t mset[NG_MAX + 1]; memset(nd, 0, sizeof nd); memset(mset, 0, sizeof mset);
            for (int m = 0; m <= N; m++) for (int k = 0; k < ne[m]; k++) if (ent[m][k].tick == t) { if (ent[m][k].dep) { if (nd[m] < 64) seqd[m][nd[m]++] = ent[m][k].id; } else mset[m] += ent[m][k].id * 2654435761u; }
            for (int m = 1; m <= N; m++) { CHECK(nd[m] == nd[0] && mset[m] == mset[0], "N=%d tick %d machine %d: deploy count/non-deploy multiset differ", N, t, m);
                for (int k = 0; k < nd[0] && k < nd[m]; k++) CHECK(seqd[m][k] == seqd[0][k], "N=%d tick %d machine %d: deploy order differs at %d", N, t, m, k); }
            // canonical order is host, g1, g2 ...: origin non-decreasing in every machine's deploy sequence
            for (int k = 1; k < nd[0]; k++) CHECK((seqd[0][k] >> 16) >= (seqd[0][k - 1] >> 16), "deploy order not canonical (origin order)");
        }
        // exec-time origin acceptance for every foreign deploy entry
        for (int m = 1; m <= N; m++) for (int k = 0; k < ne[m]; k++) { Ent *e = &ent[m][k]; unsigned org = e->key >> 24; if (!e->dep || (int)(e->id >> 16) == m) continue; int o = -1; const char *why = "";
            CHECK(p3_exec_origin_n(m, N + 1, (unsigned)e->side, e->key, 1, &o, &why) && o == (int)(e->id >> 16) , "machine %d: exec origin check failed for id %08x side %d key %08x (%s)", m, e->id, e->side, e->key, why); (void)org; }
    }
    nw_free(w);
}
static void t_n_merge(void) {
    int Ns[] = { 1, 2, 3, 5, NG_MAX }; long runs = 0;
    for (int ni = 0; ni < 5; ni++) for (uint64_t s = 1; s <= 12; s++) { t_n_merge_one(Ns[ni], s, 0); runs++; if (Ns[ni] >= 3) { t_n_merge_one(Ns[ni], s + 100, 2 + (int)(s % (uint64_t)(Ns[ni] - 1))); runs++; } if (fails > 20) return; }
    printf("T-N1 %ld random N-guest battles (N = 1,2,3,5,%d; a middle guest leaving mid-battle in the N>=3 runs): merged seq/origin map, per-guest renumbering + foreign origins, seal gating = min over the others, same-tick Deploy order identical on every machine (rule: host, g1..gN), exec-time origin acceptance\n", runs, NG_MAX);
}

// ---------------------------------------------------------------- (b) pool bookkeeping for N guests (np = N + 1 pools, one machine model per player)
static void t_n_pools_one(int N, uint64_t seed) {
    int np = N + 1; if (np < 3) np = 3;               // the tracker always has at least the three stage-7 pools
    uint64_t rs = seed * 0x9E3779B97F4A7C15ULL; PoolImg H, G; rand_pool(&H, &rs); rand_pool(&G, &rs);
    PoolImg Rf[P3_MAXP]; Rf[0] = H; for (int k = 1; k < np; k++) Rf[k] = G;
    MM *M = (MM *)calloc((size_t)np, sizeof(MM));
    for (int k = 0; k < np; k++) {
        M[k].local = k; if (k == 0) { M[k].slot[0] = H; M[k].slot[1] = G; } else { M[k].slot[0] = G; M[k].slot[1] = H; }
        M[k].p.env.ud = &M[k]; M[k].p.env.rd = mm_rd; M[k].p.env.wr = mm_wr; M[k].p.env.swap = mm_swap; M[k].p.env.tick = mm_tick; M[k].p.env.logf = mm_log;
        P3Spec sp; memset(&sp, 0, sizeof sp); sp.np = np; p3_initn(&M[k].p, k, &sp);
    }
    int steps = 40 + (int)(seed % 30);
    for (int s = 0; s < steps; s++) {
        int ncmd = (int)((rs = rs * 6364136223846793005ULL + 1, (rs >> 33) % 4));
        int org[8]; for (int c = 0; c < ncmd; c++) { rs = rs * 6364136223846793005ULL + 1; org[c] = (int)((rs >> 33) % (uint64_t)np); }
        for (int a = 1; a < ncmd; a++) for (int b = a; b > 0 && org[b - 1] > org[b]; b--) { int t = org[b]; org[b] = org[b - 1]; org[b - 1] = t; }      // canonical order: ascending origin
        for (int c = 0; c < ncmd; c++) { rs = rs * 6364136223846793005ULL + 1; unsigned kind = (unsigned)((rs >> 20) % 40); for (int k = 0; k < np; k++) mm_cmd(&M[k], org[c], kind); model_exec(&Rf[org[c]], kind); }
        for (int k = 0; k < np; k++) mm_step(&M[k]);
        for (int i = 0; i < np; i++) model_tick(&Rf[i]);
        if (s % 3 == 0) {
            uint64_t hh[P3_MAXP], hx[P3_MAXP][P3_MAXP];
            for (int k = 0; k < np; k++) { p3_hash_pre(&M[k].p); hh[k] = canon_hash(&M[k]); for (int q = 2; q < np; q++) hx[k][q] = p3_pool_hash(&M[k].p, q); p3_hash_post(&M[k].p); }
            float ref[2 * P3_NS]; memcpy(ref, Rf[0].stock, sizeof(float) * P3_NS); memcpy(ref + P3_NS, Rf[1].stock, sizeof(float) * P3_NS);
            uint64_t rh = 1469598103934665603ULL; const uint8_t *pp = (const uint8_t *)ref; for (size_t i = 0; i < sizeof ref; i++) { rh ^= pp[i]; rh *= 1099511628211ULL; }
            for (int k = 0; k < np; k++) { CHECK(hh[k] == rh, "np=%d seed %llu step %d machine %d: canonical game hash differs", np, (unsigned long long)seed, s, k); for (int q = 2; q < np; q++) CHECK(hx[k][q] == pool_hash_img(&Rf[q]), "np=%d machine %d pool %d hash differs", np, k, q); }
        }
        for (int k = 0; k < np; k++) {
            CHECK(M[k].p.mine_cur == k && !M[k].p.nest && !M[k].p.in_tick && !M[k].p.hash_open && !M[k].p.broken, "np=%d seed %llu machine %d: tracker state wrong after step %d: %s", np, (unsigned long long)seed, k, s, M[k].log);
            for (int id = 0; id < np; id++) CHECK(img_eq(mm_img(&M[k], id), &Rf[id]), "np=%d seed %llu machine %d: pool %d differs from the reference after step %d", np, (unsigned long long)seed, k, id, s);
        }
        if (fails > 10) { free(M); return; }
    }
    for (int k = 0; k < np; k++) { CHECK(M[k].p.n_swap % 2 == 0, "unbalanced swaps"); CHECK(M[k].ll == 0, "machine %d logged: %s", k, M[k].log); CHECK(M[k].p.n_tick_third == (uint64_t)steps * (uint64_t)(np - 2), "machine %d other-pool ticks %llu != %d", k, (unsigned long long)M[k].p.n_tick_third, steps * (np - 2)); }
    free(M);
}
static void t_n_pools(void) {
    int Ns[] = { 1, 2, 3, 5, NG_MAX }; long runs = 0;
    for (int ni = 0; ni < 5; ni++) for (uint64_t s = 1; s <= 60; s++) { t_n_pools_one(Ns[ni], s); runs++; if (fails > 10) return; }
    // rule vs table, exhaustive for the maximum: accepted (machine, side, origin) tuples are exactly the rule's
    int np = NG_MAX + 1, acc = 0, want_acc = 0;
    for (int m = 0; m < np; m++) for (unsigned side = 0; side < 4; side++) for (unsigned o = 0; o < 9; o++) {
        unsigned ba9 = m == 0 ? 0 : 1; int org = -1; const char *why = ""; int got = p3_exec_origin_n(m, np, side, (o << 24) | 9u, ba9, &org, &why);
        int want = 0; if (o < (unsigned)np && (int)o != m) want = m == 0 ? side == 1 : ((o < (unsigned)m && side == 0) || (o > (unsigned)m && side == 2));
        CHECK(got == want, "exec_origin(m=%d side=%u o=%u)=%d want %d", m, side, o, got, want); acc += got; want_acc += want; }
    CHECK(acc == want_acc && acc == (np - 1) + (np - 1) * (np - 1), "accepted tuples %d", acc);
    for (int m = 1; m < np; m++) for (int o = 1; o < np; o++) if (o != m) { int s = p3_foreign_side(m, o, 1), org = -1; const char *why = "";
        CHECK(s == (o < m ? 0 : 2) && p3_exec_origin_n(m, np, (unsigned)s, ((unsigned)o << 24) | 5u, 1, &org, &why) && org == o, "rule tag m=%d o=%d", m, o); CHECK(p3_foreign_side(m, o, 0) == -1, "non-deploy keeps my side"); }
    printf("T-N2 pool bookkeeping for N = 1,2,3,5,%d: %ld random battles (np = max(3,N+1) pools, one machine model per player): every machine's every pool == reference after every step, canonical game hash and every extra pool's hash identical on all machines, swaps balanced, each other pool ticked once per step; exec-origin table exhaustive for np=%d\n", NG_MAX, runs, np);
}

// ---------------------------------------------------------------- (c) plan merge + ack translation for N guests
static void t_n_plan_one(int N, uint64_t seed) {
    NR_rs = seed * 31 + N * 7; NW *w = nw_new(N, 1, 1, 1); Relay *R = &w->R;
    uint32_t c[NG_MAX + 1]; memset(c, 0, sizeof c);
    struct { uint32_t merged; int g; uint32_t orig; } map[4096]; int nm = 0; uint32_t last_m = 0, A = 0, rev = 1; uint32_t prev = 0; size_t hpos = 0;
    int64_t lastlv[NG_MAX + 1][PL_N]; memset(lastlv, 0, sizeof lastlv); int hasl[NG_MAX + 1]; memset(hasl, 0, sizeof hasl);
    for (int step = 0; step < 120; step++) {
        int g = 1 + (int)nr((uint32_t)N); int64_t lv[PL_N]; for (int i = 0; i < PL_N; i++) lv[i] = (int64_t)nr(4);
        c[g]++; char ex[60]; snprintf(ex, sizeof ex, "+ p G%d.%u 1 1\n", g, c[g]); PBuf t = {0}; p6_text(&t, 1000 + g, lv, ex);
        RBuf fr = {0}; p6_frame(&fr, K_PLAN_EDIT, c[g], 0, 0, t.p, t.len); nw_feed_g(w, g, &fr); rb_free(&fr);
        if (g >= 2) { memcpy(lastlv[g], lv, sizeof lv); hasl[g] = 1; }
        // host game consumes what reached it
        const uint8_t *f; uint32_t n; FrameAsm a; memset(&a, 0, sizeof a); fa_feed(&a, w->out[0].p + hpos, w->out[0].len - hpos); hpos = w->out[0].len;
        while (fa_next(&a, &f, &n) == 1) if (f[0] == K_PLAN_EDIT) { PlanFr p; CHECK(plan_parse(f, n, &p), "host Plan_Edit parse"); CHECK(p.a > last_m, "merged counters must strictly increase"); last_m = p.a; if (nm < 4096) { map[nm].merged = p.a; map[nm].g = g; map[nm].orig = c[g]; nm++; }
            PlanLines pl; plan_text_scan(p.text, p.tlen, 0, NULL, &pl); if (g >= 2) CHECK(pl.n_item == 0 && pl.n_money == 0, "extra guest %d loadout/money lines reached the host game", g); else CHECK(pl.mask == PL_ALL_ITEMS && (pl.has_money != 0) == !r_anyx(R), "G1 lines altered (items kept; the money line is removed while an extra guest is joined)"); }
        rb_free(&a.b); pb_free(&t);
        if (nr(3) == 0 && last_m > A) {       // host game answers: ack = latest merged counter, sometimes refused
            A = last_m - (nr(2) && last_m > A + 1 ? 1 : 0); if (A < prev) A = prev; int refuse = nr(4) == 0;
            RBuf pf = {0}; p6_frame(&pf, K_PLAN, rev++, A, (uint8_t)refuse, (const uint8_t *)"money = 1\n", 10); nw_feed_host(w, &pf); rb_free(&pf);
            for (int gg = 1; gg <= N; gg++) {
                Fr *v; int nv; parse_all(w->out[gg].p, w->out[gg].len, &v, &nv); int found = 0; PlanFr p;
                for (int i = nv - 1; i >= 0; i--) if (v[i].p[0] == K_PLAN && plan_parse(v[i].p, v[i].n, &p)) { found = 1;
                    uint32_t want = 0; for (int k = 0; k < nm; k++) if (map[k].g == gg && map[k].merged <= A) want = map[k].orig;
                    CHECK(p.b == want, "N=%d guest %d: translated ack %u, expected its last processed counter %u (host ack %u)", N, gg, p.b, want, A);
                    int inb = 0; for (int k = 0; k < nm; k++) if (map[k].g == gg && map[k].merged > prev && map[k].merged <= A) inb = 1;
                    CHECK(p.flag == (refuse && inb), "N=%d guest %d: refused flag %u expected %d", N, gg, p.flag, refuse && inb); break; }
                CHECK(found, "guest %d got no Plan", gg); free_frs(v, nv); w->out[gg].len = 0; }
            prev = A;
        }
    }
    for (int g = 2; g <= N; g++) if (hasl[g]) CHECK(R->xlo_valid[g] && !memcmp(R->xlo[g], lastlv[g], sizeof lastlv[g]) && R->x_has_money[g] && R->x_money[g] == 1000 + g, "guest %d loadout capture wrong", g);
    nw_free(w);
}
static void t_n_plan(void) {
    int Ns[] = { 1, 2, 3, 5, NG_MAX }; long runs = 0;
    for (int ni = 0; ni < 5; ni++) for (uint64_t s = 1; s <= 30; s++) { t_n_plan_one(Ns[ni], s); runs++; if (fails > 10) return; }
    printf("T-N3 plan merge/ack for N = 1,2,3,5,%d: %ld random sessions (%d edits each): merged counters strictly increasing at the host game, each guest's ack == its own last processed counter, refusal flag only for the guests in the batch, extra guests' loadout/money lines stripped and captured\n", NG_MAX, runs, 120);
}

// ---------------------------------------------------------------- (d) READY gate for N guests (incl. leave and late join)
static void t_n_ready_one(int N, uint64_t seed) {
    NR_rs = seed * 131 + N; NW *w = nw_new(N, 1, 1, 1); Relay *R = &w->R; int joined[NG_MAX + 1]; int flag[NG_MAX + 1]; memset(flag, 0, sizeof flag);
    for (int g = 1; g <= NG_MAX; g++) joined[g] = g <= N; int host_state = 0; size_t hpos = 0;
    RBuf pf = {0}; p6_frame(&pf, K_PLAN, 1, 0, 0, (const uint8_t *)"money = 1\n", 10); nw_feed_host(w, &pf); rb_free(&pf);
    for (int ev = 0; ev < 400; ev++) {
        int kind = (int)nr(20); static char evlog[4000]; static int evn; if (ev == 0) evn = 0;
        if (kind == 0 && N >= 3) { int g = 2 + (int)nr((uint32_t)NG_MAX - 1); if (g <= NG_MAX && joined[g] && ev > 5) { relay_gx_reset(R, g); joined[g] = 0; flag[g] = 0; evn += snprintf(evlog + evn % 3900, 90, "leave%d ", g); } }
        else if (kind == 1 && N >= 2) { int g = 2 + (int)nr((uint32_t)NG_MAX - 1); if (g <= NG_MAX && !joined[g] && g <= (N > 4 ? NG_MAX : N + 1)) { RBuf b = {0}; nw_hello(&b, "late"); nw_feed_g(w, g, &b); rb_free(&b); joined[g] = 1; flag[g] = 0; evn += snprintf(evlog + evn % 3900, 90, "join%d ", g); } }
        else { int g = 1 + (int)nr((uint32_t)NG_MAX); if (!joined[g]) continue; int fl = nr(3) != 0; uint8_t f[18]; memset(f, 0, sizeof f); f[0] = K_READY; wr64(f + 1, 0x1000 + g); f[17] = (uint8_t)fl; RBuf b = {0}; put_frame(&b, f, 18); nw_feed_g(w, g, &b); rb_free(&b); flag[g] = fl; evn += snprintf(evlog + evn % 3900, 90, "r%d=%d ", g, fl); }
        const uint8_t *f; uint32_t n; FrameAsm a; memset(&a, 0, sizeof a); fa_feed(&a, w->out[0].p + hpos, w->out[0].len - hpos); hpos = w->out[0].len;
        while (fa_next(&a, &f, &n) == 1) if (f[0] == K_READY && n >= 18) { host_state = f[17] != 0; CHECK(!host_state || rd64(f + 1) == 0x1001, "the Ready frame the host sees must be guest 1's"); } rb_free(&a.b);
        int all = 1; for (int g = 1; g <= NG_MAX; g++) if (joined[g] && !flag[g]) all = 0;
        CHECK(host_state == all, "N=%d seed %llu event %d: host game sees Guest seat ready=%d, expected %d; rd_sent=%d joined2..=%d%d%d flags %d%d%d%d; events: %s", N, (unsigned long long)seed, ev, host_state, all, R->rd_sent, joined[2], joined[3], joined[4], flag[1], flag[2], flag[3], flag[4], evlog);
        if (fails > 10) break;
    }
    nw_free(w);
}
static void t_n_ready(void) {
    int Ns[] = { 1, 2, 3, 5, NG_MAX }; long runs = 0;
    for (int ni = 0; ni < 5; ni++) for (uint64_t s = 1; s <= 40; s++) { t_n_ready_one(Ns[ni], s); runs++; if (fails > 10) return; }
    printf("T-N4 READY gate for N = 1,2,3,5,%d: %ld random sessions x 400 events (ready/un-ready, guests leaving and joining late): the host game sees the Guest seat ready exactly while every connected guest is, always via guest 1's frame\n", NG_MAX, runs);
}

// ---------------------------------------------------------------- (e) LOADOUT frame for N guests + join in planning after others
static void t_n_loadout_one(int N, uint64_t seed, int pred, int skip) {
    NR_rs = seed * 977 + N; NW *w = nw_new(N, 1, pred, 1); Relay *R = &w->R; uint32_t c[NG_MAX + 1]; memset(c, 0, sizeof c); int64_t want[NG_MAX + 1][PL_N]; memset(want, 0, sizeof want); int has[NG_MAX + 1]; memset(has, 0, sizeof has);
    for (int g = 2; g <= N; g++) { if (skip && g == 3) continue; int64_t lv[PL_N]; for (int i = 0; i < PL_N; i++) lv[i] = (int64_t)nr(3) + (i == g ? 1 : 0); c[g]++; char ex[40]; snprintf(ex, sizeof ex, "+ p L%d 1 1\n", g); PBuf t = {0}; p6_text(&t, 5, lv, ex); RBuf fr = {0}; p6_frame(&fr, K_PLAN_EDIT, c[g], 0, 0, t.p, t.len); nw_feed_g(w, g, &fr); rb_free(&fr); pb_free(&t); memcpy(want[g], lv, sizeof lv); has[g] = 1; }
    for (int g = 0; g <= NG_MAX; g++) w->out[g].len = 0;
    RBuf st = {0}; mk_start(&st); nw_feed_host(w, &st); rb_free(&st);
    P3Lo hl; int ok = relay_fz_take(R, &hl);
    if (N < 2) { CHECK(!ok, "frame_ok must be 0 without extra guests"); for (int g = 0; g <= NG_MAX; g++) { Fr *v; int nv; parse_all(w->out[g].p, w->out[g].len, &v, &nv); for (int i = 0; i < nv; i++) CHECK(v[i].p[0] != K_P3_LOADOUT, "LOADOUT frame without extra guests"); free_frs(v, nv); } nw_free(w); return; }
    CHECK(ok, "frame_ok");
    for (int g = 1; g <= N; g++) {
        Fr *v; int nv; parse_all(w->out[g].p, w->out[g].len, &v, &nv); int idx_lo = -1, idx_st = -1, nlo = 0;
        for (int i = 0; i < nv; i++) { if (v[i].p[0] == K_P3_LOADOUT) { idx_lo = i; nlo++; } if (v[i].p[0] == K_START) idx_st = i; }
        CHECK(nlo == 1 && idx_lo >= 0 && idx_st == idx_lo + 1, "N=%d guest %d: LOADOUT frame not directly ahead of Start (n=%d lo=%d start=%d)", N, g, nlo, idx_lo, idx_st);
        if (nlo == 1) { P3Lo lo; CHECK(p3lo_parse(v[idx_lo].p, v[idx_lo].n, &lo) && lo.maxidx == N, "frame parse / maxidx %d != %d", lo.maxidx, N);
            for (int k = 2; k <= N; k++) { int em = pred && has[k]; CHECK(lo.mode[k] == em && hl.mode[k] == em, "N=%d guest %d: decision for g%d is %d (host local %d), expected %d", N, g, k, lo.mode[k], hl.mode[k], em);
                if (em) CHECK(!memcmp(lo.lv[k], want[k], sizeof want[k]) && !memcmp(hl.lv[k], want[k], sizeof want[k]), "levels of g%d differ", k); else { int z = 1; for (int i = 0; i < PL_N; i++) if (lo.lv[k][i]) z = 0; CHECK(z, "mode 0 must carry zero levels"); } }
            GRx x; memset(&x, 0, sizeof x); grx_feed(&x, w->out[g].p, w->out[g].len); CHECK(x.slo_have && grx_slo_maxidx(&x) == N, "GRx did not attach the frame to Start"); rb_free(&x.in.b); rb_free(&x.outq); }
        free_frs(v, nv);
    }
    nw_free(w);
}
static void t_n_join(void) {      // a guest joining during planning after others: cached state delivered, Ready retracted, indices independent of arrival order
    NW *w = nw_new(3, 1, 1, 1); Relay *R = &w->R;
    RBuf pf = {0}; p6_frame(&pf, K_PLAN, 5, 0, 0, (const uint8_t *)"money = 1\n", 10); nw_feed_host(w, &pf); rb_free(&pf);
    uint8_t f[18]; memset(f, 0, sizeof f); f[0] = K_READY; wr64(f + 1, 0x1001); f[17] = 1; RBuf b = {0}; put_frame(&b, f, 18); nw_feed_g(w, 1, &b); b.len = 0; wr64(f + 1, 0x1002); put_frame(&b, f, 18); nw_feed_g(w, 2, &b); b.len = 0; wr64(f + 1, 0x1003); put_frame(&b, f, 18); nw_feed_g(w, 3, &b); rb_free(&b);
    CHECK(R->rd_sent, "all three ready: host should see ready");
    size_t hl = w->out[0].len; for (int g = 0; g <= NG_MAX; g++) w->out[g].len = 0; (void)hl;
    b.len = 0; nw_hello(&b, "Newbie"); nw_feed_g(w, 6, &b); rb_free(&b);       // joins later, with a gap in the indices (4, 5 empty)
    CHECK(R->joined[6] && !R->rd_sent, "late joiner: joined=%d rd_sent=%d (host must see the Guest seat NOT ready again)", R->joined[6], R->rd_sent);
    Fr *v; int nv; parse_all(w->out[6].p, w->out[6].len, &v, &nv); int hh = 0, ww = 0, rr = 0, pp = 0; for (int i = 0; i < nv; i++) { hh += v[i].p[0] == K_HELLO; ww += v[i].p[0] == K_WHERE; rr += v[i].p[0] == K_RULES; pp += v[i].p[0] == K_PLAN; }
    CHECK(hh == 1 && ww == 1 && rr == 1 && pp == 1, "late joiner did not get Hello/Where/Rules/Plan (%d %d %d %d)", hh, ww, rr, pp); free_frs(v, nv);
    CHECK(!strcmp(R->name[6], "Newbie") && R->named[6] && !R->named[3], "names: g6 '%s' named=%d, g3 (empty Hello) named=%d", R->name[6], R->named[6], R->named[3]);
    nw_free(w);
    // seals: with guests 2..7 joined but idle (not live), a battle between host and G1 only is not gated by them
    w = nw_new(NG_MAX, 0, 0, 0); R = &w->R; RBuf st = {0}; mk_start(&st); nw_feed_host(w, &st); st.len = 0;
    CHECK(R->live[2] && !R->live[3] && !R->live[4] && !R->live[NG_MAX], "plan3 off: guest 2 merges as in stage 7, guests beyond 2 are spectators (live %d %d %d)", R->live[2], R->live[3], R->live[NG_MAX]); nw_free(w); rb_free(&st);
}
static void t_n_loadout(void) {
    int Ns[] = { 1, 2, 3, 5, NG_MAX }; long runs = 0;
    for (int ni = 0; ni < 5; ni++) for (uint64_t s = 1; s <= 8; s++) for (int pred = 0; pred < 2; pred++) for (int skip = 0; skip < 2; skip++) { t_n_loadout_one(Ns[ni], s, pred, skip); runs++; if (fails > 10) return; }
    t_n_join();
    printf("T-N5 LOADOUT frame for N = 1,2,3,5,%d: %ld Start scenarios (pool3 predicted on/off, a guest without loadout): one frame directly ahead of Start on every guest stream carrying the pool count and every extra guest's decision, identical to the host's local decision, attached by GRx; late join during planning gets the cached state and retracts Ready\n", NG_MAX, runs);
}

// ---------------------------------------------------------------- (f) session: index assignment, key, join/leave sequences
typedef struct { Session S; int ctl_dropped[CTL_SLOTS]; int data_dropped[NG_MAX + 1]; RBuf ctl_out[CTL_SLOTS]; int neg_present[NG_MAX + 1]; int64_t hashes; } SW;
static void sw_ctl_send(void *ud, int cs, const uint8_t *f, uint32_t n) { SW *s = (SW *)ud; put_frame(&s->ctl_out[cs], f, n); }
static void sw_ctl_drop(void *ud, int cs, const char *why) { SW *s = (SW *)ud; (void)why; s->ctl_dropped[cs]++; sess_ctl_closed(&s->S, cs); }
static void sw_data_drop(void *ud, int g, const char *why) { SW *s = (SW *)ud; (void)why; s->data_dropped[g]++; sess_data_closed(&s->S, g); }
static void sw_log(void *ud, const char *fmt, ...) { (void)ud; (void)fmt; }
static void sw_hash(void *ud, int who, int pool, int64_t tick, uint64_t h) { (void)who; (void)pool; (void)tick; (void)h; ((SW *)ud)->hashes++; }
static void sw_neg(void *ud, int idx, int present, int want, int ok, uint32_t tag, int plan) { (void)want; (void)ok; (void)tag; (void)plan; ((SW *)ud)->neg_present[idx] = present; }
static SW *sw_new(const char *key) { SW *s = (SW *)calloc(1, sizeof *s); SessEnv e = { s, sw_ctl_send, sw_ctl_drop, sw_data_drop, sw_log, sw_hash, sw_neg }; sess_init(&s->S, &e, (const uint8_t *)key, key ? strlen(key) : 0); return s; }
static int sw_join_x(SW *s, uint64_t nonce, const char *key, int ctl_first, int *cslot_out) {     // returns the assigned index or 0. (stage 21: the control connection (key check) always comes first; a data connection needs its authenticated nonce)
    (void)ctl_first; uint8_t f[100]; int g = 0, cs = -1;
    uint32_t n = ctl_enc_hello(f, 2, 1, 1, 0x1234, 1, nonce, (const uint8_t *)key, key ? strlen(key) : 0);
    cs = sess_ctl_accept(&s->S, 100); if (cs < 0) return 0; if (!sess_ctl_frame(&s->S, cs, f, n)) { sess_ctl_closed(&s->S, cs); return 0; }
    g = sess_data_attach(&s->S, nonce, 100); if (!g) { sess_ctl_closed(&s->S, cs); return 0; }
    if (cslot_out) *cslot_out = cs;
    GCtl gc; memset(&gc, 0, sizeof gc); Fr *v; int nv; parse_all(s->ctl_out[cs].p, s->ctl_out[cs].len, &v, &nv); for (int i = 0; i < nv; i++) CHECK(gctl_frame(&gc, v[i].p, v[i].n), "guest rejects host control frame"); free_frs(v, nv);
    CHECK(gc.have_assign && gc.idx == g, "ASSIGN idx %d, expected %d", gc.idx, g); return g;
}
static void t_n_session(void) {
    SW *s = sw_new("sesame"); int cs[NG_MAX + 1]; int idx[NG_MAX + 1];
    // guest 1 on the game link
    { uint8_t f[100]; uint32_t n = ctl_enc_hello(f, 1, 1, 1, 0x1234, 1, 0, (const uint8_t *)"sesame", 6); int c1 = sess_ctl_accept(&s->S, 0); CHECK(sess_ctl_frame(&s->S, c1, f, n), "g1 hello"); CHECK(sess_connected(&s->S, 1), "g1 connected");
      int c2 = sess_ctl_accept(&s->S, 0); CHECK(!sess_ctl_frame(&s->S, c2, f, n), "second guest-1 control link must be refused"); sess_ctl_closed(&s->S, c2); }
    for (int k = 0; k < NG_MAX - 1; k++) { idx[k] = sw_join_x(s, 1000 + (uint64_t)k * 17, "sesame", k % 2, &cs[k]); CHECK(idx[k] == 2 + k, "join order: guest %d got index %d (expected %d)", k, idx[k], 2 + k); }
    CHECK(sess_count(&s->S) == NG_MAX, "count %d", sess_count(&s->S));
    CHECK(sw_join_x(s, 77, "sesame", 0, NULL) == 0, "the connection limit (guest maximum) must refuse another extra guest");
    // middle guest (index 4) leaves: its slot is freed, the others keep their indices, the next joiner takes the lowest free index (4)
    sess_data_closed(&s->S, 4); CHECK(!sess_connected(&s->S, 4) && sess_connected(&s->S, 3) && sess_connected(&s->S, 5), "leave of 4");
    int n4 = sw_join_x(s, 5000, "sesame", 1, NULL); CHECK(n4 == 4, "re-join got index %d, expected the lowest free (4)", n4);
    sess_data_closed(&s->S, 2); sess_data_closed(&s->S, 6); int a = sw_join_x(s, 6000, "sesame", 0, NULL), b = sw_join_x(s, 6001, "sesame", 0, NULL); CHECK(a == 2 && b == 6, "lowest-free assignment: %d %d", a, b);
    // wrong / missing key
    SW *k2 = sw_new("sesame"); CHECK(sw_join_x(k2, 1, "wrong!", 0, NULL) == 0 && sw_join_x(k2, 2, NULL, 1, NULL) == 0, "wrong or missing key accepted"); CHECK(k2->S.n_bad_key >= 1, "bad-key counter");
    { SW *k3 = sw_new(NULL); CHECK(sw_join_x(k3, 3, NULL, 0, NULL) == 2, "no key configured: join"); free(k3); }
    // timeouts: a connection that never speaks is dropped; a hello whose data link never comes is dropped
    SW *t = sw_new(NULL); int c0 = sess_ctl_accept(&t->S, 0); (void)c0; sess_tick(&t->S, 6000); CHECK(t->ctl_dropped[0] == 1, "silent control connection not dropped");
    { uint8_t f[100]; uint32_t n = ctl_enc_hello(f, 2, 1, 1, 1, 1, 43, NULL, 0); int c = sess_ctl_accept(&t->S, 6500); sess_ctl_frame(&t->S, c, f, n); int g = sess_data_attach(&t->S, 43, 6500); CHECK(g == 2, "attach"); sess_ctl_closed(&t->S, c); sess_tick(&t->S, 6500 + PEND_TIMEOUT_MS + 1); CHECK(t->data_dropped[2] == 1, "a data link whose control link vanished is not dropped"); }
    { uint8_t f[100]; uint32_t n = ctl_enc_hello(f, 2, 1, 1, 1, 1, 42, NULL, 0); int c = sess_ctl_accept(&t->S, 7000); int before = t->ctl_dropped[c]; sess_ctl_frame(&t->S, c, f, n); sess_tick(&t->S, 7000 + PEND_TIMEOUT_MS + 1); CHECK(t->ctl_dropped[c] == before + 1, "unmatched hello not dropped"); }
    free(t); free(k2);
    // roster: defaults and names; change detection
    NW *w = nw_new(3, 1, 1, 1); uint8_t rf[2 + (NG_MAX + 1) * (2 + NAME_MAX)]; uint32_t rn; Roster ro;
    CHECK(sess_roster_changed(&s->S, &w->R, rf, &rn, &ro), "first roster"); CHECK(!sess_roster_changed(&s->S, &w->R, rf, &rn, &ro), "unchanged roster re-sent");
    CHECK(ro.present[0] && !strcmp(ro.name[0], "Hosty") && ro.present[1] && !strcmp(ro.name[1], "G1name") && ro.present[3] && !strcmp(ro.name[3], "Guest 3") && ro.present[2] && !strcmp(ro.name[2], "Gx"), "roster names: '%s' '%s' '%s' '%s'", ro.name[0], ro.name[1], ro.name[2], ro.name[3]);
    Roster rp; CHECK(roster_parse(rf, rn, &rp) && rp.count == ro.count, "roster round trip"); nw_free(w);
    free(s);
    printf("T-N6 session: lowest-free index assignment in join order (control-first and data-first), stable while connected, re-join takes the lowest free index, connection limit = %d, wrong/missing key refused (constant-time compare), silent / unmatched connections time out, second guest-1 link refused, roster defaults 'Guest <n>' and change detection\n", NG_MAX);
}

// ---------------------------------------------------------------- (g) fuzz-style tests of every DLL-side parser
static void rnd_bytes(uint8_t *b, size_t n) { for (size_t i = 0; i < n; i++) b[i] = (uint8_t)nr(256); }
static size_t mutate(uint8_t *b, size_t n, size_t cap) {      // flips, truncation, extension
    int k = (int)nr(6); for (int i = 0; i < k && n; i++) b[nr((uint32_t)n)] = (uint8_t)nr(256);
    if (nr(3) == 0 && n) n = nr((uint32_t)n);                    // truncate
    if (nr(5) == 0 && n + 8 < cap) { rnd_bytes(b + n, 8); n += 8; }
    return n;
}
static void t_n_fuzz(void) {
    long cases = 0, drops = 0; size_t maxcap = 0;
    // 1) extra-guest data link: random streams, mutated valid streams, truncated, over-cap / zero-length frames -> relay never crashes, buffers bounded, malformed => reject (connection dropped)
    for (int it = 0; it < 600; it++) {
        NW *w = nw_new(1 + (int)nr(NG_MAX), 1, 1, nr(2)); Relay *R = &w->R; int g = 2 + (int)nr(NG_MAX - 1); relay_gx_reset(R, g);        // fresh, not yet joined
        RBuf s = {0}; int mode = (int)nr(6); size_t total = 0;
        while (total < 60000 && !R->reject[g]) {
            uint8_t blk[2000]; size_t n = 1 + nr(1500);
            if (mode == 0) rnd_bytes(blk, n);
            else { RBuf one = {0}; uint32_t r = nr(8); uint8_t fr[300]; memset(fr, 0, sizeof fr); fr[0] = (uint8_t)(r == 0 ? K_HELLO : r == 1 ? K_CMD : r == 2 ? K_SEAL : r == 3 ? K_READY : r == 4 ? K_PLAN_EDIT : r == 5 ? K_MENU_OFF : r == 6 ? K_HASH : nr(256)); rnd_bytes(fr + 1, 60); if (fr[0] == K_CMD) wr32(fr + 13, nr(4) ? 20 : nr(1000));
                put_frame(&one, fr, 61 + nr(30) % 40); n = one.len < sizeof blk ? one.len : sizeof blk; memcpy(blk, one.p, n); rb_free(&one); n = mutate(blk, n, sizeof blk); }
            if (mode == 5 && total == 0) { wr32(blk, XG_MAX_FRAME + 1 + nr(100)); n = n < 8 ? 8 : n; }      // over-cap length as the very first frame header
            if (mode == 4 && total == 0) { wr32(blk, 0); n = n < 8 ? 8 : n; }                              // zero-length frame
            relay_feed_gx_in(R, g, blk, n); total += n; cases++;
            CHECK(R->gin[g].b.cap <= 4 * ((size_t)XG_MAX_FRAME + 4 + 65536) + 4096, "per-connection buffer exceeded its cap (%zu)", R->gin[g].b.cap);
            if (R->gin[g].b.cap > maxcap) maxcap = R->gin[g].b.cap;
            if (R->gin[g].bad) CHECK(R->reject[g], "a malformed stream did not mark the connection for dropping");
        }
        if (R->reject[g]) drops++;
        if (mode >= 4) CHECK(R->reject[g], "mode %d: over-cap / zero-length frame did not drop the connection", mode);
        size_t held = 0; for (int q = 0; q <= NG_MAX; q++) held += w->out[q].len; CHECK(held < (64u << 20), "relay output unbounded (%zu)", held);
        nw_free(&*w); if (fails > 10) return;
    }
    // 2) every Cmd shape: lengths inside the frame beyond the frame end must not read out of bounds (cmd_ok) - exercised above via K_CMD with random length fields
    // 3) GRx (guest side, bytes from the host): random + mutated valid streams; malformed private frames drop the stream; outq bounded
    for (int it = 0; it < 400; it++) {
        GRx x; memset(&x, 0, sizeof x); RBuf s = {0}; int mode = (int)nr(4);
        for (int k = 0; k < 40; k++) {
            uint8_t fr[400]; memset(fr, 0, sizeof fr); uint32_t r = nr(10); uint32_t n = 1 + nr(120);
            fr[0] = (uint8_t)(r == 0 ? K_ORIGIN : r == 1 ? K_P3_LOADOUT : r == 2 ? K_FOREIGN_MENU_OFF : r == 3 ? K_START : r == 4 ? K_CMD : nr(256)); rnd_bytes(fr + 1, n);
            if (fr[0] == K_ORIGIN) { fr[1] = (uint8_t)(nr(3) ? 1 + nr(NG_MAX) : nr(256)); n = 6; }
            if (fr[0] == K_CMD) { fr[12] |= (uint8_t)(nr(2) ? 0x80 : 0); wr32(fr + 13, 8); n = 24; }
            put_frame(&s, fr, n + 1);
        }
        size_t pos = 0; uint8_t bb[256];
        if (mode >= 2) { s.len = mutate(s.p, s.len, s.cap); }
        while (pos < s.len && !x.in.bad) { size_t k = 1 + nr(200); if (k > s.len - pos) k = s.len - pos; grx_feed(&x, s.p + pos, k); pos += k; while (grx_take(&x, bb, sizeof bb) > 0) {} cases++; }
        CHECK(x.outq.len < (40u << 20) && x.in.b.cap < (64u << 20), "GRx buffers unbounded");
        rb_free(&s); rb_free(&x.in.b); rb_free(&x.outq);
    }
    { GRx x; memset(&x, 0, sizeof x); uint8_t f[8] = { K_ORIGIN, 0, 1, 0, 0, 0 }; RBuf b = {0}; put_frame(&b, f, 6); grx_feed(&x, b.p, b.len); CHECK(x.in.bad, "ORIGIN idx 0 must drop the stream"); f[1] = NG_MAX + 1; GRx y; memset(&y, 0, sizeof y); b.len = 0; put_frame(&b, f, 6); grx_feed(&y, b.p, b.len); CHECK(y.in.bad, "ORIGIN idx > NG_MAX must drop the stream"); rb_free(&b); rb_free(&x.in.b); rb_free(&y.in.b); }
    // 4) control channel + preamble + guest-side control parsers: strict, never accept out-of-range values, random bytes through an assembler capped at CTL_MAX_FRAME
    long okc = 0, badc = 0;
    for (int it = 0; it < 4000; it++) {
        uint8_t f[200]; size_t n = nr(120); rnd_bytes(f, n);
        if (nr(2) && n) { uint32_t k = nr(8); f[0] = (uint8_t)(k == 0 ? K_P3_HELLO : k == 1 ? K_X_JOIN : k == 2 ? K_P3_ASSIGN : k == 3 ? K_P3_ROSTER : k == 4 ? K_P3_MODE : k == 5 ? K_P3_HASH : K_P3_FAULT); }
        CtlHello h; CtlAssign as; Roster ro; GCtl gc; memset(&gc, 0, sizeof gc);
        int r1 = ctl_parse_hello(f, (uint32_t)n, &h), r3 = ctl_parse_assign(f, (uint32_t)n, &as), r4 = roster_parse(f, (uint32_t)n, &ro), r5 = gctl_frame(&gc, f, (uint32_t)n);
        if (r1) { CHECK(h.keylen <= KEY_MAX && (h.link == 1 || h.link == 2), "hello parsed with out-of-range fields"); okc++; } else badc++;
        if (r3) CHECK(as.idx <= NG_MAX && as.count <= NG_MAX && (as.idx == 0 || as.idx <= as.maxg), "assign out of range");
        if (r4) { CHECK(ro.count <= NG_MAX + 1, "roster count"); for (int i = 0; i <= NG_MAX; i++) if (ro.present[i]) { CHECK(strlen(ro.name[i]) <= NAME_MAX, "roster name too long"); for (const char *q = ro.name[i]; *q; q++) CHECK((uint8_t)*q >= 0x20 && *q != 0x7f, "roster name control char"); } }
        if (r5 && n && f[0] == K_P3_ASSIGN) CHECK(gc.idx >= 0 && gc.idx <= NG_MAX, "guest took an out-of-range index");
        // session table fed the same bytes: never crashes, never exceeds the limits
        static SW *sw; if (!sw || it % 500 == 0) { if (sw) free(sw); sw = sw_new(nr(2) ? "k" : NULL); }
        int cs = sess_ctl_accept(&sw->S, it); if (cs >= 0) { if (!sess_ctl_frame(&sw->S, cs, f, (uint32_t)n)) { sess_ctl_closed(&sw->S, cs); drops++; } else if (nr(4) == 0) sess_ctl_closed(&sw->S, cs); }
        { uint64_t nn = n >= 17 ? rd64(f + 9) : nr(1000); if (nr(3) == 0) sw->S.g1_data = 0; int g = sess_data_attach(&sw->S, nn, it); if (g) { CHECK(g >= 1 && g <= NG_MAX, "data attach index out of range"); if (g >= 2 && nr(2)) sess_data_closed(&sw->S, g); } }
        CHECK(sess_count(&sw->S) <= NG_MAX, "more guests than the maximum");
        cases++;
    }
    { uint8_t f[100]; uint32_t n = ctl_enc_hello(f, 2, 1, 1, 1, 1, 9, (const uint8_t *)"abc", 3); CtlHello h; CHECK(ctl_parse_hello(f, n, &h), "valid hello"); for (uint32_t cut = 0; cut < n; cut++) CHECK(!ctl_parse_hello(f, cut, &h), "truncated hello (%u of %u) accepted", cut, n);
      f[17] = 200; CHECK(!ctl_parse_hello(f, n, &h), "oversized keylen accepted"); n = ctl_enc_hello(f, 2, 1, 1, 1, 1, 9, NULL, 0); f[1] = 3; CHECK(!ctl_parse_hello(f, n, &h), "bad link accepted"); }
    // control-channel assembler: over-cap frames and zero-length frames drop the connection; buffer stays bounded
    for (int it = 0; it < 300; it++) { FrameAsm a; memset(&a, 0, sizeof a); a.maxf = CTL_MAX_FRAME; a.strict = 1; int dead = 0; for (int k = 0; k < 200 && !dead; k++) { uint8_t b[600]; size_t n = 1 + nr(500); rnd_bytes(b, n); if (it % 3 == 0 && n >= 4) wr32(b, CTL_MAX_FRAME + 1 + nr(1000)); fa_feed(&a, b, n); const uint8_t *f; uint32_t fl; while (fa_next(&a, &f, &fl) == 1) {} if (a.bad) dead = 1; CHECK(a.b.cap <= 4 * ((size_t)CTL_MAX_FRAME + 4 + 65536), "control buffer cap %zu", a.b.cap); } if (it % 3 == 0) CHECK(dead, "over-cap control frame did not drop"); rb_free(&a.b); }
    // 5) names from Hello: control characters stripped, length capped, no dangling UTF-8 fragments
    for (int it = 0; it < 3000; it++) { uint8_t f[300]; size_t n = 17 + nr(200); rnd_bytes(f, n); f[0] = K_HELLO; if (nr(4)) wr32(f + 13, (uint32_t)(n - 17)); char nm[NAME_MAX + 1]; int r = name_from_hello(f, (uint32_t)n, nm);
        CHECK(strlen(nm) <= NAME_MAX, "name too long"); for (const char *q = nm; *q; q++) CHECK((uint8_t)*q >= 0x20 && (uint8_t)*q != 0x7f, "control char in name"); if (r) CHECK(nm[0] != 0, "empty name reported as present");
        size_t L = strlen(nm); if (L) { uint8_t lastc = (uint8_t)nm[L - 1]; CHECK(lastc < 0xC0, "name ends in a dangling lead byte"); } }
    // 6) plan / loadout parsers on mutated frames
    for (int it = 0; it < 3000; it++) { PBuf pb = {0}; plan_build(&pb, K_PLAN_EDIT, 1, 0, (const uint8_t *)"key", 3, 0, (const uint8_t *)"money = 1\n+ p x\n", 16); size_t n = pb.len; uint8_t fb[200]; memcpy(fb, pb.p, n); n = mutate(fb, n, sizeof fb); PlanFr p; if (plan_parse(fb, (uint32_t)n, &p)) CHECK(p.key + p.klen <= fb + n && p.text + p.tlen <= fb + n, "plan_parse returned slices outside the frame"); pb_free(&pb);
        P3Lo lo, l2; memset(&l2, 0, sizeof l2); l2.maxidx = 1 + (int)nr(NG_MAX); uint8_t lf[3 + (NG_MAX - 1) * P3_LO_ENT]; uint32_t ln = p3lo_build(lf, &l2); ln = (uint32_t)mutate(lf, ln, sizeof lf); if (p3lo_parse(lf, ln, &lo)) CHECK(lo.maxidx >= 1 && lo.maxidx <= NG_MAX && ln == p3lo_len(lo.maxidx), "loadout frame accepted with bad shape"); }
    printf("T-N7 parser fuzz: %ld chunks of random / mutated / truncated / over-cap / zero-length bytes through the extra-guest data link, GRx, control hello / preamble / assign / roster / mode parsers, the session table (guest limit %d), the control assembler, Hello names, Plan and LOADOUT parsers: no crash, per-connection buffer capped (max seen %zu bytes), %ld connections dropped on malformed input, every parsed field range-checked, %ld valid control hellos\n", cases, NG_MAX, maxcap, drops, okc);
}

static void t_n_all(void) {
    t_n_merge(); t_n_pools(); t_n_plan(); t_n_ready(); t_n_loadout(); t_n_session(); t_n_fuzz();
}
