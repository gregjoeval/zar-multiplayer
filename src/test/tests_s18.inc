// included by test.c: stage 18 tests - the run-time API (rtapi.h): state machine, time-limited decisions, address / key checks, zar.ini merge fuzz, test-control parser,
// and the session reset (modelreset.h): a second session in the same process must behave exactly like the first one in a fresh process.
#include "../mod/modcore.h"
#include "../mod/rtapi.h"
#include "../mod/modelreset.h"

static uint64_t s18_rs = 88172645463325252ULL;
static uint32_t s18r(uint32_t m) { s18_rs ^= s18_rs << 13; s18_rs ^= s18_rs >> 7; s18_rs ^= s18_rs << 17; return m ? (uint32_t)((s18_rs >> 11) % m) : 0; }

// ---------------------------------------------------------------- state machine
static void s18_sm_table(void) {
    // expected result of each request in each internal state: 0 = accepted, else the refusal; and the state after an accepted request
    struct { int st; int host, join, leave, cancel; int after_host, after_join, after_leave, after_cancel, pend_leave; } T[] = {
        { AS_IDLE,          0, 0, ZF_WRONG_STATE, ZF_WRONG_STATE, AS_HOST_STARTING, AS_CONNECTING, -1, -1, 0 },
        { AS_FAILED,        0, 0, ZF_WRONG_STATE, ZF_WRONG_STATE, AS_HOST_STARTING, AS_CONNECTING, -1, -1, 0 },
        { AS_HOST_STARTING, ZF_WRONG_STATE, ZF_WRONG_STATE, 0, ZF_WRONG_STATE, -1, -1, AS_LEAVING, -1, ZF_NONE },
        { AS_HOSTING,       ZF_WRONG_STATE, ZF_WRONG_STATE, 0, ZF_WRONG_STATE, -1, -1, AS_LEAVING, -1, ZF_NONE },
        { AS_CONNECTING,    ZF_WRONG_STATE, ZF_WRONG_STATE, 0, 0, -1, -1, AS_LEAVING, AS_LEAVING, ZF_CANCELLED },
        { AS_JOINED,        ZF_WRONG_STATE, ZF_WRONG_STATE, 0, ZF_WRONG_STATE, -1, -1, AS_LEAVING, -1, ZF_NONE },
        { AS_LEAVING,       ZF_WRONG_STATE, ZF_WRONG_STATE, ZF_WRONG_STATE, ZF_WRONG_STATE, -1, -1, -1, -1, 0 },
    };
    for (unsigned i = 0; i < sizeof T / sizeof *T; i++) {
        for (int rq = 0; rq < 4; rq++) {
            ApiSm s; ap_init(&s); s.st = T[i].st; s.fail = T[i].st == AS_FAILED ? ZF_UNREACHABLE : ZF_NONE; s.players = 3; s.my_index = 2; uint32_t seq0 = s.seq;
            int rc = rq == 0 ? ap_req_host(&s) : rq == 1 ? ap_req_join(&s) : rq == 2 ? ap_req_leave(&s) : ap_req_cancel(&s);
            int want = rq == 0 ? T[i].host : rq == 1 ? T[i].join : rq == 2 ? T[i].leave : T[i].cancel;
            CHECK(rc == want, "S18 sm: state %d request %d: got %d want %d", T[i].st, rq, rc, want);
            if (rc) { CHECK(s.st == T[i].st && s.seq == seq0, "S18 sm: refused request %d changed state %d -> %d / seq", rq, T[i].st, s.st); continue; }
            int after = rq == 0 ? T[i].after_host : rq == 1 ? T[i].after_join : rq == 2 ? T[i].after_leave : T[i].after_cancel;
            CHECK(s.st == after, "S18 sm: state %d request %d -> %d, want %d", T[i].st, rq, s.st, after);
            CHECK(s.seq != seq0, "S18 sm: accepted request did not bump seq");
            if (rq >= 2) CHECK(s.pend_fail == T[i].pend_leave, "S18 sm: state %d leave/cancel pend_fail %d want %d", T[i].st, s.pend_fail, T[i].pend_leave);
            if (rq < 2) CHECK(s.fail == ZF_NONE && s.players == 0 && s.my_index == -1, "S18 sm: a new start must clear the previous failure / roster");
        }
    }
}
static void s18_sm_events(void) {
    ApiSm s; ap_init(&s);
    CHECK(ap_public(&s) == ZS_IDLE, "S18 idle public");
    CHECK(!ap_ev_host_ready(&s) && !ap_ev_joined(&s, 1) && s.st == AS_IDLE, "S18 events in idle are ignored");
    ap_ev_players(&s, 5); CHECK(s.players == 0, "S18 players ignored in idle");
    CHECK(!ap_ev_fail(&s, ZF_UNREACHABLE) && s.st == AS_IDLE, "S18 fail in idle does not start a teardown");
    // host path
    CHECK(ap_req_host(&s) == 0 && ap_public(&s) == ZS_STARTING_HOST, "S18 host starting");
    CHECK(!ap_ev_joined(&s, 1), "S18 joined ignored while starting host");
    CHECK(ap_ev_host_ready(&s) && ap_public(&s) == ZS_HOSTING_WAIT && s.my_index == 0 && s.players == 1, "S18 hosting waiting");
    ap_ev_players(&s, 3); CHECK(ap_public(&s) == ZS_HOSTING && s.players == 3, "S18 hosting with players");
    ap_ev_players(&s, 1); CHECK(ap_public(&s) == ZS_HOSTING_WAIT, "S18 back to waiting when the guests left");
    CHECK(!ap_ev_host_ready(&s), "S18 host_ready twice ignored");
    CHECK(ap_req_leave(&s) == 0 && ap_public(&s) == ZS_LEAVING, "S18 leaving");
    ap_ev_players(&s, 4); CHECK(s.players == 1, "S18 players ignored while leaving");
    ap_ev_left(&s); CHECK(ap_public(&s) == ZS_IDLE && s.players == 0 && s.fail == ZF_NONE, "S18 idle after a plain leave");
    // join failure path, failure persists until the next start
    CHECK(ap_req_join(&s) == 0 && ap_public(&s) == ZS_CONNECTING, "S18 connecting");
    CHECK(ap_ev_fail(&s, ZF_WRONG_KEY) == 1 && ap_public(&s) == ZS_LEAVING, "S18 a setup failure needs a teardown");
    CHECK(ap_ev_fail(&s, ZF_HOST_GONE) == 0 && s.pend_fail == ZF_WRONG_KEY, "S18 the first failure reason wins");
    ap_ev_left(&s); CHECK(ap_public(&s) == ZS_FAILED && s.fail == ZF_WRONG_KEY, "S18 failed(wrong key)");
    ap_ev_left(&s); CHECK(ap_public(&s) == ZS_FAILED, "S18 ap_ev_left outside leaving does nothing");
    CHECK(ap_req_leave(&s) == ZF_WRONG_STATE, "S18 nothing to leave after a failure");
    CHECK(ap_req_join(&s) == 0 && s.fail == ZF_NONE, "S18 retry clears the failure");
    CHECK(ap_ev_joined(&s, 3) && ap_public(&s) == ZS_JOINED && s.my_index == 3, "S18 joined as guest 3");
    ap_ev_players(&s, 4); CHECK(s.players == 4, "S18 joined players");
    CHECK(ap_ev_fail(&s, ZF_HOST_GONE) == 1 && ap_public(&s) == ZS_LEAVING, "S18 host gone -> leaving");
    ap_ev_left(&s); CHECK(ap_public(&s) == ZS_FAILED && s.fail == ZF_HOST_GONE && s.players == 0 && s.my_index == -1, "S18 failed(host gone), roster cleared");
    // cancel while connecting
    CHECK(ap_req_join(&s) == 0 && ap_req_cancel(&s) == 0 && ap_public(&s) == ZS_LEAVING, "S18 cancel -> leaving");
    CHECK(ap_ev_fail(&s, ZF_UNREACHABLE) == 0 && s.pend_fail == ZF_CANCELLED, "S18 a failure that arrives after the cancel does not replace it");
    ap_ev_left(&s); CHECK(s.st == AS_FAILED && s.fail == ZF_CANCELLED, "S18 failed(cancelled)");
    // a failure of a running host
    CHECK(ap_req_host(&s) == 0 && ap_ev_host_ready(&s), "S18 host again");
    CHECK(ap_ev_fail(&s, ZF_ENDED_IN_GAME) == 1, "S18 session ended in the game -> teardown");
    ap_ev_left(&s); CHECK(s.st == AS_FAILED && s.fail == ZF_ENDED_IN_GAME, "S18 failed(ended in game)");
    CHECK(ap_req_host(&s) == 0, "S18 host after a failure");
    CHECK(ap_ev_fail(&s, ZF_LISTEN) == 1, "S18 listen failure while starting"); ap_ev_left(&s); CHECK(s.fail == ZF_LISTEN, "S18 failed(listen)");
}
static void s18_sm_random(void) {      // random walk: invariants hold after every step
    ApiSm s; ap_init(&s); int steps = 200000, accepted = 0;
    for (int i = 0; i < steps; i++) {
        int k = (int)s18r(14);
        switch (k) {
        case 0: if (!ap_req_host(&s)) accepted++; break;
        case 1: if (!ap_req_join(&s)) accepted++; break;
        case 2: case 3: if (!ap_req_leave(&s)) accepted++; break;
        case 4: if (!ap_req_cancel(&s)) accepted++; break;
        case 5: case 6: ap_ev_host_ready(&s); break;
        case 7: case 8: ap_ev_joined(&s, 1 + (int)s18r(7)); break;
        case 9: case 10: ap_ev_players(&s, (int)s18r(9)); break;
        case 11: ap_ev_fail(&s, 1 + (int)s18r(19)); break;
        default: ap_ev_left(&s); break;
        }
        int pub = ap_public(&s);
        CHECK(s.st >= AS_IDLE && s.st <= AS_LEAVING && pub >= ZS_IDLE && pub <= ZS_LEAVING, "S18 random: state out of range");
        if (ap_idle(&s)) CHECK(s.players == 0 && s.my_index == -1 && s.pend_fail == ZF_NONE, "S18 random: idle with players %d index %d pend %d", s.players, s.my_index, s.pend_fail);
        if (s.st == AS_FAILED) CHECK(s.fail != ZF_NONE, "S18 random: FAILED without a reason");
        if (s.st == AS_IDLE) CHECK(1, "");
        if (s.st == AS_HOSTING) CHECK(s.my_index == 0, "S18 random: hosting with index %d", s.my_index);
        if (s.st == AS_JOINED) CHECK(s.my_index >= 1, "S18 random: joined with index %d", s.my_index);
        if (s.st != AS_LEAVING) CHECK(s.pend_fail == ZF_NONE, "S18 random: pending failure outside LEAVING");
        if (pub == ZS_HOSTING_WAIT) CHECK(s.players < 2, "S18 random: waiting with %d players", s.players);
        if (pub == ZS_HOSTING) CHECK(s.players >= 2, "S18 random: hosting with %d players", s.players);
        if (fails > 20) return;
    }
    CHECK(accepted > 1000, "S18 random: too few accepted requests (%d)", accepted);
}
// ---------------------------------------------------------------- decisions with time limits
static void s18_decisions(void) {
    JDec d;
    d = join_hs_decide(0, 0, 0, 0, 0); CHECK(d.d == JD_WAIT, "S18 hs: wait at start");
    d = join_hs_decide(100, 1, 0, 0, 0); CHECK(d.d == JD_GO, "S18 hs: slot received = go");
    d = join_hs_decide(100, 1, 0, 0, 1); CHECK(d.d == JD_FAIL && d.fail == ZF_CANCELLED, "S18 hs: cancel beats a received slot");
    d = join_hs_decide(100, 2, 2, 0, 0); CHECK(d.d == JD_FAIL && d.fail == ZF_WRONG_KEY, "S18 hs: wrong key");
    d = join_hs_decide(100, 2, 1, 0, 0); CHECK(d.d == JD_FAIL && d.fail == ZF_FULL, "S18 hs: full");
    d = join_hs_decide(JOIN_UNREACH_MS - 1, 3, 0, 0, 0); CHECK(d.d == JD_WAIT, "S18 hs: unreachable is not decided before %d ms", JOIN_UNREACH_MS);
    d = join_hs_decide(JOIN_UNREACH_MS, 3, 0, 0, 0); CHECK(d.d == JD_FAIL && d.fail == ZF_UNREACHABLE, "S18 hs: unreachable");
    d = join_hs_decide(JOIN_UNREACH_MS + 500, 0, 0, 0, 0); CHECK(d.d == JD_WAIT, "S18 hs: still asking (a slow connect) keeps waiting until the hard bound");
    d = join_hs_decide(JOIN_HS_MS, 0, 0, 0, 0); CHECK(d.d == JD_FAIL && d.fail == ZF_UNREACHABLE, "S18 hs: hard bound, no answer = unreachable");
    d = join_hs_decide(JOIN_HS_MS, 0, 0, 1, 0); CHECK(d.d == JD_FAIL && d.fail == ZF_BUSY, "S18 hs: hard bound while the host was busy = busy");
    d = join_hs_decide(JOIN_HS_MS + 5000, 1, 0, 0, 0); CHECK(d.d == JD_GO, "S18 hs: a slot that arrived is never lost to the clock");
    d = join_done_decide(0, 0, 0, 2, 0); CHECK(d.d == JD_WAIT, "S18 done: wait");
    d = join_done_decide(50, 1, 1, 2, 0); CHECK(d.d == JD_GO, "S18 done: assigned + roster + link up");
    d = join_done_decide(50, 1, 1, 1, 0); CHECK(d.d == JD_WAIT, "S18 done: not joined before the game's link is up (phase %d)", 1);
    d = join_done_decide(JOIN_REJECT_MIN_MS - 1, 0, 0, 0, 0); CHECK(d.d == JD_WAIT, "S18 done: phase 0 right after the call is no verdict");
    d = join_done_decide(JOIN_REJECT_MIN_MS, 0, 0, 0, 0); CHECK(d.d == JD_FAIL && d.fail == ZF_REJECTED, "S18 done: phase 0 = the host's game dropped the link");
    d = join_done_decide(JOIN_GAME_MS, 0, 0, 2, 0); CHECK(d.d == JD_FAIL && d.fail == ZF_TIMEOUT, "S18 done: timeout");
    d = join_done_decide(10, 0, 0, 2, 1); CHECK(d.d == JD_FAIL && d.fail == ZF_CANCELLED, "S18 done: cancelled");
    CHECK(monitor_decide(0, 0, 100, 1, 0) == ZF_NONE, "S18 monitor: no verdict within 1.5 s of the start");
    CHECK(monitor_decide(1, 0, 5000, 0, 0) == ZF_ENDED_IN_GAME, "S18 monitor: host game phase 0");
    CHECK(monitor_decide(0, 0, 5000, 1, 0) == ZF_HOST_GONE, "S18 monitor: guest game phase 0 = host gone");
    CHECK(monitor_decide(0, 2, 5000, 1, HOST_GONE_CTL_MS - 1) == ZF_NONE && monitor_decide(0, 2, 5000, 1, HOST_GONE_CTL_MS) == ZF_HOST_GONE, "S18 monitor: control link down bound");
    CHECK(monitor_decide(0, 2, 5000, 0, 99999) == ZF_NONE, "S18 monitor: never joined: no verdict from the control link");
    CHECK(monitor_decide(1, 2, 5000, 0, 99999) == ZF_NONE && monitor_decide(1, -1, 5000, 0, 0) == ZF_NONE, "S18 monitor: host ignores the control link; unknown phase is no verdict");
    // a whole join timeline: a host that never answers fails within the bound, whatever the polling step
    for (int step = 7; step <= 250; step += 41) { int el = 0; JDec x; do { x = join_hs_decide(el, 0, 0, 0, 0); el += step; } while (x.d == JD_WAIT && el < 60000); CHECK(x.d == JD_FAIL && el - step < JOIN_HS_MS + step, "S18 hs: timeline step %d failed at %d ms", step, el - step); }
}
// ---------------------------------------------------------------- checks
static void s18_checks(void) {
    char h[128], w[100]; int p;
    struct { const char *in; int ok; const char *host; int port; } A[] = {
        { "127.0.0.1", 1, "127.0.0.1", 27015 }, { "127.0.0.1:28015", 1, "127.0.0.1", 28015 }, { "  192.168.1.20:1 ", 1, "192.168.1.20", 1 }, { "my-host.example.com", 1, "my-host.example.com", 27015 },
        { "host_1:65533", 1, "host_1", 65533 }, { "localhost:27015", 1, "localhost", 27015 }, { "10.0.0.1\r\n", 1, "10.0.0.1", 27015 },
        { "", 0 }, { "   ", 0 }, { NULL, 0 }, { "a b", 0 }, { "127.0.0.1:", 0 }, { "127.0.0.1:0", 0 }, { "127.0.0.1:65534", 0 }, { "127.0.0.1:99999", 0 }, { "127.0.0.1:12ab", 0 }, { "127.0.0.1:-5", 0 },
        { "[::1]:27015", 0 }, { "::1", 0 }, { "1:2:3", 0 }, { "256.1.1.1", 0 }, { "1.2.3", 0 }, { "1.2.3.4.5", 0 }, { "0.0.0.0", 0 }, { "1..2.3", 0 }, { ".host", 0 }, { "host.", 0 }, { "ho$t", 0 }, { "ho/st", 0 },
        { "host\x01name", 0 }, { "host\xc3\xa9", 0 }, { "-- coop-join", 0 }, { ":27015", 0 },
    };
    for (unsigned i = 0; i < sizeof A / sizeof *A; i++) {
        int ok = api_addr_parse(A[i].in, h, sizeof h, &p, w, sizeof w);
        CHECK(ok == A[i].ok, "S18 addr '%s': got %d want %d (%s)", A[i].in ? A[i].in : "(null)", ok, A[i].ok, w);
        if (A[i].ok && ok) CHECK(!strcmp(h, A[i].host) && p == A[i].port, "S18 addr '%s': host '%s' port %d", A[i].in, h, p);
        if (!A[i].ok) CHECK(w[0] != 0, "S18 addr '%s': refused without a reason", A[i].in ? A[i].in : "(null)");
    }
    { char longa[400]; memset(longa, 'a', 399); longa[399] = 0; CHECK(!api_addr_parse(longa, h, sizeof h, &p, w, sizeof w), "S18 addr: over-long host refused"); }
    CHECK(api_key_ok("abc") && api_key_ok("A1!#$%&*+=-_.~") && api_key_ok("x"), "S18 key: ok");
    CHECK(!api_key_ok("") && !api_key_ok(NULL) && !api_key_ok("a b") && !api_key_ok("a\"b") && !api_key_ok("a\tb") && !api_key_ok("a\xc3\xa9"), "S18 key: refused");
    { char k[80]; memset(k, 'k', 64); k[64] = 0; CHECK(api_key_ok(k), "S18 key: 64 ok"); k[64] = 'k'; k[65] = 0; CHECK(!api_key_ok(k), "S18 key: 65 refused"); }
    CHECK(api_port_ok(1) && api_port_ok(27015) && api_port_ok(65533) && !api_port_ok(0) && !api_port_ok(65534) && !api_port_ok(-1), "S18 ports");
    CHECK(api_screen_ok(4) && api_screen_ok(0) && !api_screen_ok(2) && !api_screen_ok(1) && !api_screen_ok(3) && !api_screen_ok(-1) && !api_screen_ok(5), "S18 screen policy: only the menu-type modes 0 and 4");
    for (int f = 0; f <= ZF_ENDED_IN_GAME; f++) { CHECK(ap_fail_name(f)[0] && strcmp(ap_fail_name(f), "?"), "S18 fail name %d", f); if (f) CHECK(ap_fail_text(f)[0], "S18 fail text %d", f); }
    for (int s = 0; s <= ZS_LEAVING; s++) CHECK(strcmp(ap_state_name(s), "?"), "S18 state name %d", s);
}
// ---------------------------------------------------------------- zar.ini merge
static int s18_is_assign(const char *l, size_t n, const char *key) {        // independent reference: is this line "key = ..." (not a comment / section)
    size_t i = 0; while (i < n && (l[i] == ' ' || l[i] == '\t')) i++; if (i >= n || l[i] == ';' || l[i] == '#' || l[i] == '[') return 0;
    size_t b = n; if (b > i && l[b - 1] == '\r') b--;
    const char *eq = memchr(l + i, '=', b - i); if (!eq) return 0; size_t ke = (size_t)(eq - l); while (ke > i && (l[ke - 1] == ' ' || l[ke - 1] == '\t')) ke--;
    size_t kl = strlen(key); if (ke - i != kl) return 0; for (size_t q = 0; q < kl; q++) if (tolower((unsigned char)l[i + q]) != tolower((unsigned char)key[q])) return 0; return 1;
}
static void s18_ini_fuzz(void) {
    static const char *pool[] = { "", "; comment", "# comment key = x", "[section]", "role = menu", "key = old", "KEY=zzz", "  last_host = 9.9.9.9:1 ", "host=127.0.0.1", "=", "= nokey", "key", "key = ", "\tKey\t=\t\"quoted\"",
                                  "last_host=a", ";key = commented", "bind = 0.0.0.0", "weird \x01\x02 line", "k=v=w", "  ", "role = host ; trailing comment", "\xef\xbb\xbfrole = off" };
    int np = (int)(sizeof pool / sizeof *pool); long total = 0, replaced_total = 0;
    for (int it = 0; it < 20000; it++) {
        char old[4096]; size_t on = 0; int nl = (int)s18r(14); int style = (int)s18r(3);
        for (int i = 0; i < nl; i++) { const char *ln = pool[s18r((uint32_t)np)]; size_t l = strlen(ln); memcpy(old + on, ln, l); on += l; int last = i == nl - 1;
            if (!last || s18r(2)) { if (style == 1 || (style == 2 && s18r(2))) old[on++] = '\r'; old[on++] = '\n'; } }
        old[on] = 0;
        const char *vals[2] = { "10.1.2.3:27015", "Ab1-xyz.q" }; const char *keys[2] = { "last_host", "key" }; int nk = 1 + (int)s18r(2); const char *kk[2] = { keys[0], keys[1] }; if (nk == 1 && s18r(2)) { kk[0] = keys[1]; vals[0] = vals[1]; }
        char out[8192]; size_t o = ini_merge(old, on, kk, vals, nk, out, sizeof out);
        CHECK(o > 0 && strlen(out) == o, "S18 ini fuzz %d: merge failed", it);
        if (!o) { if (fails > 20) return; continue; }
        // values readable
        for (int k = 0; k < nk; k++) { char got[200]; int f = ini_find(out, kk[k], got, sizeof got); CHECK(f && !strcmp(got, vals[k]), "S18 ini fuzz %d: %s reads back '%s' (found %d)", it, kk[k], f ? got : "-", f); }
        // line structure: split both
        const char *ol[64], *nlp[80]; size_t oll[64], nll[80]; int no = 0, nn = 0;
        for (const char *p = old; p < old + on && no < 64;) { const char *e = memchr(p, '\n', (size_t)(old + on - p)); size_t n = e ? (size_t)(e - p) : (size_t)(old + on - p); ol[no] = p; oll[no++] = n; p = e ? e + 1 : old + on; }
        for (const char *p = out; p < out + o && nn < 80;) { const char *e = memchr(p, '\n', (size_t)(out + o - p)); size_t n = e ? (size_t)(e - p) : (size_t)(out + o - p); nlp[nn] = p; nll[nn++] = n; p = e ? e + 1 : out + o; }
        int first[2] = { -1, -1 }; for (int k = 0; k < nk; k++) for (int i = 0; i < no; i++) if (s18_is_assign(ol[i], oll[i], kk[k])) { first[k] = i; break; }
        int appended = 0; for (int k = 0; k < nk; k++) if (first[k] < 0) appended++;
        CHECK(nn == no + appended || (on == 0 && nn == appended), "S18 ini fuzz %d: %d lines became %d (appended %d)", it, no, nn, appended);
        for (int i = 0; i < no && i < nn; i++) {
            int rep = 0; for (int k = 0; k < nk; k++) if (first[k] == i) rep = 1;
            int lastnoeol = i == no - 1 && appended && on && old[on - 1] != '\n';      // a file without a final newline gets one (in its own style) before an appended line: the last line may gain a CR
            if (!rep) CHECK((oll[i] == nll[i] && !memcmp(ol[i], nlp[i], oll[i])) || (lastnoeol && nll[i] == oll[i] + 1 && nlp[i][nll[i] - 1] == '\r' && !memcmp(ol[i], nlp[i], oll[i])), "S18 ini fuzz %d: untouched line %d changed", it, i);
            else { replaced_total++; size_t ind = 0; while (ind < oll[i] && (ol[i][ind] == ' ' || ol[i][ind] == '\t')) ind++;
                   CHECK(nll[i] >= ind && !memcmp(ol[i], nlp[i], ind), "S18 ini fuzz %d: indentation of line %d lost", it, i);
                   int cr_old = oll[i] && ol[i][oll[i] - 1] == '\r', cr_new = nll[i] && nlp[i][nll[i] - 1] == '\r'; CHECK(cr_old == cr_new || (i == no - 1 && appended && on && old[on - 1] != '\n' && cr_new), "S18 ini fuzz %d: line ending of line %d changed", it, i); }
        }
        // the other keys read the same as before
        { const char *oth[] = { "role", "host", "bind" }; for (int q = 0; q < 3; q++) { char a[200], b[200]; int fa = ini_find(old, oth[q], a, sizeof a), fb = ini_find(out, oth[q], b, sizeof b); CHECK(fa == fb && (!fa || !strcmp(a, b)), "S18 ini fuzz %d: key %s changed", it, oth[q]); } }
        // idempotent
        { char again[8192]; size_t o2 = ini_merge(out, o, kk, vals, nk, again, sizeof again); CHECK(o2 == o && !memcmp(again, out, o), "S18 ini fuzz %d: not idempotent", it); }
        total++;
        if (fails > 20) return;
    }
    CHECK(replaced_total > 5000, "S18 ini fuzz: only %ld replacements exercised", replaced_total);
    // bad input
    { const char *k1[1] = { "key" }, *v1[1] = { "a\nb" }; char out[64]; CHECK(ini_merge("", 0, k1, v1, 1, out, sizeof out) == 0, "S18 ini: a value with a newline is refused"); v1[0] = "a\rb"; CHECK(ini_merge("", 0, k1, v1, 1, out, sizeof out) == 0, "S18 ini: a value with CR is refused");
      const char *k2[1] = { "k y" }; const char *v2[1] = { "v" }; CHECK(ini_merge("", 0, k2, v2, 1, out, sizeof out) == 0, "S18 ini: a key with a space is refused");
      const char *v3[1] = { "value" }; CHECK(ini_merge("x = 1\n", 6, k1, v3, 1, out, 8) == 0, "S18 ini: too small output refused (never truncates)"); }
    printf("   S18 ini merge fuzz: %ld cases, %ld replaced lines\n", total, replaced_total);
}
// ---------------------------------------------------------------- test-control parser
static void s18_tc(void) {
    TcCmd c; char w[100];
    CHECK(tc_parse("host", &c, w, sizeof w) && c.cmd == TC_HOST && c.port == 0 && !c.lan && !c.key[0], "S18 tc host");
    CHECK(tc_parse("HOST 28015 lan key=abc123", &c, w, sizeof w) && c.cmd == TC_HOST && c.port == 28015 && c.lan && !strcmp(c.key, "abc123"), "S18 tc host full");
    CHECK(tc_parse("host lan 28015", &c, w, sizeof w) && c.port == 28015 && c.lan, "S18 tc host order-free");
    CHECK(tc_parse("join 127.0.0.1:28015 secret\r\n", &c, w, sizeof w) && c.cmd == TC_JOIN && !strcmp(c.addr, "127.0.0.1:28015") && !strcmp(c.key, "secret"), "S18 tc join");
    CHECK(tc_parse("join 10.0.0.2", &c, w, sizeof w) && !c.key[0], "S18 tc join without key");
    CHECK(tc_parse("leave", &c, w, sizeof w) && c.cmd == TC_LEAVE && tc_parse("cancel", &c, w, sizeof w) && c.cmd == TC_CANCEL && tc_parse("state", &c, w, sizeof w) && c.cmd == TC_STATE && tc_parse("ping", &c, w, sizeof w) && c.cmd == TC_PING, "S18 tc simple");
    CHECK(tc_parse("stall", &c, w, sizeof w) && c.cmd == TC_STALL && !c.reset && tc_parse("stall reset", &c, w, sizeof w) && c.reset, "S18 tc stall");
    const char *bad[] = { "", "   ", "bogus", "host 0", "host 65534", "host 12x", "host key=" "\x01", "join", "join a b c", "leave now", "stall x", "state 1", "host lan lan lan lan lan lan lan lan lan", "join a\x7f", "\xff\xfe" };
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) { int ok = tc_parse(bad[i], &c, w, sizeof w); CHECK(!ok && w[0], "S18 tc bad '%s' accepted / no reason", bad[i]); }
    { char big[600]; memset(big, 'a', 500); big[500] = 0; CHECK(!tc_parse(big, &c, w, sizeof w), "S18 tc over-long refused"); char k[200]; strcpy(k, "host key="); memset(k + 9, 'z', 70); k[79] = 0; CHECK(!tc_parse(k, &c, w, sizeof w), "S18 tc key over 64 refused"); }
    CHECK(!tc_parse(NULL, &c, w, sizeof w), "S18 tc NULL");
    for (int i = 0; i < 20000; i++) { char l[64]; int n = (int)s18r(40); for (int j = 0; j < n; j++) l[j] = (char)(s18r(3) ? "hostjinleavcnst 0123456789.:=key"[s18r(32)] : (char)s18r(256)); l[n] = 0; int ok = tc_parse(l, &c, w, sizeof w); if (ok) CHECK(c.cmd >= TC_HOST && c.cmd <= TC_PING, "S18 tc fuzz: accepted with a bad command"); }
}
// ---------------------------------------------------------------- session reset: second session == fresh process
typedef struct { Relay R; RBuf out[NG_MAX + 1]; } S18W;       // same shape as NW (tests_n.inc): Relay first
static HostIO s18_hio; static Session s18_S; static P3 s18_p3; static P3Neg s18_neg; static GRx s18_rx; static GCtl s18_gctl; static Ntc s18_ntc; static CurDisp s18_disp; static P3Lo s18_fz; static int s18_fzok;
static PoolImg s18_slot[2];
static void s18_env_rd(void *ud, int s, PoolImg *o) { (void)ud; memset(o, 0, sizeof *o); memcpy(o->loadout, s18_slot[s].loadout, sizeof o->loadout); memcpy(o->stock, s18_slot[s].stock, sizeof o->stock); memcpy(o->rech, s18_slot[s].rech, sizeof o->rech); memcpy(o->spent, s18_slot[s].spent, sizeof o->spent); }
static void s18_env_wr(void *ud, int s, const PoolImg *i) { (void)ud; memcpy(&s18_slot[s], i, sizeof *i); }
static void s18_env_swap(void *ud) { (void)ud; PoolImg t = s18_slot[0]; s18_slot[0] = s18_slot[1]; s18_slot[1] = t; }
static void s18_env_tick(void *ud) { (void)ud; }
static void s18_env_log(void *ud, const char *fmt, ...) { (void)ud; (void)fmt; }
static int s18_rr(void *u, char *b, int n, int *e) { (void)u; (void)b; (void)n; *e = HIO_WOULDBLOCK; return -1; }
static int s18_rs_(void *u, const char *b, int n, int *e) { (void)u; (void)b; (void)n; *e = HIO_WOULDBLOCK; return -1; }
static void s18_egx(void *u, int g, const uint8_t *f, uint32_t n) { (void)u; (void)g; (void)f; (void)n; }
static void s18_sc_send(void *u, int cs, const uint8_t *f, uint32_t n) { (void)u; (void)cs; (void)f; (void)n; }
static void s18_sc_drop(void *u, int cs, const char *why) { (void)u; (void)cs; (void)why; }
static void s18_sc_log(void *u, const char *fmt, ...) { (void)u; (void)fmt; }
static void s18_rlog(void *u, const char *fmt, ...) { (void)u; (void)fmt; }
static void s18_glog(const char *fmt, ...) { (void)fmt; }
static ModelSet s18_ms(S18W *w) { ModelSet m = { &w->R, &s18_hio, &s18_S, &s18_p3, &s18_neg, &s18_rx, &s18_gctl, &s18_ntc, &s18_disp, &s18_fz, &s18_fzok }; return m; }
static ModelCfg s18_mc(const char *key, int role) {
    ModelCfg c; memset(&c, 0, sizeof c); c.role = role; c.key = key; c.relay_logf = s18_rlog; c.io_rr = s18_rr; c.io_rs = s18_rs_; c.io_egx = s18_egx;
    SessEnv se = { NULL, s18_sc_send, s18_sc_drop, s18_sc_drop, s18_sc_log, NULL, NULL, NULL, NULL }; c.se = se; c.game_port = 28015; c.data_port = 28016; c.notices_on = 1; c.grx_logf = s18_glog; return c; }
static uint64_t s18_fnv(uint64_t h, const void *p, size_t n) { const uint8_t *b = (const uint8_t *)p; for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ULL; } return h; }
// A whole host session through the relay: Hello / Where / Rules, G1 and N-1 extra guests, battle Start, commands + seals in random order, one leaver. Returns a hash of everything emitted + the relay's counters.
static uint64_t s18_scenario(S18W *w, int N, uint64_t seed, int leaver) {
    NR_rs = seed * 7919 + (uint64_t)N; Relay *R = &w->R;
    for (int g = 0; g <= NG_MAX; g++) { rb_free(&w->out[g]); }
    R->emit = nw_emit; R->ud = (void *)w; R->allow_merge = 1; R->plan3_ok = 1; R->p3_pred = 1; R->now_ms = 1000;
    RBuf b = {0}; nw_hello(&b, "Hosty"); mk_blob(&b, K_WHERE, 40); mk_blob(&b, K_RULES, 30); relay_feed_host_out(R, b.p, b.len);
    R->rx_eng = R->tx_eng = 1; b.len = 0; nw_hello(&b, "G1name"); relay_feed_g1_in(R, b.p, b.len);
    for (int g = 2; g <= N; g++) { b.len = 0; nw_hello(&b, g == 3 ? "" : "Gx"); relay_feed_gx_in(R, g, b.p, b.len); }
    b.len = 0; mk_start(&b); relay_feed_host_out(R, b.p, b.len);
    uint32_t seq[NG_MAX + 1]; memset(seq, 0, sizeof seq); int alive[NG_MAX + 1]; for (int p = 0; p <= N; p++) alive[p] = 1; int T = 40, left_at = leaver ? T / 2 : -1; uint32_t idc = 1;
    for (int t = 0; t < T; t++) {
        if (t == left_at) { relay_gx_reset(R, leaver); alive[leaver] = 0; }
        for (int p = 0; p <= N; p++) { if (!alive[p]) continue; b.len = 0; int nc = (int)nr(3);
            for (int c = 0; c < nc; c++) { mk_cmd(&b, t + 2, seq[p], ((uint32_t)p << 16) | idc++); seq[p]++; }
            mk_seal(&b, t + 1, t); if (p == 0) relay_feed_host_out(R, b.p, b.len); else if (p == 1) relay_feed_g1_in(R, b.p, b.len); else relay_feed_gx_in(R, p, b.p, b.len); }
        R->now_ms += 50; relay_tick(R, R->now_ms);
    }
    rb_free(&b);
    uint64_t h = 14695981039346656037ULL;
    for (int g = 0; g <= NG_MAX; g++) { h = s18_fnv(h, &g, sizeof g); h = s18_fnv(h, w->out[g].p, w->out[g].len); }
    h = s18_fnv(h, &R->merge, sizeof R->merge); h = s18_fnv(h, R->live, sizeof R->live); h = s18_fnv(h, &R->match, sizeof R->match); h = s18_fnv(h, &R->hseq, sizeof R->hseq); h = s18_fnv(h, R->xseq, sizeof R->xseq);
    h = s18_fnv(h, &R->n_cmd_host, sizeof R->n_cmd_host); h = s18_fnv(h, R->name, sizeof R->name); h = s18_fnv(h, &R->names_ver, sizeof R->names_ver);
    return h;
}
// make every model dirty in as many ways as the real session does
static void s18_dirty(S18W *w, int N, uint64_t seed) {
    { ModelCfg c = s18_mc("kd", ROLE_HOST); ModelSet m = s18_ms(w); { P3Env e = { NULL, s18_env_rd, s18_env_wr, s18_env_swap, s18_env_tick, s18_env_log }; s18_p3.env = e; s18_p3.lenient = 1; } models_reset(&m, &c); }
    s18_scenario(w, N, seed, 2);
    // host IO queues
    rb_add(&s18_hio.rxq, "abc", 3); rb_add(&s18_hio.txq, "defgh", 5); s18_hio.rxpos = 2; s18_hio.txpos = 1; s18_hio.rx_eof = 1; s18_hio.tx_err = 5; s18_hio.n_spliced_calls = 9;
    // session table: bind guest 1 and an extra guest through real hello frames
    uint8_t f[18 + KEY_MAX]; uint32_t n; int cs;
    cs = sess_ctl_accept(&s18_S, 100); n = ctl_enc_hello(f, 0, 1, 1, 0x35504c33u, 1, 0x1111222233334444ULL, (const uint8_t *)"key", 3); sess_ctl_frame(&s18_S, cs, f, n);
    cs = sess_ctl_accept(&s18_S, 200); n = ctl_enc_hello(f, 2, 1, 1, 0x35504c33u, 1, 0x5555ULL, (const uint8_t *)"key", 3); sess_ctl_frame(&s18_S, cs, f, n);
    s18_S.s1_up = 1; s18_S.mode_final = 1; s18_S.mode_val = 1; s18_S.n_refused = 7; s18_S.roster_last_n = 5; memset(s18_S.roster_last, 0xAB, 5);
    // negotiation, frozen loadout
    s18_neg.host_want = 1; s18_neg.g[2].present = 1; s18_neg.g[2].want = 1; s18_neg.tag = 7; s18_fz.maxidx = 5; s18_fz.mode[2] = 1; s18_fzok = 1;
    // pool3 tracker: real init through a model environment, then some bookkeeping
    memset(s18_slot, 0, sizeof s18_slot); s18_slot[0].loadout[3] = 5; s18_slot[1].loadout[4] = 6;
    { P3Env e = { NULL, s18_env_rd, s18_env_wr, s18_env_swap, s18_env_tick, s18_env_log }; s18_p3.env = e; s18_p3.lenient = 1; }
    p3_initn(&s18_p3, POOL_H, NULL); s18_p3.n_swap = 4; s18_p3.broken = 1; s18_p3.viol_logged = 1; s18_p3.n_exec[2] = 3; s18_p3.nest = 1;
    // guest receive side: a whole Start frame + foreign marks
    { RBuf b = {0}; mk_start(&b); mk_cmd(&b, 5, 1, 9); grx_feed(&s18_rx, b.p, b.len); rb_free(&b); s18_rx.fe[3].used = 1; s18_rx.fe[3].tick = 9; s18_rx.fe_next = 4; s18_rx.have_origin = 1; s18_rx.stop = 1; s18_rx.nact = 2; s18_rx.n_foreign = 5; s18_rx.slo_have = 1; }
    // guest control state
    s18_gctl.have_assign = 1; s18_gctl.idx = 3; s18_gctl.roster_ver = 4; s18_gctl.slot_ver = 2; s18_gctl.slot_link = 2; s18_gctl.mode_final = 1; s18_gctl.n_lat = 9; s18_gctl.lat_ms[2] = 40;
    // notices: roster changes, a state entry, a latency table
    { Roster r; memset(&r, 0, sizeof r); for (int i = 0; i < 4; i++) { r.present[i] = 1; snprintf(r.name[i], NAME_MAX + 1, "P%d", i); r.count++; } ntc_roster(&s18_ntc, 0, &r, 1000); r.present[3] = 0; r.count--; ntc_roster(&s18_ntc, 0, &r, 2000);
      int ms[NG_MAX + 1] = { -1, 10, 20, 30, 0, 0, 0, 0 }; ntc_lat_set(&s18_ntc, ms, 2000); ntc_state(&s18_ntc, ST_G_LEFT, 3000); }
    // cursor display table
    { char nm[CUR_P][CUR_NAME]; memset(nm, 0, sizeof nm); strcpy(nm[0], "H"); strcpy(nm[1], "G1"); strcpy(nm[2], "G2"); disp_roster(&s18_disp, 7u, (const char (*)[CUR_NAME])nm); disp_cursor(&s18_disp, 2, 1, 3.f, 4.f); disp_mark(&s18_disp, 1, 1.f, 2.f, 500); }
}
static int s18_same(const void *a, const void *b, size_t n, const char *what) { int eq = !memcmp(a, b, n); CHECK(eq, "S18 reset: %s differs between a fresh process and a reused one", what); return eq; }
static int s18_same_relay(const Relay *a, const Relay *b, const char *what) { Relay *t = (Relay *)malloc(sizeof *t); memcpy(t, a, sizeof *t); t->ud = b->ud; int eq = !memcmp(t, b, sizeof *t); free(t); CHECK(eq, "S18 reset: %s differs between a fresh process and a reused one", what); return eq; }      // (the emitter's user pointer is the only legitimately different field)
static int s18_same_hio(const HostIO *a, const HostIO *b, const char *what) { HostIO *t = (HostIO *)malloc(sizeof *t); memcpy(t, a, sizeof *t); t->R = b->R; t->ud = b->ud; int eq = !memcmp(t, b, sizeof *t); free(t); CHECK(eq, "S18 reset: %s differs between a fresh process and a reused one", what); return eq; }
static void s18_reset(void) {
    static S18W A, B;      // A: the fresh process (first session); B: a process that already ran sessions
    ModelSet ma = s18_ms(&A);
    // --- first session in a fresh process: static zero state -> reset (what rt_session_begin does) -> scenario
    ModelCfg c1 = s18_mc("k1", ROLE_HOST); models_reset(&ma, &c1);
    uint64_t seeds[] = { 1, 2, 3, 77, 1234 }; int Ns[] = { 2, 3, 5, 7, 4 }; int lv[] = { 0, 3, 0, 5, 2 };
    for (unsigned i = 0; i < sizeof seeds / sizeof *seeds; i++) {
        // fresh reference: a brand-new model set (calloc'd, like the first session)
        S18W *F = (S18W *)calloc(1, sizeof *F);
        static HostIO fh; static Session fs; static P3 fp; static P3Neg fn; static GRx fr; static GCtl fg; static Ntc ft; static CurDisp fd; static P3Lo fz; static int fzo;
        memset(&fh, 0, sizeof fh); memset(&fs, 0, sizeof fs); memset(&fp, 0, sizeof fp); memset(&fn, 0, sizeof fn); memset(&fr, 0, sizeof fr); memset(&fg, 0, sizeof fg); memset(&ft, 0, sizeof ft); memset(&fd, 0, sizeof fd); memset(&fz, 0, sizeof fz); fzo = 0;
        ModelSet mf = { &F->R, &fh, &fs, &fp, &fn, &fr, &fg, &ft, &fd, &fz, &fzo };
        { P3Env e = { NULL, s18_env_rd, s18_env_wr, s18_env_swap, s18_env_tick, s18_env_log }; fp.env = e; fp.lenient = 1; }
        ModelCfg cf = s18_mc("k1", ROLE_HOST); models_reset(&mf, &cf);
        // reused process: dirty it with a different session, then reset (what rt_teardown + rt_session_begin do), then the same scenario
        { P3Env e = { NULL, s18_env_rd, s18_env_wr, s18_env_swap, s18_env_tick, s18_env_log }; s18_p3.env = e; s18_p3.lenient = 1; }
        s18_dirty(&B, 2 + (int)(i % 6), seeds[i] + 99);
        ModelCfg cm = s18_mc("", ROLE_MENU); ModelSet mb = s18_ms(&B); models_reset(&mb, &cm);       // teardown: back to idle
        // after the reset to idle every model must equal the fresh idle state ...
        { S18W *Z = (S18W *)calloc(1, sizeof *Z); static HostIO zh; static Session zs; static P3 zp; static P3Neg zn; static GRx zr; static GCtl zg; static Ntc zt; static CurDisp zd; static P3Lo zz; static int zzo;
          memset(&zh, 0, sizeof zh); memset(&zs, 0, sizeof zs); memset(&zp, 0, sizeof zp); memset(&zn, 0, sizeof zn); memset(&zr, 0, sizeof zr); memset(&zg, 0, sizeof zg); memset(&zt, 0, sizeof zt); memset(&zd, 0, sizeof zd); memset(&zz, 0, sizeof zz); zzo = 0;
          ModelSet mz = { &Z->R, &zh, &zs, &zp, &zn, &zr, &zg, &zt, &zd, &zz, &zzo }; { P3Env e = { NULL, s18_env_rd, s18_env_wr, s18_env_swap, s18_env_tick, s18_env_log }; zp.env = e; zp.lenient = 1; }
          models_reset(&mz, &cm);
          s18_same_relay(&B.R, &Z->R, "relay (idle)"); s18_same_hio(&s18_hio, &zh, "host IO (idle)"); s18_same(&s18_S, &zs, sizeof zs, "session table (idle)"); s18_same(&s18_neg, &zn, sizeof zn, "negotiation table (idle)");
          s18_same(&s18_p3, &zp, sizeof zp, "pool3 tracker (idle)"); s18_same(&s18_rx, &zr, sizeof zr, "guest receive state (idle)"); s18_same(&s18_gctl, &zg, sizeof zg, "guest control state (idle)");
          s18_same(&s18_ntc, &zt, sizeof zt, "notices (idle)"); s18_same(&s18_disp, &zd, sizeof zd, "cursor display table (idle)"); s18_same(&s18_fz, &zz, sizeof zz, "frozen loadout (idle)"); CHECK(s18_fzok == 0, "S18 reset: frozen-loadout flag");
          free(Z); }
        ModelCfg c2 = s18_mc("k1", ROLE_HOST); models_reset(&mb, &c2);
        // ... and the next session's start state must equal the first session's start state, byte for byte
        s18_same_relay(&B.R, &F->R, "relay (new session)"); s18_same_hio(&s18_hio, &fh, "host IO (new session)"); s18_same(&s18_S, &fs, sizeof fs, "session table (new session)"); s18_same(&s18_neg, &fn, sizeof fn, "negotiation table (new session)");
        s18_same(&s18_p3, &fp, sizeof fp, "pool3 tracker (new session)"); s18_same(&s18_rx, &fr, sizeof fr, "guest receive state (new session)"); s18_same(&s18_gctl, &fg, sizeof fg, "guest control state (new session)");
        s18_same(&s18_ntc, &ft, sizeof ft, "notices (new session)"); s18_same(&s18_disp, &fd, sizeof fd, "cursor display table (new session)");
        uint64_t hf = s18_scenario(F, Ns[i], seeds[i], lv[i]);
        uint64_t hb = s18_scenario(&B, Ns[i], seeds[i], lv[i]);
        CHECK(hb == hf && hf != 14695981039346656037ULL, "S18 reset: scenario %u (N=%d) emitted %016llx in the reused process but %016llx in a fresh one", i, Ns[i], (unsigned long long)hb, (unsigned long long)hf);
        s18_same(&B.R.merge, &F->R.merge, sizeof B.R.merge, "relay merge flag after the scenario"); s18_same(B.R.hmap, F->R.hmap, sizeof B.R.hmap, "merged-sequence map after the scenario"); s18_same(B.R.hostH, F->R.hostH, sizeof B.R.hostH, "hash rings after the scenario");
        for (int g = 0; g <= NG_MAX; g++) { rb_free(&F->out[g]); rb_free(&B.out[g]); } relay_free(&F->R); free(F);
    }
    // models_reset twice in a row is harmless (idempotent) and frees what it owns
    ModelCfg cm = s18_mc("", ROLE_MENU); models_reset(&ma, &cm); models_reset(&ma, &cm); CHECK(ma.R->host_out.b.p == NULL && s18_hio.rxq.p == NULL && s18_hio.txq.p == NULL && s18_rx.in.b.p == NULL && s18_rx.outq.p == NULL, "S18 reset: buffers released");
    // two consecutive sessions with the SAME models and different parameters give the same results as two fresh processes (order independence)
    { ModelSet mb = s18_ms(&B); uint64_t h1[3], h2[3]; int N2[3] = { 6, 2, 4 };
      for (int k = 0; k < 3; k++) { ModelCfg c = s18_mc("k2", ROLE_HOST); models_reset(&mb, &c); h1[k] = s18_scenario(&B, N2[k], 40 + (uint64_t)k, k == 1 ? 0 : 2); }
      for (int k = 2; k >= 0; k--) { ModelCfg c = s18_mc("k2", ROLE_HOST); models_reset(&mb, &c); h2[k] = s18_scenario(&B, N2[k], 40 + (uint64_t)k, k == 1 ? 0 : 2); }
      for (int k = 0; k < 3; k++) CHECK(h1[k] == h2[k], "S18 reset: session %d gives a different result depending on what ran before (%016llx vs %016llx)", k, (unsigned long long)h1[k], (unsigned long long)h2[k]);
      models_reset(&mb, &cm); for (int g = 0; g <= NG_MAX; g++) rb_free(&B.out[g]); }
}
static void t_s18_all(void) {
    s18_sm_table(); s18_sm_events(); s18_sm_random(); s18_decisions(); s18_checks(); s18_ini_fuzz(); s18_tc(); s18_reset();
    printf("T-S18 run-time API: state machine, decisions, checks, ini merge, test-control parser, session reset done\n");
}
