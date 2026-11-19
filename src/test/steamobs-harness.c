// steamobs-harness.c (stage 13) - proves that the pass-through wrappers of steamobs_win.h are transparent. No game, no Steam, no network: it builds a SYNTHETIC PE image (import table with the
// 19 steam_api64.dll slots, "jmp [slot]" thunks in a code section), runs the production so_install on it, and then calls every wrapper through its patched slot the way the game's thunk does.
//   H1 install: all 19 slots verified + patched, originals saved
//   H2 refusal: every kind of unexpected layout (wrong RVA, slot not holding the real export, extra reference, missing thunk, missing import, missing export, other dll) => NOTHING patched
//   H3 transparency: same arguments forwarded (pointer identity and values), same return value (incl. 64-bit and 0 / high-bit values), the original's last-error value preserved
//   H4 no writes to caller memory: arguments live in PAGE_READONLY pages (a write would fault); data the original wrote is unchanged afterwards
//   H5 hostile / odd inputs: NULL and unmapped pointers, partly readable structs, absurd sizes: no crash, same return value, the observer is not disabled by them (with this toolchain a __try does not catch a faulting load in its own body, so the wrappers read caller memory only through ReadProcessMemory; this test is what proves that)
//   H6 re-entrancy (an original that calls the wrapper again, also a different one) and 8 threads x 20000 calls: results identical to the reference, no deadlock, no fault
//   H7 before start / after stop: pass-through only
//   H9 (stage 23) the observer next to the leaderboard upload guard (iat.h): disjoint slots, either install order, both work, nothing double-wrapped
//   H8 privacy: a scripted two-player session with known ids / names flows through the wrappers: the log has none of them
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../mod/steamobs_win.h"
static void sw_note_game_iface(void *mm) { (void)mm; }     // stage 24: defined by steamnet_win.h in the DLL; not needed here (g_sn.enabled stays 0: every wrapper behaves exactly as before)
#include "../mod/iat.h"

static int fails, nchecks;
#define CHECK(c, ...) do { nchecks++; if (!(c)) { fails++; printf("FAIL(line %d): ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// ------------------------------------------------------------------ memory sink
static char lg[1 << 25]; static size_t lgn;
static void sink(void *ud, const char *l, int n, int force) { (void)ud; (void)force; if (lgn + (size_t)n + 1 < sizeof lg) { memcpy(lg + lgn, l, (size_t)n); lgn += (size_t)n; lg[lgn] = 0; } }
static int lg_has(const char *s) { return strstr(lg, s) != NULL; }
static int lg_cnt(const char *s) { int k = 0; size_t L = strlen(s); for (const char *p = lg; (p = strstr(p, s)); p += L) k++; return k; }

// ------------------------------------------------------------------ fake originals (what steam_api64.dll would be). Return values are pure functions of the arguments.
static uint64_t mix(uint64_t a, uint64_t b, uint64_t c) { uint64_t h = a * 0x9E3779B97F4A7C15ull; h ^= h >> 29; h += b * 0xC2B2AE3D27D4EB4Full; h ^= h >> 31; h += c * 0x165667B19E3779F9ull; h ^= h >> 32; return h; }
typedef struct { int called; void *p[6]; uint64_t v[6]; } Rec;
static __thread Rec rec;
static __thread DWORD tl_set_err;                 // the fake originals set this last-error value (0 = leave alone)
static __thread int tl_nmsgs; static __thread void *tl_msgs[8];
static __thread int tl_cb; static __thread int32_t tl_cb_id, tl_cb_cub; static __thread uint8_t *tl_cb_param;
static __thread int tl_reenter;                   // an original that calls a wrapper again
static void *g_slotp[SO_NS];                     // patched slots (the "game's" view): calls go through *g_slotp[i]
static uint8_t tl_apires_snapshot[16];
#define SLOTCALL(T, i) ((T)(*(void **)g_slotp[i]))

static int n_free_calls;
static int32_t f_init(void *e) { rec.called++; rec.p[0] = e; if (tl_set_err) SetLastError(tl_set_err); return (int32_t)mix((uint64_t)(uintptr_t)e, 1, 0); }
static void f_mdinit(void) { rec.called++; }
static void f_runframe(int32_t pipe) { rec.called++; rec.v[0] = (uint64_t)(uint32_t)pipe; }
static void f_freelast(int32_t pipe) { rec.called++; n_free_calls++; rec.v[0] = (uint64_t)(uint32_t)pipe; }
static struct { int32_t id, cub; uint8_t *param; } tl_q[8]; static int tl_qn, tl_qr;      // stage 24: a queue of callbacks for the Steam-mode wrapper test
static uint8_t f_getnext(int32_t pipe, void *msg) {
    rec.called++; rec.v[0] = (uint64_t)(uint32_t)pipe; rec.p[0] = msg;
    if (tl_qr < tl_qn) { uint8_t *m = (uint8_t *)msg; memset(m, 0, 24); memcpy(m + 0, &(int32_t){ 77 }, 4); memcpy(m + 4, &tl_q[tl_qr].id, 4); memcpy(m + 8, &tl_q[tl_qr].param, 8); memcpy(m + 16, &tl_q[tl_qr].cub, 4); tl_qr++; return 1; }
    if (!tl_cb) return 0;
    uint8_t *m = (uint8_t *)msg; memset(m, 0, 24); memcpy(m + 0, &(int32_t){ 77 }, 4); memcpy(m + 4, &tl_cb_id, 4); memcpy(m + 8, &tl_cb_param, 8); memcpy(m + 16, &tl_cb_cub, 4); return 1;
}
static uint8_t f_apires(int32_t pipe, uint64_t call, void *cb, int32_t cub, int32_t exp, uint8_t *failed) {
    rec.called++; rec.v[0] = (uint64_t)(uint32_t)pipe; rec.v[1] = call; rec.p[0] = cb; rec.v[2] = (uint64_t)(uint32_t)cub; rec.v[3] = (uint64_t)(uint32_t)exp; rec.p[1] = failed;
    if (cb && cub >= 16) { uint64_t lobby = 0x0186000000000000ull + 0xABCDEFu; uint32_t r = 1; memcpy(cb, &r, 4); memcpy((uint8_t *)cb + 4, &(uint32_t){0}, 4); memcpy((uint8_t *)cb + 8, &lobby, 8); memcpy(tl_apires_snapshot, cb, 16); }
    if (failed) *failed = 0; return 1;
}
static uint64_t f_create(void *mm, int32_t t, int32_t m) { rec.called++; rec.p[0] = mm; rec.v[0] = (uint64_t)(uint32_t)t; rec.v[1] = (uint64_t)(uint32_t)m; if (tl_set_err) SetLastError(tl_set_err); return mix((uintptr_t)mm, (uint64_t)t, (uint64_t)m); }
static uint64_t f_join(void *mm, uint64_t l) { rec.called++; rec.p[0] = mm; rec.v[0] = l; return mix((uintptr_t)mm, l, 2); }
static void f_leave(void *mm, uint64_t l) { rec.called++; rec.p[0] = mm; rec.v[0] = l; }
static int32_t f_nummem(void *mm, uint64_t l) { rec.called++; rec.p[0] = mm; rec.v[0] = l; return (int32_t)(mix((uintptr_t)mm, l, 3) % 9) - 1; }
static uint64_t f_memidx(void *mm, uint64_t l, int32_t i) { rec.called++; rec.p[0] = mm; rec.v[0] = l; rec.v[1] = (uint64_t)(uint32_t)i; return mix((uintptr_t)mm, l, (uint64_t)i); }
static uint64_t f_owner(void *mm, uint64_t l) { rec.called++; rec.p[0] = mm; rec.v[0] = l; return mix((uintptr_t)mm, l, 4); }
static void f_invite(void *fr, uint64_t l) { rec.called++; rec.p[0] = fr; rec.v[0] = l; }
static uint64_t f_getid(void *u) { rec.called++; rec.p[0] = u; return mix((uintptr_t)u, 5, 5) | 0x8000000000000000ull; }
static int32_t exp_send(void *self, const void *ident, const void *data, uint32_t cub, int32_t flags, int32_t ch) { return (int32_t)(mix((uintptr_t)self ^ (uintptr_t)ident, (uintptr_t)data ^ cub, (uint64_t)flags * 31 + (uint64_t)ch) % 7); }
static int32_t f_send(void *self, const void *ident, const void *data, uint32_t cub, int32_t flags, int32_t ch) {
    rec.called++; rec.p[0] = self; rec.p[1] = (void *)ident; rec.p[2] = (void *)data; rec.v[0] = cub; rec.v[1] = (uint64_t)(uint32_t)flags; rec.v[2] = (uint64_t)(uint32_t)ch;
    if (tl_set_err) SetLastError(tl_set_err);
    if (tl_reenter == 1) { tl_reenter = 0; SLOTCALL(int32_t (*)(void *, const void *, const void *, uint32_t, int32_t, int32_t), SOS_SEND)(self, ident, data, cub, flags, ch); }
    if (tl_reenter == 2) { tl_reenter = 0; SLOTCALL(uint8_t (*)(void *, const void *), SOS_ACCEPT)(self, ident); SLOTCALL(int32_t (*)(void *, int32_t, void **, int32_t), SOS_RECV)(self, 0, tl_msgs, 1); }
    return exp_send(self, ident, data, cub, flags, ch);
}
static int32_t f_recv(void *self, int32_t ch, void **out, int32_t max) {
    rec.called++; rec.p[0] = self; rec.v[0] = (uint64_t)(uint32_t)ch; rec.p[1] = out; rec.v[1] = (uint64_t)(uint32_t)max;
    int n = tl_nmsgs < max ? tl_nmsgs : max; if (n > 0 && out) for (int i = 0; i < n; i++) out[i] = tl_msgs[i]; return n;
}
static uint8_t f_accept(void *self, const void *id) { rec.called++; rec.p[0] = self; rec.p[1] = (void *)id; if (tl_set_err) SetLastError(tl_set_err); return (uint8_t)(mix((uintptr_t)self, (uintptr_t)id, 6) & 1); }
static uint8_t f_close(void *self, const void *id) { rec.called++; rec.p[0] = self; rec.p[1] = (void *)id; return (uint8_t)(mix((uintptr_t)self, (uintptr_t)id, 7) & 1); }
static uint8_t f_cfg(void *u, int32_t v, int32_t x) { rec.called++; rec.p[0] = u; rec.v[0] = (uint64_t)(uint32_t)v; rec.v[1] = (uint64_t)(uint32_t)x; return (uint8_t)(mix((uintptr_t)u, (uint64_t)v, (uint64_t)x) & 1); }
static void *const FAKE[SO_NS] = { (void *)f_init, (void *)f_mdinit, (void *)f_runframe, (void *)f_getnext, (void *)f_freelast, (void *)f_apires, (void *)f_create, (void *)f_join, (void *)f_leave, (void *)f_nummem,
    (void *)f_memidx, (void *)f_owner, (void *)f_invite, (void *)f_getid, (void *)f_send, (void *)f_recv, (void *)f_accept, (void *)f_close, (void *)f_cfg };

// ------------------------------------------------------------------ synthetic PE image
#define IMG_SIZE 0x4000
#define IAT_RVA 0x2000
#define TEXT_RVA 0x1000
static SoExpect g_tab[SO_NS];                                    // expected (name, RVA) in the synthetic image
static void *real_lookup(void *ud, const char *name) { (void)ud; for (int i = 0; i < SO_NS; i++) if (!strcmp(name, SO_SLOTS[i].name)) return FAKE[i]; return NULL; }
static int g_no_export = -1;
static FARPROC real_fn(void *ud, const char *name) { if (g_no_export >= 0 && !strcmp(name, SO_SLOTS[g_no_export].name)) return NULL; return (FARPROC)real_lookup(ud, name); }
typedef struct { uint8_t *b; } Img;
static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static Img build_image(const char *dll) {
    Img im; im.b = (uint8_t *)VirtualAlloc(NULL, IMG_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); uint8_t *b = im.b; memset(b, 0, IMG_SIZE);
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)b; dos->e_magic = IMAGE_DOS_SIGNATURE; dos->e_lfanew = 0x80;
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(b + 0x80); nt->Signature = IMAGE_NT_SIGNATURE; nt->FileHeader.NumberOfSections = 2; nt->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
    nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC; nt->OptionalHeader.NumberOfRvaAndSizes = 16;
    nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress = 0x400; nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].Size = 0x80;
    IMAGE_SECTION_HEADER *sh = IMAGE_FIRST_SECTION(nt);
    memcpy(sh[0].Name, ".text", 5); sh[0].VirtualAddress = TEXT_RVA; sh[0].Misc.VirtualSize = 0x800; sh[0].Characteristics = IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ;
    memcpy(sh[1].Name, ".idata", 6); sh[1].VirtualAddress = IAT_RVA; sh[1].Misc.VirtualSize = 0x400; sh[1].Characteristics = IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE;
    // two import descriptors: kernel32.dll (one unrelated import, must be ignored) and the dll under test
    IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(b + 0x400);
    memcpy(b + 0x600, "KERNEL32.dll", 13); memcpy(b + 0x620, dll, strlen(dll) + 1);
    // names: hint(2) + name at 0x700 + 0x60 * i
    d[0].Name = 0x600; d[0].OriginalFirstThunk = 0x680; d[0].FirstThunk = 0x690; *(uint64_t *)(b + 0x680) = 0x780; memcpy(b + 0x782, "Sleep", 6); *(uint64_t *)(b + 0x690) = 0xDEAD;
    d[1].Name = 0x620; d[1].OriginalFirstThunk = 0x800; d[1].FirstThunk = IAT_RVA;
    for (int i = 0; i < SO_NS; i++) {
        uint32_t nr = 0x2400 + (uint32_t)i * 0x60; memcpy(b + nr + 2, SO_SLOTS[i].name, strlen(SO_SLOTS[i].name) + 1);
        *(uint64_t *)(b + 0x800 + 8 * i) = nr; *(uint64_t *)(b + IAT_RVA + 8 * i) = (uint64_t)(uintptr_t)FAKE[i];      // resolved by the "loader": the real export
        g_tab[i].name = SO_SLOTS[i].name; g_tab[i].rva = IAT_RVA + 8 * (uint32_t)i;
        uint8_t *th = b + TEXT_RVA + 6 * i; th[0] = 0xFF; th[1] = 0x25; put32(th + 2, (uint32_t)((int32_t)(IAT_RVA + 8 * i) - (int32_t)(TEXT_RVA + 6 * i + 6)));   // jmp [rip+rel]
        g_slotp[i] = b + IAT_RVA + 8 * i;
    }
    // ordinary code in the section: a few rip-relative accesses of things that are NOT the slots (must not confuse the scan)
    uint8_t *c = b + TEXT_RVA + 0x300; c[0] = 0x48; c[1] = 0x8B; c[2] = 0x05; put32(c + 3, 0x100); c[7] = 0xFF; c[8] = 0x15; put32(c + 9, 0x2000);
    return im;
}
static void free_image(Img *im) { VirtualFree(im->b, 0, MEM_RELEASE); im->b = NULL; }
static int slots_unpatched(Img *im) { for (int i = 0; i < SO_NS; i++) if (*(void **)(im->b + IAT_RVA + 8 * i) != FAKE[i]) return 0; return 1; }
static int slots_patched(Img *im) { for (int i = 0; i < SO_NS; i++) if (*(void **)(im->b + IAT_RVA + 8 * i) != SO_WRAP[i]) return 0; return 1; }

static void h2_refusals(void) {
    SoInstall r; void *orig[SO_NS];
    { Img im = build_image("steam_api64.dll"); so_install(im.b, "steam_api64.dll", real_fn, NULL, g_tab, SO_WRAP, orig, SO_NS, &r); CHECK(r.ok && r.patched == SO_NS && slots_patched(&im), "baseline installs (%s)", r.why); for (int i = 0; i < SO_NS; i++) CHECK(orig[i] == FAKE[i], "original %d saved", i); free_image(&im); }
    { Img im = build_image("steam_api64.dll"); SoExpect t2[SO_NS]; memcpy(t2, g_tab, sizeof t2); t2[5].rva += 8; so_install(im.b, "steam_api64.dll", real_fn, NULL, t2, SO_WRAP, orig, SO_NS, &r); CHECK(!r.ok && slots_unpatched(&im) && strstr(r.why, "expected 0x"), "wrong RVA refused: %s", r.why); free_image(&im); }
    { Img im = build_image("steam_api64.dll"); *(void **)(im.b + IAT_RVA + 8 * 3) = (void *)0x1234; so_install(im.b, "steam_api64.dll", real_fn, NULL, g_tab, SO_WRAP, orig, SO_NS, &r); *(void **)(im.b + IAT_RVA + 8 * 3) = FAKE[3]; CHECK(!r.ok && slots_unpatched(&im) && strstr(r.why, "does not hold the real export"), "slot not holding the real export refused: %s", r.why); free_image(&im); }
    { Img im = build_image("steam_api64.dll"); uint8_t *c = im.b + TEXT_RVA + 0x400; c[0] = 0x48; c[1] = 0x8B; c[2] = 0x05; put32(c + 3, (uint32_t)((int32_t)(IAT_RVA + 8 * 14) - (int32_t)(TEXT_RVA + 0x400 + 7))); so_install(im.b, "steam_api64.dll", real_fn, NULL, g_tab, SO_WRAP, orig, SO_NS, &r); CHECK(!r.ok && slots_unpatched(&im) && strstr(r.why, "other than through its thunk"), "cached pointer use (mov rax,[rip+slot]) refused: %s", r.why); free_image(&im); }
    { Img im = build_image("steam_api64.dll"); uint8_t *c = im.b + TEXT_RVA + 0x420; c[0] = 0xFF; c[1] = 0x15; put32(c + 2, (uint32_t)((int32_t)(IAT_RVA + 8 * 15) - (int32_t)(TEXT_RVA + 0x420 + 6))); so_install(im.b, "steam_api64.dll", real_fn, NULL, g_tab, SO_WRAP, orig, SO_NS, &r); CHECK(!r.ok && slots_unpatched(&im) && strstr(r.why, "other than through its thunk"), "direct call [slot] refused: %s", r.why); free_image(&im); }
    { Img im = build_image("steam_api64.dll"); memset(im.b + TEXT_RVA + 6 * 7, 0x90, 6); so_install(im.b, "steam_api64.dll", real_fn, NULL, g_tab, SO_WRAP, orig, SO_NS, &r); CHECK(!r.ok && slots_unpatched(&im) && strstr(r.why, "no jmp [slot] thunk"), "missing thunk refused: %s", r.why); free_image(&im); }
    { Img im = build_image("steam_api64.dll"); memcpy(im.b + 0x2400 + 0x60 * 9 + 2, "Xteam", 5); so_install(im.b, "steam_api64.dll", real_fn, NULL, g_tab, SO_WRAP, orig, SO_NS, &r); CHECK(!r.ok && slots_unpatched(&im) && strstr(r.why, "not found in the exe's import table"), "missing import refused: %s", r.why); free_image(&im); }
    { Img im = build_image("steam_api64.dll"); g_no_export = 11; so_install(im.b, "steam_api64.dll", real_fn, NULL, g_tab, SO_WRAP, orig, SO_NS, &r); g_no_export = -1; CHECK(!r.ok && slots_unpatched(&im) && strstr(r.why, "not exported"), "missing export refused: %s", r.why); free_image(&im); }
    { Img im = build_image("other_api.dll"); so_install(im.b, "steam_api64.dll", real_fn, NULL, g_tab, SO_WRAP, orig, SO_NS, &r); CHECK(!r.ok && slots_unpatched(&im), "other dll name: nothing patched: %s", r.why); free_image(&im); }
    { Img im = build_image("steam_api64.dll"); im.b[0] = 'X'; so_install(im.b, "steam_api64.dll", real_fn, NULL, g_tab, SO_WRAP, orig, SO_NS, &r); CHECK(!r.ok && slots_unpatched(&im), "bad DOS header: nothing patched"); free_image(&im); }
    { Img im = build_image("steam_api64.dll"); so_install(im.b, "steam_api64.dll", NULL, NULL, g_tab, SO_WRAP, orig, SO_NS, &r); CHECK(!r.ok && slots_unpatched(&im), "no export lookup: nothing patched"); free_image(&im); }
    { Img im = build_image("steam_api64.dll"); so_install(im.b, "steam_api64.dll", real_fn, NULL, g_tab, SO_WRAP, orig, 65, &r); CHECK(!r.ok, "absurd slot count refused"); free_image(&im); }
    { Img im = build_image("steam_api64.dll"); so_install(im.b, "steam_api64.dll", real_fn, NULL, g_tab, SO_WRAP, orig, SO_NS, &r); SoInstall r2; so_install(im.b, "steam_api64.dll", real_fn, NULL, g_tab, SO_WRAP, orig, SO_NS, &r2); CHECK(r.ok && !r2.ok && slots_patched(&im), "a second install on an already patched table is refused and changes nothing: %s", r2.why); free_image(&im); }
}

// ------------------------------------------------------------------ helpers for the call tests
static void *ro_page(const void *data, size_t n) {            // a PAGE_READONLY copy of data (any write to it faults)
    uint8_t *p = (uint8_t *)VirtualAlloc(NULL, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); memset(p, 0, 4096); memcpy(p, data, n); DWORD o; VirtualProtect(p, 4096, PAGE_READONLY, &o); return p;
}
static uint8_t *edge_page(const void *data, size_t n, size_t readable) {   // data copy that is only `readable` bytes long before an unmapped page
    uint8_t *m = (uint8_t *)VirtualAlloc(NULL, 8192, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); DWORD o; VirtualProtect(m + 4096, 4096, PAGE_NOACCESS, &o);
    uint8_t *p = m + 4096 - readable; memcpy(p, data, readable < n ? readable : n); return p;
}
static uint64_t S_ME = 0x0110000100000000ull + 1234567u, S_FR = 0x0110000100000000ull + 9876543u, S_FR2 = 0x0110000100000000ull + 5550001u, S_LOB = 0x0186000000000000ull + 0x00ABCDEFu;
static void mkident(uint8_t *p, uint64_t id) { memset(p, 0, 136); *(int32_t *)p = 16; *(int32_t *)(p + 4) = 8; memcpy(p + 8, &id, 8); }
static void mkmsg(uint8_t *m, const void *data, int32_t size, uint64_t from, int64_t no, int32_t ch) {
    memset(m, 0, 216); memcpy(m, &data, 8); memcpy(m + 8, &size, 4); mkident(m + 0x10, from); memcpy(m + 0xa0, &(uint64_t){ 123456 }, 8); memcpy(m + 0xa8, &no, 8); memcpy(m + 0xc0, &ch, 4); memcpy(m + 0xc4, &(int32_t){ 8 }, 4);
}
static void reset_log(void) { lgn = 0; lg[0] = 0; }

static void h3_transparency(void) {
    uint8_t idb[136]; mkident(idb, S_FR); const void *ident = ro_page(idb, 136); uint8_t fr[40]; for (int i = 0; i < 40; i++) fr[i] = (uint8_t)(i + 3); fr[0] = 3; const void *data = ro_page(fr, 40);
    void *mm = (void *)0x1000, *self = (void *)0x2000; (void)self;
    // each wrapper: arguments forwarded verbatim, return value identical, original's last-error kept
    memset(&rec, 0, sizeof rec); SetLastError(11); tl_set_err = 4242;
    uint64_t r = SLOTCALL(uint64_t (*)(void *, int32_t, int32_t), SOS_CREATE)(mm, 1, 2); CHECK(r == mix(0x1000, 1, 2) && rec.called == 1 && rec.p[0] == mm && rec.v[0] == 1 && rec.v[1] == 2, "CreateLobby forwarded / returned"); CHECK(GetLastError() == 4242, "last-error of the original preserved (%lu)", GetLastError());
    tl_set_err = 0; SetLastError(11); memset(&rec, 0, sizeof rec); r = SLOTCALL(uint64_t (*)(void *, int32_t, int32_t), SOS_CREATE)(mm, -5, 0x7fffffff); CHECK(r == mix(0x1000, (uint64_t)(int64_t)-5, 0x7fffffff) && rec.v[0] == (uint64_t)(uint32_t)-5, "CreateLobby extreme args"); CHECK(GetLastError() == 11, "no last-error change when the original sets none (%lu)", GetLastError());
    memset(&rec, 0, sizeof rec); r = SLOTCALL(uint64_t (*)(void *, uint64_t), SOS_JOIN)(mm, S_LOB); CHECK(r == mix(0x1000, S_LOB, 2) && rec.v[0] == S_LOB, "JoinLobby");
    memset(&rec, 0, sizeof rec); SLOTCALL(void (*)(void *, uint64_t), SOS_LEAVE)(mm, S_LOB); CHECK(rec.called == 1 && rec.v[0] == S_LOB, "LeaveLobby");
    memset(&rec, 0, sizeof rec); int32_t n = SLOTCALL(int32_t (*)(void *, uint64_t), SOS_NUMEM)(mm, S_LOB); CHECK(n == (int32_t)(mix(0x1000, S_LOB, 3) % 9) - 1 && rec.v[0] == S_LOB, "GetNumLobbyMembers (%d)", n);
    memset(&rec, 0, sizeof rec); r = SLOTCALL(uint64_t (*)(void *, uint64_t, int32_t), SOS_MEMIDX)(mm, S_LOB, 3); CHECK(r == mix(0x1000, S_LOB, 3) && rec.v[1] == 3, "GetLobbyMemberByIndex");
    memset(&rec, 0, sizeof rec); r = SLOTCALL(uint64_t (*)(void *, uint64_t), SOS_OWNER)(mm, S_LOB); CHECK(r == mix(0x1000, S_LOB, 4), "GetLobbyOwner");
    memset(&rec, 0, sizeof rec); SLOTCALL(void (*)(void *, uint64_t), SOS_INVITE)(mm, S_LOB); CHECK(rec.called == 1 && rec.v[0] == S_LOB, "invite dialog");
    memset(&rec, 0, sizeof rec); r = SLOTCALL(uint64_t (*)(void *), SOS_GETID)(mm); CHECK(r == (mix(0x1000, 5, 5) | 0x8000000000000000ull), "GetSteamID returns the full 64-bit value (high bit set)");
    memset(&rec, 0, sizeof rec); int32_t ir = SLOTCALL(int32_t (*)(void *), SOS_INIT)((void *)0x77); CHECK(ir == (int32_t)mix(0x77, 1, 0) && rec.p[0] == (void *)0x77, "InitFlat");
    memset(&rec, 0, sizeof rec); SLOTCALL(void (*)(void), SOS_MD_INIT)(); CHECK(rec.called == 1, "ManualDispatch_Init");
    memset(&rec, 0, sizeof rec); SLOTCALL(void (*)(int32_t), SOS_RUNFRAME)(0x55); CHECK(rec.called == 1 && rec.v[0] == 0x55, "RunFrame"); memset(&rec, 0, sizeof rec); SLOTCALL(void (*)(int32_t), SOS_FREELAST)(0x56); CHECK(rec.v[0] == 0x56, "FreeLastCallback");
    memset(&rec, 0, sizeof rec); uint8_t c8 = SLOTCALL(uint8_t (*)(void *, int32_t, int32_t), SOS_CFG)(mm, 10, 0x100000); CHECK(c8 == (uint8_t)(mix(0x1000, 10, 0x100000) & 1) && rec.v[0] == 10 && rec.v[1] == 0x100000, "SetGlobalConfigValueInt32");
    for (int k = 0; k < 40; k++) {   // send: many argument combinations, data / identity in read-only pages
        void *s = (void *)(uintptr_t)(0x3000 + k * 16); uint32_t cub = (uint32_t)(k * 7); int32_t fl = k % 2 ? 0x28 : 9, ch = k % 4; memset(&rec, 0, sizeof rec);
        int32_t sr = SLOTCALL(int32_t (*)(void *, const void *, const void *, uint32_t, int32_t, int32_t), SOS_SEND)(s, ident, data, cub, fl, ch);
        CHECK(sr == exp_send(s, ident, data, cub, fl, ch) && rec.p[0] == s && rec.p[1] == ident && rec.p[2] == data && rec.v[0] == cub && rec.v[1] == (uint64_t)(uint32_t)fl && rec.v[2] == (uint64_t)(uint32_t)ch && rec.called == 1, "Send #%d forwarded / returned", k);
    }
    memset(&rec, 0, sizeof rec); uint8_t ac = SLOTCALL(uint8_t (*)(void *, const void *), SOS_ACCEPT)(mm, ident); CHECK(ac == (uint8_t)(mix(0x1000, (uintptr_t)ident, 6) & 1) && rec.p[1] == ident, "Accept (read-only identity)");
    memset(&rec, 0, sizeof rec); ac = SLOTCALL(uint8_t (*)(void *, const void *), SOS_CLOSE)(mm, ident); CHECK(ac == (uint8_t)(mix(0x1000, (uintptr_t)ident, 7) & 1) && rec.p[1] == ident, "Close");
    // receive: the array and the messages live in read-only pages (the original fills a RW array, so give it one; the messages themselves are read-only)
    uint8_t body[30]; for (int i = 0; i < 30; i++) body[i] = (uint8_t)(0x40 + i); body[0] = 1;       // a Hello
    uint8_t *m0 = (uint8_t *)ro_page((uint8_t[216]){ 0 }, 216); uint8_t tmp[216]; mkmsg(tmp, ro_page(body, 30), 30, S_FR, 1, 0); m0 = (uint8_t *)ro_page(tmp, 216);
    void *outarr[4] = { 0 }; tl_nmsgs = 1; tl_msgs[0] = m0; memset(&rec, 0, sizeof rec);
    int32_t rn = SLOTCALL(int32_t (*)(void *, int32_t, void **, int32_t), SOS_RECV)(mm, 0, outarr, 1); CHECK(rn == 1 && outarr[0] == m0 && rec.p[1] == outarr && rec.v[1] == 1, "Receive returned the original's count and left the messages alone");
    tl_nmsgs = 0; memset(&rec, 0, sizeof rec); rn = SLOTCALL(int32_t (*)(void *, int32_t, void **, int32_t), SOS_RECV)(mm, 3, outarr, 1); CHECK(rn == 0 && rec.v[0] == 3, "Receive returning 0");
    // GetNextCallback: the original fills msg; the param block is read-only
    uint8_t param[32]; memset(param, 0, sizeof param); *(uint64_t *)param = S_LOB; *(uint32_t *)(param + 0x10) = 1; uint8_t *pp = (uint8_t *)ro_page(param, 32); uint8_t msg[24]; memset(msg, 0xEE, sizeof msg);
    tl_cb = 1; tl_cb_id = 504; tl_cb_cub = 20; tl_cb_param = pp; memset(&rec, 0, sizeof rec); uint8_t g = SLOTCALL(uint8_t (*)(int32_t, void *), SOS_GETNEXT)(9, msg);
    CHECK(g == 1 && rec.p[0] == msg && rec.v[0] == 9 && *(int32_t *)(msg + 4) == 504 && *(uint8_t **)(msg + 8) == pp && *(int32_t *)(msg + 16) == 20 && *(int32_t *)msg == 77, "GetNextCallback: msg exactly as the original wrote it");
    tl_cb = 0; memset(msg, 0xEE, sizeof msg); g = SLOTCALL(uint8_t (*)(int32_t, void *), SOS_GETNEXT)(9, msg); CHECK(g == 0 && (msg[0] == 0xEE && msg[23] == 0xEE), "GetNextCallback returning false leaves msg untouched");
    // GetAPICallResult: output buffer unchanged after the call
    uint8_t cbuf[16]; memset(cbuf, 0, sizeof cbuf); uint8_t failed = 9; memset(&rec, 0, sizeof rec); uint8_t ar = SLOTCALL(uint8_t (*)(int32_t, uint64_t, void *, int32_t, int32_t, uint8_t *), SOS_APIRES)(3, 0xABCD, cbuf, 16, 513, &failed);
    CHECK(ar == 1 && failed == 0 && !memcmp(cbuf, tl_apires_snapshot, 16) && rec.v[1] == 0xABCD && rec.p[0] == cbuf && rec.p[1] == &failed && rec.v[3] == 513, "GetAPICallResult: buffer and failed flag exactly as the original left them");
}
static void h5_hostile(void) {
    uint8_t idb[136]; mkident(idb, S_FR);
    // NULL / unmapped / partly readable arguments
    int32_t r; void *s = (void *)0x4000;
    r = SLOTCALL(int32_t (*)(void *, const void *, const void *, uint32_t, int32_t, int32_t), SOS_SEND)(s, NULL, NULL, 100, 0x28, 0); CHECK(r == exp_send(s, NULL, NULL, 100, 0x28, 0), "Send(NULL identity, NULL data)");
    const void *bad = (const void *)0x10; r = SLOTCALL(int32_t (*)(void *, const void *, const void *, uint32_t, int32_t, int32_t), SOS_SEND)(s, bad, bad, 0xFFFFFFFFu, 0x28, 0); CHECK(r == exp_send(s, bad, bad, 0xFFFFFFFFu, 0x28, 0), "Send(unmapped pointers, 4 GiB size)");
    uint8_t *id5 = edge_page(idb, 136, 5), *dt9 = edge_page(idb, 136, 9); r = SLOTCALL(int32_t (*)(void *, const void *, const void *, uint32_t, int32_t, int32_t), SOS_SEND)(s, id5, dt9, 1000, 0x28, 0); CHECK(r == exp_send(s, id5, dt9, 1000, 0x28, 0) && lg_has("kind=") , "Send(identity 5 bytes readable, data 9 bytes readable)");
    CHECK(lg_has("to=unreadable"), "a partly readable identity is reported as unreadable, not guessed");
    uint8_t *id16 = edge_page(idb, 136, 16); r = SLOTCALL(int32_t (*)(void *, const void *, const void *, uint32_t, int32_t, int32_t), SOS_SEND)(s, id16, NULL, 0, 0x28, 0); CHECK(r == exp_send(s, id16, NULL, 0, 0x28, 0), "Send with exactly 16 identity bytes readable");
    uint8_t ra = SLOTCALL(uint8_t (*)(void *, const void *), SOS_ACCEPT)(s, NULL); CHECK(ra == (uint8_t)(mix(0x4000, 0, 6) & 1), "Accept(NULL)");
    ra = SLOTCALL(uint8_t (*)(void *, const void *), SOS_CLOSE)(s, bad); CHECK(ra == (uint8_t)(mix(0x4000, 0x10, 7) & 1), "Close(unmapped)");
    // receive with broken message pointers / partly readable messages / NULL out
    void *outarr[8]; tl_nmsgs = 3; tl_msgs[0] = (void *)0x20; tl_msgs[1] = NULL; uint8_t tmp[216]; uint8_t body[8] = { 3 }; mkmsg(tmp, body, 8, S_FR, 1, 0); tl_msgs[2] = edge_page(tmp, 216, 100);
    r = SLOTCALL(int32_t (*)(void *, int32_t, void **, int32_t), SOS_RECV)(s, 0, outarr, 8); CHECK(r == 3 && outarr[0] == (void *)0x20 && outarr[1] == NULL && outarr[2] == tl_msgs[2], "Receive with unreadable / partial messages: result and array unchanged");
    tl_nmsgs = 2; r = SLOTCALL(int32_t (*)(void *, int32_t, void **, int32_t), SOS_RECV)(s, 0, NULL, 8); CHECK(r == 2, "Receive(out = NULL) does not crash (the original reports 2)");
    tl_nmsgs = 1; mkmsg(tmp, (void *)0x40, 100000, S_FR, 1, 0); tl_msgs[0] = ro_page(tmp, 216); r = SLOTCALL(int32_t (*)(void *, int32_t, void **, int32_t), SOS_RECV)(s, 0, outarr, 8); CHECK(r == 1, "Receive: message whose data pointer is unmapped");
    mkmsg(tmp, body, -7, S_FR, 1, 0); tl_msgs[0] = ro_page(tmp, 216); r = SLOTCALL(int32_t (*)(void *, int32_t, void **, int32_t), SOS_RECV)(s, 0, outarr, 8); CHECK(r == 1 && lg_has("NEGATIVE-SIZE"), "Receive: negative size reported");
    mkmsg(tmp, body, 0x7fffffff, S_FR, 1, 0); tl_msgs[0] = ro_page(tmp, 216); r = SLOTCALL(int32_t (*)(void *, int32_t, void **, int32_t), SOS_RECV)(s, 0, outarr, 8); CHECK(r == 1 && lg_has("size=2147483647") && lg_has(">game-limit"), "Receive: absurd size logged with its exact value");
    tl_nmsgs = 8; for (int i = 0; i < 8; i++) tl_msgs[i] = ro_page(tmp, 216); r = SLOTCALL(int32_t (*)(void *, int32_t, void **, int32_t), SOS_RECV)(s, 0, outarr, 8); CHECK(r == 8, "Receive of 8 messages");
    // callbacks with hostile blocks
    uint8_t msg[24]; tl_cb = 1; tl_cb_id = 1252; tl_cb_cub = 696; tl_cb_param = (uint8_t *)0x30; uint8_t g = SLOTCALL(uint8_t (*)(int32_t, void *), SOS_GETNEXT)(1, msg); CHECK(g == 1, "callback with an unmapped parameter pointer");
    tl_cb_cub = -4; tl_cb_param = edge_page(idb, 136, 50); g = SLOTCALL(uint8_t (*)(int32_t, void *), SOS_GETNEXT)(1, msg); CHECK(g == 1, "negative size");
    tl_cb_cub = 0x7fffffff; tl_cb_id = 999; tl_cb_param = edge_page(idb, 136, 20); g = SLOTCALL(uint8_t (*)(int32_t, void *), SOS_GETNEXT)(1, msg); CHECK(g == 1, "huge size, 20 readable bytes");
    uint8_t ar = SLOTCALL(uint8_t (*)(int32_t, uint64_t, void *, int32_t, int32_t, uint8_t *), SOS_APIRES)(1, 5, NULL, 16, 513, NULL); CHECK(ar == 1, "GetAPICallResult(NULL buffer, NULL failed flag)");
    tl_cb = 0; tl_nmsgs = 0;
    CHECK(InterlockedCompareExchange(&g_so_on, 1, 1), "hostile inputs did not disable the observer");
}
typedef struct { int tid; int bad; } Thr;
static DWORD WINAPI worker(LPVOID p) {
    Thr *t = (Thr *)p; uint8_t idb[136]; mkident(idb, 0x0110000100000000ull + 5000u + (uint64_t)t->tid); uint8_t fr[40]; memset(fr, 7, sizeof fr); uint32_t x = (uint32_t)t->tid * 2654435761u + 1;
    uint8_t tmp[216]; mkmsg(tmp, fr, 20, 0x0110000100000000ull + 5000u + (uint64_t)t->tid, 1, 0); tl_msgs[0] = tmp; tl_nmsgs = 1; void *out[2];
    uint8_t param[40]; memset(param, 0, sizeof param); *(uint64_t *)param = S_LOB; *(uint32_t *)(param + 0x10) = 1; tl_cb = 1; tl_cb_id = 504; tl_cb_cub = 20; tl_cb_param = param;
    for (int i = 0; i < 20000; i++) {
        x = x * 1664525u + 1013904223u; fr[0] = (uint8_t)(3 + (x >> 28) % 9); void *s = (void *)(uintptr_t)(0x5000 + (x & 0xfff0));
        switch ((x >> 8) % 8) {
        case 0: { int32_t r = SLOTCALL(int32_t (*)(void *, const void *, const void *, uint32_t, int32_t, int32_t), SOS_SEND)(s, idb, fr, 20 + (x & 15), 0x28, 0); if (r != exp_send(s, idb, fr, 20 + (x & 15), 0x28, 0)) t->bad++; break; }
        case 1: { int32_t r = SLOTCALL(int32_t (*)(void *, int32_t, void **, int32_t), SOS_RECV)(s, 0, out, 1); if (r != 1 || out[0] != tmp) t->bad++; break; }
        case 2: { uint8_t r = SLOTCALL(uint8_t (*)(void *, const void *), SOS_ACCEPT)(s, idb); if (r != (uint8_t)(mix((uintptr_t)s, (uintptr_t)idb, 6) & 1)) t->bad++; break; }
        case 3: { uint64_t r = SLOTCALL(uint64_t (*)(void *, uint64_t), SOS_OWNER)(s, S_LOB + (x & 7)); if (r != mix((uintptr_t)s, S_LOB + (x & 7), 4)) t->bad++; break; }
        case 4: { uint8_t m[24]; uint8_t r = SLOTCALL(uint8_t (*)(int32_t, void *), SOS_GETNEXT)(1, m); if (r != 1 || *(int32_t *)(m + 4) != 504) t->bad++; SLOTCALL(void (*)(int32_t), SOS_FREELAST)(1); break; }
        case 5: { uint8_t r = SLOTCALL(uint8_t (*)(void *, int32_t, int32_t), SOS_CFG)(s, 10, (int32_t)x); if (r != (uint8_t)(mix((uintptr_t)s, 10, (uint64_t)(int64_t)(int32_t)x) & 1)) t->bad++; break; }
        case 6: { int32_t r = SLOTCALL(int32_t (*)(void *, uint64_t), SOS_NUMEM)(s, S_LOB); if (r != (int32_t)(mix((uintptr_t)s, S_LOB, 3) % 9) - 1) t->bad++; break; }
        default: SLOTCALL(void (*)(int32_t), SOS_RUNFRAME)(1); break;
        }
    }
    return 0;
}
static void h6_reentry_threads(void) {
    uint8_t idb[136]; mkident(idb, S_FR); const void *ident = ro_page(idb, 136); uint8_t fr[24]; memset(fr, 3, 24); const void *data = ro_page(fr, 24); void *s = (void *)0x6000;
    tl_reenter = 1; memset(&rec, 0, sizeof rec); int32_t r = SLOTCALL(int32_t (*)(void *, const void *, const void *, uint32_t, int32_t, int32_t), SOS_SEND)(s, ident, data, 24, 0x28, 0);
    CHECK(r == exp_send(s, ident, data, 24, 0x28, 0) && rec.called == 2, "a Send whose original calls the Send wrapper again: both calls pass through (%d originals)", rec.called);
    uint8_t tmp[216]; mkmsg(tmp, fr, 24, S_FR, 1, 0); tl_msgs[0] = tmp; tl_nmsgs = 1; tl_reenter = 2; memset(&rec, 0, sizeof rec);
    r = SLOTCALL(int32_t (*)(void *, const void *, const void *, uint32_t, int32_t, int32_t), SOS_SEND)(s, ident, data, 24, 0x28, 0); CHECK(r == exp_send(s, ident, data, 24, 0x28, 0) && rec.called == 3, "an original that calls the Accept and Receive wrappers (%d originals)", rec.called);
    tl_nmsgs = 0;
    reset_log(); HANDLE th[8]; Thr t[8]; for (int i = 0; i < 8; i++) { t[i].tid = i; t[i].bad = 0; th[i] = CreateThread(NULL, 0, worker, &t[i], 0, NULL); }
    DWORD w = WaitForMultipleObjects(8, th, TRUE, 120000); CHECK(w == WAIT_OBJECT_0, "8 threads finished (no deadlock): %lu", w);
    int bad = 0; for (int i = 0; i < 8; i++) bad += t[i].bad; CHECK(bad == 0, "every result of 160000 concurrent calls equals the reference (%d wrong)", bad);
    CHECK(InterlockedCompareExchange(&g_so_on, 1, 1), "observer still on");
    printf("   (multi-thread: %zu bytes logged, %lld events not logged because another thread was logging)\n", lgn, (long long)g_so_dropped);
    CHECK(lgn > 0, "the observer logged something while 8 threads were calling");
}
static void h7_off(void) {
    so_stop(); reset_log(); void *mm = (void *)0x1000; uint8_t idb[136]; mkident(idb, S_FR); const void *ident = ro_page(idb, 136); uint8_t fr[24]; memset(fr, 3, 24);
    uint64_t r = SLOTCALL(uint64_t (*)(void *, int32_t, int32_t), SOS_CREATE)(mm, 1, 2); CHECK(r == mix(0x1000, 1, 2) && lgn == 0, "stopped observer: pass-through, nothing logged");
    int32_t sr = SLOTCALL(int32_t (*)(void *, const void *, const void *, uint32_t, int32_t, int32_t), SOS_SEND)(mm, ident, fr, 24, 0x28, 0); CHECK(sr == exp_send(mm, ident, fr, 24, 0x28, 0) && lgn == 0, "stopped observer: Send");
    SLOTCALL(void (*)(int32_t), SOS_RUNFRAME)(1); SLOTCALL(void (*)(int32_t), SOS_FREELAST)(1); tl_cb = 1; tl_cb_id = 504; tl_cb_cub = 20; tl_cb_param = (uint8_t *)fr; uint8_t m[24]; CHECK(SLOTCALL(uint8_t (*)(int32_t, void *), SOS_GETNEXT)(1, m) == 1 && lgn == 0, "stopped observer: GetNextCallback"); tl_cb = 0;
}
static void h8_privacy(void) {
    reset_log(); so_start(sink, NULL); void *mm = (void *)0x1000; uint8_t idb[136], idf[136]; mkident(idb, S_FR); mkident(idf, S_FR2); const void *ident = ro_page(idb, 136);
    // the machine's own id: the original GetSteamID returns mix(...) | high bit; use a fake whose result looks like a Steam ID? Feed S_ME through a registered fake by calling the wrapper path directly
    so_ev_self(&g_so, so_now(), 1, S_ME);
    uint8_t hello[40]; memset(hello, 0, sizeof hello); hello[0] = 1; hello[1] = 9; *(uint64_t *)(hello + 5) = 0x1122334455667788ull; *(uint32_t *)(hello + 13) = 12; memcpy(hello + 17, "RealPersonaX", 12);
    int32_t r = SLOTCALL(int32_t (*)(void *, const void *, const void *, uint32_t, int32_t, int32_t), SOS_SEND)(mm, ident, hello, 29, 0x28, 0); (void)r;
    uint8_t tmp[216]; mkmsg(tmp, hello, 29, S_FR2, 1, 0); tl_msgs[0] = tmp; tl_nmsgs = 1; void *out[1]; SLOTCALL(int32_t (*)(void *, int32_t, void **, int32_t), SOS_RECV)(mm, 0, out, 1); tl_nmsgs = 0;
    uint8_t param[200]; memset(param, 0, sizeof param); *(uint64_t *)param = S_LOB; *(uint64_t *)(param + 8) = S_FR; *(uint64_t *)(param + 16) = S_FR2; *(uint32_t *)(param + 0x18) = 1; uint8_t msg[24];
    tl_cb = 1; tl_cb_id = 506; tl_cb_cub = 28; tl_cb_param = param; SLOTCALL(uint8_t (*)(int32_t, void *), SOS_GETNEXT)(1, msg);
    memset(param, 0, sizeof param); memcpy(param, idf, 136); tl_cb_id = 1251; tl_cb_cub = 136; SLOTCALL(uint8_t (*)(int32_t, void *), SOS_GETNEXT)(1, msg);
    memset(param, 0, sizeof param); tl_cb_id = 4242; tl_cb_cub = 100; memcpy(param + 3, &S_ME, 8); memcpy(param + 40, &S_LOB, 8); SLOTCALL(uint8_t (*)(int32_t, void *), SOS_GETNEXT)(1, msg); tl_cb = 0;
    SLOTCALL(uint64_t (*)(void *, uint64_t), SOS_JOIN)(mm, S_LOB); SLOTCALL(uint64_t (*)(void *, uint64_t), SOS_OWNER)(mm, S_FR); SLOTCALL(uint64_t (*)(void *, uint64_t, int32_t), SOS_MEMIDX)(mm, S_LOB, 1);
    SLOTCALL(uint8_t (*)(void *, const void *), SOS_ACCEPT)(mm, ident); SLOTCALL(uint8_t (*)(void *, const void *), SOS_CLOSE)(mm, ident); SLOTCALL(void (*)(void *, uint64_t), SOS_INVITE)(mm, S_LOB);
    so_stop();
    char a[64]; const uint64_t ids[4] = { S_ME, S_FR, S_FR2, S_LOB }; int bad = 0;
    for (int i = 0; i < 4; i++) { snprintf(a, sizeof a, "%llu", (unsigned long long)ids[i]); if (strstr(lg, a)) bad = 1; snprintf(a, sizeof a, "%llx", (unsigned long long)ids[i]); if (strstr(lg, a)) bad = 1; char h[40]; int k = 0; for (int j = 0; j < 8; j++) k += snprintf(h + k, sizeof h - (size_t)k, "%s%02x", j ? " " : "", (unsigned)((ids[i] >> (8 * j)) & 0xFF)); if (strstr(lg, h)) bad = 1; }
    CHECK(!bad, "no Steam ID (decimal, hex, raw bytes) in the log");
    CHECK(!lg_has("RealPersona") && !lg_has("52 65 61 6c 50") && !lg_has("65 61 6c") , "the persona name bytes are not in the log");
    CHECK(lg_has("name_len=12") && lg_has("user#") && lg_has("lobby#") && lg_has("(self)") && lg_has("(lobby-owner)"), "tokens and marks present");
    CHECK(!lg_has("C:\\") && !lg_has("Users"), "no path in the log");
    printf("   (privacy run log, %zu bytes)\n", lgn); if (getenv("SO_DUMP")) fputs(lg, stdout);
}

// ------------------------------------------------------------------ H9 (stage 23): the observer next to the other users of import slots (iat.h: leaderboard upload guard, GetCommandLine). Same synthetic image + one 20th import, the real UploadLeaderboardScore slot.
static int g_lb_calls, g_lb_block; static void *g_lb_orig;
static uint64_t f_upload(void *i, uint64_t lb, int m, int32_t sc, const int32_t *d, int n) { (void)i; (void)m; (void)d; (void)n; g_lb_calls++; return lb ^ (uint64_t)sc; }          // "Steam's" function
static uint64_t (*lb_old)(void *, uint64_t, int, int32_t, const int32_t *, int);
static uint64_t lb_guard(void *i, uint64_t lb, int m, int32_t sc, const int32_t *d, int n) { if (g_lb_block) return 0; return lb_old(i, lb, m, sc, d, n); }                          // same shape as h_upload in zarhook.c
static FARPROC real_fn9(void *ud, const char *name) { if (!strcmp(name, "SteamAPI_ISteamUserStats_UploadLeaderboardScore")) return (FARPROC)f_upload; return real_fn(ud, name); }
static Img build_image9(void) {
    Img im = build_image("steam_api64.dll"); uint8_t *b = im.b; int i = SO_NS;          // 20th import of the same descriptor, right after the 19
    const char *nm = "SteamAPI_ISteamUserStats_UploadLeaderboardScore"; uint32_t nr = 0x2400 + (uint32_t)i * 0x60; memcpy(b + nr + 2, nm, strlen(nm) + 1);
    *(uint64_t *)(b + 0x800 + 8 * i) = nr; *(uint64_t *)(b + IAT_RVA + 8 * i) = (uint64_t)(uintptr_t)f_upload;
    uint8_t *th = b + TEXT_RVA + 6 * i; th[0] = 0xFF; th[1] = 0x25; put32(th + 2, (uint32_t)((int32_t)(IAT_RVA + 8 * i) - (int32_t)(TEXT_RVA + 6 * i + 6)));
    return im;
}
static int guard_install(Img *im) {        // the production lookup + patch of leaderboard_hook_install (zarhook.c), on the synthetic image
    void **sl = iat_slot((HMODULE)im->b, "steam_api64.dll", "SteamAPI_ISteamUserStats_UploadLeaderboardScore");
    if (!sl || *sl != (void *)f_upload) return 0;
    void *old; if (!iat_patch(sl, (void *)lb_guard, &old)) return 0; lb_old = (uint64_t (*)(void *, uint64_t, int, int32_t, const int32_t *, int))old; return 1;
}
// ------------------------------------------------------------------ H10 (stage 24): the Steam-mode layer inside the SAME wrappers: callbacks of the mod's lobby are freed and never returned, others pass unchanged and in order,
// an injected (held) invite is returned and its FreeLastCallback is NOT forwarded, the game's CloseSessionWithUser on a tunnel peer is blocked. With g_sn.enabled = 0 every other test above ran against the unchanged behaviour.
static uint64_t t_self(void *u) { (void)u; return S_ME; }
static int t_nmem(void *u, uint64_t l) { (void)u; (void)l; return 2; }
static uint64_t t_member(void *u, uint64_t l, int i) { (void)u; (void)l; return i == 0 ? S_ME : S_FR; }
static int t_getdata(void *u, uint64_t l, const char *k, char *o, int cap) { (void)u; (void)l; (void)k; if (cap > 3) { strcpy(o, "21"); return 2; } return 0; }
static int t_accept(void *u, uint64_t p) { (void)u; (void)p; return 1; }
static size_t t_peek(void *u, void *d, const void *s, size_t n) { (void)u; return so_peek(d, s, n); }
static void h10_steam_mode(Img *im) {
    (void)im; SnSteam st; memset(&st, 0, sizeof st); st.self_id = t_self; st.num_members = t_nmem; st.member_by_index = t_member; st.get_lobby_data = t_getdata; st.accept = t_accept; st.peek = t_peek;
    SnSock sk; memset(&sk, 0, sizeof sk); sn_init(&g_sn, &st, &sk, NULL, NULL, NULL, NULL, NULL); g_sn.enabled = 1; g_sn.self = S_ME; g_sn.mode = SNM_HOST; g_sn.st = SNST_H_OPEN; g_sn.lobby = S_LOB;
    g_sn.peer[0].state = SP_READY; g_sn.peer[0].id = S_FR; g_sn.peer[0].next_sid = 1;
    uint8_t chat[32]; memset(chat, 0, sizeof chat); memcpy(chat, &S_LOB, 8); memcpy(chat + 8, &S_FR2, 8); memcpy(chat + 16, &S_FR2, 8); *(uint32_t *)(chat + 24) = 1;      // LobbyChatUpdate: a member of OUR lobby entered
    uint8_t other[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 }; uint8_t foreign_lobby[32]; memset(foreign_lobby, 0, 32); uint64_t fl = 0x0186000000009999ull; memcpy(foreign_lobby, &fl, 8); memcpy(foreign_lobby + 8, &S_FR2, 8); memcpy(foreign_lobby + 16, &S_FR2, 8); *(uint32_t *)(foreign_lobby + 24) = 2;
    uint8_t *pc = (uint8_t *)ro_page(chat, 32), *po = (uint8_t *)ro_page(other, 16), *pf = (uint8_t *)ro_page(foreign_lobby, 32);
    // queue: foreign 1281, OUR 506, foreign 506 (another lobby), OUR 506, foreign 336
    tl_qn = 5; tl_qr = 0; tl_q[0].id = 1281; tl_q[0].cub = 16; tl_q[0].param = po; tl_q[1].id = 506; tl_q[1].cub = 32; tl_q[1].param = pc; tl_q[2].id = 506; tl_q[2].cub = 32; tl_q[2].param = pf; tl_q[3].id = 506; tl_q[3].cub = 32; tl_q[3].param = pc; tl_q[4].id = 336; tl_q[4].cub = 16; tl_q[4].param = po;
    int32_t seen[8]; int ns = 0; uint8_t msg[24]; n_free_calls = 0; tl_cb = 0;
    for (int guard = 0; guard < 20; guard++) { memset(msg, 0, sizeof msg); uint8_t r = SLOTCALL(uint8_t (*)(int32_t, void *), SOS_GETNEXT)(9, msg); if (!r) break; seen[ns++] = *(int32_t *)(msg + 4); CHECK(*(uint8_t **)(msg + 8) != NULL, "a returned callback keeps its parameter pointer"); SLOTCALL(void (*)(int32_t), SOS_FREELAST)(9); }
    CHECK(ns == 3 && seen[0] == 1281 && seen[1] == 506 && seen[2] == 336, "H10 the game sees only the foreign callbacks, unchanged and in order (%d: %d %d %d)", ns, ns > 0 ? seen[0] : 0, ns > 1 ? seen[1] : 0, ns > 2 ? seen[2] : 0);
    CHECK(n_free_calls == 5, "H10 every callback was freed exactly once at Steam's side: 2 by the wrapper (the mod's), 3 by the game (%d)", n_free_calls);
    CHECK(g_sn.n_cb_consumed == 2 && g_sn.n_cb_passed == 3, "H10 consumed 2, passed 3 (%llu / %llu)", (unsigned long long)g_sn.n_cb_consumed, (unsigned long long)g_sn.n_cb_passed);
    // an injected callback: returned once, its FreeLastCallback is swallowed
    SnInv iv; memset(&iv, 0, sizeof iv); iv.lobby = fl; iv.friend_ = S_FR2; iv.user = 5; sn_inj_push(&g_sn, &iv); tl_qn = tl_qr = 0; n_free_calls = 0;
    memset(msg, 0, sizeof msg); uint8_t r = SLOTCALL(uint8_t (*)(int32_t, void *), SOS_GETNEXT)(9, msg);
    CHECK(r == 1 && *(int32_t *)(msg + 4) == 333 && *(int32_t *)(msg + 16) == 16 && *(int32_t *)msg == 5, "H10 the held invite is handed to the game as callback 333 (16 bytes, original user)");
    { uint64_t a = 0, b = 0; const uint8_t *pp = *(uint8_t **)(msg + 8); memcpy(&a, pp, 8); memcpy(&b, pp + 8, 8); CHECK(a == fl && b == S_FR2, "H10 ...with the original lobby and friend"); }
    SLOTCALL(void (*)(int32_t), SOS_FREELAST)(9); CHECK(n_free_calls == 0 && g_sn.inj_n == 0 && !g_sn.inj_active, "H10 the game's FreeLastCallback for it is NOT forwarded to Steam (%d)", n_free_calls);
    r = SLOTCALL(uint8_t (*)(int32_t, void *), SOS_GETNEXT)(9, msg); CHECK(r == 0, "H10 nothing left afterwards");
    // the game's CloseSessionWithUser: blocked for a tunnel peer, forwarded for anybody else
    uint8_t idb[136]; mkident(idb, S_FR); const void *idr = ro_page(idb, 136); memset(&rec, 0, sizeof rec);
    uint8_t cr = SLOTCALL(uint8_t (*)(void *, const void *), SOS_CLOSE)((void *)0x1000, idr); CHECK(cr == 1 && rec.called == 0, "H10 CloseSessionWithUser on a tunnel peer is blocked (original not called)");
    mkident(idb, S_FR2); idr = ro_page(idb, 136); memset(&rec, 0, sizeof rec); cr = SLOTCALL(uint8_t (*)(void *, const void *), SOS_CLOSE)((void *)0x1000, idr); CHECK(rec.called == 1 && rec.p[1] == idr, "H10 CloseSessionWithUser on anybody else is forwarded unchanged");
    // disabled again: the same wrappers behave exactly as before (a callback 506 of our lobby now reaches the game)
    g_sn.enabled = 0; tl_q[0].id = 506; tl_q[0].cub = 32; tl_q[0].param = pc; tl_qn = 1; tl_qr = 0; memset(msg, 0, sizeof msg); r = SLOTCALL(uint8_t (*)(int32_t, void *), SOS_GETNEXT)(9, msg); CHECK(r == 1 && *(int32_t *)(msg + 4) == 506, "H10 with the Steam mode off nothing is consumed");
    tl_qn = tl_qr = 0;
}static void h9_chain(void) {
    // static facts about the production tables
    for (int i = 0; i < SO_NS; i++) { CHECK(strcmp(SO_SLOTS[i].name, "SteamAPI_ISteamUserStats_UploadLeaderboardScore") != 0, "H9 observer slot %d is not the leaderboard slot", i);
        CHECK(SO_SLOTS[i].rva != GA_IMP_UploadLeaderboardScore && SO_SLOTS[i].rva != GA_IMP_GetCommandLineA && SO_SLOTS[i].rva != GA_IMP_GetCommandLineW, "H9 observer slot %d (rva 0x%x) is disjoint from the leaderboard / GetCommandLine slots", i, (unsigned)SO_SLOTS[i].rva); }
    so_start(sink, NULL);                         // (h7 stopped the observer)
    for (int order = 0; order < 2; order++) {       // order 0: observer first (menu start-up), then the guard (first session); order 1: the other way round
        Img im = build_image9(); SoInstall r; reset_log(); g_lb_calls = 0; g_lb_block = 0; for (int i = 0; i < SO_NS; i++) g_slotp[i] = im.b + IAT_RVA + 8 * i;
        void **lbslot = (void **)(im.b + IAT_RVA + 8 * SO_NS); memset(&r, 0, sizeof r);
        if (order == 1) CHECK(guard_install(&im), "H9[%d] guard installed first", order);
        so_install(im.b, "steam_api64.dll", real_fn9, NULL, g_tab, SO_WRAP, g_so_orig, SO_NS, &r);
        CHECK(r.ok && r.patched == SO_NS && slots_patched(&im), "H9[%d] observer installs all %d slots %s: %s", order, SO_NS, order ? "after the guard" : "before the guard", r.why);
        if (order == 0) CHECK(guard_install(&im), "H9[%d] guard installs after the observer (its slot still holds Steam's export)", order);
        CHECK(slots_patched(&im) && *lbslot == (void *)lb_guard, "H9[%d] all 19 observer slots hold wrappers AND the leaderboard slot holds the guard", order);
        // calls: the guard passes through to "Steam" and the result is unchanged; the observer's slots still work; blocked uploads never reach Steam
        uint64_t (*up)(void *, uint64_t, int, int32_t, const int32_t *, int) = (uint64_t (*)(void *, uint64_t, int, int32_t, const int32_t *, int))*lbslot;
        uint64_t v = up(NULL, 0x1234, 1, 77, NULL, 0); CHECK(v == (0x1234ull ^ 77) && g_lb_calls == 1, "H9[%d] unmodified session: upload passes through to Steam (%llx, %d call)", order, (unsigned long long)v, g_lb_calls);
        g_lb_block = 1; v = up(NULL, 0x1234, 1, 77, NULL, 0); CHECK(v == 0 && g_lb_calls == 1, "H9[%d] modified session: upload blocked, Steam not called", order);
        uint64_t (*cr)(void *, int32_t, int32_t) = (uint64_t (*)(void *, int32_t, int32_t))*(void **)g_slotp[SOS_CREATE]; rec.called = 0; uint64_t cv = cr((void *)0x10, 2, 4);
        CHECK(rec.called == 1 && cv == mix(0x10, 2, 4), "H9[%d] an observed Steam call still reaches the original with the same result next to the guard", order);
        CHECK(lg_has("LOBBY") || lg_has("lobby") || lg_has("Lobby"), "H9[%d] the observer logged it", order); if (getenv("SO_DUMP")) fputs(lg, stdout);
        // nothing of the guard leaks into the observer's log and vice versa
        CHECK(!lg_has("LEADERBOARD") && !lg_has("Upload"), "H9[%d] the observer log does not mention the leaderboard slot", order);
        // a second observer install over a patched table is refused (the slots no longer hold the real exports): nothing is double-wrapped
        SoInstall r2; so_install(im.b, "steam_api64.dll", real_fn9, NULL, g_tab, SO_WRAP, g_so_orig, SO_NS, &r2); CHECK(!r2.ok, "H9[%d] a second install over wrapped slots is refused: %s", order, r2.why);
        free_image(&im);
    }
    // restore the harness' own state for the checks that follow
}
static LONG WINAPI crash_filter(EXCEPTION_POINTERS *e) { fprintf(stderr, "UNHANDLED exception %08lx at %p (module offset 0x%llx) accessing %p\n", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress, (unsigned long long)((uint8_t *)e->ExceptionRecord->ExceptionAddress - (uint8_t *)GetModuleHandleW(NULL)), e->ExceptionRecord->NumberParameters > 1 ? (void *)e->ExceptionRecord->ExceptionInformation[1] : NULL); return EXCEPTION_EXECUTE_HANDLER; }
int main(void) {
    SetUnhandledExceptionFilter(crash_filter);
    SoInstall r; Img im = build_image("steam_api64.dll");
    so_start(sink, NULL);
    so_install(im.b, "steam_api64.dll", real_fn, NULL, g_tab, SO_WRAP, g_so_orig, SO_NS, &r);
    CHECK(r.ok && r.patched == SO_NS && slots_patched(&im), "H1 install: %s", r.why);
    for (int i = 0; i < SO_NS; i++) CHECK(g_so_orig[i] == FAKE[i], "H1 original %d (%s) saved", i, SO_SLOTS[i].name);
    fprintf(stderr, "[h2_refusals]\n"); h2_refusals();
    for (int i = 0; i < SO_NS; i++) g_slotp[i] = im.b + IAT_RVA + 8 * i;           // build_image() above re-pointed these at throw-away images
    fprintf(stderr, "[h3_transparency]\n"); h3_transparency();
    fprintf(stderr, "[h5_hostile]\n"); h5_hostile();
    fprintf(stderr, "[h6_reentry_threads]\n"); h6_reentry_threads();
    fprintf(stderr, "[h7_off]\n"); h7_off();
    fprintf(stderr, "[h8_privacy]\n"); h8_privacy();
    fprintf(stderr, "[h10_steam_mode]\n"); h10_steam_mode(&im);
    fprintf(stderr, "[h9_chain]\n"); h9_chain();
    // the synthetic table of the production wrapper list is complete: every slot has a distinct wrapper
    for (int i = 0; i < SO_NS; i++) for (int j = i + 1; j < SO_NS; j++) CHECK(SO_WRAP[i] != SO_WRAP[j], "wrappers %d and %d distinct", i, j);
    printf(fails ? "HARNESS: %d FAILURES (%d checks)\n" : "HARNESS: ALL PASSED (%d checks)\n", fails ? fails : nchecks, nchecks);
    return fails ? 1 : 0;
}
