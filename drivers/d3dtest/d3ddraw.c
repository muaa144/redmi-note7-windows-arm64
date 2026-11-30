/*
 * d3ddraw.c - do shaders draw correctly? (ARM64, no CRT, no SDK headers; bytecode from shaders.h)
 * Writes C:\lav\d3ddraw.txt. On every non-software-flag adapter (Basic Render first = control, then the Adreno):
 * full-screen triangle into an RGBA8 render target of N x N, CopyResource to staging, Map, compare with the
 * expected picture. Cases: constant colour, pixel position, interpolated uv, texel Load / point Sample of
 * RGBA8, A8 and R8 textures, the same from a vertex buffer, alpha blending.
 */
typedef void *HANDLE; typedef unsigned long DWORD; typedef unsigned int UINT; typedef long HRESULT; typedef int BOOL;
#ifdef _M_IX86      /* 32-bit x86 build: SIZE_T / pointer-sized members are 32-bit, output file gets an _x86 suffix, no 64-bit runtime helpers (no CRT) */
typedef unsigned long SIZE_T;
#define OUT_TXT "C:\\lav\\d3ddraw_x86.txt"
#define BANNER  "d3ddraw (x86)\r\n"
#else
typedef unsigned long long SIZE_T;
#define OUT_TXT "C:\\lav\\d3ddraw.txt"
#define BANNER  "d3ddraw (arm64)\r\n"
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
__declspec(dllimport) HRESULT __stdcall CreateDXGIFactory1(const GUID *, void **);
__declspec(dllimport) HRESULT __stdcall D3D11CreateDevice(void *, int, void *, UINT, const int *, UINT, UINT, void **, int *, void **);
#include "shaders.h"
typedef struct { WCHAR Description[128]; UINT VendorId, DeviceId, SubSysId, Revision;
                 SIZE_T DedicatedVideoMemory, DedicatedSystemMemory, SharedSystemMemory; struct { DWORD lo; long hi; } Luid; UINT Flags; } ADAPTER_DESC1;
typedef struct { UINT Width, Height, MipLevels, ArraySize; int Format; struct { UINT Count, Quality; } SampleDesc;
                 int Usage; UINT BindFlags, CPUAccessFlags, MiscFlags; } TEX2D_DESC;
typedef struct { void *pData; UINT RowPitch, DepthPitch; } MAPPED;
typedef struct { const void *pSysMem; UINT SysMemPitch, SysMemSlicePitch; } SUBDATA;
typedef struct { float x, y, w, h, mind, maxd; } VIEWPORT;
typedef struct { int Filter, U, V, W; float Bias; UINT Aniso; int Cmp; float Border[4]; float MinLod, MaxLod; } SAMPLER_DESC;
typedef struct { UINT ByteWidth; int Usage; UINT BindFlags, CPUAccessFlags, MiscFlags, Stride; } BUFFER_DESC;
typedef struct { const char *Name; UINT Index; int Format; UINT Slot, Offset; int Class; UINT Step; } ELEMENT;
typedef struct { BOOL Enable; int Src, Dst, Op, SrcA, DstA, OpA; BYTE Mask; } RTBLEND;
typedef struct { BOOL A2C, Independent; RTBLEND RT[8]; } BLEND_DESC;
#define VT(o, n) ((*(void ***)(o))[n])
#define Release(o)                 ((unsigned long (__stdcall *)(void *))VT(o, 2))(o)
#define EnumAdapters1(f, i, pp)    ((HRESULT (__stdcall *)(void *, UINT, void **))VT(f, 12))(f, i, pp)
#define GetDesc1(a, d)             ((HRESULT (__stdcall *)(void *, ADAPTER_DESC1 *))VT(a, 10))(a, d)
#define CreateBuffer(d, bd, i, pp) ((HRESULT (__stdcall *)(void *, const BUFFER_DESC *, const SUBDATA *, void **))VT(d, 3))(d, bd, i, pp)
#define CreateTexture2D(d, t, i, pp) ((HRESULT (__stdcall *)(void *, const TEX2D_DESC *, const SUBDATA *, void **))VT(d, 5))(d, t, i, pp)
#define CreateSRV(d, r, pp)        ((HRESULT (__stdcall *)(void *, void *, void *, void **))VT(d, 7))(d, r, NULL, pp)
#define CreateRTV(d, r, pp)        ((HRESULT (__stdcall *)(void *, void *, void *, void **))VT(d, 9))(d, r, NULL, pp)
#define CreateLayout(d, e, n, b, l, pp) ((HRESULT (__stdcall *)(void *, const ELEMENT *, UINT, const void *, SIZE_T, void **))VT(d, 11))(d, e, n, b, l, pp)
#define CreateVS(d, b, l, pp)      ((HRESULT (__stdcall *)(void *, const void *, SIZE_T, void *, void **))VT(d, 12))(d, b, l, NULL, pp)
#define CreatePS(d, b, l, pp)      ((HRESULT (__stdcall *)(void *, const void *, SIZE_T, void *, void **))VT(d, 15))(d, b, l, NULL, pp)
#define CreateBlend(d, bd, pp)     ((HRESULT (__stdcall *)(void *, const BLEND_DESC *, void **))VT(d, 20))(d, bd, pp)
#define CreateSampler(d, sd, pp)   ((HRESULT (__stdcall *)(void *, const SAMPLER_DESC *, void **))VT(d, 23))(d, sd, pp)
#define PSSetSRV(c, pv)            ((void (__stdcall *)(void *, UINT, UINT, void **))VT(c, 8))(c, 0, 1, pv)
#define PSSetShader(c, s)          ((void (__stdcall *)(void *, void *, void *, UINT))VT(c, 9))(c, s, NULL, 0)
#define PSSetSamplers(c, ps)       ((void (__stdcall *)(void *, UINT, UINT, void **))VT(c, 10))(c, 0, 1, ps)
#define VSSetShader(c, s)          ((void (__stdcall *)(void *, void *, void *, UINT))VT(c, 11))(c, s, NULL, 0)
#define Draw(c, n)                 ((void (__stdcall *)(void *, UINT, UINT))VT(c, 13))(c, n, 0)
#define CtxMap(c, r, m)            ((HRESULT (__stdcall *)(void *, void *, UINT, int, UINT, MAPPED *))VT(c, 14))(c, r, 0, 1, 0, m)
#define CtxUnmap(c, r)             ((void (__stdcall *)(void *, void *, UINT))VT(c, 15))(c, r, 0)
#define IASetLayout(c, l)          ((void (__stdcall *)(void *, void *))VT(c, 17))(c, l)
#define IASetVB(c, pb, ps, po)     ((void (__stdcall *)(void *, UINT, UINT, void **, const UINT *, const UINT *))VT(c, 18))(c, 0, 1, pb, ps, po)
#define IASetTopology(c, t)        ((void (__stdcall *)(void *, int))VT(c, 24))(c, t)
#define OMSetRT(c, pv)             ((void (__stdcall *)(void *, UINT, void **, void *))VT(c, 33))(c, 1, pv, NULL)
#define OMSetBlend(c, b)           ((void (__stdcall *)(void *, void *, const float *, UINT))VT(c, 35))(c, b, NULL, 0xffffffff)
#define RSSetViewports(c, v)       ((void (__stdcall *)(void *, UINT, const VIEWPORT *))VT(c, 44))(c, 1, v)
#define CtxCopy(c, dst, src)       ((void (__stdcall *)(void *, void *, void *))VT(c, 47))(c, dst, src)
#define CtxClear(c, v, col)        ((void (__stdcall *)(void *, void *, const float *))VT(c, 50))(c, v, col)

static HANDLE gOut;
static void Put(const char *s) { DWORD n = 0, w; while (s[n]) n++; WriteFile(gOut, s, n, &w, NULL); FlushFileBuffers(gOut); }
static void Hex(unsigned long long v, int digits) {
    char b[20]; int i; for (i = 0; i < digits; i++) { int d = (int)((v >> (4 * (digits - 1 - i))) & 15); b[i] = (char)(d < 10 ? '0' + d : 'a' + d - 10); }
    b[digits] = 0; Put(b);
}
#ifdef _M_IX86      /* 64-bit / and % by a small divisor (< 65536) without __aulldiv/__aullrem: long division over four 16-bit limbs in 32-bit arithmetic */
static unsigned long long UDivMod64(unsigned long long v, UINT d, UINT *rem) {
    UINT r = 0, q[4], cur; int i; unsigned long long res = 0;
    for (i = 0; i < 4; i++) { cur = (r << 16) | (UINT)((v >> (48 - 16 * i)) & 0xffff); q[i] = cur / d; r = cur % d; res = (res << 16) | q[i]; }
    if (rem) *rem = r;
    return res;
}
static UINT UMod64(unsigned long long v, UINT d) { UINT r; UDivMod64(v, d, &r); return r; }
#define U64DIV(a, b) UDivMod64((a), (b), NULL)
#define U64MOD(a, b) UMod64((a), (b))
#else
#define U64DIV(a, b) ((a) / (b))
#define U64MOD(a, b) ((a) % (b))
#endif
static void Dec(unsigned long long v) { char b[24]; int i = 23; b[i] = 0; do { b[--i] = (char)('0' + U64MOD(v, 10)); v = U64DIV(v, 10); } while (v); Put(b + i); }
static const GUID IID_Factory1 = { 0x770aae78, 0xf26f, 0x4dba, { 0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87 } };
static BYTE *gSrc;
static BYTE Pat(UINT x, UINT y, UINT b, UINT v) { return (BYTE)(x * 7 + y * 13 + b * 29 + v * 101 + ((x ^ y) >> 3) + 1); }

enum { K_SOLID, K_POS, K_UV, K_TEX4, K_TEX1, K_BLEND };
/* expected RGBA of pixel (x, y) for a case; tol = allowed difference per channel */
static void Expect(int kind, UINT n, UINT x, UINT y, UINT v, BYTE e[4], int *tol) {
    UINT b;
    *tol = 1;
    switch (kind) {
    case K_SOLID: e[0] = 64; e[1] = 128; e[2] = 191; e[3] = 255; break;
    case K_POS:   e[0] = (BYTE)(x > 255 ? 255 : x); e[1] = (BYTE)(y > 255 ? 255 : y); e[2] = 0; e[3] = 255; break;
    case K_UV:    e[0] = (BYTE)(((2 * x + 1) * 255 + n) / (2 * n)); e[1] = (BYTE)(((2 * y + 1) * 255 + n) / (2 * n)); e[2] = 0; e[3] = 255; *tol = 2; break;
    case K_TEX4:  for (b = 0; b < 4; b++) e[b] = Pat(x, y, b, v); *tol = 0; break;
    case K_TEX1:  for (b = 0; b < 4; b++) e[b] = Pat(x, y, 0, v); *tol = 0; break;
    case K_BLEND: { UINT a = Pat(x, y, 0, v); UINT s = (a * a + 127) / 255, d = 255 - a;      /* src (a,a,a,a) over (0,0,255,255), SRC_ALPHA / INV_SRC_ALPHA */
                    e[0] = (BYTE)s; e[1] = (BYTE)s; e[2] = (BYTE)(s + d); e[3] = (BYTE)(s + d); *tol = 2; break; }
    }
}
static void Check(void *ctx, void *st, int kind, UINT n, UINT v) {
    MAPPED m; UINT x, y, b; unsigned long long bad = 0; UINT fx = 0, fy = 0; BYTE g4[4] = { 0 }, w4[4] = { 0 }, e[4]; int tol;
    HRESULT hr = CtxMap(ctx, st, &m);
    if (FAILED(hr)) { Put(" map="); Hex((unsigned)hr, 8); Put("\r\n"); return; }
    for (y = 0; y < n; y++) for (x = 0; x < n; x++) {
        const BYTE *p = (const BYTE *)m.pData + (SIZE_T)y * m.RowPitch + x * 4; int diff = 0;
        Expect(kind, n, x, y, v, e, &tol);
        for (b = 0; b < 4; b++) { int d = (int)p[b] - (int)e[b]; if (d < 0) d = -d; if (d > tol) diff = 1; }
        if (diff) { if (!bad) { fx = x; fy = y; for (b = 0; b < 4; b++) { g4[b] = p[b]; w4[b] = e[b]; } } bad++; }
    }
    CtxUnmap(ctx, st);
    if (!bad) Put(" ok\r\n");
    else { Put(" BAD "); Dec(bad); Put("/"); Dec((unsigned long long)n * n); Put(" first("); Dec(fx); Put(","); Dec(fy); Put(") got ");
           for (b = 0; b < 4; b++) Hex(g4[b], 2); Put(" want "); for (b = 0; b < 4; b++) Hex(w4[b], 2); Put("\r\n"); }
}
static void *MakeTex(void *dev, UINT n, int fmt, UINT bpp, UINT v, void **srv) {
    TEX2D_DESC td; SUBDATA sd; void *t = NULL; char *z; UINT i, x, y, b;
    for (z = (char *)&td, i = 0; i < sizeof(td); i++) z[i] = 0;
    for (y = 0; y < n; y++) for (x = 0; x < n; x++) for (b = 0; b < bpp; b++) gSrc[(y * n + x) * bpp + b] = Pat(x, y, b, v);
    td.Width = n; td.Height = n; td.MipLevels = 1; td.ArraySize = 1; td.Format = fmt; td.SampleDesc.Count = 1; td.BindFlags = 8;
    sd.pSysMem = gSrc; sd.SysMemPitch = n * bpp; sd.SysMemSlicePitch = 0;
    *srv = NULL;
    if (FAILED(CreateTexture2D(dev, &td, &sd, &t))) return NULL;
    if (FAILED(CreateSRV(dev, t, srv))) { Release(t); return NULL; }
    return t;
}

static void RunSize(void *dev, void *ctx, UINT n) {
    TEX2D_DESC td; void *rt = NULL, *st = NULL, *rtv = NULL, *vs = NULL, *vsvb = NULL, *lay = NULL, *vb = NULL, *smp = NULL, *bl = NULL;
    void *ps[10] = { 0 }; void *t4 = NULL, *s4 = NULL, *ta = NULL, *sa = NULL, *tr = NULL, *sr = NULL, *nul = NULL;
    VIEWPORT vp; SAMPLER_DESC sd; BLEND_DESC bd; BUFFER_DESC bud; SUBDATA sub; HRESULT hr; char *z; UINT i, stride = 16, off = 0;
    float clr[4]; static const float tri[12] = { -1, 1, 0, 0,   3, 1, 2, 0,   -1, -3, 0, 2 };
    static const ELEMENT el[2] = { { "POSITION", 0, 16, 0, 0, 0, 0 }, { "TEXCOORD", 0, 16, 0, 8, 0, 0 } };
    static const struct { const unsigned char *b; UINT n; } PS[] = {
        { ps_solid, sizeof(ps_solid) }, { ps_pos, sizeof(ps_pos) }, { ps_uv, sizeof(ps_uv) }, { ps_load, sizeof(ps_load) }, { ps_loada, sizeof(ps_loada) },
        { ps_loadr, sizeof(ps_loadr) }, { ps_samp, sizeof(ps_samp) }, { ps_sampa, sizeof(ps_sampa) } };
    static const struct { const char *name; int ps, kind, tex, vbuf, blend; } C[] = {   /* tex: 0 none, 1 RGBA8, 2 A8, 3 R8 */
        { "solid", 0, K_SOLID, 0, 0, 0 }, { "position", 1, K_POS, 0, 0, 0 }, { "uv", 2, K_UV, 0, 0, 0 },
        { "Load RGBA8", 3, K_TEX4, 1, 0, 0 }, { "Load A8", 4, K_TEX1, 2, 0, 0 }, { "Load R8", 5, K_TEX1, 3, 0, 0 },
        { "Sample RGBA8", 6, K_TEX4, 1, 0, 0 }, { "Sample A8", 7, K_TEX1, 2, 0, 0 },
        { "vertex buffer + uv", 2, K_UV, 0, 1, 0 }, { "vertex buffer + Sample RGBA8", 6, K_TEX4, 1, 1, 0 }, { "vertex buffer + Sample A8", 7, K_TEX1, 2, 1, 0 },
        { "blend Sample A8", 7, K_BLEND, 2, 0, 1 }, { "solid again", 0, K_SOLID, 0, 0, 0 } };
    Put(" -- render target "); Dec(n); Put("x"); Dec(n); Put("\r\n");
    for (z = (char *)&td, i = 0; i < sizeof(td); i++) z[i] = 0;
    td.Width = n; td.Height = n; td.MipLevels = 1; td.ArraySize = 1; td.Format = 28; td.SampleDesc.Count = 1; td.BindFlags = 0x20;
    hr = CreateTexture2D(dev, &td, NULL, &rt); if (SUCCEEDED(hr)) hr = CreateRTV(dev, rt, &rtv);
    td.Usage = 3; td.BindFlags = 0; td.CPUAccessFlags = 0x20000;
    if (SUCCEEDED(hr)) hr = CreateTexture2D(dev, &td, NULL, &st);
    if (SUCCEEDED(hr)) hr = CreateVS(dev, vs_fs, sizeof(vs_fs), &vs);
    if (SUCCEEDED(hr)) hr = CreateVS(dev, vs_vb, sizeof(vs_vb), &vsvb);
    if (SUCCEEDED(hr)) hr = CreateLayout(dev, el, 2, vs_vb, sizeof(vs_vb), &lay);
    for (i = 0; i < 8 && SUCCEEDED(hr); i++) hr = CreatePS(dev, PS[i].b, PS[i].n, &ps[i]);
    bud.ByteWidth = sizeof(tri); bud.Usage = 0; bud.BindFlags = 1; bud.CPUAccessFlags = 0; bud.MiscFlags = 0; bud.Stride = 0;
    sub.pSysMem = tri; sub.SysMemPitch = 0; sub.SysMemSlicePitch = 0;
    if (SUCCEEDED(hr)) hr = CreateBuffer(dev, &bud, &sub, &vb);
    for (z = (char *)&sd, i = 0; i < sizeof(sd); i++) z[i] = 0;
    sd.Filter = 0; sd.U = 3; sd.V = 3; sd.W = 3; sd.Aniso = 1; sd.Cmp = 1; sd.MaxLod = 3.4e38f;                 /* point, clamp */
    if (SUCCEEDED(hr)) hr = CreateSampler(dev, &sd, &smp);
    for (z = (char *)&bd, i = 0; i < sizeof(bd); i++) z[i] = 0;
    bd.RT[0].Enable = 1; bd.RT[0].Src = 5; bd.RT[0].Dst = 6; bd.RT[0].Op = 1; bd.RT[0].SrcA = 5; bd.RT[0].DstA = 6; bd.RT[0].OpA = 1; bd.RT[0].Mask = 15;
    if (SUCCEEDED(hr)) hr = CreateBlend(dev, &bd, &bl);
    if (FAILED(hr)) { Put("   setup failed "); Hex((unsigned)hr, 8); Put("\r\n"); goto out; }
    t4 = MakeTex(dev, n, 28, 4, 4, &s4); ta = MakeTex(dev, n, 65, 1, 5, &sa); tr = MakeTex(dev, n, 61, 1, 6, &sr);
    if (!t4 || !ta || !tr) { Put("   texture setup failed\r\n"); goto out; }
    vp.x = 0; vp.y = 0; vp.w = (float)n; vp.h = (float)n; vp.mind = 0; vp.maxd = 1;
    for (i = 0; i < sizeof(C) / sizeof(C[0]); i++) {
        void *srv = C[i].tex == 1 ? s4 : C[i].tex == 2 ? sa : C[i].tex == 3 ? sr : nul;
        Put("   "); Put(C[i].name); Put(":");
        OMSetRT(ctx, &rtv); RSSetViewports(ctx, &vp); IASetTopology(ctx, 4);
        clr[0] = 0; clr[1] = 0; clr[2] = C[i].blend ? 1.0f : 0.2f; clr[3] = 1; CtxClear(ctx, rtv, clr);
        if (C[i].vbuf) { IASetLayout(ctx, lay); IASetVB(ctx, &vb, &stride, &off); VSSetShader(ctx, vsvb); }
        else { IASetLayout(ctx, NULL); VSSetShader(ctx, vs); }
        PSSetShader(ctx, ps[C[i].ps]); PSSetSRV(ctx, &srv); PSSetSamplers(ctx, &smp);
        OMSetBlend(ctx, C[i].blend ? bl : NULL);
        Draw(ctx, 3);
        PSSetSRV(ctx, &nul);
        CtxCopy(ctx, st, rt);
        Check(ctx, st, C[i].kind, n, C[i].tex == 1 ? 4 : C[i].tex == 2 ? 5 : 6);
    }
out:
    for (i = 0; i < 8; i++) if (ps[i]) Release(ps[i]);
    if (s4) Release(s4); if (t4) Release(t4); if (sa) Release(sa); if (ta) Release(ta); if (sr) Release(sr); if (tr) Release(tr);
    if (bl) Release(bl); if (smp) Release(smp); if (vb) Release(vb); if (lay) Release(lay); if (vsvb) Release(vsvb); if (vs) Release(vs);
    if (st) Release(st); if (rtv) Release(rtv); if (rt) Release(rt);
}

/* render INTO targets of other formats (text surfaces are A8, window surfaces BGRA8): Sample -> target -> staging */
static void RunTargets(void *dev, void *ctx, UINT n) {
    static const struct { const char *name; int fmt; UINT bpp; int ps; int tex; } T[] = {
        { "target BGRA8 <- Sample RGBA8", 87, 4, 6, 1 }, { "target A8 <- Sample A8", 65, 1, 7, 2 }, { "target R8 <- Sample A8", 61, 1, 7, 2 } };
    static const struct { const unsigned char *b; UINT n; } PS[] = { { ps_samp, sizeof(ps_samp) }, { ps_sampa, sizeof(ps_sampa) } };
    UINT k, i, x, y, b; char *z; HRESULT hr;
    for (k = 0; k < 3; k++) {
        TEX2D_DESC td; void *rt = NULL, *st = NULL, *rtv = NULL, *vs = NULL, *ps = NULL, *smp = NULL, *tex = NULL, *srv = NULL, *nul = NULL;
        VIEWPORT vp; SAMPLER_DESC sd; MAPPED m; float clr[4] = { 0, 0, 0, 0 }; unsigned long long bad = 0; UINT fx = 0, fy = 0; BYTE g = 0, w = 0;
        Put("   "); Put(T[k].name); Put(" "); Dec(n); Put(":");
        for (z = (char *)&td, i = 0; i < sizeof(td); i++) z[i] = 0;
        td.Width = n; td.Height = n; td.MipLevels = 1; td.ArraySize = 1; td.Format = T[k].fmt; td.SampleDesc.Count = 1; td.BindFlags = 0x28;
        hr = CreateTexture2D(dev, &td, NULL, &rt); if (SUCCEEDED(hr)) hr = CreateRTV(dev, rt, &rtv);
        td.Usage = 3; td.BindFlags = 0; td.CPUAccessFlags = 0x20000;
        if (SUCCEEDED(hr)) hr = CreateTexture2D(dev, &td, NULL, &st);
        if (SUCCEEDED(hr)) hr = CreateVS(dev, vs_fs, sizeof(vs_fs), &vs);
        if (SUCCEEDED(hr)) hr = CreatePS(dev, PS[T[k].ps - 6].b, PS[T[k].ps - 6].n, &ps);
        for (z = (char *)&sd, i = 0; i < sizeof(sd); i++) z[i] = 0;
        sd.U = 3; sd.V = 3; sd.W = 3; sd.Aniso = 1; sd.Cmp = 1; sd.MaxLod = 3.4e38f;
        if (SUCCEEDED(hr)) hr = CreateSampler(dev, &sd, &smp);
        if (SUCCEEDED(hr)) tex = (T[k].tex == 1) ? MakeTex(dev, n, 28, 4, 4, &srv) : MakeTex(dev, n, 65, 1, 5, &srv);
        if (FAILED(hr) || !tex) { Put(" setup failed "); Hex((unsigned)hr, 8); Put("\r\n"); }
        else {
            vp.x = 0; vp.y = 0; vp.w = (float)n; vp.h = (float)n; vp.mind = 0; vp.maxd = 1;
            OMSetRT(ctx, &rtv); RSSetViewports(ctx, &vp); IASetTopology(ctx, 4); CtxClear(ctx, rtv, clr);
            IASetLayout(ctx, NULL); VSSetShader(ctx, vs); PSSetShader(ctx, ps); PSSetSRV(ctx, &srv); PSSetSamplers(ctx, &smp); OMSetBlend(ctx, NULL);
            Draw(ctx, 3); PSSetSRV(ctx, &nul); OMSetRT(ctx, &nul);
            CtxCopy(ctx, st, rt);
            if (SUCCEEDED(CtxMap(ctx, st, &m))) {
                for (y = 0; y < n; y++) for (x = 0; x < n; x++) for (b = 0; b < T[k].bpp; b++) {
                    BYTE e = (T[k].bpp == 1) ? Pat(x, y, 0, 5) : Pat(x, y, b == 0 ? 2 : b == 2 ? 0 : b, 4);   /* BGRA target: B and R swapped */
                    BYTE v = ((BYTE *)m.pData)[(SIZE_T)y * m.RowPitch + x * T[k].bpp + b];
                    if (e != v) { if (!bad) { fx = x; fy = y; g = v; w = e; } bad++; }
                }
                CtxUnmap(ctx, st);
                if (!bad) Put(" ok"); else { Put(" BAD "); Dec(bad); Put(" first("); Dec(fx); Put(","); Dec(fy); Put(") got "); Hex(g, 2); Put(" want "); Hex(w, 2); }
                Put(" pitch "); Dec(m.RowPitch); Put("\r\n");
            } else Put(" map failed\r\n");
        }
        if (srv) Release(srv); if (tex) Release(tex); if (smp) Release(smp); if (ps) Release(ps); if (vs) Release(vs);
        if (st) Release(st); if (rtv) Release(rtv); if (rt) Release(rt);
    }
}

/* render to a texture, then SAMPLE that texture into a second target and read it back: the GPU itself consumes a
 * surface it rendered (RT+SRV colour targets are tiled + UBWC in the Qualcomm D3D11 UMD; a readback through
 * CopyResource does not exercise UBWC sampling). mode 0 = Clear only, 1 = position gradient drawn with a shader. */
static void RunRtSample(void *dev, void *ctx, UINT n, const char *name, int fmt, int mode) {
    TEX2D_DESC td; void *rt1 = NULL, *rtv1 = NULL, *srv1 = NULL, *rt2 = NULL, *rtv2 = NULL, *st = NULL, *vs = NULL, *pp = NULL, *ps = NULL, *smp = NULL, *nul = NULL;
    VIEWPORT vp; SAMPLER_DESC sd; HRESULT hr; char *z; UINT i; float clr[4], zero[4] = { 0, 0, 0, 0 };
    Put("   render "); Put(name); Put(mode ? " gradient" : " clear"); Put(" -> sample -> RGBA8, "); Dec(n); Put(":");
    for (z = (char *)&td, i = 0; i < sizeof(td); i++) z[i] = 0;
    td.Width = n; td.Height = n; td.MipLevels = 1; td.ArraySize = 1; td.Format = fmt; td.SampleDesc.Count = 1; td.BindFlags = 0x28;
    hr = CreateTexture2D(dev, &td, NULL, &rt1); if (SUCCEEDED(hr)) hr = CreateRTV(dev, rt1, &rtv1); if (SUCCEEDED(hr)) hr = CreateSRV(dev, rt1, &srv1);
    td.Format = 28;
    if (SUCCEEDED(hr)) hr = CreateTexture2D(dev, &td, NULL, &rt2); if (SUCCEEDED(hr)) hr = CreateRTV(dev, rt2, &rtv2);
    td.Usage = 3; td.BindFlags = 0; td.CPUAccessFlags = 0x20000;
    if (SUCCEEDED(hr)) hr = CreateTexture2D(dev, &td, NULL, &st);
    if (SUCCEEDED(hr)) hr = CreateVS(dev, vs_fs, sizeof(vs_fs), &vs);
    if (SUCCEEDED(hr)) hr = CreatePS(dev, ps_pos, sizeof(ps_pos), &pp);
    if (SUCCEEDED(hr)) hr = CreatePS(dev, ps_samp, sizeof(ps_samp), &ps);
    for (z = (char *)&sd, i = 0; i < sizeof(sd); i++) z[i] = 0;
    sd.U = 3; sd.V = 3; sd.W = 3; sd.Aniso = 1; sd.Cmp = 1; sd.MaxLod = 3.4e38f;
    if (SUCCEEDED(hr)) hr = CreateSampler(dev, &sd, &smp);
    if (FAILED(hr)) { Put(" setup failed "); Hex((unsigned)hr, 8); Put("\r\n"); }
    else {
        vp.x = 0; vp.y = 0; vp.w = (float)n; vp.h = (float)n; vp.mind = 0; vp.maxd = 1;
        RSSetViewports(ctx, &vp); IASetTopology(ctx, 4); IASetLayout(ctx, NULL); VSSetShader(ctx, vs); OMSetBlend(ctx, NULL);
        clr[0] = 0.25f; clr[1] = 0.5f; clr[2] = 0.75f; clr[3] = 1.0f;
        OMSetRT(ctx, &rtv1); CtxClear(ctx, rtv1, clr);
        if (mode) { PSSetShader(ctx, pp); Draw(ctx, 3); }
        OMSetRT(ctx, &rtv2); CtxClear(ctx, rtv2, zero);
        PSSetShader(ctx, ps); PSSetSRV(ctx, &srv1); PSSetSamplers(ctx, &smp);
        Draw(ctx, 3);
        PSSetSRV(ctx, &nul); OMSetRT(ctx, &nul);
        CtxCopy(ctx, st, rt2);
        Check(ctx, st, mode ? K_POS : K_SOLID, n, 0);
    }
    if (smp) Release(smp); if (ps) Release(ps); if (pp) Release(pp); if (vs) Release(vs); if (st) Release(st);
    if (rtv2) Release(rtv2); if (rt2) Release(rt2); if (srv1) Release(srv1); if (rtv1) Release(rtv1); if (rt1) Release(rt1);
}

/* a shared surface filled on device A (the Adreno), opened and read on device B (Basic Render): what DWM does with app surfaces */
static const GUID IID_DXGIResource = { 0x035f3ab4, 0x482e, 0x4e50, { 0xb4, 0x1f, 0x8a, 0x7f, 0x8b, 0xd8, 0x96, 0x0b } };
static const GUID IID_Tex2D = { 0x6f15aaf2, 0xd208, 0x4e89, { 0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c } };
#define QueryInterface(o, iid, pp) ((HRESULT (__stdcall *)(void *, const GUID *, void **))VT(o, 0))(o, iid, pp)
#define GetSharedHandle(r, ph)     ((HRESULT (__stdcall *)(void *, HANDLE *))VT(r, 8))(r, ph)
#define OpenShared(d, h, iid, pp)  ((HRESULT (__stdcall *)(void *, HANDLE, const GUID *, void **))VT(d, 28))(d, h, iid, pp)
#define CtxUpdateAll(c, r, p, pitch) ((void (__stdcall *)(void *, void *, UINT, void *, const void *, UINT, UINT))VT(c, 48))(c, r, 0, NULL, p, pitch, 0)
static void ShareOne(void *devA, void *ctxA, void *devB, void *ctxB, const char *name, int fmt, UINT bpp, UINT w, UINT h) {
    TEX2D_DESC td; void *ta = NULL, *sta = NULL, *res = NULL, *tb = NULL, *stb = NULL; HANDLE sh = NULL; MAPPED m; HRESULT hr; char *z;
    UINT i, x, y, b; unsigned long long bad = 0; UINT fx = 0, fy = 0; BYTE g = 0, wv = 0;
    Put("   share "); Put(name); Put(" "); Dec(w); Put("x"); Dec(h); Put(":");
    for (z = (char *)&td, i = 0; i < sizeof(td); i++) z[i] = 0;
    td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.Format = fmt; td.SampleDesc.Count = 1; td.BindFlags = 0x28; td.MiscFlags = 2;
    hr = CreateTexture2D(devA, &td, NULL, &ta);
    if (FAILED(hr)) { Put(" create shared="); Hex((unsigned)hr, 8); Put("\r\n"); return; }
    for (y = 0; y < h; y++) for (x = 0; x < w; x++) for (b = 0; b < bpp; b++) gSrc[(y * w + x) * bpp + b] = Pat(x, y, b, 9);
    CtxUpdateAll(ctxA, ta, gSrc, w * bpp);
    td.Usage = 3; td.BindFlags = 0; td.CPUAccessFlags = 0x20000; td.MiscFlags = 0;
    if (SUCCEEDED(CreateTexture2D(devA, &td, NULL, &sta))) {                 /* read it back on A first: flushes, and proves A's own view */
        CtxCopy(ctxA, sta, ta);
        if (SUCCEEDED(CtxMap(ctxA, sta, &m))) {
            unsigned long long ba = 0;
            for (y = 0; y < h; y++) for (x = 0; x < w; x++) for (b = 0; b < bpp; b++) if (((BYTE *)m.pData)[(SIZE_T)y * m.RowPitch + x * bpp + b] != Pat(x, y, b, 9)) ba++;
            CtxUnmap(ctxA, sta); Put(ba ? " own BAD" : " own ok");
        }
    }
    hr = QueryInterface(ta, &IID_DXGIResource, &res);
    if (SUCCEEDED(hr)) hr = GetSharedHandle(res, &sh);
    if (FAILED(hr)) { Put(" handle="); Hex((unsigned)hr, 8); }
    else {
        hr = OpenShared(devB, sh, &IID_Tex2D, &tb);
        if (FAILED(hr)) { Put(" open on other adapter="); Hex((unsigned)hr, 8); }
        else if (FAILED(hr = CreateTexture2D(devB, &td, NULL, &stb))) { Put(" staging B="); Hex((unsigned)hr, 8); }
        else {
            CtxCopy(ctxB, stb, tb);
            if (SUCCEEDED(CtxMap(ctxB, stb, &m))) {
                for (y = 0; y < h; y++) for (x = 0; x < w; x++) for (b = 0; b < bpp; b++) {
                    BYTE e = Pat(x, y, b, 9), v = ((BYTE *)m.pData)[(SIZE_T)y * m.RowPitch + x * bpp + b];
                    if (e != v) { if (!bad) { fx = x; fy = y; g = v; wv = e; } bad++; }
                }
                CtxUnmap(ctxB, stb);
                if (!bad) Put(" | other adapter ok"); else { Put(" | other adapter BAD "); Dec(bad); Put("/"); Dec((unsigned long long)w * h * bpp);
                    Put(" first("); Dec(fx); Put(","); Dec(fy); Put(") got "); Hex(g, 2); Put(" want "); Hex(wv, 2); }
            } else Put(" | map B failed");
        }
    }
    Put("\r\n");
    if (stb) Release(stb); if (tb) Release(tb); if (res) Release(res); if (sta) Release(sta); if (ta) Release(ta);
}
static void *gDevB, *gCtxB;                              /* Basic Render device kept for the share test */

static void TestAdapter(void *ad, int index) {
    ADAPTER_DESC1 d; void *dev = NULL, *ctx = NULL; int fl = 0; HRESULT hr; UINT i;
    static const int want[] = { 0xb000, 0xa100, 0xa000 };
    GetDesc1(ad, &d);
    Put("== adapter "); Dec(index); Put(": ");
    for (i = 0; i < 127 && d.Description[i]; i++) { char c[2]; c[0] = (char)(d.Description[i] < 128 ? d.Description[i] : '?'); c[1] = 0; Put(c); }
    Put("\r\n");
    if (d.Flags & 2) { Put(" software-flag adapter, skipped\r\n"); return; }
    hr = D3D11CreateDevice(ad, 0, NULL, 0, want, 3, 7, &dev, &fl, &ctx);
    Put(" D3D11CreateDevice -> "); Hex((unsigned)hr, 8); Put(" level "); Hex((unsigned)fl, 4); Put("\r\n");
    if (FAILED(hr)) return;
    RunSize(dev, ctx, 256);
    Put(" -- other target formats\r\n");
    RunTargets(dev, ctx, 256); RunTargets(dev, ctx, 100);
    Put(" -- rendered texture sampled by the GPU\r\n");
    {
        static const struct { const char *name; int fmt; } RF[] = { { "BGRA8", 87 }, { "RGBA8", 28 }, { "BGRX8", 88 } };
        static const UINT RN[] = { 256, 800, 100 };
        UINT a, b;
        for (a = 0; a < 3; a++) for (b = 0; b < 3; b++) { RunRtSample(dev, ctx, RN[b], RF[a].name, RF[a].fmt, 0); RunRtSample(dev, ctx, RN[b], RF[a].name, RF[a].fmt, 1); }
    }
    if (d.VendorId == 0x1414) { gDevB = dev; gCtxB = ctx; return; }        /* keep Basic Render for the share test */
    if (gDevB) {
        static const struct { const char *name; int fmt; UINT bpp; } F[] = { { "BGRA8", 87, 4 }, { "RGBA8", 28, 4 }, { "A8", 65, 1 }, { "R8", 61, 1 } };
        static const UINT S[][2] = { { 256, 256 }, { 100, 37 }, { 300, 20 }, { 1024, 64 } };
        UINT a, b;
        Put(" -- surface filled on this adapter, read on Basic Render\r\n");
        for (a = 0; a < 4; a++) for (b = 0; b < 4; b++) ShareOne(dev, ctx, gDevB, gCtxB, F[a].name, F[a].fmt, F[a].bpp, S[b][0], S[b][1]);
        Put(" -- surface filled on Basic Render, read on this adapter\r\n");
        for (a = 0; a < 4; a++) ShareOne(gDevB, gCtxB, dev, ctx, F[a].name, F[a].fmt, F[a].bpp, 100, 37);
    }
    {   /* 15 s of render-to-texture + sample + readback at 800x800: time for the debugger to read the GPU registers of a WORKING draw path */
        long long f, t0, t1; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
        Put(" -- 15 s loop\r\n");
        do { RunRtSample(dev, ctx, 800, "BGRA8", 87, 1); QueryPerformanceCounter(&t1); } while (t1 - t0 < 15 * f);
    }
    Release(ctx); Release(dev);
}

void __stdcall Entry(void) {
    void *fac = NULL, *ad; HRESULT hr; UINT i;
    gOut = CreateFileA(OUT_TXT, 0x40000000, 1, NULL, 2, 0, NULL);
    gSrc = (BYTE *)VirtualAlloc(NULL, 2048u * 2048u * 4u, 0x3000, 4);
    Put(BANNER);
    hr = CreateDXGIFactory1(&IID_Factory1, &fac);
    if (SUCCEEDED(hr) && gSrc) {
        for (i = 0; EnumAdapters1(fac, i, &ad) == S_OK; i++) { TestAdapter(ad, (int)i); Release(ad); }
        Release(fac);
    }
    Put("done\r\n"); CloseHandle(gOut);
    ExitProcess(0);
}
