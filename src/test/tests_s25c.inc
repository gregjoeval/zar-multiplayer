// tests_s25c.inc (mod 21.1): C - the control channel's send queue (ctlq.h). Included by tests_s25.inc.
#include "../mod/ctlq.h"
typedef struct { RBuf got; int mode, cap, budget; uint64_t rng; long calls; } CqSock;
static int cqs_send(void *ud, const uint8_t *b, int n) {
    CqSock *s = (CqSock *)ud; s->calls++; int k;
    switch (s->mode) { case 0: k = n; break; case 1: k = n < s->cap ? n : s->cap; break; case 2: return 0; case 3: return -1; case 5: k = n < s->budget ? n : s->budget; s->budget -= k; break;
        default: s->rng = s->rng * 6364136223846793005ULL + 1442695040888963407ULL; k = (int)((s->rng >> 33) % (uint64_t)(n + 1)); if (((s->rng >> 20) & 3) == 0) k = 0; break; }
    if (k > 0) rb_add(&s->got, b, (size_t)k); return k;
}
static void cq_frame(uint8_t *f, uint32_t n, uint32_t id) { for (uint32_t i = 0; i < n; i++) f[i] = (uint8_t)(id * 31 + i * 7 + 1); }
static void t_s25_ctlq(void) {
    CqSock S; CtlQ q; uint8_t f[600]; int64_t now = 1000;
    // whole frame, socket takes everything: nothing queued
    memset(&S, 0, sizeof S); memset(&q, 0, sizeof q); cq_frame(f, 20, 1);
    CHECK(cq_send(&q, cqs_send, &S, f, 20, now) == CQ_OK && cq_pending(&q) == 0 && S.got.len == 24 && rd32(S.got.p) == 20 && !memcmp(S.got.p + 4, f, 20), "S25 C whole frame written at once, nothing queued");
    // partial write: the rest is queued, drained later, the stream is exactly the frame
    S.mode = 1; S.cap = 5; S.got.len = 0; cq_frame(f, 40, 2);
    CHECK(cq_send(&q, cqs_send, &S, f, 40, now) == CQ_OK && S.got.len == 5 && cq_pending(&q) == 39, "S25 C partial send: 5 of 44 bytes written, 39 queued (%zu / %zu)", S.got.len, cq_pending(&q));
    for (int i = 0; i < 20 && cq_pending(&q); i++) CHECK(cq_pump(&q, cqs_send, &S, now + i) == CQ_OK, "S25 C pump while draining");
    CHECK(cq_pending(&q) == 0 && S.got.len == 44 && rd32(S.got.p) == 40 && !memcmp(S.got.p + 4, f, 40), "S25 C the queued rest completes exactly the same frame");
    // would block entirely: whole frame queued, the next frames queue BEHIND it (never interleave), order kept after the socket opens
    S.mode = 2; S.got.len = 0; cq_clear(&q); uint8_t g[3][100]; for (int i = 0; i < 3; i++) cq_frame(g[i], 30 + (uint32_t)i * 10, 10 + (uint32_t)i);
    for (int i = 0; i < 3; i++) CHECK(cq_send(&q, cqs_send, &S, g[i], 30 + (uint32_t)i * 10, now) == CQ_OK, "S25 C would-block: frame %d queued", i);
    CHECK(S.got.len == 0 && cq_pending(&q) == 34 + 44 + 54, "S25 C would-block: nothing written, 132 bytes queued (%zu)", cq_pending(&q));
    S.mode = 1; S.cap = 7; for (int i = 0; i < 100 && cq_pending(&q); i++) cq_pump(&q, cqs_send, &S, now + 10);
    { FrameAsm a; memset(&a, 0, sizeof a); fa_feed(&a, S.got.p, S.got.len); const uint8_t *p; uint32_t n; int k = 0, ok = 1; while (fa_next(&a, &p, &n) == 1) { ok &= n == 30 + (uint32_t)k * 10 && !memcmp(p, g[k], n); k++; } CHECK(k == 3 && ok && a.b.len == a.pos, "S25 C frames arrive whole and in order after would-block (%d frames)", k); rb_free(&a.b); }
    // a frame sent while an older one is half written waits behind it
    S.got.len = 0; cq_clear(&q); S.mode = 1; S.cap = 6; cq_send(&q, cqs_send, &S, g[0], 30, now); S.mode = 2; cq_send(&q, cqs_send, &S, g[1], 40, now); S.mode = 0; cq_pump(&q, cqs_send, &S, now);
    CHECK(S.got.len == 34 + 44 && !memcmp(S.got.p + 4, g[0], 30) && !memcmp(S.got.p + 34 + 4, g[1], 40), "S25 C a half-written frame is finished before the next one starts");
    // oversize frame: refused, nothing written or queued, the stream is untouched
    S.got.len = 0; cq_clear(&q); S.mode = 0; { uint8_t big[700]; memset(big, 1, sizeof big); CHECK(cq_send(&q, cqs_send, &S, big, 601, now) == CQ_REFUSED && S.got.len == 0 && cq_pending(&q) == 0, "S25 C oversize frame refused, nothing sent"); CHECK(cq_try(&q, cqs_send, &S, big, 601, now) == CQ_REFUSED, "S25 C oversize cursor frame refused"); }
    // overflow: a socket that never takes a byte; the bound is exact and the queue never holds more than CQ_MAX
    S.mode = 2; S.got.len = 0; cq_clear(&q); cq_frame(f, 60, 3); int taken = 0, last = CQ_OK;
    for (int i = 0; i < 2000 && last == CQ_OK; i++) { last = cq_send(&q, cqs_send, &S, f, 60, now); if (last == CQ_OK) taken++; CHECK(cq_pending(&q) <= CQ_MAX, "S25 C queue above its bound (%zu)", cq_pending(&q)); }
    CHECK(taken == (int)(CQ_MAX / 64) && last == CQ_E_FULL && cq_pending(&q) == CQ_MAX, "S25 C overflow: %d frames of 64 bytes fit, the next one reports CQ_E_FULL (queue %zu)", taken, cq_pending(&q));
    CHECK(!strcmp(cq_why(CQ_E_FULL), "control send queue is full: the peer does not read"), "S25 C overflow text");
    // stall: no byte accepted for CQ_STALL_MS drops the connection; progress restarts the clock
    S.mode = 2; cq_clear(&q); now = 5000; cq_send(&q, cqs_send, &S, f, 60, now);
    CHECK(cq_pump(&q, cqs_send, &S, now + CQ_STALL_MS) == CQ_OK && cq_pump(&q, cqs_send, &S, now + CQ_STALL_MS + 1) == CQ_E_STALL, "S25 C stall: fine at %d ms, dropped just after", CQ_STALL_MS);
    S.mode = 5; S.budget = 1; CHECK(cq_pump(&q, cqs_send, &S, now + 3000) == CQ_OK && cq_pending(&q) > 0, "S25 C a byte accepted at 3000 ms: ok, the rest still waits"); S.mode = 2;
    CHECK(cq_pump(&q, cqs_send, &S, now + 3000 + CQ_STALL_MS) == CQ_OK && cq_pump(&q, cqs_send, &S, now + 3000 + CQ_STALL_MS + 1) == CQ_E_STALL, "S25 C ... which restarts the stall clock");
    cq_clear(&q); CHECK(cq_pump(&q, cqs_send, &S, now + 100000) == CQ_OK, "S25 C an empty queue never stalls");
    // hard errors
    S.mode = 3; cq_clear(&q); CHECK(cq_send(&q, cqs_send, &S, f, 10, now) == CQ_E_SEND && cq_try(&q, cqs_send, &S, f, 10, now) == CQ_E_SEND, "S25 C send error reported by send / try");
    S.mode = 2; cq_send(&q, cqs_send, &S, f, 10, now); S.mode = 3; CHECK(cq_pump(&q, cqs_send, &S, now + 1) == CQ_E_SEND && cq_send(&q, cqs_send, &S, f, 10, now) == CQ_E_SEND, "S25 C send error found while draining");
    // cursor frames (cq_try): taken only if written at once; a busy socket coalesces; a half-written one leaves its rest in the queue and later frames queue behind it
    S.got.len = 0; cq_clear(&q); S.mode = 2; CHECK(cq_try(&q, cqs_send, &S, f, 12, now) == CQ_REFUSED && cq_pending(&q) == 0, "S25 C cursor frame on a busy socket: refused, nothing queued");
    S.mode = 1; S.cap = 9; CHECK(cq_try(&q, cqs_send, &S, f, 12, now) == CQ_OK && S.got.len == 9 && cq_pending(&q) == 7, "S25 C cursor frame written partly: the rest is queued");
    S.mode = 2; CHECK(cq_try(&q, cqs_send, &S, f, 12, now) == CQ_REFUSED && cq_pending(&q) == 7, "S25 C no further cursor frame while the rest is pending");
    S.mode = 2; CHECK(cq_send(&q, cqs_send, &S, g[1], 40, now) == CQ_OK && cq_pending(&q) == 7 + 44, "S25 C a mandatory frame queues behind the cursor frame's rest");
    S.mode = 0; cq_pump(&q, cqs_send, &S, now); { FrameAsm a; memset(&a, 0, sizeof a); fa_feed(&a, S.got.p, S.got.len); const uint8_t *p; uint32_t n; int k = 0, ok = 1; while (fa_next(&a, &p, &n) == 1) { ok &= (k == 0 ? n == 12 : n == 40); k++; } CHECK(k == 2 && ok, "S25 C the cursor frame and the next frame arrive whole, in order"); rb_free(&a.b); }
    // fuzz: random frame sizes and random socket behaviour (partial, blocked, all); mandatory and cursor frames mixed; afterwards the receiver's stream is exactly the frames that were taken, in order
    for (int run = 0; run < 300; run++) {
        memset(&S, 0, sizeof S); S.mode = 4; S.rng = (uint64_t)run * 977 + 5; cq_clear(&q); uint64_t r = (uint64_t)run * 31 + 7; RBuf expect = {0}; int64_t t = 1000; int nsent = 0;
        for (int step = 0; step < 400; step++) {
            r = r * 6364136223846793005ULL + 1442695040888963407ULL; uint32_t n = 1 + (uint32_t)((r >> 33) % 120); cq_frame(f, n, (uint32_t)step); t += 2;
            int cur = ((r >> 20) & 3) == 0; int rc = cur ? cq_try(&q, cqs_send, &S, f, n, t) : cq_send(&q, cqs_send, &S, f, n, t);
            if (rc == CQ_OK) { uint8_t h[4]; wr32(h, n); rb_add(&expect, h, 4); rb_add(&expect, f, n); nsent++; } else CHECK(rc == CQ_REFUSED && cur, "S25 C fuzz: unexpected result %d", rc);
            if ((r >> 40) & 1) cq_pump(&q, cqs_send, &S, t);
        }
        S.mode = 1; S.cap = 13; for (int i = 0; i < 5000 && cq_pending(&q); i++) cq_pump(&q, cqs_send, &S, t + 1);
        CHECK(cq_pending(&q) == 0 && S.got.len == expect.len && !memcmp(S.got.p, expect.p, expect.len), "S25 C fuzz run %d: stream differs from the frames sent in order (%zu vs %zu bytes, %d frames)", run, S.got.len, expect.len, nsent);
        rb_free(&expect); rb_free(&S.got);
    }
    cq_free(&q); rb_free(&S.got);
}
