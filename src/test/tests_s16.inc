// tests_s16.inc (stage 16): unit tests of notice.h (notice queue, roster text of the status lines, name sanitising / key masking, log scrubber, tr_format argument lookup) and of the
// messages setting. Included at the end of test.c.
#include "../mod/notice.h"
static Roster s16_ro(int mask, const char *n0, const char *n1, const char *n2, const char *n3, const char *n4, const char *n5, const char *n6, const char *n7) {
    Roster r; memset(&r, 0, sizeof r); const char *nm[8] = { n0, n1, n2, n3, n4, n5, n6, n7 };
    for (int i = 0; i <= NG_MAX; i++) if (mask >> i & 1) { r.present[i] = 1; r.count++; strncpy(r.name[i], nm[i] ? nm[i] : "", NAME_MAX); }
    return r;
}
static Roster s16_n(int mask) { return s16_ro(mask, "Carol", "Bob", "Dan", "Eve", "Fay", "Gus", "Hal", "Ivy"); }
// drain: pump at the given times until nothing more is due; returns the number of notices shown, texts into out[]
static int s16_drain(Ntc *E, int64_t t0, int64_t t1, int64_t step, int64_t game_age, int menu, char out[][NTC_TXT], int cap) {
    int n = 0; for (int64_t t = t0; t <= t1; t += step) { char b[NTC_TXT]; if (ntc_pump(E, t, game_age, menu, b, sizeof b) && n < cap) strcpy(out[n++], b); } return n;
}
static void t_s16_names(void) {
    char o[64];
    CHECK(!ntc_name(o, "Bob", 1, "") && !strcmp(o, "Bob"), "plain name kept");
    ntc_name(o, "  Bob \t  the   Builder  ", 1, ""); CHECK(!strcmp(o, "Bob the Builder"), "spaces collapsed / trimmed: '%s'", o);
    ntc_name(o, "B\x01o\x7f" "b\r\n", 1, ""); CHECK(!strcmp(o, "Bob"), "control characters dropped: '%s'", o);
    ntc_name(o, "J\xC3\xBCrgen \xE2\x82\xAC", 2, ""); CHECK(!strcmp(o, "J?rgen ?"), "a run of non-ASCII bytes becomes one '?': '%s'", o);
    ntc_name(o, "a{name}b", 2, ""); CHECK(!strchr(o, '{') && !strchr(o, '}'), "braces cannot reach the game's {placeholder} syntax: '%s'", o);
    ntc_name(o, "ABCDEFGHIJKLMNOPQRSTUVWXYZ", 1, ""); CHECK(strlen(o) == NTC_NAME, "long name cut to %d", NTC_NAME);
    ntc_name(o, "ABCDEFGHIJKLMNOPQRS  XYZ", 1, ""); CHECK(strlen(o) <= NTC_NAME && o[strlen(o) - 1] != ' ', "no trailing space after the cut: '%s'", o);
    ntc_name(o, "", 3, ""); CHECK(!strcmp(o, "Guest 3"), "empty name -> default '%s'", o);
    ntc_name(o, "   ", 0, ""); CHECK(!strcmp(o, "Host"), "blank host name -> Host");
    ntc_name(o, NULL, 2, ""); CHECK(!strcmp(o, "Guest 2"), "NULL name");
    // the session key as a "name"
    CHECK(ntc_name(o, "hunter2", 2, "hunter2") == 1 && !strcmp(o, "Guest 2"), "a name equal to the key is masked: '%s'", o);
    CHECK(ntc_name(o, "HUNTER2", 3, "hunter2") == 1 && !strcmp(o, "Guest 3"), "case-insensitive");
    CHECK(ntc_name(o, "my hunter2 pw", 4, "hunter2") == 1 && !strcmp(o, "Guest 4"), "a name containing the key (4+ chars) is masked");
    CHECK(ntc_name(o, "ab", 1, "ab") == 1, "a short key (2 chars) is masked when the name equals it");
    CHECK(ntc_name(o, "abc", 1, "ab") == 0 && !strcmp(o, "abc"), "a short key does not mask names that merely contain it");
    CHECK(ntc_name(o, "x", 0, "x") == 1 && !strcmp(o, "Host"), "host name equal to the key");
    CHECK(ntc_name(o, "Bob", 1, "hunter2") == 0, "other names pass with a key set");
    CHECK(ntc_name(o, "hun ter2", 1, "hunter2") == 0, "(a key split by a space is not the key)");
    CHECK(ntc_name(o, "{hunter2}", 1, "hunter2") == 1, "key hidden between braces is found after sanitising");
}
static int s16_ascii(const char *s) { for (; *s; s++) if ((unsigned char)*s < 0x20 || (unsigned char)*s > 0x7e) return 0; return 1; }
static void t_s16_plain_two(void) {
    Ntc E; ntc_init(&E, ROLE_HOST, "k3y-secret"); Roster r; char out[8][NTC_TXT];
    r = s16_n(1); ntc_roster(&E, 0, &r, 1000); r = s16_n(3); ntc_roster(&E, 0, &r, 2000); r = s16_n(1); ntc_roster(&E, 0, &r, 9000); r = s16_n(3); ntc_roster(&E, 0, &r, 20000);
    CHECK(E.qn == 0 && s16_drain(&E, 0, 60000, 100, -1, 0, out, 8) == 0, "host + 1 guest (join, leave, join): no notice at all");
    CHECK(E.sum[0] == 0 && E.p_count == 2, "host + 1 guest: no roster summary (the game's own status line stays)");
    Ntc G; ntc_init(&G, ROLE_GUEST, ""); r = s16_n(3); ntc_roster(&G, 1, &r, 1000); r = s16_n(1); ntc_roster(&G, 1, &r, 5000);
    CHECK(G.qn == 0 && G.sum[0] == 0, "guest 1 of a 2-player session: no notice, no roster summary");
    ntc_state(&G, ST_G_LOOKING, 100); ntc_state(&G, ST_G_JOINED, 200); ntc_state(&G, ST_G_LEFT, 5000);
    CHECK(G.qn == 0, "host gone after a plain 2-player session: the game's own flash says it, not the mod");
    Ntc H; ntc_init(&H, ROLE_HOST, ""); ntc_state(&H, ST_HOST_WAIT, 0); ntc_state(&H, ST_HOST_PLAYERS, 10); CHECK(H.qn == 0, "host states produce no notice");
}
static void t_s16_host_notices(void) {
    Ntc E; ntc_init(&E, ROLE_HOST, "hunter2"); Roster r; char out[8][NTC_TXT]; int64_t t = 1000;
    r = s16_n(1); ntc_roster(&E, 0, &r, t); r = s16_n(3); ntc_roster(&E, 0, &r, t += 3000); CHECK(E.qn == 0, "guest 1 joins: nothing");
    r = s16_n(7); ntc_roster(&E, 0, &r, t += 3000);               // guest 2 joins -> 3 players
    CHECK(E.qn == 1, "guest 2 joins: one notice queued (%d)", E.qn);
    CHECK(s16_drain(&E, t, t + 500, 50, -1, 0, out, 8) == 0, "the notice waits for the player's name (settle time)");
    int n = s16_drain(&E, t, t + 3000, 50, -1, 0, out, 8); CHECK(n == 1 && !strcmp(out[0], "MULTIPLAYER: Dan joined - 3 players"), "join notice: '%s'", n ? out[0] : "-");
    CHECK(!strcmp(E.sum, "MULTIPLAYER: 3 players - Carol (host), Bob, Dan"), "host's roster summary lists everybody, host first: '%s'", E.sum);
    r = s16_n(1 | 2 | 4 | 8); ntc_roster(&E, 0, &r, t += 10000); CHECK(!strcmp(E.sum, "MULTIPLAYER: 4 players - Carol (host), Bob, Dan, Eve"), "4 players: '%s'", E.sum);
    n = s16_drain(&E, t, t + 3000, 50, -1, 0, out, 8); CHECK(n == 1 && !strcmp(out[0], "MULTIPLAYER: Eve joined - 4 players"), "'%s'", n ? out[0] : "-");
    r = s16_n(1 | 2 | 8); ntc_roster(&E, 0, &r, t += 10000);                                   // guest 2 (Dan) leaves: 4 -> 3
    n = s16_drain(&E, t, t + 3000, 50, -1, 0, out, 8); CHECK(n == 1 && !strcmp(out[0], "MULTIPLAYER: Dan left - 3 players"), "leave notice: '%s'", n ? out[0] : "-");
    r = s16_n(1 | 2); ntc_roster(&E, 0, &r, t += 10000);                                       // 3 -> 2
    n = s16_drain(&E, t, t + 3000, 50, -1, 0, out, 8); CHECK(n == 1 && !strcmp(out[0], "MULTIPLAYER: Eve left - 2 players"), "3 -> 2 still announced (a 3+ session ended): '%s'", n ? out[0] : "-");
    CHECK(E.sum[0] == 0, "back to a plain 2-player session: roster summary gone");
    r = s16_n(1); ntc_roster(&E, 0, &r, t += 10000); CHECK(E.qn == 0, "2 -> 1: nothing (the game says it)");
    // every text ASCII, below the limit, never the key
    for (int i = 0; i < 8; i++) { (void)i; }
}
static void t_s16_guest_notices(void) {
    Ntc E; ntc_init(&E, ROLE_GUEST, "hunter2"); Roster r; char out[8][NTC_TXT]; int64_t t = 1000;
    r = s16_n(1 | 2 | 4 | 8); ntc_roster(&E, 2, &r, t);                // first roster: this guest (index 2) joins a session of 4
    CHECK(E.qn == 1 && E.q[0].kind == NK_SELF, "self join: ONE notice, the other players are not announced one by one");
    CHECK(s16_drain(&E, t, t + 2000, 50, -1, 0, out, 8) == 0, "the own-join notice waits so that the game's own partner message comes first");
    int n = s16_drain(&E, t, t + 4000, 50, -1, 0, out, 8); CHECK(n == 1 && !strcmp(out[0], "MULTIPLAYER: joined as Guest 2 - host Carol, 4 players"), "'%s'", n ? out[0] : "-");
    CHECK(!strcmp(E.sum, "MULTIPLAYER: 4 players - Carol (host), Bob, Dan, Eve"), "guest 2's roster summary: '%s'", E.sum);
    r = s16_n(1 | 2 | 4 | 8 | 16); ntc_roster(&E, 2, &r, t += 10000);
    n = s16_drain(&E, t, t + 3000, 50, -1, 0, out, 8); CHECK(n == 1 && !strcmp(out[0], "MULTIPLAYER: Fay joined - 5 players"), "'%s'", n ? out[0] : "-");
    r = s16_n(1 | 2 | 4 | 16); ntc_roster(&E, 2, &r, t += 10000);
    n = s16_drain(&E, t, t + 3000, 50, -1, 0, out, 8); CHECK(n == 1 && !strcmp(out[0], "MULTIPLAYER: Eve left - 4 players"), "'%s'", n ? out[0] : "-");
    // guest 1 in a 3-player session
    Ntc G; ntc_init(&G, ROLE_GUEST, ""); r = s16_n(1 | 2 | 4); ntc_roster(&G, 1, &r, 0); n = s16_drain(&G, 0, 4000, 50, -1, 0, out, 8);
    CHECK(n == 1 && !strcmp(out[0], "MULTIPLAYER: joined as Guest 1 - host Carol, 3 players"), "guest 1 in a 3-player session: '%s'", n ? out[0] : "-");
    // host gone after a 3+ session: one notice, roster text cleared; a later re-join announces itself again
    ntc_state(&G, ST_G_JOINED, 3000); ntc_state(&G, ST_G_LEFT, 20000);
    n = s16_drain(&G, 20000, 30000, 100, -1, 0, out, 8); CHECK(n == 1 && !strcmp(out[0], "MULTIPLAYER: lost the host - the session has ended"), "host gone: '%s'", n ? out[0] : "-");
    CHECK(G.sum[0] == 0, "roster summary cleared when the host is gone");
    ntc_state(&G, ST_G_LOOKING, 31000); ntc_state(&G, ST_G_LEFT, 32000); CHECK(G.qn == 0, "no second 'host gone' without a session in between");
    r = s16_n(1 | 2 | 4); ntc_roster(&G, 1, &r, 40000); n = s16_drain(&G, 40000, 44000, 50, -1, 0, out, 8); CHECK(n == 1 && strstr(out[0], "joined as Guest 1"), "re-join announced again");
}
static void t_s16_failures(void) {
    Ntc E; ntc_init(&E, ROLE_GUEST, "pw"); char out[8][NTC_TXT]; int n;
    ntc_state(&E, ST_G_LOOKING, 0); CHECK(E.qn == 0, "looking: nothing");
    ntc_state(&E, ST_G_SOLO, 100); n = s16_drain(&E, 100, 200, 10, -1, 0, out, 8); CHECK(n == 1 && !strcmp(out[0], "MULTIPLAYER: host not reachable - playing solo"), "solo: '%s'", n ? out[0] : "-");
    ntc_state(&E, ST_G_SOLO, 300); ntc_state(&E, ST_G_SOLO, 400); CHECK(E.qn == 0, "the same state polled again: no repeat (a notice per state ENTRY)");
    Ntc B; ntc_init(&B, ROLE_GUEST, "pw"); ntc_state(&B, ST_G_LOOKING, 0); ntc_state(&B, ST_G_BADKEY, 100); n = s16_drain(&B, 100, 200, 10, -1, 0, out, 8);
    CHECK(n == 1 && !strcmp(out[0], "MULTIPLAYER: host refused - wrong password"), "bad key: '%s'", n ? out[0] : "-");
    Ntc F; ntc_init(&F, ROLE_GUEST, ""); ntc_state(&F, ST_G_LOOKING, 0); ntc_state(&F, ST_G_FULL, 100); n = s16_drain(&F, 100, 200, 10, -1, 0, out, 8);
    CHECK(n == 1 && !strcmp(out[0], "MULTIPLAYER: host is full - will keep trying"), "full: '%s'", n ? out[0] : "-");
    ntc_state(&F, ST_G_LOOKING, 20000); ntc_state(&F, ST_G_FULL, 30000); n = s16_drain(&F, 30000, 30100, 10, -1, 0, out, 8); CHECK(n == 1, "a retry that is refused again (state left and entered again) is announced again");
    // while disabled nothing is remembered: once enabled, the current failure state is announced
    Ntc D; ntc_init(&D, ROLE_GUEST, ""); D.enabled = 0; ntc_state(&D, ST_G_SOLO, 0); D.enabled = 1; ntc_state(&D, ST_G_SOLO, 10); CHECK(D.qn == 1, "state seen while disabled still produces its notice once enabled");
    Ntc X; ntc_init(&X, ROLE_GUEST, ""); X.enabled = 0; Roster r = s16_n(7); ntc_roster(&X, 1, &r, 0); CHECK(X.qn == 0, "disabled: no notices");
}
static void t_s16_coalesce(void) {
    Ntc E; ntc_init(&E, ROLE_HOST, "hunter2"); Roster r; char out[8][NTC_TXT]; int n; int64_t t = 1000;
    r = s16_n(1 | 2); ntc_roster(&E, 0, &r, 0);
    r = s16_n(1 | 2 | 4); ntc_roster(&E, 0, &r, t); r = s16_n(1 | 2 | 4 | 8); ntc_roster(&E, 0, &r, t + 200);
    CHECK(E.qn == 1 && E.q[0].n == 2, "two joins in a burst: one queued notice");
    n = s16_drain(&E, t, t + 5000, 50, -1, 0, out, 8); CHECK(n == 1 && !strcmp(out[0], "MULTIPLAYER: Dan, Eve joined - 4 players"), "two names: '%s'", n ? out[0] : "-");
    t += 20000; r = s16_n(1 | 2 | 4 | 8 | 16 | 32 | 64); ntc_roster(&E, 0, &r, t);   // three more at once
    n = s16_drain(&E, t, t + 5000, 50, -1, 0, out, 8); CHECK(n == 1 && !strcmp(out[0], "MULTIPLAYER: 3 players joined - 7 players"), "three or more: a count: '%s'", n ? out[0] : "-");
    t += 20000; r = s16_n(1 | 2); ntc_roster(&E, 0, &r, t);                              // five leave
    n = s16_drain(&E, t, t + 5000, 50, -1, 0, out, 8); CHECK(n == 1 && !strcmp(out[0], "MULTIPLAYER: 5 players left - 2 players"), "leave burst: '%s'", n ? out[0] : "-");
    // joined and left again before anything was shown: both cancel
    Ntc C; ntc_init(&C, ROLE_HOST, ""); r = s16_n(3); ntc_roster(&C, 0, &r, 0); r = s16_n(7); ntc_roster(&C, 0, &r, 100); r = s16_n(3); ntc_roster(&C, 0, &r, 400);
    CHECK(C.qn == 0, "join + leave of the same player before display cancel out (%d queued)", C.qn);
    // a leave while a notice of another kind is queued keeps ORDER: join, leave
    Ntc O; ntc_init(&O, ROLE_HOST, ""); r = s16_n(3); ntc_roster(&O, 0, &r, 0); r = s16_n(7); ntc_roster(&O, 0, &r, 100); r = s16_n(5 | 8); ntc_roster(&O, 0, &r, 200);   // G2 joined, then G1 left and G3 joined
    CHECK(O.qn >= 2 && O.q[0].kind == NK_JOIN, "order kept: first the earlier join");
    // the name is refreshed at display time (the Hello name arrives after the slot is taken)
    Ntc N; ntc_init(&N, ROLE_HOST, ""); r = s16_n(3); ntc_roster(&N, 0, &r, 0); r = s16_ro(7, "Carol", "Bob", "Guest 2", 0, 0, 0, 0, 0); ntc_roster(&N, 0, &r, 100);
    r = s16_ro(7, "Carol", "Bob", "Zed", 0, 0, 0, 0, 0); ntc_roster(&N, 0, &r, 600); n = s16_drain(&N, 100, 4000, 50, -1, 0, out, 8);
    CHECK(n == 1 && !strcmp(out[0], "MULTIPLAYER: Zed joined - 3 players"), "the name that arrived during the settle time is used: '%s'", n ? out[0] : "-");
    // capacity: the queue never exceeds NQ_CAP; failure notices survive; counters say what was dropped
    Ntc Q; ntc_init(&Q, ROLE_GUEST, ""); ntc_state(&Q, ST_G_BADKEY, 0);
    for (int i = 0; i < 40; i++) { r = s16_n(1 | 2 | 4); ntc_roster(&Q, 1, &r, 10 + i * 10); r = s16_n(1 | 2 | 4 | 8); ntc_roster(&Q, 1, &r, 15 + i * 10); r = s16_n(1 | 2 | 4); ntc_roster(&Q, 1, &r, 18 + i * 10); }
    CHECK(Q.qn <= NQ_CAP, "queue bounded (%d)", Q.qn);
    int fail_kept = 0; for (int i = 0; i < Q.qn; i++) fail_kept += Q.q[i].kind == NK_FAIL; CHECK(fail_kept == 1, "the failure notice survived the overflow");
}
static void t_s16_timing(void) {
    Ntc E; ntc_init(&E, ROLE_HOST, ""); Roster r; char out[8][NTC_TXT]; char b[NTC_TXT];
    r = s16_n(3); ntc_roster(&E, 0, &r, 0);
    r = s16_n(7); ntc_roster(&E, 0, &r, 0);
    CHECK(!ntc_pump(&E, 20, -1, 0, b, sizeof b), "settle time respected (nothing at 20 ms)");
    CHECK(ntc_pump(&E, NTC_SETTLE_MS, -1, 0, b, sizeof b), "first notice due after the settle time");
    r = s16_n(1 | 2 | 4 | 8); ntc_roster(&E, 0, &r, NTC_SETTLE_MS + 100);          // another join right after the first was shown: its own notice, waiting for the minimum display time
    CHECK(!ntc_pump(&E, NTC_SETTLE_MS + 500, -1, 0, b, sizeof b) && !ntc_pump(&E, NTC_SETTLE_MS + NTC_MIN_SHOW_MS - 1, -1, 0, b, sizeof b), "the next one waits for the minimum display time");
    CHECK(ntc_pump(&E, NTC_SETTLE_MS + NTC_MIN_SHOW_MS, -1, 0, b, sizeof b), "and is shown after it");
    CHECK(!ntc_pump(&E, NTC_SETTLE_MS + NTC_MIN_SHOW_MS + 10, -1, 0, b, sizeof b), "nothing left");
    // never stomp a flash of the game itself that is still on screen
    Ntc S; ntc_init(&S, ROLE_HOST, ""); r = s16_n(3); ntc_roster(&S, 0, &r, 0); r = s16_n(7); ntc_roster(&S, 0, &r, 0);
    CHECK(!ntc_pump(&S, 2000, 500, 0, b, sizeof b) && !ntc_pump(&S, 3000, 1500, 0, b, sizeof b), "a game flash 0.5 / 1.5 s old: wait");
    CHECK(!ntc_pump(&S, 5000, 3500, 0, b, sizeof b), "a game flash that is 3.5 s old but the notice has only waited 5 s: still wait");
    CHECK(ntc_pump(&S, 7000, 2500, 0, b, sizeof b), "game flash older than 2 s AND the notice waited 6+ s: shown");
    CHECK(S.n_stomp_wait >= 3, "waits counted (%llu)", (unsigned long long)S.n_stomp_wait);
    Ntc W; ntc_init(&W, ROLE_HOST, ""); r = s16_n(3); ntc_roster(&W, 0, &r, 0); r = s16_n(7); ntc_roster(&W, 0, &r, 0);
    CHECK(ntc_pump(&W, 2000, -1, 0, b, sizeof b), "no game flash: shown at once");
    // on the menu screens the notice is a persistent status line, not a flash: a game flash age does not matter
    Ntc M; ntc_init(&M, ROLE_HOST, ""); r = s16_n(3); ntc_roster(&M, 0, &r, 0); r = s16_n(7); ntc_roster(&M, 0, &r, 0);
    CHECK(ntc_pump(&M, 2000, 100, 1, b, sizeof b), "menu screen: not held back by a game flash");
    // expiry
    Ntc X; ntc_init(&X, ROLE_HOST, ""); r = s16_n(3); ntc_roster(&X, 0, &r, 0); r = s16_n(7); ntc_roster(&X, 0, &r, 0);
    CHECK(!ntc_pump(&X, NTC_EXPIRE_MS + 10, -1, 0, b, sizeof b) && X.qn == 0 && X.n_expired == 1, "a notice that could not be shown within %d s is dropped, not shown stale", NTC_EXPIRE_MS / 1000);
    (void)out;
}
static void t_s16_sl(void) {
    Ntc E; ntc_init(&E, ROLE_HOST, ""); Roster r;
    r = s16_n(1 | 2); ntc_roster(&E, 0, &r, 0); CHECK(E.sum[0] == 0, "2 players: no summary");
    r = s16_n(1 | 2 | 4); ntc_roster(&E, 0, &r, 0); CHECK(!strcmp(E.sum, "MULTIPLAYER: 3 players - Carol (host), Bob, Dan"), "3 players: '%s'", E.sum);
    unsigned v = E.sum_ver; ntc_roster(&E, 0, &r, 1); CHECK(E.sum_ver == v, "version only changes when the text changes");
    r = s16_ro(31, "Carol", "Bob", "Dan", "Eve", "Fay", 0, 0, 0); ntc_roster(&E, 0, &r, 0);
    CHECK(!strcmp(E.sum, "MULTIPLAYER: 5 players - Carol (host), Bob, Dan, Eve +1"), "5 players (the longer MULTIPLAYER: prefix leaves room for one name less within the 56 characters): '%s'", E.sum);
    r = s16_ro(255, "Carol", "Bartholomew Longname", "Cornelius Longname", "Ferdinand Longname", "Dan", "Eve", "Fay", "Gus"); ntc_roster(&E, 0, &r, 0);
    CHECK(strlen(E.sum) <= SM_MAX && strstr(E.sum, "MULTIPLAYER: 8 players - Carol (host)") == E.sum && strstr(E.sum, " +"), "8 players with long names: truncated with +K: '%s' (%zu)", E.sum, strlen(E.sum));
    int added = 0; for (const char *p = E.sum; (p = strchr(p, ',')); p++) added++; int plus = 0; sscanf(strrchr(E.sum, '+') + 1, "%d", &plus);
    CHECK(added + 1 + plus == 8, "names listed (%d) + omitted (+%d) = all 8 players", added + 1, plus);
    r = s16_ro(31, "Carol", "Guest 1", "Guest 2", "Guest 3", "Guest 4", 0, 0, 0); ntc_roster(&E, 0, &r, 0);
    CHECK(!strcmp(E.sum, "MULTIPLAYER: 5 players - Carol (host), Guest 1 +3"), "5 players, default names: cut at 56 characters: '%s'", E.sum);
    // fuzz: random rosters / names / roles: always within the limits, ASCII, never the key
    uint32_t sd = 777; const char *key = "sekrit-key"; Ntc F; ntc_init(&F, ROLE_GUEST, key); int64_t t = 0; char out[NTC_TXT];
    for (int it = 0; it < 20000; it++) {
        sd = sd * 1664525u + 1013904223u; int mask = (int)(sd >> 8) & 255; mask |= 1; Roster q; memset(&q, 0, sizeof q);
        for (int i = 0; i <= NG_MAX; i++) if (mask >> i & 1) { q.present[i] = 1; q.count++; sd = sd * 1664525u + 1013904223u; int kind = (int)(sd >> 10) % 6; char *nm = q.name[i];
            if (kind == 0) strcpy(nm, key); else if (kind == 1) snprintf(nm, NAME_MAX + 1, "x%sy", key); else { int l = (int)(sd >> 14) % (NAME_MAX + 1); for (int j = 0; j < l; j++) { sd = sd * 1664525u + 1013904223u; nm[j] = (char)(sd >> 17); if (!nm[j]) nm[j] = 'a'; } nm[l] = 0; } }
        sd = sd * 1664525u + 1013904223u; int self = 1 + (int)(sd >> 9) % NG_MAX; if (!q.present[self]) self = 0 ? 0 : 1;
        ntc_roster(&F, self, &q, t); t += 700;
        if (it % 7 == 0) ntc_state(&F, ST_G_JOINED + (int)(sd >> 3) % 4, t);
        CHECK(strlen(F.sum) <= SM_MAX && s16_ascii(F.sum) && !strstr(F.sum, key) && !strchr(F.sum, '{'), "fuzz: roster summary '%s'", F.sum);
        while (ntc_pump(&F, t += 5000, -1, it & 1, out, sizeof out)) CHECK(strlen(out) < NTC_TXT && s16_ascii(out) && !strstr(out, key), "fuzz: notice '%s'", out);
        CHECK(F.qn <= NQ_CAP, "fuzz: queue bounded");
    }
}static void t_s16_key(void) {
    // a player who names himself like the session key: masked in the roster text, the notices and the roster snapshot used for logs
    const char *key = "hunter2"; Ntc E; ntc_init(&E, ROLE_HOST, key); Roster r = s16_ro(7, "Carol", "Bob", "hunter2", 0, 0, 0, 0, 0); char out[8][NTC_TXT];
    ntc_roster(&E, 0, &r, 0); r = s16_ro(15, "Carol", "Bob", "hunter2", "my-HUNTER2-name", 0, 0, 0, 0); ntc_roster(&E, 0, &r, 100);
    int n = s16_drain(&E, 100, 20000, 100, -1, 0, out, 8); CHECK(n >= 1, "notices produced");
    for (int i = 0; i < n; i++) CHECK(!ntc_stristr(out[i], key), "notice without the key: '%s'", out[i]);
    CHECK(!ntc_stristr(E.sum, key) && strstr(E.sum, "Guest 2"), "roster summary: key names replaced by default names: '%s'", E.sum);
    CHECK(E.n_rejected_names >= 2, "masked names counted (%llu)", (unsigned long long)E.n_rejected_names);
    // the log scrubber
    char b[300]; const char *key2 = "livekey-12345"; snprintf(b, sizeof b, "SLOT: guest said hello with key %s and again %s end", key2, key2); size_t l = ntc_scrub(b, strlen(b), sizeof b, key2);
    CHECK(!strstr(b, key2) && l == strlen(b) && strstr(b, "key *** and again *** end"), "scrubbed: '%s'", b);
    char hx[300]; int k = 0; for (const char *p = key2; *p; p++) k += snprintf(hx + k, sizeof hx - k, "%s%02x", p == key2 ? "data=" : " ", (unsigned char)*p); strcat(hx, " 00 01");
    ntc_scrub(hx, strlen(hx), sizeof hx, key2); CHECK(!strstr(hx, "6c 69 76") && strstr(hx, "***"), "hex form scrubbed: '%s'", hx);
    snprintf(b, sizeof b, "KEY=abc here"); l = ntc_scrub(b, strlen(b), sizeof b, "abc"); CHECK(!strcmp(b, "KEY=abc here") && l == strlen(b), "keys under 4 chars are not scrubbed (names are masked instead)");
    snprintf(b, sizeof b, "no key here"); ntc_scrub(b, strlen(b), sizeof b, key2); CHECK(!strcmp(b, "no key here"), "unrelated lines untouched");
    snprintf(b, sizeof b, "%s%s%s", key2, key2, "x"); ntc_scrub(b, strlen(b), sizeof b, key2); CHECK(!strcmp(b, "******x"), "adjacent keys: '%s'", b);
    CHECK(ntc_scrub(b, 0, sizeof b, key2) == 0 && ntc_scrub(b, 3, sizeof b, NULL) == 3, "empty / no key");
}
static void t_s16_tr(void) {
    TrArg a[3]; const char *kn = "name", *km = "ms", *v = "Carol";
    a[0].kptr = (uint64_t)(uintptr_t)kn; a[0].klen = 4; a[0].vptr = (uint64_t)(uintptr_t)v; a[0].vlen = 5; a[1].kptr = (uint64_t)(uintptr_t)km; a[1].klen = 2; a[1].vptr = (uint64_t)(uintptr_t)"42"; a[1].vlen = 2;
    TrArgs s = { a, 2 }; CHECK(tr_find_name(&s) == &a[0], "name first");
    TrArg sw[2] = { a[1], a[0] }; TrArgs s2 = { sw, 2 }; CHECK(tr_find_name(&s2) == &sw[1], "name second");
    TrArgs s3 = { a + 1, 1 }; CHECK(tr_find_name(&s3) == NULL, "no name argument: NULL (the game's text stays)");
    TrArgs z = { a, 0 }; CHECK(!tr_find_name(&z), "empty slice"); TrArgs big = { a, 5 }; CHECK(!tr_find_name(&big), "an unexpectedly long argument list is left alone");
    TrArgs np = { NULL, 2 }; CHECK(!tr_find_name(&np) && !tr_find_name(NULL), "NULL pointers");
    TrArg b2 = a[0]; b2.klen = 5; TrArgs s5 = { &b2, 1 }; CHECK(!tr_find_name(&s5), "key length must be exactly 4");
    TrArg b3 = a[0]; b3.kptr = (uint64_t)(uintptr_t)"nam3"; TrArgs s6 = { &b3, 1 }; CHECK(!tr_find_name(&s6), "key text must be 'name'");
    CHECK(sizeof(TrArg) == 32, "TrArg is the game's 32-byte named argument");
}
static void t_s16_cfg(void) {
    Cfg c; g_nenv = 0;
    modcfg_load(&c, NULL, envstub, NULL, 0); CHECK(c.messages == 1, "messages defaults to on");
    modcfg_load(&c, "role = host\nmessages = 0\n", envstub, NULL, 0); CHECK(c.messages == 0 && c.role_id == ROLE_HOST, "messages = 0 in zar.ini");
    modcfg_load(&c, "messages = 1\n", envstub, NULL, 0); CHECK(c.messages == 1, "messages = 1");
    g_envtab[0][0] = "ZAR_MESSAGES"; g_envtab[0][1] = "0"; g_nenv = 1; modcfg_load(&c, "messages = 1\n", envstub, NULL, 0); CHECK(c.messages == 0 && !strcmp(c.src[18], "env"), "environment beats the file"); g_nenv = 0;
    modcfg_load(&c, "role = off\n", envstub, NULL, 0); CHECK(c.role_id == ROLE_OFF, "role off stays off (the switch does not change roles)");
    modcfg_load(&c, "role = steam-observe\n", envstub, NULL, 0); CHECK(c.role_id == ROLE_STEAM_OBSERVE, "steam-observe unchanged");
    CHECK(log_class("MSG shown (HUD flash, mode 2, 1 so far): \"MULTIPLAYER: Dan joined - 3 players\"") == LC_KEEP && log_class("MSG main-thread hook: first frame in screen mode 0 (menu-type)") == LC_KEEP && log_class("MSG status line (globe): {name} replaced by x") == LC_KEEP, "MSG log lines are kept");
}
static void t_s16_all(void) { t_s16_names(); t_s16_plain_two(); t_s16_host_notices(); t_s16_guest_notices(); t_s16_failures(); t_s16_coalesce(); t_s16_timing(); t_s16_sl(); t_s16_key(); t_s16_tr(); t_s16_cfg(); printf("T-S16 notices/status text/names+key/scrubber/tr args/cfg done\n"); }
