// included by test.c after tests_plan3.inc: stage 7 offline tests for bar7.h (battle bar slots of a guest = the guest's own abilities)
// The game side is a model of FUN_14008bb20 (bar7_model_reconcile, read from the decompile). What is verified offline: the formatter, the repair decision,
// that the levels (= part of the pool image every machine holds identically) are never changed by the repair, and that on three machine models every bar ends up
// equal to its own player's levels. Whether the game really behaves like the model is what the live BAR log line is for.
static const uint8_t B7_I2T[BAR7_LV] = { 9, 1, 12, 11, 10, 18, 19, 23, 24, 25, 34, 35, 36, 29, 37, 38, 39, 40, 41 };   // 0x60b0c0 of the game exe
static const uint8_t B7_I2S[BAR7_LV] = { 8, 0, 7, 10, 9, 14, 16, 20, 21, 22, 31, 32, 33, 26, 34, 35, 36, 37, 38 };      // Loadout_Item -> Stock_Item
typedef struct { uint8_t slots[BAR7_SLOTS]; int64_t lv[BAR7_LV]; int n_reconcile, n_wr; } B7M;
static void b7_rd(void *ud, int64_t *o) { memcpy(o, ((B7M *)ud)->lv, sizeof ((B7M *)ud)->lv); }
static void b7_wr(void *ud, const int64_t *i) { B7M *m = (B7M *)ud; memcpy(m->lv, i, sizeof m->lv); m->n_wr++; }
static void b7_rec(void *ud) { B7M *m = (B7M *)ud; m->n_reconcile++; bar7_model_reconcile(m->slots, m->lv, B7_I2T); }
static uint64_t B7_rs = 99;
static unsigned b7r(unsigned n) { B7_rs = B7_rs * 6364136223846793005ULL + 1442695040888963407ULL; return (unsigned)((B7_rs >> 33) % n); }
static void b7_rand_lv(int64_t *lv, int nitems) {
    memset(lv, 0, BAR7_LV * 8); for (int i = 0; i < nitems; i++) lv[b7r(BAR7_LV)] = 1 + b7r(3);
}
static int b7_in_bar(const uint8_t *slots, uint8_t tool) { for (int i = 0; i < BAR7_SLOTS; i++) if (slots[i] == tool) return 1; return 0; }
static int b7_nslots(const uint8_t *slots) { int n = 0; for (int i = 0; i < BAR7_SLOTS; i++) n += slots[i] != 0; return n; }

static void t_bar7(void) {
    // (1) the live case from the failing session: host = Police+Heli, G1 = Police+Bomber(air strike), G2 = Police x3
    {
        int64_t lh[BAR7_LV] = {0}, l1[BAR7_LV] = {0}, l2[BAR7_LV] = {0}; lh[1] = 1; lh[2] = 1; l1[1] = 1; l1[0] = 1; l2[1] = 3;
        // G2's own bar before Start (set on its loadout screen): reconcile with its own levels
        B7M g2; memset(&g2, 0, sizeof g2); memcpy(g2.lv, l2, sizeof l2); bar7_model_reconcile(g2.slots, g2.lv, B7_I2T);
        CHECK(b7_nslots(g2.slots) == 1 && g2.slots[0] == 1, "G2's own bar from its loadout screen must be [Police]");
        // the game's Start: mine levels := G1's gitem, then reconcile (this is what happened live)
        memcpy(g2.lv, l1, sizeof l1); bar7_model_reconcile(g2.slots, g2.lv, B7_I2T);
        float st[P3_NS] = {0}; st[0] = 60;
        char b[400]; int bad = bar7_fmt(b, sizeof b, "g2", g2.slots, l2 /* the pool the DLL installs next */, B7_I2T, B7_I2S, st, P3_NS);
        CHECK(bad == 1 && strstr(b, "stray{Bomber}") && strstr(b, "slots{Police=3,Bomber=0}") && strstr(b, "check=MISMATCH"), "the observed bug (G2 bar has the air strike with level 0 after the pool install) must be flagged: %s", b);
        // the DLL installs P_g2 (levels = G2's) and repairs
        int64_t pre[BAR7_LV]; memcpy(pre, g2.lv, sizeof pre); memcpy(g2.lv, l2, sizeof l2);
        Bar7Env e = { &g2, b7_rd, b7_wr, b7_rec };
        int r = bar7_fix(&e, pre); CHECK(r == 1 && g2.n_reconcile == 1 && g2.n_wr == 0, "repair on G2: r=%d reconciles=%d", r, g2.n_reconcile);
        bad = bar7_fmt(b, sizeof b, "g2", g2.slots, g2.lv, B7_I2T, B7_I2S, st, P3_NS);
        CHECK(bad == 0 && !strcmp(b, "BAR local=g2 slots{Police=3} stock{Police=60} check=OK"), "G2's bar after the repair: %s", b);
        CHECK(!memcmp(g2.lv, l2, sizeof l2), "levels must stay G2's");
        // host and G1: the pool install does not change their mine levels -> nothing is done
        B7M h; memset(&h, 0, sizeof h); memcpy(h.lv, lh, sizeof lh); bar7_model_reconcile(h.slots, h.lv, B7_I2T);
        B7M g1; memset(&g1, 0, sizeof g1); memcpy(g1.lv, l1, sizeof l1); bar7_model_reconcile(g1.slots, g1.lv, B7_I2T);
        B7M *two[2] = { &h, &g1 }; int64_t *lvs[2] = { lh, l1 };
        for (int i = 0; i < 2; i++) {
            int64_t p2[BAR7_LV]; memcpy(p2, two[i]->lv, sizeof p2); Bar7Env e2 = { two[i], b7_rd, b7_wr, b7_rec };
            CHECK(bar7_fix(&e2, p2) == 0 && two[i]->n_reconcile == 0, "host/G1: repair must not run");
            bad = bar7_fmt(b, sizeof b, i ? "g1" : "host", two[i]->slots, lvs[i], B7_I2T, B7_I2S, NULL, 0);
            CHECK(bad == 0, "%s", b);
        }
        CHECK(h.slots[0] == 1 && h.slots[1] == 12 && g1.slots[0] == 9 && g1.slots[1] == 1, "host bar [Police,Heli], G1 bar [Bomber,Police] (new items are appended in Loadout_Item order)");
    }
    // (2) random: three machines, G1's and G2's levels differ arbitrarily (also: G2 picks something G1 did not; G1 picks 0..3 items; > 7 items -> bar full)
    long cases = 0, stray_without_fix = 0, missing_without_fix = 0, full = 0, zeroed_restored = 0, noop = 0;
    for (int it = 0; it < 4000; it++) {
        int n1 = (int)b7r(4), n2 = 1 + (int)b7r(it % 5 == 0 ? 12 : 5);
        int64_t l1[BAR7_LV], l2[BAR7_LV], lo[BAR7_LV]; b7_rand_lv(l1, n1); b7_rand_lv(l2, n2); b7_rand_lv(lo, 1 + (int)b7r(4));   // lo = what G2 had on the bar from an earlier visit of its loadout screen
        B7M g2; memset(&g2, 0, sizeof g2); memcpy(g2.lv, lo, sizeof lo); bar7_model_reconcile(g2.slots, g2.lv, B7_I2T);    // earlier arrangement (levels possibly zeroed by a full bar, like the game)
        memcpy(g2.lv, l1, sizeof l1); bar7_model_reconcile(g2.slots, g2.lv, B7_I2T);                                          // the game's Start with G1's levels
        int64_t pre[BAR7_LV]; memcpy(pre, g2.lv, sizeof pre);
        memcpy(g2.lv, l2, sizeof l2);                                                                                          // pool install: mine = P_g2
        B7M nofix = g2;
        // control: without the repair the bar can be wrong (stray slot of G1's, or G2's ability missing)
        for (int i = 0; i < BAR7_SLOTS; i++) if (nofix.slots[i]) { int k = bar7_item_of_tool(B7_I2T, nofix.slots[i]); if (l2[k] <= 0) { stray_without_fix++; break; } }
        for (int k = 0; k < BAR7_LV; k++) if (l2[k] > 0 && !b7_in_bar(nofix.slots, B7_I2T[k])) { missing_without_fix++; break; }
        Bar7Env e = { &g2, b7_rd, b7_wr, b7_rec };
        int r = bar7_fix(&e, pre);
        int same = !memcmp(pre, l2, sizeof pre);
        CHECK((r == 0) == same, "fix returned %d with same=%d", r, same);
        noop += r == 0;
        CHECK(!memcmp(g2.lv, l2, sizeof l2), "case %d: the repair changed the levels (pool image would differ between machines)", it);
        int expect_n = 0; for (int k = 0; k < BAR7_LV; k++) expect_n += l2[k] > 0;
        int want = expect_n > BAR7_SLOTS ? BAR7_SLOTS : expect_n;
        if (!same || 1) {
            int stray = 0; for (int i = 0; i < BAR7_SLOTS; i++) if (g2.slots[i]) { int k = bar7_item_of_tool(B7_I2T, g2.slots[i]); if (k < 0 || l2[k] <= 0) stray++; }
            if (!same) CHECK(stray == 0, "case %d: stray slot remains after the repair", it);
            if (!same) CHECK(b7_nslots(g2.slots) == want, "case %d: %d slots, expected %d", it, b7_nslots(g2.slots), want);
            if (!same && expect_n <= BAR7_SLOTS) for (int k = 0; k < BAR7_LV; k++) if (l2[k] > 0) CHECK(b7_in_bar(g2.slots, B7_I2T[k]), "case %d: G2's own ability %s missing from the bar", it, bar7_tool_name(B7_I2T[k]));
        }
        if (expect_n > BAR7_SLOTS) { full++; if (!same) zeroed_restored += g2.n_wr; }
        cases++;
        if (fails > 20) break;
    }
    CHECK(stray_without_fix > 200 && missing_without_fix > 100, "control: without the repair the model must show stray (%ld) and missing (%ld) slots, else the test cannot detect a missing fix", stray_without_fix, missing_without_fix);
    // (3) mutants: a repair that does not restore zeroed levels is caught; a repair that always runs the reconcile is caught by the no-op check
    {
        int64_t l1[BAR7_LV] = {0}, l2[BAR7_LV] = {0}; for (int k = 0; k < 9; k++) l2[k] = 1;   // 9 abilities, bar holds 7
        B7M g2; memset(&g2, 0, sizeof g2); l1[1] = 1; memcpy(g2.lv, l1, sizeof l1); bar7_model_reconcile(g2.slots, g2.lv, B7_I2T);
        int64_t pre[BAR7_LV]; memcpy(pre, g2.lv, sizeof pre); memcpy(g2.lv, l2, sizeof l2);
        Bar7Env e = { &g2, b7_rd, b7_wr, b7_rec }; int r = bar7_fix(&e, pre);
        CHECK(r == 2 && g2.n_wr == 1 && !memcmp(g2.lv, l2, sizeof l2), "full bar: the zeroed levels must be put back (r=%d wr=%d)", r, g2.n_wr);
        B7M raw; memset(&raw, 0, sizeof raw); memcpy(raw.slots, g2.slots, sizeof raw.slots); memcpy(raw.lv, l2, sizeof l2); bar7_model_reconcile(raw.slots, raw.lv, B7_I2T);
        CHECK(memcmp(raw.lv, l2, sizeof l2) != 0, "mutant control: a bare reconcile on a full bar does change the levels (that is why the repair restores them)");
        char b[500]; float st[P3_NS] = {0}; int bad = bar7_fmt(b, sizeof b, "g2", g2.slots, g2.lv, B7_I2T, B7_I2S, st, P3_NS);
        CHECK(bad == 2 && strstr(b, "missing{") && strstr(b, "check=MISMATCH"), "full bar: the two abilities that do not fit are reported as missing: %s", b);
    }
    printf("T-P7 battle bar slots: live case (host [Police,Heli], G1 [Police,Bomber], G2 [Police=3]) reproduced and repaired (stray slot flagged, then BAR line check=OK); %ld random three-machine cases: bar = own abilities, levels (pool image) never changed by the repair, %ld no-ops (levels same), %ld full-bar cases (%ld level restores); control: %ld stray / %ld missing slots without the repair\n", cases, noop, full, zeroed_restored, stray_without_fix, missing_without_fix);
}
