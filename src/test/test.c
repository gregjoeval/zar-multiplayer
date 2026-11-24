// Offline unit tests for relay.h (stage 4A) using the stage-3 captured three-instance session plus synthetic traffic.
// usage: test.exe <host-log> <S1-socket>      (the stage-3 session log is not in the repository; see run-unit.ps1)
//        test.exe dump <log> <sock>
#include "../mod/relay.h"
#include <ctype.h>
#include <time.h>

// ------------------------------------------------------------------ capture loading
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
                if (c->d.len < (size_t)res) c->truncated = 1;
            }
        }
        p = e + 1;
    }
    free(b);
}

// repaired reference streams (capture cut at 256 bytes/call: the rest of the frame in progress is zero-filled; later frames in that call are lost)
static RBuf S_ref, R_ref;                   // host->G1, G1->host
typedef struct { int is_send; size_t off, len; } Ev; static Ev *evs; static int nev;
static void build_ref(void) {
    FrameAsm a[2]; memset(a, 0, sizeof a); evs = (Ev *)calloc(nch + 1, sizeof(Ev));
    for (int i = 0; i < nch; i++) {
        Chunk *c = &chunks[i]; int d = c->is_send ? 0 : 1; RBuf *ref = d == 0 ? &S_ref : &R_ref;
        size_t off = ref->len; rb_add(ref, c->d.p, c->d.len); fa_feed(&a[d], c->d.p, c->d.len);
        const uint8_t *f; uint32_t n; while (fa_next(&a[d], &f, &n) == 1) {}
        if (c->truncated) {
            size_t avail = a[d].b.len - a[d].pos;
            if (avail >= 4) { uint32_t L = rd32(a[d].b.p + a[d].pos); if (4 + (size_t)L > avail) { size_t need = 4 + L - avail; uint8_t *z = (uint8_t *)calloc(1, need); rb_add(ref, z, need); fa_feed(&a[d], z, need); free(z); while (fa_next(&a[d], &f, &n) == 1) {} } }
            else if (avail) { uint8_t z[4] = {0}; rb_add(ref, z, 4 - avail); fa_feed(&a[d], z, 4 - avail); }
        }
        evs[nev].is_send = c->is_send; evs[nev].off = off; evs[nev].len = ref->len - off; nev++;
    }
}

// ------------------------------------------------------------------ frames helpers
typedef struct { uint8_t *p; uint32_t n; } Fr;
static int parse_all(const uint8_t *d, size_t len, Fr **out, int *cnt) {   // 1 = clean parse, no remainder
    FrameAsm a; memset(&a, 0, sizeof a); fa_feed(&a, d, len);
    int cap = 64, k = 0; Fr *v = (Fr *)malloc(cap * sizeof(Fr)); const uint8_t *f; uint32_t n; int r;
    while ((r = fa_next(&a, &f, &n)) == 1) { if (k == cap) { cap *= 2; v = (Fr *)realloc(v, cap * sizeof(Fr)); } v[k].p = (uint8_t *)malloc(n ? n : 1); memcpy(v[k].p, f, n); v[k].n = n; k++; }
    int clean = (r == 0 && a.b.len == a.pos); rb_free(&a.b); *out = v; *cnt = k; return clean;
}
static void free_frs(Fr *v, int n) { for (int i = 0; i < n; i++) free(v[i].p); free(v); }
static void put_frame(RBuf *b, const uint8_t *f, uint32_t n) { uint8_t h[4]; wr32(h, n); rb_add(b, h, 4); rb_add(b, f, n); }
static void mk_seal(RBuf *b, int64_t A, int64_t B) { uint8_t f[17]; f[0] = K_SEAL; wr64(f + 1, (uint64_t)A); wr64(f + 9, (uint64_t)B); put_frame(b, f, 17); }
static void mk_cmd(RBuf *b, int64_t tick, uint32_t seq, uint32_t id) { uint8_t f[25]; f[0] = K_CMD; wr64(f + 1, (uint64_t)tick); wr32(f + 9, seq); wr32(f + 13, 8); wr32(f + 17, id); wr32(f + 21, 0xC0DE); put_frame(b, f, 25); }
static void mk_hash(RBuf *b, int64_t t, uint64_t h) { uint8_t f[17]; f[0] = K_HASH; wr64(f + 1, (uint64_t)t); wr64(f + 9, h); put_frame(b, f, 17); }
static void mk_simple(RBuf *b, uint8_t kind, uint64_t v) { uint8_t f[9]; f[0] = kind; wr64(f + 1, v); put_frame(b, f, 9); }
static void mk_start(RBuf *b) { uint8_t f[13]; memset(f, 0, 13); f[0] = K_START; f[1] = 7; put_frame(b, f, 13); }
static void mk_blob(RBuf *b, uint8_t kind, int n) { uint8_t f[300]; memset(f, 0x5a, sizeof f); f[0] = kind; put_frame(b, f, (uint32_t)n); }

static int fails; static int nchecks;
#define CHECK(c, ...) do { nchecks++; if (!(c)) { fails++; printf("FAIL(%s:%d): ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// ------------------------------------------------------------------ simulated kernel + game around HostIO
typedef struct {
    RBuf kin; size_t kin_pos; RBuf kout; RBuf game_rx; RBuf g2out;
    int recv_cap_mode, send_mode, rx_buf_mode; uint64_t rng; long nsend; int recv_eof; long wb_seen, send_calls, send_short;
} Sim;
static Sim SM; static Relay *RL; static HostIO HI;
static int G_PLAN3_SETUP;     // stage 6: sim_setup sets RL->plan3_ok to this (0 = flag off = stage 5 behaviour)
static FILE *logfile; static int quiet = 1;
static char logbuf[1 << 16]; static size_t loglen;     // last log lines (for stall test)
static void log_cb(void *ud, const char *fmt, ...) {
    (void)ud; va_list ap; va_start(ap, fmt);
    if (logfile) { vfprintf(logfile, fmt, ap); fputc('\n', logfile); }
    va_end(ap);
    va_start(ap, fmt); char t[600]; int n = vsnprintf(t, sizeof t, fmt, ap); va_end(ap);
    if (n > 0) { if (loglen + n + 2 > sizeof logbuf) loglen = 0; memcpy(logbuf + loglen, t, n); loglen += n; logbuf[loglen++] = '\n'; logbuf[loglen] = 0; }
}
static uint64_t rnd(void) { SM.rng = SM.rng * 6364136223846793005ULL + 1442695040888963407ULL; return SM.rng >> 33; }
static int sim_real_recv(void *ud, char *b, int len, int *err) {
    (void)ud; size_t avail = SM.kin.len - SM.kin_pos;
    if (!avail) { if (SM.recv_eof) return 0; *err = HIO_WOULDBLOCK; return -1; }
    size_t n = avail < (size_t)len ? avail : (size_t)len;
    switch (SM.recv_cap_mode) { case 1: n = 1; break; case 2: if (n > 5) n = 5; break; case 3: n = 1 + rnd() % n; break; default: break; }
    memcpy(b, SM.kin.p + SM.kin_pos, n); SM.kin_pos += n; if (SM.kin_pos == SM.kin.len) { SM.kin.len = 0; SM.kin_pos = 0; }
    return (int)n;
}
static int sim_real_send(void *ud, const char *b, int len, int *err) {
    (void)ud; size_t n = (size_t)len;
    switch (SM.send_mode) { case 1: if (n > 5) n = 5; break; case 2: n = rnd() % (n + 1); break; case 3: if ((SM.nsend++ % 3) != 0) n = 0; break; case 4: n = 0; break; default: break; }
    if (n == 0) { *err = HIO_WOULDBLOCK; SM.wb_seen++; return -1; }
    rb_add(&SM.kout, b, n); return (int)n;
}
static void sim_emit_g2(void *ud, int g, const uint8_t *f, uint32_t n) { (void)ud; if (g == 2) put_frame(&SM.g2out, f, n); }
static void sim_setup(int recv_cap, int send_mode, int rxbuf, int allow_merge, uint64_t seed) {
    if (RL) { ow_free(&RL->own); free(RL); } rb_free(&SM.kin); rb_free(&SM.kout); rb_free(&SM.game_rx); rb_free(&SM.g2out); rb_free(&HI.rxq); rb_free(&HI.txq);
    memset(&SM, 0, sizeof SM); SM.recv_cap_mode = recv_cap; SM.send_mode = send_mode; SM.rx_buf_mode = rxbuf; SM.rng = seed;
    RL = (Relay *)calloc(1, sizeof *RL); relay_init(RL, NULL, NULL, log_cb);
    hio_init(&HI, RL, NULL, sim_real_recv, sim_real_send, sim_emit_g2);
    RL->allow_merge = allow_merge; RL->now_ms = 1000; RL->plan3_ok = G_PLAN3_SETUP;
}
static int sim_bufsize(void) { switch (SM.rx_buf_mode) { case 1: return 1; case 2: return 7; case 3: return 1 + (int)(rnd() % 40); default: return 16384; } }
static char gbuf[16384];
static void sim_drain(void) {       // the game's recv loop until the kernel queue and the DLL queue are empty
    for (long it = 0; it < 20000000; it++) {
        int len = sim_bufsize(), err = 0; int r = hio_recv(&HI, gbuf, len, &err);
        if (r > 0) { CHECK(r <= len, "recv returned more than the caller buffer (%d > %d)", r, len); rb_add(&SM.game_rx, gbuf, (size_t)r); }
        else if (r == 0) break;
        else { CHECK(err == HIO_WOULDBLOCK, "recv error %d", err); if (SM.kin.len == SM.kin_pos && HI.rxq.len == HI.rxpos) break; }
    }
}
static void sim_game_send(const uint8_t *b, size_t n) {       // the game's send loop: retries the unsent remainder
    size_t off = 0; long guard = 0;
    while (off < n) {
        int err = 0; SM.send_calls++;
        int r = hio_send(&HI, (const char *)b + off, (int)(n - off), &err);
        if (RL->tx_eng) CHECK(r == (int)(n - off) || (r < 0 && err == HIO_WOULDBLOCK), "engaged send reported %d for %zu requested", r, n - off);
        if (r > 0) off += (size_t)r;
        else { CHECK(err == HIO_WOULDBLOCK, "send error %d", err); hio_flush_tx(&HI); }
        if (++guard > 5000000) { CHECK(0, "send loop stuck"); return; }
    }
}
static void sim_g2_feed(const uint8_t *b, size_t n, int mode) {   // bytes arriving from G2 (worker thread): mode 0 whole, 1 byte at a time, 3 random
    size_t off = 0; while (off < n) { size_t k = mode == 0 ? n - off : mode == 1 ? 1 : 1 + rnd() % (n - off < 9 ? n - off : 9); hio_feed_g2(&HI, b + off, k); off += k; }
}
static void sim_flush(void) { for (int i = 0; i < 100000 && HI.txq.len > HI.txpos && !HI.tx_err; i++) hio_flush_tx(&HI); }

// ------------------------------------------------------------------ T1: passthrough invariant over the captured session
static void run_capture_plain(int rc, int sm, int rb) {
    sim_setup(rc, sm, rb, 1, 777 + rc * 7 + sm * 13 + rb);
    for (int i = 0; i < nev; i++) {
        Ev *e = &evs[i];
        if (e->is_send) { sim_game_send(S_ref.p + e->off, e->len); }
        else { rb_add(&SM.kin, R_ref.p + e->off, e->len); sim_drain(); }
        CHECK(!RL->rx_eng && !RL->tx_eng, "engaged with no G2 (event %d)", i);
        if (fails > 20) return;
    }
    sim_drain(); sim_flush();
    CHECK(SM.game_rx.len == R_ref.len && !memcmp(SM.game_rx.p, R_ref.p, R_ref.len), "passthrough RX bytes differ (modes %d/%d/%d): %zu vs %zu", rc, sm, rb, SM.game_rx.len, R_ref.len);
    CHECK(SM.kout.len == S_ref.len && !memcmp(SM.kout.p, S_ref.p, S_ref.len), "passthrough TX bytes differ (modes %d/%d/%d): %zu vs %zu", rc, sm, rb, SM.kout.len, S_ref.len);
    CHECK(HI.rxq.len == 0 && HI.txq.len == 0, "queues not empty in passthrough");
    CHECK(SM.g2out.len == 0, "bytes emitted to G2 with no G2");
}

#include "tests_merge.inc"
#include "tests_more.inc"
#include "tests_pool3.inc"
#include "tests_plan3.inc"
#include "tests_n.inc"
#include "../mod/bar7.h"
#include "tests_bar7.inc"
#include "tests_s9.inc"
#include "tests_s10.inc"
#include "tests_s13.inc"
#include "tests_s14.inc"
#include "tests_s16.inc"
#include "tests_s17.inc"
#include "tests_s18.inc"
#include "tests_s19.inc"
#include "tests_s20.inc"
#include "tests_s21.inc"
#include "tests_s23.inc"
#include "tests_s24.inc"
#include "tests_s25.inc"
#include "tests_own.inc"
#include "tests_share.inc"

int main(int argc, char **argv) {
    if (argc < 3) { puts("usage: test.exe <host-log> <S1 socket>"); return 2; }
    load(argv[1], atoi(argv[2])); build_ref();
    printf("capture: %d chunks, %d events, host->G1 %zu bytes, G1->host %zu bytes\n", nch, nev, S_ref.len, R_ref.len);
    if (getenv("SHARE_ONLY")) { t_share_all(); printf(fails ? "RESULT: %d FAILURES (%d checks)\n" : "RESULT: ALL PASSED (%d checks)\n", fails ? fails : nchecks, nchecks); return fails ? 1 : 0; }
    if (getenv("OWN_ONLY")) { t_own_all(); printf(fails ? "RESULT: %d FAILURES (%d checks)\n" : "RESULT: ALL PASSED (%d checks)\n", fails ? fails : nchecks, nchecks); return fails ? 1 : 0; }
    if (getenv("S25_ONLY")) { t_s25_all(); printf(fails ? "RESULT: %d FAILURES (%d checks)\n" : "RESULT: ALL PASSED (%d checks)\n", fails ? fails : nchecks, nchecks); return fails ? 1 : 0; }
    if (getenv("S24_ONLY")) { t_s24_all(); printf(fails ? "RESULT: %d FAILURES (%d checks)\n" : "RESULT: ALL PASSED (%d checks)\n", fails ? fails : nchecks, nchecks); return fails ? 1 : 0; }
    if (getenv("S23_ONLY")) { t_s23_all(); printf(fails ? "RESULT: %d FAILURES (%d checks)\n" : "RESULT: ALL PASSED (%d checks)\n", fails ? fails : nchecks, nchecks); return fails ? 1 : 0; }
    if (getenv("S21_ONLY")) { t_s21_all(); printf(fails ? "RESULT: %d FAILURES (%d checks)\n" : "RESULT: ALL PASSED (%d checks)\n", fails ? fails : nchecks, nchecks); return fails ? 1 : 0; }
    if (getenv("S19_ONLY")) { t_s19_all(); t_s20_all(); printf(fails ? "RESULT: %d FAILURES (%d checks)\n" : "RESULT: ALL PASSED (%d checks)\n", fails ? fails : nchecks, nchecks); return fails ? 1 : 0; }
    if (getenv("S18_ONLY")) { t_s18_all(); printf(fails ? "RESULT: %d FAILURES (%d checks)\n" : "RESULT: ALL PASSED (%d checks)\n", fails ? fails : nchecks, nchecks); return fails ? 1 : 0; }
    if (getenv("S17_ONLY")) { t_s17_all(); printf(fails ? "RESULT: %d FAILURES (%d checks)\n" : "RESULT: ALL PASSED (%d checks)\n", fails ? fails : nchecks, nchecks); return fails ? 1 : 0; }
    if (getenv("S16_ONLY")) { t_s16_all(); printf(fails ? "RESULT: %d FAILURES (%d checks)\n" : "RESULT: ALL PASSED (%d checks)\n", fails ? fails : nchecks, nchecks); return fails ? 1 : 0; }
    if (getenv("S14_ONLY")) { t_s14_all(); printf(fails ? "RESULT: %d FAILURES (%d checks)\n" : "RESULT: ALL PASSED (%d checks)\n", fails ? fails : nchecks, nchecks); return fails ? 1 : 0; }
    if (getenv("S13_ONLY")) { t_s13_all(); printf(fails ? "RESULT: %d FAILURES (%d checks)\n" : "RESULT: ALL PASSED (%d checks)\n", fails ? fails : nchecks, nchecks); return fails ? 1 : 0; }   // development shortcut: only the stage 13 tests
    run_all_tests();
    t_n_all();
    t_s9_all();
    t_s10_all();
    t_s13_all();
    t_s14_all();
    t_s16_all();
    t_s17_all();
    t_s18_all();
    t_s19_all(); t_s20_all();
    t_s21_all();
    t_s23_all();
    t_s24_all();
    t_s25_all();
    t_own_all();
    t_share_all();
    printf(fails ? "RESULT: %d FAILURES (%d checks)\n" : "RESULT: ALL PASSED (%d checks)\n", fails ? fails : nchecks, nchecks);
    return fails ? 1 : 0;
}

