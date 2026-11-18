// ovlhook.h (stage 19, mod 17.0) - the in-game panel inside the game process (role = menu only; included by zarhook.c after runtime.h).
//
// WHAT IT INSTALLS (all on / for the game's MAIN thread, no thread of its own while the panel works):
//   * ONE MinHook hook on the game's sokol event callback (rva 0x448F70; verified: 0x170 code bytes by FNV, the callback slot of sokol's state 0x6F0698 holds exactly that pointer, and the
//     event-struct fill code of _sapp_call_event 0x4BBAA0). The callback returns VOID (stage 15 said "consumed is its bool return": wrong); "consumed" = our hook does not call the original.
//   * ONE vtable patch on the game's D3D11 swap chain (global 0x6F0E08, found and verified at run time: IDXGISwapChain::GetDesc must agree with the game's own width / height / window globals):
//     slot 8 = Present (the game calls it through [vtbl + 0x40] at rva 0x4BD191 in the main loop and 0x4BC23B in the resize paint; both bytes windows verified by FNV). A vtable patch (a data write, not
//     code) chains cleanly with anything else that hooks Present (the Steam overlay patches dxgi's code; we call whatever pointer was in the slot).
//   * the draw runs inside the Present hook, BEFORE the game's own Present call: after the game's frame callback has drawn everything, on the game's device and immediate context.
// Nothing is cached about the back buffer: each visible frame gets the buffer with GetBuffer(0), makes a render-target view, draws, and releases both before Present runs (ResizeBuffers therefore never
// finds a reference of ours). Zero work when the panel is closed and the game is not on a menu-type screen (one memory read per frame).
// Any exception / API failure / unsupported surface switches the overlay off for the session with one log line, a title tag and the hotkey fallback (a plain message box).
#ifndef OVLHOOK_H
#define OVLHOOK_H
#include "ovlgfx.h"
#include <dxgi.h>

#define OVL_RVA_EVENT 0x448F70u
#define OVL_LEN_EVENT 0x170u
#define OVL_FNV_EVENT 0xD942256739C76A44ULL
#define OVL_RVA_CALLEV 0x4BBAA0u
#define OVL_LEN_CALLEV 0xF1u
#define OVL_FNV_CALLEV 0xE39D15064077A007ULL
#define OVL_RVA_PRESENT_SITE 0x4BD163u          // mov rcx,[swapchain]; mov rax,[rcx]; call [rax+0x40] (main loop)
#define OVL_LEN_PRESENT_SITE 0x3Au
#define OVL_FNV_PRESENT_SITE 0x8F8B8F3DF0D8091EULL
#define OVL_RVA_EVSLOT 0x6F0698u                // sokol: desc.event_cb
#define OVL_RVA_SC 0x6F0E08u                    // the swap chain
#define OVL_RVA_HWND 0x6F0B50u
#define OVL_RVA_FBW 0x6F0884u
#define OVL_RVA_FBH 0x6F0888u
enum { OS_OFF = 0, OS_PENDING = 1, OS_ACTIVE = 2, OS_FAILED = 3 };

typedef struct {
    volatile LONG state; char why[160];
    Ui ui; OvlGfx gfx; ZarSnapshot snap; int snap_valid; int prefilled; int64_t last_seq;
    void **vtbl; void *sc; HRESULT (STDMETHODCALLTYPE *orig_present)(void *, UINT, UINT);
    int present_installed, ev_installed, ev_slot_ok; unsigned long long frames_pump, present_calls, present_drawn, ev_seen, ev_consumed, fail_inject; int pending_frames;
    int64_t cost_closed_us_x100, cost_open_us_x100; unsigned long long n_closed, n_open; int64_t cost_open_max_us;
    int fbw, fbh; int fmt; int linear;
    struct { int type, key, ch, mods, btn; float mx, my; int ww, wh, fw, fh; } last_ev;
    char clip_last[8]; unsigned long long clips;
    // requests from the debug pipe (any thread) -> main thread
    CRITICAL_SECTION cs; UiEv inj[16]; int ninj; int req_open, req_close; char req_shot[64]; volatile LONG shot_state; char shot_msg[200];
    char pub[2400]; int force_fail; int shown_once;
} OvlCtx;
static OvlCtx g_ovl; static volatile LONG g_ovl_cs_ready;
static void (*o_ovl_event)(const void *);
static char g_ovl_note_dummy;

static int64_t ovl_qpc_x100(void) { static LARGE_INTEGER fq; LARGE_INTEGER c; if (!fq.QuadPart) QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&c); return (int64_t)((double)c.QuadPart * 1e8 / (double)fq.QuadPart); }
static void ovl_logf(const char *fmt, ...) { char b[400]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a); logf_("OVL %s", b); }

// ---------------------------------------------------------------- fallback (hotkey -> plain message box)
static int ovl_vk_of(int key) { if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) return key; if (key >= UK_F1 && key <= UK_F12) return 0x70 + key - UK_F1; switch (key) { case UK_INSERT: return 0x2D; case UK_HOME: return 0x24; case UK_END: return 0x23; case UK_PGUP: return 0x21; case UK_PGDN: return 0x22; case UK_PAUSE: return 0x13; } return 0; }
static DWORD WINAPI ovl_fallback_thread(LPVOID unused) {
    (void)unused; int vk = ovl_vk_of(g_ovl.ui.hotkey); if (!vk) return 0; int was = 0;
    for (;;) {
        Sleep(60);
        HWND fg = GetForegroundWindow(); DWORD pid = 0; if (fg) GetWindowThreadProcessId(fg, &pid); if (pid != GetCurrentProcessId()) { was = 0; continue; }
        int down = (GetAsyncKeyState(vk) & 0x8000) != 0;
        int need_c = (g_ovl.ui.hotmods & UM_CTRL) != 0, need_s = (g_ovl.ui.hotmods & UM_SHIFT) != 0;
        int mods_ok = ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0) == need_c && ((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0) == need_s && !(GetAsyncKeyState(VK_MENU) & 0x8000);
        if (down && mods_ok && !was) {
            wchar_t msg[1400]; wchar_t why[200]; MultiByteToWideChar(CP_UTF8, 0, g_ovl.why, -1, why, 200);
            swprintf(msg, 1400, L"The in-game co-op panel is not available in this session.\n(Reason: %ls)\n\n"
                     L"You can still play co-op without it:\n\n"
                     L"TO HOST: open the folder  mods\\zar-coop  inside the game folder and double-click \"Host a session.cmd\". It prepares a zip file for your friends and the settings for you (README.txt, section HOSTING THE OLD WAY).\n\n"
                     L"TO JOIN: ask the host for the guest zip, drag everything in it into the game folder and start the game.\n\n"
                     L"The settings file is mods\\zar-coop\\zar.ini (role = host or guest, host = address, key = password). More: mods\\zar-coop\\README.txt", why);
            MessageBoxW(NULL, msg, L"Zombies Aren't Real - co-op panel not available", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
        }
        was = down && mods_ok;
    }
}
static void ovl_start_fallback(void) {
    static volatile LONG started; if (InterlockedExchange(&started, 1)) return;
    snprintf(g_ovl_note, sizeof g_ovl_note, "overlay off");
    rt_ensure_label_thread(); title_update();
    HANDLE t = CreateThread(NULL, 0, ovl_fallback_thread, NULL, 0, NULL); if (t) CloseHandle(t);
}
static void ovl_fault(const char *why) {
    if (InterlockedExchange(&g_ovl.state, OS_FAILED) == OS_FAILED) return;
    snprintf(g_ovl.why, sizeof g_ovl.why, "%s", why);
    ovl_logf("DISABLED for this session: %s. The game itself is unaffected; the co-op API (zar.ini / debug pipe) still works. The hotkey now opens a message box that explains the ini / guest-zip route.", why);
    g_ovl.ui.open = 0; ovl_start_fallback();
}

// ---------------------------------------------------------------- clipboard (only on an explicit Copy / Paste by the player)
static int ovl_clip_set(const char *text) {
    int ok = 0; HWND hw = (HWND)(uintptr_t)msg_rd_i64(g_base + OVL_RVA_HWND);
    for (int i = 0; i < 8 && !ok; i++) {
        if (OpenClipboard(IsWindow(hw) ? hw : NULL)) {
            size_t n = strlen(text); HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (n + 1) * 2);
            if (h) { wchar_t *w = (wchar_t *)GlobalLock(h); if (w) { for (size_t k = 0; k < n; k++) w[k] = (unsigned char)text[k]; w[n] = 0; GlobalUnlock(h); EmptyClipboard(); if (SetClipboardData(CF_UNICODETEXT, h)) ok = 1; else GlobalFree(h); } else GlobalFree(h); }
            CloseClipboard();
        } else Sleep(15);
    }
    if (ok) g_ovl.clips++; return ok;
}
static int ovl_clip_get(char *out, size_t cap) {      // text only, ASCII subset, length capped
    int ok = 0; out[0] = 0; HWND hw = (HWND)(uintptr_t)msg_rd_i64(g_base + OVL_RVA_HWND);
    for (int i = 0; i < 8 && !ok; i++) {
        if (OpenClipboard(IsWindow(hw) ? hw : NULL)) {
            if (IsClipboardFormatAvailable(CF_UNICODETEXT)) { HANDLE h = GetClipboardData(CF_UNICODETEXT); if (h) { const wchar_t *w = (const wchar_t *)GlobalLock(h); if (w) { size_t n = 0; while (w[n] && n < 600) n++; size_t o = 0; for (size_t k = 0; k < n && o + 1 < cap; k++) out[o++] = (w[k] < 256) ? (char)w[k] : '?'; out[o] = 0; GlobalUnlock(h); ok = 1; } } }
            else ok = 1;
            CloseClipboard();
        } else Sleep(15);
    }
    return ok;
}

// ---------------------------------------------------------------- actions of the panel -> the mod's API
static void ovl_perform(const UiAct *a, int64_t now) {
    Ui *u = &g_ovl.ui; const ZarSnapshot *s = &g_ovl.snap; char buf[512];
    switch (a->kind) {
    case UA_HOST: {
        char key[KEY_MAX + 1]; snprintf(key, sizeof key, "%s", u->hpass.t); if (!key[0]) zar_generate_key(key, sizeof key);
        int rc = zar_host(API_DEFAULT_PORT, a->arg ? 1 : 0, key); memset(key, 0, sizeof key);
        if (rc) ui_msg(u, UC_ERR, now, "%s", ui_fail_text(rc)); else { zar_host_key(u->host_key, sizeof u->host_key); u->show_k = 0; }
        ovl_logf("panel: HOST clicked (%s) -> %s", a->arg ? "friends on other PCs" : "this PC only", ap_fail_name(rc)); break; }
    case UA_JOIN: {
        int rc = zar_join(u->addr.t, u->pass.t); if (rc) ui_msg(u, UC_ERR, now, "%s", ui_fail_text(rc));
        ovl_logf("panel: JOIN clicked -> %s", ap_fail_name(rc)); break; }
    case UA_LEAVE: { int rc = zar_leave(); ovl_logf("panel: LEAVE / STOP clicked -> %s", ap_fail_name(rc)); break; }
    case UA_CANCEL: { int rc = zar_cancel(); ovl_logf("panel: CANCEL clicked -> %s", ap_fail_name(rc)); break; }
    case UA_NEWKEY: { char k[KEY_MAX + 1]; zar_generate_key(k, sizeof k); ui_set_hostpass(u, k); memset(k, 0, sizeof k); break; }
    case UA_COPY_KEY: { if (!u->host_key[0]) zar_host_key(u->host_key, sizeof u->host_key); if (ovl_clip_set(u->host_key)) ui_msg(u, UC_OK, now, "Password copied to the clipboard."); else ui_msg(u, UC_ERR, now, "Could not use the clipboard."); ovl_logf("panel: password COPY clicked"); break; }
    case UA_COPY_ADDR: { if (a->arg >= 0 && a->arg < s->n_cand && ovl_clip_set(s->cand[a->arg])) ui_msg(u, UC_OK, now, "Address copied to the clipboard."); else ui_msg(u, UC_ERR, now, "Could not copy."); ovl_logf("panel: address COPY clicked"); break; }
    case UA_COPY_INVITE: {
        const char *ad = NULL; for (int i = 0; i < s->n_cand; i++) if (strncmp(s->cand[i], "127.", 4)) { ad = s->cand[i]; break; } if (!ad && s->n_cand > 0) ad = s->cand[0];
        if (!ad) { ui_msg(u, UC_ERR, now, "No address known yet."); break; }
        if (!u->host_key[0]) zar_host_key(u->host_key, sizeof u->host_key);
        ui_invite_text(buf, sizeof buf, ad, u->host_key);
        if (ovl_clip_set(buf)) ui_msg(u, UC_OK, now, "Invite text copied (it contains the password: send it only to your friends)."); else ui_msg(u, UC_ERR, now, "Could not use the clipboard.");
        memset(buf, 0, sizeof buf); ovl_logf("panel: COPY INVITE TEXT clicked"); break; }
    case UA_COPY_FIELD: {
        UiField *f = ui_field_of(u, a->arg); if (!f) break;
        int shown = a->arg == W_PASS ? u->show_j : a->arg == W_HPASS ? u->show_h : 1;
        if (!shown) { ui_msg(u, UC_WARN, now, "Press SHOW first if you really want to copy a password."); break; }
        if (ovl_clip_set(f->t)) ui_msg(u, UC_OK, now, "Copied."); break; }
    case UA_PASTE: {
        UiField *f = ui_field_of(u, a->arg); if (!f) break;
        if (!ovl_clip_get(buf, sizeof buf)) { ui_msg(u, UC_ERR, now, "Could not read the clipboard."); break; }
        char ad[80], ky[80]; const char *why = NULL;
        if (a->arg == W_ADDR && ui_invite_parse(buf, ad, sizeof ad, ky, sizeof ky)) { uf_set(&u->addr, ad); uf_set(&u->pass, ky); u->addr_touched = u->pass_touched = 1; ui_msg(u, UC_OK, now, "Address and password filled in from the invite text."); }
        else if (uf_paste(f, buf, &why)) { if (a->arg == W_ADDR) u->addr_touched = 1; else if (a->arg == W_PASS) u->pass_touched = 1; ui_msg(u, UC_OK, now, "Pasted."); }
        else ui_msg(u, UC_ERR, now, "%s", why);
        memset(buf, 0, sizeof buf); memset(ky, 0, sizeof ky); break; }
    default: break;
    }
}
static void ovl_drain_actions(int64_t now) { UiAct a; int guard = 0; while (guard++ < 16 && ui_pop_act(&g_ovl.ui, &a)) ovl_perform(&a, now); }

// ---------------------------------------------------------------- input: the sokol event callback
static NOINLINE int ovl_event_body(const uint8_t *e) {
    int type = *(volatile const int *)(e + 8); UiEv ev; memset(&ev, 0, sizeof ev);
    switch (type) { case 1: ev.type = UE_KEYDOWN; break; case 2: ev.type = UE_KEYUP; break; case 3: ev.type = UE_CHAR; break; case 4: ev.type = UE_MDOWN; break; case 5: ev.type = UE_MUP; break; case 6: ev.type = UE_SCROLL; break; case 7: ev.type = UE_MMOVE; break; default: return 0; }
    ev.key = *(volatile const int *)(e + 0xC); ev.ch = (int)*(volatile const uint32_t *)(e + 0x10); ev.rep = *(volatile const uint8_t *)(e + 0x14); ev.mods = (int)*(volatile const uint32_t *)(e + 0x18) & 0xF;
    ev.btn = *(volatile const int *)(e + 0x1C); float mx = *(volatile const float *)(e + 0x20), my = *(volatile const float *)(e + 0x24);
    int ww = *(volatile const int *)(e + 0x100), wh = *(volatile const int *)(e + 0x104), fw = *(volatile const int *)(e + 0x108), fh = *(volatile const int *)(e + 0x10C);
    g_ovl.last_ev.type = type; g_ovl.last_ev.key = ev.key; g_ovl.last_ev.ch = ev.ch; g_ovl.last_ev.mods = ev.mods; g_ovl.last_ev.btn = ev.btn; g_ovl.last_ev.mx = mx; g_ovl.last_ev.my = my; g_ovl.last_ev.ww = ww; g_ovl.last_ev.wh = wh; g_ovl.last_ev.fw = fw; g_ovl.last_ev.fh = fh;
    // Live finding (stage 19): the event's mouse position is in CLIENT pixels of the DPI-aware window (a posted WM_MOUSEMOVE at 700,300 arrives as 700.0,300.0 while window_width / height are logical and
    // framebuffer_width / height physical), so the mapping to back-buffer pixels is back buffer size / client rectangle size (1.0 in every case seen, kept for a stretched swap chain).
    float sx = 1.f, sy = 1.f; { HWND hw = (HWND)(uintptr_t)msg_rd_i64(g_base + OVL_RVA_HWND); RECT cr; if (hw && GetClientRect(hw, &cr) && cr.right > 0 && cr.bottom > 0 && fw > 0 && fh > 0) { sx = (float)fw / (float)cr.right; sy = (float)fh / (float)cr.bottom; } }
    ev.x = (int)(mx * sx + 0.5f); ev.y = (int)(my * sy + 0.5f);
    if (ev.type == UE_KEYDOWN || ev.type == UE_KEYUP || ev.type == UE_CHAR) { ev.x = g_ovl.ui.mx; ev.y = g_ovl.ui.my; }
    int64_t now = (int64_t)GetTickCount64(); g_ovl.ev_seen++;
    int c = ui_event(&g_ovl.ui, &ev, now);
    if (ev.type == UE_MDOWN && c && g_ovl.ui.open && ev.btn == 0 && g_ovl.gfx.ready) { UiMetrics m = ovg_metrics(&g_ovl.gfx); ui_click_caret(&g_ovl.ui, &m, ev.x, ev.y); }
    ovl_drain_actions(now);
    if (c) g_ovl.ev_consumed++;
    return c;
}
static NOINLINE void ovl_event_guard(const void *ev, int *consumed) { *consumed = ovl_event_body((const uint8_t *)ev); }
void ovl_event_hook(const void *ev) {
    if (InterlockedCompareExchange(&g_ovl.state, OS_ACTIVE, OS_ACTIVE) == OS_ACTIVE && ev) {
        int consumed = 0;
        __try { ovl_event_guard(ev, &consumed); } __except (1) { ovl_fault("exception in the input hook"); consumed = 0; }
        if (consumed) return;
    }
    o_ovl_event(ev);
}

// ---------------------------------------------------------------- drawing inside Present
static int ovl_fmt_linear(int fmt) {       // 0 / 1 = usable (1: colours converted to linear), -1 = unsupported
    switch (fmt) {
    case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_B8G8R8X8_UNORM: return 0;
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB: return 1;
    default: return -1;
    }
}
static int ovl_write_bmp(const wchar_t *path, const uint8_t *px, int pitch, int w, int h, int swap_rb) {
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL); if (f == INVALID_HANDLE_VALUE) return 0;
    int rowb = (w * 3 + 3) & ~3; BITMAPFILEHEADER bf; BITMAPINFOHEADER bi; memset(&bf, 0, sizeof bf); memset(&bi, 0, sizeof bi);
    bf.bfType = 0x4D42; bf.bfOffBits = sizeof bf + sizeof bi; bf.bfSize = bf.bfOffBits + (DWORD)rowb * h; bi.biSize = sizeof bi; bi.biWidth = w; bi.biHeight = h; bi.biPlanes = 1; bi.biBitCount = 24;
    DWORD wr; WriteFile(f, &bf, sizeof bf, &wr, NULL); WriteFile(f, &bi, sizeof bi, &wr, NULL);
    uint8_t *row = (uint8_t *)calloc(1, (size_t)rowb); if (!row) { CloseHandle(f); return 0; }
    for (int y = h - 1; y >= 0; y--) { const uint8_t *s = px + (size_t)y * pitch; for (int x = 0; x < w; x++) { row[x * 3] = s[x * 4 + (swap_rb ? 2 : 0)]; row[x * 3 + 1] = s[x * 4 + 1]; row[x * 3 + 2] = s[x * 4 + (swap_rb ? 0 : 2)]; } WriteFile(f, row, (DWORD)rowb, &wr, NULL); }
    free(row); CloseHandle(f); return 1;
}
static void ovl_shot(ID3D11Device *dev, ID3D11DeviceContext *ctx, ID3D11Texture2D *bb, const D3D11_TEXTURE2D_DESC *bd) {
    const char *nm = g_ovl.req_shot; wchar_t path[MAX_PATH + 80]; swprintf(path, MAX_PATH + 80, L"%ls\\%hs.bmp", g_cfg.logdir, nm);
    int swap = bd->Format == DXGI_FORMAT_R8G8B8A8_UNORM || bd->Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    if (!(swap || bd->Format == DXGI_FORMAT_B8G8R8A8_UNORM || bd->Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB)) { snprintf(g_ovl.shot_msg, sizeof g_ovl.shot_msg, "format %d not supported by the picture writer", (int)bd->Format); return; }
    D3D11_TEXTURE2D_DESC sd = *bd; sd.Usage = D3D11_USAGE_STAGING; sd.BindFlags = 0; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ; sd.MiscFlags = 0; ID3D11Texture2D *st = NULL;
    if (FAILED(ID3D11Device_CreateTexture2D(dev, &sd, NULL, &st))) { snprintf(g_ovl.shot_msg, sizeof g_ovl.shot_msg, "staging texture failed"); return; }
    ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)st, (ID3D11Resource *)bb);
    D3D11_MAPPED_SUBRESOURCE m; if (SUCCEEDED(ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)st, 0, D3D11_MAP_READ, 0, &m))) {
        int ok = ovl_write_bmp(path, (const uint8_t *)m.pData, (int)m.RowPitch, (int)bd->Width, (int)bd->Height, swap); ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)st, 0);
        snprintf(g_ovl.shot_msg, sizeof g_ovl.shot_msg, ok ? "saved %s.bmp %ux%u" : "could not write %s.bmp", nm, (unsigned)bd->Width, (unsigned)bd->Height);
    } else snprintf(g_ovl.shot_msg, sizeof g_ovl.shot_msg, "map failed");
    ID3D11Texture2D_Release(st);
}
static const IID ovl_iid_device = { 0xdb6f6ddb, 0xac77, 0x4e88, { 0x82, 0x53, 0x81, 0x9d, 0xf9, 0xbb, 0xf1, 0x40 } };
static const IID ovl_iid_tex2d = { 0x6f15aaf2, 0xd208, 0x4e89, { 0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c } };
// ui.h <-> game glue for one visible frame. Called only from the Present hook (main thread), guarded by the caller.
static NOINLINE int ovl_frame_body(IDXGISwapChain *sc, int64_t mode, int shot_only) {
    Ui *u = &g_ovl.ui; int64_t now = (int64_t)GetTickCount64();
    zar_state(&g_ovl.snap); g_ovl.snap_valid = 1; ZarSnapshot *s = &g_ovl.snap;
    // data the panel prefills from
    if (u->open) {
        if (!g_ovl.prefilled) { char sk[KEY_MAX + 1]; zar_saved_key(sk, sizeof sk); ui_prefill(u, s->saved_last_host, sk); memset(sk, 0, sizeof sk); g_ovl.prefilled = 1;
            if (!u->hpass_init) { char k[KEY_MAX + 1]; zar_saved_key(k, sizeof k); if (!k[0] || !zar_key_valid(k)) zar_generate_key(k, sizeof k); ui_set_hostpass(u, k); memset(k, 0, sizeof k); } }
    } else g_ovl.prefilled = 0;
    if ((s->state == ZS_HOSTING || s->state == ZS_HOSTING_WAIT) && !u->host_key[0]) zar_host_key(u->host_key, sizeof u->host_key);
    // device / swap chain facts
    ID3D11Device *dev = NULL; if (FAILED(IDXGISwapChain_GetDevice(sc, &ovl_iid_device, (void **)&dev)) || !dev) { ovl_fault("the swap chain has no D3D11 device"); return 0; }
    HRESULT rr = ID3D11Device_GetDeviceRemovedReason(dev); if (rr != S_OK) { ID3D11Device_Release(dev); ovg_release(&g_ovl.gfx); { char b[80]; snprintf(b, sizeof b, "the device was removed (0x%08lx)", (unsigned long)rr); ovl_fault(b); } return 0; }
    DXGI_SWAP_CHAIN_DESC sd; if (FAILED(IDXGISwapChain_GetDesc(sc, &sd))) { ID3D11Device_Release(dev); ovl_fault("GetDesc failed"); return 0; }
    int lin = ovl_fmt_linear((int)sd.BufferDesc.Format);
    if (lin < 0) { ID3D11Device_Release(dev); char b[80]; snprintf(b, sizeof b, "the back buffer format %d is not supported", (int)sd.BufferDesc.Format); ovl_fault(b); return 0; }
    if (sd.SampleDesc.Count > 1) { ID3D11Device_Release(dev); ovl_fault("the back buffer is multisampled"); return 0; }
    int w = (int)sd.BufferDesc.Width, h = (int)sd.BufferDesc.Height; if (w < 8 || h < 8) { ID3D11Device_Release(dev); return 1; }
    g_ovl.fbw = w; g_ovl.fbh = h; g_ovl.fmt = (int)sd.BufferDesc.Format; g_ovl.linear = lin;
    if (g_ovl.gfx.ready && g_ovl.gfx.dev != dev) { ovl_logf("the D3D11 device changed: resources are rebuilt"); ovg_release(&g_ovl.gfx); }
    if (!g_ovl.gfx.ready) {
        g_ovl.gfx.forced_fail = g_ovl.force_fail;
        if (!ovg_init(&g_ovl.gfx, dev, (void (*)(const char *, ...))ovl_logf)) { char b[220]; snprintf(b, sizeof b, "render set-up failed: %s", g_ovl.gfx.err); ID3D11Device_Release(dev); ovl_fault(b); return 0; }
        ovl_logf("renderer ready: shaders compiled (d3dcompiler_47), font \"%s\" atlas %dx%d, back buffer format %d (%s), %dx%d", g_ovl.gfx.face, g_ovl.gfx.atlas_w, g_ovl.gfx.atlas_h, g_ovl.fmt, lin ? "colours converted to linear" : "direct", w, h);
    }
    ID3D11Device_Release(dev);
    float sc2 = ui_calc_scale(w, h);
    int need = 0; for (int i = 0; i < 3; i++) if (g_ovl.gfx.f[i].px != ui_style_px(i, sc2)) need = 1;
    if (need && !ovg_make_fonts(&g_ovl.gfx, sc2)) { char b[220]; snprintf(b, sizeof b, "font build failed: %s", g_ovl.gfx.err); ovl_fault(b); return 0; }
    UiMetrics m = ovg_metrics(&g_ovl.gfx); static UiDraw draw;
    ui_build(u, s, &m, w, h, sc2, now, &draw);
    ovl_drain_actions(now);
    if (draw.n == 0 && !shot_only) return 1;
    ID3D11Texture2D *bb = NULL; if (FAILED(IDXGISwapChain_GetBuffer(sc, 0, &ovl_iid_tex2d, (void **)&bb)) || !bb) { ovl_fault("GetBuffer(0) failed"); return 0; }
    ID3D11RenderTargetView *rtv = NULL; ID3D11Device *d2 = g_ovl.gfx.dev;
    HRESULT hr = ID3D11Device_CreateRenderTargetView(d2, (ID3D11Resource *)bb, NULL, &rtv);
    if (FAILED(hr) || !rtv) { ID3D11Texture2D_Release(bb); char b[80]; snprintf(b, sizeof b, "CreateRenderTargetView failed 0x%08lx", (unsigned long)hr); ovl_fault(b); return 0; }
    int ok = draw.n ? ovg_draw(&g_ovl.gfx, g_ovl.gfx.ctx, rtv, w, h, lin, &draw) : 1;
    if (g_ovl.req_shot[0]) { D3D11_TEXTURE2D_DESC bd; ID3D11Texture2D_GetDesc(bb, &bd); ovl_shot(d2, g_ovl.gfx.ctx, bb, &bd); g_ovl.req_shot[0] = 0; InterlockedExchange(&g_ovl.shot_state, 2); }
    ID3D11RenderTargetView_Release(rtv); ID3D11Texture2D_Release(bb);      // nothing of the back buffer stays referenced past this point
    if (!ok) { ovl_fault("the draw call failed"); return 0; }
    if (!g_ovl.shown_once) { g_ovl.shown_once = 1; ovl_logf("first frame drawn (%s)", u->open ? "panel" : "launcher"); }
    (void)mode; return 1;
}
static NOINLINE void ovl_present_guard(void *self, int64_t mode, int shot_only) { ovl_frame_body((IDXGISwapChain *)self, mode, shot_only); }
static HRESULT STDMETHODCALLTYPE ovl_present_hook(void *self, UINT sync, UINT flags) {
    if (self == g_ovl.sc && !(flags & DXGI_PRESENT_TEST) && InterlockedCompareExchange(&g_ovl.state, OS_ACTIVE, OS_ACTIVE) == OS_ACTIVE) {
        g_ovl.present_calls++;
        int64_t mode = game_mode(); int menu = (mode == 0 || mode == 4); int shot = g_ovl.req_shot[0] != 0;
        if (g_ovl.ui.open || menu || shot) {
            int64_t t0 = ovl_qpc_x100(); int open = g_ovl.ui.open;
            __try { ovl_present_guard(self, mode, shot); } __except (1) { ovl_fault("exception while drawing"); }
            int64_t dt = ovl_qpc_x100() - t0; if (open) { g_ovl.cost_open_us_x100 += dt; g_ovl.n_open++; if (dt > g_ovl.cost_open_max_us) g_ovl.cost_open_max_us = dt; } else { g_ovl.cost_closed_us_x100 += dt; g_ovl.n_closed++; }
            g_ovl.present_drawn++;
        }
    }
    return g_ovl.orig_present(self, sync, flags);
}

// ---------------------------------------------------------------- per-frame pump on the main thread (called from mt_pump): lazy install of the Present patch, requests from the debug pipe, publication
static NOINLINE int ovl_verify_exe(char *why, size_t wn) {
    struct { const char *n; uint32_t rva, len; uint64_t fnv; } w[] = { { "sokol event callback", OVL_RVA_EVENT, OVL_LEN_EVENT, OVL_FNV_EVENT }, { "sokol event dispatch (_sapp_call_event)", OVL_RVA_CALLEV, OVL_LEN_CALLEV, OVL_FNV_CALLEV },
                                                                           { "main loop: Present call through the swap chain vtable", OVL_RVA_PRESENT_SITE, OVL_LEN_PRESENT_SITE, OVL_FNV_PRESENT_SITE } };
    for (unsigned i = 0; i < 3; i++) { uint64_t h = 0; __try { h = fnv64(g_base + w[i].rva, w[i].len); } __except (1) { snprintf(why, wn, "cannot read '%s'", w[i].n); return 0; }
        if (h != w[i].fnv) { snprintf(why, wn, "code window '%s' @rva 0x%x differs", w[i].n, w[i].rva); return 0; } }
    return 1;
}
static NOINLINE int ovl_rd_ptr(uint32_t rva, void **out) { *out = *(void *volatile *)(g_base + rva); return 1; }
static NOINLINE int ovl_install_present(char *why, size_t wn) {
    void *sc = NULL; ovl_rd_ptr(OVL_RVA_SC, &sc); if (!sc) return 0;                       // not created yet
    void **vt = *(void ***)sc; if (!vt) { snprintf(why, wn, "swap chain without vtable"); return -1; }
    void *pres = vt[8]; HMODULE mod = NULL; wchar_t mn[MAX_PATH] = L"?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)pres, &mod) && mod) GetModuleFileNameW(mod, mn, MAX_PATH);
    const wchar_t *bn = wcsrchr(mn, L'\\'); bn = bn ? bn + 1 : mn;
    DXGI_SWAP_CHAIN_DESC d; if (FAILED(IDXGISwapChain_GetDesc((IDXGISwapChain *)sc, &d))) { snprintf(why, wn, "IDXGISwapChain::GetDesc failed on the pointer at rva 0x%x", OVL_RVA_SC); return -1; }
    void *hw = NULL; ovl_rd_ptr(OVL_RVA_HWND, &hw); unsigned gw = *(volatile unsigned *)(g_base + OVL_RVA_FBW), gh = *(volatile unsigned *)(g_base + OVL_RVA_FBH);
    if ((void *)d.OutputWindow != hw || d.BufferDesc.Width != gw || d.BufferDesc.Height != gh) { snprintf(why, wn, "the swap chain does not match the game's own window / size globals (hwnd %p vs %p, %ux%u vs %ux%u)", (void *)d.OutputWindow, hw, d.BufferDesc.Width, d.BufferDesc.Height, gw, gh); return -1; }
    g_ovl.sc = sc; g_ovl.vtbl = vt; g_ovl.orig_present = (HRESULT (STDMETHODCALLTYPE *)(void *, UINT, UINT))pres;
    DWORD old; if (!VirtualProtect(&vt[8], sizeof(void *), PAGE_READWRITE, &old)) { snprintf(why, wn, "VirtualProtect on the swap chain vtable failed"); return -1; }
    InterlockedExchangePointer((void *volatile *)&vt[8], (void *)ovl_present_hook); DWORD o2; VirtualProtect(&vt[8], sizeof(void *), old, &o2);
    char mb[120]; WideCharToMultiByte(CP_UTF8, 0, bn, -1, mb, sizeof mb, NULL, NULL);
    ovl_logf("Present hook installed: swap chain %p (verified: window, size and format agree with the game's globals), vtable slot 8 was in %s; back buffer format %d, %ux%u, buffers %u, swap effect %d, samples %u",
             sc, mb, (int)d.BufferDesc.Format, d.BufferDesc.Width, d.BufferDesc.Height, d.BufferCount, (int)d.SwapEffect, d.SampleDesc.Count);
    g_ovl.present_installed = 1; return 1;
}
static void ovl_publish(void) {
    Ui *u = &g_ovl.ui; char *p = g_ovl.pub; size_t n = sizeof g_ovl.pub; int k = 0;
    k += snprintf(p + k, n - k, "ovl state=%s open=%d view=%d launcher=%d fb=%dx%d fmt=%d scale=%.2f panel=%d,%d,%d,%d launcher_rect=%d,%d,%d,%d clipped=%d frames=%llu present=%llu drawn=%llu ev_seen=%llu ev_consumed=%llu clips=%llu\n",
                  g_ovl.state == OS_ACTIVE ? "active" : g_ovl.state == OS_PENDING ? "pending" : g_ovl.state == OS_FAILED ? "failed" : "off", u->open, u->view, u->launcher_visible, g_ovl.fbw, g_ovl.fbh, g_ovl.fmt, u->sc, u->px, u->py, u->pw, u->ph,
                  u->lx, u->ly, u->lw, u->lh, u->clipped, g_ovl.frames_pump, g_ovl.present_calls, g_ovl.present_drawn, g_ovl.ev_seen, g_ovl.ev_consumed, g_ovl.clips);
    k += snprintf(p + k, n - k, "ovl cost closed_us=%.1f (n=%llu) open_us=%.1f (n=%llu, max %.0f) font=%s atlas=%dx%d fontbuilds=%llu\n",
                  g_ovl.n_closed ? g_ovl.cost_closed_us_x100 / 100.0 / g_ovl.n_closed : 0.0, g_ovl.n_closed, g_ovl.n_open ? g_ovl.cost_open_us_x100 / 100.0 / g_ovl.n_open : 0.0, g_ovl.n_open, g_ovl.cost_open_max_us / 100.0, g_ovl.gfx.face, g_ovl.gfx.atlas_w, g_ovl.gfx.atlas_h, g_ovl.gfx.fontbuilds);
    k += snprintf(p + k, n - k, "ovl lastev type=%d key=%d ch=%d mods=%d btn=%d mouse=%.1f,%.1f win=%dx%d fb=%dx%d\n", g_ovl.last_ev.type, g_ovl.last_ev.key, g_ovl.last_ev.ch, g_ovl.last_ev.mods, g_ovl.last_ev.btn, g_ovl.last_ev.mx, g_ovl.last_ev.my, g_ovl.last_ev.ww, g_ovl.last_ev.wh, g_ovl.last_ev.fw, g_ovl.last_ev.fh);
    if (g_ovl.state == OS_FAILED) k += snprintf(p + k, n - k, "ovl why=%s\n", g_ovl.why);
    for (int i = 0; i < u->nw && k < (int)n - 80; i++) k += snprintf(p + k, n - k, "ovl w id=%d kind=%d rect=%d,%d,%d,%d en=%d\n", u->w[i].id, u->w[i].kind, u->w[i].x, u->w[i].y, u->w[i].w, u->w[i].h, u->w[i].enabled);
    k += snprintf(p + k, n - k, "ovl fields addr_len=%d pass_len=%d hpass_len=%d show_j=%d show_h=%d show_k=%d host_lan=%d page=%d focus=%d\n", u->addr.len, u->pass.len, u->hpass.len, u->show_j, u->show_h, u->show_k, u->host_lan, u->page, u->focus);
}
static NOINLINE void ovl_pump_body(void) {
    g_ovl.frames_pump++;
    if (g_ovl.state == OS_PENDING) {
        if (!g_ovl.present_installed) {
            char why[240] = ""; int r = ovl_install_present(why, sizeof why);
            if (r < 0) { ovl_fault(why); return; }
            if (r == 0 && ++g_ovl.pending_frames > 60 * 60 * 10) { ovl_fault("the game never created its swap chain"); return; }
        }
        if (g_ovl.present_installed && !g_ovl.ev_slot_ok) {
            void *slot = NULL; ovl_rd_ptr(OVL_RVA_EVSLOT, &slot);
            if (slot == (void *)(g_base + OVL_RVA_EVENT)) { g_ovl.ev_slot_ok = 1; }
            else if (slot) { char b[160]; snprintf(b, sizeof b, "sokol's event callback is %p, not the verified one: input is not routed through the panel", slot); ovl_fault(b); return; }
        }
        if (g_ovl.present_installed && g_ovl.ev_slot_ok) { InterlockedExchange(&g_ovl.state, OS_ACTIVE); ovl_logf("ACTIVE: event hook + Present hook verified (hotkey %s)", g_ovl.ui.hotkey ? "set" : "none"); }
    }
    if (g_ovl.state == OS_ACTIVE && g_ovl.frames_pump == 600 && g_ovl.present_calls == 0) { ovl_fault("the Present hook was never reached (something else replaced the swap chain's Present?)"); return; }
    if (g_ovl.state == OS_ACTIVE) {
        EnterCriticalSection(&g_ovl.cs);
        int o = g_ovl.req_open, c = g_ovl.req_close, ni = g_ovl.ninj; UiEv inj[16]; memcpy(inj, g_ovl.inj, sizeof inj); g_ovl.req_open = g_ovl.req_close = 0; g_ovl.ninj = 0;
        LeaveCriticalSection(&g_ovl.cs);
        int64_t now = (int64_t)GetTickCount64();
        if (o) { ui_open(&g_ovl.ui); } if (c) ui_close(&g_ovl.ui);
        for (int i = 0; i < ni; i++) { ui_event(&g_ovl.ui, &inj[i], now); ovl_drain_actions(now); }
    }
    if ((g_ovl.frames_pump & 7) == 0 || g_ovl.frames_pump < 4) { EnterCriticalSection(&g_ovl.cs); ovl_publish(); LeaveCriticalSection(&g_ovl.cs); }
}
static void ovl_pump(void) { if (!g_ovl.state) return; __try { ovl_pump_body(); } __except (1) { ovl_fault("exception in the overlay pump"); } }

// ---------------------------------------------------------------- start-up (init thread of role menu, after the main-thread hook is installed and MH_Initialize succeeded)
static void ovl_setup(void) {
    char e[32]; memset(&g_ovl, 0, sizeof g_ovl); InitializeCriticalSection(&g_ovl.cs); InterlockedExchange(&g_ovl_cs_ready, 1);
    ui_init(&g_ovl.ui, "17.0"); int k = 0, m = 0; const char *hk = g_cfg.menu_key[0] ? g_cfg.menu_key : "ctrl+shift+o";
    if (!ui_hotkey_parse(hk, &k, &m)) { ovl_logf("menu_key \"%s\" is not usable (examples: Ctrl+Shift+O, F9, Insert, off): using Ctrl+Shift+O", hk); ui_hotkey_parse("ctrl+shift+o", &k, &m); }
    g_ovl.ui.hotkey = k; g_ovl.ui.hotmods = m;
    if (!g_cfg.overlay) { ovl_logf("overlay = 0 (%s): the in-game panel is OFF: no event hook, no Present hook, nothing is drawn; the co-op API still works (debug pipe / future callers)", g_cfg.src[20]); return; }
    char ff[32] = ""; env_get("ZAR_FORCE_OVERLAY_FAIL", ff, sizeof ff);          // development switch (environment only): "verify" = pretend the code verification failed, "shader" = pretend the shaders do not compile
    g_ovl.force_fail = !strcmp(ff, "shader");
    char why[240];
    if (!ovl_verify_exe(why, sizeof why)) { snprintf(g_ovl.why, sizeof g_ovl.why, "%s", why); InterlockedExchange(&g_ovl.state, OS_FAILED); ovl_logf("VERIFICATION FAILED: %s. The panel stays off.", why); ovl_start_fallback(); return; }
    if (!strcmp(ff, "verify")) { snprintf(g_ovl.why, sizeof g_ovl.why, "forced verification failure (ZAR_FORCE_OVERLAY_FAIL=verify)"); InterlockedExchange(&g_ovl.state, OS_FAILED); ovl_logf("VERIFICATION FAILED (forced for tests): the panel stays off."); ovl_start_fallback(); return; }
    MH_STATUS s = MH_CreateHook((LPVOID)(g_base + OVL_RVA_EVENT), (LPVOID)ovl_event_hook, (LPVOID *)&o_ovl_event);
    if (s == MH_OK) s = MH_EnableHook((LPVOID)(g_base + OVL_RVA_EVENT));
    if (s != MH_OK) { snprintf(g_ovl.why, sizeof g_ovl.why, "could not hook the input callback: %s", MH_StatusToString(s)); InterlockedExchange(&g_ovl.state, OS_FAILED); ovl_logf("%s. The panel stays off.", g_ovl.why); ovl_start_fallback(); return; }
    g_ovl.ev_installed = 1; InterlockedExchange(&g_ovl.state, OS_PENDING);
    ovl_logf("INSTALLED: event hook at rva 0x%x (code verified); the Present hook follows when the game's swap chain exists (verified then). Panel hotkey: %s. Nothing is drawn or consumed until both are verified.", OVL_RVA_EVENT, hk);
}

// ---------------------------------------------------------------- debug pipe (ZAR_TEST_CONTROL=1): "ovl", "ovl open", "ovl close", "ovl shot <name>", "ovl key <type> <key> <mods> [ch]", "ovl mouse <type> <x> <y> [btn]"
static int ovl_tc(const char *line, char *out, size_t n) {
    char t[160]; snprintf(t, sizeof t, "%s", line); char *tok[8]; int nt = 0; for (char *p = t; *p && nt < 8;) { while (*p == ' ') p++; if (!*p) break; tok[nt++] = p; while (*p && *p != ' ') p++; if (*p) *p++ = 0; }
    if (!InterlockedCompareExchange(&g_ovl_cs_ready, 1, 1)) return snprintf(out, n, "ovl: not set up\n");
    if (nt >= 2 && !strcmp(tok[1], "open")) { EnterCriticalSection(&g_ovl.cs); g_ovl.req_open = 1; LeaveCriticalSection(&g_ovl.cs); return snprintf(out, n, "ovl: open requested\n"); }
    if (nt >= 2 && !strcmp(tok[1], "close")) { EnterCriticalSection(&g_ovl.cs); g_ovl.req_close = 1; LeaveCriticalSection(&g_ovl.cs); return snprintf(out, n, "ovl: close requested\n"); }
    if (nt >= 3 && !strcmp(tok[1], "shot")) {
        for (const char *p = tok[2]; *p; p++) if (!isalnum((unsigned char)*p) && *p != '-' && *p != '_') return snprintf(out, n, "ovl: bad name\n");
        if (strlen(tok[2]) > 40) return snprintf(out, n, "ovl: name too long\n");
        InterlockedExchange(&g_ovl.shot_state, 1); g_ovl.shot_msg[0] = 0; snprintf(g_ovl.req_shot, sizeof g_ovl.req_shot, "%s", tok[2]);
        for (int i = 0; i < 150 && InterlockedCompareExchange(&g_ovl.shot_state, 2, 2) != 2; i++) Sleep(20);
        if (InterlockedCompareExchange(&g_ovl.shot_state, 2, 2) != 2) { g_ovl.req_shot[0] = 0; return snprintf(out, n, "ovl shot: no frame was drawn in time\n"); }
        return snprintf(out, n, "ovl shot: %s\n", g_ovl.shot_msg);
    }
    if (nt >= 5 && !strcmp(tok[1], "key") && g_ovl.ninj < 16) { UiEv e; memset(&e, 0, sizeof e); e.type = atoi(tok[2]); e.key = atoi(tok[3]); e.mods = atoi(tok[4]); e.ch = nt > 5 ? atoi(tok[5]) : 0; EnterCriticalSection(&g_ovl.cs); g_ovl.inj[g_ovl.ninj++] = e; LeaveCriticalSection(&g_ovl.cs); return snprintf(out, n, "ovl: key event queued\n"); }
    if (nt >= 5 && !strcmp(tok[1], "mouse") && g_ovl.ninj < 16) { UiEv e; memset(&e, 0, sizeof e); e.type = atoi(tok[2]); e.x = atoi(tok[3]); e.y = atoi(tok[4]); e.btn = nt > 5 ? atoi(tok[5]) : 0; EnterCriticalSection(&g_ovl.cs); g_ovl.inj[g_ovl.ninj++] = e; LeaveCriticalSection(&g_ovl.cs); return snprintf(out, n, "ovl: mouse event queued\n"); }
    EnterCriticalSection(&g_ovl.cs); int k = snprintf(out, n, "%s", g_ovl.pub); LeaveCriticalSection(&g_ovl.cs); return k;
}
#endif
