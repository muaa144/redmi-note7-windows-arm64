/*
 * d3dtext.c - glyph-atlas paths of D3D11 and real Direct2D + DirectWrite text, Adreno vs Microsoft Basic Render.
 * (no CRT, no SDK headers; COM through vtable slot numbers; slots of D2D/DWrite taken from d2d1.h / d2d1_1.h / dwrite.h
 *  of SDK 10.0.28000 and checked by running the x64 build on the PC.) Shader bytecode: shaders.h (vs_fs) + shaders_text.h.
 * Usage: d3dtext.exe [output directory]   default C:\lav. Writes <dir>\d3dtext.txt (x86 build: d3dtext_x86.txt) and
 * <dir>\d3dtext_<adapter>_<case>.raw (BGRA, tightly packed, size in the log) for the D2D cases.
 * Group A (on every adapter, compared with a CPU mirror): A8 / R8 / RG8 / BGRA8 / RGBA8 textures of 1x1 .. 2048x2048:
 *   init data; one UpdateSubresource box at 13,7 37x21; 40 small unaligned boxes (some with padded source pitch);
 *   staging Map(WRITE) + CopySubresourceRegion boxes; default->default CopySubresourceRegion boxes; dynamic
 *   Map(WRITE_DISCARD) + CopySubresourceRegion. Readback after every step through staging. For A8 / R8 the atlas is then
 *   sampled into a BGRA8 target: colour x coverage with SRC_ALPHA/INV_SRC_ALPHA, and dual source SRC1_COLOR/INV_SRC1_COLOR.
 * Group B: D2D DXGI-surface render target (CreateDxgiSurfaceRenderTarget) and ID2D1DeviceContext + CreateBitmapFromDxgiSurface,
 *   Segoe UI 12/16/32 pt Latin + Cyrillic, white on dark and black on light, ALIASED / GRAYSCALE / CLEARTYPE, FillRectangle, DrawLine.
 *   Every adapter's picture is compared with the Basic Render picture at the end.
 */
typedef void *HANDLE; typedef unsigned long DWORD; typedef unsigned int UINT; typedef long HRESULT; typedef int BOOL;
#ifdef _M_IX86
typedef unsigned long SIZE_T;
#define SUFFIX "_x86"
#define BANNER "d3dtext (x86)\r\n"
#elif defined(_M_X64)
typedef unsigned long long SIZE_T;
#define SUFFIX ""
#define BANNER "d3dtext (x64)\r\n"
#else
typedef unsigned long long SIZE_T;
#define SUFFIX ""
#define BANNER "d3dtext (arm64)\r\n"
#endif
typedef unsigned short WCHAR; typedef unsigned char BYTE;
typedef struct { unsigned long a; unsigned short b, c; unsigned char d[8]; } GUID;
#define NULL ((void *)0)
#define S_OK 0
#define FAILED(hr) ((HRESULT)(hr) < 0)
#define SUCCEEDED(hr) ((HRESULT)(hr) >= 0)
__declspec(dllimport) HANDLE __stdcall CreateFileA(const char *, DWORD, DWORD, void *, DWORD, DWORD, HANDLE);
__declspec(dllimport) BOOL __stdcall WriteFile(HANDLE, const void *, DWORD, DWORD *, void *);
__declspec(dllimport) BOOL __stdcall FlushFileBuffers(HANDLE);
__declspec(dllimport) BOOL __stdcall CloseHandle(HANDLE);
__declspec(dllimport) void __stdcall ExitProcess(UINT);
__declspec(dllimport) BOOL __stdcall QueryPerformanceCounter(long long *);
__declspec(dllimport) BOOL __stdcall QueryPerformanceFrequency(long long *);
__declspec(dllimport) void *__stdcall VirtualAlloc(void *, SIZE_T, DWORD, DWORD);
__declspec(dllimport) char *__stdcall GetCommandLineA(void);
__declspec(dllimport) HRESULT __stdcall CreateDXGIFactory1(const GUID *, void **);
__declspec(dllimport) HRESULT __stdcall D3D11CreateDevice(void *, int, void *, UINT, const int *, UINT, UINT, void **, int *, void **);
__declspec(dllimport) HRESULT __stdcall D2D1CreateFactory(int, const GUID *, const void *, void **);
__declspec(dllimport) HRESULT __stdcall DWriteCreateFactory(int, const GUID *, void **);
#include "shaders.h"
#include "shaders_text.h"

typedef struct { WCHAR Description[128]; UINT VendorId, DeviceId, SubSysId, Revision;
                 SIZE_T DedicatedVideoMemory, DedicatedSystemMemory, SharedSystemMemory; struct { DWORD lo; long hi; } Luid; UINT Flags; } ADAPTER_DESC1;
typedef struct { UINT Width, Height, MipLevels, ArraySize; int Format; struct { UINT Count, Quality; } SampleDesc;
                 int Usage; UINT BindFlags, CPUAccessFlags, MiscFlags; } TEX2D_DESC;
typedef struct { void *pData; UINT RowPitch, DepthPitch; } MAPPED;
typedef struct { const void *pSysMem; UINT SysMemPitch, SysMemSlicePitch; } SUBDATA;
typedef struct { UINT left, top, front, right, bottom, back; } BOX;
typedef struct { float x, y, w, h, mind, maxd; } VIEWPORT;
typedef struct { int Filter, U, V, W; float Bias; UINT Aniso; int Cmp; float Border[4]; float MinLod, MaxLod; } SAMPLER_DESC;
typedef struct { BOOL Enable; int Src, Dst, Op, SrcA, DstA, OpA; BYTE Mask; } RTBLEND;
typedef struct { BOOL A2C, Independent; RTBLEND RT[8]; } BLEND_DESC;
/* D2D */
typedef struct { float r, g, b, a; } COLORF;
typedef struct { float x, y; } PT2F;
typedef struct { float l, t, r, b; } RECTF;
typedef struct { int type; int format, alpha; float dpiX, dpiY; int usage, minLevel; } RT_PROPS;
typedef struct { int format, alpha; float dpiX, dpiY; int options; void *colorContext; } BMP_PROPS1;

#define VT(o, n) ((*(void ***)(o))[n])
#define QueryInterface(o, iid, pp) ((HRESULT (__stdcall *)(void *, const GUID *, void **))VT(o, 0))(o, iid, pp)
#define Release(o)                 ((unsigned long (__stdcall *)(void *))VT(o, 2))(o)
#define EnumAdapters1(f, i, pp)    ((HRESULT (__stdcall *)(void *, UINT, void **))VT(f, 12))(f, i, pp)
#define GetDesc1(a, d)             ((HRESULT (__stdcall *)(void *, ADAPTER_DESC1 *))VT(a, 10))(a, d)
#define CreateTexture2D(d, t, i, pp) ((HRESULT (__stdcall *)(void *, const TEX2D_DESC *, const SUBDATA *, void **))VT(d, 5))(d, t, i, pp)
#define CreateSRV(d, r, pp)        ((HRESULT (__stdcall *)(void *, void *, void *, void **))VT(d, 7))(d, r, NULL, pp)
#define CreateRTV(d, r, pp)        ((HRESULT (__stdcall *)(void *, void *, void *, void **))VT(d, 9))(d, r, NULL, pp)
#define CreateVS(d, b, l, pp)      ((HRESULT (__stdcall *)(void *, const void *, SIZE_T, void *, void **))VT(d, 12))(d, b, l, NULL, pp)
#define CreatePS(d, b, l, pp)      ((HRESULT (__stdcall *)(void *, const void *, SIZE_T, void *, void **))VT(d, 15))(d, b, l, NULL, pp)
#define CreateBlend(d, bd, pp)     ((HRESULT (__stdcall *)(void *, const BLEND_DESC *, void **))VT(d, 20))(d, bd, pp)
#define CreateSampler(d, sd, pp)   ((HRESULT (__stdcall *)(void *, const SAMPLER_DESC *, void **))VT(d, 23))(d, sd, pp)
#define PSSetSRV(c, pv)            ((void (__stdcall *)(void *, UINT, UINT, void **))VT(c, 8))(c, 0, 1, pv)
#define PSSetShader(c, s)          ((void (__stdcall *)(void *, void *, void *, UINT))VT(c, 9))(c, s, NULL, 0)
#define PSSetSamplers(c, ps)       ((void (__stdcall *)(void *, UINT, UINT, void **))VT(c, 10))(c, 0, 1, ps)
#define VSSetShader(c, s)          ((void (__stdcall *)(void *, void *, void *, UINT))VT(c, 11))(c, s, NULL, 0)
#define Draw(c, n)                 ((void (__stdcall *)(void *, UINT, UINT))VT(c, 13))(c, n, 0)
#define CtxMapT(c, r, t, m)        ((HRESULT (__stdcall *)(void *, void *, UINT, int, UINT, MAPPED *))VT(c, 14))(c, r, 0, t, 0, m)
#define CtxUnmap(c, r)             ((void (__stdcall *)(void *, void *, UINT))VT(c, 15))(c, r, 0)
#define IASetLayout(c, l)          ((void (__stdcall *)(void *, void *))VT(c, 17))(c, l)
#define IASetTopology(c, t)        ((void (__stdcall *)(void *, int))VT(c, 24))(c, t)
#define OMSetRT(c, pv)             ((void (__stdcall *)(void *, UINT, void **, void *))VT(c, 33))(c, 1, pv, NULL)
#define OMSetBlend(c, b)           ((void (__stdcall *)(void *, void *, const float *, UINT))VT(c, 35))(c, b, NULL, 0xffffffff)
#define RSSetViewports(c, v)       ((void (__stdcall *)(void *, UINT, const VIEWPORT *))VT(c, 44))(c, 1, v)
#define CtxCopyRegion(c, dst, dx, dy, src, box) ((void (__stdcall *)(void *, void *, UINT, UINT, UINT, UINT, void *, UINT, const BOX *))VT(c, 46))(c, dst, 0, dx, dy, 0, src, 0, box)
#define CtxCopy(c, dst, src)       ((void (__stdcall *)(void *, void *, void *))VT(c, 47))(c, dst, src)
#define CtxUpdate(c, r, box, p, pitch) ((void (__stdcall *)(void *, void *, UINT, const BOX *, const void *, UINT, UINT))VT(c, 48))(c, r, 0, box, p, pitch, 0)
#define CtxClear(c, v, col)        ((void (__stdcall *)(void *, void *, const float *))VT(c, 50))(c, v, col)
/* ID2D1Factory(1) */
#define F_CreateDxgiSurfaceRT(f, s, p, pp) ((HRESULT (__stdcall *)(void *, void *, const RT_PROPS *, void **))VT(f, 15))(f, s, p, pp)
#define F1_CreateDevice(f, d, pp)  ((HRESULT (__stdcall *)(void *, void *, void **))VT(f, 17))(f, d, pp)
/* ID2D1Device */
#define D_CreateDC(d, o, pp)       ((HRESULT (__stdcall *)(void *, int, void **))VT(d, 4))(d, o, pp)
/* ID2D1RenderTarget */
#define RT_CreateSolidBrush(r, c, pp) ((HRESULT (__stdcall *)(void *, const COLORF *, const void *, void **))VT(r, 8))(r, c, NULL, pp)
#define RT_DrawLine(r, a, b, br, w) ((void (__stdcall *)(void *, PT2F, PT2F, void *, float, void *))VT(r, 15))(r, a, b, br, w, NULL)
#define RT_FillRect(r, rc, br)     ((void (__stdcall *)(void *, const RECTF *, void *))VT(r, 17))(r, rc, br)
#define RT_DrawText(r, s, n, f, rc, br) ((void (__stdcall *)(void *, const WCHAR *, UINT, void *, const RECTF *, void *, int, int))VT(r, 27))(r, s, n, f, rc, br, 0, 0)
#define RT_SetTextAA(r, m)         ((void (__stdcall *)(void *, int))VT(r, 34))(r, m)
#define RT_Clear(r, c)             ((void (__stdcall *)(void *, const COLORF *))VT(r, 47))(r, c)
#define RT_BeginDraw(r)            ((void (__stdcall *)(void *))VT(r, 48))(r)
#define RT_EndDraw(r)              ((HRESULT (__stdcall *)(void *, void *, void *))VT(r, 49))(r, NULL, NULL)
#define RT_SetDpi(r, x, y)         ((void (__stdcall *)(void *, float, float))VT(r, 51))(r, x, y)
/* ID2D1DeviceContext */
#define DC_BitmapFromSurface(d, s, p, pp) ((HRESULT (__stdcall *)(void *, void *, const BMP_PROPS1 *, void **))VT(d, 62))(d, s, p, pp)
#define DC_SetTarget(d, i)         ((void (__stdcall *)(void *, void *))VT(d, 74))(d, i)
/* IDWriteFactory */
#define DW_CreateTextFormat(f, fam, w, sz, loc, pp) ((HRESULT (__stdcall *)(void *, const WCHAR *, void *, int, int, int, float, const WCHAR *, void **))VT(f, 15))(f, fam, NULL, w, 0, 5, sz, loc, pp)

static const GUID IID_Factory1     = { 0x770aae78, 0xf26f, 0x4dba, { 0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87 } };
static const GUID IID_DXGISurface  = { 0xcafcb56c, 0x6ac3, 0x4889, { 0xbf, 0x47, 0x9e, 0x23, 0xbb, 0xd2, 0x60, 0xec } };
static const GUID IID_DXGIDevice   = { 0x54ec77fa, 0x1377, 0x44e6, { 0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c } };
static const GUID IID_D2DFactory1  = { 0xbb12d362, 0xdaee, 0x4b9a, { 0xaa, 0x1d, 0x14, 0xba, 0x40, 0x1c, 0xfa, 0x1f } };
static const GUID IID_DWriteFactory = { 0xb859ee5a, 0xd838, 0x4b5b, { 0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48 } };

static HANDLE gOut;
static char gDir[260];
static void Put(const char *s) { DWORD n = 0, w; while (s[n]) n++; WriteFile(gOut, s, n, &w, NULL); FlushFileBuffers(gOut); }
static void Hex(unsigned long long v, int digits) {
    char b[20]; int i; for (i = 0; i < digits; i++) { int d = (int)((v >> (4 * (digits - 1 - i))) & 15); b[i] = (char)(d < 10 ? '0' + d : 'a' + d - 10); }
    b[digits] = 0; Put(b);
}
static void Dec(UINT v) { char b[16]; int i = 15; b[i] = 0; do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v); Put(b + i); }
static void Fail(const char *what, HRESULT hr) { Put(" !! "); Put(what); Put(" "); Hex((unsigned)hr, 8); }
static char *Cat(char *d, const char *s) { while (*s) *d++ = *s++; *d = 0; return d; }
static void Zero(void *p, UINT n) { volatile char *z = (volatile char *)p; while (n--) *z++ = 0; }
static double Secs(long long t0) { long long f, t; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t); return (double)(t - t0) / (double)f; }

static BYTE *gSrc, *gMir, *gSwM;                       /* upload scratch, CPU mirror of the atlas, CPU mirror of the staging source */
static BYTE Pat(UINT x, UINT y, UINT b, UINT v) { return (BYTE)(x * 7 + y * 13 + b * 29 + v * 101 + ((x ^ y) >> 3) + 1); }
static UINT gRnd = 12345;
static UINT Rnd(void) { gRnd = gRnd * 1103515245u + 12345u; return gRnd >> 8; }
/* random unaligned box of at most mw x mh inside w x h */
static void RBox(UINT w, UINT h, UINT mw, UINT mh, UINT *x, UINT *y, UINT *bw, UINT *bh) {
    if (mw > w) mw = w; if (mh > h) mh = h;
    *bw = 1 + Rnd() % mw; *bh = 1 + Rnd() % mh; *x = Rnd() % (w - *bw + 1); *y = Rnd() % (h - *bh + 1);
}

/* ============================== group A ============================== */
/* read the texture back through staging and compare with gMir */
static void ReadCheck(void *ctx, void *tex, void *st, UINT w, UINT h, UINT bpp, const char *step) {
    MAPPED m; HRESULT hr; UINT x, y, b, bad = 0, fx = 0, fy = 0, fb = 0; BYTE got = 0, want = 0;
    Put(" "); Put(step);
    CtxCopy(ctx, st, tex);
    hr = CtxMapT(ctx, st, 1, &m);
    if (FAILED(hr)) { Fail("Map(READ)", hr); return; }
    for (y = 0; y < h; y++) {
        const BYTE *row = (const BYTE *)m.pData + (SIZE_T)y * m.RowPitch, *e = gMir + (SIZE_T)y * w * bpp;
        for (x = 0; x < w * bpp; x++) if (row[x] != e[x]) { if (!bad) { fx = x / bpp; fy = y; fb = x % bpp; got = row[x]; want = e[x]; } bad++; }
    }
    CtxUnmap(ctx, st);
    if (!bad) Put(" ok");
    else { Put(" BAD "); Dec(bad); Put("/"); Dec(w * h * bpp); Put(" first("); Dec(fx); Put(","); Dec(fy); Put(","); Dec(fb);
           Put(") got "); Hex(got, 2); Put(" want "); Hex(want, 2); Put(" pitch "); Dec(m.RowPitch); }
}
static void MirBox(UINT dx, UINT dy, UINT bw, UINT bh, UINT w, UINT bpp, const BYTE *src, UINT spitch) {
    UINT x, y; for (y = 0; y < bh; y++) for (x = 0; x < bw * bpp; x++) gMir[(SIZE_T)(dy + y) * w * bpp + dx * bpp + x] = src[(SIZE_T)y * spitch + x];
}

/* the atlas sampled into a BGRA8 target, text colour (1, .5, .25) x coverage; mode 0 = SRC_ALPHA/INV_SRC_ALPHA, 1 = dual source */
static void DrawCheck(void *dev, void *ctx, void *tex, UINT w, UINT h, int isR) {
    TEX2D_DESC td; void *rt = NULL, *rtv = NULL, *st = NULL, *srv = NULL, *vs = NULL, *ps[2] = { 0 }, *smp = NULL, *bl[2] = { 0 }, *nul = NULL;
    SAMPLER_DESC sd; BLEND_DESC bd; VIEWPORT vp; HRESULT hr; MAPPED m; int mode;
    static const float clr[4] = { 26 / 255.0f, 51 / 255.0f, 77 / 255.0f, 1.0f };
    Zero(&td, sizeof(td));
    td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.Format = 87; td.SampleDesc.Count = 1; td.BindFlags = 0x20;
    hr = CreateTexture2D(dev, &td, NULL, &rt); if (SUCCEEDED(hr)) hr = CreateRTV(dev, rt, &rtv);
    td.Usage = 3; td.BindFlags = 0; td.CPUAccessFlags = 0x20000;
    if (SUCCEEDED(hr)) hr = CreateTexture2D(dev, &td, NULL, &st);
    if (SUCCEEDED(hr)) hr = CreateSRV(dev, tex, &srv);
    if (SUCCEEDED(hr)) hr = CreateVS(dev, vs_fs, sizeof(vs_fs), &vs);
    if (SUCCEEDED(hr)) hr = isR ? CreatePS(dev, ps_txt_r, sizeof(ps_txt_r), &ps[0]) : CreatePS(dev, ps_txt_a, sizeof(ps_txt_a), &ps[0]);
    if (SUCCEEDED(hr)) hr = isR ? CreatePS(dev, ps_ct_r, sizeof(ps_ct_r), &ps[1]) : CreatePS(dev, ps_ct_a, sizeof(ps_ct_a), &ps[1]);
    Zero(&sd, sizeof(sd)); sd.U = 3; sd.V = 3; sd.W = 3; sd.Aniso = 1; sd.Cmp = 1; sd.MaxLod = 3.4e38f;
    if (SUCCEEDED(hr)) hr = CreateSampler(dev, &sd, &smp);
    Zero(&bd, sizeof(bd));
    bd.RT[0].Enable = 1; bd.RT[0].Src = 5; bd.RT[0].Dst = 6; bd.RT[0].Op = 1; bd.RT[0].SrcA = 2; bd.RT[0].DstA = 6; bd.RT[0].OpA = 1; bd.RT[0].Mask = 15;
    if (SUCCEEDED(hr)) hr = CreateBlend(dev, &bd, &bl[0]);
    bd.RT[0].Src = 16; bd.RT[0].Dst = 17; bd.RT[0].SrcA = 18; bd.RT[0].DstA = 19;
    if (SUCCEEDED(hr)) hr = CreateBlend(dev, &bd, &bl[1]);
    if (FAILED(hr)) { Fail("draw setup", hr); goto out; }
    vp.x = 0; vp.y = 0; vp.w = (float)w; vp.h = (float)h; vp.mind = 0; vp.maxd = 1;
    for (mode = 0; mode < 2; mode++) {
        UINT x, y, b, bad = 0, fx = 0, fy = 0, maxd = 0; BYTE g4[4] = { 0 }, w4[4] = { 0 };
        Put(mode ? " | draw dual-source" : " | draw alpha-blend");
        OMSetRT(ctx, &rtv); RSSetViewports(ctx, &vp); IASetTopology(ctx, 4); IASetLayout(ctx, NULL);
        CtxClear(ctx, rtv, clr);
        VSSetShader(ctx, vs); PSSetShader(ctx, ps[mode]); PSSetSRV(ctx, &srv); PSSetSamplers(ctx, &smp); OMSetBlend(ctx, bl[mode]);
        Draw(ctx, 3);
        PSSetSRV(ctx, &nul); OMSetRT(ctx, &nul); OMSetBlend(ctx, NULL);
        CtxCopy(ctx, st, rt);
        hr = CtxMapT(ctx, st, 1, &m);
        if (FAILED(hr)) { Fail("Map(READ)", hr); continue; }
        for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
            const BYTE *p = (const BYTE *)m.pData + (SIZE_T)y * m.RowPitch + x * 4; float a = gMir[(SIZE_T)y * w + x] / 255.0f, e[4]; BYTE eb[4]; int diff = 0;
            /* RGBA expectation; dst = clear colour */
            if (!mode) { e[0] = 1.0f * a + clr[0] * (1 - a); e[1] = 0.5f * a + clr[1] * (1 - a); e[2] = 0.25f * a + clr[2] * (1 - a); e[3] = a + clr[3] * (1 - a); }
            else { float f1 = a * a, f2 = 1 - a;
                   e[0] = 1.0f * a + clr[0] * (1 - a); e[1] = 0.5f * f1 + clr[1] * (1 - f1); e[2] = 0.25f * f2 + clr[2] * (1 - f2); e[3] = 1.0f * a + clr[3] * (1 - a); }
            eb[0] = (BYTE)(e[2] * 255.0f + 0.5f); eb[1] = (BYTE)(e[1] * 255.0f + 0.5f); eb[2] = (BYTE)(e[0] * 255.0f + 0.5f); eb[3] = (BYTE)(e[3] * 255.0f + 0.5f);   /* BGRA */
            for (b = 0; b < 4; b++) { int d = (int)p[b] - (int)eb[b]; if (d < 0) d = -d; if ((UINT)d > maxd) maxd = (UINT)d; if (d > 2) diff = 1; }
            if (diff) { if (!bad) { fx = x; fy = y; for (b = 0; b < 4; b++) { g4[b] = p[b]; w4[b] = eb[b]; } } bad++; }
        }
        CtxUnmap(ctx, st);
        if (!bad) { Put(" ok maxdiff "); Dec(maxd); }
        else { Put(" BAD "); Dec(bad); Put("/"); Dec(w * h); Put(" maxdiff "); Dec(maxd); Put(" first("); Dec(fx); Put(","); Dec(fy); Put(") got ");
               for (b = 0; b < 4; b++) Hex(g4[b], 2); Put(" want "); for (b = 0; b < 4; b++) Hex(w4[b], 2); }
    }
out:
    if (bl[1]) Release(bl[1]); if (bl[0]) Release(bl[0]); if (smp) Release(smp); if (ps[1]) Release(ps[1]); if (ps[0]) Release(ps[0]);
    if (vs) Release(vs); if (srv) Release(srv); if (st) Release(st); if (rtv) Release(rtv); if (rt) Release(rt);
}

static void Atlas(void *dev, void *ctx, const char *name, int fmt, UINT bpp, UINT w, UINT h) {
    TEX2D_DESC td; void *tex = NULL, *st = NULL, *sw = NULL, *t2 = NULL, *dyn = NULL; SUBDATA sd; HRESULT hr; BOX box; MAPPED m;
    UINT i, k, x, y, b, bx, by, bw, bh, dx, dy, pitch;
    Put("  "); Put(name); Put(" "); Dec(w); Put("x"); Dec(h); Put(":");
    gRnd = w * 131 + h * 7 + (UINT)fmt;
    Zero(&td, sizeof(td));
    td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.Format = fmt; td.SampleDesc.Count = 1;
    td.Usage = 3; td.CPUAccessFlags = 0x20000;
    hr = CreateTexture2D(dev, &td, NULL, &st);
    if (FAILED(hr)) { Fail("staging(READ)", hr); Put("\r\n"); return; }
    td.Usage = 0; td.CPUAccessFlags = 0; td.BindFlags = 8;
    for (i = 0; i < w * h * bpp; i++) gMir[i] = Pat((i / bpp) % w, (i / bpp) / w, i % bpp, 1);
    sd.pSysMem = gMir; sd.SysMemPitch = w * bpp; sd.SysMemSlicePitch = 0;
    hr = CreateTexture2D(dev, &td, &sd, &tex);
    if (FAILED(hr)) { Fail("create", hr); Put("\r\n"); Release(st); return; }
    ReadCheck(ctx, tex, st, w, h, bpp, "init");
    /* 1. one glyph at an unaligned place: 13,7 37x21 (clipped for small textures) */
    bx = w > 13 ? 13 : 0; by = h > 7 ? 7 : 0; bw = w - bx < 37 ? w - bx : 37; bh = h - by < 21 ? h - by : 21;
    for (y = 0; y < bh; y++) for (x = 0; x < bw * bpp; x++) gSrc[y * bw * bpp + x] = Pat(bx + x / bpp, by + y, x % bpp, 2);
    box.left = bx; box.top = by; box.right = bx + bw; box.bottom = by + bh; box.front = 0; box.back = 1;
    CtxUpdate(ctx, tex, &box, gSrc, bw * bpp); MirBox(bx, by, bw, bh, w, bpp, gSrc, bw * bpp);
    ReadCheck(ctx, tex, st, w, h, bpp, "| box13,7");
    /* 2. 40 small glyph-like boxes in a row, every third with a padded source pitch */
    for (k = 0; k < 40; k++) {
        RBox(w, h, 24, 30, &bx, &by, &bw, &bh);
        pitch = bw * bpp + ((k % 3) == 1 ? 3 : 0);
        for (y = 0; y < bh; y++) for (x = 0; x < pitch; x++) gSrc[y * pitch + x] = Pat(x / bpp + bx, y + by, x % bpp, 10 + k);
        box.left = bx; box.top = by; box.right = bx + bw; box.bottom = by + bh;
        CtxUpdate(ctx, tex, &box, gSrc, pitch); MirBox(bx, by, bw, bh, w, bpp, gSrc, pitch);
    }
    ReadCheck(ctx, tex, st, w, h, bpp, "| 40 boxes");
    /* 3. staging Map(WRITE) of a few regions, CopySubresourceRegion of those regions into the atlas */
    td.Usage = 3; td.BindFlags = 0; td.CPUAccessFlags = 0x30000;
    hr = CreateTexture2D(dev, &td, NULL, &sw);
    if (FAILED(hr)) Fail("| staging(WRITE)", hr);
    else if (FAILED(hr = CtxMapT(ctx, sw, 2, &m))) Fail("| Map(WRITE)", hr);
    else {
        UINT R[6][4];
        for (k = 0; k < 6; k++) {
            RBox(w, h, 40, 24, &R[k][0], &R[k][1], &R[k][2], &R[k][3]);
            for (y = 0; y < R[k][3]; y++) for (x = 0; x < R[k][2] * bpp; x++) {
                BYTE v = Pat(R[k][0] + x / bpp, R[k][1] + y, x % bpp, 50 + k);
                ((BYTE *)m.pData)[(SIZE_T)(R[k][1] + y) * m.RowPitch + R[k][0] * bpp + x] = v;
                gSwM[(SIZE_T)(R[k][1] + y) * w * bpp + R[k][0] * bpp + x] = v;
            }
        }
        CtxUnmap(ctx, sw);
        for (k = 0; k < 6; k++) {
            dx = Rnd() % (w - R[k][2] + 1); dy = Rnd() % (h - R[k][3] + 1);
            box.left = R[k][0]; box.top = R[k][1]; box.right = R[k][0] + R[k][2]; box.bottom = R[k][1] + R[k][3];
            CtxCopyRegion(ctx, tex, dx, dy, sw, &box);
            MirBox(dx, dy, R[k][2], R[k][3], w, bpp, gSwM + (SIZE_T)R[k][1] * w * bpp + R[k][0] * bpp, w * bpp);
        }
        ReadCheck(ctx, tex, st, w, h, bpp, "| staging Map(WRITE)+CSR");
    }
    /* 4. default -> default CopySubresourceRegion of partial rectangles */
    td.Usage = 0; td.CPUAccessFlags = 0; td.BindFlags = 8;
    for (i = 0; i < w * h * bpp; i++) gSrc[i] = Pat((i / bpp) % w, (i / bpp) / w, i % bpp, 70);
    sd.pSysMem = gSrc; sd.SysMemPitch = w * bpp;
    hr = CreateTexture2D(dev, &td, &sd, &t2);
    if (FAILED(hr)) Fail("| default#2", hr);
    else {
        for (k = 0; k < 6; k++) {
            RBox(w, h, 33, 19, &bx, &by, &bw, &bh); dx = Rnd() % (w - bw + 1); dy = Rnd() % (h - bh + 1);
            box.left = bx; box.top = by; box.right = bx + bw; box.bottom = by + bh;
            CtxCopyRegion(ctx, tex, dx, dy, t2, &box);
            MirBox(dx, dy, bw, bh, w, bpp, gSrc + (SIZE_T)by * w * bpp + bx * bpp, w * bpp);
        }
        ReadCheck(ctx, tex, st, w, h, bpp, "| default CSR");
    }
    /* 5. dynamic Map(WRITE_DISCARD) twice, each followed by CopySubresourceRegion of a box into the atlas */
    td.Usage = 2; td.CPUAccessFlags = 0x10000; td.BindFlags = 8;
    hr = CreateTexture2D(dev, &td, NULL, &dyn);
    if (FAILED(hr)) Fail("| dynamic", hr);
    else for (k = 0; k < 2; k++) {
        if (FAILED(hr = CtxMapT(ctx, dyn, 4, &m))) { Fail("| Map(WRITE_DISCARD)", hr); break; }
        for (y = 0; y < h; y++) for (x = 0; x < w * bpp; x++) {
            BYTE v = Pat(x / bpp, y, x % bpp, 80 + k); ((BYTE *)m.pData)[(SIZE_T)y * m.RowPitch + x] = v; gSrc[(SIZE_T)y * w * bpp + x] = v;
        }
        CtxUnmap(ctx, dyn);
        RBox(w, h, 45, 27, &bx, &by, &bw, &bh); dx = Rnd() % (w - bw + 1); dy = Rnd() % (h - bh + 1);
        box.left = bx; box.top = by; box.right = bx + bw; box.bottom = by + bh;
        CtxCopyRegion(ctx, tex, dx, dy, dyn, &box);
        MirBox(dx, dy, bw, bh, w, bpp, gSrc + (SIZE_T)by * w * bpp + bx * bpp, w * bpp);
        ReadCheck(ctx, tex, st, w, h, bpp, k ? "| dynamic#2+CSR" : "| dynamic+CSR");
    }
    /* 6. the atlas as glyph coverage drawn by a shader (A8 / R8 only) */
    if (bpp == 1 && w >= 17 && w <= 1024) DrawCheck(dev, ctx, tex, w, h, fmt == 61);
    Put("\r\n");
    if (dyn) Release(dyn); if (t2) Release(t2); if (sw) Release(sw);
    Release(tex); Release(st);
}

/* ============================== group B ============================== */
#define IW 512
#define IH 224
#define NCASE 12
#define MAXAD 4
static BYTE *gImg[MAXAD][NCASE];
static int gImgOk[MAXAD][NCASE];
static char gAdName[MAXAD][16];
static int gRef = -1, gNAd = 0;
static void *gD2DF, *gDWF, *gFmt[3];
static const char *gCaseName[NCASE];
static const float gFmtSize[3] = { 16.0f, 21.333333f, 42.666667f };          /* 12, 16, 32 pt in DIPs at 96 dpi */
static const WCHAR gFamily[] = { 'S','e','g','o','e',' ','U','I',0 }, gLocale[] = { 'e','n','-','u','s',0 };
static const WCHAR *gText[3] = {
    L"The quick brown fox 0123 | Съешь же ещё мягких булок",
    L"Search / Поиск: Да Нет Отмена | Allow changes?",
    L"Abg Шрифт ЖЩЫ" };
static UINT WLen(const WCHAR *s) { UINT n = 0; while (s[n]) n++; return n; }

static void SaveRaw(const char *ad, const char *cs, const BYTE *p, UINT bytes) {
    char path[400], *e = Cat(path, gDir); HANDLE f; DWORD wr;
    e = Cat(e, "\\d3dtext" SUFFIX "_"); e = Cat(e, ad); e = Cat(e, "_"); e = Cat(e, cs); Cat(e, ".raw");
    f = CreateFileA(path, 0x40000000, 0, NULL, 2, 0, NULL);
    if (f == (HANDLE)(SIZE_T)-1) { Put(" !! cannot write "); Put(path); return; }
    WriteFile(f, p, bytes, &wr, NULL); CloseHandle(f);
}

/* draw one picture into rt (an ID2D1RenderTarget or ID2D1DeviceContext); brushes: 0 white, 1 black, 2 rect, 3 line */
static HRESULT DrawScene(void *rt, void **br, int light, int aa) {
    COLORF bg; RECTF rc; PT2F a, b; UINT i; static const float top[3] = { 48, 80, 120 }, bot[3] = { 80, 120, 222 };
    if (light) { bg.r = 242 / 255.0f; bg.g = 240 / 255.0f; bg.b = 230 / 255.0f; } else { bg.r = 20 / 255.0f; bg.g = 24 / 255.0f; bg.b = 38 / 255.0f; }
    bg.a = 1.0f;
    RT_SetTextAA(rt, aa);
    RT_BeginDraw(rt);
    RT_Clear(rt, &bg);
    rc.l = 4; rc.t = 4; rc.r = 60; rc.b = 40; RT_FillRect(rt, &rc, br[2]);
    a.x = 70; a.y = 10; b.x = 500; b.y = 34; RT_DrawLine(rt, a, b, br[3], 2.0f);
    a.x = 70.5f; a.y = 40.5f; b.x = 500.5f; b.y = 40.5f; RT_DrawLine(rt, a, b, br[light ? 1 : 0], 1.0f);
    for (i = 0; i < 3; i++) {
        rc.l = 4; rc.t = top[i]; rc.r = IW - 4; rc.b = bot[i];
        if (gFmt[i]) RT_DrawText(rt, gText[i], WLen(gText[i]), gFmt[i], &rc, br[light ? 1 : 0]);
    }
    return RT_EndDraw(rt);
}

/* read the BGRA target back, keep it, write the raw file, check the filled rectangle and that there is text ink */
static void ReadImage(void *ctx, void *tex, void *st, int ad, int cs, int light) {
    MAPPED m; HRESULT hr; UINT x, y, ink = 0; BYTE *dst = gImg[ad][cs]; BYTE bg[4];
    CtxCopy(ctx, st, tex);
    hr = CtxMapT(ctx, st, 1, &m);
    if (FAILED(hr)) { Fail("Map(READ)", hr); return; }
    for (y = 0; y < IH; y++) for (x = 0; x < IW * 4; x++) dst[(SIZE_T)y * IW * 4 + x] = ((const BYTE *)m.pData)[(SIZE_T)y * m.RowPitch + x];
    CtxUnmap(ctx, st);
    gImgOk[ad][cs] = 1;
    SaveRaw(gAdName[ad], gCaseName[cs], dst, IW * IH * 4);
    if (light) { bg[0] = 230; bg[1] = 240; bg[2] = 242; } else { bg[0] = 38; bg[1] = 24; bg[2] = 20; }
    for (y = 48; y < IH; y++) for (x = 0; x < IW; x++) { const BYTE *p = dst + ((SIZE_T)y * IW + x) * 4; if (p[0] != bg[0] || p[1] != bg[1] || p[2] != bg[2]) ink++; }
    { const BYTE *p = dst + ((SIZE_T)20 * IW + 30) * 4, *q = dst + ((SIZE_T)2 * IW + 2) * 4;
      int rok = p[0] == 230 && p[1] == 153 && p[2] == 51, bok = q[0] == bg[0] && q[1] == bg[1] && q[2] == bg[2];
      Put(rok && bok && ink > 500 ? " ok" : " BAD"); Put(" ink "); Dec(ink); Put(" rect "); Hex(p[0], 2); Hex(p[1], 2); Hex(p[2], 2); Hex(p[3], 2);
      Put(" bg "); Hex(q[0], 2); Hex(q[1], 2); Hex(q[2], 2); Hex(q[3], 2); }
}

static int MakeBrushes(void *rt, void **br) {
    static const COLORF c[4] = { { 1, 1, 1, 1 }, { 0, 0, 0, 1 }, { 51 / 255.0f, 153 / 255.0f, 230 / 255.0f, 1 }, { 1, 102 / 255.0f, 0, 1 } };
    UINT i; HRESULT hr;
    for (i = 0; i < 4; i++) if (FAILED(hr = RT_CreateSolidBrush(rt, &c[i], &br[i]))) { Fail("CreateSolidColorBrush", hr); return 0; }
    return 1;
}

static void D2DCases(void *dev, void *ctx, int ad) {
    TEX2D_DESC td; void *tex = NULL, *st = NULL, *surf = NULL, *rt = NULL, *dxdev = NULL, *d2dev = NULL, *dc = NULL, *bmp = NULL;
    void *br[4] = { 0 }, *br2[4] = { 0 }; HRESULT hr; int path, light, aa, cs; UINT i;
    static const int AA[3] = { 3, 2, 1 }; static const char *AAN[3] = { "aliased", "grayscale", "cleartype" };
    Zero(&td, sizeof(td));
    td.Width = IW; td.Height = IH; td.MipLevels = 1; td.ArraySize = 1; td.Format = 87; td.SampleDesc.Count = 1; td.BindFlags = 0x28;
    hr = CreateTexture2D(dev, &td, NULL, &tex);
    td.Usage = 3; td.BindFlags = 0; td.CPUAccessFlags = 0x20000;
    if (SUCCEEDED(hr)) hr = CreateTexture2D(dev, &td, NULL, &st);
    if (SUCCEEDED(hr)) hr = QueryInterface(tex, &IID_DXGISurface, &surf);
    if (FAILED(hr)) { Put(" !! D2D target texture / IDXGISurface "); Hex((unsigned)hr, 8); Put("\r\n"); goto out; }
    for (path = 0; path < 2; path++) {
        void *target = NULL, **b = path ? br2 : br;
        Put(path ? " -- ID2D1DeviceContext + CreateBitmapFromDxgiSurface\r\n" : " -- CreateDxgiSurfaceRenderTarget\r\n");
        if (!gD2DF) { Put("   !! no D2D factory\r\n"); continue; }
        if (!path) {
            RT_PROPS p; p.type = 0; p.format = 87; p.alpha = 3; p.dpiX = 96; p.dpiY = 96; p.usage = 0; p.minLevel = 0;
            hr = F_CreateDxgiSurfaceRT(gD2DF, surf, &p, &rt);
            if (FAILED(hr)) { Put("  "); Fail("CreateDxgiSurfaceRenderTarget", hr); Put("\r\n"); continue; }
            target = rt;
        } else {
            BMP_PROPS1 p; p.format = 87; p.alpha = 3; p.dpiX = 96; p.dpiY = 96; p.options = 3; p.colorContext = NULL;
            hr = QueryInterface(dev, &IID_DXGIDevice, &dxdev);
            if (FAILED(hr)) { Put("  "); Fail("QI IDXGIDevice", hr); Put("\r\n"); continue; }
            hr = F1_CreateDevice(gD2DF, dxdev, &d2dev);
            if (FAILED(hr)) { Put("  "); Fail("ID2D1Factory1::CreateDevice", hr); Put("\r\n"); continue; }
            hr = D_CreateDC(d2dev, 0, &dc);
            if (FAILED(hr)) { Put("  "); Fail("CreateDeviceContext", hr); Put("\r\n"); continue; }
            hr = DC_BitmapFromSurface(dc, surf, &p, &bmp);
            if (FAILED(hr)) { Put("  "); Fail("CreateBitmapFromDxgiSurface", hr); Put("\r\n"); continue; }
            DC_SetTarget(dc, bmp); RT_SetDpi(dc, 96.0f, 96.0f);
            target = dc;
        }
        if (!MakeBrushes(target, b)) { Put("\r\n"); continue; }
        for (light = 0; light < 2; light++) for (aa = 0; aa < 3; aa++) {
            cs = path * 6 + light * 3 + aa;
            Put("   "); Put(gCaseName[cs]); Put(":");
            hr = DrawScene(target, b, light, AA[aa]);
            if (FAILED(hr)) { Fail("EndDraw", hr); Put("\r\n"); continue; }
            ReadImage(ctx, tex, st, ad, cs, light); Put("\r\n");
        }
    }
    (void)AAN;
out:
    for (i = 0; i < 4; i++) { if (br[i]) Release(br[i]); if (br2[i]) Release(br2[i]); }
    if (bmp) Release(bmp); if (dc) Release(dc); if (d2dev) Release(d2dev); if (dxdev) Release(dxdev); if (rt) Release(rt);
    if (surf) Release(surf); if (st) Release(st); if (tex) Release(tex);
}

/* every adapter's pictures against the Basic Render pictures */
static void Compare(void) {
    int a, c; UINT x, y, b;
    Put("== compare with Basic Render (");
    if (gRef < 0) { Put("not found)\r\ndone? no reference\r\n"); return; }
    Put(gAdName[gRef]); Put("), image "); Dec(IW); Put("x"); Dec(IH); Put(" BGRA\r\n");
    for (a = 0; a < gNAd; a++) {
        if (a == gRef) continue;
        Put(" -- "); Put(gAdName[a]); Put("\r\n");
        for (c = 0; c < NCASE; c++) {
            UINT n = 0, n8 = 0, t8 = 0, maxd = 0, x0 = IW, y0 = IH, x1 = 0, y1 = 0;
            Put("   "); Put(gCaseName[c]); Put(":");
            if (!gImgOk[a][c] || !gImgOk[gRef][c]) { Put(" no picture\r\n"); continue; }
            for (y = 0; y < IH; y++) for (x = 0; x < IW; x++) {
                const BYTE *p = gImg[a][c] + ((SIZE_T)y * IW + x) * 4, *q = gImg[gRef][c] + ((SIZE_T)y * IW + x) * 4; UINT m = 0;
                for (b = 0; b < 4; b++) { int d = (int)p[b] - (int)q[b]; if (d < 0) d = -d; if ((UINT)d > m) m = (UINT)d; }
                if (m) { n++; if (m > 8) { n8++; if (y >= 48) t8++; } if (m > maxd) maxd = m; if (x < x0) x0 = x; if (y < y0) y0 = y; if (x > x1) x1 = x; if (y > y1) y1 = y; }
            }
            /* PC: real GPUs vs Basic Render differ in ~850 px (>8: ~380, max 23) through the anti-aliased diagonal line; noise = thousands in the text */
            Put(t8 > 100 ? " BAD" : " ok"); Put(" diff "); Dec(n); Put(" (>8: "); Dec(n8); Put(", >8 in text rows 48+: "); Dec(t8); Put(") maxdiff "); Dec(maxd);
            if (n) { Put(" rect "); Dec(x0); Put(","); Dec(y0); Put("-"); Dec(x1); Put(","); Dec(y1); }
            Put("\r\n");
        }
    }
}

static void TestAdapter(void *ad, int index, int groupA) {
    ADAPTER_DESC1 d; void *dev = NULL, *ctx = NULL; int fl = 0, slot; HRESULT hr; UINT i, f, s; long long t0;
    static const int want[] = { 0xb000, 0xa100, 0xa000, 0x9300, 0x9200, 0x9100 };
    static const struct { const char *name; int fmt; UINT bpp; } F[] = { { "A8", 65, 1 }, { "R8", 61, 1 }, { "RG8", 49, 2 }, { "BGRA8", 87, 4 }, { "RGBA8", 28, 4 } };
    static const UINT S[][2] = { { 1, 1 }, { 3, 5 }, { 17, 9 }, { 64, 64 }, { 256, 256 }, { 1024, 1024 }, { 2048, 2048 } };
    QueryPerformanceCounter(&t0);
    GetDesc1(ad, &d);
    Put("== adapter "); Dec((UINT)index); Put(": ");
    for (i = 0; i < 127 && d.Description[i]; i++) { char c[2]; c[0] = (char)(d.Description[i] < 128 ? d.Description[i] : '?'); c[1] = 0; Put(c); }
    Put(" vendor "); Hex(d.VendorId, 4); Put("\r\n");
    if ((d.Flags & 2) && d.VendorId != 0x1414) { Put(" software-flag adapter, skipped\r\n"); return; }   /* Basic Render = reference, kept */
    if (gNAd >= MAXAD) { Put(" too many adapters, skipped\r\n"); return; }
    slot = gNAd++;
    Cat(gAdName[slot], d.VendorId == 0x1414 ? "basic" : d.VendorId == 0x5143 ? "adreno" : d.VendorId == 0x10de ? "nvidia" : d.VendorId == 0x1002 ? "amd" : d.VendorId == 0x8086 ? "intel" : "gpu");
    if (d.VendorId == 0x1414 && gRef < 0) gRef = slot;
    hr = D3D11CreateDevice(ad, 0, NULL, 0x20, want, 6, 7, &dev, &fl, &ctx);              /* BGRA_SUPPORT: needed by Direct2D */
    Put(" D3D11CreateDevice(BGRA_SUPPORT) -> "); Hex((unsigned)hr, 8); Put(" level "); Hex((unsigned)fl, 4); Put(" name "); Put(gAdName[slot]); Put("\r\n");
    if (FAILED(hr)) { Put(" !! D3D11CreateDevice "); Hex((unsigned)hr, 8); Put("\r\n"); return; }
    Put(" == group B: Direct2D + DirectWrite, "); Dec(IW); Put("x"); Dec(IH); Put(" BGRA, raw files d3dtext" SUFFIX "_"); Put(gAdName[slot]); Put("_<case>.raw\r\n");
    D2DCases(dev, ctx, slot);
    Put(" group B time "); Dec((UINT)(Secs(t0) * 1000)); Put(" ms\r\n");
    if (groupA) {
        Put(" == group A: glyph-atlas texture paths\r\n");
        for (f = 0; f < 5; f++) for (s = 0; s < 7; s++) Atlas(dev, ctx, F[f].name, F[f].fmt, F[f].bpp, S[s][0], S[s][1]);
    }
    Put(" adapter time "); Dec((UINT)(Secs(t0) * 1000)); Put(" ms\r\n");
    Release(ctx); Release(dev);
}

void __stdcall Entry(void) {
    void *fac = NULL, *ad; HRESULT hr; UINT i, a, c; char path[400], *cl = GetCommandLineA(), *e; long long t0;
    static const char *cn[NCASE] = { "rt_dark_aliased", "rt_dark_grayscale", "rt_dark_cleartype", "rt_light_aliased", "rt_light_grayscale", "rt_light_cleartype",
                                     "dc_dark_aliased", "dc_dark_grayscale", "dc_dark_cleartype", "dc_light_aliased", "dc_light_grayscale", "dc_light_cleartype" };
    QueryPerformanceCounter(&t0);
    for (c = 0; c < NCASE; c++) gCaseName[c] = cn[c];
    /* output directory = first argument (quotes stripped), default C:\lav */
    if (*cl == '"') { cl++; while (*cl && *cl != '"') cl++; if (*cl) cl++; } else while (*cl && *cl != ' ' && *cl != '\t') cl++;
    while (*cl == ' ' || *cl == '\t') cl++;
    e = gDir;
    if (*cl) { if (*cl == '"') cl++; while (*cl && *cl != '"' && e < gDir + 250) *e++ = *cl++; while (e > gDir && (e[-1] == ' ' || e[-1] == '\\')) e--; *e = 0; }
    else Cat(gDir, "C:\\lav");
    e = Cat(path, gDir); Cat(e, "\\d3dtext" SUFFIX ".txt");
    gOut = CreateFileA(path, 0x40000000, 1, NULL, 2, 0, NULL);
    if (gOut == (HANDLE)(SIZE_T)-1) ExitProcess(1);
    Put(BANNER); Put("output "); Put(gDir); Put("\r\n");
    gSrc = (BYTE *)VirtualAlloc(NULL, 2048u * 2048u * 4u + 65536u, 0x3000, 4);
    gMir = (BYTE *)VirtualAlloc(NULL, 2048u * 2048u * 4u, 0x3000, 4);
    gSwM = (BYTE *)VirtualAlloc(NULL, 2048u * 2048u * 4u, 0x3000, 4);
    for (a = 0; a < MAXAD; a++) for (c = 0; c < NCASE; c++) gImg[a][c] = (BYTE *)VirtualAlloc(NULL, IW * IH * 4, 0x3000, 4);
    hr = D2D1CreateFactory(0, &IID_D2DFactory1, NULL, &gD2DF);
    Put("D2D1CreateFactory(ID2D1Factory1) -> "); Hex((unsigned)hr, 8); Put("\r\n");
    if (FAILED(hr)) gD2DF = NULL;
    hr = DWriteCreateFactory(0, &IID_DWriteFactory, &gDWF);
    Put("DWriteCreateFactory -> "); Hex((unsigned)hr, 8); Put("\r\n");
    if (FAILED(hr)) gDWF = NULL;
    for (i = 0; i < 3 && gDWF; i++) {
        hr = DW_CreateTextFormat(gDWF, gFamily, 400, gFmtSize[i], gLocale, &gFmt[i]);
        Put("CreateTextFormat Segoe UI "); Dec(i == 0 ? 12 : i == 1 ? 16 : 32); Put(" pt -> "); Hex((unsigned)hr, 8); Put("\r\n");
        if (FAILED(hr)) gFmt[i] = NULL;
    }
    hr = CreateDXGIFactory1(&IID_Factory1, &fac);
    if (FAILED(hr)) { Put("!! CreateDXGIFactory1 "); Hex((unsigned)hr, 8); Put("\r\n"); }
    if (SUCCEEDED(hr) && gSrc && gMir && gSwM) {
        for (i = 0; EnumAdapters1(fac, i, &ad) == S_OK; i++) { TestAdapter(ad, (int)i, 1); Release(ad); }
        Release(fac);
    }
    Compare();
    for (i = 0; i < 3; i++) if (gFmt[i]) Release(gFmt[i]);
    if (gDWF) Release(gDWF);
    if (gD2DF) Release(gD2DF);
    Put("total time "); Dec((UINT)(Secs(t0) * 1000)); Put(" ms\r\ndone\r\n"); CloseHandle(gOut);
    ExitProcess(0);
}
