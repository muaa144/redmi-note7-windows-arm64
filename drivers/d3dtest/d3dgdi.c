/*
 * d3dgdi.c - GDI-compatible D3D11 surfaces (ARM64, no CRT, no SDK headers). Writes C:\lav\d3dgdi.txt.
 * Hypothesis: a texture created with D3D11_RESOURCE_MISC_GDI_COMPATIBLE (0x200) that GDI draws into with the CPU
 * (IDXGISurface1::GetDC) is broken on the hardware adapter: GDI writes row-major pixels with one row pitch, the GPU
 * driver may lay the texture out differently (shear = pitch mismatch, or a tiled layout).
 * On every adapter whose Flags have no software bit (flags & 2; Basic Render first = control), device with
 * D3D11_CREATE_DEVICE_BGRA_SUPPORT (0x20), for sizes {256x256, 300x100, 800x600, 620x440, 100x37, 1024x64} and
 * variants A = BIND RENDER_TARGET|SHADER_RESOURCE (0x28) + MISC GDI_COMPATIBLE (0x200), B = A + MISC_SHARED (0x2),
 * format B8G8R8A8_UNORM (87), DEFAULT usage, one mip:
 *   1. gdi->gpu : pattern in a top-down 32-bit DIB section -> BitBlt onto the surface DC -> GPU readback (staging) -> compare
 *   2. gpu->gdi : UpdateSubresource pattern -> BitBlt FROM the surface DC into the DIB section -> compare the DIB bits
 *   3. gdi text : FillRect white + TextOutA on the surface DC and, identically, on the DIB -> compare surface (staging) with DIB
 * Compared are the B, G, R bytes only (the 4th byte is ignored).
 *
 * Vtable slots (generated from the real headers by mk_vtbl_d3d11.py -> dxgi_d3d11_vtbl.txt, Windows SDK 10.0.28000.0):
 *   IUnknown: 0 QueryInterface, 2 Release
 *   IDXGIFactory1: 12 EnumAdapters1         IDXGIAdapter1: 10 GetDesc1
 *   IDXGISurface1: 11 GetDC(BOOL Discard, HDC *), 12 ReleaseDC(RECT *pDirtyRect)
 *   ID3D11Device: 5 CreateTexture2D
 *   ID3D11DeviceContext: 14 Map, 15 Unmap, 47 CopyResource, 48 UpdateSubresource
 */
typedef void *HANDLE; typedef unsigned long DWORD; typedef unsigned int UINT; typedef long HRESULT; typedef int BOOL; typedef long LONG;
typedef unsigned short WCHAR; typedef unsigned short WORD; typedef unsigned long long SIZE_T; typedef unsigned char BYTE;
typedef void *HDC; typedef void *HBITMAP; typedef void *HGDIOBJ;
typedef struct { unsigned long a; unsigned short b, c; unsigned char d[8]; } GUID;
#define NULL ((void *)0)
#define S_OK 0
#define FAILED(hr) ((HRESULT)(hr) < 0)
#define SUCCEEDED(hr) ((HRESULT)(hr) >= 0)
typedef struct { LONG left, top, right, bottom; } RECT;
typedef struct { DWORD biSize; LONG biWidth, biHeight; WORD biPlanes, biBitCount; DWORD biCompression, biSizeImage;     /* 40 bytes */
                 LONG biXPelsPerMeter, biYPelsPerMeter; DWORD biClrUsed, biClrImportant; } BITMAPINFOHEADER;
typedef struct { BITMAPINFOHEADER h; DWORD colors[1]; } BITMAPINFO;                                                     /* BITMAPINFOHEADER + RGBQUAD[1] */
__declspec(dllimport) HANDLE __stdcall CreateFileA(const char *, DWORD, DWORD, void *, DWORD, DWORD, HANDLE);
__declspec(dllimport) BOOL __stdcall WriteFile(HANDLE, const void *, DWORD, DWORD *, void *);
__declspec(dllimport) BOOL __stdcall FlushFileBuffers(HANDLE);
__declspec(dllimport) BOOL __stdcall CloseHandle(HANDLE);
__declspec(dllimport) void __stdcall ExitProcess(UINT);
__declspec(dllimport) void *__stdcall VirtualAlloc(void *, SIZE_T, DWORD, DWORD);
__declspec(dllimport) HRESULT __stdcall CreateDXGIFactory1(const GUID *, void **);
__declspec(dllimport) HRESULT __stdcall D3D11CreateDevice(void *, int, void *, UINT, const int *, UINT, UINT, void **, int *, void **);
/* gdi32.lib */
__declspec(dllimport) HDC __stdcall CreateCompatibleDC(HDC);
__declspec(dllimport) HBITMAP __stdcall CreateDIBSection(HDC, const BITMAPINFO *, UINT, void **, HANDLE, DWORD);
__declspec(dllimport) HGDIOBJ __stdcall SelectObject(HDC, HGDIOBJ);
__declspec(dllimport) BOOL __stdcall DeleteObject(HGDIOBJ);
__declspec(dllimport) BOOL __stdcall DeleteDC(HDC);
__declspec(dllimport) BOOL __stdcall BitBlt(HDC, int, int, int, int, HDC, int, int, DWORD);
__declspec(dllimport) HGDIOBJ __stdcall GetStockObject(int);
__declspec(dllimport) BOOL __stdcall TextOutA(HDC, int, int, const char *, int);
__declspec(dllimport) BOOL __stdcall GdiFlush(void);
/* user32.lib */
__declspec(dllimport) int __stdcall FillRect(HDC, const RECT *, HANDLE);
#define SRCCOPY_ROP     0x00CC0020UL
#define WHITE_BRUSH_ID  0
typedef struct { WCHAR Description[128]; UINT VendorId, DeviceId, SubSysId, Revision;
                 SIZE_T DedicatedVideoMemory, DedicatedSystemMemory, SharedSystemMemory; struct { DWORD lo; long hi; } Luid; UINT Flags; } ADAPTER_DESC1;
typedef struct { UINT Width, Height, MipLevels, ArraySize; int Format; struct { UINT Count, Quality; } SampleDesc;
                 int Usage; UINT BindFlags, CPUAccessFlags, MiscFlags; } TEX2D_DESC;      /* D3D11_TEXTURE2D_DESC, 44 bytes */
typedef struct { void *pData; UINT RowPitch, DepthPitch; } MAPPED;
#define VT(o, n) ((*(void ***)(o))[n])
#define Release(o)                 ((unsigned long (__stdcall *)(void *))VT(o, 2))(o)                                  /* IUnknown 2 */
#define QueryInterface(o, iid, pp) ((HRESULT (__stdcall *)(void *, const GUID *, void **))VT(o, 0))(o, iid, pp)        /* IUnknown 0 */
#define EnumAdapters1(f, i, pp)    ((HRESULT (__stdcall *)(void *, UINT, void **))VT(f, 12))(f, i, pp)                 /* IDXGIFactory1 12 */
#define GetDesc1(a, d)             ((HRESULT (__stdcall *)(void *, ADAPTER_DESC1 *))VT(a, 10))(a, d)                   /* IDXGIAdapter1 10 */
#define SurfGetDC(s, discard, ph)  ((HRESULT (__stdcall *)(void *, BOOL, HDC *))VT(s, 11))(s, discard, ph)             /* IDXGISurface1 11 */
#define SurfReleaseDC(s, rc)       ((HRESULT (__stdcall *)(void *, RECT *))VT(s, 12))(s, rc)                           /* IDXGISurface1 12 */
#define CreateTexture2D(d, t, pp)  ((HRESULT (__stdcall *)(void *, const TEX2D_DESC *, const void *, void **))VT(d, 5))(d, t, NULL, pp)   /* ID3D11Device 5 */
#define CtxMap(c, r, m)            ((HRESULT (__stdcall *)(void *, void *, UINT, int, UINT, MAPPED *))VT(c, 14))(c, r, 0, 1, 0, m)       /* Context 14, MAP_READ = 1 */
#define CtxUnmap(c, r)             ((void (__stdcall *)(void *, void *, UINT))VT(c, 15))(c, r, 0)                      /* Context 15 */
#define CtxCopy(c, dst, src)       ((void (__stdcall *)(void *, void *, void *))VT(c, 47))(c, dst, src)                /* Context 47 CopyResource */
#define CtxUpdate(c, r, p, pitch)  ((void (__stdcall *)(void *, void *, UINT, const void *, const void *, UINT, UINT))VT(c, 48))(c, r, 0, NULL, p, pitch, 0)   /* Context 48 */

static HANDLE gOut;
static void Put(const char *s) { DWORD n = 0, w; while (s[n]) n++; WriteFile(gOut, s, n, &w, NULL); FlushFileBuffers(gOut); }
static void Hex(unsigned long long v, int digits) {
    char b[20]; int i; for (i = 0; i < digits; i++) { int d = (int)((v >> (4 * (digits - 1 - i))) & 15); b[i] = (char)(d < 10 ? '0' + d : 'a' + d - 10); }
    b[digits] = 0; Put(b);
}
static void Dec(unsigned long long v) { char b[24]; int i = 23; b[i] = 0; do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v); Put(b + i); }
static void Zero(void *p, UINT n) { volatile char *z = (volatile char *)p; UINT i; for (i = 0; i < n; i++) z[i] = 0; }   /* volatile: no memset call */
static const GUID IID_Factory1 = { 0x770aae78, 0xf26f, 0x4dba, { 0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87 } };
static const GUID IID_Surface1 = { 0x4ae63092, 0x6327, 0x4c1b, { 0x80, 0xae, 0xbf, 0xe1, 0x2e, 0xa3, 0x2b, 0x86 } };   /* IDXGISurface1 */

static BYTE *gSrc;                                     /* 1024 x 1024 x 4 scratch for UpdateSubresource */
static BYTE gBlk[16384];                               /* per 16x4 block "has a bad pixel" flags: max 1024x64 -> 1024, 800x600 -> 7500 */
static BYTE Pat(UINT x, UINT y, UINT b, UINT v) { return (BYTE)(x * 7 + y * 13 + b * 29 + v * 101 + ((x ^ y) >> 3) + 1); }

/* compare the B,G,R bytes of two 32-bit images: got (pitch gp) against exp (pitch ep) or, if exp == NULL, against Pat(x, y, 0..2, v). */
static void Compare(const BYTE *got, UINT gp, const BYTE *exp, UINT ep, UINT v, UINT w, UINT h) {
    unsigned long long bad = 0; UINT fx = 0, fy = 0, x, y, b, bw = (w + 15) / 16, bh = (h + 3) / 4, nb = 0, rb[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    BYTE g3[3] = { 0, 0, 0 }, w3[3] = { 0, 0, 0 };
    if (bw * bh > sizeof(gBlk)) { Put(" (too many blocks)"); return; }
    Zero(gBlk, bw * bh);
    for (y = 0; y < h; y++) {
        const BYTE *gr = got + (SIZE_T)y * gp, *er = exp ? exp + (SIZE_T)y * ep : NULL;
        for (x = 0; x < w; x++) {
            int diff = 0; BYTE e3[3];
            for (b = 0; b < 3; b++) { e3[b] = er ? er[x * 4 + b] : Pat(x, y, b, v); if (gr[x * 4 + b] != e3[b]) diff = 1; }
            if (diff) {
                if (!bad) { fx = x; fy = y; for (b = 0; b < 3; b++) { g3[b] = gr[x * 4 + b]; w3[b] = e3[b]; } }
                bad++; if (y < 8) rb[y]++; gBlk[(y / 4) * bw + x / 16] = 1;
            }
        }
    }
    if (!bad) { Put(" ok"); return; }
    for (x = 0; x < bw * bh; x++) nb += gBlk[x];
    Put(" BAD "); Dec(bad); Put("/"); Dec((unsigned long long)w * h); Put(" first("); Dec(fx); Put(","); Dec(fy); Put(") got BGR ");
    for (b = 0; b < 3; b++) Hex(g3[b], 2); Put(" want "); for (b = 0; b < 3; b++) Hex(w3[b], 2);
    Put(" | bad per row 0-7:"); for (y = 0; y < 8 && y < h; y++) { Put(y ? "," : " "); Dec(rb[y]); }
    Put(" | bad 16x4 blocks "); Dec(nb); Put("/"); Dec((unsigned long long)bw * bh);
}

typedef struct { void *dev, *ctx, *tex, *st, *surf; HDC dibdc; BYTE *bits; UINT w, h; } CASE;

/* the texture was just copied to c->st: map it, print the row pitch and compare with exp (or the pattern variant v) */
static void ReadBack(CASE *c, const BYTE *exp, UINT ep, UINT v) {
    MAPPED m; HRESULT hr = CtxMap(c->ctx, c->st, &m);
    if (FAILED(hr)) { Put(" Map(staging)="); Hex((unsigned)hr, 8); return; }
    Put(" RowPitch "); Dec(m.RowPitch); Put(":");
    Compare((const BYTE *)m.pData, m.RowPitch, exp, ep, v, c->w, c->h);
    CtxUnmap(c->ctx, c->st);
}

/* 1. DIB section -> BitBlt onto the surface DC -> GPU readback */
static void TestGdiToGpu(CASE *c) {
    HDC sdc = NULL; UINT x, y, b; HRESULT hr;
    Put("   gdi->gpu:");
    for (y = 0; y < c->h; y++) for (x = 0; x < c->w; x++) {
        for (b = 0; b < 3; b++) c->bits[((SIZE_T)y * c->w + x) * 4 + b] = Pat(x, y, b, 11);
        c->bits[((SIZE_T)y * c->w + x) * 4 + 3] = 0;
    }
    hr = SurfGetDC(c->surf, 1, &sdc);
    if (FAILED(hr)) { Put(" IDXGISurface1::GetDC="); Hex((unsigned)hr, 8); Put("\r\n"); return; }
    if (!sdc) { Put(" GetDC returned NULL HDC"); SurfReleaseDC(c->surf, NULL); Put("\r\n"); return; }
    if (!BitBlt(sdc, 0, 0, (int)c->w, (int)c->h, c->dibdc, 0, 0, SRCCOPY_ROP)) Put(" BitBlt(surface<-DIB) failed;");
    hr = SurfReleaseDC(c->surf, NULL);
    if (FAILED(hr)) { Put(" IDXGISurface1::ReleaseDC="); Hex((unsigned)hr, 8); Put(";"); }
    CtxCopy(c->ctx, c->st, c->tex);
    ReadBack(c, NULL, 0, 11);
    Put("\r\n");
}

/* 2. UpdateSubresource pattern -> BitBlt FROM the surface DC into the DIB section -> compare the DIB bits */
static void TestGpuToGdi(CASE *c) {
    HDC sdc = NULL; UINT x, y, b; HRESULT hr;
    Put("   gpu->gdi:");
    for (y = 0; y < c->h; y++) for (x = 0; x < c->w; x++) {
        for (b = 0; b < 3; b++) gSrc[((SIZE_T)y * c->w + x) * 4 + b] = Pat(x, y, b, 12);
        gSrc[((SIZE_T)y * c->w + x) * 4 + 3] = 0xff;
    }
    CtxUpdate(c->ctx, c->tex, gSrc, c->w * 4);
    CtxCopy(c->ctx, c->st, c->tex);
    Put(" [GPU readback after update"); ReadBack(c, NULL, 0, 12); Put("] ");     /* control: the GPU side holds the pattern */
    for (y = 0; y < c->h; y++) for (x = 0; x < c->w * 4; x++) c->bits[(SIZE_T)y * c->w * 4 + x] = 0x5a;   /* DIB prefilled with junk */
    hr = SurfGetDC(c->surf, 0, &sdc);
    if (FAILED(hr)) { Put(" IDXGISurface1::GetDC="); Hex((unsigned)hr, 8); Put("\r\n"); return; }
    if (!sdc) { Put(" GetDC returned NULL HDC"); SurfReleaseDC(c->surf, NULL); Put("\r\n"); return; }
    if (!BitBlt(c->dibdc, 0, 0, (int)c->w, (int)c->h, sdc, 0, 0, SRCCOPY_ROP)) Put(" BitBlt(DIB<-surface) failed;");
    GdiFlush();
    hr = SurfReleaseDC(c->surf, NULL);
    if (FAILED(hr)) { Put(" IDXGISurface1::ReleaseDC="); Hex((unsigned)hr, 8); Put(";"); }
    Put(" DIB:"); Compare(c->bits, c->w * 4, NULL, 0, 12, c->w, c->h);
    Put("\r\n");
}

/* 3. the same GDI calls on the surface DC and on the DIB DC, then compare what the GPU sees with the DIB */
static void DrawText(HDC dc, UINT w, UINT h, const char *s) {
    RECT rc; int n = 0; rc.left = 0; rc.top = 0; rc.right = (LONG)w; rc.bottom = (LONG)h;
    while (s[n]) n++;
    if (!FillRect(dc, &rc, GetStockObject(WHITE_BRUSH_ID))) Put(" FillRect failed;");
    if (!TextOutA(dc, 4, 4, s, n)) Put(" TextOutA failed;");
}
static void TestText(CASE *c) {
    static const char txt[] = "Hello GDI 0123456789 The quick brown fox";
    HDC sdc = NULL; HRESULT hr; UINT x, y, ink = 0;
    Put("   gdi text:");
    hr = SurfGetDC(c->surf, 1, &sdc);
    if (FAILED(hr)) { Put(" IDXGISurface1::GetDC="); Hex((unsigned)hr, 8); Put("\r\n"); return; }
    if (!sdc) { Put(" GetDC returned NULL HDC"); SurfReleaseDC(c->surf, NULL); Put("\r\n"); return; }
    DrawText(sdc, c->w, c->h, txt);
    hr = SurfReleaseDC(c->surf, NULL);
    if (FAILED(hr)) { Put(" IDXGISurface1::ReleaseDC="); Hex((unsigned)hr, 8); Put(";"); }
    DrawText(c->dibdc, c->w, c->h, txt);
    GdiFlush();
    for (y = 0; y < c->h; y++) for (x = 0; x < c->w; x++) {
        const BYTE *p = c->bits + ((SIZE_T)y * c->w + x) * 4;
        if (p[0] != 0xff || p[1] != 0xff || p[2] != 0xff) ink++;
    }
    Put(" DIB non-white pixels "); Dec(ink); Put(";");
    CtxCopy(c->ctx, c->st, c->tex);
    ReadBack(c, c->bits, c->w * 4, 0);
    Put("\r\n");
}

static void RunCase(void *dev, void *ctx, UINT w, UINT h, int var) {
    TEX2D_DESC td; CASE c; HRESULT hr; BITMAPINFO bi; HBITMAP bmp = NULL; HGDIOBJ old = NULL; void *bits = NULL;
    c.dev = dev; c.ctx = ctx; c.tex = NULL; c.st = NULL; c.surf = NULL; c.dibdc = NULL; c.bits = NULL; c.w = w; c.h = h;
    Put(" variant "); Put(var ? "B (shared)" : "A"); Put(" "); Dec(w); Put("x"); Dec(h); Put(":\r\n");
    Zero(&td, sizeof(td));
    td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.Format = 87; td.SampleDesc.Count = 1; td.Usage = 0;
    td.BindFlags = 0x28; td.MiscFlags = var ? 0x202 : 0x200;
    hr = CreateTexture2D(dev, &td, &c.tex);
    if (FAILED(hr)) { Put("   CreateTexture2D(gdi)="); Hex((unsigned)hr, 8); Put("\r\n"); return; }
    td.Usage = 3; td.BindFlags = 0; td.CPUAccessFlags = 0x20000; td.MiscFlags = 0;                   /* staging, CPU read */
    hr = CreateTexture2D(dev, &td, &c.st);
    if (FAILED(hr)) { Put("   CreateTexture2D(staging)="); Hex((unsigned)hr, 8); Put("\r\n"); goto out; }
    hr = QueryInterface(c.tex, &IID_Surface1, &c.surf);
    if (FAILED(hr)) { Put("   QueryInterface(IDXGISurface1)="); Hex((unsigned)hr, 8); Put("\r\n"); goto out; }
    Zero(&bi, sizeof(bi));
    bi.h.biSize = 40; bi.h.biWidth = (LONG)w; bi.h.biHeight = -(LONG)h; bi.h.biPlanes = 1; bi.h.biBitCount = 32; bi.h.biCompression = 0;   /* top-down BI_RGB */
    c.dibdc = CreateCompatibleDC(NULL);
    if (!c.dibdc) { Put("   CreateCompatibleDC returned NULL\r\n"); goto out; }
    bmp = CreateDIBSection(c.dibdc, &bi, 0, &bits, NULL, 0);
    if (!bmp || !bits) { Put("   CreateDIBSection returned NULL\r\n"); goto out; }
    c.bits = (BYTE *)bits;
    old = SelectObject(c.dibdc, bmp);
    if (!old) { Put("   SelectObject(DIB) returned NULL\r\n"); goto out; }
    TestGdiToGpu(&c);
    TestGpuToGdi(&c);
    TestText(&c);
out:
    if (old) SelectObject(c.dibdc, old);
    if (bmp) DeleteObject(bmp);
    if (c.dibdc) DeleteDC(c.dibdc);
    if (c.surf) Release(c.surf);
    if (c.st) Release(c.st);
    if (c.tex) Release(c.tex);
}

static void TestAdapter(void *ad, int index) {
    ADAPTER_DESC1 d; void *dev = NULL, *ctx = NULL; int fl = 0; HRESULT hr; UINT i, s, v;
    static const int want[] = { 0xb000, 0xa100, 0xa000 };
    static const UINT S[][2] = { { 256, 256 }, { 300, 100 }, { 800, 600 }, { 620, 440 }, { 100, 37 }, { 1024, 64 } };
    GetDesc1(ad, &d);
    Put("== adapter "); Dec(index); Put(": ");
    for (i = 0; i < 127 && d.Description[i]; i++) { char c[2]; c[0] = (char)(d.Description[i] < 128 ? d.Description[i] : '?'); c[1] = 0; Put(c); }
    Put("\r\n");
    if (d.Flags & 2) { Put(" software-flag adapter, skipped\r\n"); return; }
    hr = D3D11CreateDevice(ad, 0, NULL, 0x20, want, 3, 7, &dev, &fl, &ctx);              /* 0x20 = BGRA_SUPPORT */
    Put(" D3D11CreateDevice -> "); Hex((unsigned)hr, 8); Put(" level "); Hex((unsigned)fl, 4); Put("\r\n");
    if (FAILED(hr)) return;
    for (s = 0; s < sizeof(S) / sizeof(S[0]); s++) for (v = 0; v < 2; v++) RunCase(dev, ctx, S[s][0], S[s][1], (int)v);
    Release(ctx); Release(dev);
}

void __stdcall Entry(void) {
    void *fac = NULL, *ad; HRESULT hr; UINT i;
    gOut = CreateFileA("C:\\lav\\d3dgdi.txt", 0x40000000, 1, NULL, 2, 0, NULL);
    gSrc = (BYTE *)VirtualAlloc(NULL, 1024u * 1024u * 4u, 0x3000, 4);
    Put("d3dgdi (arm64)\r\n");
    hr = CreateDXGIFactory1(&IID_Factory1, &fac);
    if (FAILED(hr)) { Put("CreateDXGIFactory1="); Hex((unsigned)hr, 8); Put("\r\n"); }
    else if (!gSrc) Put("VirtualAlloc failed\r\n");
    else {
        for (i = 0; EnumAdapters1(fac, i, &ad) == S_OK; i++) { TestAdapter(ad, (int)i); Release(ad); }
        Release(fac);
    }
    Put("done\r\n"); CloseHandle(gOut);
    ExitProcess(0);
}
