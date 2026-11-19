// included by test.c: stage 21 tests (mod 19.0) - the ONE public port: preamble codec + parser fuzz, the table of unauthenticated connections (handshake timeout, global / per-source caps,
// per-source failure penalty), the dispatch state machine (control vs data connections, nonce binding to an AUTHENTICATED control link, guest 1 vs extra guest), version-mismatch decisions,
// and a random end-to-end simulation of junk + silent + valid connections. Pure logic only (portmux.h, session.h, rtapi.h, status.h); the sockets are in zarhook.c and are tested live.
#include "../mod/portmux.h"

// one simulated connection through the door: feeds `len` bytes of `b` in pieces of 1..chunk bytes, honouring door_want (never more than the preamble needs). Returns the door result,
// *slot = the table slot (still allocated unless the result is final), *consumed = bytes taken.
static int s21_feed(DoorTable *T, int slot, const uint8_t *b, size_t len, size_t chunk, DoorHdr *h, size_t *consumed) {
    size_t off = 0; int r = DOOR_MORE; memset(h, 0, sizeof *h);
    while (off < len) {
        unsigned want = door_want(T, slot); if (!want) break;
        size_t n = 1 + (chunk > 1 ? nr((uint32_t)chunk) : 0); if (n > want) n = want; if (n > len - off) n = len - off;
        r = door_feed(T, slot, b + off, n, h); off += n;
        if (r != DOOR_MORE) break;
    }
    *consumed = off; return r;
}
static void s21_codec(void) {
    uint8_t f[32]; DoorHdr h; uint32_t n = door_enc_ctl(f);
    CHECK(n == DOOR_CTL_LEN && door_parse(f, n, &h) == DOOR_OK && h.type == DOOR_T_CTL && h.len == DOOR_CTL_LEN, "S21 control preamble round trip");
    for (uint32_t cut = 0; cut < n; cut++) CHECK(door_parse(f, cut, &h) == DOOR_MORE, "S21 truncated control preamble (%u of %u) must ask for more", cut, n);
    n = door_enc_data(f, 0x1122334455667788ULL);
    CHECK(n == DOOR_DATA_LEN && door_parse(f, n, &h) == DOOR_OK && h.type == DOOR_T_DATA && h.nonce == 0x1122334455667788ULL && h.len == DOOR_DATA_LEN, "S21 data preamble round trip");
    for (uint32_t cut = 0; cut < n; cut++) CHECK(door_parse(f, cut, &h) == DOOR_MORE, "S21 truncated data preamble (%u of %u) must ask for more", cut, n);
    CHECK(door_need(f, 0) == 7 && door_need(f, 6) == 7 && door_need(f, 7) == DOOR_DATA_LEN, "S21 need: 7 bytes until the type is known, then the exact preamble length (data)");
    n = door_enc_ctl(f); CHECK(door_need(f, 7) == DOOR_CTL_LEN, "S21 need: control = 8");
    // what a stranger sends: decided at the FIRST wrong byte, never waits for more
    const char *junk[] = { "GET / HTTP/1.1\r\n", "\x16\x03\x01\x02", "SSH-2.0-x", "ZMPX", "ZMP", "ZCOP", "ZCOP\x13\x00\x01\x00", "\x01", "\x00\x00\x00\x12", NULL };
    for (int i = 0; junk[i]; i++) { size_t jl = strlen(junk[i]); if (!jl) jl = 4; int r = door_parse((const uint8_t *)junk[i], jl, &h); CHECK(r == DOOR_BAD || (r == DOOR_MORE && jl < 4 && !memcmp(junk[i], DOOR_MAGIC, jl)), "S21 junk %d: result %d", i, r); }
    { uint8_t g[4] = { 'G', 'E', 'T', ' ' }; CHECK(door_parse(g, 1, &h) == DOOR_BAD, "S21 'G' alone is already not our magic"); }
    // a v18 guest's game: its first frame is a 4-byte little endian length + kind; a v18 guest's mod control hello likewise. Neither can ever look like the preamble.
    { uint8_t v18[40]; memset(v18, 0, sizeof v18); wr32(v18, 18 + 3); v18[4] = K_P3_HELLO; CHECK(door_parse(v18, 22, &h) == DOOR_BAD, "S21 a v18 control hello is not a preamble");
      wr32(v18, 70); v18[4] = K_HELLO; CHECK(door_parse(v18, 30, &h) == DOOR_BAD, "S21 a v18 game Hello frame is not a preamble"); }
    // wrong version: magic ok, another protocol number
    { n = door_enc_ctl(f); f[4] = 18; int r = door_parse(f, 6, &h); CHECK(r == DOOR_VERSION && h.proto == 18, "S21 protocol 18 -> version mismatch (decided after 6 bytes)");
      f[4] = 19; r = door_parse(f, 8, &h); CHECK(r == DOOR_VERSION && h.proto == 19, "S21 protocol 19 -> version mismatch"); f[4] = 0; f[5] = 1; r = door_parse(f, 8, &h); CHECK(r == DOOR_VERSION && h.proto == 256, "S21 protocol 256 -> version mismatch");
      n = door_enc_ctl(f); f[6] = 3; CHECK(door_parse(f, 8, &h) == DOOR_BAD, "S21 unknown type"); n = door_enc_ctl(f); f[6] = 0; CHECK(door_parse(f, 7, &h) == DOOR_BAD, "S21 type 0"); n = door_enc_ctl(f); f[7] = 1; CHECK(door_parse(f, 8, &h) == DOOR_BAD, "S21 reserved byte set"); }
    // acks (the guest's reading of the host's answer)
    { int st; unsigned pr; n = door_enc_ack(f, DOOR_ACK_OK); CHECK(door_parse_ack(f, n, &st, &pr) == DOOR_OK && st == 0, "S21 ack ok");
      n = door_enc_ack(f, DOOR_ACK_BUSY); CHECK(door_parse_ack(f, n, &st, &pr) == DOOR_OK && st == DOOR_ACK_BUSY, "S21 ack busy");
      n = door_enc_ack(f, DOOR_ACK_VERSION); CHECK(door_parse_ack(f, n, &st, &pr) == DOOR_VERSION, "S21 ack 'version differs' = mismatch");
      n = door_enc_ack(f, 0); f[4] = 19; CHECK(door_parse_ack(f, n, &st, &pr) == DOOR_VERSION && pr == 19, "S21 ack from another protocol = mismatch (host protocol reported)");
      n = door_enc_ack(f, 9); CHECK(door_parse_ack(f, n, &st, &pr) == DOOR_BAD, "S21 ack with an unknown status"); n = door_enc_ack(f, 0); f[7] = 5; CHECK(door_parse_ack(f, n, &st, &pr) == DOOR_BAD, "S21 ack reserved byte");
      for (uint32_t cut = 0; cut < DOOR_ACK_LEN; cut++) { n = door_enc_ack(f, 0); int r = door_parse_ack(f, cut, &st, &pr); CHECK(r == DOOR_MORE, "S21 truncated ack (%u) asks for more", cut); }
      uint8_t g[8] = { 0, 0, 0, 40, K_HELLO, 1, 2, 3 }; CHECK(door_parse_ack(g, 8, &st, &pr) == DOOR_BAD, "S21 a v18 host game's frame is not an ack"); CHECK(door_parse_ack(g, 1, &st, &pr) == DOOR_BAD, "S21 ... decided at the first byte"); }
}
static void s21_fuzz(void) {
    long cases = 0, ok = 0, ver = 0, bad = 0;
    for (int it = 0; it < 200000; it++) {
        uint8_t f[40]; size_t n = nr(24); int mode = (int)nr(4);
        if (mode == 0) rnd_bytes(f, n);
        else { uint32_t k = door_enc_data(f, ((uint64_t)nr(1u << 30) << 32) | nr(1u << 30)); if (nr(2)) k = door_enc_ctl(f); if (mode == 2) { f[nr(8)] = (uint8_t)nr(256); } else if (mode == 3) { f[4 + nr(4)] = (uint8_t)nr(256); } n = (size_t)(nr(k + 1)); if (nr(4) == 0) n = k; }
        uint8_t *exact = (uint8_t *)malloc(n ? n : 1); memcpy(exact, f, n);      // exact-size heap copy: an out-of-bounds read by the parser would touch the guard bytes' neighbours under a checker; the logic below proves prefix-consistency
        DoorHdr h; int r = door_parse(exact, n, &h); cases++;
        if (r == DOOR_OK) { ok++; CHECK(h.len == DOOR_CTL_LEN || h.len == DOOR_DATA_LEN, "S21 fuzz: len %u", h.len); CHECK(n >= h.len, "S21 fuzz: OK before the preamble was complete"); CHECK(h.type == DOOR_T_CTL || h.type == DOOR_T_DATA, "S21 fuzz: type");
            CHECK(door_parse(exact, h.len, &h) == DOOR_OK, "S21 fuzz: OK must hold for exactly the preamble bytes"); for (size_t c = 0; c < h.len; c++) CHECK(door_parse(exact, c, &h) == DOOR_MORE, "S21 fuzz: a proper prefix must ask for more"); }
        else if (r == DOOR_VERSION) { ver++; CHECK(n >= 6 && !memcmp(exact, DOOR_MAGIC, 4) && h.proto != DOOR_PROTO, "S21 fuzz: version verdict without magic / with our protocol"); }
        else if (r == DOOR_BAD) bad++;
        else CHECK(r == DOOR_MORE && n < DOOR_DATA_LEN, "S21 fuzz: more bytes asked for a full-size preamble");
        // a BAD / VERSION verdict is final: no extension of the same bytes can turn it into OK
        if (r == DOOR_BAD || r == DOOR_VERSION) { uint8_t g[48]; memcpy(g, exact, n); rnd_bytes(g + n, 24); DoorHdr h2; CHECK(door_parse(g, n + 1 + nr(20), &h2) != DOOR_OK, "S21 fuzz: a rejected stream became valid after more bytes"); }
        free(exact);
        if (fails > 10) return;
    }
    // the ack parser on random bytes
    for (int it = 0; it < 100000; it++) { uint8_t f[12]; size_t n = nr(11); rnd_bytes(f, n); if (nr(2)) { door_enc_ack(f, (int)nr(4)); if (nr(2)) f[nr(8)] = (uint8_t)nr(256); } int st; unsigned pr; int r = door_parse_ack(f, n, &st, &pr); if (r == DOOR_OK) CHECK(n >= DOOR_ACK_LEN && (st == 0 || st == DOOR_ACK_BUSY), "S21 fuzz: ack OK with status %d", st); }
    printf("T-S21a preamble: control (8 bytes) / data (16 bytes, nonce) round trips, every truncation asks for more, junk (HTTP, TLS, SSH, v18 game / control frames) rejected at the first wrong byte, other protocol numbers = 'different mod version', acks (ok / busy / version / garbage) read strictly; fuzz: %ld random / mutated / truncated inputs (%ld valid, %ld other version, %ld rejected) + 100000 acks: results prefix-consistent, rejected streams never become valid\n", cases, ok, ver, bad);
}
static void s21_table(void) {
    DoorTable T; door_init(&T); int why; int64_t t = 1000;
    // per-source cap: DOOR_IP_PEND unfinished connections, the next one is refused (and counts as a failure of that source)
    int sl[DOOR_PEND_MAX + 4]; uint32_t ipA = 0x0100007f, ipB = 0x0200007f;
    for (int i = 0; i < DOOR_IP_PEND; i++) { sl[i] = door_accept(&T, ipA, t, &why); CHECK(sl[i] >= 0, "S21 connection %d from one source accepted", i); }
    CHECK(door_accept(&T, ipA, t, &why) < 0 && why == DOOR_R_IP, "S21 per-source cap (%d) refuses the next one", DOOR_IP_PEND);
    CHECK(door_accept(&T, ipB, t, &why) >= 0, "S21 another source is not affected by the first one's cap");
    // global cap
    door_init(&T); int got = 0; for (uint32_t k = 0; k < DOOR_PEND_MAX + 20; k++) { int s = door_accept(&T, 0x0a000000u + (k << 8) / DOOR_IP_PEND * 0 + k / DOOR_IP_PEND, t, &why); if (s >= 0) got++; }
    CHECK(got == DOOR_PEND_MAX && door_count(&T) == DOOR_PEND_MAX, "S21 global cap: exactly %d unauthenticated connections held (%d)", DOOR_PEND_MAX, got);
    // handshake timeout: silent connections are returned by door_expired after DOOR_HS_MS and only then
    door_init(&T); int a = door_accept(&T, ipA, 5000, &why), b = door_accept(&T, ipB, 6000, &why); int ex[DOOR_PEND_MAX];
    CHECK(door_expired(&T, 5000 + DOOR_HS_MS, ex, DOOR_PEND_MAX) == 0, "S21 not expired exactly at the limit");
    int k = door_expired(&T, 5000 + DOOR_HS_MS + 1, ex, DOOR_PEND_MAX); CHECK(k == 1 && ex[0] == a, "S21 the silent connection expires after %d ms (only the older one)", DOOR_HS_MS);
    door_free(&T, a); k = door_expired(&T, 6000 + DOOR_HS_MS + 1, ex, DOOR_PEND_MAX); CHECK(k == 1 && ex[0] == b, "S21 the second one expires later");
    // a connection that sends bytes slowly one at a time still has to finish in time (no timer reset by progress)
    door_init(&T); a = door_accept(&T, ipA, 0, &why); uint8_t f[16]; door_enc_data(f, 5); DoorHdr h; int r = DOOR_MORE;
    for (int i = 0; i < 6; i++) r = door_feed(&T, a, f + i, 1, &h);
    CHECK(r == DOOR_MORE && door_expired(&T, DOOR_HS_MS + 1, ex, DOOR_PEND_MAX) == 1, "S21 dribbling bytes does not extend the handshake deadline");
    // reading never goes beyond the preamble
    door_init(&T); a = door_accept(&T, ipA, 0, &why); CHECK(door_want(&T, a) == 7, "S21 want 7 at the start"); r = door_feed(&T, a, f, 7, &h);
    CHECK(r == DOOR_MORE && door_want(&T, a) == 9, "S21 data preamble: after 7 bytes exactly 9 more (%u)", door_want(&T, a)); r = door_feed(&T, a, f + 7, 9, &h); CHECK(r == DOOR_OK && h.type == DOOR_T_DATA && h.nonce == 5, "S21 complete data preamble"); CHECK(door_feed(&T, a, f, 1, &h) == DOOR_BAD, "S21 a byte beyond the preamble is refused");
    // failure penalty: PM_FAIL_MAX failures inside the window block the source for DOOR_BLOCK_MS, the others are unaffected, and it ends by itself
    door_init(&T); t = 100000;
    for (int i = 0; i < DOOR_FAIL_MAX - 1; i++) door_fail(&T, ipA, t + i * 100);
    CHECK(!door_blocked(&T, ipA, t + 5000), "S21 below the failure limit: not blocked");
    door_fail(&T, ipA, t + 5000); CHECK(door_blocked(&T, ipA, t + 5001) && door_accept(&T, ipA, t + 5001, &why) < 0 && why == DOOR_R_BLOCK, "S21 at the failure limit the source is paused");
    CHECK(door_accept(&T, ipB, t + 5001, &why) >= 0, "S21 another source can still connect while the first is paused");
    CHECK(!door_blocked(&T, ipA, t + 5000 + DOOR_BLOCK_MS + 1) && door_accept(&T, ipA, t + 5000 + DOOR_BLOCK_MS + 1, &why) >= 0, "S21 the pause ends by itself after %d ms", DOOR_BLOCK_MS);
    door_init(&T); for (int i = 0; i < DOOR_FAIL_MAX - 1; i++) door_fail(&T, ipA, t + i); door_fail(&T, ipA, t + DOOR_FAIL_WIN_MS + 100); CHECK(!door_blocked(&T, ipA, t + DOOR_FAIL_WIN_MS + 101), "S21 failures older than the window do not add up");
    // a repeat offender is paused longer each time (6 s, 12 s, 24 s, 48 s, then 48 s), and the memory fades after 5 quiet minutes
    door_init(&T); { int64_t tt = 1000000; int64_t expect[6] = { DOOR_BLOCK_MS, 2 * DOOR_BLOCK_MS, 4 * DOOR_BLOCK_MS, 8 * DOOR_BLOCK_MS, 8 * DOOR_BLOCK_MS, 8 * DOOR_BLOCK_MS };
      for (int round = 0; round < 6; round++) { for (int i = 0; i < DOOR_FAIL_MAX; i++) door_fail(&T, ipA, tt + i); int64_t t0b = tt + DOOR_FAIL_MAX - 1; CHECK(door_blocked(&T, ipA, t0b + expect[round] - 1) && !door_blocked(&T, ipA, t0b + expect[round] + 1), "S21 pause #%d lasts %lld ms", round + 1, (long long)expect[round]); tt = t0b + expect[round] + 1000; }
      tt += DOOR_STRIKE_RESET_MS + 10; for (int i = 0; i < DOOR_FAIL_MAX; i++) door_fail(&T, ipA, tt + i); CHECK(door_blocked(&T, ipA, tt + DOOR_BLOCK_MS - 100) && !door_blocked(&T, ipA, tt + DOOR_BLOCK_MS + 100), "S21 after 5 quiet minutes the first pause length applies again"); }
    // source records: flooding with many distinct sources never evicts a paused one
    door_init(&T); for (int i = 0; i < DOOR_FAIL_MAX; i++) door_fail(&T, ipA, t); CHECK(door_blocked(&T, ipA, t + 1), "S21 paused");
    for (uint32_t s = 0; s < 500; s++) door_fail(&T, 0x0b000000u + s, t + 10 + s);
    CHECK(door_blocked(&T, ipA, t + 600), "S21 a paused source stays paused while 500 other sources fail (records recycled oldest-quiet first)");
}
// a simulated guest talking to the door + session (all pure)
typedef struct { DoorTable T; SW *w; int64_t now; } S21E;
static int s21_conn(S21E *E, uint32_t ip, const uint8_t *b, size_t len, size_t chunk, DoorAct *act, DoorHdr *h) {      // connect, send the bytes; result = door verdict (DOOR_OK = dispatched)
    int why, slot = door_accept(&E->T, ip, E->now, &why); act->act = DOORA_CLOSE; act->cs = -1; act->idx = 0; act->ack = -1; if (slot < 0) return -9;
    size_t used; int r = s21_feed(&E->T, slot, b, len, chunk, h, &used);
    if (r == DOOR_OK) { door_dispatch(&E->T, &E->w->S, slot, h, E->now, 1 + (uint64_t)slot, act); return DOOR_OK; }
    if (r == DOOR_BAD || r == DOOR_VERSION) { door_fail(&E->T, ip, E->now); door_free(&E->T, slot); }
    return r == DOOR_MORE ? DOOR_MORE : r;       // MORE: the slot stays allocated (silent / slow connection)
}
static void s21_settle_all(S21E *E) { for (int i = 0; i < DOOR_PEND_MAX; i++) if (E->T.c[i].state == DOORS_CTLWAIT) { int failed = 0, cs = E->T.c[i].cs; door_ctl_settle(&E->T, i, &E->w->S, E->w->S.c[cs].used, &failed); } }
static int s21_hello(S21E *E, int cs, int link, uint64_t nonce, const char *key) { uint8_t f[100]; uint32_t n = ctl_enc_hello(f, link, 1, 1, 0x1234, 1, nonce, (const uint8_t *)key, key ? strlen(key) : 0); return sess_ctl_frame(&E->w->S, cs, f, n); }
static void s21_dispatch(void) {
    S21E E; memset(&E, 0, sizeof E); door_init(&E.T); E.w = sw_new("sesame"); E.w->S.port = 27015; E.now = 1000; uint32_t ip = 0x0100007f; uint8_t pre[16]; DoorHdr h; DoorAct a;
    // 1. a control connection: acked, installed in a control slot; its hello (key checked there) frees the entry
    uint32_t n = door_enc_ctl(pre); CHECK(s21_conn(&E, ip, pre, n, 3, &a, &h) == DOOR_OK && a.act == DOORA_CTL && a.cs >= 0 && a.ack == DOOR_ACK_OK, "S21 control preamble -> control slot + ack ok");
    int cs = a.cs; int slot_of_cs = -1; for (int i = 0; i < DOOR_PEND_MAX; i++) if (E.T.c[i].state == DOORS_CTLWAIT && E.T.c[i].cs == cs) slot_of_cs = i;
    CHECK(slot_of_cs >= 0 && door_ctl_unauth(&E.T) == 1, "S21 the control connection is tracked as unauthenticated until its hello");
    int failed = 0; CHECK(door_ctl_settle(&E.T, slot_of_cs, &E.w->S, 1, &failed) == 0, "S21 not settled before the hello");
    CHECK(s21_hello(&E, cs, 0, 0xAAAA, "sesame"), "S21 hello with the right key");
    CHECK(door_ctl_settle(&E.T, slot_of_cs, &E.w->S, 1, &failed) == 1 && !failed && door_ctl_unauth(&E.T) == 0, "S21 authenticated: the table entry is freed");
    // 2. the first guest's data connection: its nonce is bound to the authenticated control link (link 1 = guest 1: handed to the game)
    CHECK(E.w->S.c[cs].bound_idx == 1 && E.w->S.c[cs].link == 1, "S21 first guest got link 1");
    n = door_enc_data(pre, 0xAAAA); CHECK(s21_conn(&E, ip, pre, n, 5, &a, &h) == DOOR_OK && a.act == DOORA_G1 && a.idx == 1 && E.w->S.g1_data, "S21 guest 1's data connection with the right nonce -> handed to the game");
    n = door_enc_data(pre, 0xAAAA); CHECK(s21_conn(&E, ip, pre, n, 5, &a, &h) == DOOR_OK && a.act == DOORA_CLOSE, "S21 a second data connection with the same nonce is refused (guest 1 can only be attached once)");
    // 3. wrong nonce / nonce of nobody
    n = door_enc_data(pre, 0xBBBB); CHECK(s21_conn(&E, ip, pre, n, 16, &a, &h) == DOOR_OK && a.act == DOORA_CLOSE && E.T.n_bad_nonce == 2, "S21 unknown nonce: closed, counted (%llu)", (unsigned long long)E.T.n_bad_nonce);
    // 4. a control connection that never authenticates cannot be used to attach a data connection (nonce known but no valid hello)
    n = door_enc_ctl(pre); CHECK(s21_conn(&E, ip, pre, n, 8, &a, &h) == DOOR_OK && a.act == DOORA_CTL, "S21 second control connection"); int cs2 = a.cs;
    { uint8_t hb[100]; uint32_t hn = ctl_enc_hello(hb, 0, 1, 1, 0x1234, 1, 0xCCCC, (const uint8_t *)"wrong", 5); CHECK(!sess_ctl_frame(&E.w->S, cs2, hb, hn), "S21 wrong key: the hello is refused"); }
    n = door_enc_data(pre, 0xCCCC); CHECK(s21_conn(&E, ip, pre, n, 16, &a, &h) == DOOR_OK && a.act == DOORA_CLOSE, "S21 the nonce of a control link that failed the key check binds nothing");
    sess_ctl_closed(&E.w->S, cs2); for (int i = 0; i < DOOR_PEND_MAX; i++) if (E.T.c[i].state == DOORS_CTLWAIT && E.T.c[i].cs == cs2) { failed = 0; CHECK(door_ctl_settle(&E.T, i, &E.w->S, 0, &failed) == 1 && failed, "S21 a control connection that ended without a valid hello counts as a failure"); }
    // 5. extra guests: control (link auto, S1 up) -> data attach -> index 2.. ; a data connection BEFORE the control link authenticated gets nothing
    E.w->S.s1_up = 1; uint64_t nonce = 0x1000;
    for (int g = 2; g <= NG_MAX; g++) {
        n = door_enc_data(pre, nonce + (uint64_t)g); CHECK(s21_conn(&E, ip + 1, pre, n, 16, &a, &h) == DOOR_OK && a.act == DOORA_CLOSE, "S21 data connection before any control link: refused");
        n = door_enc_ctl(pre); CHECK(s21_conn(&E, 0x0300007fu + (uint32_t)g, pre, n, 16, &a, &h) == DOOR_OK && a.act == DOORA_CTL, "S21 control for guest %d", g); int c = a.cs;
        CHECK(s21_hello(&E, c, 0, nonce + (uint64_t)g, "sesame"), "S21 hello of guest %d", g); s21_settle_all(&E);
        n = door_enc_data(pre, nonce + (uint64_t)g); CHECK(s21_conn(&E, 0x0300007fu + (uint32_t)g, pre, n, 16, &a, &h) == DOOR_OK && a.act == DOORA_EXTRA && a.idx == g, "S21 extra guest %d bound by nonce (idx %d)", g, a.idx);
        E.now += 10;
    }
    CHECK(sess_count(&E.w->S) == NG_MAX, "S21 all %d seats used", NG_MAX);
    free(E.w);
    // 6. the control-without-hello caps: DOOR_CTL_UNAUTH_MAX overall, DOOR_CTL_UNAUTH_IP per source; the refused one is told busy; the session's control slots are not exhausted by them
    door_init(&E.T); E.w = sw_new("k"); E.w->S.port = 1; int refused = 0, installed = 0;
    for (int i = 0; i < 12; i++) { n = door_enc_ctl(pre); if (s21_conn(&E, 0x0400007f, pre, n, 16, &a, &h) == DOOR_OK) { if (a.act == DOORA_CTL) installed++; else { refused++; CHECK(a.ack == DOOR_ACK_BUSY, "S21 refused control connection is told busy"); } } }
    CHECK(installed == DOOR_CTL_UNAUTH_IP && refused >= 1, "S21 one source can hold %d control connections without a hello (installed %d refused %d)", DOOR_CTL_UNAUTH_IP, installed, refused);
    for (int q = 0; q < 6; q++) { n = door_enc_ctl(pre); s21_conn(&E, 0x0500007fu + (uint32_t)q * 0x100, pre, n, 16, &a, &h); }
    CHECK(door_ctl_unauth(&E.T) <= DOOR_CTL_UNAUTH_MAX, "S21 global cap on control connections without a hello (%d)", door_ctl_unauth(&E.T));
    CHECK(DOOR_CTL_UNAUTH_MAX <= CTL_UNAUTH_HEADROOM, "S21 headroom of the session's control slots covers the unauthenticated ones");
    free(E.w);
    // 7. a hello that never comes: the session's own timeout drops it, the table entry settles as a failure
    door_init(&E.T); E.w = sw_new("k"); E.now = 0; n = door_enc_ctl(pre); s21_conn(&E, ip, pre, n, 16, &a, &h); cs = a.cs; sess_tick(&E.w->S, PRE_TIMEOUT_MS + 1);
    for (int i = 0; i < DOOR_PEND_MAX; i++) if (E.T.c[i].state == DOORS_CTLWAIT) { failed = 0; CHECK(door_ctl_settle(&E.T, i, &E.w->S, 0, &failed) == 1 && failed, "S21 silent control connection: dropped by the session timeout, failure recorded"); }
    free(E.w);
    printf("T-S21b dispatch: control preamble -> acked control slot (tracked as unauthenticated until its hello passed the key check), data preamble -> bound by nonce to an AUTHENTICATED control link only (guest 1 once, extra guests lowest-free), unknown / reused / unauthenticated nonces refused, data before control refused, control connections without a hello capped (%d total, %d per source), table: %d entries, %d per source, %d ms handshake deadline that dribbling does not extend, reads never go beyond the preamble, %d failures in %d ms pause a source for %d ms without affecting others or evicting paused sources\n",
           DOOR_CTL_UNAUTH_MAX, DOOR_CTL_UNAUTH_IP, DOOR_PEND_MAX, DOOR_IP_PEND, DOOR_HS_MS, DOOR_FAIL_MAX, DOOR_FAIL_WIN_MS, DOOR_BLOCK_MS);
}
static void s21_versions(void) {
    // the guest-side decisions for the host's answers
    JDec d = join_hs_decide(100, 4, 0, 0, 0); CHECK(d.d == JD_FAIL && d.fail == ZF_INCOMPATIBLE, "S21 not a compatible host -> fail at once (no waiting)");
    d = join_hs_decide(100, 5, 0, 0, 0); CHECK(d.d == JD_FAIL && d.fail == ZF_HOST_VERSION, "S21 other mod version -> fail at once");
    d = join_hs_decide(100, 1, 0, 0, 0); CHECK(d.d == JD_GO, "S21 slot received still wins");
    CHECK(strstr(ap_fail_text(ZF_INCOMPATIBLE), "older mod version") && strstr(ap_fail_text(ZF_INCOMPATIBLE), "Not a compatible host"), "S21 text for an incompatible host");
    CHECK(strstr(ap_fail_text(ZF_HOST_VERSION), "different mod version"), "S21 text for a host with another mod version");
    CHECK(strstr(ui_fail_text(ZF_INCOMPATIBLE), "older mod version") && strstr(ui_fail_text(ZF_HOST_VERSION), "different mod version"), "S21 panel texts");
    StIn si; memset(&si, 0, sizeof si); si.role = ROLE_GUEST; si.slot_state = 4; CHECK(st_state(&si) == ST_G_INCOMPAT, "S21 title state for an incompatible host"); si.slot_state = 5; CHECK(st_state(&si) == ST_G_HOSTVER, "S21 title state for a host with another version");
    char o[120]; StTxt tx = { ST_G_INCOMPAT, "GUEST", 0, "", "", 0, "" }; st_title(o, sizeof o, &tx); CHECK(strstr(o, "not a compatible host (older mod version?)"), "S21 title text: %s", o); tx.state = ST_G_HOSTVER; st_title(o, sizeof o, &tx); CHECK(strstr(o, "host uses a different mod version"), "S21 title text: %s", o);
    // the start-time probe: a host that answers with something else never gets a --coop-join (solo fallback), never a retry loop
    CHECK(!reach_supply(1, RP_INCOMPAT) && !reach_supply(1, RP_HOSTVER) && reach_supply(1, RP_OK) && reach_pause(RP_INCOMPAT) < 0 && reach_pause(RP_HOSTVER) < 0, "S21 probe policy: incompatible / other version = solo fallback, no retries");
    CHECK(strstr(reach_text(RP_INCOMPAT), "not a compatible host") && strstr(reach_text(RP_HOSTVER), "different mod version"), "S21 probe texts");
    // notices
    { Ntc N; ntc_init(&N, ROLE_GUEST, ""); ntc_state(&N, ST_G_LOOKING, 0); ntc_state(&N, ST_G_INCOMPAT, 100); NqItem *q = N.qn ? &N.q[0] : NULL; char t[200]; if (q) ntc_compose(&N, q, t, sizeof t); CHECK(q && strstr(t, "not a compatible host"), "S21 in-game notice for an incompatible host"); }
    // a v18-style first frame never reaches the game: it is not even a preamble
    { uint8_t g[24]; memset(g, 0, sizeof g); wr32(g, 20); g[4] = K_HELLO; DoorHdr h; CHECK(door_parse(g, 8, &h) == DOOR_BAD, "S21 v18 guest's game connecting to a v19 host: closed at once, cannot occupy a seat"); }
    // the settings
    { Cfg c; g_nenv = 0; modcfg_load(&c, "role = host\ndata_port = 30000\ncontrol_port = 30001\ngame_port = 28015\n", envstub, NULL, 0); CHECK(c.legacy_ports && c.game_port == 28015, "S21 data_port / control_port are ignored (noted), game_port is THE port");
      modcfg_load(&c, "role = host\n", envstub, NULL, 0); CHECK(!c.legacy_ports && c.game_port == 27015, "S21 no legacy keys: nothing noted"); }
    CHECK(api_port_ok(65535) && api_port_ok(27015) && !api_port_ok(65536), "S21 any port 1..65535 (no +1 / +2)");
    { char hint[300]; ui_port_hint(hint, sizeof hint, 27015); CHECK(!strcmp(hint, "Friends over the internet: forward TCP port 27015 to this PC on your router. Same home network or a virtual-LAN tool: no forwarding needed."), "S21 panel hint text: %s", hint); }
    printf("T-S21c versions: other protocol -> 'host uses a different mod version', no / foreign answer -> 'not a compatible host (older mod version?)' (decided at once, game never connects), start-time probe falls back to solo, title / notice / panel texts, v18 frames are not preambles, data_port / control_port ignored with a note, any port 1..65535\n");
}
// random end-to-end: junk / silent / slow / valid guests from many sources against the door + session; invariants hold at every step
static void s21_sim(void) {
    long steps = 0, attached = 0, junk = 0, refused = 0;
    for (int run = 0; run < 120; run++) {
        S21E E; memset(&E, 0, sizeof E); door_init(&E.T); E.w = sw_new(run & 1 ? "kk" : NULL); E.w->S.port = 27015; E.now = 1000;
        struct { int live, cs, slot_ctl; uint64_t nonce; int idx; uint32_t ip; } G[NG_MAX + 2]; memset(G, 0, sizeof G); uint64_t nnonce = 100; int pend_slots[DOOR_PEND_MAX]; int npend = 0; (void)pend_slots; (void)npend;
        long good = 0;
        for (int step = 0; step < 400; step++) {
            E.now += 1 + (int64_t)nr(900); int op = (int)nr(10); uint8_t b[24]; DoorAct a; DoorHdr h; steps++;
            uint32_t ip = 0x0100007fu + (nr(4) ? nr(6) << 24 : 0);
            if (op < 3) { size_t n = 1 + nr(20); rnd_bytes(b, n); if (nr(3) == 0) memcpy(b, DOOR_MAGIC, n < 4 ? n : 4); int r = s21_conn(&E, ip, b, n, 7, &a, &h); junk++; if (r == DOOR_OK) { CHECK(a.act == DOORA_CLOSE || a.act == DOORA_CTL, "S21 sim: random bytes produced %d", a.act); if (a.act == DOORA_CTL) sess_ctl_closed(&E.w->S, a.cs); } else if (r == -9) refused++; }
            else if (op < 4) { int why, s = door_accept(&E.T, ip, E.now, &why); (void)s; }                      // a silent connection
            else if (op < 7) {                                                                                  // a real guest: control + hello + data
                int idx = 0; uint64_t nn = nnonce++; const char *key = E.w->S.keylen ? (nr(5) ? "kk" : "bad") : NULL; uint32_t k = door_enc_ctl(b);
                int r = s21_conn(&E, ip, b, k, 5, &a, &h); if (r != DOOR_OK) { if (r == -9) refused++; continue; }
                if (a.act != DOORA_CTL) { refused++; continue; }
                int cs = a.cs; int ok = s21_hello(&E, cs, 0, nn, key);
                if (!ok) { int wrong = key && !strcmp(key, "bad"); GCtl gc; memset(&gc, 0, sizeof gc); Fr *fv; int nv; parse_all(E.w->ctl_out[cs].p, E.w->ctl_out[cs].len, &fv, &nv); for (int q = 0; q < nv; q++) gctl_frame(&gc, fv[q].p, fv[q].n); free_frs(fv, nv); E.w->ctl_out[cs].len = 0;
                    CHECK(wrong || (gc.slot_ver && gc.slot_link == 0 && (gc.slot_reason == SLOT_BUSY || gc.slot_reason == SLOT_FULL)), "S21 sim: a correct key was refused without a busy / full answer"); sess_ctl_closed(&E.w->S, cs); continue; }
                if (E.w->S.c[cs].link == 2 || E.w->S.c[cs].link == 1) { k = door_enc_data(b, nn); r = s21_conn(&E, ip, b, k, 9, &a, &h); if (r == DOOR_OK && (a.act == DOORA_G1 || a.act == DOORA_EXTRA)) { idx = a.idx; attached++; good++; } else sess_ctl_closed(&E.w->S, cs); }
                if (idx >= 1) { CHECK(idx <= NG_MAX, "S21 sim: index %d", idx); if (idx == 1) E.w->S.s1_up = (int)nr(2); }
            } else if (op < 8) { sess_tick(&E.w->S, E.now); int ex[DOOR_PEND_MAX]; int k2 = door_expired(&E.T, E.now, ex, DOOR_PEND_MAX); for (int q = 0; q < k2; q++) { door_fail(&E.T, E.T.c[ex[q]].ip, E.now); door_free(&E.T, ex[q]); } }
            else if (op < 9) { int g = 1 + (int)nr(NG_MAX); if (g == 1) { int c1 = sess_g1_slot(&E.w->S); if (c1 >= 0) { sess_ctl_closed(&E.w->S, c1); E.w->S.s1_up = 0; E.w->S.g1_data = 0; } } else sess_data_closed(&E.w->S, g); }
            else { for (int i = 0; i < DOOR_PEND_MAX; i++) if (E.T.c[i].state == DOORS_CTLWAIT) { int failed = 0; int cs = E.T.c[i].cs; int alive = E.w->S.c[cs].used; if (door_ctl_settle(&E.T, i, &E.w->S, alive, &failed) && failed) door_fail(&E.T, E.T.c[i].ip, E.now); } }
            CHECK(door_count(&E.T) <= DOOR_PEND_MAX && door_ctl_unauth(&E.T) <= DOOR_CTL_UNAUTH_MAX, "S21 sim: table caps");
            for (int i = 0; i < DOOR_PEND_MAX; i++) if (E.T.c[i].state) { CHECK(door_count_ip(&E.T, E.T.c[i].ip) <= DOOR_IP_PEND + 1, "S21 sim: per-source cap"); }
            CHECK(sess_count(&E.w->S) <= NG_MAX, "S21 sim: more guests than seats");
            { int c1 = 0; for (int i = 0; i < CTL_SLOTS; i++) if (E.w->S.c[i].used && E.w->S.c[i].bound_idx == 1) c1++; CHECK(c1 <= 1, "S21 sim: two control links bound to guest 1"); }
            if (fails > 10) return;
        }
        (void)good; free(E.w);
    }
    printf("T-S21d simulation: 120 runs x 400 random steps of junk / silent / dribbling / valid / wrong-key connections from several sources against the door + session table: caps hold at every step, never more guests than seats, never two guest-1 links, only authenticated nonces attach (%ld attached, %ld junk streams, %ld refused at the door, %ld steps)\n", attached, junk, refused, steps);
}
static void t_s21_all(void) {
    printf("-- stage 21 tests (one public port, mod 19.0) --\n");
    s21_codec(); s21_fuzz(); s21_table(); s21_dispatch(); s21_versions(); s21_sim();
}
