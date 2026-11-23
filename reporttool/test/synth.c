// synth.c - a tiny freestanding "game" used ONLY to build synthetic PE files for the reportool engine tests (never executed). Layout variants (-D):
//   (none)      layout A = the reference
//   LAYOUT_B    functions reordered, padding inserted, a global moved, an import added
//   DUP_BETA    a byte-identical copy of fn_beta (same location-struct reference)  -> AMBIGUOUS
//   NO_GAMMA    fn_gamma removed                                                      -> NOT-FOUND
//   GAMMA_ALT   one early instruction of fn_gamma differs                              -> only the byte-pattern recipe fails
//   CONST_ALT   an immediate constant differs                                          -> CHANGED
#include <windows.h>
struct Loc { const char *path; long long plen; int line, col; const char *proc; long long qlen; };
#define PATH "C:/synth/src/synth_game.odin"
#define LOC(n, ln) const struct Loc LOC_##n = { PATH, sizeof(PATH) - 1, ln, 3, #n, sizeof(#n) - 1 };
LOC(alpha, 10) LOC(beta, 20) LOC(gamma, 30) LOC(delta, 40)
volatile const void *g_sinkp;
#ifdef LAYOUT_B
int g_pad1[37] = { 1 };
#endif
int g_counter = 5; int g_flag = 7;
#ifdef LAYOUT_B
int g_pad2[11] = { 2 };
#endif
#define NI __attribute__((noinline))
#ifdef LAYOUT_B
#define PAD() __asm__(".text\n.p2align 4\n.skip 203, 0xCC\n");
#else
#define PAD()
#endif
#define FN_ALPHA NI int fn_alpha(int x) { g_sinkp = &LOC_alpha; x = x * 1103 + 17; x ^= 0x5bd1e995; g_counter += x; \
    __asm__ volatile(".globl k_alpha\nk_alpha: movl $" "0x00C0FFEE" ", %%eax\n" ::: "eax"); \
    return g_counter ^ 0x1234567; }
#define FN_BETA(nm) NI int nm(int x) { g_sinkp = &LOC_beta; x = x * 7919 + g_counter; x ^= 0x2f0b4a71; g_flag -= x; return g_counter * 31 + 0x7a7a7a; }
#ifdef GAMMA_ALT
#define GK 0x3d4c5b6b
#else
#define GK 0x3d4c5b6a
#endif
#define FN_GAMMA NI int fn_gamma(int x) { x = x * GK; g_sinkp = &LOC_gamma; DWORD t = GetTickCount(); g_flag += (int)t; g_flag ^= x; return g_flag + 0x3c3c3c3; }
#define FN_DELTA NI int fn_delta(int x) { g_sinkp = &LOC_delta; x += g_flag * 13; \
    __asm__ volatile(".globl hook_delta\nhook_delta:\n" ::: "memory"); \
    x ^= 0x6e6e6e6e; g_counter = g_counter * 3 + x; return x - 0x4d4d4d; }
#ifdef LAYOUT_B
  PAD() FN_DELTA PAD()
#ifndef NO_GAMMA
  FN_GAMMA PAD()
#endif
  FN_BETA(fn_beta) PAD()
#ifdef DUP_BETA
  FN_BETA(fn_beta_clone)
#endif
  FN_ALPHA
#else
  FN_ALPHA
  FN_BETA(fn_beta)
#ifdef DUP_BETA
  FN_BETA(fn_beta_clone)
#endif
#ifndef NO_GAMMA
  FN_GAMMA
#endif
  FN_DELTA
#endif
void start(void) {
    int r = fn_alpha(1) + fn_beta(2) + fn_delta(4);
#ifndef NO_GAMMA
    r += fn_gamma(3);
#endif
#ifdef DUP_BETA
    r += fn_beta_clone(5);
#endif
#ifdef LAYOUT_B
    r += (int)GetCurrentProcessId();
#endif
    ExitProcess((UINT)r);
}

