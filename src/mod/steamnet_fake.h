// steamnet_fake.h (stage 24, mod 21.0) - DEVELOPMENT / TEST ONLY: lets several game windows on ONE PC play the Steam mode against a FAKE Steam (test\fakesteam-hub.c) instead of the real one, because one Steam
// account cannot connect to itself. Switched on ONLY by the environment variable ZAR_STEAM_FAKE=<rpc port>:<node index> (never by zar.ini; it is not documented for players). Without the variable nothing
// in this file runs. Every Steam call of the mod's core is then a small blocking request to the hub on 127.0.0.1 (main thread only, like the real calls), and the hub's callbacks are fed to the same filter
// (sn_cb_filter) that the manual-dispatch wrapper uses with real Steam. The real game's Steam pump is not involved (it keeps talking to the real Steam).
#ifndef STEAMNET_FAKE_H
#define STEAMNET_FAKE_H
#include "steamnet.h"
#define FK_SEND(s, b, n, f) (o_send ? o_send((s), (b), (n), (f)) : send((s), (b), (n), (f)))       // (the DLL's un-hooked originals once its Winsock hooks exist)
#define FK_RECV(s, b, n, f) (o_recv ? o_recv((s), (b), (n), (f)) : recv((s), (b), (n), (f)))
static SOCKET g_fk = INVALID_SOCKET; static int g_fk_on, g_fk_node; static uint64_t g_fk_self;
static int fk_io(int op, const uint8_t *in, uint32_t inn, uint8_t *out, uint32_t cap, uint32_t *outn) {
    if (g_fk == INVALID_SOCKET) return 0;
    uint8_t h[5]; sn_wr32(h, inn); h[4] = (uint8_t)op; if (FK_SEND(g_fk, (const char *)h, 5, 0) != 5) return 0; if (inn && FK_SEND(g_fk, (const char *)in, (int)inn, 0) != (int)inn) return 0;
    uint8_t l[4]; int g = 0; while (g < 4) { int r = FK_RECV(g_fk, (char *)l + g, 4 - g, 0); if (r <= 0) { closesocket(g_fk); g_fk = INVALID_SOCKET; return 0; } g += r; }
    uint32_t n = sn_rd32(l); if (n > cap) { n = 0; return 0; }
    g = 0; while ((uint32_t)g < n) { int r = FK_RECV(g_fk, (char *)out + g, (int)n - g, 0); if (r <= 0) { closesocket(g_fk); g_fk = INVALID_SOCKET; return 0; } g += r; }
    if (outn) *outn = n; return 1;
}
static uint64_t fk_u64(int op, const uint8_t *in, uint32_t n) { uint8_t o[16]; uint32_t k = 0; return fk_io(op, in, n, o, sizeof o, &k) && k >= 8 ? sn_rd64(o) : 0; }
static uint32_t fk_u32(int op, const uint8_t *in, uint32_t n) { uint8_t o[16]; uint32_t k = 0; return fk_io(op, in, n, o, sizeof o, &k) && k >= 4 ? sn_rd32(o) : 0; }
static uint64_t fk_self(void *ud) { (void)ud; return g_fk_self; }
static uint64_t fk_create(void *ud, int t, int m) { (void)ud; uint8_t b[8]; sn_wr32(b, (uint32_t)t); sn_wr32(b + 4, (uint32_t)m); return fk_u64(2, b, 8); }
static uint64_t fk_join(void *ud, uint64_t l) { (void)ud; uint8_t b[8]; sn_wr64(b, l); return fk_u64(3, b, 8); }
static void fk_leave(void *ud, uint64_t l) { (void)ud; uint8_t b[8], o[8]; sn_wr64(b, l); fk_io(4, b, 8, o, sizeof o, NULL); }
static int fk_set_data(void *ud, uint64_t l, const char *k, const char *v) { (void)ud; uint8_t b[96]; size_t kl = strlen(k), vl = strlen(v); if (kl + vl > 60) return 0; sn_wr64(b, l); sn_wr32(b + 8, (uint32_t)kl); memcpy(b + 12, k, kl); memcpy(b + 12 + kl, v, vl); return (int)fk_u32(5, b, (uint32_t)(12 + kl + vl)); }
static int fk_get_data(void *ud, uint64_t l, const char *k, char *out, int cap) { (void)ud; uint8_t b[64], o[64]; uint32_t n = 0; size_t kl = strlen(k); if (kl > 40) return 0; sn_wr64(b, l); memcpy(b + 8, k, kl); if (!fk_io(6, b, (uint32_t)(8 + kl), o, sizeof o, &n) || n < 4) return 0; int r = (int)sn_rd32(o); if (r <= 0 || r >= cap || (uint32_t)r + 4 > n) return 0; memcpy(out, o + 4, (size_t)r); out[r] = 0; return r; }
static int fk_request_data(void *ud, uint64_t l) { (void)ud; uint8_t b[8]; sn_wr64(b, l); return (int)fk_u32(7, b, 8); }
static int fk_joinable(void *ud, uint64_t l, int on) { (void)ud; uint8_t b[12]; sn_wr64(b, l); sn_wr32(b + 8, (uint32_t)on); return (int)fk_u32(8, b, 12); }
static int fk_nmem(void *ud, uint64_t l) { (void)ud; uint8_t b[8]; sn_wr64(b, l); return (int)fk_u32(9, b, 8); }
static uint64_t fk_member(void *ud, uint64_t l, int i) { (void)ud; uint8_t b[12]; sn_wr64(b, l); sn_wr32(b + 8, (uint32_t)i); return fk_u64(10, b, 12); }
static uint64_t fk_owner(void *ud, uint64_t l) { (void)ud; uint8_t b[8]; sn_wr64(b, l); return fk_u64(11, b, 8); }
static int fk_overlay(void *ud) { (void)ud; return 1; }
static void fk_invite(void *ud, uint64_t l) { (void)ud; (void)l; uint8_t o[8]; fk_io(18, NULL, 0, o, sizeof o, NULL); }
static int fk_send(void *ud, uint64_t peer, const void *d, uint32_t n, int flags, int ch) { (void)ud; static uint8_t b[SN_MAX_FRAME + 64]; if (n > SN_MAX_FRAME + 40) return 8; sn_wr64(b, peer); sn_wr32(b + 8, (uint32_t)ch); sn_wr32(b + 12, (uint32_t)flags); sn_wr32(b + 16, n); memcpy(b + 20, d, n); return (int)fk_u32(12, b, 20 + n); }
static int fk_poll(void *ud, int ch, SnRxFn fn, void *ctx, int max) {
    (void)ud; static uint8_t o[1 << 20]; uint32_t n = 0, got = 0; uint8_t b[8]; sn_wr32(b, (uint32_t)ch); sn_wr32(b + 4, (uint32_t)(max > 16 ? 16 : max));
    if (!fk_io(13, b, 8, o, sizeof o, &n) || n < 4) return 0; uint32_t cnt = sn_rd32(o), p = 4;
    for (uint32_t i = 0; i < cnt && p + 12 <= n; i++) { uint64_t peer = sn_rd64(o + p); uint32_t l = sn_rd32(o + p + 8); p += 12; if (p + l > n) break; fn(ctx, peer, o + p, l); p += l; got++; }
    return (int)got;
}
static int fk_accept(void *ud, uint64_t peer) { (void)ud; uint8_t b[8]; sn_wr64(b, peer); return (int)fk_u32(14, b, 8); }
static int fk_close(void *ud, uint64_t peer) { (void)ud; uint8_t b[8]; sn_wr64(b, peer); return (int)fk_u32(15, b, 8); }
static int fk_api_result(void *ud, uint64_t call, void *buf, int cap, int expected) { (void)ud; (void)expected; uint8_t b[8], o[32]; uint32_t n = 0; sn_wr64(b, call); if (!fk_io(16, b, 8, o, sizeof o, &n) || n < 20 || !sn_rd32(o)) return 0; memcpy(buf, o + 4, (size_t)cap < 16 ? (size_t)cap : 16); return 1; }
static size_t fk_peek(void *ud, void *dst, const void *src, size_t n) { (void)ud; return so_peek(dst, src, n); }
static SnSteam fk_table(void) {
    SnSteam s; memset(&s, 0, sizeof s); s.self_id = fk_self; s.create_lobby = fk_create; s.join_lobby = fk_join; s.leave_lobby = fk_leave; s.set_lobby_data = fk_set_data; s.get_lobby_data = fk_get_data; s.request_lobby_data = fk_request_data;
    s.set_joinable = fk_joinable; s.num_members = fk_nmem; s.member_by_index = fk_member; s.owner = fk_owner; s.overlay_enabled = fk_overlay; s.invite_dialog = fk_invite; s.send = fk_send; s.poll = fk_poll; s.accept = fk_accept; s.close = fk_close; s.api_result = fk_api_result; s.peek = fk_peek;
    return s;
}
// returns 1 and sets g_fk_self when ZAR_STEAM_FAKE=<port>:<node> is set and the hub answers
static int fk_connect(const char *spec) {
    int port = atoi(spec); const char *c = strchr(spec, ':'); g_fk_node = c ? atoi(c + 1) : 0; if (port <= 0) return 0;
    g_fk = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP); struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons((u_short)port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(g_fk, (struct sockaddr *)&a, sizeof a) != 0) { closesocket(g_fk); g_fk = INVALID_SOCKET; return 0; }
    int one = 1; setsockopt(g_fk, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one); DWORD to = 3000; setsockopt(g_fk, SOL_SOCKET, SO_RCVTIMEO, (const char *)&to, sizeof to);
    uint8_t b[4], o[16]; uint32_t n = 0; sn_wr32(b, (uint32_t)g_fk_node); if (!fk_io(1, b, 4, o, sizeof o, &n) || n < 8) return 0; g_fk_self = sn_rd64(o); g_fk_on = 1; return 1;
}
// the hub's callbacks go through the SAME filter as the real manual-dispatch wrapper (called on the main thread, lock handled by the caller)
static void fk_pump_callbacks(SnCore *c, int64_t now) {
    static uint8_t o[16384]; uint32_t n = 0; if (!fk_io(17, NULL, 0, o, sizeof o, &n) || n < 4) return; uint32_t cnt = sn_rd32(o), p = 4;
    for (uint32_t i = 0; i < cnt && p + 8 <= n; i++) { int32_t id = (int32_t)sn_rd32(o + p), cub = (int32_t)sn_rd32(o + p + 4); p += 8; if (cub < 0 || p + (uint32_t)cub > n) break; sn_cb_filter(c, id, 1, o + p, (size_t)cub, now); p += (uint32_t)cub; }
}
#endif
