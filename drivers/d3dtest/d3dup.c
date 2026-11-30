/*
 * d3dup.c - texture upload / readback matrix on the hardware adapter (ARM64, no CRT, no SDK headers).
 * Writes C:\lav\d3dup.txt. For every format x size: (a) texture created with initial data, (b) UpdateSubresource
 * of the whole texture, (c) UpdateSubresource of a sub-rectangle; each time CopyResource to a staging texture,
 * Map(READ) and compare every byte with the pattern. Reports mismatch counts, the first bad position and pitches.
 */
typedef void *HANDLE; typedef unsigned long DWORD; typedef unsigned int UINT; typedef long HRESULT; typedef int BOOL;
typedef unsigned short WCHAR; typedef unsigned long long SIZE_T; typedef unsigned char BYTE;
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
__declspec(dllimport) void *__stdcall VirtualAlloc(void *, SIZE_T, DWORD, DWORD);
__declspec(dllimport) HRESULT __stdcall CreateDXGIFactory1(const GUID *, void **);
__declspec(dllimport) HRESULT __stdcall D3D11CreateDevice(void *, int, void *, UINT, const int *, UINT, UINT, void **, int *, void **);
typedef struct { WCHAR Description[128]; UINT VendorId, DeviceId, SubSysId, Revision;
                 SIZE_T DedicatedVideoMemory, DedicatedSystemMemory, SharedSystemMemory; struct { DWORD lo; long hi; } Luid; UINT Flags; } ADAPTER_DESC1;
typedef struct { UINT Width, Height, MipLevels, ArraySize; int Format; struct { UINT Count, Quality; } SampleDesc;
                 int Usage; UINT BindFlags, CPUAccessFlags, MiscFlags; } TEX2D_DESC;
typedef struct { void *pData; UINT RowPitch, DepthPitch; } MAPPED;
typedef struct { const void *pSysMem; UINT SysMemPitch, SysMemSlicePitch; } SUBDATA;
typedef struct { UINT left, top, front, right, bottom, back; } BOX;
#define VT(o, n) ((*(void ***)(o))[n])
#define Release(o)                 ((unsigned long (__stdcall *)(void *))VT(o, 2))(o)
#define EnumAdapters1(f, i, pp)    ((HRESULT (__stdcall *)(void *, UINT, void **))VT(f, 12))(f, i, pp)
#define GetDesc1(a, d)             ((HRESULT (__stdcall *)(void *, ADAPTER_DESC1 *))VT(a, 10))(a, d)
#define CreateTexture2D(d, t, i, pp) ((HRESULT (__stdcall *)(void *, const TEX2D_DESC *, const SUBDATA *, void **))VT(d, 5))(d, t, i, pp)
#define CtxMap(c, r, m)            ((HRESULT (__stdcall *)(void *, void *, UINT, int, UINT, MAPPED *))VT(c, 14))(c, r, 0, 1, 0, m)
#define CtxUnmap(c, r)             ((void (__stdcall *)(void *, void *, UINT))VT(c, 15))(c, r, 0)
#define CtxCopy(c, dst, src)       ((void (__stdcall *)(void *, void *, void *))VT(c, 47))(c, dst, src)
#define CtxMapW(c, r, m)           ((HRESULT (__stdcall *)(void *, void *, UINT, int, UINT, MAPPED *))VT(c, 14))(c, r, 0, 4, 0, m)
#define CtxCopyRegion(c, dst, dx, dy, src, box) ((void (__stdcall *)(void *, void *, UINT, UINT, UINT, UINT, void *, UINT, const BOX *))VT(c, 46))(c, dst, 0, dx, dy, 0, src, 0, box)
#define CtxUpdate(c, r, box, p, pitch) ((void (__stdcall *)(void *, void *, UINT, const BOX *, const void *, UINT, UINT))VT(c, 48))(c, r, 0, box, p, pitch, 0)

static HANDLE gOut;
static void Put(const char *s) { DWORD n = 0, w; while (s[n]) n++; WriteFile(gOut, s, n, &w, NULL); FlushFileBuffers(gOut); }
static void Hex(unsigned long long v, int digits) {
    char b[20]; int i; for (i = 0; i < digits; i++) { int d = (int)((v >> (4 * (digits - 1 - i))) & 15); b[i] = (char)(d < 10 ? '0' + d : 'a' + d - 10); }
    b[digits] = 0; Put(b);
}
static void Dec(unsigned long long v) { char b[24]; int i = 23; b[i] = 0; do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v); Put(b + i); }
static const GUID IID_Factory1 = { 0x770aae78, 0xf26f, 0x4dba, { 0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87 } };

static BYTE *gSrc;                                     /* 4096 x 4096 x 4 scratch for patterns */
/* pattern byte for texel (x, y), byte b of the texel, variant v: depends on everything, no long zero runs */
static BYTE Pat(UINT x, UINT y, UINT b, UINT v) { return (BYTE)(x * 7 + y * 13 + b * 29 + v * 101 + ((x ^ y) >> 3) + 1); }

/* compare the staging copy with the expectation; expectation = variant v0 everywhere, v1 inside box (if any) */
static void Check(void *ctx, void *st, UINT w, UINT h, UINT bpp, UINT v0, const BOX *box, UINT v1) {
    MAPPED m; HRESULT hr; UINT x, y, b; unsigned long long bad = 0; UINT fx = 0, fy = 0, fb = 0; BYTE got = 0, want = 0;
    hr = CtxMap(ctx, st, &m);
    if (FAILED(hr)) { Put(" map="); Hex((unsigned)hr, 8); return; }
    for (y = 0; y < h; y++) {
        const BYTE *row = (const BYTE *)m.pData + (SIZE_T)y * m.RowPitch;
        for (x = 0; x < w; x++) for (b = 0; b < bpp; b++) {
            UINT v = (box && x >= box->left && x < box->right && y >= box->top && y < box->bottom) ? v1 : v0;
            BYTE e = Pat(x, y, b, v), g = row[x * bpp + b];
            if (e != g) { if (!bad) { fx = x; fy = y; fb = b; got = g; want = e; } bad++; }
        }
    }
    CtxUnmap(ctx, st);
    if (!bad) Put(" ok");
    else { Put(" BAD "); Dec(bad); Put("/"); Dec((unsigned long long)w * h * bpp); Put(" first("); Dec(fx); Put(","); Dec(fy); Put(","); Dec(fb);
           Put(") got "); Hex(got, 2); Put(" want "); Hex(want, 2); Put(" pitch "); Dec(m.RowPitch); }
}
static void Fill(UINT w, UINT h, UINT bpp, UINT v) { UINT x, y, b; for (y = 0; y < h; y++) for (x = 0; x < w; x++) for (b = 0; b < bpp; b++) gSrc[(y * w + x) * bpp + b] = Pat(x, y, b, v); }

static void One(void *dev, void *ctx, const char *name, int fmt, UINT bpp, UINT w, UINT h) {
    TEX2D_DESC td; void *tex = NULL, *st = NULL; SUBDATA sd; HRESULT hr; char *z; UINT i; BOX box;
    for (z = (char *)&td, i = 0; i < sizeof(td); i++) z[i] = 0;
    td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.Format = fmt; td.SampleDesc.Count = 1;
    Put("  "); Put(name); Put(" "); Dec(w); Put("x"); Dec(h); Put(":");
    td.Usage = 3; td.CPUAccessFlags = 0x20000;                          /* staging, CPU read */
    hr = CreateTexture2D(dev, &td, NULL, &st);
    if (FAILED(hr)) { Put(" staging="); Hex((unsigned)hr, 8); Put("\r\n"); return; }
    td.Usage = 0; td.CPUAccessFlags = 0; td.BindFlags = 8;               /* default, shader resource */
    Fill(w, h, bpp, 1); sd.pSysMem = gSrc; sd.SysMemPitch = w * bpp; sd.SysMemSlicePitch = 0;
    hr = CreateTexture2D(dev, &td, &sd, &tex);
    if (FAILED(hr)) { Put(" create="); Hex((unsigned)hr, 8); Put("\r\n"); Release(st); return; }
    Put(" init"); CtxCopy(ctx, st, tex); Check(ctx, st, w, h, bpp, 1, NULL, 0);
    Fill(w, h, bpp, 2);
    Put(" | update"); CtxUpdate(ctx, tex, NULL, gSrc, w * bpp); CtxCopy(ctx, st, tex); Check(ctx, st, w, h, bpp, 2, NULL, 0);
    if (w >= 8 && h >= 8) {                                              /* sub-rectangle: like a glyph cache update */
        UINT bw, bh, x, y, b;
        box.left = w / 4 + 1; box.top = h / 4 + 1; box.right = w / 2 + 3; box.bottom = h / 2 + 2; box.front = 0; box.back = 1;
        bw = box.right - box.left; bh = box.bottom - box.top;
        for (y = 0; y < bh; y++) for (x = 0; x < bw; x++) for (b = 0; b < bpp; b++) gSrc[(y * bw + x) * bpp + b] = Pat(x + box.left, y + box.top, b, 3);
        Put(" | box"); CtxUpdate(ctx, tex, &box, gSrc, bw * bpp); CtxCopy(ctx, st, tex); Check(ctx, st, w, h, bpp, 2, &box, 3);
    }
    {   /* dynamic texture written through Map(WRITE_DISCARD): the path glyph caches use */
        void *dyn = NULL; MAPPED m; UINT x, y, bb, rep;
        td.Usage = 2; td.CPUAccessFlags = 0x10000; td.BindFlags = 8;
        hr = CreateTexture2D(dev, &td, NULL, &dyn);
        if (FAILED(hr)) { Put(" | dyn create="); Hex((unsigned)hr, 8); }
        else for (rep = 0; rep < 2; rep++) {
            hr = CtxMapW(ctx, dyn, &m);
            if (FAILED(hr)) { Put(" | dyn map="); Hex((unsigned)hr, 8); break; }
            for (y = 0; y < h; y++) for (x = 0; x < w; x++) for (bb = 0; bb < bpp; bb++)
                ((BYTE *)m.pData)[(SIZE_T)y * m.RowPitch + x * bpp + bb] = Pat(x, y, bb, 5 + rep);
            CtxUnmap(ctx, dyn);
            Put(rep ? " | dyn2" : " | dyn"); CtxCopy(ctx, st, dyn); Check(ctx, st, w, h, bpp, 5 + rep, NULL, 0);
        }
        if (dyn) Release(dyn);
    }
    if (w >= 64 && h >= 32) {   /* CopySubresourceRegion of small boxes into an atlas (glyph cache pattern): src = tex (variant 2 + box 3) */
        void *atlas = NULL, *sst = NULL; UINT k, x, y, bb; unsigned long long bad = 0; MAPPED m; UINT fx = 0, fy = 0;
        static const UINT R[][6] = { /* src x, y, w, h -> dst x, y */ { 3, 2, 13, 17, 37, 5 }, { 20, 1, 7, 9, 1, 1 }, { 0, 0, 33, 31, 30, 0 }, { 40, 10, 1, 1, 0, 30 }, { 17, 3, 16, 16, 8, 12 } };
        td.Usage = 0; td.CPUAccessFlags = 0; td.BindFlags = 8;
        Fill(w, h, bpp, 7); sd.pSysMem = gSrc; sd.SysMemPitch = w * bpp;
        hr = CreateTexture2D(dev, &td, &sd, &atlas);
        td.Usage = 3; td.BindFlags = 0; td.CPUAccessFlags = 0x30000;                        /* staging source, CPU read+write */
        Fill(w, h, bpp, 8);
        if (SUCCEEDED(hr)) hr = CreateTexture2D(dev, &td, &sd, &sst);
        if (FAILED(hr)) { Put(" | csr create="); Hex((unsigned)hr, 8); }
        else {
            for (k = 0; k < 5; k++) {
                box.left = R[k][0]; box.top = R[k][1]; box.right = R[k][0] + R[k][2]; box.bottom = R[k][1] + R[k][3]; box.front = 0; box.back = 1;
                CtxCopyRegion(ctx, atlas, R[k][4], R[k][5], (k & 1) ? tex : sst, &box);     /* alternately from a staging and a default texture */
            }
            CtxCopy(ctx, st, atlas);
            if (SUCCEEDED(CtxMap(ctx, st, &m))) {
                for (y = 0; y < h; y++) for (x = 0; x < w; x++) for (bb = 0; bb < bpp; bb++) {
                    BYTE e = Pat(x, y, bb, 7);
                    for (k = 0; k < 5; k++) if (x >= R[k][4] && x < R[k][4] + R[k][2] && y >= R[k][5] && y < R[k][5] + R[k][3]) {
                        UINT sx = x - R[k][4] + R[k][0], sy = y - R[k][5] + R[k][1];
                        if (k & 1) { UINT v = (sx >= w / 4 + 1 && sx < w / 2 + 3 && sy >= h / 4 + 1 && sy < h / 2 + 2) ? 3 : 2; e = Pat(sx, sy, bb, v); }
                        else e = Pat(sx, sy, bb, 8);
                    }
                    if (e != ((BYTE *)m.pData)[(SIZE_T)y * m.RowPitch + x * bpp + bb]) { if (!bad) { fx = x; fy = y; } bad++; }
                }
                CtxUnmap(ctx, st);
                Put(" | csr"); if (!bad) Put(" ok"); else { Put(" BAD "); Dec(bad); Put(" first("); Dec(fx); Put(","); Dec(fy); Put(")"); }
            }
        }
        if (atlas) Release(atlas);
        if (sst) Release(sst);
    }
    Put("\r\n");
    Release(tex); Release(st);
}

static void TestAdapter(void *ad, int index) {
    ADAPTER_DESC1 d; void *dev = NULL, *ctx = NULL; int fl = 0; HRESULT hr; UINT i, s;
    static const int want[] = { 0xb000, 0xa100, 0xa000 };
    static const struct { const char *name; int fmt; UINT bpp; } F[] = {
        { "RGBA8", 28, 4 }, { "BGRA8", 87, 4 }, { "A8", 65, 1 }, { "R8", 61, 1 }, { "RG8", 49, 2 }, { "R16", 56, 2 } };
    static const UINT S[][2] = { { 256, 256 }, { 1024, 1024 }, { 512, 64 }, { 64, 64 }, { 16, 16 }, { 100, 37 }, { 300, 5 }, { 2048, 2048 }, { 1, 1 } };
    GetDesc1(ad, &d);
    Put("== adapter "); Dec(index); Put(": ");
    for (i = 0; i < 127 && d.Description[i]; i++) { char c[2]; c[0] = (char)(d.Description[i] < 128 ? d.Description[i] : '?'); c[1] = 0; Put(c); }
    Put("\r\n");
    if (d.VendorId == 0x1414) { Put("  Microsoft software adapter, skipped\r\n"); return; }
    hr = D3D11CreateDevice(ad, 0, NULL, 0, want, 3, 7, &dev, &fl, &ctx);
    Put("  D3D11CreateDevice -> "); Hex((unsigned)hr, 8); Put(" level "); Hex((unsigned)fl, 4); Put("\r\n");
    if (FAILED(hr)) return;
    for (i = 0; i < sizeof(F) / sizeof(F[0]); i++)
        for (s = 0; s < sizeof(S) / sizeof(S[0]); s++) One(dev, ctx, F[i].name, F[i].fmt, F[i].bpp, S[s][0], S[s][1]);
    Release(ctx); Release(dev);
}

void __stdcall Entry(void) {
    void *fac = NULL, *ad; HRESULT hr; UINT i;
    gOut = CreateFileA("C:\\lav\\d3dup.txt", 0x40000000, 1, NULL, 2, 0, NULL);
    gSrc = (BYTE *)VirtualAlloc(NULL, 4096u * 4096u * 4u, 0x3000, 4);
    Put("d3dup (arm64)\r\n");
    hr = CreateDXGIFactory1(&IID_Factory1, &fac);
    if (SUCCEEDED(hr) && gSrc) {
        for (i = 0; EnumAdapters1(fac, i, &ad) == S_OK; i++) { TestAdapter(ad, (int)i); Release(ad); }
        Release(fac);
    }
    Put("done\r\n"); CloseHandle(gOut);
    ExitProcess(0);
}
