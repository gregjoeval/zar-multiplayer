// curhook.h (stage 10, stage 11 adds the ping-colour hook) - the game-side machinery of the cursor feature: loop-back detours around the game's two inlined cursor draw blocks, the substitution of the game's single
// remote-cursor state, the ping insertion. Included by zarhook.c (in the game) and by test\stub-harness.c (a stand-alone test that runs the SAME stubs and the SAME loop engine on
// synthetic code with the same hazards: callee-saved registers clobbered inside the block, RIP-relative compares at the hook sites). Needs from the includer: g_base, g_role, g_idx(),
// logf_(), the Win32 API, MinHook types, modcore.h (ROLE_*), cursors.h.
#ifndef CURHOOK_H
#define CURHOOK_H
#include "gameaddr.h"
#define CUR_RVA_VIS GA_G_CUR_VIS       // u8 visible (the handler writes 8 bytes, only the low byte is read)
#define CUR_RVA_X   GA_G_CUR_X       // f32 world x
#define CUR_RVA_Y   GA_G_CUR_Y       // f32 world y
#define CUR_RVA_NPTR GA_G_PARTNER_NAME_PTR      // partner name: Odin string {u8 *ptr, i64 len}
#define CUR_RVA_NLEN GA_G_PARTNER_NAME_LEN
#define CUR_RVA_COL GA_G_CUR_COLORS       // host colour RGBA f32 x4, guest colour RGBA f32 x4 (config [coop] host_color / guest_color, 0..1)
#define CUR_RVA_PINGS GA_G_PING_LIST     // ping list: 8 entries of 16 bytes {f32 x, f32 y, f32 age, u8 host_flag + 3 pad}
#define CUR_RVA_PINGN GA_G_PING_COUNT     // i64 ping count
#define CUR_RVA_LIM GA_D_CUR_LIMIT       // f32 1e7: the game's own range limit of cursor / ping coordinates
#define CUR_SITE_N 4
#define CUR_PING_RVA GA_HK_CUR_PING      // stage 11: inside the game's ping ring loop (FUN_140362cd0), after the entry's colour has been loaded (and after movd ecx,xmm6 / pextrd eax,xmm6,1, which MinHook's length decoder cannot copy): shl rax,32 / or rcx,rax (4 + 3 bytes, no branch target inside)
static const uint32_t g_cur_hook_rva[CUR_SITE_N] = { GA_HK_CUR_A_ENTRY, GA_HK_CUR_A_EXIT, GA_HK_CUR_B_ENTRY, GA_HK_CUR_B_EXIT };      // A entry, A exit, B entry, B exit
extern void cur_stub_a_entry(void), cur_stub_a_exit(void), cur_stub_b_entry(void), cur_stub_b_exit(void), cur_stub_p(void);
unsigned char g_cur_ctx[5][384] __attribute__((aligned(16)));      // saved registers: [0] A entry, [1] A exit, [2] B entry, [3] B exit, [4] ping colour (16 GPR x 8, then 16 XMM x 16; slot 4 = RSP)
void *g_cur_tramp[5];                                              // MinHook trampolines (the original instructions + jump back), same order, [4] = ping colour hook
__asm__(
    ".intel_syntax noprefix\n"
    ".text\n"
    ".macro CUR_SAVE ix\n"
    "  mov [rip + g_cur_ctx + 384*\\ix + 0], rax\n  mov [rip + g_cur_ctx + 384*\\ix + 8], rcx\n  mov [rip + g_cur_ctx + 384*\\ix + 16], rdx\n  mov [rip + g_cur_ctx + 384*\\ix + 24], rbx\n"
    "  mov [rip + g_cur_ctx + 384*\\ix + 32], rsp\n  mov [rip + g_cur_ctx + 384*\\ix + 40], rbp\n  mov [rip + g_cur_ctx + 384*\\ix + 48], rsi\n  mov [rip + g_cur_ctx + 384*\\ix + 56], rdi\n"
    "  mov [rip + g_cur_ctx + 384*\\ix + 64], r8\n  mov [rip + g_cur_ctx + 384*\\ix + 72], r9\n  mov [rip + g_cur_ctx + 384*\\ix + 80], r10\n  mov [rip + g_cur_ctx + 384*\\ix + 88], r11\n"
    "  mov [rip + g_cur_ctx + 384*\\ix + 96], r12\n  mov [rip + g_cur_ctx + 384*\\ix + 104], r13\n  mov [rip + g_cur_ctx + 384*\\ix + 112], r14\n  mov [rip + g_cur_ctx + 384*\\ix + 120], r15\n"
    "  movups [rip + g_cur_ctx + 384*\\ix + 128], xmm0\n  movups [rip + g_cur_ctx + 384*\\ix + 144], xmm1\n  movups [rip + g_cur_ctx + 384*\\ix + 160], xmm2\n  movups [rip + g_cur_ctx + 384*\\ix + 176], xmm3\n"
    "  movups [rip + g_cur_ctx + 384*\\ix + 192], xmm4\n  movups [rip + g_cur_ctx + 384*\\ix + 208], xmm5\n  movups [rip + g_cur_ctx + 384*\\ix + 224], xmm6\n  movups [rip + g_cur_ctx + 384*\\ix + 240], xmm7\n"
    "  movups [rip + g_cur_ctx + 384*\\ix + 256], xmm8\n  movups [rip + g_cur_ctx + 384*\\ix + 272], xmm9\n  movups [rip + g_cur_ctx + 384*\\ix + 288], xmm10\n  movups [rip + g_cur_ctx + 384*\\ix + 304], xmm11\n"
    "  movups [rip + g_cur_ctx + 384*\\ix + 320], xmm12\n  movups [rip + g_cur_ctx + 384*\\ix + 336], xmm13\n  movups [rip + g_cur_ctx + 384*\\ix + 352], xmm14\n  movups [rip + g_cur_ctx + 384*\\ix + 368], xmm15\n"
    ".endm\n"
    ".macro CUR_RESTORE ix\n"
    "  movups xmm0, [rip + g_cur_ctx + 384*\\ix + 128]\n  movups xmm1, [rip + g_cur_ctx + 384*\\ix + 144]\n  movups xmm2, [rip + g_cur_ctx + 384*\\ix + 160]\n  movups xmm3, [rip + g_cur_ctx + 384*\\ix + 176]\n"
    "  movups xmm4, [rip + g_cur_ctx + 384*\\ix + 192]\n  movups xmm5, [rip + g_cur_ctx + 384*\\ix + 208]\n  movups xmm6, [rip + g_cur_ctx + 384*\\ix + 224]\n  movups xmm7, [rip + g_cur_ctx + 384*\\ix + 240]\n"
    "  movups xmm8, [rip + g_cur_ctx + 384*\\ix + 256]\n  movups xmm9, [rip + g_cur_ctx + 384*\\ix + 272]\n  movups xmm10, [rip + g_cur_ctx + 384*\\ix + 288]\n  movups xmm11, [rip + g_cur_ctx + 384*\\ix + 304]\n"
    "  movups xmm12, [rip + g_cur_ctx + 384*\\ix + 320]\n  movups xmm13, [rip + g_cur_ctx + 384*\\ix + 336]\n  movups xmm14, [rip + g_cur_ctx + 384*\\ix + 352]\n  movups xmm15, [rip + g_cur_ctx + 384*\\ix + 368]\n"
    "  mov rax, [rip + g_cur_ctx + 384*\\ix + 0]\n  mov rcx, [rip + g_cur_ctx + 384*\\ix + 8]\n  mov rdx, [rip + g_cur_ctx + 384*\\ix + 16]\n  mov rbx, [rip + g_cur_ctx + 384*\\ix + 24]\n"
    "  mov rbp, [rip + g_cur_ctx + 384*\\ix + 40]\n  mov rsi, [rip + g_cur_ctx + 384*\\ix + 48]\n  mov rdi, [rip + g_cur_ctx + 384*\\ix + 56]\n"
    "  mov r8, [rip + g_cur_ctx + 384*\\ix + 64]\n  mov r9, [rip + g_cur_ctx + 384*\\ix + 72]\n  mov r10, [rip + g_cur_ctx + 384*\\ix + 80]\n  mov r11, [rip + g_cur_ctx + 384*\\ix + 88]\n"
    "  mov r12, [rip + g_cur_ctx + 384*\\ix + 96]\n  mov r13, [rip + g_cur_ctx + 384*\\ix + 104]\n  mov r14, [rip + g_cur_ctx + 384*\\ix + 112]\n  mov r15, [rip + g_cur_ctx + 384*\\ix + 120]\n"
    ".endm\n"
    ".macro CUR_STUBS nm, ent, ext, site\n"
    ".globl cur_stub_\\nm\\()_entry\n"
    "cur_stub_\\nm\\()_entry:\n"
    "  CUR_SAVE \\ent\n"
    "  mov rbx, rsp\n  and rsp, -16\n  sub rsp, 32\n  mov ecx, \\site\n  call cur_c_entry\n  mov rsp, rbx\n"
    "  CUR_RESTORE \\ent\n"
    "  jmp qword ptr [rip + g_cur_tramp + 8*\\ent]\n"
    ".globl cur_stub_\\nm\\()_exit\n"
    "cur_stub_\\nm\\()_exit:\n"
    "  CUR_SAVE \\ext\n"
    "  mov rbx, rsp\n  and rsp, -16\n  sub rsp, 32\n  mov ecx, \\site\n  mov rdx, rbx\n  call cur_c_exit\n  mov rsp, rbx\n"
    "  test eax, eax\n  jnz 1f\n"
    "  CUR_RESTORE \\ext\n"
    "  jmp qword ptr [rip + g_cur_tramp + 8*\\ext]\n"
    "1:\n"
    "  CUR_RESTORE \\ent\n"
    "  jmp qword ptr [rip + g_cur_tramp + 8*\\ent]\n"
    ".endm\n"
    "  CUR_STUBS a, 0, 1, 0\n"
    "  CUR_STUBS b, 2, 3, 1\n"
    ".globl cur_stub_p\n"
    "cur_stub_p:\n"
    "  CUR_SAVE 4\n"
    "  mov rbx, rsp\n  and rsp, -16\n  sub rsp, 32\n  lea rcx, [rip + g_cur_ctx + 384*4]\n  call cur_c_ping\n  mov rsp, rbx\n"
    "  CUR_RESTORE 4\n"
    "  jmp qword ptr [rip + g_cur_tramp + 8*4]\n"
    ".att_syntax\n"
);

static CurDisp g_disp;                         // this machine's display table (guarded by g_cur_cs)
static CRITICAL_SECTION g_cur_cs;
static volatile LONG g_cur_state;              // 0 = not installed, 1 = active, 2 = switched off at run time
static int g_cur_cfg, g_cur_selftest;
static DWORD g_cur_tid;                        // the game's render thread (the first one that reaches a hook); any other thread passes straight through
typedef struct { uint8_t vis; float x, y; uint64_t nptr; int64_t nlen; float col[8]; } CurNat;
typedef struct { int active; CurLoop lp; CurNat nat; uint64_t rsp0; char nm[CUR_P][CUR_NAME]; float cx[CUR_P], cy[CUR_P]; } CurSite;
static CurSite g_site[2];
static struct { volatile uint64_t entry, ok_entry, passes, nat_iter, iters[CUR_P]; } g_cst[2];
static volatile uint64_t g_cur_pings_added, g_cur_other_thread;
static volatile uint64_t g_cur_ping_calls, g_cur_ping_recol, g_cur_ping_who[CUR_P];     // stage 11 counters (ring colour hook)
static volatile LONG g_cur_ping_hooked;            // 1 when the ring colour hook is installed

static uint8_t *cur_p(uint32_t rva) { return g_base + rva; }
static int cur_game_ok(void) {       // the game's own conditions for showing / accepting the partner's cursor and pings
    return *(volatile uint8_t *)cur_p(GA_G_COOP_PHASE) == 2 && *(volatile uint8_t *)cur_p(GA_G_CUR_GATE_A) != 0 && *(volatile int64_t *)cur_p(GA_G_SCREEN_MODE) == 2 &&
           *(volatile int64_t *)cur_p(GA_G_CUR_GATE_B) == 0 && *(volatile uint8_t *)cur_p(GA_G_CUR_GATE_C) == 0;
}
static void cur_nat_read(CurNat *n) {
    n->vis = *(volatile uint8_t *)cur_p(CUR_RVA_VIS); n->x = *(volatile float *)cur_p(CUR_RVA_X); n->y = *(volatile float *)cur_p(CUR_RVA_Y);
    n->nptr = *(volatile uint64_t *)cur_p(CUR_RVA_NPTR); n->nlen = *(volatile int64_t *)cur_p(CUR_RVA_NLEN); memcpy(n->col, cur_p(CUR_RVA_COL), 32);
}
static void cur_nat_write(const CurNat *n) {
    *(volatile uint8_t *)cur_p(CUR_RVA_VIS) = n->vis; *(volatile float *)cur_p(CUR_RVA_X) = n->x; *(volatile float *)cur_p(CUR_RVA_Y) = n->y;
    *(volatile uint64_t *)cur_p(CUR_RVA_NPTR) = n->nptr; *(volatile int64_t *)cur_p(CUR_RVA_NLEN) = n->nlen; memcpy(cur_p(CUR_RVA_COL), n->col, 32);
}
static void cur_fail(const char *fmt, ...) {         // balance the substitutions, switch the feature off for good, say why once
    for (int s = 0; s < 2; s++) if (g_site[s].active) { cur_nat_write(&g_site[s].nat); g_site[s].active = 0; }
    if (InterlockedExchange(&g_cur_state, 2) != 2) { char b[300]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap); logf_("CURSORS DISABLED at run time: %s. The game's own two-player cursor keeps working; nothing else is affected.", b); }
}
static void cur_ids_refresh(void) { disp_set_ids(&g_disp, g_role == ROLE_HOST ? 0 : g_idx() > 0 ? g_idx() : -1, g_role == ROLE_HOST ? 1 : 0); }   // caller holds g_cur_cs
static void cur_subst(CurSite *S, int o) {              // the next player's state into the game's single remote-cursor state
    float col[4]; cur_palette(o, S->nat.col, S->nat.col + 4, col);
    CurNat n = S->nat; n.vis = 1; n.x = S->cx[o]; n.y = S->cy[o]; n.nptr = (uint64_t)(uintptr_t)S->nm[o]; n.nlen = (int64_t)strlen(S->nm[o]);
    for (int i = 0; i < 4; i++) { n.col[i] = col[i]; n.col[4 + i] = col[i]; }                      // both cells: which one the game picks depends on which side this machine is
    cur_nat_write(&n);
}
static void cur_ping_add(float x, float y, int origin) {   // origin < 0: an untagged guest-flag entry (self-test: stands for this guest's own ping)            // exactly the game's own handler of a Mark (coop_handle case 20, rva 0x2B4146..) but with the GUEST colour flag
    uint8_t *L = cur_p(CUR_RVA_PINGS); volatile int64_t *cnt = (volatile int64_t *)cur_p(CUR_RVA_PINGN);
    int64_t c = *cnt; if (c < 0 || c > 8) { cur_fail("ping count %lld out of range", (long long)c); return; }
    if (c == 8) {                                       // full: the oldest entry is replaced by the last one (as the game does), then the new ping is appended
        int idx = 0; float best = *(float *)(L + 8);
        for (int i = 1; i < 8; i++) { float a = *(float *)(L + 16 * i + 8); if (a > best) { best = a; idx = i; } }
        memcpy(L + 16 * idx, L + 16 * 7, 16); c = 7; *cnt = 7;
    }
    uint8_t *e = L + 16 * c; memcpy(e, &x, 4); memcpy(e + 4, &y, 4); float z = 0.f; memcpy(e + 8, &z, 4); e[12] = 0; e[13] = e[14] = e[15] = 0; if (origin >= 0) cur_ptag_set(e + 13, origin);
    *cnt = c + 1; g_cur_pings_added++;
}
static void cur_drain_marks(int ok_state) {
    int64_t now = (int64_t)GetTickCount64();
    for (int i = 0; i < 16; i++) {
        CurMk m; EnterCriticalSection(&g_cur_cs); int got = disp_pop_mark(&g_disp, &m); int shown = got && disp_shown(&g_disp, m.origin) && (g_disp.pmask >> m.origin & 1); LeaveCriticalSection(&g_cur_cs);
        if (!got) break;
        if (ok_state && shown && now - m.t < 1500) cur_ping_add(m.x, m.y, m.origin);
    }
}
// stage 14: each hook = a thin wrapper holding the __try and a NOINLINE body (this toolchain only catches faults raised inside CALLED functions; see analysis\seh-guards.md)
static __attribute__((noinline)) void cur_c_entry_body(int site);
void cur_c_entry(int site) {
    if (InterlockedCompareExchange(&g_cur_state, 1, 1) != 1) return;
    __try { cur_c_entry_body(site); } __except (1) { cur_fail("exception in the draw-entry hook"); }
}
static __attribute__((noinline)) void cur_c_entry_body(int site) {
    {
        DWORD tid = GetCurrentThreadId();
        if (!g_cur_tid) g_cur_tid = tid; else if (tid != g_cur_tid) { g_cur_other_thread++; return; }
        CurSite *S = &g_site[site];
        if (S->active) { cur_fail("a draw pass was still open at the next entry (site %d)", site); return; }
        g_cst[site].entry++;
        int ok = cur_game_ok();
        if (site == 0) { cur_drain_marks(ok);
#ifdef ZAR_DEV
            if (ok && g_cur_selftest && g_role == ROLE_GUEST && g_idx() >= 2) { static int64_t last; int64_t now = (int64_t)GetTickCount64(); if (now - last > 4000) { last = now; cur_ping_add(-30.f, 25.f, -1); } }   // self-test only: stands for this guest's own (untagged, guest-flag) ping
#endif
        }
        if (!ok) return;
        g_cst[site].ok_entry++;
        int ex[CUR_P], n; char lab[CUR_P][CUR_NAME];
        EnterCriticalSection(&g_cur_cs);
        cur_ids_refresh(); n = disp_extras(&g_disp, ex);
        for (int i = 0; i < n; i++) { int o = ex[i]; S->cx[o] = g_disp.st[o].x; S->cy[o] = g_disp.st[o].y; disp_label(&g_disp, o, lab[o], CUR_NAME); }
        LeaveCriticalSection(&g_cur_cs);
        if (n <= 0) return;
        for (int i = 0; i < n; i++) memcpy(S->nm[ex[i]], lab[ex[i]], CUR_NAME);
        cur_nat_read(&S->nat);
        for (int i = 0; i < 8; i++) if (!(S->nat.col[i] >= 0.f && S->nat.col[i] <= 1.f)) { cur_fail("configured cursor colour cell %d holds %g (expected 0..1)", i, (double)S->nat.col[i]); return; }
        S->rsp0 = *(uint64_t *)(g_cur_ctx[site * 2] + 32);
        int first = cur_loop_begin(&S->lp, ex, n);
        if (first < 0) return;
        cur_subst(S, first); S->active = 1; g_cst[site].passes++;
        static int once[2]; if (!once[site]++) logf_("CURSORS first pass with extra players at draw site %s: %d extra cursor(s) (first origin %d)", site ? "B (name plate)" : "A (dot)", n, first);
    }
}
static __attribute__((noinline)) int cur_c_exit_body(int site, uint64_t rsp_now, int in_natural);
int cur_c_exit(int site, uint64_t rsp_now) {
    CurSite *S = &g_site[site]; if (!S->active) return 0;
    int in_natural = S->lp.k >= S->lp.n;         // the iteration that just finished was the game's own: nothing is left to run
    __try { return cur_c_exit_body(site, rsp_now, in_natural); } __except (1) { cur_fail("exception in the draw-exit hook"); return in_natural ? 0 : 1; }
}
static __attribute__((noinline)) int cur_c_exit_body(int site, uint64_t rsp_now, int in_natural) {
    CurSite *S = &g_site[site];
    {
        if (GetCurrentThreadId() != g_cur_tid || rsp_now != S->rsp0) { cur_fail("draw pass left with a different thread / stack position (site %d)", site); return 0; }      // cannot jump back safely
        if (InterlockedCompareExchange(&g_cur_state, 1, 1) != 1) { cur_fail("feature was switched off during a pass"); return in_natural ? 0 : 1; }    // the game's own state is back (cur_fail): run it once more as the last iteration
        int cur = in_natural ? CUR_NATURAL : S->lp.ord[S->lp.k];                  // the iteration that just finished
        if (cur == CUR_NATURAL) g_cst[site].nat_iter++; else g_cst[site].iters[cur]++;
        int nx = cur_loop_exit(&S->lp);
        if (nx < 0) { S->active = 0; return 0; }
        if (nx == CUR_NATURAL) cur_nat_write(&S->nat); else cur_subst(S, nx);
        return 1;
    }
}
// stage 11: the game's ping ring loop (right after block A) loads, per list entry, the ring colour into xmm11 (R,G) / xmm7 (B) / xmm10 (A) from the host or the guest config cells according to the
// entry's flag byte, with r15 = &entry.flag. The hook at CUR_PING_RVA runs right after those loads: it changes ONLY those three registers (in the saved context), never memory, so there is nothing to
// restore. Which colour: see cur_ping_who (the entry's tag, or this guest's own ping). Any inconsistency (r15 outside the live entries, the registers not holding the expected colour) switches the feature off.
static __attribute__((noinline)) void cur_c_ping_body(unsigned char *cx);
void cur_c_ping(unsigned char *cx) {
    if (InterlockedCompareExchange(&g_cur_state, 1, 1) != 1) return;
    __try { cur_c_ping_body(cx); } __except (1) { cur_fail("exception in the ping colour hook"); }
}
static __attribute__((noinline)) void cur_c_ping_body(unsigned char *cx) {
    {
        if (!g_cur_tid || GetCurrentThreadId() != g_cur_tid) return;
        g_cur_ping_calls++;
        uint64_t r15 = *(uint64_t *)(cx + 120), b0 = (uint64_t)(uintptr_t)cur_p(CUR_RVA_PINGS) + 12; int64_t cnt = *(volatile int64_t *)cur_p(CUR_RVA_PINGN);
        if (cnt < 1 || cnt > 8 || r15 < b0 || r15 > b0 + 16 * (uint64_t)(cnt - 1) || ((r15 - b0) & 15)) { cur_fail("ping ring loop: entry pointer %llx / count %lld not what the code analysis says", (unsigned long long)r15, (long long)cnt); return; }
        const uint8_t *e = (const uint8_t *)(uintptr_t)r15; int flag = e[0] != 0;
        int who = cur_ping_who(flag, e + 1, g_role == ROLE_GUEST, g_idx());
        if (who < 0) return;
        float host[4], guest[4]; memcpy(host, cur_p(CUR_RVA_COL), 16); memcpy(guest, cur_p(CUR_RVA_COL) + 16, 16);
        if (!cur_ping_apply(who, flag, host, guest, (float *)(cx + 128 + 16 * 11), (float *)(cx + 128 + 16 * 7), (float *)(cx + 128 + 16 * 10))) { cur_fail("ping ring loop: the colour registers do not hold the configured colour (flag %d)", flag); return; }
        g_cur_ping_recol++; g_cur_ping_who[who]++;
        static unsigned seen; if (!(seen >> who & 1)) { seen |= 1u << who; float c[4]; cur_palette(who, host, guest, c); logf_("CURSORS ping colour: first ring drawn in player %d's cursor colour (%.2f %.2f %.2f)", who, (double)c[0], (double)c[1], (double)c[2]); }
    }
}
#endif
