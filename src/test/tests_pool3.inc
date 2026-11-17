// included by test.c after tests_more.inc: stage 5 (pool3) offline tests
// (a) attribution / sort rule on three simulated machines (300 random battles + mutant control), exec-time origin table
// (b) pool bookkeeping state machine: random interleavings of host/G1/G2 commands and ticks on three machine models
// (c) mode negotiation, control frames, POOL3CHECK

// ---------------------------------------------------------------- (a)
// Deploy commands must be executed in the same order (host < g1 < g2 by origin, then origin seq) on all machines; non-deploy commands
// (Pause/Menu_Hold keep the stage 4 tag) must be the same multiset per tick. viol counts exec-time origin/path violations.
static long compare_orders_p3(long *groups, long *viol) {
    for (int m = 0; m < 3; m++) qsort(ents[m], nent[m], sizeof(Ent), ent_cmp);
    long bad = 0, g = 0; *viol = 0;
    if (nent[0] != nent[1] || nent[0] != nent[2]) { CHECK(0, "p3: machines hold different command counts: %d %d %d", nent[0], nent[1], nent[2]); return 1; }
    // exec-time checks: every Deploy entry must resolve to the true origin; own commands go the mine path (side == ba9), foreign the partner path
    for (int m = 0; m < 3; m++) for (int i = 0; i < nent[m]; i++) {
        Ent *e = &ents[m][i]; if (!e->dep) continue;
        unsigned ba9 = m == 0 ? 0 : 1;
        if (e->org == m) { if ((unsigned)e->side != ba9) (*viol)++; continue; }   // mine path
        int o = -1; const char *why = "";
        if (!p3_exec_origin(m, (unsigned)e->side, e->key, ba9, &o, &why) || o != e->org) (*viol)++;
    }
    int i = 0;
    while (i < nent[0]) {
        int j = i; while (j < nent[0] && ents[0][j].tick == ents[0][i].tick) j++;
        // deploy subsequences must be identical sequences of ids; non-deploy multisets must be equal
        uint32_t seqd[3][64], multi[3][64]; int nd[3] = { 0, 0, 0 }, nn[3] = { 0, 0, 0 }; int ok = 1;
        for (int m = 0; m < 3; m++) {
            int k0 = 0; while (k0 < nent[m] && ents[m][k0].tick < ents[0][i].tick) k0++;
            for (int k = k0; k < nent[m] && ents[m][k].tick == ents[0][i].tick; k++) {
                if (ents[m][k].dep) { if (nd[m] < 64) seqd[m][nd[m]++] = ents[m][k].id; } else if (nn[m] < 64) multi[m][nn[m]++] = ents[m][k].id;
            }
            for (int a = 1; a < nn[m]; a++) for (int b = a; b > 0 && multi[m][b - 1] > multi[m][b]; b--) { uint32_t t = multi[m][b]; multi[m][b] = multi[m][b - 1]; multi[m][b - 1] = t; }
        }
        for (int m = 1; m < 3; m++) {
            if (nd[m] != nd[0] || nn[m] != nn[0]) ok = 0;
            else { for (int k = 0; k < nd[0]; k++) if (seqd[m][k] != seqd[0][k]) ok = 0; for (int k = 0; k < nn[0]; k++) if (multi[m][k] != multi[0][k]) ok = 0; }
        }
        if (j - i > 1) g++;
        bad += !ok; i = j;
    }
    *groups = g; return bad;
}

static void t_p3_attrib(void) {
    // exec-time origin table: exhaustive over machine / side byte / key origin; accepted set must be exactly the rule's set
    int accepted = 0, expect = 0;
    for (int m = 0; m < 3; m++) for (unsigned side = 0; side < 4; side++) for (unsigned o = 0; o < 4; o++) {
        unsigned ba9 = m == 0 ? 0 : 1; int org = -1; const char *why = "";
        int got = p3_exec_origin(m, side, (o << 24) | 7u, ba9, &org, &why);
        int want = 0;
        if (m == 0) want = side == 1 && (o == 1 || o == 2);
        if (m == 1) want = (side == 0 && o == 0) || (side == 2 && o == 2);
        if (m == 2) want = side == 0 && (o == 0 || o == 1);
        accepted += got; expect += want;
        CHECK(got == want, "p3_exec_origin(m=%d side=%u org=%u) = %d, want %d", m, side, o, got, want);
        if (got) CHECK(org == (int)o, "origin mismatch");
    }
    CHECK(accepted == expect && accepted == 6, "accepted %d tuples, want 6", accepted);
    // rule vs. table: every foreign deploy tag produced by the rule is accepted with the right origin; stage 4 tags (my_side) are rejected for foreign deploys
    for (int m = 1; m <= 2; m++) for (int o = 1; o <= 2; o++) if (o != m) {
        int s = p3_foreign_side(m, o, 1), org = -1; const char *why = "";
        CHECK(s >= 0 && p3_exec_origin(m, (unsigned)s, ((unsigned)o << 24) | 5u, 1, &org, &why) && org == o, "rule tag for m=%d o=%d not accepted", m, o);
        CHECK(!p3_exec_origin(m, 1, ((unsigned)o << 24) | 5u, 1, &org, &why), "stage 4 tag (my side) must not look like a partner-path entry");
        CHECK(p3_foreign_side(m, o, 0) == -1, "non-deploy commands must keep the stage 4 tag");
    }
    // 300 random three-machine battles with the NEW attribution (same generator as stage 4's T3)
    G_P3 = 1; G_P3_MUTANT = 0;
    long tot_bad = 0, tot_viol = 0, tot_groups = 0, tot_cmds = 0; int runs = 0;
    for (uint64_t seed = 1; seed <= 300; seed++) {
        int rc = (int)(seed % 4), sm = (int)((seed / 4) % 4), rb = (int)((seed / 16) % 4), fm = (seed % 3) == 0 ? 0 : (seed % 3) == 1 ? 1 : 3;
        BattleStat bs = run_random_battle(seed * 7919, 450, rc, sm, rb, fm, 1);
        tot_bad += bs.bad_patched; tot_viol += bs.bad_naive; tot_groups += bs.same_tick_groups; tot_cmds += bs.cmds; runs++;
        if (fails > 20) break;
    }
    printf("T-P3a %d random three-machine battles with pool3 attribution: %ld commands, %ld same-tick groups; tick groups with different deploy order / non-deploy multiset between machines: %ld; exec-time origin/path violations: %ld\n", runs, tot_cmds, tot_groups, tot_bad, tot_viol);
    CHECK(tot_bad == 0 && tot_viol == 0, "pool3 attribution: %ld ordering differences, %ld origin violations", tot_bad, tot_viol);
    // control: a wrong attribution (G2's deploy on G1 tagged side 0) MUST be detected
    G_P3_MUTANT = 1; long mb = 0, mv = 0;
    for (uint64_t seed = 1; seed <= 40; seed++) { BattleStat bs = run_random_battle(seed * 31337, 300, 0, 0, 0, 0, 1); mb += bs.bad_patched; mv += bs.bad_naive; }
    printf("T-P3a control (mutant tag): ordering differences %ld, origin violations %ld (both must be > 0)\n", mb, mv);
    CHECK(mb > 0 && mv > 0, "control: the mutant attribution was not detected (ordering %ld, violations %ld)", mb, mv);
    G_P3 = 0; G_P3_MUTANT = 0;
}

// ---------------------------------------------------------------- (b) bookkeeping state machine on machine models
typedef struct { PoolImg slot[2]; P3 p; int local; char log[8192]; size_t ll; } MM;
static void mm_log(void *ud, const char *fmt, ...) { MM *m = (MM *)ud; va_list ap; va_start(ap, fmt); size_t n = (size_t)vsnprintf(m->log + m->ll, sizeof m->log - m->ll, fmt, ap); va_end(ap); if (m->ll + n + 2 < sizeof m->log) { m->ll += n; m->log[m->ll++] = '\n'; m->log[m->ll] = 0; } }
static unsigned char g_pad_garbage = 0xA5;
static void mm_rd(void *ud, int s, PoolImg *o) {      // like the real env_rd: field-wise copy; struct padding (4 bytes after stock[]) is whatever was on the stack
    const PoolImg *i = &((MM *)ud)->slot[s]; memset(o, g_pad_garbage++, sizeof *o);
    memcpy(o->loadout, i->loadout, sizeof o->loadout); memcpy(o->stock, i->stock, sizeof o->stock); memcpy(o->rech, i->rech, sizeof o->rech); memcpy(o->spent, i->spent, sizeof o->spent);
}
static void mm_wr(void *ud, int s, const PoolImg *i) { ((MM *)ud)->slot[s] = *i; }
static void mm_swap(void *ud) { MM *m = (MM *)ud; PoolImg t = m->slot[0]; m->slot[0] = m->slot[1]; m->slot[1] = t; }
static void model_exec(PoolImg *p, unsigned kind) { unsigned k = kind % P3_NS; p->stock[k] = p->stock[k] >= 1.f ? p->stock[k] - 1.f : 0.f; p->spent[kind % P3_N] += 1.f; }
static void model_tick(PoolImg *p) {          // stand-in for FUN_140188d00: deterministic function of the pool only
    for (int i = 0; i < P3_N; i++) { p->rech[i]++; if (p->rech[i] >= 3 + (p->loadout[i] & 3)) { p->rech[i] = 0; if (p->stock[i] < 20.f) p->stock[i] += 1.f; } }
}
static void mm_tick(void *ud) { model_tick(&((MM *)ud)->slot[0]); }
static void rand_pool(PoolImg *p, uint64_t *rs) {
    memset(p, 0, sizeof *p);
    for (int i = 0; i < P3_N; i++) { *rs = *rs * 6364136223846793005ULL + 1; p->loadout[i] = (int64_t)((*rs >> 40) % 5); }
    for (int i = 0; i < P3_NS; i++) { *rs = *rs * 6364136223846793005ULL + 1; p->stock[i] = (float)((*rs >> 40) % 9); }
}
static uint64_t canon_hash(const MM *m) {      // what the game's hash reads: host-first by ba9
    const float *a = m->local == 0 ? m->slot[0].stock : m->slot[1].stock, *b = m->local == 0 ? m->slot[1].stock : m->slot[0].stock;
    float c[2 * P3_NS]; memcpy(c, a, sizeof(float) * P3_NS); memcpy(c + P3_NS, b, sizeof(float) * P3_NS);
    uint64_t h = 1469598103934665603ULL; const uint8_t *p = (const uint8_t *)c; for (size_t i = 0; i < sizeof c; i++) { h ^= p[i]; h *= 1099511628211ULL; } return h;
}
static int img_eq(const PoolImg *a, const PoolImg *b) { char d[64]; return p3_img_diff(a, b, d, sizeof d) == 0; }
static const PoolImg *mm_img(MM *m, int id) { return id == m->p.mine_cur ? &m->slot[0] : id == m->p.part_cur ? &m->slot[1] : &m->p.stor[id]; }

static void mm_cmd(MM *m, int origin, unsigned kind) {            // what the game does for one Deploy in the batch
    if (origin == m->local) model_exec(&m->slot[0], kind);          // mine path: executor directly
    else {                                                          // partner path: swap, executor, swap (each swap goes through the detour)
        p3_swap_pre(&m->p, SITE_EXEC_IN, origin); mm_swap(m); p3_swap_post(&m->p, SITE_EXEC_IN);
        model_exec(&m->slot[0], kind);
        p3_swap_pre(&m->p, SITE_EXEC_OUT, -1); mm_swap(m); p3_swap_post(&m->p, SITE_EXEC_OUT);
    }
}
static void mm_step(MM *m) {                                        // one sim step (lockstep branch)
    model_tick(&m->slot[0]);                                        // 3D4EAD: mine
    p3_swap_pre(&m->p, SITE_TICK_IN, -1); mm_swap(m); p3_swap_post(&m->p, SITE_TICK_IN);
    model_tick(&m->slot[0]);                                        // 188D00 on whatever the swap brought in
    p3_swap_pre(&m->p, SITE_TICK_OUT, -1); mm_swap(m); p3_swap_post(&m->p, SITE_TICK_OUT);   // post ticks the third pool itself
}
static uint64_t pool_hash_img(const PoolImg *p) { return p3_stock_hash(p->stock); }

static void t_p3_pools(void) {
    long battles = 0, events = 0, hashes = 0;
    for (uint64_t seed = 1; seed <= 400; seed++) {
        uint64_t rs = seed * 0x9E3779B97F4A7C15ULL;
        PoolImg H, G; rand_pool(&H, &rs); rand_pool(&G, &rs);
        PoolImg R[3]; R[0] = H; R[1] = G; R[2] = G;                // reference: three plain pools; G2 starts as a copy of the guest pool
        MM *M = (MM *)calloc(3, sizeof(MM));
        for (int k = 0; k < 3; k++) {
            M[k].local = k;
            if (k == 0) { M[k].slot[0] = H; M[k].slot[1] = G; } else { M[k].slot[0] = G; M[k].slot[1] = H; }   // the game's Start: host (mine,partner)=(H,G), guests (G,H)
            M[k].p.env.ud = &M[k]; M[k].p.env.rd = mm_rd; M[k].p.env.wr = mm_wr; M[k].p.env.swap = mm_swap; M[k].p.env.tick = mm_tick; M[k].p.env.logf = mm_log;
            p3_init(&M[k].p, k);
        }
        int steps = 60 + (int)(seed % 50);
        for (int s = 0; s < steps; s++) {
            rs = rs * 6364136223846793005ULL + 1; int ncmd = (int)((rs >> 33) % 4);
            for (int c = 0; c < ncmd; c++) {                         // canonical order: host < g1 < g2: generate sorted origins
                rs = rs * 6364136223846793005ULL + 1; int origin = (int)((rs >> 33) % 3); unsigned kind = (unsigned)((rs >> 20) % 40);
                for (int k = 0; k < 3; k++) mm_cmd(&M[k], origin, kind);
                model_exec(&R[origin], kind); events++;
            }
            for (int k = 0; k < 3; k++) mm_step(&M[k]);
            for (int i = 0; i < 3; i++) model_tick(&R[i]);
            if (s % 3 == 0) {                                        // game hash tick: canonical presentation, P_g2 hash, restore
                uint64_t hh[3], h2[3];
                for (int k = 0; k < 3; k++) { p3_hash_pre(&M[k].p); hh[k] = canon_hash(&M[k]); h2[k] = p3_pool_hash(&M[k].p, POOL_G2); p3_hash_post(&M[k].p); }
                float ref[2 * P3_NS]; memcpy(ref, R[0].stock, sizeof(float) * P3_NS); memcpy(ref + P3_NS, R[1].stock, sizeof(float) * P3_NS);
                uint64_t rh = 1469598103934665603ULL; const uint8_t *pp = (const uint8_t *)ref; for (size_t i = 0; i < sizeof ref; i++) { rh ^= pp[i]; rh *= 1099511628211ULL; }
                CHECK(hh[0] == hh[1] && hh[1] == hh[2] && hh[0] == rh, "seed %llu step %d: canonical game hash differs between machines / from the reference (%016llx %016llx %016llx ref %016llx)", (unsigned long long)seed, s, (unsigned long long)hh[0], (unsigned long long)hh[1], (unsigned long long)hh[2], (unsigned long long)rh);
                CHECK(h2[0] == h2[1] && h2[1] == h2[2] && h2[0] == pool_hash_img(&R[2]), "seed %llu step %d: P_g2 hash differs", (unsigned long long)seed, s);
                hashes++;
            }
            for (int k = 0; k < 3; k++) {                            // after every step: mine slot is the local pool, nothing open, all three pools equal the reference
                CHECK(M[k].p.mine_cur == k && !M[k].p.nest && !M[k].p.in_tick && !M[k].p.hash_open && !M[k].p.broken, "seed %llu machine %d: tracker state wrong after step %d: mine_cur=%d part_cur=%d nest=%d in_tick=%d broken=%d log=%s", (unsigned long long)seed, k, s, M[k].p.mine_cur, M[k].p.part_cur, M[k].p.nest, M[k].p.in_tick, M[k].p.broken, M[k].log);
                CHECK(img_eq(&M[k].slot[0], mm_img(&M[k], k)) && img_eq(&M[k].slot[0], &R[k]), "seed %llu machine %d: mine slot is not the local pool / differs from reference after step %d", (unsigned long long)seed, k, s);
                for (int id = 0; id < 3; id++) CHECK(img_eq(mm_img(&M[k], id), &R[id]), "seed %llu machine %d: pool %d differs from the reference after step %d", (unsigned long long)seed, k, id, s);
            }
            if (fails > 10) { free(M); return; }
        }
        for (int k = 0; k < 3; k++) {
            CHECK(M[k].p.n_swap % 2 == 0, "machine %d: odd number of swaps (%llu): unbalanced", k, (unsigned long long)M[k].p.n_swap);
            CHECK(M[k].ll == 0, "machine %d logged during a clean battle: %s", k, M[k].log);
            CHECK(M[k].p.n_tick_third == (uint64_t)steps, "machine %d third-pool ticks %llu != steps %d", k, (unsigned long long)M[k].p.n_tick_third, steps);
        }
        free(M); battles++;
    }
    printf("T-P3b pool bookkeeping: %ld random battles (%ld commands over host/g1/g2 interleaved with ticks, %ld hash presentations): every machine's P_host/P_g1/P_g2 == the reference pools after every step, canonical game-hash and P_g2 hash identical on all three, swaps balanced, third pool ticked once per step\n", battles, events, hashes);
    // invariant violation path: logged once, substitution disabled, slots untouched afterwards
    MM *m = (MM *)calloc(1, sizeof(MM)); uint64_t rs = 77; PoolImg H, G; rand_pool(&H, &rs); rand_pool(&G, &rs);
    m->local = 1; m->slot[0] = G; m->slot[1] = H;
    m->p.env.ud = m; m->p.env.rd = mm_rd; m->p.env.wr = mm_wr; m->p.env.swap = mm_swap; m->p.env.tick = mm_tick; m->p.env.logf = mm_log;
    p3_init(&m->p, 1);
    p3_swap_pre(&m->p, SITE_EXEC_IN, 1);                           // origin == local: violation
    p3_swap_pre(&m->p, SITE_TICK_OUT, -1);                         // another one: must not log again
    PoolImg s0 = m->slot[0], s1 = m->slot[1];
    p3_swap_post(&m->p, SITE_EXEC_IN); p3_hash_pre(&m->p); p3_hash_post(&m->p); p3_swap_pre(&m->p, SITE_EXEC_IN, 2); p3_swap_post(&m->p, SITE_TICK_OUT);
    int nviol = 0; for (const char *q = m->log; (q = strstr(q, "POOL3 INVARIANT VIOLATION")); q++) nviol++;
    CHECK(m->p.broken && nviol == 1, "violation logged %d times, broken=%d", nviol, m->p.broken);
    CHECK(!memcmp(&s0, &m->slot[0], sizeof s0) && !memcmp(&s1, &m->slot[1], sizeof s1), "slots changed after the violation (substitution must stop)");
    free(m);
    // unbalanced use is caught: exec swap-out without swap-in, hash inside a window
    m = (MM *)calloc(1, sizeof(MM)); m->local = 0; m->slot[0] = H; m->slot[1] = G;
    m->p.env.ud = m; m->p.env.rd = mm_rd; m->p.env.wr = mm_wr; m->p.env.swap = mm_swap; m->p.env.tick = mm_tick; m->p.env.logf = mm_log;
    p3_init(&m->p, 0); p3_swap_pre(&m->p, SITE_EXEC_OUT, -1);
    CHECK(m->p.broken, "exec swap-out without a swap-in was not flagged");
    free(m);
    // the selftest-style check: a swap that does NOT leave the loaded image in the mine slot (wrong layout assumption) is detected at swap-in
    m = (MM *)calloc(1, sizeof(MM)); m->local = 0; m->slot[0] = H; m->slot[1] = G;
    m->p.env.ud = m; m->p.env.rd = mm_rd; m->p.env.wr = mm_wr; m->p.env.swap = mm_swap; m->p.env.tick = mm_tick; m->p.env.logf = mm_log;
    p3_init(&m->p, 0); p3_swap_pre(&m->p, SITE_EXEC_IN, 2); /* game swap that forgets one field */ { PoolImg a = m->slot[0], b = m->slot[1]; m->slot[0] = b; m->slot[1] = a; m->slot[0].spent[3] += 1; } p3_swap_post(&m->p, SITE_EXEC_IN);
    CHECK(m->p.broken, "a swap whose result differs from the loaded image was not flagged");
    free(m);
}

// ---------------------------------------------------------------- (c) negotiation, control frames, POOL3CHECK
static void t_p3_neg(void) {
    char why[300]; P3Neg N; memset(&N, 0, sizeof N); N.tag = 0xABCD; N.host_want = 1; N.host_ok = 1;
    N.g[1] = (P3Peer){ 1, 1, 1, 0xABCD }; N.g[2] = (P3Peer){ 1, 1, 1, 0xABCD };
    CHECK(p3neg_decide(&N, 1, 1, why, sizeof why) == 1, "all agree should enable: %s", why);
    N.g[2].present = 0; CHECK(p3neg_decide(&N, 1, 0, why, sizeof why) == 1, "G2 not joined, g1 agrees: ON expected (%s)", why);
    CHECK(p3neg_decide(&N, 1, 1, why, sizeof why) == 0 && strstr(why, "guest 2"), "G2 joined to the game but silent must disable: %s", why);
    N.g[2] = (P3Peer){ 1, 0, 1, 0xABCD }; CHECK(p3neg_decide(&N, 1, 1, why, sizeof why) == 0 && strstr(why, "guest 2") && strstr(why, "off"), "G2 flag off: %s", why);
    N.g[2] = (P3Peer){ 1, 1, 0, 0xABCD }; CHECK(p3neg_decide(&N, 1, 1, why, sizeof why) == 0 && strstr(why, "verification"), "G2 not verified: %s", why);
    N.g[2] = (P3Peer){ 1, 1, 1, 0x1234 }; CHECK(p3neg_decide(&N, 1, 1, why, sizeof why) == 0 && strstr(why, "different"), "G2 tag mismatch: %s", why);
    N.g[2] = (P3Peer){ 1, 1, 1, 0xABCD }; N.g[1].present = 0;
    CHECK(p3neg_decide(&N, 1, 1, why, sizeof why) == 0 && strstr(why, "guest 1"), "G1 connected but silent: %s", why);
    CHECK(p3neg_decide(&N, 0, 1, why, sizeof why) == 1, "no S1 (solo host) and g2 ok: ON expected (%s)", why);
    N.g[1] = (P3Peer){ 1, 1, 1, 0xABCD }; N.host_want = 0; CHECK(p3neg_decide(&N, 1, 1, why, sizeof why) == 0 && strstr(why, "host"), "host flag off: %s", why);
    N.host_want = 1; N.host_ok = 0; CHECK(p3neg_decide(&N, 1, 1, why, sizeof why) == 0 && strstr(why, "verification"), "host not verified: %s", why);
    CHECK(p3neg_peer_ok(&N, 1) && p3neg_peer_ok(&N, 2), "peer_ok");
    // frames round trip through the frame assembler
    uint8_t f[32]; RBuf stream; memset(&stream, 0, sizeof stream);
    uint32_t n = p3_enc_hello(f, 2, 1, 1, 0xCAFEBABEu); put_frame(&stream, f, n);
    n = p3_enc_mode(f, 1, 1); put_frame(&stream, f, n);
    n = p3_enc_hash(f, 12345, 0x1122334455667788ULL); put_frame(&stream, f, n);
    FrameAsm a; memset(&a, 0, sizeof a); for (size_t i = 0; i < stream.len; i++) fa_feed(&a, stream.p + i, 1);     // byte at a time
    const uint8_t *g; uint32_t gl; int got = 0;
    while (fa_next(&a, &g, &gl) == 1) {
        if (got == 0) CHECK(g[0] == K_P3_HELLO && gl == 8 && g[1] == 2 && g[2] == 1 && g[3] == 1 && rd32(g + 4) == 0xCAFEBABEu, "hello decode");
        if (got == 1) CHECK(g[0] == K_P3_MODE && gl == 3 && g[1] == 1 && g[2] == 1, "mode decode");
        if (got == 2) CHECK(g[0] == K_P3_HASH && gl == 17 && (int64_t)rd64(g + 1) == 12345 && rd64(g + 9) == 0x1122334455667788ULL, "hash decode");
        got++;
    }
    CHECK(got == 3, "decoded %d control frames", got);
    // private control kinds never collide with game kinds / existing private kinds
    CHECK(K_P3_HELLO > K_MAP_ACK && K_P3_FAULT < 0xF5 && K_P3_HELLO != K_ORIGIN, "control kind numbering");
    // POOL3CHECK
    sim_setup(0, 0, 0, 1, 5); loglen = 0; logbuf[0] = 0;
    RL->g2_live = 1;
    relay_p3_note(RL, 0, 30, 0xAAULL); relay_p3_note(RL, 1, 30, 0xAAULL); CHECK(!strstr(logbuf, "POOL3CHECK"), "check must wait for g2 while g2 is live");
    relay_p3_note(RL, 2, 30, 0xAAULL); CHECK(strstr(logbuf, "POOL3CHECK tick=30 host=00000000000000aa g1=00000000000000aa g2=00000000000000aa MATCH"), "MATCH line: %s", logbuf);
    relay_p3_note(RL, 2, 30, 0xBBULL); { int c = 0; for (const char *q = logbuf; (q = strstr(q, "POOL3CHECK")); q++) c++; CHECK(c == 1, "a duplicate hash must not re-log (%d)", c); }
    loglen = 0; logbuf[0] = 0;
    relay_p3_note(RL, 1, 60, 0x11ULL); relay_p3_note(RL, 2, 60, 0x22ULL); relay_p3_note(RL, 0, 60, 0x11ULL);
    CHECK(strstr(logbuf, "POOL3CHECK tick=60") && strstr(logbuf, "MISMATCH") && RL->p3_mismatch == 1, "g2 mismatch must be reported: %s", logbuf);
    loglen = 0; logbuf[0] = 0; RL->g2_live = 0;
    relay_p3_note(RL, 0, 90, 0x5ULL); relay_p3_note(RL, 1, 90, 0x6ULL);
    CHECK(strstr(logbuf, "POOL3CHECK tick=90 host=0000000000000005 g1=0000000000000006 g2=- MISMATCH"), "host/g1 only (no G2): %s", logbuf);
    // merge rule: with pool3 ON a G2 that did not announce must not merge; with pool3 OFF stage 4 behaviour is unchanged
    for (int mode = 0; mode < 3; mode++) {
        sim_setup(0, 0, 0, 1, 9); RL->p3_on = mode != 0; RL->p3_g2_ok = mode == 2;
        handshake_and_start(0);
        int want = mode != 1;
        CHECK(RL->merge == want, "merge rule mode %d: merge=%d want %d", mode, RL->merge, want);
    }
    printf("T-P3c mode negotiation matrix, control frames, POOL3CHECK MATCH/MISMATCH, merge gate done\n");
}

// the first real battle: G2 local, 261 ticks with third-pool ticking and a hash presentation every 30 ticks, then one G1-origin Deploy
static void t_p3_g2_261(void) {
    uint64_t rs = 261; PoolImg H, G; rand_pool(&H, &rs); rand_pool(&G, &rs);
    MM *m = (MM *)calloc(1, sizeof(MM)); m->local = 2; m->slot[0] = G; m->slot[1] = H;
    m->p.env.ud = m; m->p.env.rd = mm_rd; m->p.env.wr = mm_wr; m->p.env.swap = mm_swap; m->p.env.tick = mm_tick; m->p.env.logf = mm_log; m->p.lenient = 0;
    p3_init(&m->p, 2);
    for (int t = 1; t <= 261; t++) {
        mm_step(m);
        if (t % 30 == 0) { p3_hash_pre(&m->p); (void)canon_hash(m); (void)p3_pool_hash(&m->p, POOL_G2); p3_hash_post(&m->p); }
    }
    uint64_t places = m->p.n_place;
    mm_cmd(m, POOL_G1, 3);
    CHECK(!m->p.broken && m->ll == 0, "G2 261-tick scenario: first G1-origin Deploy tripped the invariant: %s", m->log);
    CHECK(places > 261 / 30 * 2, "expected extra placements from the hash presentations on G2 (places=%llu)", (unsigned long long)places);
    free(m);
    // non-strict mode: a failed comparison is logged with a diff but substitution continues; structural violations still disable
    m = (MM *)calloc(1, sizeof(MM)); m->local = 0; m->slot[0] = H; m->slot[1] = G;
    m->p.env.ud = m; m->p.env.rd = mm_rd; m->p.env.wr = mm_wr; m->p.env.swap = mm_swap; m->p.env.tick = mm_tick; m->p.env.logf = mm_log; m->p.lenient = 1;
    p3_init(&m->p, 0); p3_swap_pre(&m->p, SITE_EXEC_IN, 2);
    { PoolImg a = m->slot[0], b = m->slot[1]; m->slot[0] = b; m->slot[1] = a; m->slot[0].spent[3] += 1; m->slot[0].stock[5] += 2; }
    p3_swap_post(&m->p, SITE_EXEC_IN);
    CHECK(!m->p.broken && strstr(m->log, "POOL3 COMPARE MISMATCH") && strstr(m->log, "spent[3]") && strstr(m->log, "stock[5]") && strstr(m->log, "tracker before"), "non-strict: diff must be logged and substitution continue: %s", m->log);
    p3_swap_pre(&m->p, SITE_EXEC_OUT, -1); p3_swap_post(&m->p, SITE_EXEC_OUT);   // balanced: fine
    p3_swap_pre(&m->p, SITE_EXEC_OUT, -1);                      // nest imbalance: structural, disables even in non-strict mode
    CHECK(m->p.broken, "structural violation must disable in non-strict mode");
    free(m);
}

static void t_pool3(void) {
    t_p3_neg();
    t_p3_attrib();
    t_p3_pools();
    t_p3_g2_261();
}
