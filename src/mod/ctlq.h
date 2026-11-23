// ctlq.h (mod 21.1) - pure (no Windows API): the send queue of ONE control connection (host side: one per guest; guest side: one to the host).
//
// Why it exists: the control channel's frames (roster, latency table, final mode, cursors, hashes) used to be written with up to 200 retries of Sleep(1) while the host held the relay lock (g_rcs), and a write that
// gave up after a partial write left that connection's stream corrupt without ever dropping it. The host game's own network hooks (send / recv / accept / the Cmd post-hook) take the same lock, so one guest
// that stopped reading its control socket could stall the host game for up to ~200 ms per frame. Now:
//   * nothing here ever sleeps or waits: a frame is written at once if the socket takes it, the rest (or the whole frame) is queued;
//   * the queue keeps the bytes in the order the frames were sent: a frame is never started before the bytes of the earlier ones were handed to the socket, so frames never interleave;
//   * the owner drains the queue on its loop (cq_pump), and drops the connection (its existing drop path) when a frame would overflow the bound (CQ_MAX) or the socket accepted nothing for CQ_STALL_MS.
// The socket is a callback: fn(ud, bytes, n) returns the number of bytes taken (> 0), 0 = would block (nothing taken, not an error) or < 0 = hard error.
#ifndef CTLQ_H
#define CTLQ_H
#include "relay.h"

#define CQ_MAX (64u << 10)             // most unsent bytes held for one connection
#define CQ_STALL_MS 4000               // bytes waiting and the socket accepted none of them for this long: the peer is gone or not reading
#define CQ_FRAME_MAX 600u              // largest frame payload (every control frame is far smaller)
enum { CQ_OK = 1, CQ_REFUSED = 0, CQ_E_SEND = -1, CQ_E_FULL = -2, CQ_E_STALL = -3 };      // CQ_REFUSED: the frame was NOT taken (cq_try: the socket is busy; cq_send: oversize); the connection is fine
typedef int (*CqSend)(void *ud, const uint8_t *b, int n);
typedef struct { uint8_t *p; size_t len, pos, cap; int64_t t_prog; } CtlQ;      // pending bytes = p[pos .. len); t_prog = when the socket last took a byte (or when the queue last became non-empty)

static size_t cq_pending(const CtlQ *q) { return q->len - q->pos; }
static void cq_clear(CtlQ *q) { q->len = q->pos = 0; q->t_prog = 0; }
static void cq_free(CtlQ *q) { free(q->p); memset(q, 0, sizeof *q); }
static const char *cq_why(int code) { return code == CQ_E_FULL ? "control send queue is full: the peer does not read" : code == CQ_E_STALL ? "the peer accepted no control data for several seconds" : "control send failed"; }
static int cq_add(CtlQ *q, const uint8_t *b, size_t n) {      // 0 = would exceed CQ_MAX or out of memory (nothing is added)
    if (q->pos == q->len) q->pos = q->len = 0;
    if (cq_pending(q) + n > CQ_MAX) return 0;
    if (q->len + n > q->cap) {
        if (q->pos) { memmove(q->p, q->p + q->pos, q->len - q->pos); q->len -= q->pos; q->pos = 0; }
        if (q->len + n > q->cap) { size_t nc = q->cap ? q->cap : 1024; while (nc < q->len + n) nc *= 2; uint8_t *np = (uint8_t *)realloc(q->p, nc); if (!np) return 0; q->p = np; q->cap = nc; }
    }
    memcpy(q->p + q->len, b, n); q->len += n; return 1;
}
// hands queued bytes to the socket while it takes them. CQ_OK or CQ_E_SEND.
static int cq_drain(CtlQ *q, CqSend fn, void *ud, int64_t now) {
    while (cq_pending(q)) {
        size_t want = cq_pending(q); int r = fn(ud, q->p + q->pos, want > 65536 ? 65536 : (int)want);
        if (r < 0) return CQ_E_SEND;
        if (r == 0) break;
        q->pos += (size_t)r; q->t_prog = now;
    }
    if (q->pos == q->len) q->pos = q->len = 0;
    return CQ_OK;
}
// the owner's loop calls this about every few ms: drains, and reports a dead connection (hard error, or no progress for CQ_STALL_MS). CQ_OK = nothing wrong.
static int cq_pump(CtlQ *q, CqSend fn, void *ud, int64_t now) {
    if (!cq_pending(q)) return CQ_OK;
    int r = cq_drain(q, fn, ud, now); if (r != CQ_OK) return r;
    if (cq_pending(q) && now - q->t_prog > CQ_STALL_MS) return CQ_E_STALL;
    return CQ_OK;
}
// sends one frame (u32 LE length + payload) behind everything already sent / queued. Whole or queued: CQ_OK. CQ_E_FULL / CQ_E_SEND: drop the connection. Never sleeps.
static int cq_send(CtlQ *q, CqSend fn, void *ud, const uint8_t *f, uint32_t n, int64_t now) {
    if (n > CQ_FRAME_MAX) return CQ_REFUSED;
    uint8_t buf[4 + CQ_FRAME_MAX]; wr32(buf, n); memcpy(buf + 4, f, n); size_t tot = 4 + (size_t)n;
    if (cq_pending(q)) { int r = cq_drain(q, fn, ud, now); if (r != CQ_OK) return r; }
    size_t off = 0;
    if (!cq_pending(q)) {
        int r = fn(ud, buf, (int)tot);
        if (r < 0) return CQ_E_SEND;
        if (r > 0) off = (size_t)r > tot ? tot : (size_t)r;
        if (off == tot) return CQ_OK;
    }
    if (!cq_pending(q)) q->t_prog = now;          // the queue becomes non-empty now: the stall clock starts
    if (!cq_add(q, buf + off, tot - off)) return CQ_E_FULL;
    return CQ_OK;
}
// a frame that may be skipped (cursor states coalesce to the latest one): taken only if it can be written at once; only the unsent rest of a partly written frame is queued.
// CQ_OK = taken, CQ_REFUSED = the socket is busy (try again later with fresher data), CQ_E_SEND = drop the connection.
static int cq_try(CtlQ *q, CqSend fn, void *ud, const uint8_t *f, uint32_t n, int64_t now) {
    if (n > CQ_FRAME_MAX) return CQ_REFUSED;
    if (cq_pending(q)) { int r = cq_drain(q, fn, ud, now); if (r != CQ_OK) return r; if (cq_pending(q)) return CQ_REFUSED; }
    uint8_t buf[4 + CQ_FRAME_MAX]; wr32(buf, n); memcpy(buf + 4, f, n); size_t tot = 4 + (size_t)n;
    int r = fn(ud, buf, (int)tot);
    if (r < 0) return CQ_E_SEND;
    if (r == 0) return CQ_REFUSED;
    size_t off = (size_t)r > tot ? tot : (size_t)r;
    if (off < tot) { q->t_prog = now; if (!cq_add(q, buf + off, tot - off)) return CQ_E_FULL; }
    return CQ_OK;
}
#endif
