// stub-harness.c (stage 10) - runs the REAL loop-back stubs and the REAL loop engine of curhook.h (the code that runs inside the game) against synthetic "game" code that has the hazards of the
// two inlined cursor draw blocks: a RIP-relative compare at each hook site (7 / 8 bytes, as in the game), a block that clobbers callee-saved registers that are live-in AND live-out, writes stack
// slots, calls a draw function with a stack argument, reads the game's single remote-cursor state, and several jumps to the common exit. MinHook patches the middle of the function exactly as it
// does in the game. Fake game memory is one 7 MB array G whose offsets are the game's RVAs, so curhook.h's substitution code is exercised unchanged.
// Build: see tests\build-harness.ps1.   Run: stub-harness.exe   (exit code 0 = all passed)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <stdarg.h>
#include <string.h>
#include <math.h>
#include "../minhook/include/MinHook.h"
#include "../mod/modcore.h"
#include "../mod/cursors.h"
#include "../mod/gameaddr.h"        // the synthetic game state below sits at the offsets the mod uses (GA_*): no literal address of any game build in this file
#define GAS_(x) #x
#define GAS(x) GAS_(x)              // a GA_ number as text for the assembler (it accepts the u suffix)
#define G_SZ 0x720000               // above the highest global the mod reads (GA_G_D3D_SWAPCHAIN)

static uint8_t G[G_SZ] __attribute__((aligned(4096)));
static unsigned char *g_base = G;
static int g_role = ROLE_HOST, g_idxv = 0;
static int g_idx(void) { return g_idxv; }
static char g_logbuf[4096]; static int g_nlog;
static void logf_(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vsnprintf(g_logbuf, sizeof g_logbuf, fmt, ap); va_end(ap); g_nlog++; printf("   [mod log] %s\n", g_logbuf); }
#include "../mod/curhook.h"
#ifndef NOINLINE
#define NOINLINE __attribute__((noinline))
#endif
#include "../mod/msghook.h"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL(%d): ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// ---- the fake draw function: records what the "game code" draws ----
typedef struct { uint64_t xy; char name[40]; uint64_t nlen; uint32_t col; uint64_t list; uint32_t stack_arg; } Draw;
static Draw dlog[64]; static int nd;
volatile int g_flip;
void fake_draw(uint64_t xy, uint64_t nptr, uint64_t nlen, uint64_t list, uint32_t col) {
    if (nd >= 64) return; Draw *d = &dlog[nd++]; d->xy = xy; d->nlen = nlen; memset(d->name, 0, sizeof d->name); if (nptr && nlen < 39) memcpy(d->name, (void *)(uintptr_t)nptr, (size_t)nlen); d->col = col; d->list = list;
    if (g_flip) { g_flip = 0; InterlockedExchange(&g_cur_state, 2); }
    volatile uint64_t junk = xy * 3 + nlen; (void)junk;            // clobber some volatile registers like a real callee
}
// results of the post-block code (what the game would go on to use)
uint64_t out_rbx, out_r12, out_rsi, out_rdi_seen; float out_x10; uint32_t out_stack;
extern void fake_render_a(uint64_t list); extern void fake_render_b(uint64_t list);
extern unsigned char fake_a_entry[], fake_a_exit[], fake_b_entry[], fake_b_exit[];
float f_one = 1.0f;

#define G_PTR(rva) ((uintptr_t)G + (rva))
__asm__(
    ".intel_syntax noprefix\n.text\n"
    ".macro FAKE nm\n"
    ".globl fake_render_\\nm\n"
    "fake_render_\\nm:\n"
    "  push rbx\n  push rsi\n  push rdi\n  push rbp\n  push r12\n  sub rsp, 0x70\n"
    "  movaps [rsp+0x40], xmm6\n  movaps [rsp+0x50], xmm10\n"
    "  mov rsi, rcx\n  mov rbx, 1000\n  mov r12, 7\n  mov rbp, 0x5151\n  movss xmm10, [rip + f_one]\n  movss xmm6, [rip + f_one]\n  addss xmm6, xmm6\n"
    "  mov dword ptr [rsp+0x28], 0x1234\n"
    "  mov dword ptr [rsp+0x30], 0x77\n"                      // a stack slot the block READS (live-in, never written by it)
    ".globl fake_\\nm\\()_entry\n"
    "fake_\\nm\\()_entry:\n"
    "  cmp byte ptr [rip + G + " GAS(GA_G_CUR_VIS) "], 0\n"                // 7 bytes, RIP-relative: hook site
    "  jz 9f\n"
    "  mov rax, [rip + G + " GAS(GA_G_CUR_X) "]\n"                       // x,y (8 bytes)
    "  test rax, rax\n  jz 9f\n"                              // a second early exit to the common exit (the game's block has several)
    "  mov rcx, rax\n  mov rdx, [rip + G + " GAS(GA_G_PARTNER_NAME_PTR) "]\n  mov r8, [rip + G + " GAS(GA_G_PARTNER_NAME_LEN) "]\n  mov r9, rsi\n"
    "  movups xmm3, [rip + G + " GAS(GA_G_CUR_COLORS) "]\n  mov eax, 255\n  cvtsi2ss xmm2, eax\n  mulss xmm3, xmm2\n  cvttss2si eax, xmm3\n"
    "  mov dword ptr [rsp+0x20], eax\n"                       // 5th argument on the stack
    "  mov eax, [rsp+0x30]\n  add eax, [rsp+0x28]\n  mov [rsp+0x38], eax\n"
    "  call fake_draw\n"
    "  add rbx, 5\n  add r12, 3\n  addss xmm10, xmm10\n  mov rdi, 0xDEAD\n  mov rbp, 0xBEEF\n"      // clobbers callee-saved registers that are live-in AND live-out
    "  mov dword ptr [rsp+0x38], 0x9999\n"
    "9:\n"
    ".globl fake_\\nm\\()_exit\n"
    "fake_\\nm\\()_exit:\n"
    "  cmp qword ptr [rip + G + " GAS(GA_G_PING_COUNT) "], 0\n"               // 8 bytes, RIP-relative: second hook site (the common exit)
    "  jle 8f\n"
    "  add rbx, 1000000\n"                                     // a ping loop would be here (only when the ping count is positive)
    "8:\n"
    "  mov [rip + out_rbx], rbx\n  mov [rip + out_r12], r12\n  mov [rip + out_rsi], rsi\n  movss [rip + out_x10], xmm10\n  mov [rip + out_rdi_seen], rbp\n  mov eax, [rsp+0x38]\n  mov [rip + out_stack], eax\n"
    "  movaps xmm6, [rsp+0x40]\n  movaps xmm10, [rsp+0x50]\n  add rsp, 0x70\n  pop r12\n  pop rbp\n  pop rdi\n  pop rsi\n  pop rbx\n  ret\n"
    ".endm\n"
    "  FAKE a\n  FAKE b\n"
    ".att_syntax\n"
);

// ---- stage 11: a synthetic copy of the game's ping ring loop (FUN_140362cd0 0x3647ed..0x364850): the SAME instruction sequence that loads the entry's colour from the host / guest cells
// (movsd / blendvps / cmove, flags live from the cmp of the entry's flag byte), movd ecx,xmm6 / pextrd eax,xmm6,1, then the hook site (shl rax,32 / or rcx,rax = 4 + 3 bytes, as in the game), then it records the colour
// registers and the packed position of every entry into ring_log. r15 = &entry.flag as in the game.
typedef struct { float c[4]; uint64_t pos; } RingRec;
RingRec ring_log[8];
extern void fake_ping_render(void); extern unsigned char fake_ping_site[];
__asm__(
    ".intel_syntax noprefix\n.text\n"
    ".globl fake_ping_render\nfake_ping_render:\n"
    "  push rbx\n  push rsi\n  push rdi\n  push rbp\n  push r12\n  push r13\n  push r14\n  push r15\n  sub rsp, 0x58\n"
    "  movaps [rsp+0x00], xmm6\n  movaps [rsp+0x10], xmm7\n  movaps [rsp+0x20], xmm8\n  movaps [rsp+0x30], xmm11\n  movaps [rsp+0x40], xmm12\n"
    "  lea r15, [rip + G + " GAS(GA_G_PING_LIST) " + 0xC]\n  xor r12d, r12d\n  lea rdi, [rip + G + " GAS(GA_G_CUR_COLORS) " + 0x8]\n  lea r13, [rip + G + " GAS(GA_G_CUR_COLORS) " + 0xC]\n  lea rbp, [rip + G + " GAS(GA_G_CUR_COLORS) " + 0x1C]\n"
    "  cmp qword ptr [rip + G + " GAS(GA_G_PING_COUNT) "], 0\n  jle 2f\n"
    "1:\n"
    "  movq xmm8, qword ptr [r15 - 0xc]\n  movss xmm7, dword ptr [r15 - 4]\n  xor eax, eax\n  cmp byte ptr [r15], 0\n  sete al\n"
    "  movsd xmm12, qword ptr [rip + G + " GAS(GA_G_CUR_COLORS) "]\n  movsd xmm1, qword ptr [rip + G + " GAS(GA_G_CUR_COLORS) " + 0x10]\n"
    "  movd xmm0, eax\n  pshufd xmm0, xmm0, 0x50\n  pslld xmm0, 0x1f\n  blendvps xmm12, xmm1, xmm0\n"
    "  mov rax, rdi\n  lea rcx, [rip + G + " GAS(GA_G_CUR_COLORS) " + 0x18]\n  cmove rax, rcx\n  movss xmm6, dword ptr [rax]\n"
    "  mov rax, r13\n  cmove rax, rbp\n  movss xmm11, dword ptr [rax]\n"
    "  movd ecx, xmm8\n  pextrd eax, xmm8, 1\n"
    ".globl fake_ping_site\nfake_ping_site:\n"
    "  shl rax, 0x20\n  or rcx, rax\n"
    "  lea rax, [r12 + r12*2]\n  shl rax, 3\n  lea rdx, [rip + ring_log]\n  add rdx, rax\n"
    "  movlps qword ptr [rdx], xmm12\n  movss dword ptr [rdx+8], xmm6\n  movss dword ptr [rdx+12], xmm11\n  mov qword ptr [rdx+16], rcx\n"
    "  inc r12\n  add r15, 0x10\n  cmp r12, qword ptr [rip + G + " GAS(GA_G_PING_COUNT) "]\n  jl 1b\n"
    "2:\n"
    "  movaps xmm6, [rsp+0x00]\n  movaps xmm7, [rsp+0x10]\n  movaps xmm8, [rsp+0x20]\n  movaps xmm11, [rsp+0x30]\n  movaps xmm12, [rsp+0x40]\n"
    "  add rsp, 0x58\n  pop r15\n  pop r14\n  pop r13\n  pop r12\n  pop rbp\n  pop rdi\n  pop rsi\n  pop rbx\n  ret\n"
    ".att_syntax\n"
);
typedef struct { float x, y, age; uint8_t flag, pad[3]; } PE;
#define PL ((PE *)(G + CUR_RVA_PINGS))
#define PCNT (*(int64_t *)(G + CUR_RVA_PINGN))
static float cellf(int i) { float f; memcpy(&f, G + CUR_RVA_COL + 4 * i, 4); return f; }
static void ring(void) { memset(ring_log, 0xEE, sizeof ring_log); fake_ping_render(); }
// the game's own ping code, transcribed from the disassembly: native insert (Mark handler / local ping: flag byte, 3 pad bytes ZEROED, evicts the oldest when full by copying the last entry over it)
static void game_insert(float x, float y, int flag) {
    if (PCNT == 8) { int idx = 0; float best = PL[0].age; for (int i = 1; i < 8; i++) if (PL[i].age > best) { best = PL[i].age; idx = i; } PL[idx] = PL[7]; PCNT = 7; }
    PE *e = &PL[PCNT]; e->x = x; e->y = y; e->age = 0; e->flag = (uint8_t)(flag != 0); e->pad[0] = e->pad[1] = e->pad[2] = 0; PCNT++;
}
// the per-frame ageing (0x3A36F2..0x3A378A): add dt, expire at >= max, the expired entry is replaced by the last one (whole 16 bytes) and that one is aged again
static void game_age(float dt, float mx) {
    for (int64_t i = 0; i < PCNT; ) { float a = PL[i].age + dt; PL[i].age = a; if (a < mx) { i++; continue; } PCNT--; if (i < PCNT) memcpy(&PL[i], &PL[PCNT], 16); }
}
static void expect_col(int who, float out[4]) { cur_palette(who, (float *)(G + CUR_RVA_COL), (float *)(G + CUR_RVA_COL) + 4, out); }
static int col_eq(const float *a, const float *b) { return !memcmp(a, b, 16); }
static uint32_t rng_s = 12345; static uint32_t rnd(void) { rng_s = rng_s * 1664525u + 1013904223u; return rng_s >> 8; }
typedef struct { uint64_t rbx, r12, rsi; float x10; uint64_t rbp; uint32_t stk; } Out;
static Out snap(void) { Out o = { out_rbx, out_r12, out_rsi, out_x10, out_rdi_seen, out_stack }; return o; }
static int same_l(const Out *a, const Out *b, uint64_t list) { Out c = *b; c.rsi = list; return a->rbx == c.rbx && a->r12 == c.r12 && a->rsi == c.rsi && a->x10 == c.x10 && a->rbp == c.rbp && a->stk == c.stk; }
static int same(const Out *a, const Out *b) { return a->rbx == b->rbx && a->r12 == b->r12 && a->rsi == b->rsi && a->x10 == b->x10 && a->rbp == b->rbp && a->stk == b->stk; }
static uint8_t g_gsnap[G_SZ];
static void set_vis(int v, float x, float y, const char *nm) { G[GA_G_CUR_VIS] = (uint8_t)v; memcpy(G + GA_G_CUR_X, &x, 4); memcpy(G + GA_G_CUR_Y, &y, 4); static char nat[40]; strcpy(nat, nm); *(uint64_t *)(G + GA_G_PARTNER_NAME_PTR) = (uint64_t)(uintptr_t)nat; *(int64_t *)(G + GA_G_PARTNER_NAME_LEN) = (int64_t)strlen(nm); }
static void set_state_ok(int ok) { G[GA_G_COOP_PHASE] = 2; G[GA_G_CUR_GATE_A] = 1; *(int64_t *)(G + GA_G_SCREEN_MODE) = ok ? 2 : 1; *(int64_t *)(G + GA_G_CUR_GATE_B) = 0; G[GA_G_CUR_GATE_C] = 0; }
static void set_cols(void) { float c[8] = { .27f, .67f, 1.f, 1.f, 1.f, .55f, .16f, 1.f }; memcpy(G + GA_G_CUR_COLORS, c, 32); }
static void add_extra(int o, float x, float y, const char *nm) { disp_cursor(&g_disp, o, 1, x, y); strncpy(g_disp.name[o], nm, CUR_NAME - 1); }
static void reset_disp(int me, int np, unsigned pm) { disp_init(&g_disp, CUR_LIM_DEFAULT); disp_set_ids(&g_disp, me, np); g_disp.pmask = pm; }
static void render(int site, uint64_t list) { nd = 0; if (site == 0) fake_render_a(list); else fake_render_b(list); }
static uint32_t pack(const float c[4]) { uint32_t r = (uint32_t)(c[0] * 255.f); return r; }

static DWORD WINAPI ring_thread(LPVOID p) { (void)p; ring(); return 0; }
static void check_ring(const char *what, int n, const int *want_who, const float *ids) {      // entry i must be drawn in player want_who[i]'s colour (-1: natural colour of its flag) with its own packed position
    for (int i = 0; i < n; i++) {
        float exp[4]; if (want_who[i] >= 0) expect_col(want_who[i], exp); else { const float *c = (float *)(G + CUR_RVA_COL); memcpy(exp, PL[i].flag ? c : c + 4, 16); }
        uint32_t xb, yb; memcpy(&xb, &PL[i].x, 4); memcpy(&yb, &PL[i].y, 4);
        CHECK(col_eq(ring_log[i].c, exp) && ring_log[i].pos == ((uint64_t)yb << 32 | xb), "%s: entry %d (id %g) colour %.2f %.2f %.2f %.2f want %.2f %.2f %.2f %.2f (player %d) pos %llx", what, i, (double)ids[i],
              (double)ring_log[i].c[0], (double)ring_log[i].c[1], (double)ring_log[i].c[2], (double)ring_log[i].c[3], (double)exp[0], (double)exp[1], (double)exp[2], (double)exp[3], want_who[i], (unsigned long long)ring_log[i].pos);
    }
}
static void ping_tests(void) {
    printf("-- ping ring colours (stage 11)\n");
    set_cols(); set_state_ok(1); InterlockedExchange(&g_cur_state, 1); CHECK(g_cur_tid == GetCurrentThreadId(), "the render thread is known");
    // 1) every machine of every session size: each player's ping (own, native partner, relayed) is drawn in that player's cursor colour
    for (int N = 1; N <= 7; N++) for (int me = 0; me <= N; me++) {
        g_role = me == 0 ? ROLE_HOST : ROLE_GUEST; g_idxv = me; PCNT = 0; int who[8]; float ids[8];
        for (int o = 0; o <= N; o++) {
            float id = 100.f + o; int k = (int)PCNT;
            if (o == me) game_insert(id, 0.5f, me == 0);                          // my own ping: the game's own insert (host flag when I am the host)
            else if (me == 0 && o == 1) game_insert(id, 0.5f, 0);                 // the host's one native partner: the game's Mark handler writes the guest flag
            else if (me != 0 && o == 0) game_insert(id, 0.5f, 1);                 // a guest's native partner is the host: host flag
            else cur_ping_add(id, 0.5f, o);                                        // everybody else: relayed, inserted by this mod with the origin tag
            who[k] = o; ids[k] = id;
        }
        memcpy(g_gsnap, G, sizeof G); ring(); char w[64]; snprintf(w, sizeof w, "N=%d machine %d", N, me);
        check_ring(w, (int)PCNT, who, ids);
        CHECK(!memcmp(G, g_gsnap, sizeof G), "%s: the ring hook wrote no memory", w);
        if (N == 7) { float a[4], b[4]; for (int i = 0; i < 8; i++) for (int j = i + 1; j < 8; j++) { expect_col(i, a); expect_col(j, b); float d = fabsf(a[0] - b[0]) + fabsf(a[1] - b[1]) + fabsf(a[2] - b[2]); CHECK(d > 0.3f, "players %d and %d have distinct ring colours (%g)", i, j, (double)d); } }
    }
    // 2) host and guest 1 keep the CONFIGURED colours
    { g_role = ROLE_HOST; g_idxv = 0; float c[8] = { .9f, .1f, .2f, .8f, .3f, .4f, .5f, .6f }; memcpy(G + CUR_RVA_COL, c, 32); PCNT = 0; game_insert(1, 1, 1); game_insert(2, 2, 0); cur_ping_add(3, 3, 1); cur_ping_add(4, 4, 0); ring();
      CHECK(!memcmp(ring_log[0].c, c, 16) && !memcmp(ring_log[1].c, c + 4, 16) && !memcmp(ring_log[2].c, c + 4, 16) && !memcmp(ring_log[3].c, c, 16), "configured host / guest colours are used for players 0 and 1"); set_cols(); }
    // 3) ageing and eviction move whole 16-byte entries: tags travel with them (oracle = id -> origin)
    for (int me = 0; me <= 3; me++) {
        g_role = me == 0 ? ROLE_HOST : ROLE_GUEST; g_idxv = me; PCNT = 0; int org[200]; memset(org, -1, sizeof org); int bad = 0;
        for (int step = 0; step < 400; step++) {
            if (rnd() % 3 == 0) { int id = (int)(rnd() % 190) + 1; int o = (int)(rnd() % 8); int kind = (int)(rnd() % 3);       // kind 0: my own native ping, 1: native partner, 2: tagged relayed
                if (kind == 0 && me != 0) { game_insert((float)id, 1.f, 0); o = me; } else if (kind == 0) { game_insert((float)id, 1.f, 1); o = 0; }
                else if (kind == 1 && me == 0) { game_insert((float)id, 1.f, 0); o = 1; } else if (kind == 1) { game_insert((float)id, 1.f, 1); o = 0; }
                else { if (o == me) o = (o + 1) & 7; cur_ping_add((float)id, 1.f, o); }
                org[id] = o; }
            game_age(0.25f, 1.7f);
            // duplicate ids are possible: check against the LAST origin recorded for that id only when unique in the list
            ring(); int n = (int)PCNT; int who[8]; float ids[8]; int uniq = 1;
            for (int i = 0; i < n; i++) { ids[i] = PL[i].x; for (int j = 0; j < i; j++) if (PL[j].x == PL[i].x) uniq = 0; }
            if (uniq) { for (int i = 0; i < n; i++) who[i] = org[(int)PL[i].x]; int before = fails; check_ring("ageing/eviction", n, who, ids); if (fails != before) { bad++; if (bad > 3) break; } }
        }
    }
    // 4) fuzz against an independent oracle (random roles, cells, flags, pad bytes incl. near-miss tags)
    for (int it = 0; it < 30000; it++) {
        if (it % 500 == 0) { float c[8]; for (int i = 0; i < 8; i++) c[i] = (rnd() % 1001) / 1000.f; memcpy(G + CUR_RVA_COL, c, 32); }
        int me = (int)(rnd() % 8); int isg = rnd() & 1; if (!isg) me = 0; g_role = isg ? ROLE_GUEST : ROLE_HOST; g_idxv = me; if (isg && me == 0) { g_idxv = 1; me = 1; }
        int n = (int)(rnd() % 9); PCNT = n; int who[8]; float ids[8];
        for (int i = 0; i < n; i++) {
            PE *e = &PL[i]; e->x = (float)(i + 1); e->y = (float)(rnd() % 100); e->age = 0; uint32_t r = rnd() % 5; e->flag = (r & 1) ? (uint8_t)(rnd() % 256) : (uint8_t)(rnd() & 1);
            uint32_t pk = rnd() % 10; uint8_t o = (uint8_t)(rnd() % 8);
            if (pk < 4) { e->pad[0] = (uint8_t)(0xC0 | o); e->pad[1] = 0x7A; e->pad[2] = 0x5C; } else if (pk < 6) { e->pad[0] = (uint8_t)(0xC0 | o); e->pad[1] = 0x7A; e->pad[2] = 0x5C; e->pad[rnd() % 3] ^= (uint8_t)(1u << (rnd() % 8)); }
            else if (pk < 8) e->pad[0] = e->pad[1] = e->pad[2] = 0; else { e->pad[0] = (uint8_t)rnd(); e->pad[1] = (uint8_t)rnd(); e->pad[2] = (uint8_t)rnd(); }
            int tag = (e->pad[0] & 0xF8) == 0xC0 && e->pad[1] == 0x7A && e->pad[2] == 0x5C; int fl = e->flag != 0;
            who[i] = tag ? (e->pad[0] & 7) : (!fl && isg && me >= 2) ? me : -1; ids[i] = e->x;
        }
        memcpy(g_gsnap, G, sizeof G); ring();
        int before = fails; char w[48]; snprintf(w, sizeof w, "fuzz %d", it); check_ring(w, n, who, ids); if (memcmp(G, g_gsnap, sizeof G)) CHECK(0, "fuzz %d wrote memory", it);
        if (fails != before && fails > 20) break;
    }
    set_cols(); PCNT = 0;
    // 5) failure injection: direct calls of the hook with a crafted context
    { g_role = ROLE_GUEST; g_idxv = 3; PCNT = 2; game_insert(0, 0, 0); PCNT = 1; unsigned char *cx = g_cur_ctx[4]; memset(cx, 0, 384); uint64_t b0 = (uint64_t)(uintptr_t)(G + CUR_RVA_PINGS) + 12;
      float *x11 = (float *)(cx + 128 + 16 * 12), *x7 = (float *)(cx + 128 + 16 * 6), *x10 = (float *)(cx + 128 + 16 * 11);
      // a) registers do not hold the configured colour -> nothing changed, feature off
      memcpy(x11, (float *)(G + CUR_RVA_COL) + 4, 8); x11[0] += 0.01f; x7[0] = cellf(6); x10[0] = cellf(7); *(uint64_t *)(cx + 120) = b0; float keep[4] = { x11[0], x11[1], x7[0], x10[0] };
      InterlockedExchange(&g_cur_state, 1); cur_c_ping(cx); CHECK(g_cur_state == 2 && x11[0] == keep[0] && x11[1] == keep[1] && x7[0] == keep[2] && x10[0] == keep[3], "register mismatch: feature off, registers untouched");
      // b) entry pointer outside the live entries / misaligned / count out of range
      uint64_t bad[4] = { b0 + 16, b0 + 5, b0 - 16, b0 + 16 * 9 };
      for (int i = 0; i < 4; i++) { InterlockedExchange(&g_cur_state, 1); *(uint64_t *)(cx + 120) = bad[i]; cur_c_ping(cx); CHECK(g_cur_state == 2, "bad entry pointer %d switches the feature off", i); }
      InterlockedExchange(&g_cur_state, 1); *(uint64_t *)(cx + 120) = b0; PCNT = 9; cur_c_ping(cx); CHECK(g_cur_state == 2, "count 9 switches the feature off"); PCNT = -1; InterlockedExchange(&g_cur_state, 1); cur_c_ping(cx); CHECK(g_cur_state == 2, "count -1 switches the feature off");
      // c) switched off: tagged entries are drawn natively
      PCNT = 0; InterlockedExchange(&g_cur_state, 1); cur_ping_add(7, 7, 4); InterlockedExchange(&g_cur_state, 2); ring(); CHECK(col_eq(ring_log[0].c, (float *)(G + CUR_RVA_COL) + 4), "feature off: the game's own (guest) colour"); }
    // f) stage 14 (SEH): the guards of the hooks must catch a faulting access in the hook's OWN code. With this toolchain (llvm-mingw clang) a __try only catches faults raised inside CALLED functions, so
    //    the hook bodies are NOINLINE functions called from inside the __try. Here the "game memory" is a PAGE_NOACCESS block: the very first read of the body faults. Expected: no crash, feature off.
    { unsigned char *noacc = (unsigned char *)VirtualAlloc(NULL, G_SZ, MEM_RESERVE | MEM_COMMIT, PAGE_NOACCESS); CHECK(noacc != NULL, "VirtualAlloc(PAGE_NOACCESS)");
      if (noacc) {
        unsigned char *keepb = g_base; DWORD keept = g_cur_tid; unsigned char *cx = g_cur_ctx[4]; g_cur_tid = GetCurrentThreadId(); g_base = noacc; g_nlog = 0;
        InterlockedExchange(&g_cur_state, 1); cur_c_ping(cx); CHECK(g_cur_state == 2 && g_nlog >= 1, "SEH: a faulting read in the ping hook body is caught (state %ld)", (long)g_cur_state);
        InterlockedExchange(&g_cur_state, 1); cur_c_entry(0); CHECK(g_cur_state == 2, "SEH: a faulting read in the draw-entry hook body (site A) is caught (state %ld)", (long)g_cur_state);
        InterlockedExchange(&g_cur_state, 1); cur_c_entry(1); CHECK(g_cur_state == 2, "SEH: a faulting read in the draw-entry hook body (site B) is caught (state %ld)", (long)g_cur_state);
        g_base = keepb; g_cur_tid = keept; VirtualFree(noacc, 0, MEM_RELEASE); set_cols(); PCNT = 0; InterlockedExchange(&g_cur_state, 1);
      } }
    // d) another thread passes straight through
    { InterlockedExchange(&g_cur_state, 1); PCNT = 0; cur_ping_add(8, 8, 4); HANDLE th = CreateThread(NULL, 0, ring_thread, NULL, 0, NULL); WaitForSingleObject(th, 5000); CloseHandle(th);
      CHECK(col_eq(ring_log[0].c, (float *)(G + CUR_RVA_COL) + 4), "other thread: natural colour"); ring(); float e4[4]; expect_col(4, e4); CHECK(col_eq(ring_log[0].c, e4), "render thread: player 4's colour"); }
    // e) the unhooked baseline (state on, no tagged / own entries) is bit-identical to the natural colours, and the count 0 list draws nothing
    { g_role = ROLE_HOST; g_idxv = 0; PCNT = 0; memset(ring_log, 0xEE, sizeof ring_log); fake_ping_render(); CHECK(ring_log[0].pos == 0xEEEEEEEEEEEEEEEEull, "empty list: loop not entered"); }
    g_role = ROLE_HOST; g_idxv = 0; PCNT = 0; set_cols(); InterlockedExchange(&g_cur_state, 1);
}
static DWORD WINAPI other_thread(LPVOID p) { render(0, 0x4242); return 0; }

#include "harness_msg.inc"
int main(void) {
    printf("stub-harness: real loop-back stubs + loop engine against synthetic game code, MinHook mid-function patches\n");
    InitializeCriticalSection(&g_cur_cs); set_state_ok(1); set_cols(); G[GA_G_COOP_SIDE] = 0;
    // 1) baseline without hooks
    set_vis(1, 100.f, 200.f, "Natural"); render(0, 0x1111); Out base_a = snap(); int base_nd = nd; Draw base_d = dlog[0];
    CHECK(base_nd == 1 && !strcmp(base_d.name, "Natural") && base_a.rbx == 1005 && base_a.r12 == 10 && base_a.x10 == 2.0f && base_a.rbp == 0xBEEF && base_a.stk == 0x9999, "baseline sanity (nd=%d rbx=%llu)", nd, (unsigned long long)base_a.rbx);
    set_vis(0, 0, 0, "Natural"); render(0, 0x1111); Out base_hidden = snap(); CHECK(nd == 0 && base_hidden.rbx == 1000 && base_hidden.rbp == 0x5151, "baseline hidden sanity");
    G[GA_G_PING_COUNT] = 2; set_vis(1, 100.f, 200.f, "Natural"); render(0, 0x1111); Out base_ping = snap(); CHECK(base_ping.rbx == 1005 + 1000000, "baseline with pings"); G[GA_G_PING_COUNT] = 0;
    // 2) hooks, exactly as cursors_install does (stubs of site a on fake_render_a, of site b on fake_render_b)
    MH_STATUS st = MH_Initialize(); CHECK(st == MH_OK, "MH_Initialize %s", MH_StatusToString(st));
    void *tg[4] = { fake_a_entry, fake_a_exit, fake_b_entry, fake_b_exit }; void *stub[4] = { (void *)cur_stub_a_entry, (void *)cur_stub_a_exit, (void *)cur_stub_b_entry, (void *)cur_stub_b_exit };
    for (int i = 0; i < 4; i++) { st = MH_CreateHook(tg[i], stub[i], &g_cur_tramp[i]); CHECK(st == MH_OK, "MH_CreateHook(%d) = %s", i, MH_StatusToString(st)); }
    st = MH_CreateHook((void *)fake_ping_site, (void *)cur_stub_p, &g_cur_tramp[4]); CHECK(st == MH_OK, "MH_CreateHook(ping colour) = %s", MH_StatusToString(st));
    st = MH_EnableHook(MH_ALL_HOOKS); CHECK(st == MH_OK, "MH_EnableHook %s", MH_StatusToString(st));
    InterlockedExchange(&g_cur_state, 1);

    for (int site = 0; site < 2; site++) {
        printf("-- site %c\n", site ? 'B' : 'A');
        // 3) extras g2, g3, g5 (me = host 0, native partner 1)
        reset_disp(0, 1, 0xFF); add_extra(2, 10.f, 20.f, "Bob"); add_extra(3, 30.f, 40.f, "Cy"); add_extra(5, 50.f, 60.f, "Eve"); G[GA_G_PING_COUNT] = 0;
        set_vis(1, 100.f, 200.f, "Natural"); memcpy(g_gsnap, G, sizeof G); render(site, 0x1111); Out o = snap();
        CHECK(nd == 4, "3 extras + the game's own = 4 draws (%d)", nd);
        const int want_o[3] = { 2, 3, 5 }; const float wx[3] = { 10, 30, 50 }, wy[3] = { 20, 40, 60 }; const char *wn[3] = { "Bob", "Cy", "Eve" };
        for (int i = 0; i < 3 && i < nd; i++) {
            float x, y; memcpy(&x, (uint8_t *)&dlog[i].xy, 4); memcpy(&y, (uint8_t *)&dlog[i].xy + 4, 4); float col[4]; cur_palette(want_o[i], (float *)(G + GA_G_CUR_COLORS), (float *)(G + GA_G_CUR_COLORS) + 4, col);
            CHECK(x == wx[i] && y == wy[i] && !strcmp(dlog[i].name, wn[i]) && dlog[i].nlen == strlen(wn[i]) && dlog[i].col == pack(col) && dlog[i].list == 0x1111, "extra %d drawn with its own position / name / colour (x=%g name=%s col=%u want %u)", want_o[i], (double)x, dlog[i].name, dlog[i].col, pack(col));
        }
        float nx, ny; memcpy(&nx, (uint8_t *)&dlog[3].xy, 4); memcpy(&ny, (uint8_t *)&dlog[3].xy + 4, 4);
        CHECK(nd == 4 && nx == 100.f && ny == 200.f && !strcmp(dlog[3].name, "Natural") && dlog[3].col == pack((float *)(G + GA_G_CUR_COLORS)) && dlog[3].list == 0x1111, "the game's own state is drawn LAST with its own colour (host cell %u) (name %s)", dlog[3].col, dlog[3].name);
        CHECK(same(&o, &base_a), "registers after the block equal the unmodified game's (rbx %llu/%llu r12 %llu/%llu x10 %g/%g rbp %llx/%llx stack %x/%x)", (unsigned long long)o.rbx, (unsigned long long)base_a.rbx, (unsigned long long)o.r12, (unsigned long long)base_a.r12, (double)o.x10, (double)base_a.x10, (unsigned long long)o.rbp, (unsigned long long)base_a.rbp, o.stk, base_a.stk);
        CHECK(!memcmp(G, g_gsnap, sizeof G), "every byte of the fake game memory is back to what it was (cursor state, name, colours)");
        CHECK(!g_site[site].active, "pass closed");
        // 4) natural hidden: the block's own early exit; extras still drawn; registers equal the hidden baseline
        set_vis(0, 0, 0, "Natural"); memcpy(g_gsnap, G, sizeof G); render(site, 0x1111); o = snap();
        CHECK(nd == 3 && same(&o, &base_hidden), "game's own cursor hidden: 3 extras drawn, registers equal the unmodified game's with a hidden cursor (nd=%d)", nd); CHECK(!memcmp(G, g_gsnap, sizeof G), "memory restored");
        // 5) no extras: untouched
        reset_disp(0, 1, 0xFF); set_vis(1, 100.f, 200.f, "Natural"); render(site, 0x1111); o = snap(); CHECK(nd == 1 && same(&o, &base_a), "no extras: exactly the unmodified behaviour");
        // 6) pings pending (the exit-site compare reads the count; the block after it runs once, natural)
        reset_disp(0, 1, 0xFF); add_extra(4, 1.f, 2.f, "Dee"); G[GA_G_PING_COUNT] = 2; set_vis(1, 100.f, 200.f, "Natural"); render(site, 0x1111); o = snap(); CHECK(nd == 2 && same(&o, &base_ping), "with a ping list the post-block code runs once with the game's own registers (rbx %llu)", (unsigned long long)o.rbx); G[GA_G_PING_COUNT] = 0;
        // 7) game state not ok: no extras drawn
        set_state_ok(0); reset_disp(0, 1, 0xFF); add_extra(2, 10.f, 20.f, "Bob"); render(site, 0x1111); CHECK(nd == 1, "game state not 'in the map': no extras (%d)", nd); set_state_ok(1);
        // 8) all 6 possible extras (host machine: guests 2..7), then a guest machine (me 3, native partner 0: extras 1,2,4..7)
        reset_disp(0, 1, 0xFF); for (int g = 2; g <= 7; g++) { char nm[16]; snprintf(nm, sizeof nm, "G%d", g); add_extra(g, (float)g, (float)-g, nm); }
        memcpy(g_gsnap, G, sizeof G); set_vis(1, 100.f, 200.f, "Natural"); memcpy(g_gsnap, G, sizeof G); render(site, 7); o = snap(); CHECK(nd == 7 && same_l(&o, &base_a, 7), "6 extras + own = 7 draws, registers natural (%d)", nd); CHECK(!memcmp(G, g_gsnap, sizeof G), "memory restored");
        for (int i = 0; i < 6; i++) CHECK(!strcmp(dlog[i].name + 0, (char[]){ 'G', (char)('2' + i), 0 }), "order %d: %s", i, dlog[i].name);
        reset_disp(3, 0, 0xFF); for (int g = 0; g <= 7; g++) { char nm[16]; snprintf(nm, sizeof nm, "P%d", g); add_extra(g, (float)g, 0, nm); }
        render(site, 7); int exp = 1 + 6; CHECK(nd == exp, "guest 3 draws guests 1,2,4,5,6,7 + the host (the game's own) = %d (%d)", exp, nd);
        // 9) many frames in a row: no drift, no leak
        reset_disp(0, 1, 0xFF); add_extra(2, 5.f, 5.f, "Bob"); set_vis(1, 100.f, 200.f, "Natural"); memcpy(g_gsnap, G, sizeof G);
        for (int f = 0; f < 10000; f++) { render(site, 3); if (f % 997 == 0) { o = snap(); CHECK(same_l(&o, &base_a, 3) && nd == 2, "frame %d", f); } }
        CHECK(!memcmp(G, g_gsnap, sizeof G), "memory identical after 10000 frames"); CHECK(g_cst[site].passes >= 10000, "passes counted");
    }
    ping_tests();
    // 10) another thread calling the same code passes straight through (no extras)
    reset_disp(0, 1, 0xFF); add_extra(2, 5.f, 5.f, "Bob"); set_vis(1, 100.f, 200.f, "Natural"); uint64_t ot = g_cur_other_thread;
    HANDLE th = CreateThread(NULL, 0, other_thread, NULL, 0, NULL); WaitForSingleObject(th, 5000); CloseHandle(th); CHECK(nd == 1 && g_cur_other_thread == ot + 1, "other thread: natural only (%d)", nd);
    // 11) failure injection: the feature is switched off in the middle of a pass -> the game's state is restored and the game's own iteration still runs; later frames draw only the game's own cursor
    {   reset_disp(0, 1, 0xFF); add_extra(2, 5.f, 5.f, "Bob"); add_extra(3, 6.f, 6.f, "Cy"); set_vis(1, 100.f, 200.f, "Natural"); memcpy(g_gsnap, G, sizeof G);
        // switch off from the draw function of the first extra: emulate by a state flip before the first exit; use the engine directly through a render with a hook that flips state
        InterlockedExchange(&g_cur_state, 1);
        g_site[0].active = 0;
        // call entry through the real path but flip the state right after the first draw: done by a thread-free trick - the fake draw sets a flag
        g_flip = 1; render(0, 0x1111); Out o = snap();
        CHECK(g_cur_state == 2, "feature switched itself off (state %ld)", (long)g_cur_state); CHECK(!memcmp(G, g_gsnap, sizeof G), "game memory restored after the failure");
        CHECK(nd >= 2 && !strcmp(dlog[nd - 1].name, "Natural"), "after the failure the game's own cursor is still drawn last (draws %d)", nd); CHECK(same(&o, &base_a), "registers still natural after a mid-pass switch-off");
        g_flip = 0; render(0, 1); CHECK(nd == 1, "after the failure only the game's own cursor is drawn (%d)", nd); CHECK(!g_site[0].active && !g_site[1].active, "no open pass");
    }
    msg_tests();
    printf("stub-harness: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}