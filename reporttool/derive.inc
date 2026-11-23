// derive.inc - included by reportool.c: inventory generation from a seed list (run on a known-good exe), debug helpers, main().
typedef struct { char id[72], kind[12], opts[600], features[200], files[160], note[300]; u64 rva; } Seed;
static Seed *SD; static int NSD; static char *ENUMSEEDS[64]; static int NENUMSEED;
static int opt_get(const char *opts, const char *key, char *out, size_t cap) {      // opts = "k=v;k=v" (values may not contain ';')
    size_t kl = strlen(key); const char *p = opts; while (*p) { while (*p == ' ' || *p == ';') p++; if (!strncmp(p, key, kl) && p[kl] == '=') { const char *v = p + kl + 1; const char *e = strchr(v, ';'); size_t n = e ? (size_t)(e - v) : strlen(v); if (n >= cap) n = cap - 1; memcpy(out, v, n); out[n] = 0; return 1; } const char *nx = strchr(p, ';'); if (!nx) break; p = nx + 1; }
    return 0;
}
static void load_seeds(const char *path) {
    FILE *f = fopen(path, "rb"); if (!f) die("cannot open seeds %s", path); static char line[4096]; SD = (Seed *)calloc(1024, sizeof(Seed)); NSD = 0;
    while (fgets(line, sizeof line, f)) { trim(line); if (!line[0] || line[0] == '#') continue; char *fld[8] = { 0 }; int nf = 0; char *p = line; fld[nf++] = p; while (*p && nf < 7) { if (*p == '|') { *p = 0; fld[nf++] = p + 1; } p++; }
        if (!strcmp(fld[0], "ENUM") && nf >= 2) { ENUMSEEDS[NENUMSEED++] = _strdup(fld[1]); continue; } if (nf < 3) die("bad seed line: %s", line);
        Seed *s = &SD[NSD++]; setstr(s->id, sizeof s->id, fld[0]); setstr(s->kind, sizeof s->kind, fld[1]); s->rva = num(fld[2]); if (nf > 3) setstr(s->opts, sizeof s->opts, fld[3]); if (nf > 4) setstr(s->features, sizeof s->features, fld[4]); if (nf > 5) setstr(s->files, sizeof s->files, fld[5]); if (nf > 6) setstr(s->note, sizeof s->note, fld[6]); }
    fclose(f);
}
static int starts_in(u32 fb, u32 fe, u32 *a, int cap) { int n = 0; u32 p = fb; while (p < fe && n < cap) { int l = ilen(p); if (!l) break; a[n++] = p; p += l; } return n; }
static int find_window(u32 I, u32 flo, u32 fhi, int global, u32 *os, u32 *oe, int maxlen, int minlen) {
    int f = fn_of(I); if (f < 0) return 0; u32 fb = FN[f].b, fe = FN[f].e; u32 *a = (u32 *)malloc(sizeof(u32) * (fe - fb + 1)); int n = starts_in(fb, fe, a, (int)(fe - fb)); int idx = -1; for (int i = 0; i < n; i++) if (a[i] == I) idx = i; if (idx < 0) { free(a); return 0; }
    for (int tot = 0; tot <= 24; tot++) for (int npre = 0; npre <= tot; npre++) { int npost = tot - npre, si = idx - npre, ei = idx + npost; if (si < 0 || ei >= n) continue; u32 s = a[si], e = a[ei] + ilen(a[ei]); int len = (int)(e - s); if (len > maxlen || len < minlen) continue;
        u8 b[160], m[160]; u8 *p = ptr_(s, len); if (!p) continue; for (int i = 0; i < len; i++) { b[i] = p[i]; m[i] = !(MK[s + i - TB] || (s + i >= flo && s + i < fhi)); }
        Set r = { 0 }; if (global) pat_find(b, m, len, TB, TE, &r, 2); else pat_find(b, m, len, fb, fe, &r, 2); int cnt = r.n; set_free(&r); if (cnt == 1) { *os = s; *oe = e; free(a); return 1; } }
    free(a); return 0;
}
static int loc_at(u32 rva) { int lo = 0, hi = NLOC - 1; while (lo <= hi) { int m = (lo + hi) / 2; if (LOC[m].rva == rva) return m; if (LOC[m].rva < rva) lo = m + 1; else hi = m - 1; } return -1; }
static void funcs_for_text(int isloc, const char *t, Set *o) { Set tg = { 0 }, ins = { 0 }; if (isloc) locs_of(t, &tg); else strocc(t, &tg); set_norm(&tg); refs_to(&tg, &ins); funcs_of_instrs(&ins, o); set_norm(o); set_free(&tg); set_free(&ins); }
static int cmpstr(const void *a, const void *b) { return strcmp(*(char **)a, *(char **)b); }
// a locator expression for the FUNCTION that starts at F, anchored on Odin procedure names, then on string constants; NULL if none
static char *fn_anchor(u32 F, const char *hint, int allow_str) {
    static char out[600]; int f = fn_of(F); if (f < 0 || FN[f].b != F) return NULL; char *names[64]; int nn = 0; char *strs[64]; int ns = 0;
    int k = 0; { int lo = 0, hi = NXR; while (lo < hi) { int m = (lo + hi) / 2; if (XR_AT[m] < F) lo = m + 1; else hi = m; } k = lo; }
    for (; k < NXR && XR_AT[k] < FN[f].e; k++) { u32 tg = XR_TG[k]; int li = loc_at(tg);
        if (li >= 0) { int dup = 0; for (int i = 0; i < nn; i++) if (!strcmp(names[i], LOC[li].proc)) dup = 1; if (!dup && nn < 64) names[nn++] = LOC[li].proc; }
        else if (allow_str && tg >= SEC[1].va && ns < 64) { u8 *p = ptr_(tg, 1); if (!p) continue; int n = 0; while (n < 48 && ptr_(tg + n, 1) && p[n] >= 0x20 && p[n] < 0x7F && p[n] != '"' && p[n] != '\\' && p[n] != ';' && p[n] != '|') n++; if (n >= 8) { char *t = (char *)malloc(n + 1); memcpy(t, p, n); t[n] = 0; int dup = 0; for (int i = 0; i < ns; i++) if (!strcmp(strs[i], t)) dup = 1; if (dup) free(t); else strs[ns++] = t; } } }
    qsort(names, nn, sizeof(char *), cmpstr);
    if (hint && hint[0]) { snprintf(out, sizeof out, "locfn(\"%s\")", hint); Set s = eval_text(out); FAILED = 0; int ok = s.n == 1 && s.v[0] == F; set_free(&s); if (ok) return out; }
    for (int pass = 0; pass < 2; pass++) { char **cand = pass ? strs : names; int nc = pass ? ns : nn; if (!nc) continue; const char *fnn = pass ? "strfn" : "locfn";
        Set *sets = (Set *)calloc(nc, sizeof(Set)); for (int i = 0; i < nc; i++) funcs_for_text(!pass, cand[i], &sets[i]);
        // single anchor identifying F alone
        for (int i = 0; i < nc; i++) if (sets[i].n == 1 && sets[i].v[0] == F) { snprintf(out, sizeof out, "%s(\"%s\")", fnn, cand[i]); free(sets); return out; }
        // greedy intersection, smallest sets first, at most 3 anchors
        int used[3], nu = 0; Set cur = { 0 }; for (int step = 0; step < 3; step++) { int best = -1, bn = 1 << 30; for (int i = 0; i < nc; i++) { int u = 0; for (int j = 0; j < nu; j++) if (used[j] == i) u = 1; if (u) continue; Set t = { 0 }; if (nu) { for (int q = 0; q < cur.n; q++) set_add(&t, cur.v[q]); set_isect(&t, &sets[i]); } else for (int q = 0; q < sets[i].n; q++) set_add(&t, sets[i].v[q]); if (t.n >= 1 && t.n < bn && set_has(&t, F)) { bn = t.n; best = i; } set_free(&t); }
            if (best < 0) break; used[nu++] = best; if (nu == 1) for (int q = 0; q < sets[best].n; q++) set_add(&cur, sets[best].v[q]); else set_isect(&cur, &sets[best]); if (cur.n == 1) break; }
        if (cur.n == 1 && cur.v[0] == F && nu > 1) { size_t o = snprintf(out, sizeof out, "%s(", fnn); for (int j = 0; j < nu; j++) o += snprintf(out + o, sizeof out - o, "%s\"%s\"", j ? "," : "", cand[used[j]]); snprintf(out + o, sizeof out - o, ")"); set_free(&cur); free(sets); return out; }
        set_free(&cur); free(sets); }
    return NULL;
}
static char *fn_prologue_sig(u32 F) {
    static char out[400]; int f = fn_of(F); if (f < 0) return NULL; u32 fb = FN[f].b, fe = FN[f].e; u32 *a = (u32 *)malloc(sizeof(u32) * (fe - fb + 1)); int n = starts_in(fb, fe, a, (int)(fe - fb));
    for (int i = 0; i < n; i++) { u32 e = a[i] + ilen(a[i]); int len = (int)(e - fb); if (len < 16) continue; if (len > 64) break; u8 b[160], m[160]; u8 *p = ptr_(fb, len); for (int j = 0; j < len; j++) { b[j] = p[j]; m[j] = !MK[fb + j - TB]; } Set r = { 0 }; pat_find(b, m, len, TB, TE, &r, 2); int c = r.n; set_free(&r);
        if (c == 1) { char pat[400]; pat_fmt(pat, sizeof pat, fb, len, 0, 0); snprintf(out, sizeof out, "sig(\"%s\")", pat); free(a); return out; } }
    free(a); return NULL;
}
// a recipe for function F from the context of ONE of its call sites: callat(sig(<unique masked bytes around a call to F>))
static char *caller_ctx(u32 F) {
    static char out[700]; int tried = 0;
    for (int q = 0; q < NCL && tried < 400; q++) if (CL_TG[q] == F) { tried++; u32 s, e; if (!find_window(CL_AT[q], 0, 0, 1, &s, &e, 40, 12)) continue; char pat[500]; pat_fmt(pat, sizeof pat, s, (int)(e - s), 0, 0); u32 off = CL_AT[q] - s;
        if (off) snprintf(out, sizeof out, "callat(add(sig(\"%s\"),%u))", pat, off); else snprintf(out, sizeof out, "callat(sig(\"%s\"))", pat); return out; }
    return NULL;
}
static void ent_set_r(Ent *e, int i, const char *txt) { setstr(e->rr[i], sizeof e->rr[i], txt); if (i + 1 > e->nr) e->nr = i + 1; }
static int validate_recipe(const char *txt, u64 want, const char *id, const char *label) {
    FAILED = 0; FAIL[0] = 0; Set s = eval_text(txt); set_norm(&s); int ok = s.n == 1 && s.v[0] == want; if (!ok) { fprintf(stderr, "  derive WARN %s: recipe %s does not resolve to the reference (%d result(s), first 0x%llX, want 0x%llX) %s: dropped\n", id, label, s.n, s.n ? (unsigned long long)s.v[0] : 0ULL, (unsigned long long)want, FAIL); } set_free(&s); return ok;
}
static void derive_entry(const Seed *sd, Ent *e) {
    setstr(e->id, sizeof e->id, sd->id); setstr(e->kind, sizeof e->kind, sd->kind); e->rva = sd->rva; setstr(e->features, sizeof e->features, sd->features); setstr(e->files, sizeof e->files, sd->files); setstr(e->note, sizeof e->note, sd->note); e->nr = 0;
    char v[600], rr[3][1100] = { "", "", "" }; int nrr = 0; const char *k = sd->kind; u64 want = sd->rva; u32 R = (u32)sd->rva; char hint[100] = ""; opt_get(sd->opts, "loc", hint, sizeof hint); char doc[120]; if (opt_get(sd->opts, "doc", doc, sizeof doc)) setstr(e->doc, sizeof e->doc, doc);
    if (opt_get(sd->opts, "modsig", v, sizeof v)) setstr(e->modsig, sizeof e->modsig, v); if (opt_get(sd->opts, "role", v, sizeof v)) setstr(e->role, sizeof e->role, v);
    if (opt_get(sd->opts, "r1", v, sizeof v)) { setstr(rr[nrr++], 1100, v); if (opt_get(sd->opts, "r2", v, sizeof v)) setstr(rr[nrr++], 1100, v); if (opt_get(sd->opts, "r3", v, sizeof v)) setstr(rr[nrr++], 1100, v); }
    else if (!strcmp(k, "func")) {
        char *s = fn_prologue_sig(R); if (s) setstr(rr[nrr++], 1100, s); else fprintf(stderr, "  derive WARN %s: no unique prologue signature\n", sd->id);
        char *a = fn_anchor(R, hint, 1); if (a) setstr(rr[nrr++], 1100, a); else { char *cc = caller_ctx(R); if (cc) setstr(rr[nrr++], 1100, cc); else fprintf(stderr, "  derive NOTE %s: no procedure-name / string / caller anchor: single recipe\n", sd->id); }
    } else if (!strcmp(k, "import")) { for (int i = 0; i < NIMP; i++) if (IMP[i].slot == R) { snprintf(rr[nrr++], 1100, "import(\"%s\")", IMP[i].name); break; } if (!nrr) fprintf(stderr, "  derive WARN %s: no import at slot 0x%X\n", sd->id, R); }
    else if (!strcmp(k, "window")) {
        char of[100] = "", ls[24] = ""; opt_get(sd->opts, "of", of, sizeof of); opt_get(sd->opts, "len", ls, sizeof ls); u32 len = (u32)num(ls); if (!strcmp(ls, "fn")) { int f0 = fn_of(R); len = f0 >= 0 ? FN[f0].e - FN[f0].b : 0; } char idn[80]; i64 delta = 0; setstr(idn, sizeof idn, of); char *pl = strchr(idn, '+'); if (pl) { *pl = 0; delta = (i64)strtoll(pl + 1, NULL, 0); } char *mi = strchr(idn, '-'); if (mi) { *mi = 0; delta = -(i64)strtoll(mi + 1, NULL, 0); }
        if (of[0]) { if (delta) snprintf(rr[nrr++], 1100, "add($%s,%lld)", idn, (long long)delta); else snprintf(rr[nrr++], 1100, "$%s", idn); }
        int fi = fn_of(R); if (fi >= 0 && FN[fi].b == R && FN[fi].e - FN[fi].b == len) setstr(e->lenstr, sizeof e->lenstr, "fn"); else setstr(e->lenstr, sizeof e->lenstr, ls);
        { // own patterns: anywhere inside the window (instruction aligned), globally unique; then one anchored on the containing function
            u32 *a = NULL; int na = 0; int fi2 = fn_of(R); char own[900] = "", loc[900] = "";
            if (fi2 >= 0) { u32 fb = FN[fi2].b, fe = FN[fi2].e; a = (u32 *)malloc(sizeof(u32) * (fe - fb + 1)); na = starts_in(fb, fe, a, (int)(fe - fb)); }
            for (int gl = 1; gl >= 0; gl--) { char *dst = gl ? own : loc; char fx[700] = ""; if (!gl) { char *an = fn_anchor(FN[fi2].b, hint, 1); if (an) setstr(fx, sizeof fx, an); else continue; }
                for (int i = 0; i < na && !dst[0]; i++) { u32 s = a[i]; if (s + 12 > R + len) break; if (s + 20 < R) continue; for (int n2 = 12; n2 <= 56 && !dst[0]; n2 += 2) { if (s + n2 > R + len + 16) break; u8 b[160], m[160]; u8 *p = ptr_(s, n2); if (!p) break; for (int j = 0; j < n2; j++) { b[j] = p[j]; m[j] = !MK[s + j - TB]; }
                        Set r = { 0 }; if (gl) pat_find(b, m, n2, TB, TE, &r, 2); else pat_find(b, m, n2, FN[fi2].b, FN[fi2].e, &r, 2); int c = r.n; set_free(&r); if (c != 1) continue;
                        char pat[400]; pat_fmt(pat, sizeof pat, s, n2, 0, 0); i64 off = (i64)R - (i64)s; char core[800]; if (gl) snprintf(core, sizeof core, "sig(\"%s\")", pat); else snprintf(core, sizeof core, "in(%s,\"%s\")", fx, pat);
                        if (off) snprintf(dst, 900, "add(%s,%lld)", core, (long long)off); else setstr(dst, 900, core); } } }
            if (own[0]) setstr(rr[nrr++], 1100, own); if (loc[0]) setstr(rr[nrr++], 1100, loc); free(a);
            if (!own[0] && !loc[0]) fprintf(stderr, "  derive NOTE %s: no own pattern inside the window\n", sd->id); }        u8 *wp = ptr_(R, len); if (wp) { e->fnv = fnv64(wp, len); u8 *t = (u8 *)malloc(len); memcpy(t, wp, len); for (u32 i = 0; i < len; i++) if (in_text(R + i) && MK[R + i - TB]) t[i] = 0; e->mfnv = fnv64(t, len); free(t); }
    } else if (!strcmp(k, "hook") || !strcmp(k, "site") || !strcmp(k, "global") || !strcmp(k, "data") || !strcmp(k, "const")) {
        int isconst = !strcmp(k, "const"), issite = !strcmp(k, "site"), isg = !strcmp(k, "global") || !strcmp(k, "data"); char tmp[40];
        int csize = 0; u32 flo = 0, fhi = 0; if (isconst) { opt_get(sd->opts, "size", tmp, sizeof tmp); csize = (int)num(tmp); flo = R; fhi = R + csize; u8 *p = ptr_(R, csize); u64 val = 0; if (p) memcpy(&val, p, csize); e->expect = val; e->size = csize; want = val; }
        u32 target = R, delta = 0; u32 xr_target = 0; char base[40] = ""; i64 gdelta = 0;
        if (isg) { if (opt_get(sd->opts, "base", base, sizeof base)) { xr_target = (u32)num(base); gdelta = (i64)R - (i64)xr_target; } else xr_target = R; }
        // candidate instructions
        u32 cand[64]; int nc = 0;
        if (isg) { for (int q = xt_lower(xr_target); q < NXR && XT_TG[q] == xr_target && nc < 64; q++) cand[nc++] = XT_AT[q]; }
        else if (isconst) { u32 I = 0; for (u32 b = R; b + 16 > R && b >= TB; b--) { if (ilen(b) && b + ilen(b) > R) { I = b; break; } if (R - b > 15) break; } if (I) cand[nc++] = I; }
        else { u32 I = R; if (issite) { I = R - 5; if (!(ilen(I) == 5 && ptr_(I, 1) && *ptr_(I, 1) == 0xE8)) { fprintf(stderr, "  derive WARN %s: 0x%X is not a return address of an E8 call\n", sd->id, R); I = 0; } delta = 5; } else if (!ilen(I)) { fprintf(stderr, "  derive WARN %s: 0x%X is not an instruction start\n", sd->id, R); I = 0; } if (I) cand[nc++] = I; }
        if (!nc) fprintf(stderr, "  derive WARN %s: no code reference / instruction found for 0x%X\n", sd->id, R);
        typedef struct { u32 I, s, e; int F; } C; C cs[64]; int ncs = 0; (void)target;
        for (int i = 0; i < nc; i++) { u32 s, e2; int f = fn_of(cand[i]); if (f < 0) continue; if (find_window(cand[i], flo, fhi, 1, &s, &e2, 44, 6) || find_window(cand[i], flo, fhi, 1, &s, &e2, 80, 6)) { cs[ncs].I = cand[i]; cs[ncs].s = s; cs[ncs].e = e2; cs[ncs].F = f; ncs++; } }
        int best = -1; for (int i = 0; i < ncs; i++) if (best < 0 || cs[i].e - cs[i].s < cs[best].e - cs[best].s) best = i;
        // wrap(sigexpr) builds the final expression from "address of pattern start"
        for (int pass = 0; pass < 2; pass++) {
            char expr[1100]; int have = 0; u32 s = 0, e2 = 0, I = 0; int F = -1; char sg[600] = "";
            if (pass == 0) { if (best >= 0) { s = cs[best].s; e2 = cs[best].e; I = cs[best].I; F = cs[best].F; char pat[500]; pat_fmt(pat, sizeof pat, s, (int)(e2 - s), flo, fhi); snprintf(sg, sizeof sg, "sig(\"%s\")", pat); have = 1; } }
            else {   // second recipe: anchored on a function found by a procedure name / string, then a function-local pattern; prefer another function than recipe 1
                int tryorder[65]; int nt = 0; for (int i = 0; i < nc; i++) { int f = fn_of(cand[i]); if (f >= 0 && best >= 0 && f != cs[best].F) tryorder[nt++] = i; } for (int i = 0; i < nc; i++) { int f = fn_of(cand[i]); if (f >= 0 && !(best >= 0 && f != cs[best].F)) tryorder[nt++] = i; }
                for (int t = 0; t < nt && !have; t++) { u32 I2 = cand[tryorder[t]]; int f = fn_of(I2); u32 ss, ee; char *a = fn_anchor(FN[f].b, hint, 1); char fx[700]; if (a) setstr(fx, sizeof fx, a); else { char *ps = fn_prologue_sig(FN[f].b); if (!ps) continue; snprintf(fx, sizeof fx, "fn(%s)", ps); }
                    if (!find_window(I2, flo, fhi, 0, &ss, &ee, 44, 6) && !find_window(I2, flo, fhi, 0, &ss, &ee, 80, 6)) continue; char pat[500]; pat_fmt(pat, sizeof pat, ss, (int)(ee - ss), flo, fhi); snprintf(sg, sizeof sg, "in(%s,\"%s\")", fx, pat); s = ss; e2 = ee; I = I2; F = f; have = 1; }
            }
            if (!have) continue;
            // address of the wanted item from the "start of the pattern" expression sg
            char addr[1200]; u32 off = 0;
            if (isconst) { off = R - s; snprintf(addr, sizeof addr, "imm(%s,%u,%d)", sg, off, csize); }
            else if (issite) { off = I - s + 5; snprintf(addr, sizeof addr, off ? "add(%s,%u)" : "%s", sg, off); }
            else if (isg) { off = I - s; char a2[1100]; if (off) snprintf(a2, sizeof a2, "add(%s,%u)", sg, off); else setstr(a2, sizeof a2, sg); snprintf(addr, sizeof addr, "ripat(%s)", a2); if (gdelta) { char a3[1200]; snprintf(a3, sizeof a3, "add(%s,%lld)", addr, (long long)gdelta); setstr(addr, sizeof addr, a3); } }
            else { off = I - s; if (off) snprintf(addr, sizeof addr, "add(%s,%u)", sg, off); else setstr(addr, sizeof addr, sg); }
            setstr(expr, sizeof expr, addr); (void)F; (void)delta;
            setstr(rr[nrr++], 1100, expr);
        }
        // third recipe for call-return sites: k-th call to the swap routine inside the function
        if (issite) { char callee[80]; if (opt_get(sd->opts, "callee", callee, sizeof callee)) { int f = fn_of(R - 5); Seed *cs2 = NULL; for (int i = 0; i < NSD; i++) if (!strcmp(SD[i].id, callee)) cs2 = &SD[i]; if (f >= 0 && cs2) { int idx = 0, found = -1; for (int q = 0; q < NCL; q++) if (CL_TG[q] == (u32)cs2->rva && CL_AT[q] >= FN[f].b && CL_AT[q] < FN[f].e) { if (CL_AT[q] == R - 5) found = idx; idx++; }
                    char *a = fn_anchor(FN[f].b, hint, 1); char fx[700]; if (a) setstr(fx, sizeof fx, a); else { char *ps = fn_prologue_sig(FN[f].b); if (ps) snprintf(fx, sizeof fx, "fn(%s)", ps); else fx[0] = 0; }
                    if (found >= 0 && fx[0]) snprintf(rr[nrr++], 1100, "retaddr(nth(callsin(%s,$%s),%d))", fx, callee, found); } } }
    }
    else if (!strcmp(k, "fixed")) { char vs[40]; if (opt_get(sd->opts, "value", vs, sizeof vs)) e->expect = num(vs); e->opts[0] = 0; e->nr = 0; e->state = 0; return; }
    else if (!strcmp(k, "foot")) { char fnid[80] = "", bl[600] = ""; opt_get(sd->opts, "fn", fnid, sizeof fnid); opt_get(sd->opts, "blocks", bl, sizeof bl); snprintf(e->opts, sizeof e->opts, "fn=%s;blocks=%s", fnid, bl); Seed *fs = NULL; for (int i = 0; i < NSD; i++) if (!strcmp(SD[i].id, fnid)) fs = &SD[i];
        u32 bases[16]; int sizes[16], nb = 0; char tmp[600]; setstr(tmp, sizeof tmp, bl); char *sv = NULL; for (char *t = strtok_s(tmp, ",", &sv); t && nb < 16; t = strtok_s(NULL, ",", &sv)) { char *co = strchr(t, ':'); if (!co) continue; *co = 0; for (int i = 0; i < NSD; i++) if (!strcmp(SD[i].id, t)) bases[nb] = (u32)SD[i].rva; sizes[nb++] = atoi(co + 1); }
        int fi = fs ? fn_of((u32)fs->rva) : -1; if (fi >= 0) { int cnt = 0; e->expect = foot_hash(FN[fi].b, FN[fi].e, bases, sizes, nb, &cnt); fprintf(stderr, "  derive NOTE %s: footprint %d touched offsets, hash %llX\n", sd->id, cnt, (unsigned long long)e->expect); } e->nr = 0; e->state = 0; return; }
    else if (!strcmp(k, "string")) { char t[200]; if (opt_get(sd->opts, "text", t, sizeof t)) snprintf(rr[nrr++], 1100, "str(\"%s\")", t); }
    // validate each recipe against the reference
    e->nr = 0; for (int i = 0; i < nrr; i++) { char lab[8]; snprintf(lab, sizeof lab, "r%d", i + 1); if (validate_recipe(rr[i], want, sd->id, lab)) ent_set_r(e, e->nr, rr[i]); }
    if (e->nr == 0) fprintf(stderr, "  derive WARN %s: NO recipe validated\n", sd->id);
    else if (e->nr == 1 && strcmp(k, "import") && strcmp(k, "string")) fprintf(stderr, "  derive NOTE %s: only one recipe\n", sd->id);
    e->state = 0;
    // after the recipes are final, mark the entry as resolved the usual way so later entries can reference it with $ID
}
static void write_inventory(const char *path, const char *label) {
    FILE *f = fopen(path, "wb"); if (!f) die("cannot write %s", path); char sha[80]; sha256(D, DN, sha);
    fprintf(f, "# inventory.ini - GENERATED by `reportool --derive` from seeds.txt on the reference exe. Format: [ID] blocks of key=value; r1..r3 are the independent locator recipes (see README.md).\n# Do not hand-edit recipes: edit seeds.txt and re-run the derive step on the reference exe (stage22\\reference\\...).\n\n");
    fprintf(f, "[META]\nexe_sha256=%s\nlabel=%s\ngame_version=0.43.1\nimage_base=0x%llX\ntool_version=%s\n\n", sha, label, (unsigned long long)IMGBASE, TOOL_VERSION);
    for (int i = 0; i < NEN; i++) { Ent *e = &EN[i]; fprintf(f, "[%s]\nkind=%s\nrva=0x%llX\n", e->id, e->kind, (unsigned long long)e->rva); if (!strcmp(e->kind, "const")) fprintf(f, "size=%d\nexpect=%llu\n", e->size, (unsigned long long)e->expect); if (!strcmp(e->kind, "fixed") || !strcmp(e->kind, "foot")) fprintf(f, "expect=%llu\n", (unsigned long long)e->expect); if (e->opts[0]) fprintf(f, "opts=%s\n", e->opts);
        if (!strcmp(e->kind, "window")) fprintf(f, "len=%s\nfnv=0x%016llX\nmfnv=0x%016llX\n", e->lenstr, (unsigned long long)e->fnv, (unsigned long long)e->mfnv);
        if (e->modsig[0]) fprintf(f, "modsig=%s\n", e->modsig); if (e->role[0]) fprintf(f, "role=%s\n", e->role); fprintf(f, "features=%s\nfiles=%s\n", e->features, e->files); if (e->doc[0]) fprintf(f, "doc=%s\n", e->doc); if (e->note[0]) fprintf(f, "note=%s\n", e->note);
        for (int r = 0; r < e->nr; r++) fprintf(f, "r%d=%s\n", r + 1, e->rr[r]); fprintf(f, "\n"); }
    for (int i = 0; i < NENUMSEED; i++) { EnumFound *ef = find_enum(ENUMSEEDS[i]); if (!ef) { fprintf(stderr, "  derive WARN enum %s not found\n", ENUMSEEDS[i]); continue; } fprintf(f, "[ENUM %s]\nmembers=%s\n\n", ef->name, ef->members); }
    fclose(f);
}
static int main_derive(const char *seeds, const char *exe, const char *out, const char *label) {
    load_pe(exe); build_index(); build_locs(); dump_enums(); load_seeds(seeds);
    EN = (Ent *)calloc(1024, sizeof(Ent)); NEN = 0;
    for (int i = 0; i < NSD; i++) { Ent *e = &EN[NEN]; derive_entry(&SD[i], e); NEN++; }
    // final check: resolve all entries the normal way
    int bad = 0; for (int i = 0; i < NEN; i++) { resolve_ent(&EN[i]); if (EN[i].status != S_SAME) { fprintf(stderr, "  derive CHECK %s resolves to %s\n", EN[i].id, SNAME[EN[i].status]); bad++; } }
    write_inventory(out, label); printf("derived %d entries -> %s (%d not SAME on the reference)\n", NEN, out, bad); return bad ? 3 : 0;
}
// ---- debug helpers
static int main_dump(int argc, char **argv) {
    load_pe(argv[2]); build_index(); build_locs(); dump_enums(); const char *w = argv[3];
    if (!strcmp(w, "stats")) { printf("fn %d decoded %d desync %d uncovered_text_bytes %u xrefs %d calls %d locs %d imports %d enums %d text 0x%X-0x%X\n", NFN, DECODED, DESYNC, UNCOVERED, NXR, NCL, NLOC, NIMP, NEF, TB, TE); return 0; }
    if (!strcmp(w, "fn")) { u32 r = (u32)num(argv[4]); int f = fn_of(r); if (f < 0) { printf("not in a function\n"); return 1; } printf("fn 0x%X-0x%X size 0x%X chained %d\n", FN[f].b, FN[f].e, FN[f].e - FN[f].b, FN[f].chained); char *a = fn_anchor(FN[f].b, NULL, 1); printf("anchor: %s\nprologue: %s\n", a ? a : "(none)", fn_prologue_sig(FN[f].b)); return 0; }
    if (!strcmp(w, "xref")) { u32 t = (u32)num(argv[4]); for (int q = xt_lower(t); q < NXR && XT_TG[q] == t; q++) { int f = fn_of(XT_AT[q]); printf("0x%X in fn 0x%X\n", XT_AT[q], f >= 0 ? FN[f].b : 0); } return 0; }
    if (!strcmp(w, "loc")) { for (int i = 0; i < NLOC; i++) if (!strcmp(LOC[i].proc, argv[4])) { printf("%s %s:%d struct 0x%X refs:", LOC[i].proc, LOC[i].file, LOC[i].line, LOC[i].rva); for (int q = xt_lower(LOC[i].rva); q < NXR && XT_TG[q] == LOC[i].rva; q++) { int f = fn_of(XT_AT[q]); printf(" 0x%X(fn 0x%X)", XT_AT[q], f >= 0 ? FN[f].b : 0); } printf("\n"); } return 0; }
    if (!strcmp(w, "eval")) { FAILED = 0; Set s = eval_text(argv[4]); set_norm(&s); printf("%d result(s):", s.n); for (int i = 0; i < s.n && i < 40; i++) printf(" 0x%llX", (unsigned long long)s.v[i]); printf("\n"); if (FAILED) printf("%s\n", FAIL); return 0; }
    if (!strcmp(w, "desync")) { int hist[256] = { 0 }; int shown = 0, nbad = 0; for (int fi = 0; fi < NFN; fi++) { u32 b = FN[fi].b, e = FN[fi].e; u32 p = b; if (b < TB || e > TE) continue; while (p < e) { Ins h; u8 *q = ptr_(p, 16); if (!q) break; decode(q, &h); if (!h.ok || p + h.len > e) { hist[q[0]]++; nbad++; if (shown < 25) { shown++; printf("fn 0x%X at 0x%X: ", b, p); for (int i = 0; i < 12; i++) printf("%02X ", q[i]); printf(" len %d\n", h.len); } break; } p += h.len; } } printf("bad %d\n", nbad); for (int i = 0; i < 256; i++) if (hist[i]) printf("first byte %02X: %d\n", i, hist[i]); return 0; }
    if (!strcmp(w, "fnlist")) { u32 rd0 = 0, rd1 = 0; for (int i = 0; i < NSEC; i++) if (!strcmp(SEC[i].name, ".rdata")) { rd0 = SEC[i].va; rd1 = SEC[i].va + SEC[i].vsize; } for (int fi = 0; fi < NFN; fi++) { int nx = 0, nl = 0, nr = 0; int lo = 0, hi = NXR; while (lo < hi) { int m = (lo + hi) / 2; if (XR_AT[m] < FN[fi].b) lo = m + 1; else hi = m; } for (int k = lo; k < NXR && XR_AT[k] < FN[fi].e; k++) { nx++; if (loc_at(XR_TG[k]) >= 0) nl++; if (XR_TG[k] >= rd0 && XR_TG[k] < rd1) nr++; } printf("0x%X 0x%X %d %d %d %d\n", FN[fi].b, FN[fi].e, FN[fi].chained, nx, nl, nr); } return 0; }
    if (!strcmp(w, "enum")) { for (int i = 0; i < NEF; i++) if (!argv[4] || strstr(EF[i].name, argv[4])) printf("%s: %s\n", EF[i].name, EF[i].members); return 0; }
    if (!strcmp(w, "bytes")) { u32 r = (u32)num(argv[4]); int n = (int)num(argv[5]); u8 *p = ptr_(r, n); if (!p) return 1; for (int i = 0; i < n; i++) printf("%02X%s", p[i], (in_text(r + i) && MK[r + i - TB]) ? "*" : " "); printf("\n"); return 0; }
    if (!strcmp(w, "imports")) { for (int i = 0; i < NIMP; i++) printf("0x%X %s!%s\n", IMP[i].slot, IMP[i].dll, IMP[i].name); return 0; }
    if (!strcmp(w, "findstr")) { Set s = { 0 }; strocc(argv[4], &s); for (int i = 0; i < s.n; i++) printf("0x%llX\n", (unsigned long long)s.v[i]); return 0; }
    if (!strcmp(w, "instrs")) { u32 r = (u32)num(argv[4]); int n = (int)num(argv[5]); u32 p = r; for (int i = 0; i < n && ilen(p); i++) { printf("0x%X len %d\n", p, ilen(p)); p += ilen(p); } return 0; }
    (void)argc; return 1;
}
int main(int argc, char **argv) {
    if (argc >= 2 && !strcmp(argv[1], "--dump") && argc >= 4) return main_dump(argc, argv);
    const char *exe = NULL, *inv = NULL, *out = ".", *label = "", *seeds = NULL; int spans = 0, quiet = 0;
    for (int i = 1; i < argc; i++) { if (!strcmp(argv[i], "--inventory") && i + 1 < argc) inv = argv[++i]; else if (!strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i]; else if (!strcmp(argv[i], "--label") && i + 1 < argc) label = argv[++i];
        else if (!strcmp(argv[i], "--derive") && i + 1 < argc) seeds = argv[++i]; else if (!strcmp(argv[i], "--spans")) spans = 1; else if (!strcmp(argv[i], "--quiet")) quiet = 1; else if (argv[i][0] != '-' && !exe) exe = argv[i]; else { fprintf(stderr, "unknown argument %s\n", argv[i]); return 9; } }
    if (!exe) { fprintf(stderr, "usage: reportool <exe> [--inventory f] [--out dir] [--label L] [--spans] [--quiet]\n       reportool --derive seeds.txt <exe> --out inventory.ini [--label L]\n"); return 9; }
    if (seeds) return main_derive(seeds, exe, out, label[0] ? label : "0.43.1");
    if (!inv) { static char p[600]; char *sl = strrchr(argv[0], '\\'); if (!sl) sl = strrchr(argv[0], '/'); if (sl) { size_t n = sl - argv[0] + 1; memcpy(p, argv[0], n); p[n] = 0; } else p[0] = 0; strcat(p, "inventory.ini"); inv = p; }
    return main_scan(exe, inv, out, label, spans, quiet);
}


