// retarget.c - retarget scanner for the zar-coop mod. One static exe, no runtime DLLs, no dependencies besides hde/ (MinHook's length decoder, BSD).
//   retarget <exe> [--inventory f] [--out dir] [--label L] [--spans] [--quiet]     scan an exe against the inventory, write report + gameaddr.generated.h
//   retarget --derive <seeds.txt> <exe> --out <inventory.ini> [--label L]           (re)generate the inventory (locator recipes) from the seeds, on a known-good exe
//   retarget --dump <exe> fn <rva> | xref <rva> | loc <proc> | strfn <text> | eval "<expr>" | stats   (debug helpers)
// Build:  x86_64-w64-mingw32-clang -O2 -static -o retarget.exe retarget.c hde/hde64.c
#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <stdarg.h>
#include <direct.h>

typedef uint64_t u64; typedef uint32_t u32; typedef uint8_t u8; typedef int64_t i64;

#define TOOL_VERSION "1.0"
// ============================================================================ PE
typedef struct { char name[9]; u32 va, vsize, raw, rawsize, chr; } Sec;
typedef struct { u32 b, e; int chained; } Fn;
typedef struct { char dll[64], name[160]; u32 slot; } Imp;
static u8 *D; static size_t DN; static u64 IMGBASE; static Sec SEC[32]; static int NSEC;
static Fn *FN; static int NFN; static Imp *IMP; static int NIMP; static u32 TB, TE;
static u8 *IL, *MK;            // per .text byte: instruction length at instruction starts; 1 = byte is a displacement / relative byte
static u32 *XR_AT, *XR_TG, *XT_AT, *XT_TG; static int NXR;     // RIP-relative references (instr rva, target), by address and by target
static u32 *CL_AT, *CL_TG; static int NCL;                      // E8 calls (by address)
static int DESYNC, DECODED; static u32 UNCOVERED;
static char EXEPATH[512];

static void die(const char *f, ...) { va_list a; va_start(a, f); fprintf(stderr, "retarget: "); vfprintf(stderr, f, a); fprintf(stderr, "\n"); va_end(a); exit(9); }
static u8 *ptr_(u32 rva, u32 n) {
    for (int i = 0; i < NSEC; i++) { Sec *s = &SEC[i]; if (rva >= s->va && (u64)rva + n <= (u64)s->va + s->rawsize && s->va + s->rawsize >= s->va) { u64 o = (u64)s->raw + (rva - s->va); if (o + n <= DN) return D + o; } }
    return NULL;
}
static int rd32(u32 rva, u32 *v) { u8 *p = ptr_(rva, 4); if (!p) return 0; memcpy(v, p, 4); return 1; }
static int rd64(u32 rva, u64 *v) { u8 *p = ptr_(rva, 8); if (!p) return 0; memcpy(v, p, 8); return 1; }
static int cmpfn(const void *a, const void *b) { u32 x = ((Fn *)a)->b, y = ((Fn *)b)->b; return x < y ? -1 : x > y; }
static int in_text(u32 rva) { return rva >= TB && rva < TE; }
static int fn_of(u32 rva) { int lo = 0, hi = NFN - 1, r = -1; while (lo <= hi) { int m = (lo + hi) / 2; if (FN[m].b <= rva) { r = m; lo = m + 1; } else hi = m - 1; } return (r >= 0 && rva < FN[r].e) ? r : -1; }

static void sha256(const u8 *d, size_t n, char *hex) {
    static const u32 K[64] = { 0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
    u32 h[8] = { 0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19 };
    size_t total = n + 1 + 8; size_t padn = (64 - total % 64) % 64; size_t L = total + padn; u8 *m = (u8 *)calloc(1, L);
    memcpy(m, d, n); m[n] = 0x80; u64 bits = (u64)n * 8; for (int i = 0; i < 8; i++) m[L - 1 - i] = (u8)(bits >> (8 * i));
#define ROR(x, k) (((x) >> (k)) | ((x) << (32 - (k))))
    for (size_t o = 0; o < L; o += 64) {
        u32 w[64]; for (int i = 0; i < 16; i++) w[i] = (u32)m[o + 4 * i] << 24 | m[o + 4 * i + 1] << 16 | m[o + 4 * i + 2] << 8 | m[o + 4 * i + 3];
        for (int i = 16; i < 64; i++) { u32 s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3), s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10); w[i] = w[i - 16] + s0 + w[i - 7] + s1; }
        u32 a = h[0], b = h[1], c = h[2], d_ = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; i++) { u32 S1 = ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25), ch = (e & f) ^ (~e & g), t1 = hh + S1 + ch + K[i] + w[i], S0 = ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22), mj = (a & b) ^ (a & c) ^ (b & c), t2 = S0 + mj;
            hh = g; g = f; f = e; e = d_ + t1; d_ = c; c = b; b = a; a = t1 + t2; }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d_; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    free(m); for (int i = 0; i < 8; i++) sprintf(hex + 8 * i, "%08X", h[i]);
}
static u64 fnv64(const u8 *p, size_t n) { u64 h = 14695981039346656037ULL; for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; } return h; }

static void load_pe(const char *path) {
    FILE *f = fopen(path, "rb"); if (!f) die("cannot open %s", path);
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET); D = (u8 *)malloc(n + 64); DN = (size_t)n; if (fread(D, 1, n, f) != (size_t)n) die("read failed"); fclose(f); memset(D + n, 0, 64);
    snprintf(EXEPATH, sizeof EXEPATH, "%s", path);
    if (n < 0x200 || D[0] != 'M' || D[1] != 'Z') die("not a PE file");
    u32 pe; memcpy(&pe, D + 0x3C, 4); if (pe + 0x108 > DN || memcmp(D + pe, "PE\0\0", 4)) die("bad PE signature");
    u8 *c = D + pe + 4; unsigned machine = c[0] | c[1] << 8; if (machine != 0x8664) die("not x64");
    int ns = c[2] | c[3] << 8; unsigned soh = c[16] | c[17] << 8; u8 *oh = c + 20; if ((oh[0] | oh[1] << 8) != 0x20B) die("not PE32+");
    memcpy(&IMGBASE, oh + 24, 8);
    u32 impdir = 0, expdir = 0, expsz = 0; memcpy(&impdir, oh + 112 + 8, 4); memcpy(&expdir, oh + 112 + 24, 4); memcpy(&expsz, oh + 112 + 28, 4);
    u8 *st = oh + soh; NSEC = ns > 32 ? 32 : ns;
    for (int i = 0; i < NSEC; i++) { u8 *s = st + 40 * i; memcpy(SEC[i].name, s, 8); SEC[i].name[8] = 0; memcpy(&SEC[i].vsize, s + 8, 4); memcpy(&SEC[i].va, s + 12, 4); memcpy(&SEC[i].rawsize, s + 16, 4); memcpy(&SEC[i].raw, s + 20, 4); memcpy(&SEC[i].chr, s + 36, 4);
        if (SEC[i].rawsize > SEC[i].vsize && SEC[i].vsize) SEC[i].rawsize = SEC[i].vsize; if ((u64)SEC[i].raw + SEC[i].rawsize > DN) SEC[i].rawsize = (u32)(DN > SEC[i].raw ? DN - SEC[i].raw : 0); }
    TB = TE = 0; for (int i = 0; i < NSEC; i++) if (SEC[i].chr & 0x20000000) { TB = SEC[i].va; TE = SEC[i].va + SEC[i].rawsize; break; }
    if (!TE) die("no executable section");
    // .pdata
    u32 pd = 0, pn = 0; memcpy(&pd, oh + 112 + 24, 4); memcpy(&pn, oh + 112 + 28, 4);
    u8 *pp = ptr_(pd, pn); NFN = 0; FN = (Fn *)calloc(pn / 12 + 1, sizeof(Fn));
    if (pp) for (u32 i = 0; i + 12 <= pn; i += 12) { u32 b, e, u; memcpy(&b, pp + i, 4); memcpy(&e, pp + i + 4, 4); memcpy(&u, pp + i + 8, 4); if (!b || e <= b) continue; u8 *ui = ptr_(u & ~1u, 1); FN[NFN].b = b; FN[NFN].e = e; FN[NFN].chained = ui ? ((ui[0] >> 3) & 4) != 0 : 0; NFN++; }
    qsort(FN, NFN, sizeof(Fn), cmpfn);
    // imports
    NIMP = 0; IMP = (Imp *)calloc(8192, sizeof(Imp));
    if (impdir) for (u32 d = impdir;; d += 20) {
        u8 *id = ptr_(d, 20); if (!id) break; u32 oft, nm, ft; memcpy(&oft, id, 4); memcpy(&nm, id + 12, 4); memcpy(&ft, id + 16, 4); if (!nm && !ft) break;
        char dll[64] = ""; u8 *dn = ptr_(nm, 1); if (dn) snprintf(dll, sizeof dll, "%.60s", (char *)dn);
        u32 th = oft ? oft : ft;
        for (u32 i = 0;; i++) { u64 e; if (!rd64(th + 8 * i, &e) || !e) break; if (NIMP >= 8192) break; Imp *im = &IMP[NIMP]; snprintf(im->dll, sizeof im->dll, "%s", dll); im->slot = ft + 8 * i;
            if (e >> 63) snprintf(im->name, sizeof im->name, "#%u", (unsigned)(e & 0xFFFF)); else { u8 *nb = ptr_((u32)e + 2, 1); snprintf(im->name, sizeof im->name, "%.150s", nb ? (char *)nb : "?"); } NIMP++; }
    }
}

// ---- instruction index
typedef struct { u32 t, a; } P;
// ---- x86-64 length decoder (own table; MinHook's hde64 does not know SSE4 / VEX / ud2 / tzcnt prefixes, which this game uses)
typedef struct { int len, rip, relsz, call, ok; } Ins;      // rip = offset of a RIP-relative disp32 (or -1); relsz = size of a relative branch operand at the end (0/1/4)
static int decode(const u8 *p, Ins *o) {
    int n = 0, p66 = 0, p67 = 0, rexw = 0; o->rip = -1; o->relsz = 0; o->call = 0; o->ok = 1;
    for (;; n++) { u8 b = p[n]; if (b == 0x66) p66 = 1; else if (b == 0x67) p67 = 1; else if (b == 0xF0 || b == 0xF2 || b == 0xF3 || b == 0x2E || b == 0x36 || b == 0x3E || b == 0x26 || b == 0x64 || b == 0x65) {} else break; if (n > 14) { o->ok = 0; o->len = 1; return 0; } }
    if ((p[n] & 0xF0) == 0x40) { rexw = (p[n] & 8) != 0; n++; }
    u8 op = p[n++]; int modrm = 0, imm = 0, rel = 0, immz = p66 ? 2 : 4, special_f6 = 0;
    if (op == 0x0F) { u8 o2 = p[n++];
        if (o2 == 0x38) { n++; modrm = 1; } else if (o2 == 0x3A) { n++; modrm = 1; imm = 1; }
        else if (o2 >= 0x80 && o2 <= 0x8F) { rel = 4; }
        else if (o2 == 0x05 || o2 == 0x06 || o2 == 0x07 || o2 == 0x08 || o2 == 0x09 || o2 == 0x0B || o2 == 0x0E || (o2 >= 0x30 && o2 <= 0x37) || o2 == 0x77 || o2 == 0xA0 || o2 == 0xA1 || o2 == 0xA2 || o2 == 0xA8 || o2 == 0xA9 || o2 == 0xAA || (o2 >= 0xC8 && o2 <= 0xCF)) {}
        else { modrm = 1; if ((o2 >= 0x70 && o2 <= 0x73) || o2 == 0xA4 || o2 == 0xAC || o2 == 0xBA || o2 == 0xC2 || o2 == 0xC4 || o2 == 0xC5 || o2 == 0xC6) imm = 1; }
    } else if (op == 0xC5 || op == 0xC4 || op == 0x62) {
        int map = 1; if (op == 0xC5) n += 1; else if (op == 0xC4) { map = p[n] & 0x1F; n += 2; } else { map = p[n] & 7; n += 3; }
        u8 o2 = p[n++]; modrm = 1; if (map == 3 || (map == 1 && ((o2 >= 0x70 && o2 <= 0x73) || o2 == 0xC2 || o2 == 0xC4 || o2 == 0xC5 || o2 == 0xC6))) imm = 1;
    } else if (op < 0x40) { int lo = op & 7; if (lo < 4) modrm = 1; else if (lo == 4) imm = 1; else if (lo == 5) imm = immz; }
    else if (op == 0x63) modrm = 1; else if (op == 0x68) imm = immz; else if (op == 0x69) { modrm = 1; imm = immz; } else if (op == 0x6A) imm = 1; else if (op == 0x6B) { modrm = 1; imm = 1; }
    else if (op >= 0x70 && op <= 0x7F) rel = 1;
    else if (op == 0x80 || op == 0x82 || op == 0x83) { modrm = 1; imm = 1; } else if (op == 0x81) { modrm = 1; imm = immz; }
    else if (op >= 0x84 && op <= 0x8F) modrm = 1;
    else if (op >= 0xA0 && op <= 0xA3) n += p67 ? 4 : 8; else if (op == 0xA8) imm = 1; else if (op == 0xA9) imm = immz;
    else if (op >= 0xB0 && op <= 0xB7) imm = 1; else if (op >= 0xB8 && op <= 0xBF) imm = rexw ? 8 : immz;
    else if (op == 0xC0 || op == 0xC1 || op == 0xC6) { modrm = 1; imm = 1; } else if (op == 0xC7) { modrm = 1; imm = immz; }
    else if (op == 0xC2 || op == 0xCA) imm = 2; else if (op == 0xC8) imm = 3; else if (op == 0xCD) imm = 1;
    else if (op >= 0xD0 && op <= 0xD3) modrm = 1; else if (op >= 0xD8 && op <= 0xDF) modrm = 1;
    else if (op >= 0xE0 && op <= 0xE3) rel = 1; else if (op >= 0xE4 && op <= 0xE7) imm = 1; else if (op == 0xE8) { rel = 4; o->call = 1; } else if (op == 0xE9) rel = 4; else if (op == 0xEB) rel = 1;
    else if (op == 0xF6 || op == 0xF7) { modrm = 1; special_f6 = op == 0xF6 ? 1 : 2; } else if (op == 0xFE || op == 0xFF) modrm = 1;
    if (modrm) { u8 m = p[n++]; int mod = m >> 6, rm = m & 7;
        if (mod != 3) { if (rm == 4) { u8 sib = p[n++]; if (mod == 0 && (sib & 7) == 5) n += 4; } else if (mod == 0 && rm == 5) { o->rip = n; n += 4; } if (mod == 1) n += 1; else if (mod == 2) n += 4; }
        if (special_f6 && ((m >> 3) & 7) < 2) imm = special_f6 == 1 ? 1 : immz; }
    n += imm; if (rel) { n += rel; o->relsz = rel; } o->len = n; if (n > 15) o->ok = 0; return o->ok;
}
static int cmp_xr(const void *x, const void *y) { const P *a = (const P *)x, *b = (const P *)y; return a->t < b->t ? -1 : a->t > b->t ? 1 : a->a < b->a ? -1 : a->a > b->a; }
static int NSYNTH;
static int is_term_at(u32 p) { u8 *q = ptr_(p, 16); if (!q) return 0; int i = 0; while (i < 6 && (q[i] == 0x66 || q[i] == 0x2E || q[i] == 0x3E || q[i] == 0xF2 || q[i] == 0xF3)) i++; if ((q[i] & 0xF0) == 0x40) i++; u8 o = q[i]; if (o == 0xC3 || o == 0xC2 || o == 0xE9 || o == 0xEB) return 1; if (o == 0x0F && q[i + 1] == 0x0B) return 1; if (o == 0xFF && (((q[i + 1] >> 3) & 7) == 4 || ((q[i + 1] >> 3) & 7) == 5)) return 1; return 0; }
static int is_nop_at(u32 p) { u8 *q = ptr_(p, 16); if (!q) return 0; int i = 0; while (i < 6 && (q[i] == 0x66 || q[i] == 0x2E)) i++; return q[i] == 0x90 || (q[i] == 0x0F && q[i + 1] == 0x1F); }
static void add_gap_functions(void) {     // code without .pdata (leaf routines): split the gaps at int3 padding into synthetic functions
    int cap = NFN + 8192; FN = (Fn *)realloc(FN, cap * sizeof(Fn)); int n0 = NFN; u32 cur = TB;
    for (int i = 0; i <= n0; i++) { u32 gb = cur, ge = i < n0 ? FN[i].b : TE; if (ge > TE) ge = TE;
        if (ge > gb) { u32 p = gb;
            while (p < ge) { for (;;) { while (p < ge && *ptr_(p, 1) == 0xCC) p++; if (p < ge && is_nop_at(p)) { Ins h; decode(ptr_(p, 16), &h); p += h.len; continue; } break; } if (p >= ge) break; u32 s = p, last = p; int ok = 1;
                while (p < ge) { if (*ptr_(p, 1) == 0xCC) break; Ins h; u8 *q = ptr_(p, 16); if (!q) { ok = 0; break; } decode(q, &h); if (!h.ok || p + h.len > ge) { ok = 0; break; } p += h.len; if (!is_nop_at(p - h.len)) last = p; }
                if (!ok) { while (p < ge && *ptr_(p, 1) != 0xCC) p++; last = p; }
                if (last > s + 3 && NFN < cap) { FN[NFN].b = s; FN[NFN].e = last; FN[NFN].chained = 2; NFN++; NSYNTH++; } } }
        if (i < n0 && FN[i].e > cur) cur = FN[i].e; }
    qsort(FN, NFN, sizeof(Fn), cmpfn);
}
static int cmp_u32(const void *a, const void *b) { u32 x = *(const u32 *)a, y = *(const u32 *)b; return x < y ? -1 : x > y; }
static void refine_synth(void) {       // split synthetic functions after "terminator + nop padding" when the next address is a call target / address-taken (loop-alignment nops stay inside the function)
    int cap = NXR + NCL + 600000; u32 *T = (u32 *)malloc(cap * 4); int nt = 0;
    for (int i = 0; i < NCL; i++) T[nt++] = CL_TG[i]; for (int i = 0; i < NXR; i++) if (in_text(XR_TG[i]) && nt < cap) T[nt++] = XR_TG[i];
    for (int si = 0; si < NSEC; si++) { Sec *s = &SEC[si]; if (s->chr & 0x20000000) continue; for (u32 o = 0; o + 8 <= s->rawsize && nt < cap; o += 8) { u64 q; memcpy(&q, D + s->raw + o, 8); if (q >= IMGBASE + TB && q < IMGBASE + TE) T[nt++] = (u32)(q - IMGBASE); } }
    qsort(T, nt, 4, cmp_u32); int fcap = NFN + 4096; FN = (Fn *)realloc(FN, fcap * sizeof(Fn));
    for (int i = 0; i < NFN; i++) { if (FN[i].chained != 2) continue; u32 e = FN[i].e, p = FN[i].b;
        while (p < e) { int l = IL[p - TB]; if (!l) break; int term = is_term_at(p); u32 nx = p + l;
            if (term && nx < e && is_nop_at(nx)) { u32 q = nx; while (q < e && is_nop_at(q)) q += IL[q - TB]; if (q < e && bsearch(&q, T, nt, 4, cmp_u32) && NFN < fcap) { FN[NFN].b = q; FN[NFN].e = e; FN[NFN].chained = 2; NFN++; FN[i].e = nx; break; } }
            p = nx; } }
    qsort(FN, NFN, sizeof(Fn), cmpfn); free(T);
}static void build_index(void) {
    u32 tn = TE - TB; IL = (u8 *)calloc(tn, 1); MK = (u8 *)calloc(tn, 1); add_gap_functions();
    u32 cap = 1 << 20; XR_AT = (u32 *)malloc(cap * 4); XR_TG = (u32 *)malloc(cap * 4); NXR = 0; u32 ccap = 1 << 18; CL_AT = (u32 *)malloc(ccap * 4); CL_TG = (u32 *)malloc(ccap * 4); NCL = 0;
    u64 cov = 0;
    for (int fi = 0; fi < NFN; fi++) {
        u32 b = FN[fi].b, e = FN[fi].e; if (b < TB || e > TE) continue; u32 p = b; int ok = 1;
        while (p < e) {
            Ins h; u8 *q = ptr_(p, 16); if (!q) { ok = 0; break; }
            decode(q, &h); int n = h.len; if (!h.ok || n == 0 || p + n > e) { ok = 0; break; }
            IL[p - TB] = (u8)n;
            if (h.rip >= 0) { int32_t dsp; memcpy(&dsp, q + h.rip, 4); u32 tg = (u32)((i64)p + n + dsp); for (int k = 0; k < 4; k++) MK[p - TB + h.rip + k] = 1;
                if ((u32)NXR >= cap) { cap *= 2; XR_AT = (u32 *)realloc(XR_AT, cap * 4); XR_TG = (u32 *)realloc(XR_TG, cap * 4); } XR_AT[NXR] = p; XR_TG[NXR] = tg; NXR++; }
            if (h.relsz) { for (int k = 0; k < h.relsz; k++) MK[p - TB + n - h.relsz + k] = 1;
                if (h.call) { int32_t r; memcpy(&r, q + n - 4, 4); if ((u32)NCL >= ccap) { ccap *= 2; CL_AT = (u32 *)realloc(CL_AT, ccap * 4); CL_TG = (u32 *)realloc(CL_TG, ccap * 4); } CL_AT[NCL] = p; CL_TG[NCL] = (u32)((i64)p + n + r); NCL++; } }
            p += n;
        }
        if (!ok || p != e) DESYNC++; else { DECODED++; cov += e - b; }
    }
    refine_synth(); UNCOVERED = (u32)(tn - cov);
    XT_AT = (u32 *)malloc(NXR * 4 + 4); XT_TG = (u32 *)malloc(NXR * 4 + 4);
    P *pp = (P *)malloc(sizeof(P) * (NXR + 1)); for (int i = 0; i < NXR; i++) { pp[i].t = XR_TG[i]; pp[i].a = XR_AT[i]; }
    qsort(pp, NXR, sizeof(P), cmp_xr); for (int i = 0; i < NXR; i++) { XT_TG[i] = pp[i].t; XT_AT[i] = pp[i].a; } free(pp);
}static int xt_lower(u32 t) { int lo = 0, hi = NXR; while (lo < hi) { int m = (lo + hi) / 2; if (XT_TG[m] < t) lo = m + 1; else hi = m; } return lo; }
static int xr_find_at(u32 at) { int lo = 0, hi = NXR - 1; while (lo <= hi) { int m = (lo + hi) / 2; if (XR_AT[m] == at) return m; if (XR_AT[m] < at) lo = m + 1; else hi = m - 1; } return -1; }
static int cl_find_at(u32 at) { int lo = 0, hi = NCL - 1; while (lo <= hi) { int m = (lo + hi) / 2; if (CL_AT[m] == at) return m; if (CL_AT[m] < at) lo = m + 1; else hi = m - 1; } return -1; }
static int ilen(u32 rva) { return in_text(rva) ? IL[rva - TB] : 0; }

// ---- Odin Source_Code_Location table
typedef struct { char proc[96]; char file[80]; u32 rva; int line; } Loc;
static Loc *LOC; static int NLOC;
static int is_ident(const char *s, int n) { if (n < 1) return 0; if (!(isalpha((u8)s[0]) || s[0] == '_')) return 0; for (int i = 0; i < n; i++) if (!(isalnum((u8)s[i]) || s[i] == '_')) return 0; return 1; }
static void build_locs(void) {
    int cap = 8192; LOC = (Loc *)malloc(cap * sizeof(Loc)); NLOC = 0;
    for (int si = 0; si < NSEC; si++) { Sec *s = &SEC[si]; if (s->chr & 0x20000000) continue;
        for (u32 o = 0; o + 40 <= s->rawsize; o += 8) {
            if ((s->va + o) & 7) continue; u8 *p = D + s->raw + o; u64 pp, pl, qp, ql; u32 line, col; memcpy(&pp, p, 8); memcpy(&pl, p + 8, 8); memcpy(&line, p + 16, 4); memcpy(&col, p + 20, 4); memcpy(&qp, p + 24, 8); memcpy(&ql, p + 32, 8);
            if (pl < 6 || pl > 300 || ql < 1 || ql > 90 || line < 1 || line > 200000 || col > 400) continue; if (pp < IMGBASE || qp < IMGBASE) continue;
            u8 *ps = ptr_((u32)(pp - IMGBASE), (u32)pl), *qs = ptr_((u32)(qp - IMGBASE), (u32)ql); if (!ps || !qs) continue;
            if (memcmp(ps + pl - 5, ".odin", 5)) continue; if (!is_ident((char *)qs, (int)ql)) continue;
            if (NLOC >= cap) { cap *= 2; LOC = (Loc *)realloc(LOC, cap * sizeof(Loc)); }
            Loc *l = &LOC[NLOC++]; memcpy(l->proc, qs, ql); l->proc[ql] = 0; const u8 *fs = ps + pl; int k = 0; while (k < (int)pl && fs[-1 - k] != '/' && fs[-1 - k] != '\\') k++; int fl = k > 78 ? 78 : k; memcpy(l->file, fs - k, fl); l->file[fl] = 0; l->rva = s->va + o; l->line = (int)line;
        } }
}

// ============================================================================ sets / patterns
typedef struct { u64 *v; int n, cap; } Set;
static void set_add(Set *s, u64 x) { if (s->n >= s->cap) { s->cap = s->cap ? s->cap * 2 : 8; s->v = (u64 *)realloc(s->v, s->cap * 8); } s->v[s->n++] = x; }
static int cmp64(const void *a, const void *b) { u64 x = *(u64 *)a, y = *(u64 *)b; return x < y ? -1 : x > y; }
static void set_norm(Set *s) { if (s->n < 2) return; qsort(s->v, s->n, 8, cmp64); int k = 1; for (int i = 1; i < s->n; i++) if (s->v[i] != s->v[k - 1]) s->v[k++] = s->v[i]; s->n = k; }
static void set_free(Set *s) { free(s->v); s->v = NULL; s->n = s->cap = 0; }
static int set_has(const Set *s, u64 x) { for (int i = 0; i < s->n; i++) if (s->v[i] == x) return 1; return 0; }

static int hexv(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static int pat_parse(const char *s, u8 *b, u8 *m, int max) {      // "AA ?? BB"; m = 1 for a concrete byte
    int n = 0; while (*s) { while (*s == ' ') s++; if (!*s) break; if (s[0] == '?' && s[1] == '?') { if (n >= max) return -1; b[n] = 0; m[n++] = 0; s += 2; } else { int h = hexv(s[0]), l = hexv(s[1]); if (h < 0 || l < 0 || n >= max) return -1; b[n] = (u8)(h * 16 + l); m[n++] = 1; s += 2; } if (*s && *s != ' ') return -1; }
    return n;
}
static void pat_find(const u8 *b, const u8 *m, int n, u32 lo, u32 hi, Set *out, int limit) {
    if (lo < TB) lo = TB; if (hi > TE) hi = TE; if (n <= 0 || hi < lo + n) return; int f = 0; while (f < n && !m[f]) f++; if (f == n) return;
    u8 *base = ptr_(TB, TE - TB); if (!base) return; u8 *p = base + (lo - TB), *end = base + (hi - TB) - n + 1;
    while (p < end) { u8 *q = (u8 *)memchr(p + f, b[f], (size_t)(end - p)); if (!q) break; u8 *s = q - f; if (s < p) { p = q + 1; continue; } int ok = 1; for (int i = 0; i < n; i++) if (m[i] && s[i] != b[i]) { ok = 0; break; }
        if (ok) { set_add(out, TB + (u32)(s - base)); if (limit && out->n >= limit) return; } p = s + 1; }
}
static void pat_fmt(char *o, size_t cap, u32 s, int n, u32 forced_lo, u32 forced_hi) {   // masked pattern of the reference bytes
    size_t k = 0; o[0] = 0; u8 *p = ptr_(s, n); if (!p) return;
    for (int i = 0; i < n; i++) { int mk = in_text(s + i) && MK[s + i - TB]; if (s + i >= forced_lo && s + i < forced_hi) mk = 1; k += snprintf(o + k, cap - k, "%s%s", i ? " " : "", ""); if (mk) k += snprintf(o + k, cap - k, "??"); else k += snprintf(o + k, cap - k, "%02X", p[i]); }
}

// ============================================================================ inventory
typedef struct Ent {
    char id[72], kind[12], role[16], features[200], files[160], doc[120], note[300], lenstr[16], modsig[300], opts[200], rr[3][1100];
    u64 rva, fnv, mfnv; int size, nr; u64 expect;
    // results
    int state, status; u64 val; int rstat[3]; Set rres[3]; char fail[3][300]; int agree, partial, nuniq;
    int wstat; u64 wfnv, wmfnv; u32 wlen; int review; char sigout[300]; char amb[3][200];
    u32 *sp; int nsp, capsp; u32 mut[3];
} Ent;
typedef struct { char name[64]; char members[2400]; } EnumRef;
static Ent *EN; static int NEN; static EnumRef *ER; static int NER; static char META_SHA[80], META_LABEL[64], META_VER[64];
enum { S_NONE = 0, S_SAME, S_MOVED, S_AMB, S_NF, S_DIS, S_CHANGED };
static const char *SNAME[] = { "?", "FOUND-SAME", "FOUND-MOVED", "AMBIGUOUS", "NOT-FOUND", "DISAGREE", "CHANGED" };
static void setstr(char *d, size_t n, const char *s) { snprintf(d, n, "%s", s); }
static void trim(char *s) { size_t n = strlen(s); while (n && (s[n - 1] == '\r' || s[n - 1] == '\n' || s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0; }
static Ent *find_ent(const char *id) { for (int i = 0; i < NEN; i++) if (!strcmp(EN[i].id, id)) return &EN[i]; return NULL; }
static u64 num(const char *s) { return (u64)strtoull(s, NULL, 0); }
static void load_inventory(const char *path) {
    FILE *f = fopen(path, "rb"); if (!f) die("cannot open inventory %s", path); static char line[8192]; Ent *cur = NULL; EnumRef *ce = NULL; int meta = 0;
    EN = (Ent *)calloc(1024, sizeof(Ent)); ER = (EnumRef *)calloc(64, sizeof(EnumRef)); NEN = NER = 0;
    while (fgets(line, sizeof line, f)) { trim(line); if (!line[0] || line[0] == '#' || line[0] == ';') continue;
        if (line[0] == '[') { char *e = strchr(line, ']'); if (!e) continue; *e = 0; char *id = line + 1; cur = NULL; ce = NULL; meta = 0;
            if (!strcmp(id, "META")) meta = 1; else if (!strncmp(id, "ENUM ", 5)) { ce = &ER[NER++]; setstr(ce->name, sizeof ce->name, id + 5); } else { if (NEN >= 1024) die("too many entries"); cur = &EN[NEN++]; setstr(cur->id, sizeof cur->id, id); cur->nr = 0; }
            continue; }
        char *eq = strchr(line, '='); if (!eq) continue; *eq = 0; char *k = line, *v = eq + 1; trim(k);
        if (meta) { if (!strcmp(k, "exe_sha256")) setstr(META_SHA, sizeof META_SHA, v); else if (!strcmp(k, "label")) setstr(META_LABEL, sizeof META_LABEL, v); else if (!strcmp(k, "game_version")) setstr(META_VER, sizeof META_VER, v); }
        else if (ce) { if (!strcmp(k, "members")) setstr(ce->members, sizeof ce->members, v); }
        else if (cur) { Ent *e = cur;
            if (!strcmp(k, "kind")) setstr(e->kind, sizeof e->kind, v); else if (!strcmp(k, "rva")) e->rva = num(v); else if (!strcmp(k, "len")) setstr(e->lenstr, sizeof e->lenstr, v);
            else if (!strcmp(k, "features")) setstr(e->features, sizeof e->features, v); else if (!strcmp(k, "files")) setstr(e->files, sizeof e->files, v); else if (!strcmp(k, "doc")) setstr(e->doc, sizeof e->doc, v);
            else if (!strcmp(k, "note")) setstr(e->note, sizeof e->note, v); else if (!strcmp(k, "fnv")) e->fnv = num(v); else if (!strcmp(k, "mfnv")) e->mfnv = num(v); else if (!strcmp(k, "size")) e->size = (int)num(v);
            else if (!strcmp(k, "expect")) e->expect = num(v); else if (!strcmp(k, "modsig")) setstr(e->modsig, sizeof e->modsig, v); else if (!strcmp(k, "opts")) setstr(e->opts, sizeof e->opts, v); else if (!strcmp(k, "role")) setstr(e->role, sizeof e->role, v);
            else if (k[0] == 'r' && k[1] >= '1' && k[1] <= '3' && !k[2]) { int i = k[1] - '1'; setstr(e->rr[i], sizeof e->rr[i], v); if (i + 1 > e->nr) e->nr = i + 1; } } }
    fclose(f);
}

// ============================================================================ expression engine
typedef struct Node { int t; char *s; i64 n; struct Node *a[8]; int na; char *src; } Node;   // t: 0 num, 1 str, 2 call, 3 ent
static const char *PS; static char PERR[200];
static void skipws(void) { while (*PS == ' ' || *PS == '\t') PS++; }
static Node *parse_expr(void);
static Node *parse_expr(void) {
    skipws(); Node *n = (Node *)calloc(1, sizeof(Node)); const char *st = PS;
    if (*PS == '"') { PS++; const char *b = PS; while (*PS && *PS != '"') PS++; n->t = 1; n->s = (char *)malloc(PS - b + 1); memcpy(n->s, b, PS - b); n->s[PS - b] = 0; if (*PS == '"') PS++; else setstr(PERR, sizeof PERR, "unterminated string"); }
    else if (*PS == '$') { PS++; const char *b = PS; while (isalnum((u8)*PS) || *PS == '_') PS++; n->t = 3; n->s = (char *)malloc(PS - b + 1); memcpy(n->s, b, PS - b); n->s[PS - b] = 0; }
    else if (isdigit((u8)*PS) || *PS == '-') { char *e; n->t = 0; n->n = (i64)strtoll(PS, &e, 0); if (e == PS) setstr(PERR, sizeof PERR, "bad number"); PS = e; }
    else if (isalpha((u8)*PS)) { const char *b = PS; while (isalnum((u8)*PS) || *PS == '_') PS++; n->t = 2; n->s = (char *)malloc(PS - b + 1); memcpy(n->s, b, PS - b); n->s[PS - b] = 0; skipws();
        if (*PS != '(') setstr(PERR, sizeof PERR, "expected ("); else { PS++; skipws(); if (*PS == ')') PS++; else { for (;;) { if (n->na >= 8) { setstr(PERR, sizeof PERR, "too many args"); break; } n->a[n->na++] = parse_expr(); skipws(); if (*PS == ',') { PS++; continue; } if (*PS == ')') { PS++; break; } setstr(PERR, sizeof PERR, "expected , or )"); break; } } } }
    else setstr(PERR, sizeof PERR, "unexpected character");
    n->src = (char *)malloc(PS - st + 1); memcpy(n->src, st, PS - st); n->src[PS - st] = 0; return n;
}
static char FAIL[320]; static int FAILED;
static u32 *SP; static int NSP, CAPSP;
static void sp_add(u32 lo, u32 hi) { if (NSP + 2 > CAPSP) { CAPSP = CAPSP ? CAPSP * 2 : 64; SP = (u32 *)realloc(SP, CAPSP * 4); } SP[NSP++] = lo; SP[NSP++] = hi; }
static void failn(const char *what, const char *src) { if (!FAILED) { snprintf(FAIL, sizeof FAIL, "step %s returned %s", src, what); FAILED = 1; } }
static int resolve_ent(Ent *e);
static void fn_set(u32 rva, Set *o) { int f = fn_of(rva); if (f >= 0) set_add(o, FN[f].b); }
static void locs_of(const char *name, Set *targets) { for (int i = 0; i < NLOC; i++) if (!strcmp(LOC[i].proc, name)) set_add(targets, LOC[i].rva); }
static void strocc(const char *txt, Set *o) {
    size_t n = strlen(txt); if (!n) return;
    for (int si = 0; si < NSEC; si++) { Sec *s = &SEC[si]; if (s->chr & 0x20000000) continue; u8 *b = D + s->raw; u8 *p = b, *e = b + s->rawsize;
        while (p + n <= e) { u8 *q = (u8 *)memchr(p, txt[0], (size_t)(e - p - n + 1)); if (!q) break; if (!memcmp(q, txt, n)) set_add(o, s->va + (u32)(q - b)); p = q + 1; } }
}
static void refs_to(const Set *targets, Set *instrs) { for (int i = 0; i < targets->n; i++) { u32 t = (u32)targets->v[i]; for (int k = xt_lower(t); k < NXR && XT_TG[k] == t; k++) set_add(instrs, XT_AT[k]); } }
static void funcs_of_instrs(const Set *in, Set *o) { for (int i = 0; i < in->n; i++) fn_set((u32)in->v[i], o); }
static void set_isect(Set *a, const Set *b) { int k = 0; for (int i = 0; i < a->n; i++) if (set_has(b, a->v[i])) a->v[k++] = a->v[i]; a->n = k; }
static Set ev(Node *n);
static Set ev_args_union(Node *n, int from) { Set r = { 0 }; for (int i = from; i < n->na; i++) { Set t = ev(n->a[i]); for (int j = 0; j < t.n; j++) set_add(&r, t.v[j]); set_free(&t); } set_norm(&r); return r; }
static Set ev(Node *n) {
    Set r = { 0 }; if (PERR[0]) return r;
    if (n->t == 0) { set_add(&r, (u64)n->n); return r; }
    if (n->t == 1) return r;
    if (n->t == 3) { Ent *e = find_ent(n->s); if (!e) { failn("unknown entry", n->src); return r; } resolve_ent(e);
        if (e->status == S_SAME || e->status == S_MOVED || (e->status == S_CHANGED && !strcmp(e->kind, "const"))) { set_add(&r, e->val); for (int i = 0; i < e->nsp; i += 2) sp_add(e->sp[i], e->sp[i + 1]); } else { char b[120]; snprintf(b, sizeof b, "nothing: dependency %s is %s", n->s, SNAME[e->status]); failn(b, n->src); } return r; }
    const char *f = n->s;
#define ARGS(k) if (n->na < (k)) { failn("an error (missing argument)", n->src); return r; }
    if (!strcmp(f, "sig") || !strcmp(f, "in")) {
        int isin = f[0] == 'i'; ARGS(isin ? 2 : 1); Node *pn = n->a[isin ? 1 : 0]; if (pn->t != 1) { failn("an error (pattern must be a string)", n->src); return r; }
        u8 b[160], m[160]; int pl = pat_parse(pn->s, b, m, 160); if (pl <= 0) { failn("an error (bad pattern)", n->src); return r; }
        if (!isin) { pat_find(b, m, pl, TB, TE, &r, 0); for (int i = 0; i < r.n && i < 64; i++) sp_add((u32)r.v[i], (u32)r.v[i] + pl); }
        else { Set e = ev(n->a[0]); for (int i = 0; i < e.n; i++) { int fi = fn_of((u32)e.v[i]); if (fi < 0) continue; pat_find(b, m, pl, FN[fi].b, FN[fi].e, &r, 0); } set_free(&e); for (int i = 0; i < r.n && i < 64; i++) sp_add((u32)r.v[i], (u32)r.v[i] + pl); }
        set_norm(&r); if (!r.n) failn("0 candidates", n->src); return r; }
    if (!strcmp(f, "fn")) { ARGS(1); Set e = ev(n->a[0]); for (int i = 0; i < e.n; i++) fn_set((u32)e.v[i], &r); set_free(&e); set_norm(&r); if (!r.n) failn("0 candidates (not inside a function)", n->src); return r; }
    if (!strcmp(f, "locfn") || !strcmp(f, "strfn")) {
        ARGS(1); int isloc = f[0] == 'l'; int first = 1;
        for (int i = 0; i < n->na; i++) { if (n->a[i]->t != 1) continue; Set tg = { 0 }, ins = { 0 }, fs = { 0 }; if (isloc) locs_of(n->a[i]->s, &tg); else strocc(n->a[i]->s, &tg); set_norm(&tg); refs_to(&tg, &ins); funcs_of_instrs(&ins, &fs); set_norm(&fs);
            if (first) { r = fs; first = 0; } else { set_isect(&r, &fs); set_free(&fs); } set_free(&tg); set_free(&ins); }
        if (!r.n) failn("0 candidates (no function references all of the anchors)", n->src); return r; }
    if (!strcmp(f, "locref") || !strcmp(f, "strref")) { ARGS(1); Set tg = { 0 }; if (f[0] == 'l') locs_of(n->a[0]->s, &tg); else strocc(n->a[0]->s, &tg); set_norm(&tg); refs_to(&tg, &r); set_free(&tg); set_norm(&r); if (!r.n) failn("0 candidates", n->src); return r; }
    if (!strcmp(f, "str")) { ARGS(1); strocc(n->a[0]->s, &r); set_norm(&r); if (!r.n) failn("0 candidates (string not present)", n->src); return r; }
    if (!strcmp(f, "ref")) { ARGS(1); Set e = ev(n->a[0]); refs_to(&e, &r); set_free(&e); set_norm(&r); if (!r.n) failn("0 candidates (no code reference)", n->src); return r; }
    if (!strcmp(f, "ripat")) { ARGS(1); Set e = ev(n->a[0]); for (int i = 0; i < e.n; i++) { int k = xr_find_at((u32)e.v[i]); if (k >= 0) set_add(&r, XR_TG[k]); } set_free(&e); set_norm(&r); if (!r.n) failn("0 candidates (no RIP-relative operand at that address)", n->src); return r; }
    if (!strcmp(f, "callat")) { ARGS(1); Set e = ev(n->a[0]); for (int i = 0; i < e.n; i++) { int k = cl_find_at((u32)e.v[i]); if (k >= 0) set_add(&r, CL_TG[k]); } set_free(&e); set_norm(&r); if (!r.n) failn("0 candidates (no call at that address)", n->src); return r; }
    if (!strcmp(f, "callsto")) { ARGS(1); Set e = ev(n->a[0]); for (int k = 0; k < NCL; k++) if (set_has(&e, CL_TG[k])) set_add(&r, CL_AT[k]); set_free(&e); set_norm(&r); if (!r.n) failn("0 candidates", n->src); return r; }
    if (!strcmp(f, "callsin")) { ARGS(2); Set fs = ev(n->a[0]), tg = ev(n->a[1]); for (int k = 0; k < NCL; k++) if (set_has(&tg, CL_TG[k])) { int fi = fn_of(CL_AT[k]); if (fi >= 0 && set_has(&fs, FN[fi].b)) set_add(&r, CL_AT[k]); } set_free(&fs); set_free(&tg); set_norm(&r); if (!r.n) failn("0 candidates", n->src); return r; }
    if (!strcmp(f, "nth")) { ARGS(2); Set e = ev(n->a[0]); i64 k = n->a[1]->n; set_norm(&e); if (k >= 0 && k < e.n) set_add(&r, e.v[k]); else if (!FAILED) { char b[80]; snprintf(b, sizeof b, "0 candidates (only %d elements, wanted #%lld)", e.n, (long long)k); failn(b, n->src); } set_free(&e); return r; }
    if (!strcmp(f, "retaddr")) { ARGS(1); Set e = ev(n->a[0]); for (int i = 0; i < e.n; i++) { int l = ilen((u32)e.v[i]); if (l) set_add(&r, e.v[i] + l); } set_free(&e); set_norm(&r); if (!r.n) failn("0 candidates (not an instruction start)", n->src); return r; }
    if (!strcmp(f, "add")) { ARGS(2); Set e = ev(n->a[0]); for (int i = 0; i < e.n; i++) set_add(&r, (u64)((i64)e.v[i] + n->a[1]->n)); set_free(&e); return r; }
    if (!strcmp(f, "ptrto")) { ARGS(1); Set e = ev(n->a[0]); for (int si = 0; si < NSEC; si++) { Sec *s = &SEC[si]; if (s->chr & 0x20000000) continue; for (u32 o = 0; o + 8 <= s->rawsize; o += 8) { if ((s->va + o) & 7) continue; u64 q; memcpy(&q, D + s->raw + o, 8); if (q >= IMGBASE && q - IMGBASE < 0x10000000 && set_has(&e, q - IMGBASE)) set_add(&r, s->va + o); } } set_free(&e); set_norm(&r); if (!r.n) failn("0 candidates (no pointer to it)", n->src); return r; }
    if (!strcmp(f, "import")) { ARGS(1); const char *nm = n->a[n->na - 1]->s; const char *dl = n->na > 1 ? n->a[0]->s : NULL; for (int i = 0; i < NIMP; i++) if (!strcmp(IMP[i].name, nm) && (!dl || !_stricmp(IMP[i].dll, dl))) set_add(&r, IMP[i].slot); set_norm(&r); if (!r.n) failn("0 candidates (not imported)", n->src); return r; }
    if (!strcmp(f, "imm")) { ARGS(3); Set e = ev(n->a[0]); int sz = (int)n->a[2]->n; for (int i = 0; i < e.n; i++) { u32 a = (u32)((i64)e.v[i] + n->a[1]->n); u8 *p = ptr_(a, sz); u64 v = 0; if (p && sz >= 1 && sz <= 8) { memcpy(&v, p, sz); set_add(&r, v); } } set_free(&e); set_norm(&r); if (!r.n) failn("0 candidates (unreadable)", n->src); return r; }
    if (!strcmp(f, "isect")) { ARGS(2); r = ev(n->a[0]); for (int i = 1; i < n->na; i++) { Set t = ev(n->a[i]); set_isect(&r, &t); set_free(&t); } if (!r.n) failn("0 candidates (empty intersection)", n->src); return r; }
    if (!strcmp(f, "union")) { r = ev_args_union(n, 0); if (!r.n) failn("0 candidates", n->src); return r; }
    { char b[100]; snprintf(b, sizeof b, "an error (unknown function '%s')", f); failn(b, n->src); }
    return r;
}
static Set eval_text(const char *txt) { PS = txt; PERR[0] = 0; Node *n = parse_expr(); skipws(); Set r = { 0 }; if (PERR[0] || *PS) { if (!FAILED) { snprintf(FAIL, sizeof FAIL, "recipe syntax error: %s", PERR[0] ? PERR : "trailing text"); FAILED = 1; } return r; } return ev(n); }

// ---- entry resolution
static void emit_u(char *o, size_t cap, const Set *s) { size_t k = 0; o[0] = 0; for (int i = 0; i < s->n && i < 6; i++) k += snprintf(o + k, cap - k, "%s0x%llX", i ? "," : "", (unsigned long long)s->v[i]); if (s->n > 6) snprintf(o + k, cap - k, ",...(%d)", s->n); }
static u32 first_unmasked(const char *txt) {      // for mutation tests: file rva of an unmasked byte of the deepest sig() step of the recipe, evaluated right now
    (void)txt; return 0; }
static int opt_get(const char *opts, const char *key, char *out, size_t cap);
static int cmp_pair(const void *a, const void *b) { const u32 *x = (const u32 *)a, *y = (const u32 *)b; return x[0] != y[0] ? (x[0] < y[0] ? -1 : 1) : x[1] < y[1] ? -1 : x[1] > y[1]; }
static u64 foot_hash(u32 fb, u32 fe, const u32 *bases, const int *sizes, int nb, int *count) {      // which byte offsets of each block the routine touches (RIP-relative targets inside [base, base+size))
    u32 *pr = (u32 *)malloc(sizeof(u32) * 2 * (NXR + 1)); int np = 0;
    for (int k = 0; k < NXR; k++) if (XR_AT[k] >= fb && XR_AT[k] < fe) for (int b = 0; b < nb; b++) if (XR_TG[k] >= bases[b] && XR_TG[k] < bases[b] + (u32)sizes[b]) { pr[2 * np] = (u32)b; pr[2 * np + 1] = XR_TG[k] - bases[b]; np++; }
    qsort(pr, np, 8, cmp_pair); int n = 0; for (int i = 0; i < np; i++) if (!i || pr[2 * i] != pr[2 * (i - 1)] || pr[2 * i + 1] != pr[2 * (i - 1) + 1]) { pr[2 * n] = pr[2 * i]; pr[2 * n + 1] = pr[2 * i + 1]; n++; }
    u64 h = fnv64((u8 *)pr, (size_t)n * 8); free(pr); if (count) *count = n; return h;
}
static int resolve_foot(Ent *e) {
    char fnid[80] = "", bl[600] = ""; opt_get(e->opts, "fn", fnid, sizeof fnid); opt_get(e->opts, "blocks", bl, sizeof bl); Ent *fe = find_ent(fnid); if (!fe) { setstr(e->fail[0], sizeof e->fail[0], "footprint: unknown function entry"); return S_NF; }
    resolve_ent(fe); if (!(fe->status == S_SAME || fe->status == S_MOVED)) { snprintf(e->fail[0], sizeof e->fail[0], "footprint: function %s is %s", fnid, SNAME[fe->status]); return S_NF; }
    u32 bases[16]; int sizes[16], nb = 0; char *sv = NULL; for (char *t = strtok_s(bl, ",", &sv); t && nb < 16; t = strtok_s(NULL, ",", &sv)) { char *co = strchr(t, ':'); if (!co) continue; *co = 0; Ent *be = find_ent(t); if (!be) return S_NF; resolve_ent(be); if (!(be->status == S_SAME || be->status == S_MOVED)) { snprintf(e->fail[0], sizeof e->fail[0], "footprint: block %s is %s", t, SNAME[be->status]); return S_NF; } bases[nb] = (u32)be->val; sizes[nb++] = atoi(co + 1); }
    int fi = fn_of((u32)fe->val); if (fi < 0) return S_NF; int cnt = 0; e->val = foot_hash(FN[fi].b, FN[fi].e, bases, sizes, nb, &cnt); e->size = cnt; sp_add(FN[fi].b, FN[fi].e); return e->val == e->expect ? S_SAME : S_CHANGED;
}
static int resolve_ent(Ent *e) {
    if (e->state == 0 && !strcmp(e->kind, "fixed")) { e->val = e->expect; e->status = S_SAME; e->state = 2; return e->status; }
    if (e->state == 0 && !strcmp(e->kind, "foot")) { e->state = 1; NSP = 0; e->status = resolve_foot(e); e->sp = (u32 *)malloc((NSP + 2) * 4); memcpy(e->sp, SP, NSP * 4); e->nsp = NSP; e->state = 2; return e->status; }
    if (e->state == 2) return e->status; if (e->state == 1) { e->status = S_NF; setstr(e->fail[0], sizeof e->fail[0], "dependency cycle"); return e->status; } e->state = 1;
    NSP = 0; int nuniq = 0; u64 uv[3]; int ur[3];
    for (int i = 0; i < e->nr; i++) {
        FAILED = 0; FAIL[0] = 0; int sp0 = NSP; Set s = eval_text(e->rr[i]); set_norm(&s); e->rres[i] = s;
        if (s.n == 1) { e->rstat[i] = 1; uv[nuniq] = s.v[0]; ur[nuniq++] = i; } else if (s.n > 1) { e->rstat[i] = 2; emit_u(e->amb[i], sizeof e->amb[i], &s); } else { e->rstat[i] = 0; setstr(e->fail[i], sizeof e->fail[i], FAIL[0] ? FAIL : "no result"); }
        (void)sp0; }
    e->nuniq = nuniq; int namb = 0, nnf = 0; for (int i = 0; i < e->nr; i++) { if (e->rstat[i] == 2) namb++; if (e->rstat[i] == 0) nnf++; }
    e->sp = (u32 *)malloc((NSP + 2) * 4); memcpy(e->sp, SP, NSP * 4); e->nsp = NSP;
    int iskc = !strcmp(e->kind, "const");
    if (e->nr == 0) e->status = S_NF;
    else if (namb) e->status = S_AMB;
    else if (nuniq == 0) e->status = S_NF;
    else { int dis = 0; for (int i = 1; i < nuniq; i++) if (uv[i] != uv[0]) dis = 1; if (dis) e->status = S_DIS; else { e->val = uv[0]; e->status = iskc ? (e->val == e->expect ? S_SAME : S_CHANGED) : (e->val == e->rva ? S_SAME : S_MOVED); } }
    e->agree = nuniq >= 2 && e->status != S_DIS; e->partial = (e->status == S_SAME || e->status == S_MOVED || e->status == S_CHANGED) && nuniq < e->nr;
    // windows: hash the new bytes
    if (!strcmp(e->kind, "window") && (e->status == S_SAME || e->status == S_MOVED)) {
        u32 len = (u32)num(e->lenstr[0] && strcmp(e->lenstr, "fn") ? e->lenstr : "0"); if (!strcmp(e->lenstr, "fn")) { int fi = fn_of((u32)e->val); len = fi >= 0 && FN[fi].b == (u32)e->val ? FN[fi].e - FN[fi].b : 0; }
        e->wlen = len; u8 *p = ptr_((u32)e->val, len); if (!p || !len) { e->wstat = 3; e->status = S_NF; setstr(e->fail[0], sizeof e->fail[0], "window bytes not readable"); }
        else { e->wfnv = fnv64(p, len); u8 *t = (u8 *)malloc(len); memcpy(t, p, len); for (u32 i = 0; i < len; i++) if (in_text((u32)e->val + i) && MK[(u32)e->val + i - TB]) t[i] = 0; e->wmfnv = fnv64(t, len); free(t);
            e->wstat = e->wfnv == e->fnv ? 0 : (e->wmfnv == e->mfnv ? 1 : 2); if (e->wstat == 2) e->review = 1; sp_add((u32)e->val, (u32)e->val + len); free(e->sp); e->sp = (u32 *)malloc((NSP + 2) * 4); memcpy(e->sp, SP, NSP * 4); e->nsp = NSP; }
    }
    // mod-side signature template (the exact byte string the mod scans for)
    if (e->modsig[0] && (e->status == S_SAME || e->status == S_MOVED)) {
        u8 b[160], m[160]; int n = pat_parse(e->modsig, b, m, 160); u8 *p = ptr_((u32)e->val, n); char *o = e->sigout; size_t k = 0; o[0] = 0;
        if (p && n > 0) { for (int i = 0; i < n; i++) { if (i) o[k++] = ' '; if (m[i]) k += sprintf(o + k, "%02X", p[i]); else k += sprintf(o + k, "??"); } o[k] = 0;
            Set cnt = { 0 }; u8 bb[160], mm[160]; int nn = pat_parse(e->sigout, bb, mm, 160); pat_find(bb, mm, nn, TB, TE, &cnt, 0); if (!(cnt.n == 1 && cnt.v[0] == e->val)) e->review = 1; set_free(&cnt); }
    }
    e->state = 2; return e->status;
}

// ============================================================================ enum dump (.odinti)
typedef struct { char name[96]; char members[2400]; } EnumFound;
static EnumFound *EF; static int NEF;
static void dump_enums(void) {
    EF = (EnumFound *)calloc(512, sizeof(EnumFound)); NEF = 0; Sec *o = NULL; for (int i = 0; i < NSEC; i++) if (!strcmp(SEC[i].name, ".odinti")) o = &SEC[i]; if (!o) return;
    for (u32 e = o->va; e + 112 <= o->va + o->rawsize; e += 8) {
        u64 tag, np, nl, bp, pp, pl; if (!rd64(e + 104, &tag) || tag != 1) continue; rd64(e + 32, &np); rd64(e + 40, &nl); rd64(e + 48, &bp); rd64(e + 56, &pp); rd64(e + 64, &pl);
        if (nl < 1 || nl > 80 || pl < 1 || pl > 40 || np < IMGBASE || bp < IMGBASE || pp < IMGBASE) continue; u32 bo = (u32)(bp - IMGBASE); u64 btag; if (!rd64(bo + 104, &btag) || btag != 0x15) continue;
        u8 *ns = ptr_((u32)(np - IMGBASE), (u32)nl), *ps = ptr_((u32)(pp - IMGBASE), (u32)pl); if (!ns || !ps) continue; int ok = 1; for (u64 i = 0; i < nl; i++) if (!(isalnum(ns[i]) || ns[i] == '_')) ok = 0; if (!ok || NEF >= 512) continue;
        u64 nmp, cnt, vp; rd64(bo + 40, &nmp); rd64(bo + 48, &cnt); rd64(bo + 56, &vp); if (cnt > 300 || nmp < IMGBASE || vp < IMGBASE) continue;
        EnumFound *f = &EF[NEF]; snprintf(f->name, sizeof f->name, "%.*s.%.*s", (int)pl, (char *)ps, (int)nl, (char *)ns); size_t k = 0; f->members[0] = 0; int bad = 0;
        for (u64 i = 0; i < cnt; i++) { u64 mp, ml, v; if (!rd64((u32)(nmp - IMGBASE) + (u32)i * 16, &mp) || !rd64((u32)(nmp - IMGBASE) + (u32)i * 16 + 8, &ml) || !rd64((u32)(vp - IMGBASE) + (u32)i * 8, &v)) { bad = 1; break; } u8 *ms = ptr_((u32)(mp - IMGBASE), (u32)ml); if (!ms || ml > 60) { bad = 1; break; }
            k += snprintf(f->members + k, sizeof f->members - k, "%s%.*s=%lld", i ? "," : "", (int)ml, (char *)ms, (long long)v); if (k > sizeof f->members - 80) break; }
        if (!bad) NEF++; }
}
static EnumFound *find_enum(const char *name) { for (int i = 0; i < NEF; i++) if (!strcmp(EF[i].name, name)) return &EF[i]; return NULL; }
static void enum_diff(const char *ref, const char *now, char *out, size_t cap) {   // human description of the member differences
    static char an[512][64], bn[512][64]; static long long av[512], bv[512]; static char am[512], bm[512]; int na = 0, nb = 0, trunc = 0; size_t k = 0; out[0] = 0; memset(am, 0, sizeof am); memset(bm, 0, sizeof bm);
#define ED_ADD(fmt, ...) do { if (k + 100 < cap) k += (size_t)snprintf(out + k, cap - k, "%s" fmt, k ? "; " : "", __VA_ARGS__); else trunc = 1; } while (0)
    for (int pass = 0; pass < 2; pass++) { const char *p = pass ? now : ref; char (*nm)[64] = pass ? bn : an; long long *vv = pass ? bv : av; int *cnt = pass ? &nb : &na;   // parse "Name=value,..." without modifying the strings
        while (*p && *cnt < 512) { const char *e = strchr(p, ','); size_t n = e ? (size_t)(e - p) : strlen(p); char t[100]; snprintf(t, sizeof t, "%.*s", (int)n, p); char *eq = strchr(t, '='); long long v = 0; if (eq) { *eq = 0; v = strtoll(eq + 1, NULL, 10); } setstr(nm[*cnt], 64, t); vv[*cnt] = v; (*cnt)++; p += n; if (*p == ',') p++; } }
    for (int i = 0; i < na; i++) for (int j = 0; j < nb; j++) if (!bm[j] && !strcmp(an[i], bn[j])) { am[i] = bm[j] = 1; if (av[i] != bv[j]) ED_ADD("value changed %s: %lld -> %lld", an[i], av[i], bv[j]); break; }   // same name
    for (int i = 0; i < na; i++) if (!am[i]) for (int j = 0; j < nb; j++) if (!bm[j] && av[i] == bv[j]) { am[i] = bm[j] = 1; ED_ADD("renamed %s -> %s (=%lld)", an[i], bn[j], av[i]); break; }   // same value, other name
    for (int i = 0; i < na; i++) if (!am[i]) ED_ADD("removed %s=%lld", an[i], av[i]);
    for (int j = 0; j < nb; j++) if (!bm[j]) ED_ADD("added %s=%lld", bn[j], bv[j]);
    if (trunc) snprintf(out + k, cap - k, "; ..."); else if (!k) snprintf(out, cap, "same members, different order");
#undef ED_ADD
}

// ============================================================================ report + header
static const char *kind_label(const char *k) { return k; }
static int is_good(const Ent *e) { return e->status == S_SAME || e->status == S_MOVED; }
static void fnameof(const Ent *e, char *o, size_t n) { (void)e; (void)o; (void)n; }
static int ent_ok_for_header(const Ent *e) { return e->status == S_SAME || e->status == S_MOVED || (e->status == S_CHANGED && (!strcmp(e->kind, "const") || !strcmp(e->kind, "foot"))); }
static char *OUTDIR;
static FILE *fopen_out(const char *name) { static int mk; if (!mk) { mk = 1; _mkdir(OUTDIR); } char p[1024]; snprintf(p, sizeof p, "%s\\%s", OUTDIR, name); FILE *f = fopen(p, "wb"); if (!f) die("cannot write %s", p); return f; }

typedef struct { int n[8]; } Tot;
static const char *ENTRY_STATUS_LINE(const Ent *e, char *b, size_t n) {
    if (e->status == S_SAME || e->status == S_MOVED) { char extra[160] = ""; if (!strcmp(e->kind, "const")) {} if (e->nuniq >= 2) strcat(extra, " agree"); else if (e->nr >= 2) strcat(extra, " SINGLE-RECIPE");
        snprintf(b, n, "%s%s", SNAME[e->status], extra); } else snprintf(b, n, "%s", SNAME[e->status]); return b; }

static const char *exe_base(const char *p) { const char *a = strrchr(p, '\\'), *b = strrchr(p, '/'); if (b > a) a = b; return a ? a + 1 : p; }
int main_scan(const char *exe, const char *invpath, const char *outdir, const char *label, int spans, int quiet) {
    load_pe(exe); build_index(); build_locs(); dump_enums(); load_inventory(invpath); OUTDIR = (char *)outdir;
    char sha[80]; sha256(D, DN, sha);
    // resolve everything
    for (int i = 0; i < NEN; i++) resolve_ent(&EN[i]);
    // ---- semantic checks: enums
    typedef struct { int st; char detail[900]; } SemR; SemR *sr = (SemR *)calloc(NER + 1, sizeof(SemR));
    for (int i = 0; i < NER; i++) { EnumFound *f = find_enum(ER[i].name); if (!f) { sr[i].st = 2; snprintf(sr[i].detail, sizeof sr[i].detail, "type not found in .odinti"); } else if (!strcmp(f->members, ER[i].members)) sr[i].st = 0; else { sr[i].st = 1; enum_diff(ER[i].members, f->members, sr[i].detail, sizeof sr[i].detail); } }
    // ---- totals
    int tot[8] = { 0 }; for (int i = 0; i < NEN; i++) tot[EN[i].status]++;
    int nrev = 0, nsingle = 0, nbad = 0; for (int i = 0; i < NEN; i++) { Ent *e = &EN[i]; if (e->review) nrev++; if (e->partial) nsingle++; if (!ent_ok_for_header(e)) nbad++; }
    int semch = 0, semunk = 0; for (int i = 0; i < NER; i++) { if (sr[i].st == 1) semch++; if (sr[i].st == 2) semunk++; }
    for (int i = 0; i < NEN; i++) if ((!strcmp(EN[i].kind, "const") || !strcmp(EN[i].kind, "foot")) && EN[i].status == S_CHANGED) semch++;
    int shasame = !_stricmp(sha, META_SHA);
    // ---- results.csv
    FILE *c = fopen_out("results.csv"); fprintf(c, "id,kind,status,ref_rva,new_rva,agree,partial,review,window,r1,r2,r3\n");
    for (int i = 0; i < NEN; i++) { Ent *e = &EN[i]; fprintf(c, "%s,%s,%s,0x%llX,", e->id, e->kind, SNAME[e->status], (unsigned long long)(!strcmp(e->kind, "const") ? e->expect : e->rva));
        if (ent_ok_for_header(e)) fprintf(c, "0x%llX", (unsigned long long)e->val); fprintf(c, ",%d,%d,%d,%s", e->agree, e->partial, e->review, !strcmp(e->kind, "window") ? (e->wstat == 0 ? "hash-same" : e->wstat == 1 ? "hash-disp-only" : e->wstat == 2 ? "hash-CHANGED" : "n/a") : "");
        for (int r = 0; r < 3; r++) { fprintf(c, ","); if (r < e->nr) { if (e->rstat[r] == 1) fprintf(c, "0x%llX", (unsigned long long)e->rres[r].v[0]); else if (e->rstat[r] == 2) fprintf(c, "AMBIGUOUS(%d)", e->rres[r].n); else fprintf(c, "NOT-FOUND"); } } fprintf(c, "\n"); }
    fclose(c);
    c = fopen_out("results-semantic.csv"); fprintf(c, "name,status\n"); for (int i = 0; i < NER; i++) fprintf(c, "enum:%s,%s\n", ER[i].name, sr[i].st == 0 ? "OK" : sr[i].st == 1 ? "CHANGED" : "UNKNOWN");
    for (int i = 0; i < NEN; i++) if (!strcmp(EN[i].kind, "const")) fprintf(c, "const:%s,%s\n", EN[i].id, EN[i].status == S_SAME ? "OK" : EN[i].status == S_CHANGED ? "CHANGED" : "UNKNOWN"); fclose(c);
    if (spans) { c = fopen_out("spans.csv"); fprintf(c, "id,ranges\n"); for (int i = 0; i < NEN; i++) { Ent *e = &EN[i]; fprintf(c, "%s,", e->id); for (int k = 0; k + 1 < e->nsp; k += 2) fprintf(c, "%s0x%X-0x%X", k ? ";" : "", e->sp[k], e->sp[k + 1]); fprintf(c, "\n"); } fclose(c); }
    // ---- gameaddr.generated.h
    FILE *h = fopen_out("gameaddr.generated.h");
    fprintf(h, "// gameaddr.generated.h - GENERATED by retarget %s from the inventory: do not edit. Everything the multiplayer mod needs to know about ONE build of zombies-arent-real.exe.\n", TOOL_VERSION);
    fprintf(h, "#ifndef GAMEADDR_GENERATED_H\n#define GAMEADDR_GENERATED_H\n");
    fprintf(h, "#define GA_EXE_SHA256 \"%s\"\n#define GA_BUILD_LABEL \"%s\"\n#define GA_IMAGE_BASE 0x%llXULL\n", sha, label[0] ? label : (META_LABEL[0] ? META_LABEL : "unlabelled"), (unsigned long long)IMGBASE);
    fprintf(h, "#define GA_REFERENCE_MATCH %d   /* 1 = this exe is byte-identical to the reference the inventory was derived on */\n", shasame);
    int unres = 0; for (int i = 0; i < NEN; i++) if (!ent_ok_for_header(&EN[i])) unres++;
    fprintf(h, "#define GA_UNRESOLVED %d       /* entries with no usable result: their macros below are 0xFFFFFFFF */\n#define GA_NEEDS_REVIEW %d     /* located but a human must confirm (changed code window / mod signature not unique) */\n#define GA_SEMANTIC_CHANGED %d /* protocol / enum / constant checks that differ from the reference */\n", unres, nrev, semch);
    fprintf(h, "#if (GA_UNRESOLVED || GA_NEEDS_REVIEW || GA_SEMANTIC_CHANGED) && !defined(GA_ALLOW_UNREVIEWED)\n#error \"gameaddr.generated.h: this build has unresolved or unreviewed entries - read report.md, fix the inventory / sources, or define GA_ALLOW_UNREVIEWED for a throw-away build\"\n#endif\n");
    for (int i = 0; i < NEN; i++) { Ent *e = &EN[i]; int ok = ent_ok_for_header(e); const char *k = e->kind;
        if (!strcmp(k, "window")) { fprintf(h, "#define GA_%s 0x%llXu\n#define GA_%s_LEN 0x%Xu\n#define GA_%s_FNV 0x%016llXULL%s\n", e->id, (unsigned long long)(ok ? e->val : 0xFFFFFFFFu), e->id, ok ? e->wlen : (unsigned)num(strcmp(e->lenstr, "fn") ? e->lenstr : "0"), e->id, (unsigned long long)(ok ? e->wfnv : 0), e->wstat == 2 ? "   /* REVIEW: code differs from the reference beyond displacements */" : e->wstat == 1 ? "   /* displacements differ only */" : ""); }
        else if (!strcmp(k, "const") || !strcmp(k, "fixed")) fprintf(h, "#define GA_%s %lluull%s\n", e->id, (unsigned long long)(ok ? e->val : e->expect), e->status == S_CHANGED ? "   /* CHANGED vs the reference */" : "");
        else if (!strcmp(k, "foot")) fprintf(h, "#define GA_%s_OK %d   /* footprint of the routine over the pool blocks %s the reference */\n", e->id, e->status == S_SAME, e->status == S_SAME ? "equals" : "DIFFERS from");
        else { fprintf(h, "#define GA_%s 0x%llXu%s\n", e->id, (unsigned long long)(ok ? e->val : 0xFFFFFFFFu), ok ? (e->status == S_MOVED ? "   /* moved */" : "") : "   /* NOT RESOLVED */"); }
        if (e->modsig[0]) fprintf(h, "#define GA_%s_SIG \"%s\"%s\n", e->id, ok && e->sigout[0] ? e->sigout : e->modsig, ok && e->review && e->sigout[0] ? "   /* REVIEW: not unique at this address */" : ""); }
    fprintf(h, "#endif\n"); fclose(h);
    // ---- report
    for (int md = 0; md < 2; md++) {
        FILE *r = fopen_out(md ? "report.md" : "report.txt"); const char *H1 = md ? "# " : "", *H2 = md ? "## " : "";
        fprintf(r, "%sretarget report (retarget %s)\n\n", H1, TOOL_VERSION);
        fprintf(r, "exe:            %s\nsha256:         %s\ninventory ref:  %s (%s)\n", exe_base(exe), sha, META_SHA, shasame ? "IDENTICAL to the reference exe" : "DIFFERENT from the reference exe");
        fprintf(r, "build label:    %s\nimage base:     0x%llX; .text 0x%X-0x%X; %d functions in .pdata (%d decoded cleanly, %d decoder desyncs); %d RIP-relative refs; %d odin source locations; %d imports\n\n", label[0] ? label : (META_LABEL[0] ? META_LABEL : "-"), (unsigned long long)IMGBASE, TB, TE, NFN, DECODED, DESYNC, NXR, NLOC, NIMP);
        fprintf(r, "%sSummary\n\n", H2);
        fprintf(r, "entries: %d   FOUND-SAME %d   FOUND-MOVED %d   AMBIGUOUS %d   NOT-FOUND %d   DISAGREE %d   CHANGED(const) %d\n", NEN, tot[S_SAME], tot[S_MOVED], tot[S_AMB], tot[S_NF], tot[S_DIS], tot[S_CHANGED]);
        fprintf(r, "single-recipe (only one of the recipes found it): %d    needs human review: %d    unresolved: %d\n", nsingle, nrev, unres);
        fprintf(r, "semantic checks: %d enum blocks (%d CHANGED, %d UNKNOWN); constants listed in the entry table\n\n", NER, 0, 0);
        // totals by kind
        const char *kinds[] = { "func", "hook", "site", "global", "data", "window", "import", "const", "fixed", "foot", "string" };
        fprintf(r, "%sTotals by kind\n\n", H2); if (md) fprintf(r, "| kind | entries | SAME | MOVED | AMBIG | NOT-FOUND | DISAGREE | CHANGED | 2 recipes |\n|---|---|---|---|---|---|---|---|---|\n"); else fprintf(r, "%-8s %7s %5s %6s %6s %9s %8s %7s %9s\n", "kind", "entries", "SAME", "MOVED", "AMBIG", "NOT-FOUND", "DISAGREE", "CHANGED", "2-recipes");
        for (unsigned ki = 0; ki < sizeof kinds / sizeof *kinds; ki++) { int cnt[8] = { 0 }, n = 0, two = 0; for (int i = 0; i < NEN; i++) if (!strcmp(EN[i].kind, kinds[ki])) { n++; cnt[EN[i].status]++; if (EN[i].nr >= 2) two++; } if (!n) continue;
            if (md) fprintf(r, "| %s | %d | %d | %d | %d | %d | %d | %d | %d |\n", kinds[ki], n, cnt[S_SAME], cnt[S_MOVED], cnt[S_AMB], cnt[S_NF], cnt[S_DIS], cnt[S_CHANGED], two); else fprintf(r, "%-8s %7d %5d %6d %6d %9d %8d %7d %9d\n", kinds[ki], n, cnt[S_SAME], cnt[S_MOVED], cnt[S_AMB], cnt[S_NF], cnt[S_DIS], cnt[S_CHANGED], two); }
        // what to do next
        fprintf(r, "\n%sWhat to do next\n\n", H2); int any = 0;
        for (int i = 0; i < NEN; i++) { Ent *e = &EN[i]; if (!(!ent_ok_for_header(e) || e->review || e->status == S_CHANGED)) continue; any = 1;
            fprintf(r, "- %s [%s] %s: ", e->id, e->kind, SNAME[e->status]);
            if (e->status == S_AMB) { for (int k = 0; k < e->nr; k++) if (e->rstat[k] == 2) fprintf(r, "recipe r%d has candidates %s; ", k + 1, e->amb[k]); }
            else if (e->status == S_NF) { for (int k = 0; k < e->nr; k++) if (e->rstat[k] == 0) fprintf(r, "r%d failed at %s; ", k + 1, e->fail[k]); }
            else if (e->status == S_DIS) { for (int k = 0; k < e->nr; k++) if (e->rstat[k] == 1) fprintf(r, "r%d -> 0x%llX; ", k + 1, (unsigned long long)e->rres[k].v[0]); }
            else if (e->status == S_CHANGED) fprintf(r, "constant is now %lld (reference %lld); ", (long long)e->val, (long long)e->expect);
            if (e->review) fprintf(r, "REVIEW: %s; ", !strcmp(e->kind, "window") && e->wstat == 2 ? "the code bytes of this window differ from the reference beyond displacements - re-verify the routine's behaviour, then accept" : "the mod's signature string is not unique at this address");
            fprintf(r, "\n    features: %s | files: %s | notes: %s\n", e->features, e->files, e->doc); }
        for (int i = 0; i < NER; i++) if (sr[i].st) { any = 1; fprintf(r, "- ENUM %s %s: %s\n", ER[i].name, sr[i].st == 1 ? "CHANGED" : "UNKNOWN", sr[i].detail); }
        for (int i = 0; i < NEN; i++) if (EN[i].partial) { any = 1; fprintf(r, "- %s found by a single recipe only (the other failed: %s) - works, but check it by hand\n", EN[i].id, EN[i].nr > 1 ? (EN[i].rstat[0] != 1 ? EN[i].fail[0] : EN[i].fail[1]) : "-"); }
        if (!any) fprintf(r, "Nothing: every entry resolved, all recipes agree, all semantic checks OK. Header can be used as is.\n");
        fprintf(r, "\n%sSemantic checks\n\n", H2);
        for (int i = 0; i < NER; i++) fprintf(r, "%s enum %-28s %s%s%s\n", md ? "-" : " ", ER[i].name, sr[i].st == 0 ? "OK" : sr[i].st == 1 ? "CHANGED" : "UNKNOWN", sr[i].detail[0] ? " : " : "", sr[i].detail);
        for (int i = 0; i < NEN; i++) if (!strcmp(EN[i].kind, "foot")) fprintf(r, "%s footprint %-26s %s (the routine touches the same pool-block offsets as in the reference) %s\n", md ? "-" : " ", EN[i].id, EN[i].status == S_SAME ? "OK" : EN[i].status == S_CHANGED ? "CHANGED" : "UNKNOWN", EN[i].note);
        for (int i = 0; i < NEN; i++) if (!strcmp(EN[i].kind, "const")) fprintf(r, "%s const %-30s %s (now %lld, reference %lld)  %s\n", md ? "-" : " ", EN[i].id, EN[i].status == S_SAME ? "OK" : EN[i].status == S_CHANGED ? "CHANGED" : "UNKNOWN", (long long)EN[i].val, (long long)EN[i].expect, EN[i].note);
        fprintf(r, "\n%sAll entries\n\n", H2); if (md) fprintf(r, "| id | kind | status | reference | new | recipes | window | features |\n|---|---|---|---|---|---|---|---|\n");
        for (int i = 0; i < NEN; i++) { Ent *e = &EN[i]; char st[200]; ENTRY_STATUS_LINE(e, st, sizeof st); char nw[40] = "-"; if (ent_ok_for_header(e) && strcmp(e->kind, "foot") && strcmp(e->kind, "fixed") && strcmp(e->kind, "const")) snprintf(nw, sizeof nw, "0x%llX", (unsigned long long)e->val); else if (ent_ok_for_header(e)) snprintf(nw, sizeof nw, "=%llu", (unsigned long long)(!strcmp(e->kind, "foot") ? (e->status == S_SAME) : e->val)); char rs[40] = ""; for (int k = 0; k < e->nr; k++) strcat(rs, e->rstat[k] == 1 ? "+" : e->rstat[k] == 2 ? "?" : "-");
            const char *w = !strcmp(e->kind, "window") ? (e->wstat == 0 ? "hash same" : e->wstat == 1 ? "disp only" : e->wstat == 2 ? "CHANGED" : "n/a") : "";
            if (md) fprintf(r, "| %s | %s | %s | 0x%llX | %s | %s | %s | %s |\n", e->id, e->kind, st, (unsigned long long)(!strcmp(e->kind, "const") ? e->expect : e->rva), nw, rs, w, e->features); else fprintf(r, "%-34s %-7s %-22s ref 0x%-8llX new %-10s r:%-3s %-9s %s\n", e->id, e->kind, st, (unsigned long long)(!strcmp(e->kind, "const") ? e->expect : e->rva), nw, rs, w, e->features); }
        fprintf(r, "\n%sLimits\n\n", H2);
        fprintf(r, "Behaviour on a genuinely recompiled game build is unproven until the next real update (no second real build existed to test against). A located address proves only that the recipe matched; it cannot prove that the routine still does the same thing.\n- A code window whose bytes changed beyond displacements is flagged REVIEW: re-read the routine (analysis notes in the table) before accepting its new hash.\n- NOT checked at all: field layouts of the per-side state blocks beyond the swap routine footprint; the Deploy payload layout (0x1E-byte minimum, kind/x/y fields); the Msg_Kind wire layouts beyond the enum + the Hello version compare; Plan/Start text formats; the command queue entry FIELD order (only the 32-byte size/stride is checked); the sender side of the protocol version; Odin ABI details (string/slice layout, calling convention of the called routines); sokol / D3D11 / Steam runtime behaviour (only the import list and the code windows).\n- Most fragile recipe styles: mid-function hook points and call-return sites inside the huge inlined functions (the cursor / ping blocks, the sim tick), and function recipes that rely on a single string literal.\n");
        fclose(r); }
    if (!quiet) { printf("retarget: %s\n  sha256 %s (%s the reference)\n  %d entries: SAME %d  MOVED %d  AMBIGUOUS %d  NOT-FOUND %d  DISAGREE %d  CHANGED %d | single-recipe %d | review %d | semantic enum CHANGED %d UNKNOWN %d\n  wrote %s\\{report.md,report.txt,results.csv,gameaddr.generated.h}\n", exe_base(exe), sha, shasame ? "same as" : "DIFFERENT from", NEN, tot[S_SAME], tot[S_MOVED], tot[S_AMB], tot[S_NF], tot[S_DIS], tot[S_CHANGED], nsingle, nrev, semch - 0, semunk, outdir); }
    return (nbad || nrev || semch || semunk) ? 2 : 0;
}
#include "derive.inc"


