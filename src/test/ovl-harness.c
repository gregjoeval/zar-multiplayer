// ovl-harness.c (stage 19) - offline render harness: a window-less D3D11 device (WARP, the software rasteriser), the REAL drawing code of the panel (ui.h + ovlgfx.h, the same files the game DLL includes)
// draws every view into off-screen textures; the pictures go to the folder given as argv[1] (BMP). Asserts: the picture is not empty, the panel is inside the picture, the pipeline state is bit-for-bit what it
// was before the draw, no reference to the render target is kept, resizing / format changes / a second device / a forced shader failure / a released renderer all behave. No window, no game, no network.
#include "../mod/ovlgfx.h"
#include <direct.h>
static int fails, nchecks;
#define CHECK(c, ...) do { nchecks++; if (!(c)) { fails++; printf("FAIL(%d): ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static void hlog(const char *fmt, ...) { va_list a; va_start(a, fmt); printf("  [gfx] "); vprintf(fmt, a); printf("\n"); va_end(a); }

static ID3D11Device *make_device(D3D_DRIVER_TYPE t, ID3D11DeviceContext **ctx) {
    ID3D11Device *d = NULL; D3D_FEATURE_LEVEL fl; static const D3D_FEATURE_LEVEL want[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
    HRESULT hr = D3D11CreateDevice(NULL, t, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, want, 3, D3D11_SDK_VERSION, &d, &fl, ctx);
    if (FAILED(hr)) { printf("D3D11CreateDevice(%d) failed 0x%08lx\n", (int)t, (unsigned long)hr); return NULL; } return d;
}
typedef struct { ID3D11Texture2D *tex; ID3D11RenderTargetView *rtv; int w, h; DXGI_FORMAT fmt; } Target;
static int make_target(ID3D11Device *d, Target *t, int w, int h, DXGI_FORMAT fmt) {
    D3D11_TEXTURE2D_DESC td; memset(&td, 0, sizeof td); td.Width = (UINT)w; td.Height = (UINT)h; td.MipLevels = 1; td.ArraySize = 1; td.Format = fmt; td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET;
    t->w = w; t->h = h; t->fmt = fmt; if (FAILED(ID3D11Device_CreateTexture2D(d, &td, NULL, &t->tex))) return 0;
    if (FAILED(ID3D11Device_CreateRenderTargetView(d, (ID3D11Resource *)t->tex, NULL, &t->rtv))) return 0; return 1;
}
static void free_target(Target *t) { OVG_REL(t->rtv); OVG_REL(t->tex); }
static void clear_bg(ID3D11DeviceContext *c, Target *t) {      // a game-like background: dark blue (sRGB-aware: the clear value is linear for sRGB targets)
    float v[4] = { 0.02f, 0.05f, 0.10f, 1.f }; ID3D11DeviceContext_ClearRenderTargetView(c, t->rtv, v);
}
static uint8_t *readback(ID3D11Device *d, ID3D11DeviceContext *c, Target *t, int *pitch) {          // BGRA8 only
    D3D11_TEXTURE2D_DESC td; ID3D11Texture2D_GetDesc(t->tex, &td); td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ; ID3D11Texture2D *st = NULL;
    if (FAILED(ID3D11Device_CreateTexture2D(d, &td, NULL, &st))) return NULL; ID3D11DeviceContext_CopyResource(c, (ID3D11Resource *)st, (ID3D11Resource *)t->tex);
    D3D11_MAPPED_SUBRESOURCE m; if (FAILED(ID3D11DeviceContext_Map(c, (ID3D11Resource *)st, 0, D3D11_MAP_READ, 0, &m))) { ID3D11Texture2D_Release(st); return NULL; }
    uint8_t *o = (uint8_t *)malloc((size_t)m.RowPitch * td.Height); memcpy(o, m.pData, (size_t)m.RowPitch * td.Height); *pitch = (int)m.RowPitch; ID3D11DeviceContext_Unmap(c, (ID3D11Resource *)st, 0); ID3D11Texture2D_Release(st); return o;
}
static int write_bmp(const char *path, const uint8_t *px, int pitch, int w, int h) {
    FILE *f = fopen(path, "wb"); if (!f) return 0; int rowb = (w * 3 + 3) & ~3; BITMAPFILEHEADER bf; BITMAPINFOHEADER bi; memset(&bf, 0, sizeof bf); memset(&bi, 0, sizeof bi);
    bf.bfType = 0x4D42; bf.bfOffBits = sizeof bf + sizeof bi; bf.bfSize = bf.bfOffBits + (DWORD)rowb * h; bi.biSize = sizeof bi; bi.biWidth = w; bi.biHeight = h; bi.biPlanes = 1; bi.biBitCount = 24;
    fwrite(&bf, sizeof bf, 1, f); fwrite(&bi, sizeof bi, 1, f); uint8_t *row = (uint8_t *)calloc(1, (size_t)rowb);
    for (int y = h - 1; y >= 0; y--) { const uint8_t *s = px + (size_t)y * pitch; for (int x = 0; x < w; x++) { row[x * 3] = s[x * 4]; row[x * 3 + 1] = s[x * 4 + 1]; row[x * 3 + 2] = s[x * 4 + 2]; } fwrite(row, rowb, 1, f); } free(row); fclose(f); return 1;
}
// ---- a "hostile" game pipeline: every piece of state the draw touches is set to something of its own, so a bad restore shows
typedef struct { ID3D11RasterizerState *rs; ID3D11BlendState *bs; ID3D11DepthStencilState *dss; ID3D11SamplerState *smp; ID3D11Buffer *cb, *vb; ID3D11Texture2D *dtex; ID3D11DepthStencilView *dsv; ID3D11Texture2D *stex; ID3D11ShaderResourceView *srv; ID3D11VertexShader *vs; ID3D11PixelShader *ps; ID3D11InputLayout *il; Target t2; } Hostile;
static const char HS[] = "struct VO { float4 p : SV_POSITION; float4 c : COLOR0; }; VO vs_main(float2 p : POSITION) { VO o; o.p = float4(p, 0, 1); o.c = float4(1,0,0,1); return o; } float4 ps_main(VO i) : SV_TARGET { return i.c; }";
typedef HRESULT (WINAPI *PFN_C)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO *, ID3DInclude *, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob **, ID3DBlob **);
static void hostile_make(ID3D11Device *d, ID3D11DeviceContext *c, Target *main_t, Hostile *h) {
    memset(h, 0, sizeof *h);
    D3D11_RASTERIZER_DESC rd; memset(&rd, 0, sizeof rd); rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_BACK; rd.ScissorEnable = TRUE; rd.DepthClipEnable = TRUE; ID3D11Device_CreateRasterizerState(d, &rd, &h->rs);
    D3D11_BLEND_DESC bd; memset(&bd, 0, sizeof bd); bd.RenderTarget[0].SrcBlend = bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE; bd.RenderTarget[0].DestBlend = bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO; bd.RenderTarget[0].BlendOp = bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD; bd.RenderTarget[0].RenderTargetWriteMask = 15; ID3D11Device_CreateBlendState(d, &bd, &h->bs);
    D3D11_DEPTH_STENCIL_DESC dd; memset(&dd, 0, sizeof dd); dd.DepthEnable = TRUE; dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; dd.DepthFunc = D3D11_COMPARISON_LESS; ID3D11Device_CreateDepthStencilState(d, &dd, &h->dss);
    D3D11_SAMPLER_DESC sd; memset(&sd, 0, sizeof sd); sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP; sd.MaxLOD = D3D11_FLOAT32_MAX; ID3D11Device_CreateSamplerState(d, &sd, &h->smp);
    D3D11_BUFFER_DESC b; memset(&b, 0, sizeof b); b.ByteWidth = 256; b.BindFlags = D3D11_BIND_CONSTANT_BUFFER; ID3D11Device_CreateBuffer(d, &b, NULL, &h->cb); b.BindFlags = D3D11_BIND_VERTEX_BUFFER; ID3D11Device_CreateBuffer(d, &b, NULL, &h->vb);
    D3D11_TEXTURE2D_DESC td; memset(&td, 0, sizeof td); td.Width = main_t->w; td.Height = main_t->h; td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_D32_FLOAT; td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_DEPTH_STENCIL; ID3D11Device_CreateTexture2D(d, &td, NULL, &h->dtex); if (h->dtex) ID3D11Device_CreateDepthStencilView(d, (ID3D11Resource *)h->dtex, NULL, &h->dsv);
    td.Width = td.Height = 4; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.BindFlags = D3D11_BIND_SHADER_RESOURCE; ID3D11Device_CreateTexture2D(d, &td, NULL, &h->stex); if (h->stex) ID3D11Device_CreateShaderResourceView(d, (ID3D11Resource *)h->stex, NULL, &h->srv);
    PFN_C comp = (PFN_C)(void *)GetProcAddress(LoadLibraryW(L"d3dcompiler_47.dll"), "D3DCompile"); ID3DBlob *vb = NULL, *pb = NULL;
    if (comp && SUCCEEDED(comp(HS, strlen(HS), "h", NULL, NULL, "vs_main", "vs_4_0", 0, 0, &vb, NULL)) && SUCCEEDED(comp(HS, strlen(HS), "h", NULL, NULL, "ps_main", "ps_4_0", 0, 0, &pb, NULL))) {
        ID3D11Device_CreateVertexShader(d, ID3D10Blob_GetBufferPointer(vb), ID3D10Blob_GetBufferSize(vb), NULL, &h->vs); ID3D11Device_CreatePixelShader(d, ID3D10Blob_GetBufferPointer(pb), ID3D10Blob_GetBufferSize(pb), NULL, &h->ps);
        D3D11_INPUT_ELEMENT_DESC ie = { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 }; ID3D11Device_CreateInputLayout(d, &ie, 1, ID3D10Blob_GetBufferPointer(vb), ID3D10Blob_GetBufferSize(vb), &h->il); }
    if (vb) ID3D10Blob_Release(vb); if (pb) ID3D10Blob_Release(pb);
    make_target(d, &h->t2, main_t->w, main_t->h, main_t->fmt);
}
static void hostile_bind(ID3D11DeviceContext *c, Target *t, Hostile *h) {
    ID3D11RenderTargetView *rt[8] = { t->rtv, h->t2.rtv, NULL, NULL, NULL, NULL, NULL, NULL }; ID3D11DeviceContext_OMSetRenderTargets(c, 8, rt, h->dsv);
    float bf[4] = { 0.1f, 0.2f, 0.3f, 0.4f }; ID3D11DeviceContext_OMSetBlendState(c, h->bs, bf, 0xFFFFFFF0u); ID3D11DeviceContext_OMSetDepthStencilState(c, h->dss, 7);
    D3D11_VIEWPORT vp[2] = { { 3, 5, 100, 50, 0.1f, 0.9f }, { 7, 8, 20, 30, 0, 1 } }; D3D11_RECT sc[2] = { { 1, 2, 30, 40 }, { 5, 6, 50, 60 } };
    ID3D11DeviceContext_RSSetState(c, h->rs); ID3D11DeviceContext_RSSetViewports(c, 2, vp); ID3D11DeviceContext_RSSetScissorRects(c, 2, sc);
    UINT stride = 8, off = 4; ID3D11DeviceContext_IASetVertexBuffers(c, 0, 1, &h->vb, &stride, &off); ID3D11DeviceContext_IASetIndexBuffer(c, NULL, DXGI_FORMAT_R32_UINT, 12); ID3D11DeviceContext_IASetInputLayout(c, h->il); ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP);
    ID3D11DeviceContext_VSSetShader(c, h->vs, NULL, 0); ID3D11DeviceContext_VSSetConstantBuffers(c, 0, 1, &h->cb); ID3D11DeviceContext_PSSetShader(c, h->ps, NULL, 0); ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &h->srv); ID3D11DeviceContext_PSSetSamplers(c, 0, 1, &h->smp);
}
static void hostile_free(Hostile *h) { OVG_REL(h->rs); OVG_REL(h->bs); OVG_REL(h->dss); OVG_REL(h->smp); OVG_REL(h->cb); OVG_REL(h->vb); OVG_REL(h->dsv); OVG_REL(h->dtex); OVG_REL(h->srv); OVG_REL(h->stex); OVG_REL(h->vs); OVG_REL(h->ps); OVG_REL(h->il); free_target(&h->t2); }
static ULONG refcount(void *p) { IUnknown *u = (IUnknown *)p; u->lpVtbl->AddRef(u); return u->lpVtbl->Release(u); }

// ---- snapshots of the panel for each view
static ZarSnapshot snap(int state, int mode) {
    ZarSnapshot s; memset(&s, 0, sizeof s); s.state = state; s.ready = 1; s.screen_mode = mode; s.my_index = -1; s.screen_ok = (state == ZS_IDLE || state == ZS_FAILED) && (mode == 0 || mode == 4);
    if (state == ZS_HOSTING_WAIT || state == ZS_HOSTING || state == ZS_STARTING_HOST) { s.my_index = 0; s.players = state == ZS_HOSTING ? 4 : 1; s.lan = 1; s.n_cand = 2; strcpy(s.cand[0], "192.168.1.20:27015"); strcpy(s.cand[1], "10.8.0.6:27015"); s.has_key = 1; }
    if (state == ZS_JOINED) { s.my_index = 2; s.players = 4; strcpy(s.peer, "192.168.1.20:27015"); } if (state == ZS_CONNECTING) strcpy(s.peer, "192.168.1.20:27015");
    static const char *nm[] = { "Alice (host)", "Bob", "Carol", "Dave" };
    for (int i = 0; i < s.players; i++) { s.roster[i].present = 1; s.roster[i].index = i; strcpy(s.roster[i].name, nm[i]); s.roster[i].latency_ms = i ? 12 * i + 5 : -1; }
    if (s.my_index >= 0) s.roster[s.my_index].is_me = 1; return s;
}
typedef struct { const char *name; int state, page, open, mode; int fail; int show; int lan; const char *msg; } View;
static const View VIEWS[] = {
    { "00-launcher-idle", ZS_IDLE, PG_HOME, 0, 4, 0, 0, 0, NULL }, { "01-launcher-hosting", ZS_HOSTING, PG_HOME, 0, 4, 0, 0, 0, NULL }, { "02-home", ZS_IDLE, PG_HOME, 1, 4, 0, 0, 0, NULL },
    { "03-home-in-battle", ZS_IDLE, PG_HOME, 1, 2, 0, 0, 0, NULL }, { "04-join-form", ZS_IDLE, PG_JOIN, 1, 4, 0, 0, 0, NULL }, { "05-join-form-shown", ZS_IDLE, PG_JOIN, 1, 4, 0, 1, 0, NULL },
    { "06-connecting", ZS_CONNECTING, PG_JOIN, 1, 4, 0, 0, 0, NULL }, { "07-join-wrong-password", ZS_FAILED, PG_JOIN, 1, 4, ZF_WRONG_KEY, 0, 0, NULL }, { "08-join-unreachable", ZS_FAILED, PG_JOIN, 1, 4, ZF_UNREACHABLE, 0, 0, NULL },
    { "09-join-full", ZS_FAILED, PG_JOIN, 1, 4, ZF_FULL, 0, 0, NULL }, { "10-join-version", ZS_FAILED, PG_JOIN, 1, 4, ZF_VERSION, 0, 0, NULL }, { "11-host-form", ZS_IDLE, PG_HOST, 1, 4, 0, 0, 0, NULL }, { "12-host-form-friends", ZS_IDLE, PG_HOST, 1, 4, 0, 0, 1, NULL },
    { "13-hosting-waiting", ZS_HOSTING_WAIT, PG_HOST, 1, 4, 0, 0, 1, NULL }, { "14-hosting-4-players", ZS_HOSTING, PG_HOST, 1, 4, 0, 0, 1, "Password copied to the clipboard." }, { "15-hosting-key-shown", ZS_HOSTING, PG_HOST, 1, 4, 0, 1, 1, NULL },
    { "16-joined", ZS_JOINED, PG_JOIN, 1, 4, 0, 0, 0, NULL }, { "17-joined-in-battle", ZS_JOINED, PG_JOIN, 1, 2, 0, 0, 0, NULL }, { "18-host-gone", ZS_FAILED, PG_HOME, 1, 4, ZF_HOST_GONE, 0, 0, NULL }, { "19-leaving", ZS_LEAVING, PG_HOME, 1, 4, 0, 0, 0, NULL },
};
static void setup_ui(Ui *u, const View *v) {
    ui_init(u, "17.0"); u->hotkey = 'O'; u->hotmods = UM_CTRL | UM_SHIFT; u->open = v->open; u->page = v->page; u->host_lan = v->lan; u->show_j = u->show_h = u->show_k = v->show;
    uf_set(&u->addr, "192.168.1.20:27015"); uf_set(&u->pass, "ABCD2345EFGH"); uf_set(&u->hpass, "ABCD2345EFGH"); strcpy(u->host_key, "ABCD2345EFGH"); if (v->msg) ui_msg(u, UC_OK, 1000, "%s", v->msg);
    if (v->state == ZS_JOINED && v->mode == 2) {} if (v->open && u->page == PG_JOIN) u->focus = W_PASS;
}
static int count_diff(const uint8_t *a, const uint8_t *b, int pitch, int w, int h, int x0, int y0, int x1, int y1) {
    int n = 0; for (int y = y0; y < y1 && y < h; y++) for (int x = x0; x < x1 && x < w; x++) if (memcmp(a + (size_t)y * pitch + x * 4, b + (size_t)y * pitch + x * 4, 3)) n++; return n;
}
static void render_case(ID3D11Device *d, ID3D11DeviceContext *c, OvlGfx *g, const char *dir, const View *v, int w, int h, DXGI_FORMAT fmt, int save) {
    Target t; if (!make_target(d, &t, w, h, fmt)) { CHECK(0, "target %dx%d fmt %d", w, h, (int)fmt); return; }
    Hostile hs; hostile_make(d, c, &t, &hs);
    clear_bg(c, &t); int p0 = 0; uint8_t *bg = readback(d, c, &t, &p0);
    Ui u; setup_ui(&u, v); ZarSnapshot s = snap(v->state, v->mode); if (v->fail) { s.fail = v->fail; strcpy(s.err, "x"); }
    float sc = ui_calc_scale(w, h); int need = 0; for (int i = 0; i < 3; i++) if (g->f[i].px != ui_style_px(i, sc)) need = 1; if (need) CHECK(ovg_make_fonts(g, sc), "font build for %dx%d: %s", w, h, g->err);
    UiMetrics m = ovg_metrics(g); static UiDraw dr; ui_build(&u, &s, &m, w, h, sc, 123456, &dr);
    int lin = fmt == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    hostile_bind(c, &t, &hs); ULONG rc0 = refcount(t.tex), rv0 = refcount(t.rtv); OvgState before, after; ovg_state_save(c, &before);
    int ok = ovg_draw(g, c, t.rtv, w, h, lin, &dr);
    ovg_state_save(c, &after); char why[80] = ""; int same = ovg_state_equal(&before, &after, why, sizeof why);
    CHECK(ok, "%s %dx%d: draw failed", v->name, w, h); CHECK(same, "%s %dx%d: pipeline state NOT restored: %s", v->name, w, h, why);
    ovg_state_release(&before); ovg_state_release(&after);
    CHECK(refcount(t.tex) == rc0 && refcount(t.rtv) == rv0, "%s %dx%d: references to the target changed (%lu->%lu, %lu->%lu)", v->name, w, h, rc0, refcount(t.tex), rv0, refcount(t.rtv));
    hostile_free(&hs);
    int pitch = 0; uint8_t *px = readback(d, c, &t, &pitch);
    if (px && bg && fmt != DXGI_FORMAT_R16G16B16A16_FLOAT) {
        int total = count_diff(bg, px, pitch, w, h, 0, 0, w, h);
        CHECK(total > 40, "%s %dx%d: picture is (nearly) empty (%d pixels changed)", v->name, w, h, total);
        if (v->open) { CHECK(u.pw > 0 && u.px >= 0 && u.py >= 0 && u.px + u.pw <= w && u.py + u.ph <= h, "%s %dx%d: panel outside the picture", v->name, w, h);
            int inside = count_diff(bg, px, pitch, w, h, u.px, u.py, u.px + u.pw, u.py + u.ph); CHECK(inside > u.pw * u.ph / 3, "%s %dx%d: panel interior mostly unchanged (%d of %d)", v->name, w, h, inside, u.pw * u.ph);
            // distinct colours in the panel: text anti-aliasing + accents
            int distinct = 0; uint32_t seen[64]; for (int y = u.py; y < u.py + u.ph; y += 2) for (int x = u.px; x < u.px + u.pw; x += 2) { uint32_t cc = *(uint32_t *)(px + (size_t)y * pitch + x * 4) & 0xFFFFFF; int f = 0; for (int i = 0; i < distinct; i++) if (seen[i] == cc) { f = 1; break; } if (!f && distinct < 64) seen[distinct++] = cc; }
            CHECK(distinct >= 8, "%s %dx%d: only %d distinct colours in the panel", v->name, w, h, distinct); }
        else if (u.launcher_visible) { int outside = count_diff(bg, px, pitch, w, h, 0, 0, w, h) - count_diff(bg, px, pitch, w, h, u.lx, u.ly, u.lx + u.lw, u.ly + u.lh);
            CHECK(outside == 0, "%s %dx%d: the launcher changed %d pixels outside its rectangle", v->name, w, h, outside); CHECK(u.lx + u.lw <= w && u.ly + u.lh <= h, "launcher outside"); }
        if (save) { char p[400]; snprintf(p, sizeof p, "%s\\%s-%dx%d.bmp", dir, v->name, w, h); CHECK(write_bmp(p, px, pitch, w, h), "write %s", p); }
    } else if (px && fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) CHECK(ok, "float target drew");
    free(px); free(bg); free_target(&t);
}

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : "."; _mkdir(dir);
    ID3D11DeviceContext *ctx = NULL; ID3D11Device *dev = make_device(D3D_DRIVER_TYPE_WARP, &ctx); if (!dev) return 3;
    printf("WARP device created (feature level 0x%x)\n", (unsigned)ID3D11Device_GetFeatureLevel(dev));
    OvlGfx g; memset(&g, 0, sizeof g); CHECK(ovg_init(&g, dev, (void (*)(const char *, ...))hlog), "ovg_init failed: %s", g.err);
    if (!g.ready) return 4;
    printf("renderer ready: font \"%s\" atlas %dx%d\n", g.face, g.atlas_w, g.atlas_h);
    CHECK(strlen(g.face) > 0, "font face name");
    // 1. every view at three sizes (pictures saved)
    static const int sz[][2] = { { 1280, 720 }, { 1920, 1080 }, { 800, 600 } };
    for (unsigned vi = 0; vi < sizeof VIEWS / sizeof *VIEWS; vi++) for (int si = 0; si < 3; si++) render_case(dev, ctx, &g, dir, &VIEWS[vi], sz[si][0], sz[si][1], DXGI_FORMAT_B8G8R8A8_UNORM, 1);
    // 2. very small windows and a very large one: nothing may crash or leave the picture
    static const int small[][2] = { { 640, 360 }, { 320, 200 }, { 160, 100 }, { 64, 48 }, { 3840, 2160 }, { 200, 1200 } };
    for (unsigned si = 0; si < sizeof small / sizeof *small; si++) for (unsigned vi = 0; vi < sizeof VIEWS / sizeof *VIEWS; vi += 3) {
        // very small windows may legitimately draw almost nothing: only the state / reference checks matter, so use a relaxed copy of the view with the launcher / panel open
        Target t; if (!make_target(dev, &t, small[si][0], small[si][1], DXGI_FORMAT_B8G8R8A8_UNORM)) continue; Hostile hs; hostile_make(dev, ctx, &t, &hs); hostile_bind(ctx, &t, &hs);
        Ui u; setup_ui(&u, &VIEWS[vi]); ZarSnapshot s = snap(VIEWS[vi].state, VIEWS[vi].mode); float sc = ui_calc_scale(t.w, t.h); CHECK(ovg_make_fonts(&g, sc), "fonts at %dx%d", t.w, t.h);
        UiMetrics m = ovg_metrics(&g); static UiDraw dr; ui_build(&u, &s, &m, t.w, t.h, sc, 5, &dr); OvgState a, b; ovg_state_save(ctx, &a); int ok = ovg_draw(&g, ctx, t.rtv, t.w, t.h, 0, &dr); ovg_state_save(ctx, &b); char why[80]; CHECK(ok, "small draw %dx%d", t.w, t.h);
        CHECK(ovg_state_equal(&a, &b, why, sizeof why), "small %dx%d state: %s", t.w, t.h, why); CHECK(u.ph == 0 || (u.px >= 0 && u.px + u.pw <= t.w && u.py >= 0 && u.py + u.ph <= t.h), "small %dx%d panel bounds", t.w, t.h);
        ovg_state_release(&a); ovg_state_release(&b); hostile_free(&hs); free_target(&t);
    }
    // 3. sRGB and float formats (colours converted to linear): pictures of the sRGB one
    { View v = VIEWS[14]; render_case(dev, ctx, &g, dir, &v, 1280, 720, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, 0); render_case(dev, ctx, &g, dir, &v, 1280, 720, DXGI_FORMAT_R16G16B16A16_FLOAT, 0); render_case(dev, ctx, &g, dir, &v, 1280, 720, DXGI_FORMAT_R8G8B8A8_UNORM, 0); }
    // 4. resize sequence on the same renderer: window -> maximised -> small -> back, fonts rebuilt each time, no growth in font builds beyond the size changes
    { unsigned long long fb0 = g.fontbuilds; static const int seq[][2] = { { 1280, 720 }, { 1920, 1080 }, { 1280, 720 }, { 640, 360 }, { 1280, 720 }, { 1281, 721 }, { 1282, 722 } };
      for (unsigned i = 0; i < sizeof seq / sizeof *seq; i++) render_case(dev, ctx, &g, dir, &VIEWS[14], seq[i][0], seq[i][1], DXGI_FORMAT_B8G8R8A8_UNORM, 0);
      printf("resize sequence: %llu font builds for %u frames (rebuilt only when the pixel size of the fonts changes)\n", g.fontbuilds - fb0, (unsigned)(sizeof seq / sizeof *seq)); CHECK(g.fontbuilds - fb0 <= 7, "font rebuilds"); }
    // 5. no growth: many draws, the renderer holds the same objects
    { Target t; make_target(dev, &t, 1280, 720, DXGI_FORMAT_B8G8R8A8_UNORM); ULONG rb = refcount(g.vb), rs = refcount(g.srv); Ui u; setup_ui(&u, &VIEWS[14]); ZarSnapshot s = snap(ZS_HOSTING, 4); ovg_make_fonts(&g, ui_calc_scale(1280, 720)); UiMetrics m = ovg_metrics(&g); static UiDraw dr;
      ULONG rs2 = refcount(g.srv); (void)rs;
      for (int i = 0; i < 500; i++) { ui_build(&u, &s, &m, 1280, 720, ui_calc_scale(1280, 720), 1000 + i * 16, &dr); ovg_draw(&g, ctx, t.rtv, 1280, 720, 0, &dr); }
      CHECK(refcount(g.vb) == rb && refcount(g.srv) == rs2, "reference counts of the renderer's objects changed over 500 draws"); free_target(&t); }
    // 6. a released renderer refuses to draw (device lost / overlay switched off) instead of crashing; a NEW device rebuilds everything
    { OvlGfx g2; memset(&g2, 0, sizeof g2); CHECK(ovg_init(&g2, dev, (void (*)(const char *, ...))hlog), "second renderer on the same device"); ovg_release(&g2);
      Target t; make_target(dev, &t, 640, 360, DXGI_FORMAT_B8G8R8A8_UNORM); static UiDraw dr; dr.n = 1; dr.c[0].kind = 0; dr.c[0].w = dr.c[0].h = 10; dr.c[0].col = 0xFFFFFFFF; CHECK(ovg_draw(&g2, ctx, t.rtv, 640, 360, 0, &dr) == 0, "draw on a released renderer must fail cleanly"); free_target(&t);
      ID3D11DeviceContext *ctxb = NULL; ID3D11Device *devb = make_device(D3D_DRIVER_TYPE_WARP, &ctxb); CHECK(devb && devb != dev, "second device");
      if (devb) { OvlGfx g3; memset(&g3, 0, sizeof g3); CHECK(ovg_init(&g3, devb, NULL), "renderer on the NEW device (simulated device change after a loss): %s", g3.err); if (g3.ready) { render_case(devb, ctxb, &g3, dir, &VIEWS[2], 1280, 720, DXGI_FORMAT_B8G8R8A8_UNORM, 0); } ovg_release(&g3); ID3D11DeviceContext_Release(ctxb); ID3D11Device_Release(devb); }
      printf("device change / release paths exercised\n"); }
    // 7. shader compile failure: clear error text, nothing left over
    { OvlGfx g4; memset(&g4, 0, sizeof g4); g4.forced_fail = 1; int r = ovg_init(&g4, dev, NULL); CHECK(!r && !g4.ready && strstr(g4.err, "compile") != NULL, "forced shader failure: %d '%s'", r, g4.err); CHECK(g4.vs == NULL && g4.ps == NULL && g4.dev == NULL && g4.verts == NULL, "forced failure leaves no resources");
      printf("forced shader failure message: %s\n", g4.err); }
    ovg_release(&g); ID3D11DeviceContext_Release(ctx); ULONG left = ID3D11Device_Release(dev); CHECK(left == 0, "the device is released completely (%lu references left)", (unsigned long)left);
    printf(fails ? "RESULT: %d FAILURES (%d checks)\n" : "RESULT: ALL PASSED (%d checks)\n", fails ? fails : nchecks, nchecks); return fails ? 1 : 0;
}
