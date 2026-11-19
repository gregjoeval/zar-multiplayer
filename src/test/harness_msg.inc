// harness_msg.inc (stage 17; first written in stage 16) - included by stub-harness.c: runs the REAL hook wrappers and bodies of msghook.h (msg_layer_hook, msg_tr_hook, the main-thread / context / flash-owner logic,
// the status-line argument patch) installed with the real MinHook on synthetic stand-ins of the game's three functions, against fake game memory G (offsets = the game's RVAs).
//   fake_layer  = the per-frame draw layer (records the Context it was called with),
//   fake_say    = coop_say (HUD mode: sets the flash timer / length like the game; menu mode: records a menu status line; optionally faults),
//   fake_tr     = tr_format (reads the named-argument pairs the way the game does and writes "CO-OP  with {name}  {ms} ms" / "{name}  CONNECTED" into its own ring buffer).
#define MSGT_RING 4096
static char g_msgt_ring[MSGT_RING];
static volatile int fl_calls; static void *fl_ctx;
static int say_n; static char say_text[32][NTC_TXT]; static void *say_ctx[32]; static int say_menu[32]; static int say_fault; static char menu_line[NTC_TXT];
static __attribute__((noinline)) void fake_layer(void *a, void *b, void *ctx) { (void)a; (void)b; fl_ctx = ctx; fl_calls++; __asm__ volatile("" ::: "memory"); }
static __attribute__((noinline)) void fake_say(const void *slice, void *ctx) {
    if (say_fault) { *(volatile int *)0 = 1; }
    const struct { const char *p; int64_t n; } *s = slice; int64_t mode = *(int64_t *)(G + MSG_RVA_MODE);
    if (say_n < 32) { memcpy(say_text[say_n], s->p, (size_t)s->n); say_text[say_n][s->n] = 0; say_ctx[say_n] = ctx; say_menu[say_n] = (mode & ~4ll) == 0; say_n++; }
    if ((mode & ~4ll) == 0) { memcpy(menu_line, s->p, (size_t)s->n); menu_line[s->n] = 0; *(int64_t *)(G + MSG_RVA_MENU_LINE) = (int64_t)(uintptr_t)menu_line; *(int64_t *)(G + MSG_RVA_MENU_LINE + 8) = s->n; }      // (the game keeps the persistent line in {ptr, len})
    else { float d = 4.0f; memcpy(G + MSG_RVA_FLASH_REM, &d, 4); *(int64_t *)(G + MSG_RVA_FLASH_LEN) = s->n; }
}
static int tr_calls; static const char *tr_keytext;
static __attribute__((noinline)) void fake_tr(void *out_, const void *key, void *args_, void *ctx) {
    (void)ctx; tr_calls++; struct { char *p; int64_t n; } *out = out_; const TrArgs *a = args_;
    char nm[80] = "", ms[24] = ""; for (int64_t i = 0; i < a->len; i++) { const TrArg *p = &a->ptr[i]; char k[8] = ""; memcpy(k, (const void *)(uintptr_t)p->kptr, (size_t)p->klen < 7 ? (size_t)p->klen : 7);
        if (!strcmp(k, "name")) { memcpy(nm, (const void *)(uintptr_t)p->vptr, (size_t)p->vlen); nm[p->vlen] = 0; } else if (!strcmp(k, "ms")) { memcpy(ms, (const void *)(uintptr_t)p->vptr, (size_t)p->vlen); ms[p->vlen] = 0; } }
    static int pos; char t[200]; int n = key == g_msg_key[0] ? snprintf(t, sizeof t, "CO-OP  with %s  %s ms", nm, ms) : key == g_msg_key[1] ? snprintf(t, sizeof t, "%s  CONNECTED", nm) : snprintf(t, sizeof t, "other %s", nm);
    if (pos + n + 1 > MSGT_RING) pos = 0; memcpy(g_msgt_ring + pos, t, (size_t)n + 1); out->p = g_msgt_ring + pos; out->n = n; pos += n + 1;
}
static char kobj_conn[32], kobj_globe[32], kobj_other[32];
static void msgt_roster(int self, int mask, const char *n0, const char *n1, const char *n2, const char *n3) {
    Roster r; memset(&r, 0, sizeof r); const char *nm[4] = { n0, n1, n2, n3 };
    for (int i = 0; i < 4; i++) if (mask >> i & 1) { r.present[i] = 1; r.count++; strncpy(r.name[i], nm[i], NAME_MAX); }
    EnterCriticalSection(&g_ntc_cs); ntc_roster(&g_ntc, self, &r, (int64_t)GetTickCount64()); LeaveCriticalSection(&g_ntc_cs);
}
static __attribute__((noinline)) void msgt_frame(void *ctx) { void (*volatile f)(void *, void *, void *) = fake_layer; f(NULL, NULL, ctx); __asm__ volatile("" ::: "memory"); }      // = the frame function's call site
static __attribute__((noinline)) void msgt_other_caller(void *ctx) { void (*volatile f)(void *, void *, void *) = fake_layer; f(NULL, NULL, ctx); __asm__ volatile("" ::: "memory"); }    // = any of the 7 other callers of free_all
static int msgt_call_tr(const void *key, TrArgs *sl, char *res, size_t cap) {      // returns 1 if the pair values were left as they were
    TrArg before[4]; memcpy(before, sl->ptr, sizeof(TrArg) * (size_t)sl->len); struct { const char *p; int64_t n; } out = { 0, 0 };
    void (*f)(void *, const void *, void *, void *) = (void (*)(void *, const void *, void *, void *))(void *)fake_tr; f(&out, key, sl, NULL);
    size_t n = (size_t)out.n < cap - 1 ? (size_t)out.n : cap - 1; memcpy(res, out.p, n); res[n] = 0;
    return !memcmp(before, sl->ptr, sizeof(TrArg) * (size_t)sl->len);
}
static DWORD WINAPI msgt_other_thread(LPVOID p) { fl_calls += 0; msgt_frame(p); char r[200]; TrArg a[2] = { { (uint64_t)(uintptr_t)"name", 4, (uint64_t)(uintptr_t)"Zed", 3 }, { (uint64_t)(uintptr_t)"ms", 2, (uint64_t)(uintptr_t)"7", 1 } }; TrArgs s = { a, 2 }; msgt_call_tr(g_msg_key[0], &s, r, sizeof r); strcpy((char *)p + 64, r); return 0; }
static void msg_tests(void) {
    printf("-- messages: the real hooks (msg_layer_hook / msg_tr_hook) on stand-in game functions\n");
    InitializeCriticalSection(&g_ntc_cs); ntc_init(&g_ntc, ROLE_HOST, "hunter2");
    g_msg_say = fake_say; g_msg_key[0] = kobj_conn; g_msg_key[1] = kobj_globe; g_msg_lo = (uint64_t)(uintptr_t)G; g_msg_hi = g_msg_lo + sizeof G; g_msg_site_lo = (uintptr_t)(void *)msgt_frame; g_msg_site_hi = g_msg_site_lo + 0x60;
    uint64_t ctxbuf[8] = { (uint64_t)(uintptr_t)G + 0x3d70, 0, (uint64_t)(uintptr_t)G + 0xf480, 0, 0, 0, 0, 0 };
    MH_STATUS s1 = MH_CreateHook((void *)fake_layer, (void *)msg_layer_hook, (void **)&o_msg_layer), s2 = MH_CreateHook((void *)fake_tr, (void *)msg_tr_hook, (void **)&o_msg_tr);
    CHECK(s1 == MH_OK && s2 == MH_OK, "hooks created: %s %s", MH_StatusToString(s1), MH_StatusToString(s2));
    CHECK(MH_EnableHook((void *)fake_layer) == MH_OK && MH_EnableHook((void *)fake_tr) == MH_OK, "hooks enabled");
    InterlockedExchange(&g_msg_state, 1);
    *(int64_t *)(G + MSG_RVA_MODE) = 2;                                                // a HUD screen
    char res[200]; TrArg a[2]; TrArgs sl = { a, 2 }; const char *vals = "Carol";
    #define MSGT_ARGS() do { a[0].kptr = (uint64_t)(uintptr_t)"name"; a[0].klen = 4; a[0].vptr = (uint64_t)(uintptr_t)vals; a[0].vlen = 5; a[1].kptr = (uint64_t)(uintptr_t)"ms"; a[1].klen = 2; a[1].vptr = (uint64_t)(uintptr_t)"42"; a[1].vlen = 2; sl.len = 2; } while (0)
    // 1) host + 1 guest: nothing happens, text passes through
    msgt_roster(0, 1, "Host", "", "", ""); msgt_roster(0, 3, "Carol", "Bob", "", "");
    msgt_frame(ctxbuf); CHECK(fl_calls == 1 && fl_ctx == ctxbuf, "the game's layer still runs, with the same Context");
    Sleep(1400); msgt_frame(ctxbuf); CHECK(say_n == 0, "2 players: no notice (%d)", say_n);
    MSGT_ARGS(); int same = msgt_call_tr(g_msg_key[0], &sl, res, sizeof res); CHECK(same && !strcmp(res, "CO-OP  with Carol  42 ms"), "2 players: status line untouched: '%s'", res);
    CHECK(g_mst.tr_patched == 0 && g_mst.tr_hit == 1, "tr hook saw the call, patched nothing");
    // 2) a third player joins: after the settle time exactly one notice, called with THIS frame's Context, on the main thread
    msgt_roster(0, 7, "Carol", "Bob", "Dan", ""); msgt_frame(ctxbuf); CHECK(say_n == 0, "settle time: not yet");
    Sleep(1400); msgt_frame(ctxbuf); CHECK(say_n == 1 && !strcmp(say_text[0], "MULTIPLAYER: Dan joined - 3 players") && say_ctx[0] == ctxbuf && !say_menu[0], "notice through coop_say with the frame's Context: '%s'", say_text[0]);
    msgt_frame(ctxbuf); msgt_frame(ctxbuf); CHECK(say_n == 1, "no duplicate on the next frames");
    // 3) status lines: {name} replaced for exactly the two keys, restored right after, wording around it from the game's own template
    { int lt[NG_MAX + 1] = { -1, 12, 38, -1, -1, -1, -1, -1 }; EnterCriticalSection(&g_ntc_cs); ntc_lat_set(&g_ntc, lt, (int64_t)GetTickCount64()); LeaveCriticalSection(&g_ntc_cs); }
    MSGT_ARGS(); same = msgt_call_tr(g_msg_key[0], &sl, res, sizeof res); CHECK(same && !strcmp(res, "CO-OP  with Dan 38 ms, Bob  42 ms"), "in-game line, host view (the game's own ms completes the last entry): '%s'", res);
    MSGT_ARGS(); sl.len = 1; same = msgt_call_tr(g_msg_key[1], &sl, res, sizeof res); CHECK(same && !strcmp(res, "Carol  CONNECTED"), "globe line (the green box): exactly the game's own text: '%s'", res);
    MSGT_ARGS(); same = msgt_call_tr(kobj_other, &sl, res, sizeof res); CHECK(same && !strcmp(res, "other Carol"), "any other key: untouched: '%s'", res);
    MSGT_ARGS(); a[0].kptr = (uint64_t)(uintptr_t)"nom"; same = msgt_call_tr(g_msg_key[0], &sl, res, sizeof res); CHECK(same && !strstr(res, "players"), "no argument called name: untouched: '%s'", res);
    CHECK(g_mst.tr_patched == 1, "one substitution counted (the globe line is never patched) (%llu)", (unsigned long long)g_mst.tr_patched);
    for (int i = 0; i < 20000; i++) { MSGT_ARGS(); msgt_call_tr(g_msg_key[0], &sl, res, sizeof res); } CHECK(!strcmp(res, "CO-OP  with Dan 38 ms, Bob  42 ms"), "20000 calls: stable");
    // 4) the game's own flash is on screen: a queued notice waits (even after the minimum display time), shows when the game's flash is over
    Sleep(NTC_MIN_SHOW_MS + 200);
    { float z = 0.f; memcpy(G + MSG_RVA_FLASH_REM, &z, 4); } msgt_frame(ctxbuf);                  // (the real game counts the timer down every frame: our notice's flash is over)
    msgt_roster(0, 15, "Carol", "Bob", "Dan", "Eve"); Sleep(1400);
    { float f = 3.0f; memcpy(G + MSG_RVA_FLASH_REM, &f, 4); *(int64_t *)(G + MSG_RVA_FLASH_LEN) = 20; }          // the game starts a flash (timer jumps up)
    msgt_frame(ctxbuf); msgt_frame(ctxbuf); CHECK(say_n == 1 && g_mst.flash_game >= 1, "game flash on screen: the notice waits (%d shown, %llu game flashes seen)", say_n, (unsigned long long)g_mst.flash_game);
    { float f = 0.f; memcpy(G + MSG_RVA_FLASH_REM, &f, 4); } msgt_frame(ctxbuf);
    CHECK(say_n == 2 && !strcmp(say_text[1], "MULTIPLAYER: Eve joined - 4 players"), "flash over: shown: '%s'", say_n > 1 ? say_text[1] : "-");
    // 5) a notice of this mod (flash timer set by coop_say) is not mistaken for the game's flash: the next one is spaced by the minimum display time only
    Sleep(NTC_MIN_SHOW_MS + 200); msgt_roster(0, 7, "Carol", "Bob", "Dan", "Eve"); Sleep(100); msgt_frame(ctxbuf);
    CHECK(say_n == 3 && !strcmp(say_text[2], "MULTIPLAYER: Eve left - 3 players"), "own flash is not 'the game's': leave notice shown after the minimum time: '%s'", say_n > 2 ? say_text[2] : "-");
    // 6) menu-type screens (mode 0 / 4): the notice goes to coop_say as well (the game turns it into its persistent menu status line)
    Sleep(NTC_MIN_SHOW_MS + 200); *(int64_t *)(G + MSG_RVA_MODE) = 0; msgt_roster(0, 15, "Carol", "Bob", "Dan", "Eve"); Sleep(1400); msgt_frame(ctxbuf);
    CHECK(say_n == 4 && say_menu[3] && !strcmp(menu_line, "MULTIPLAYER: Eve joined - 4 players"), "menu screen: '%s'", menu_line);
    *(int64_t *)(G + MSG_RVA_MODE) = 4; Sleep(NTC_MIN_SHOW_MS + 200); msgt_roster(0, 7, "Carol", "Bob", "Dan", "Eve"); Sleep(100); msgt_frame(ctxbuf); CHECK(say_n == 5 && say_menu[4], "mode 4 is menu-type too");
    // 6b) the persistent blue line settles on the roster summary once the notice has had its time - but never over a message the game wrote itself, and never in a HUD mode
    { int b = say_n; Sleep(NTC_SUM_DELAY_MS + 400); msgt_frame(ctxbuf);
      CHECK(say_n == b + 1 && say_menu[b] && !strcmp(say_text[b], "MULTIPLAYER: 3 players - Carol (host), Bob, Dan") && !strcmp(menu_line, say_text[b]) && g_mst.summary == 1, "menu line: roster summary after the notice: '%s'", menu_line);
      msgt_frame(ctxbuf); msgt_frame(ctxbuf); CHECK(say_n == b + 1, "written once, not every frame");
      Sleep(NTC_MIN_SHOW_MS + 200); msgt_roster(0, 15, "Carol", "Bob", "Dan", "Eve"); Sleep(1400); msgt_frame(ctxbuf); CHECK(say_n == b + 2 && strstr(say_text[b + 1], "Eve joined"), "next join: a notice again: '%s'", say_text[b + 1]);
      char gm[] = "MULTIPLAYER: the game's own message"; *(int64_t *)(G + MSG_RVA_MENU_LINE) = (int64_t)(uintptr_t)gm; *(int64_t *)(G + MSG_RVA_MENU_LINE + 8) = (int64_t)strlen(gm);     // the game replaces the line itself
      Sleep(NTC_SUM_DELAY_MS + 400); msgt_frame(ctxbuf); msgt_frame(ctxbuf); CHECK(say_n == b + 2 && g_mst.summary_blocked >= 1 && !strcmp((const char *)(uintptr_t)*(int64_t *)(G + MSG_RVA_MENU_LINE), gm), "the game's own message on the line: the summary waits, nothing is overwritten");
      *(int64_t *)(G + MSG_RVA_MENU_LINE + 8) = 0; msgt_frame(ctxbuf); CHECK(say_n == b + 3 && strstr(say_text[b + 2], "4 players - Carol (host), Bob, Dan, Eve"), "line empty again: the summary is written: '%s'", say_text[b + 2]);
      *(int64_t *)(G + MSG_RVA_MODE) = 2; Sleep(NTC_MIN_SHOW_MS + 200); msgt_roster(0, 7, "Carol", "Bob", "Dan", ""); Sleep(1400); msgt_frame(ctxbuf);       // HUD mode: the leave notice is a flash; no summary is ever written there
      int c = say_n; Sleep(NTC_SUM_DELAY_MS + 400); msgt_frame(ctxbuf); CHECK(say_n == c && g_mst.summary == 2, "HUD screen: no summary");
      *(int64_t *)(G + MSG_RVA_MODE) = 4; msgt_frame(ctxbuf); CHECK(say_n == c + 1 && strstr(say_text[c], "3 players - Carol (host), Bob, Dan"), "back on a menu screen: the line (still ours) settles on the new summary: '%s'", say_text[c]); }
    *(int64_t *)(G + MSG_RVA_MODE) = 2;
    // 7) another thread: the layer / status hooks pass straight through
    int s7 = 0; { char buf[256] = ""; uint64_t ot = g_mst.other_thread; msgt_roster(0, 15, "Carol", "Bob", "Dan", "Eve"); Sleep(NTC_MIN_SHOW_MS + 1400);
      int before = say_n; s7 = before; HANDLE th = CreateThread(NULL, 0, msgt_other_thread, buf, 0, NULL); WaitForSingleObject(th, 5000); CloseHandle(th);
      CHECK(g_mst.other_thread == ot + 1 && say_n == before, "another thread: no notice from it (%d vs %d)", say_n, before); CHECK(!strcmp(buf + 64, "CO-OP  with Zed  7 ms"), "another thread: status line text untouched: '%s'", buf + 64); }
    msgt_frame(ctxbuf); CHECK(say_n == s7 + 1, "the main thread shows the waiting notice: %d", say_n);
    // 8) a Context pointer that is not an Odin context: nothing is called, the notice stays queued
    { uint64_t junk[8] = { 1, 2, 3, 4, 5, 6, 7, 8 }; Sleep(NTC_MIN_SHOW_MS + 200); msgt_roster(0, 7, "Carol", "Bob", "Dan", "Eve"); Sleep(100); int b = say_n; msgt_frame(junk); CHECK(say_n == b && g_mst.badctx == 1 && fl_ctx == junk, "bad Context: no call, game layer still runs");
      msgt_frame(ctxbuf); CHECK(say_n == b + 1, "good Context later: shown"); }
    // 9) the key as a player name: never in a notice or the status line, via the whole chain
    { Sleep(NTC_MIN_SHOW_MS + 200); msgt_roster(0, 3, "Carol", "Bob", "", ""); msgt_frame(ctxbuf);                         // back to 2 players ("Dan left")
      Sleep(NTC_MIN_SHOW_MS + 200); msgt_roster(0, 7, "Carol", "Bob", "hunter2", ""); Sleep(1400); int b = say_n; msgt_frame(ctxbuf);
      CHECK(say_n == b + 1 && !strstr(say_text[b], "hunter2") && !strcmp(say_text[b], "MULTIPLAYER: Guest 2 joined - 3 players"), "key-as-name masked in the notice: '%s'", say_text[b]);
      MSGT_ARGS(); msgt_call_tr(g_msg_key[0], &sl, res, sizeof res); CHECK(!strstr(res, "hunter2") && strstr(res, "Guest 2"), "and in the status line: '%s'", res); }
    // 9b) free_all called from any OTHER place (7 other callers), or on a screen mode that cannot show the message: nothing is shown, the game's call still runs
    { msgt_roster(0, 15, "Carol", "Bob", "Dan", "Eve"); Sleep(NTC_MIN_SHOW_MS + 1400); int b = say_n, c = fl_calls; msgt_other_caller(ctxbuf); CHECK(say_n == b && fl_calls == c + 1 && g_mst.other_site == 1, "another caller of the hooked function: ignored (%llu)", (unsigned long long)g_mst.other_site);
      *(int64_t *)(G + MSG_RVA_MODE) = 3; msgt_frame(ctxbuf); msgt_frame(ctxbuf); CHECK(say_n == b && g_mst.held_mode == 2, "mode 3 (not known to draw the message): the notice waits (%llu)", (unsigned long long)g_mst.held_mode);
      *(int64_t *)(G + MSG_RVA_MODE) = 2; msgt_frame(ctxbuf); CHECK(say_n == b + 1 && !strcmp(say_text[b], "MULTIPLAYER: Eve joined - 4 players"), "back on a HUD screen: shown: '%s'", say_text[b]); msgt_roster(0, 7, "Carol", "Bob", "Dan", ""); Sleep(NTC_MIN_SHOW_MS + 200); msgt_frame(ctxbuf); }
    // 10) an exception inside the game routine: the feature switches itself off with one log line, the game's own layer keeps running, status lines pass through
    { Sleep(NTC_MIN_SHOW_MS + 200); msgt_roster(0, 3, "Carol", "Bob", "", ""); say_fault = 1; int calls = fl_calls, nl = g_nlog; msgt_frame(ctxbuf);
      CHECK(g_msg_state == 2 && fl_calls == calls + 1 && g_nlog > nl, "fault in coop_say: disabled (%ld), game layer still ran", (long)g_msg_state);
      say_fault = 0; int b = say_n; Sleep(NTC_MIN_SHOW_MS + 100); msgt_frame(ctxbuf); CHECK(say_n == b, "disabled: nothing more is shown");
      msgt_roster(0, 7, "Carol", "Bob", "Dan", ""); MSGT_ARGS(); same = msgt_call_tr(g_msg_key[0], &sl, res, sizeof res); CHECK(same && !strcmp(res, "CO-OP  with Carol  42 ms"), "disabled: status line is the game's own: '%s'", res); }    CHECK(MH_DisableHook((void *)fake_layer) == MH_OK && MH_DisableHook((void *)fake_tr) == MH_OK, "hooks removed again");
    printf("-- messages: %llu layer calls, %llu notices shown, %llu status substitutions\n", (unsigned long long)g_mst.layer, (unsigned long long)g_mst.shown, (unsigned long long)g_mst.tr_patched);
}
