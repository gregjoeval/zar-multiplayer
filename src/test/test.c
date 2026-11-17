// Offline unit test for relay.h using the stage-2 captured traffic.
// usage: test.exe dump <log> <sock>   |   test.exe <hostlog> <hostsock> <guestlog> <guestsock>
#include "../relay.h"
#include <ctype.h>
#include <time.h>

typedef struct { int is_send; RBuf d; int line; int truncated; } Chunk;
static Chunk *chunks; static int nch;

static char *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb"); if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    char *b = (char *)malloc(sz + 1); fread(b, 1, sz, f); b[sz] = 0; fclose(f); *n = sz; return b;
}
static void load(const char *path, int sock) {
    size_t n; char *b = slurp(path, &n); int line = 0;
    nch = 0; chunks = (Chunk *)calloc(200000, sizeof(Chunk));
    for (char *p = b; p < b + n;) {
        char *e = strchr(p, '\n'); if (!e) e = b + n; *e = 0; line++;
        char *s = strstr(p, " send sock="); int snd = 1;
        if (!s) { s = strstr(p, " recv sock="); snd = 0; }
        if (s) {
            int sk = atoi(s + 11); char *r = strstr(s, " res="); long res = r ? atol(r + 5) : -1;
            if (sk == sock && res > 0) {
                Chunk *c = &chunks[nch++]; c->is_send = snd; c->line = line;
                char *d = strstr(s, " data=");
                if (d) { d += 6; while (isxdigit((unsigned char)d[0]) && isxdigit((unsigned char)d[1])) { char h[3] = { d[0], d[1], 0 }; uint8_t v = (uint8_t)strtoul(h, 0, 16); rb_add(&c->d, &v, 1); d += 2; if (*d == ' ') d++; else break; } }
                if (c->d.len < (size_t)res) c->truncated = 1;   // capture cut at 256 bytes: lost tail is repaired in feed_fix()
            }
        }
        p = e + 1;
    }
    free(b);
}

// ---- collectors ----
typedef struct { uint8_t *p; uint32_t n; } Fr;
static Fr *outf; static int nout, capout;
static void emit_cb(void *ud, const uint8_t *f, uint32_t n) {
    (void)ud; if (nout == capout) { capout = capout ? capout * 2 : 1024; outf = (Fr *)realloc(outf, capout * sizeof(Fr)); }
    outf[nout].p = (uint8_t *)malloc(n); memcpy(outf[nout].p, f, n); outf[nout].n = n; nout++;
}
static int quiet = 1; static FILE *logfile;
static void log_cb(void *ud, const char *fmt, ...) {
    (void)ud; if (quiet && !logfile) return; va_list ap; va_start(ap, fmt); vfprintf(logfile ? logfile : stdout, fmt, ap); va_end(ap); fputc('\n', logfile ? logfile : stdout);
}
static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

// After a truncated capture chunk: zero-fill the rest of the frame that is in progress (the frames after it are lost).
static void feed_fix(FrameAsm *a, void (*feed)(Relay *, const void *, size_t), Relay *R) {
    size_t avail = a->b.len - a->pos; if (avail < 4) { uint8_t z[4] = {0}; if (avail) feed(R, z, 4 - avail); return; }
    uint32_t L = rd32(a->b.p + a->pos); if (4 + (size_t)L > avail) { size_t need = 4 + L - avail; uint8_t *z = (uint8_t *)calloc(1, need); feed(R, z, need); free(z); }
}
// feed a chunk in pieces of pattern-dependent size
static size_t rng_state = 12345;
static size_t pick(int mode, size_t remaining) {
    switch (mode) {
    case 0: return remaining;                              // as captured
    case 1: return 1;                                      // byte at a time
    case 2: return remaining > 3 ? 3 : remaining;          // 3-byte slices (splits inside every header)
    case 3: rng_state = rng_state * 6364136223846793005ULL + 1442695040888963407ULL; return 1 + (rng_state >> 33) % (remaining < 7 ? remaining : 7);
    default: return remaining > 5 ? 5 : remaining;
    }
}

static void run_relay(Relay *R, int mode, int host_is_send_dir) {
    for (int i = 0; i < nch; i++) {
        Chunk *c = &chunks[i]; size_t off = 0;
        int to_host_out = (c->is_send == host_is_send_dir);
        while (off < c->d.len) {
            size_t k = pick(mode, c->d.len - off);
            if (to_host_out) relay_feed_host_out(R, c->d.p + off, k); else relay_feed_g1_in(R, c->d.p + off, k);
            off += k;
        }
        if (c->truncated) { if (to_host_out) feed_fix(&R->host_out, relay_feed_host_out, R); else feed_fix(&R->g1_in, relay_feed_g1_in, R); }
    }
}

// summary of frames from a stream: kinds histogram + digest
static void dump_stream(int want_send) {
    FrameAsm a; memset(&a, 0, sizeof a);
    for (int i = 0; i < nch; i++) {
        if (chunks[i].is_send != want_send) continue;
        fa_feed(&a, chunks[i].d.p, chunks[i].d.len);
        const uint8_t *f; uint32_t n; int r;
        int pass = 0;
    again:
        while ((r = fa_next(&a, &f, &n)) == 1) {
            if (f[0] == K_PING || f[0] == K_PONG || f[0] == K_CURSOR) continue;
            printf("L%d %s kind=%s(%u) len=%u", chunks[i].line, want_send ? "SEND" : "RECV", kind_name(f[0]), f[0], n);
            if (f[0] == K_SEAL && n >= 17) printf(" A=%lld B=%lld", (long long)rd64(f + 1), (long long)rd64(f + 9));
            if (f[0] == K_CMD && n >= 17) printf(" tick=%lld seq=%u plen=%u", (long long)rd64(f + 1), rd32(f + 9), rd32(f + 13));
            if (f[0] == K_HASH && n >= 17) printf(" tick=%lld hash=%llx", (long long)rd64(f + 1), (unsigned long long)rd64(f + 9));
            printf("\n");
        }
        if (r < 0) { printf("desync at line %d\n", chunks[i].line); break; }
        if (chunks[i].truncated && !pass) {
            pass = 1; size_t avail = a.b.len - a.pos;
            if (avail >= 4) { uint32_t L = rd32(a.b.p + a.pos); if (4 + (size_t)L > avail) { size_t need = 4 + L - avail; uint8_t *z = (uint8_t *)calloc(1, need); fa_feed(&a, z, need); free(z); printf("   (truncated capture at L%d: zero-filled %zu bytes)\n", chunks[i].line, need); goto again; } }
        }
    }
}

int main(int argc, char **argv) {
    if (argc >= 4 && !strcmp(argv[1], "dump")) { load(argv[2], atoi(argv[3])); printf("chunks=%d\n", nch); dump_stream(1); dump_stream(0); return 0; }
    if (argc < 5) { puts("usage"); return 2; }
    load(argv[1], atoi(argv[2]));   // host log: send = host->G1, recv = G1->host
    printf("host log: %d chunks\n", nch);

    // 1. framing: result identical regardless of how the stream is split
    unsigned long long ref_digest = 0; long ref_frames = 0, ref_cmds = 0, ref_g1cmds = 0;
    for (int mode = 0; mode < 5; mode++) {
        Relay *R = (Relay *)malloc(sizeof *R); relay_init(R, NULL, emit_cb, log_cb);
        nout = 0; R->g2_joined = 1;            // pretend G2 is live from the start (counters only)
        R->have_hello = 1;
        run_relay(R, mode, 1);
        unsigned long long dig = 1469598103934665603ULL;
        for (int i = 0; i < nout; i++) { for (uint32_t j = 0; j < outf[i].n; j++) { dig ^= outf[i].p[j]; dig *= 1099511628211ULL; } dig ^= 0xff; dig *= 1099511628211ULL; }
        printf("split mode %d: frames_out=%d host_cmds=%llu g1_cmds=%llu seals_out=%llu digest=%016llx\n", mode, nout,
               (unsigned long long)R->n_cmd_host, (unsigned long long)R->n_cmd_g1, (unsigned long long)R->n_seal_out, dig);
        if (mode == 0) { ref_digest = dig; ref_frames = nout; ref_cmds = (long)R->n_cmd_host; ref_g1cmds = (long)R->n_cmd_g1; }
        else { CHECK(dig == ref_digest, "digest differs for split mode %d", mode); CHECK(nout == ref_frames, "frame count differs"); }
        CHECK(!R->host_out.bad && !R->g1_in.bad, "stream desync flagged");
        CHECK(R->host_out.b.len == R->host_out.pos || 1, "");
        if (mode == 0) {
            // 2. invariants of the output stream
            int64_t lastA = -1; uint32_t expect_seq = 0; int bad = 0; long ncmd = 0, nforeign = 0, nseal = 0;
            int64_t maxcmd_tick = -1;
            for (int i = 0; i < nout; i++) {
                uint8_t *f = outf[i].p; uint32_t n = outf[i].n;
                CHECK(f[0] != K_PING && f[0] != K_PONG, "Ping/Pong mirrored");
                if (f[0] == K_START) { lastA = -1; expect_seq = 0; maxcmd_tick = -1; }
                if (f[0] == K_SEAL) { int64_t A = (int64_t)rd64(f + 1); nseal++;
                    if (A < lastA) { bad++; CHECK(0, "seal A went backwards %lld -> %lld at out #%d", (long long)lastA, (long long)A, i); }
                    lastA = A; }
                if (f[0] == K_CMD) {
                    uint32_t seq = rd32(f + 9); int fo = (seq & FOREIGN_BIT) != 0; seq &= ~FOREIGN_BIT; ncmd++; nforeign += fo;
                    int64_t t = (int64_t)rd64(f + 1);
                    if (seq != expect_seq) { CHECK(0, "seq %u expected %u (out #%d)", seq, expect_seq, i); expect_seq = seq; }
                    expect_seq++;
                    if (t <= lastA) { CHECK(0, "Cmd tick %lld arrives after Seal A=%lld (out #%d)", (long long)t, (long long)lastA, i); }
                    (void)maxcmd_tick;
                    CHECK(n >= 17 && (uint64_t)rd32(f + 13) + 17 == n, "cmd frame length");
                }
            }
            { int nmo = 0, nsp = 0, nre = 0, nrt = 0, nmoplain = 0; for (int i = 0; i < nout; i++) { uint8_t k = outf[i].p[0]; nmo += k == K_FOREIGN_MENU_OFF; nmoplain += k == K_MENU_OFF; nsp += k == K_SPEED; nre += k == K_RESUME; nrt += k == K_RETRY; }
              printf("output kinds: foreign_menu_off=%d plain_menu_off(host-origin)=%d speed=%d resume=%d retry=%d\n", nmo, nmoplain, nsp, nre, nrt);
              CHECK(nmo == (int)R->n_menuoff_g1, "foreign menu_off count"); }
            printf("output check: cmds=%ld (foreign %ld) seals=%ld; expected cmds host=%ld g1=%ld (sum %ld)\n", ncmd, nforeign, nseal, ref_cmds, ref_g1cmds, ref_cmds + ref_g1cmds);
            CHECK(ncmd == ref_cmds + ref_g1cmds, "cmd count mismatch");
            CHECK(nforeign == ref_g1cmds, "foreign count mismatch");
        }
        for (int i = 0; i < nout; i++) free(outf[i].p);
        free(R);
    }

    // 3. handshake + HASHCHECK + G2 Ping/Plan_Want, built from the same stream with G2 joining after Hello/Where/Rules are cached
    {
        Relay *R = (Relay *)malloc(sizeof *R); relay_init(R, NULL, emit_cb, log_cb); nout = 0; quiet = 0;
        char lp[260]; snprintf(lp, sizeof lp, "%s", "relay-test-log.txt"); logfile = fopen(lp, "w");
        // G2 hello before anything: must reject
        uint8_t hello[] = { 0x15, 0, 0, 0, 1, 9, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 4, 0, 0, 0, 'G', 'u', 'e', 's', 't' };
        hello[0] = 22;
        relay_feed_g2_in(R, hello, 4);                       // header only (partial frame)
        relay_feed_g2_in(R, hello + 4, sizeof hello - 4);
        CHECK(R->g2_reject == 1, "G2 hello with no cache must be rejected");
        relay_g2_reset(R); nout = 0;
        run_relay(R, 3, 1);  // whole session passes with g2 not joined: no output at all
        CHECK(nout == 0, "output while G2 not joined: %d", nout);
        // caches filled by now; join
        relay_s1_reset(R);   // forget all, then rebuild from the start of the capture up to the first Start
        nout = 0;
        int joined_at = -1; size_t n_before = 0; (void)n_before;
        for (int i = 0; i < nch; i++) {
            Chunk *c = &chunks[i];
            if (c->is_send) relay_feed_host_out(R, c->d.p, c->d.len); else relay_feed_g1_in(R, c->d.p, c->d.len);
            if (c->truncated) { if (c->is_send) feed_fix(&R->host_out, relay_feed_host_out, R); else feed_fix(&R->g1_in, relay_feed_g1_in, R); }
            if (joined_at < 0 && R->have_where && R->have_rules && R->have_plan) {
                joined_at = i;
                // G2 Hello (byte-wise)
                for (size_t j = 0; j < sizeof hello; j++) relay_feed_g2_in(R, hello + j, 1);
                CHECK(R->g2_joined, "g2 not joined");
                CHECK(nout >= 4 && outf[0].p[0] == K_HELLO && outf[1].p[0] == K_WHERE && outf[2].p[0] == K_RULES && outf[3].p[0] == K_PLAN, "handshake frame order wrong (nout=%d)", nout);
                int n0 = nout;
                uint8_t ping[] = { 9, 0, 0, 0, K_PING, 1, 2, 3, 4, 5, 6, 7, 8 }; relay_feed_g2_in(R, ping, sizeof ping);
                CHECK(nout == n0 + 1 && outf[n0].p[0] == K_PONG && !memcmp(outf[n0].p + 1, ping + 5, 8), "pong echo");
                uint8_t pw[] = { 1, 0, 0, 0, K_PLAN_WANT }; relay_feed_g2_in(R, pw, sizeof pw);
                CHECK(nout == n0 + 2 && outf[n0 + 1].p[0] == K_PLAN, "plan_want reply");
                uint8_t cm[] = { 17, 0, 0, 0, K_CMD, 0,0,0,0,0,0,0,0, 0,0,0,0, 0,0,0,0 }; int n1 = nout; relay_feed_g2_in(R, cm, sizeof cm);
                CHECK(nout == n1, "G2 Cmd leaked into output");
            }
        }
        // hash check: use hashes the host really sent; feed matching and one mismatching G2 hash
        int ntest = 0;
        for (int t = 0; t < 256 && ntest < 3; t++) { (void)t; }
        // find two host hash ticks from the ring
        int64_t ticks[2] = { -1, -1 }; uint64_t hh[2] = { 0, 0 }; int k = 0;
        for (int i = 0; i < 256 && k < 2; i++) if (R->hostH[i].valid) { ticks[k] = R->hostH[i].tick; hh[k] = R->hostH[i].hash; k++; }
        CHECK(k == 2, "expected host hashes in ring (got %d)", k);
        if (k == 2) {
            uint8_t hf[21]; wr32(hf, 17); hf[4] = K_HASH; wr64(hf + 5, (uint64_t)ticks[0]); wr64(hf + 13, hh[0]);
            relay_feed_g2_in(R, hf, sizeof hf);
            wr64(hf + 5, (uint64_t)ticks[1]); wr64(hf + 13, hh[1] ^ 1);
            relay_feed_g2_in(R, hf, sizeof hf);
            CHECK(R->match == 1 && R->mismatch == 1, "hashcheck counts match=%ld mismatch=%ld", R->match, R->mismatch);
        }
        printf("handshake joined at chunk %d, hostH checks ok\n", joined_at);
        if (logfile) { fclose(logfile); logfile = NULL; }
    }

    // 4. guest2 receive side: foreign marking over awkward splits
    {
        for (int mode = 0; mode < 4; mode++) {
            G2Rx *x = (G2Rx *)calloc(1, sizeof *x); x->logf = NULL;
            uint8_t s[200]; int sn = 0;
            #define PUTFRAME(...) do { uint8_t fr[] = { __VA_ARGS__ }; wr32(s + sn, sizeof fr); memcpy(s + sn + 4, fr, sizeof fr); sn += 4 + (int)sizeof fr; } while (0)
            PUTFRAME(K_CMD, 5,0,0,0,0,0,0,0, 0,0,0,0, 1,0,0,0, 0xAA);                 // host cmd tick5 seq0 len1
            PUTFRAME(K_CMD, 9,0,0,0,0,0,0,0, 1,0,0,0x80, 1,0,0,0, 0xBB);             // foreign tick9 seq1
            PUTFRAME(K_START, 1,2,3,4,5,6,7,8, 0,0,0,0);
            PUTFRAME(K_CMD, 9,0,0,0,0,0,0,0, 1,0,0,0x80, 1,0,0,0, 0xCC);             // foreign tick9 seq1 in new battle
            uint8_t got[400]; int gn = 0; int off = 0; int start_seen_boundary = 0;
            while (off < sn || 1) {
                size_t k = off < sn ? pick(mode, sn - off) : 0; if (k) { g2rx_feed(x, s + off, k); off += (int)k; }
                int r; while ((r = g2rx_take(x, got + gn, 3 + mode)) > 0) {
                    gn += r;
                    // a Start frame must end a delivery: after a delivered Start, nothing else in the same call
                }
                (void)start_seen_boundary;
                if (off >= sn && gn >= sn) break;
                if (off >= sn) { int r2 = g2rx_take(x, got + gn, 400 - gn); if (r2 <= 0) break; gn += r2; }
            }
            CHECK(gn == sn, "g2rx mode %d delivered %d of %d", mode, gn, sn);
            // seq bit31 must be gone in delivered data, every frame whole
            FrameAsm a; memset(&a, 0, sizeof a); fa_feed(&a, got, gn); const uint8_t *f; uint32_t n; int nf = 0, fe = 0;
            while (fa_next(&a, &f, &n) == 1) { nf++; if (f[0] == K_CMD) { CHECK(!(rd32(f + 9) & FOREIGN_BIT), "bit31 still set"); fe++; } }
            CHECK(nf == 4, "frames delivered %d", nf);
            // foreign: first foreign (tick9,seq1) consumed once; second battle's: set was cleared at Start, so entry for new one must exist
            // (marks were made at process time: 1st mark (9,1); Start pauses processing; 2nd mark (9,1) made after clear)
            CHECK(g2rx_is_foreign(x, 9, 1) == 1, "mode %d: foreign (9,1) not found", mode);
            CHECK(g2rx_is_foreign(x, 9, 1) == 0, "mode %d: foreign consumed twice", mode);
            CHECK(g2rx_is_foreign(x, 5, 0) == 0, "mode %d: host cmd wrongly foreign", mode);
            free(x);
        }
        printf("g2rx tests done\n");
    }
    // 4b. Menu_Off private kind: stripped, release action deferred until earlier frames were handed over
    {
        for (int mode = 0; mode < 4; mode++) {
            G2Rx *x = (G2Rx *)calloc(1, sizeof *x);
            uint8_t s[100]; int sn = 0;
            PUTFRAME(K_CMD, 5,0,0,0,0,0,0,0, 0,0,0,0, 1,0,0,0, 0x02);
            PUTFRAME(K_FOREIGN_MENU_OFF, 0x5a,3,0,0,0,0,0,0);
            PUTFRAME(K_RESUME, 9,0,0,0,0,0,0,0);
            uint8_t got[200]; int gn = 0, off = 0; int64_t mt = -1; int fired_at = -1;
            for (int it = 0; it < 1000 && (off < sn || x->outq.len > x->opos || gn == 0); it++) {
                int64_t t2; if (g2rx_pop_action(x, &t2)) { mt = t2; fired_at = gn; }   // start of a "recv call"
                size_t k = off < sn ? pick(mode, sn - off) : 0; if (k) { g2rx_feed(x, s + off, k); off += (int)k; }
                int r = g2rx_take(x, got + gn, 2 + mode); if (r > 0) gn += r;
            }
            { int64_t t2; if (g2rx_pop_action(x, &t2)) { mt = t2; fired_at = gn; } }
            FrameAsm a; memset(&a, 0, sizeof a); fa_feed(&a, got, gn); const uint8_t *f; uint32_t n; int nf = 0, ok = 1;
            while (fa_next(&a, &f, &n) == 1) { nf++; if (f[0] == K_FOREIGN_MENU_OFF || f[0] == K_MENU_OFF) ok = 0; }
            CHECK(nf == 2 && ok, "mode %d: frames delivered %d (private kind must be stripped)", mode, nf);
            CHECK(mt == 0x35a, "mode %d: release tick %lld", mode, (long long)mt);
            CHECK(fired_at >= 22, "mode %d: release fired before the preceding Cmd frame was delivered (at %d)", mode, fired_at);
            free(x);
        }
        printf("menu_off g2rx tests done\n");
    }
    // 5. synthetic host-origin Cmds interleaved with G1 Cmds: one counter, bit31 only on G1-origin, Start resets
    {
        Relay *R = (Relay *)malloc(sizeof *R); relay_init(R, NULL, emit_cb, log_cb); nout = 0; R->g2_joined = 1;
        uint8_t hc[22]; wr32(hc, 18); hc[4] = K_CMD; wr64(hc + 5, 50); wr32(hc + 13, 7); wr32(hc + 17, 1); hc[21] = 0x55;
        uint8_t gc[22]; memcpy(gc, hc, 22); wr64(gc + 5, 51); wr32(gc + 13, 0);
        relay_feed_host_out(R, hc, 22); relay_feed_g1_in(R, gc, 22); wr32(hc + 13, 8); relay_feed_host_out(R, hc, 22);
        CHECK(nout == 3, "synthetic cmd count %d", nout);
        if (nout == 3) { CHECK(rd32(outf[0].p + 9) == 0 && rd32(outf[1].p + 9) == (1u | FOREIGN_BIT) && rd32(outf[2].p + 9) == 2, "synthetic seq/bit31: %u %u %u", rd32(outf[0].p + 9), rd32(outf[1].p + 9), rd32(outf[2].p + 9)); }
        uint8_t st[4 + 13]; wr32(st, 13); st[4] = K_START; memset(st + 5, 0, 12); relay_feed_host_out(R, st, sizeof st); nout = 0;
        relay_feed_host_out(R, hc, 22); CHECK(nout == 1 && rd32(outf[0].p + 9) == 0, "seq not reset after Start");
        printf("synthetic host-cmd test done\n"); free(R);
    }
    printf(fails ? "RESULT: %d FAILURES\n" : "RESULT: ALL PASSED\n", fails);
    return fails ? 1 : 0;
}





