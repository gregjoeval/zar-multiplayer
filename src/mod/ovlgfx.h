// ovlgfx.h (stage 21, mod 19.0) - the D3D11 drawing code of the in-game panel. Used by the game DLL (ovlhook.h, on the game's own device, just before Present) and by the offline render harness
// (test\ovl-harness.c, on a window-less WARP device): the SAME code draws both.
//
//   * shaders: HLSL text compiled at run time with d3dcompiler_47.dll (the one the game already loaded, else System32's); no precompiled blobs. Any failure -> ovg_init returns 0 with g->err set, nothing is left half-created.
//   * resources: one dynamic vertex buffer, one static index buffer, one constant buffer, one R8 font atlas (GDI-rasterised system UI font at three sizes), states. Nothing is cached about the back buffer:
//     the caller hands in a render-target view that it creates for this frame and releases right after Present is called on the swap chain's behalf (no stale back-buffer references across a resize).
//   * ovg_draw saves every piece of pipeline state it touches (IA, VS, PS, GS/HS/DS bindings, RS state / viewports / scissors, OM targets / blend / depth) and restores it, also when drawing fails half-way.
//   * device loss: the caller checks GetDeviceRemovedReason; ovg_release drops everything; a changed device pointer is a new init (ovg_dev_changed).
#ifndef OVLGFX_H
#define OVLGFX_H
#define COBJMACROS
#define CINTERFACE
#include <windows.h>
#include <d3d11.h>
#include <d3dcommon.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "ui.h"

#define OVG_MAXQUADS 4096
typedef struct { float x, y, u, v, r, g, b, a; } OvgVtx;
typedef struct { int x, y, w, h, adv; } OvgGlyph;
typedef struct { int px, lh; OvgGlyph g[256]; } OvgFont;
typedef struct OvlGfx {
    ID3D11Device *dev; ID3D11DeviceContext *ctx;
    ID3D11VertexShader *vs; ID3D11PixelShader *ps; ID3D11InputLayout *il; ID3D11Buffer *vb, *ib, *cb;
    ID3D11SamplerState *smp; ID3D11BlendState *bs; ID3D11RasterizerState *rs; ID3D11DepthStencilState *dss;
    ID3D11Texture2D *tex; ID3D11ShaderResourceView *srv;
    OvgFont f[3]; int atlas_w, atlas_h, white_x, white_y; float font_sc; char face[64];
    int ready, forced_fail; char err[200];
    OvgVtx *verts; int nq; float lin[256];
    void (*log)(const char *fmt, ...);
    unsigned long long draws, fontbuilds;
} OvlGfx;

static const char OVG_HLSL[] =
    "cbuffer C : register(b0) { float2 inv; float2 pad; };\n"
    "struct VI { float2 p : POSITION; float2 uv : TEXCOORD0; float4 c : COLOR0; };\n"
    "struct VO { float4 p : SV_POSITION; float2 uv : TEXCOORD0; float4 c : COLOR0; };\n"
    "VO vs_main(VI i) { VO o; o.p = float4(i.p.x * inv.x - 1.0, 1.0 - i.p.y * inv.y, 0.0, 1.0); o.uv = i.uv; o.c = i.c; return o; }\n"
    "Texture2D t : register(t0); SamplerState s : register(s0);\n"
    "float4 ps_main(VO i) : SV_TARGET { float a = t.Sample(s, i.uv).r; return float4(i.c.rgb, i.c.a * a); }\n";

typedef HRESULT (WINAPI *PFN_D3DCOMPILE)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO *, ID3DInclude *, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob **, ID3DBlob **);

#define OVG_REL(p) do { if (p) { ((IUnknown *)(p))->lpVtbl->Release((IUnknown *)(p)); (p) = NULL; } } while (0)
static void ovg_set_err(OvlGfx *g, const char *fmt, ...) { va_list a; va_start(a, fmt); vsnprintf(g->err, sizeof g->err, fmt, a); va_end(a); }

static void ovg_release_fonts(OvlGfx *g) { OVG_REL(g->srv); OVG_REL(g->tex); }
static void ovg_release(OvlGfx *g) {
    ovg_release_fonts(g);
    OVG_REL(g->vs); OVG_REL(g->ps); OVG_REL(g->il); OVG_REL(g->vb); OVG_REL(g->ib); OVG_REL(g->cb); OVG_REL(g->smp); OVG_REL(g->bs); OVG_REL(g->rs); OVG_REL(g->dss);
    OVG_REL(g->ctx); OVG_REL(g->dev);
    if (g->verts) { free(g->verts); g->verts = NULL; }
    g->ready = 0; g->font_sc = 0;
}
static HMODULE ovg_compiler_module(void) {
    HMODULE m = GetModuleHandleW(L"d3dcompiler_47.dll");       // the game already loaded it (D3D11 shader compiler of its own backend) - else the system one
    if (!m) { wchar_t p[MAX_PATH]; UINT n = GetSystemDirectoryW(p, MAX_PATH); if (n && n < MAX_PATH - 24) { wcscat(p, L"\\d3dcompiler_47.dll"); m = LoadLibraryExW(p, NULL, LOAD_WITH_ALTERED_SEARCH_PATH); } }
    return m;
}
static int ovg_compile(OvlGfx *g, const char *entry, const char *target, ID3DBlob **out) {
    HMODULE m = ovg_compiler_module(); if (!m) { ovg_set_err(g, "d3dcompiler_47.dll is not available"); return 0; }
    PFN_D3DCOMPILE c = (PFN_D3DCOMPILE)(void *)GetProcAddress(m, "D3DCompile"); if (!c) { ovg_set_err(g, "D3DCompile not found in d3dcompiler_47.dll"); return 0; }
    ID3DBlob *code = NULL, *errs = NULL;
#ifdef ZAR_DEV
    const char *src = g->forced_fail ? "this is not hlsl" : OVG_HLSL;
#else
    const char *src = OVG_HLSL;
#endif
    HRESULT hr = c(src, strlen(src), NULL, NULL, NULL, entry, target, 0, 0, &code, &errs);
    if (FAILED(hr) || !code) {
        char e[120] = ""; if (errs) { const char *s = (const char *)ID3D10Blob_GetBufferPointer(errs); size_t n = ID3D10Blob_GetBufferSize(errs); if (n > 100) n = 100; memcpy(e, s, n); e[n] = 0; for (char *p = e; *p; p++) if (*p == '\r' || *p == '\n') *p = ' '; { char *q = strstr(e, "error"); if (q) memmove(e, q, strlen(q) + 1); } }
        ovg_set_err(g, "shader compile (%s) failed 0x%08lx %s", entry, (unsigned long)hr, e); if (errs) ID3D10Blob_Release(errs); if (code) ID3D10Blob_Release(code); return 0;
    }
    if (errs) ID3D10Blob_Release(errs); *out = code; return 1;
}
// ---- fonts: GDI into an R8 atlas ----
static int ovg_make_fonts(OvlGfx *g, float sc) {
    static const wchar_t *faces[] = { L"Segoe UI", L"Arial", L"Verdana", L"Tahoma", L"Consolas", L"Courier New", NULL };
    ovg_release_fonts(g);
    HDC dc = CreateCompatibleDC(NULL); if (!dc) { ovg_set_err(g, "CreateCompatibleDC failed"); return 0; }
    int pxs[3]; for (int s = 0; s < 3; s++) pxs[s] = ui_style_px(s, sc);
    HFONT hf[3] = { 0, 0, 0 }; int ok = 1; char face[64] = "";
    for (int s = 0; s < 3 && ok; s++) {
        for (int fi = 0; faces[fi]; fi++) {
            hf[s] = CreateFontW(-pxs[s], 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, faces[fi]);
            if (!hf[s]) continue; HGDIOBJ old = SelectObject(dc, hf[s]); wchar_t got[64] = L""; GetTextFaceW(dc, 64, got); SelectObject(dc, old);
            if (!_wcsicmp(got, faces[fi])) { if (s == 0) WideCharToMultiByte(CP_ACP, 0, got, -1, face, sizeof face, NULL, NULL); break; }
            DeleteObject(hf[s]); hf[s] = NULL;
        }
        if (!hf[s]) { hf[s] = CreateFontW(-pxs[s], 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L""); if (s == 0) snprintf(face, sizeof face, "(system default)"); }
        if (!hf[s]) ok = 0;
    }
    if (!ok) { for (int s = 0; s < 3; s++) if (hf[s]) DeleteObject(hf[s]); DeleteDC(dc); ovg_set_err(g, "no usable font"); return 0; }
    snprintf(g->face, sizeof g->face, "%s", face);
    // measure
    int total_h = 0, aw = 1024, rows_x = 0; (void)rows_x;
    static const int ranges[2][2] = { { 32, 126 }, { 160, 255 } };
    int curx = 0, cury = 0, rowh = 0;
    for (int s = 0; s < 3; s++) {
        HGDIOBJ old = SelectObject(dc, hf[s]); TEXTMETRICW tm; GetTextMetricsW(dc, &tm); g->f[s].px = pxs[s]; g->f[s].lh = tm.tmHeight + 1; memset(g->f[s].g, 0, sizeof g->f[s].g);
        for (int r = 0; r < 2; r++) for (int c = ranges[r][0]; c <= ranges[r][1]; c++) {
            wchar_t wc = (wchar_t)c; SIZE sz; GetTextExtentPoint32W(dc, &wc, 1, &sz); OvgGlyph *gl = &g->f[s].g[c]; gl->adv = sz.cx; int cw = sz.cx + 4, ch = g->f[s].lh;
            if (curx + cw > aw) { curx = 0; cury += rowh; rowh = 0; }
            gl->x = curx; gl->y = cury; gl->w = cw; gl->h = ch; curx += cw; if (ch > rowh) rowh = ch;
        }
        SelectObject(dc, old);
        curx = 0; cury += rowh; rowh = 0;      // each style starts on a fresh row
    }
    total_h = cury + 4; int ah = 256; while (ah < total_h) ah *= 2; if (ah > 4096) { for (int s = 0; s < 3; s++) DeleteObject(hf[s]); DeleteDC(dc); ovg_set_err(g, "font atlas would be too large"); return 0; }
    g->atlas_w = aw; g->atlas_h = ah; g->white_x = aw - 3; g->white_y = ah - 3;
    uint8_t *px = (uint8_t *)calloc((size_t)aw * ah, 1); if (!px) { for (int s = 0; s < 3; s++) DeleteObject(hf[s]); DeleteDC(dc); ovg_set_err(g, "out of memory"); return 0; }
    for (int y = 0; y < 2; y++) for (int x = 0; x < 2; x++) px[(size_t)(g->white_y + y) * aw + g->white_x + x] = 255;
    // rasterise every glyph into a DIB cell, then copy the red channel
    BITMAPINFO bi; memset(&bi, 0, sizeof bi); bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = 256; bi.bmiHeader.biHeight = -256; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void *bits = NULL; HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0); if (!bmp || !bits) { free(px); for (int s = 0; s < 3; s++) DeleteObject(hf[s]); DeleteDC(dc); ovg_set_err(g, "CreateDIBSection failed"); return 0; }
    HGDIOBJ oldb = SelectObject(dc, bmp); SetBkMode(dc, OPAQUE); SetBkColor(dc, RGB(0, 0, 0)); SetTextColor(dc, RGB(255, 255, 255)); SetTextAlign(dc, TA_LEFT | TA_TOP);
    for (int s = 0; s < 3; s++) {
        HGDIOBJ oldf = SelectObject(dc, hf[s]);
        for (int r = 0; r < 2; r++) for (int c = ranges[r][0]; c <= ranges[r][1]; c++) {
            OvgGlyph *gl = &g->f[s].g[c]; if (gl->w > 256 || gl->h > 256) continue;
            RECT rc = { 0, 0, gl->w, gl->h }; HBRUSH br = (HBRUSH)GetStockObject(BLACK_BRUSH); FillRect(dc, &rc, br);
            wchar_t wc = (wchar_t)c; TextOutW(dc, 2, 0, &wc, 1); GdiFlush();
            const uint32_t *src = (const uint32_t *)bits;
            for (int y = 0; y < gl->h; y++) for (int x = 0; x < gl->w; x++) px[(size_t)(gl->y + y) * aw + gl->x + x] = (uint8_t)((src[y * 256 + x] >> 8) & 255);
        }
        SelectObject(dc, oldf);
    }
    SelectObject(dc, oldb); DeleteObject(bmp); for (int s = 0; s < 3; s++) DeleteObject(hf[s]); DeleteDC(dc);
    // texture
    D3D11_TEXTURE2D_DESC td; memset(&td, 0, sizeof td); td.Width = (UINT)aw; td.Height = (UINT)ah; td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_R8_UNORM; td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd; sd.pSysMem = px; sd.SysMemPitch = (UINT)aw; sd.SysMemSlicePitch = 0;
    HRESULT hr = ID3D11Device_CreateTexture2D(g->dev, &td, &sd, &g->tex); free(px);
    if (FAILED(hr)) { ovg_set_err(g, "CreateTexture2D(font) failed 0x%08lx", (unsigned long)hr); return 0; }
    hr = ID3D11Device_CreateShaderResourceView(g->dev, (ID3D11Resource *)g->tex, NULL, &g->srv);
    if (FAILED(hr)) { ovg_set_err(g, "CreateShaderResourceView(font) failed 0x%08lx", (unsigned long)hr); OVG_REL(g->tex); return 0; }
    g->font_sc = sc; g->fontbuilds++; return 1;
}
static int ovg_tw(void *u, int style, const char *s, int n) {
    OvlGfx *g = (OvlGfx *)u; const OvgFont *f = &g->f[style < 0 || style > 2 ? 0 : style]; int w = 0;
    for (int i = 0; i < n; i++) { unsigned char c = (unsigned char)s[i]; if (!f->g[c].w) c = '?'; w += f->g[c].adv; }
    return w;
}
static int ovg_lh(void *u, int style) { OvlGfx *g = (OvlGfx *)u; return g->f[style < 0 || style > 2 ? 0 : style].lh; }
static UiMetrics ovg_metrics(OvlGfx *g) { UiMetrics m; m.u = g; m.tw = ovg_tw; m.lh = ovg_lh; return m; }

static int ovg_init(OvlGfx *g, ID3D11Device *dev, void (*logfn)(const char *, ...)) {
    int forced = g->forced_fail; memset(g, 0, sizeof *g); g->forced_fail = forced; g->log = logfn;
    g->dev = dev; ID3D11Device_AddRef(dev); ID3D11Device_GetImmediateContext(dev, &g->ctx);
    for (int i = 0; i < 256; i++) { float c = (float)i / 255.f; g->lin[i] = c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
    ID3DBlob *vsb = NULL, *psb = NULL; HRESULT hr;
    if (!g->ctx) { ovg_set_err(g, "no immediate context"); goto fail; }
    if (!ovg_compile(g, "vs_main", "vs_4_0", &vsb)) goto fail;
    if (!ovg_compile(g, "ps_main", "ps_4_0", &psb)) goto fail;
    hr = ID3D11Device_CreateVertexShader(dev, ID3D10Blob_GetBufferPointer(vsb), ID3D10Blob_GetBufferSize(vsb), NULL, &g->vs); if (FAILED(hr)) { ovg_set_err(g, "CreateVertexShader failed 0x%08lx", (unsigned long)hr); goto fail; }
    hr = ID3D11Device_CreatePixelShader(dev, ID3D10Blob_GetBufferPointer(psb), ID3D10Blob_GetBufferSize(psb), NULL, &g->ps); if (FAILED(hr)) { ovg_set_err(g, "CreatePixelShader failed 0x%08lx", (unsigned long)hr); goto fail; }
    { D3D11_INPUT_ELEMENT_DESC ie[3] = { { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 }, { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                                         { "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 } };
      hr = ID3D11Device_CreateInputLayout(dev, ie, 3, ID3D10Blob_GetBufferPointer(vsb), ID3D10Blob_GetBufferSize(vsb), &g->il); if (FAILED(hr)) { ovg_set_err(g, "CreateInputLayout failed 0x%08lx", (unsigned long)hr); goto fail; } }
    ID3D10Blob_Release(vsb); ID3D10Blob_Release(psb); vsb = psb = NULL;
    { D3D11_BUFFER_DESC bd; memset(&bd, 0, sizeof bd); bd.ByteWidth = OVG_MAXQUADS * 4 * sizeof(OvgVtx); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
      hr = ID3D11Device_CreateBuffer(dev, &bd, NULL, &g->vb); if (FAILED(hr)) { ovg_set_err(g, "CreateBuffer(vertices) failed 0x%08lx", (unsigned long)hr); goto fail; }
      static uint16_t idx[OVG_MAXQUADS * 6]; for (int q = 0; q < OVG_MAXQUADS; q++) { uint16_t b = (uint16_t)(q * 4); idx[q * 6 + 0] = b; idx[q * 6 + 1] = (uint16_t)(b + 1); idx[q * 6 + 2] = (uint16_t)(b + 2); idx[q * 6 + 3] = b; idx[q * 6 + 4] = (uint16_t)(b + 2); idx[q * 6 + 5] = (uint16_t)(b + 3); }
      memset(&bd, 0, sizeof bd); bd.ByteWidth = sizeof idx; bd.Usage = D3D11_USAGE_IMMUTABLE; bd.BindFlags = D3D11_BIND_INDEX_BUFFER; D3D11_SUBRESOURCE_DATA sd; memset(&sd, 0, sizeof sd); sd.pSysMem = idx;
      hr = ID3D11Device_CreateBuffer(dev, &bd, &sd, &g->ib); if (FAILED(hr)) { ovg_set_err(g, "CreateBuffer(indices) failed 0x%08lx", (unsigned long)hr); goto fail; }
      memset(&bd, 0, sizeof bd); bd.ByteWidth = 16; bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
      hr = ID3D11Device_CreateBuffer(dev, &bd, NULL, &g->cb); if (FAILED(hr)) { ovg_set_err(g, "CreateBuffer(constants) failed 0x%08lx", (unsigned long)hr); goto fail; } }
    { D3D11_SAMPLER_DESC sd; memset(&sd, 0, sizeof sd); sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sd.MaxLOD = D3D11_FLOAT32_MAX; sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
      hr = ID3D11Device_CreateSamplerState(dev, &sd, &g->smp); if (FAILED(hr)) { ovg_set_err(g, "CreateSamplerState failed"); goto fail; }
      D3D11_BLEND_DESC bd; memset(&bd, 0, sizeof bd); bd.RenderTarget[0].BlendEnable = TRUE; bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA; bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA; bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
      bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO; bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE; bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD; bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
      hr = ID3D11Device_CreateBlendState(dev, &bd, &g->bs); if (FAILED(hr)) { ovg_set_err(g, "CreateBlendState failed"); goto fail; }
      D3D11_RASTERIZER_DESC rd; memset(&rd, 0, sizeof rd); rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
      hr = ID3D11Device_CreateRasterizerState(dev, &rd, &g->rs); if (FAILED(hr)) { ovg_set_err(g, "CreateRasterizerState failed"); goto fail; }
      D3D11_DEPTH_STENCIL_DESC dd; memset(&dd, 0, sizeof dd); dd.DepthEnable = FALSE; dd.StencilEnable = FALSE; dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO; dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
      hr = ID3D11Device_CreateDepthStencilState(dev, &dd, &g->dss); if (FAILED(hr)) { ovg_set_err(g, "CreateDepthStencilState failed"); goto fail; } }
    g->verts = (OvgVtx *)malloc(OVG_MAXQUADS * 4 * sizeof(OvgVtx)); if (!g->verts) { ovg_set_err(g, "out of memory"); goto fail; }
    if (!ovg_make_fonts(g, 1.f)) goto fail;
    g->ready = 1; return 1;
fail:
    if (vsb) ID3D10Blob_Release(vsb); if (psb) ID3D10Blob_Release(psb);
    { char e[200]; snprintf(e, sizeof e, "%s", g->err); int f2 = g->forced_fail; ovg_release(g); g->forced_fail = f2; snprintf(g->err, sizeof g->err, "%s", e); }
    return 0;
}

// ---- pipeline state save / restore ----
typedef struct {
    ID3D11InputLayout *il; D3D11_PRIMITIVE_TOPOLOGY topo; ID3D11Buffer *vb; UINT vbs, vbo; ID3D11Buffer *ib; DXGI_FORMAT ibf; UINT ibo;
    ID3D11VertexShader *vs; ID3D11Buffer *vscb; ID3D11PixelShader *ps; ID3D11ShaderResourceView *srv; ID3D11SamplerState *smp;
    ID3D11GeometryShader *gs; ID3D11HullShader *hs; ID3D11DomainShader *ds;
    ID3D11RasterizerState *rs; UINT nvp; D3D11_VIEWPORT vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]; UINT nsc; D3D11_RECT sc[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    ID3D11RenderTargetView *rtv[8]; ID3D11DepthStencilView *dsv; ID3D11BlendState *bs; float bf[4]; UINT bmask; ID3D11DepthStencilState *dss; UINT sref;
} OvgState;
static void ovg_state_save(ID3D11DeviceContext *c, OvgState *s) {
    memset(s, 0, sizeof *s);
    ID3D11DeviceContext_IAGetInputLayout(c, &s->il); ID3D11DeviceContext_IAGetPrimitiveTopology(c, &s->topo);
    ID3D11DeviceContext_IAGetVertexBuffers(c, 0, 1, &s->vb, &s->vbs, &s->vbo); ID3D11DeviceContext_IAGetIndexBuffer(c, &s->ib, &s->ibf, &s->ibo);
    ID3D11DeviceContext_VSGetShader(c, &s->vs, NULL, NULL); ID3D11DeviceContext_VSGetConstantBuffers(c, 0, 1, &s->vscb);
    ID3D11DeviceContext_PSGetShader(c, &s->ps, NULL, NULL); ID3D11DeviceContext_PSGetShaderResources(c, 0, 1, &s->srv); ID3D11DeviceContext_PSGetSamplers(c, 0, 1, &s->smp);
    ID3D11DeviceContext_GSGetShader(c, &s->gs, NULL, NULL); ID3D11DeviceContext_HSGetShader(c, &s->hs, NULL, NULL); ID3D11DeviceContext_DSGetShader(c, &s->ds, NULL, NULL);
    ID3D11DeviceContext_RSGetState(c, &s->rs);
    s->nvp = 0; ID3D11DeviceContext_RSGetViewports(c, &s->nvp, NULL); if (s->nvp > D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE) s->nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE; if (s->nvp) ID3D11DeviceContext_RSGetViewports(c, &s->nvp, s->vp);
    s->nsc = 0; ID3D11DeviceContext_RSGetScissorRects(c, &s->nsc, NULL); if (s->nsc > D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE) s->nsc = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE; if (s->nsc) ID3D11DeviceContext_RSGetScissorRects(c, &s->nsc, s->sc);
    ID3D11DeviceContext_OMGetRenderTargets(c, 8, s->rtv, &s->dsv); ID3D11DeviceContext_OMGetBlendState(c, &s->bs, s->bf, &s->bmask); ID3D11DeviceContext_OMGetDepthStencilState(c, &s->dss, &s->sref);
}
static void ovg_state_release(OvgState *s) {
    OVG_REL(s->il); OVG_REL(s->vb); OVG_REL(s->ib); OVG_REL(s->vs); OVG_REL(s->vscb); OVG_REL(s->ps); OVG_REL(s->srv); OVG_REL(s->smp); OVG_REL(s->gs); OVG_REL(s->hs); OVG_REL(s->ds); OVG_REL(s->rs);
    for (int i = 0; i < 8; i++) OVG_REL(s->rtv[i]); OVG_REL(s->dsv); OVG_REL(s->bs); OVG_REL(s->dss);
}
static void ovg_state_restore(ID3D11DeviceContext *c, OvgState *s) {
    ID3D11DeviceContext_IASetInputLayout(c, s->il); ID3D11DeviceContext_IASetPrimitiveTopology(c, s->topo);
    ID3D11DeviceContext_IASetVertexBuffers(c, 0, 1, &s->vb, &s->vbs, &s->vbo); ID3D11DeviceContext_IASetIndexBuffer(c, s->ib, s->ibf, s->ibo);
    ID3D11DeviceContext_VSSetShader(c, s->vs, NULL, 0); ID3D11DeviceContext_VSSetConstantBuffers(c, 0, 1, &s->vscb);
    ID3D11DeviceContext_PSSetShader(c, s->ps, NULL, 0); ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &s->srv); ID3D11DeviceContext_PSSetSamplers(c, 0, 1, &s->smp);
    ID3D11DeviceContext_GSSetShader(c, s->gs, NULL, 0); ID3D11DeviceContext_HSSetShader(c, s->hs, NULL, 0); ID3D11DeviceContext_DSSetShader(c, s->ds, NULL, 0);
    ID3D11DeviceContext_RSSetState(c, s->rs); ID3D11DeviceContext_RSSetViewports(c, s->nvp, s->nvp ? s->vp : NULL); ID3D11DeviceContext_RSSetScissorRects(c, s->nsc, s->nsc ? s->sc : NULL);
    ID3D11DeviceContext_OMSetRenderTargets(c, 8, s->rtv, s->dsv); ID3D11DeviceContext_OMSetBlendState(c, s->bs, s->bf, s->bmask); ID3D11DeviceContext_OMSetDepthStencilState(c, s->dss, s->sref);
}
static int ovg_state_equal(const OvgState *a, const OvgState *b, char *why, size_t wn) {
#define CMP(f) if (a->f != b->f) { snprintf(why, wn, "%s differs", #f); return 0; }
    CMP(il) CMP(topo) CMP(vb) CMP(vbs) CMP(vbo) CMP(ib) CMP(ibf) CMP(ibo) CMP(vs) CMP(vscb) CMP(ps) CMP(srv) CMP(smp) CMP(gs) CMP(hs) CMP(ds) CMP(rs) CMP(nvp) CMP(nsc) CMP(dsv) CMP(bs) CMP(bmask) CMP(dss) CMP(sref)
    for (int i = 0; i < 8; i++) CMP(rtv[i])
    for (int i = 0; i < 4; i++) CMP(bf[i])
    if (a->nvp && memcmp(a->vp, b->vp, a->nvp * sizeof a->vp[0])) { snprintf(why, wn, "viewports differ"); return 0; }
    if (a->nsc && memcmp(a->sc, b->sc, a->nsc * sizeof a->sc[0])) { snprintf(why, wn, "scissors differ"); return 0; }
#undef CMP
    return 1;
}

// ---- the draw list -> quads ----
static void ovg_quad(OvlGfx *g, float x, float y, float w, float h, float u0, float v0, float u1, float v1, const float c[4]) {
    if (g->nq >= OVG_MAXQUADS) return; OvgVtx *v = g->verts + g->nq * 4; g->nq++;
    v[0] = (OvgVtx){ x, y, u0, v0, c[0], c[1], c[2], c[3] }; v[1] = (OvgVtx){ x + w, y, u1, v0, c[0], c[1], c[2], c[3] }; v[2] = (OvgVtx){ x + w, y + h, u1, v1, c[0], c[1], c[2], c[3] }; v[3] = (OvgVtx){ x, y + h, u0, v1, c[0], c[1], c[2], c[3] };
}
static void ovg_color(const OvlGfx *g, uint32_t c, int linear, float o[4]) {
    int a = (int)(c >> 24), r = (int)((c >> 16) & 255), gg = (int)((c >> 8) & 255), b = (int)(c & 255);
    if (linear) { o[0] = g->lin[r]; o[1] = g->lin[gg]; o[2] = g->lin[b]; } else { o[0] = r / 255.f; o[1] = gg / 255.f; o[2] = b / 255.f; }
    o[3] = a / 255.f;
}
static void ovg_build_quads(OvlGfx *g, const UiDraw *d, int linear) {
    g->nq = 0; float iw = 1.f / (float)g->atlas_w, ih = 1.f / (float)g->atlas_h;
    for (int i = 0; i < d->n; i++) {
        const UiCmd *c = &d->c[i]; float col[4]; ovg_color(g, c->col, linear, col);
        if (c->kind == 0) { float u = (g->white_x + 1) * iw, v = (g->white_y + 1) * ih; ovg_quad(g, (float)c->x, (float)c->y, (float)c->w, (float)c->h, u, v, u, v, col); }
        else { const OvgFont *f = &g->f[c->style < 0 || c->style > 2 ? 0 : c->style]; int x = c->x;
            for (const unsigned char *p = (const unsigned char *)c->txt; *p; p++) { unsigned ch = *p; if (!f->g[ch].w) ch = '?'; const OvgGlyph *gl = &f->g[ch];
                if (ch != ' ' && gl->w) ovg_quad(g, (float)(x - 2), (float)c->y, (float)gl->w, (float)gl->h, gl->x * iw, gl->y * ih, (gl->x + gl->w) * iw, (gl->y + gl->h) * ih, col);
                x += gl->adv; } }
    }
}
// Draws the list onto rtv (w x h pixels) and restores the pipeline. linear = 1 for *_SRGB / float formats (the colours are converted). Returns 0 on any failure (state is restored anyway).
static int ovg_draw(OvlGfx *g, ID3D11DeviceContext *c, ID3D11RenderTargetView *rtv, int w, int h, int linear, const UiDraw *d) {
    if (!g->ready || !c || !rtv || w < 1 || h < 1) return 0;
    ovg_build_quads(g, d, linear); if (!g->nq) return 1;
    OvgState st; ovg_state_save(c, &st); int ok = 0;
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ID3D11DeviceContext_Map(c, (ID3D11Resource *)g->cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { float *f = (float *)m.pData; f[0] = 2.f / (float)w; f[1] = 2.f / (float)h; f[2] = f[3] = 0; ID3D11DeviceContext_Unmap(c, (ID3D11Resource *)g->cb, 0); } else goto done;
    if (SUCCEEDED(ID3D11DeviceContext_Map(c, (ID3D11Resource *)g->vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { memcpy(m.pData, g->verts, (size_t)g->nq * 4 * sizeof(OvgVtx)); ID3D11DeviceContext_Unmap(c, (ID3D11Resource *)g->vb, 0); } else goto done;
    {
        UINT stride = sizeof(OvgVtx), off = 0; D3D11_VIEWPORT vp = { 0, 0, (float)w, (float)h, 0, 1 }; float bf[4] = { 0, 0, 0, 0 };
        ID3D11RenderTargetView *rt[8] = { rtv, NULL, NULL, NULL, NULL, NULL, NULL, NULL };
        ID3D11DeviceContext_OMSetRenderTargets(c, 8, rt, NULL); ID3D11DeviceContext_OMSetBlendState(c, g->bs, bf, 0xFFFFFFFFu); ID3D11DeviceContext_OMSetDepthStencilState(c, g->dss, 0);
        ID3D11DeviceContext_RSSetState(c, g->rs); ID3D11DeviceContext_RSSetViewports(c, 1, &vp); ID3D11DeviceContext_RSSetScissorRects(c, 0, NULL);
        ID3D11DeviceContext_IASetInputLayout(c, g->il); ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ID3D11DeviceContext_IASetVertexBuffers(c, 0, 1, &g->vb, &stride, &off); ID3D11DeviceContext_IASetIndexBuffer(c, g->ib, DXGI_FORMAT_R16_UINT, 0);
        ID3D11DeviceContext_VSSetShader(c, g->vs, NULL, 0); ID3D11DeviceContext_VSSetConstantBuffers(c, 0, 1, &g->cb);
        ID3D11DeviceContext_GSSetShader(c, NULL, NULL, 0); ID3D11DeviceContext_HSSetShader(c, NULL, NULL, 0); ID3D11DeviceContext_DSSetShader(c, NULL, NULL, 0);
        ID3D11DeviceContext_PSSetShader(c, g->ps, NULL, 0); ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &g->srv); ID3D11DeviceContext_PSSetSamplers(c, 0, 1, &g->smp);
        ID3D11DeviceContext_DrawIndexed(c, (UINT)g->nq * 6, 0, 0); g->draws++; ok = 1;
    }
done:
    ovg_state_restore(c, &st); ovg_state_release(&st); return ok;
}
#endif
