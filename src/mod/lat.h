// lat.h (stage 17) - pure (no Windows API) logic of the per-player latency display:
//   * the host-side round-trip table to every guest (smoothed, capped, stale entries dropped): guest 1 comes from the game's own measurement (read by the glue), guests 2+ from the mod's
//     own Ping / Pong frames on their data links (the mod sends a Ping about twice a second; the guest's game echoes the 8-byte body in a Pong, as it does for every Ping)
//   * the small private control frame K_P3_LAT (host -> guest, about once a second) that carries the table to the guests; strictly range-checked; a build that does not know the kind ignores it
// PRESENTATION ONLY: nothing the simulation, the hashes or the game's own streams use is read or written here. Included by relay.h (after the kind enum).
#ifndef LAT_H
#define LAT_H
#include <stdint.h>
#include <string.h>

#define K_P3_LAT 0x3B             // host->guest control frame: u8 ver=1, u8 count, count x (u8 idx 1..NG_MAX, u16 LE round trip host<->guest idx in ms)
#define LAT_CAP_MS 999            // longest value shown / sent by the host ("999+")
#define LAT_WIRE_MAX 9999         // largest value a receiver accepts on the wire (anything above = malformed)
#define LAT_STALE_US 6000000      // a measurement older than this is "unknown" (about 12 missed pings)
#define LAT_MAX_RTT_US 30000000   // a single sample above this is rejected (stale / forged stamp)
#define LAT_ALPHA 0.3             // smoothing of the mod's own samples (the game's own value is already smoothed)
#define LAT_FRAME_MAX 24          // 3 + 3 * NG_MAX

typedef struct { int have; double us; int64_t t_us; } LatE;
#ifdef ZAR_DEV
typedef struct { LatE e[NG_MAX + 1]; int64_t dbg_us[NG_MAX + 1]; uint64_t n_samples, n_rejected; } Lat;
#else
typedef struct { LatE e[NG_MAX + 1]; uint64_t n_samples, n_rejected; } Lat;
#endif

static int64_t (*lat_clock_us)(void);                 // monotonic microseconds (QueryPerformanceCounter in the DLL, a fake clock in the tests); NULL = no clock: nothing is measured
static int64_t lat_now(void) { return lat_clock_us ? lat_clock_us() : 0; }

static void lat_reset(Lat *L, int g) { if (g >= 0 && g <= NG_MAX) memset(&L->e[g], 0, sizeof L->e[g]); }
// the 9-byte Ping the mod sends to an extra guest: kind, u64 stamp (microseconds of lat_clock_us); the guest's game answers with a Pong carrying the same 8 bytes
static uint32_t lat_enc_ping(uint8_t *f, int64_t now_us) { f[0] = K_PING; wr64(f + 1, (uint64_t)now_us); return 9; }
// one round-trip sample (microseconds) of guest g
static void lat_sample(Lat *L, int g, double rtt_us, int64_t now_us) {
    if (g < 1 || g > NG_MAX || !(rtt_us >= 0.0) || rtt_us > (double)LAT_MAX_RTT_US) { L->n_rejected++; return; }
#ifdef ZAR_DEV
    rtt_us += (double)L->dbg_us[g];                    // development switch only: an artificial extra delay (0 in normal use)
#endif
    LatE *e = &L->e[g];
    if (!e->have || now_us - e->t_us > LAT_STALE_US) e->us = rtt_us; else e->us = LAT_ALPHA * rtt_us + (1.0 - LAT_ALPHA) * e->us;
    e->have = 1; e->t_us = now_us; L->n_samples++;
}
// a Pong frame from guest g (kind byte + 8-byte body = the stamp of our Ping)
static void lat_pong(Lat *L, int g, const uint8_t *f, uint32_t n, int64_t now_us) {
    if (n < 9 || f[0] != K_PONG || now_us <= 0) return;
    uint64_t st = rd64(f + 1);
    if (st == 0 || st > (uint64_t)now_us) { L->n_rejected++; return; }
    lat_sample(L, g, (double)((uint64_t)now_us - st), now_us);
}
// the smoothed round trip in whole ms (rounded, capped at LAT_CAP_MS), -1 = unknown (never measured / too old)
static int lat_get_ms(const Lat *L, int g, int64_t now_us) {
    if (g < 1 || g > NG_MAX || !L->e[g].have || now_us - L->e[g].t_us > LAT_STALE_US) return -1;
    int v = (int)(L->e[g].us / 1000.0 + 0.5); return v > LAT_CAP_MS ? LAT_CAP_MS : v;
}
// the game's own measurement: smoothed round-trip float (seconds) times the game's factor (1000) = the number its status line prints ({ms}, truncated). -1 = not usable.
static int lat_game_ms(float rtt, float factor) {
    double v = (double)rtt * (double)factor;
    if (!(v >= 0.0) || !(v < 60000.0) || !(factor >= 1.0f) || !(factor <= 100000.0f)) return -1;
    int m = (int)v; return m > LAT_CAP_MS ? LAT_CAP_MS : m;
}

// ---- wire ----
// ms[1..NG_MAX]: -1 = not known (left out). Returns the frame length (<= LAT_FRAME_MAX).
static uint32_t lat_enc(uint8_t *f, const int *ms) {
    uint32_t k = 3; int c = 0;
    for (int i = 1; i <= NG_MAX; i++) if (ms[i] >= 0) { int v = ms[i] > LAT_CAP_MS ? LAT_CAP_MS : ms[i]; f[k++] = (uint8_t)i; f[k++] = (uint8_t)v; f[k++] = (uint8_t)(v >> 8); c++; }
    f[0] = K_P3_LAT; f[1] = 1; f[2] = (uint8_t)c; return k;
}
// 1 = ok (ms[0..NG_MAX] filled, unknown = -1), 0 = malformed (wrong version / length / index / duplicate / value)
static int lat_parse(const uint8_t *f, uint32_t n, int *ms) {
    for (int i = 0; i <= NG_MAX; i++) ms[i] = -1;
    if (n < 3 || f[0] != K_P3_LAT || f[1] != 1 || f[2] > NG_MAX || n != 3u + 3u * f[2]) return 0;
    for (int c = 0; c < f[2]; c++) {
        unsigned idx = f[3 + 3 * c], v = f[4 + 3 * c] | (unsigned)f[5 + 3 * c] << 8;
        if (idx < 1 || idx > NG_MAX || v > LAT_WIRE_MAX || ms[idx] >= 0) return 0;
        ms[idx] = (int)v;
    }
    return 1;
}
#endif
