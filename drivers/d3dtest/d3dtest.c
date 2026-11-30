/*
 * d3dtest.c - does Direct3D 11 work on the Adreno adapter?  (ARM64, no CRT, no SDK headers)
 * Writes C:\lav\d3dtest.txt. For every DXGI adapter: description, then D3D11CreateDevice on it; on a
 * hardware one: clear a 256x256 render target, read the pixel back through a staging texture, time
 * 200 clear+readback rounds. COM methods are called through vtable slots (d3d11.h / dxgi.h order).
 */
typedef void *HANDLE; typedef unsigned long DWORD; typedef unsigned int UINT; typedef long HRESULT; typedef int BOOL;
typedef unsigned short WCHAR; typedef unsigned long long SIZE_T; typedef long long LONGLONG;
typedef struct { unsigned long a; unsigned short b, c; unsigned char d[8]; } GUID;
typedef union { LONGLONG QuadPart; } LARGE_INTEGER;
#define NULL ((void *)0)
#define S_OK 0
#define E_INVALIDARG ((HRESULT)0x80070057L)
#define FAILED(hr) ((HRESULT)(hr) < 0)
#define SUCCEEDED(hr) ((HRESULT)(hr) >= 0)
__declspec(dllimport) HANDLE __stdcall CreateFileA(const char *, DWORD, DWORD, void *, DWORD, DWORD, HANDLE);
__declspec(dllimport) BOOL __stdcall WriteFile(HANDLE, const void *, DWORD, DWORD *, void *);
__declspec(dllimport) BOOL __stdcall FlushFileBuffers(HANDLE);
__declspec(dllimport) BOOL __stdcall CloseHandle(HANDLE);
__declspec(dllimport) void __stdcall ExitProcess(UINT);
__declspec(dllimport) BOOL __stdcall QueryPerformanceCounter(LARGE_INTEGER *);
__declspec(dllimport) BOOL __stdcall QueryPerformanceFrequency(LARGE_INTEGER *);
__declspec(dllimport) HRESULT __stdcall CreateDXGIFactory1(const GUID *, void **);
__declspec(dllimport) HRESULT __stdcall D3D12CreateDevice(void *, int, const GUID *, void **);
__declspec(dllimport) HRESULT __stdcall D3D11CreateDevice(void *, int, void *, UINT, const int *, UINT, UINT, void **, int *, void **);
typedef struct { WCHAR Description[128]; UINT VendorId, DeviceId, SubSysId, Revision;
                 SIZE_T DedicatedVideoMemory, DedicatedSystemMemory, SharedSystemMemory; struct { DWORD lo; long hi; } Luid; UINT Flags; } ADAPTER_DESC1;
typedef struct { UINT Width, Height, MipLevels, ArraySize; int Format; struct { UINT Count, Quality; } SampleDesc;
                 int Usage; UINT BindFlags, CPUAccessFlags, MiscFlags; } TEX2D_DESC;
typedef struct { void *pData; UINT RowPitch, DepthPitch; } MAPPED;
#define VT(o, n) ((*(void ***)(o))[n])
#define Release(o)                 ((unsigned long (__stdcall *)(void *))VT(o, 2))(o)
#define EnumAdapters1(f, i, pp)    ((HRESULT (__stdcall *)(void *, UINT, void **))VT(f, 12))(f, i, pp)
#define GetDesc1(a, d)             ((HRESULT (__stdcall *)(void *, ADAPTER_DESC1 *))VT(a, 10))(a, d)
#define CreateTexture2D(d, t, pp)  ((HRESULT (__stdcall *)(void *, const TEX2D_DESC *, void *, void **))VT(d, 5))(d, t, NULL, pp)
#define CreateRTV(d, r, pp)        ((HRESULT (__stdcall *)(void *, void *, void *, void **))VT(d, 9))(d, r, NULL, pp)
#define RemovedReason(d)           ((HRESULT (__stdcall *)(void *))VT(d, 39))(d)
#define CtxMap(c, r, m)            ((HRESULT (__stdcall *)(void *, void *, UINT, int, UINT, MAPPED *))VT(c, 14))(c, r, 0, 1, 0, m)
#define CtxUnmap(c, r)             ((void (__stdcall *)(void *, void *, UINT))VT(c, 15))(c, r, 0)
#define CtxCopy(c, dst, src)       ((void (__stdcall *)(void *, void *, void *))VT(c, 47))(c, dst, src)
#define CtxClear(c, v, col)        ((void (__stdcall *)(void *, void *, const float *))VT(c, 50))(c, v, col)

static HANDLE gOut;
static void Put(const char *s) { DWORD n = 0, w; while (s[n]) n++; WriteFile(gOut, s, n, &w, NULL); FlushFileBuffers(gOut); }
static void Hex(unsigned long long v, int digits) {
    char b[20]; int i; for (i = 0; i < digits; i++) { int d = (int)((v >> (4 * (digits - 1 - i))) & 15); b[i] = (char)(d < 10 ? '0' + d : 'a' + d - 10); }
    b[digits] = 0; Put(b);
}
static void Dec(unsigned long long v) { char b[24]; int i = 23; b[i] = 0; do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v); Put(b + i); }
static void Hr(const char *what, HRESULT hr) { Put(what); Put(" -> "); Hex((unsigned)hr, 8); Put("\r\n"); }

static const GUID IID_Factory1 = { 0x770aae78, 0xf26f, 0x4dba, { 0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87 } };

static const GUID IID_D3D12Device = { 0x189819f1, 0x1db6, 0x4b57, { 0xbe, 0x54, 0x18, 0x21, 0x33, 0x9b, 0x85, 0xf7 } };
static void TestAdapter(void *ad, int index) {
    ADAPTER_DESC1 d; void *dev = NULL, *ctx = NULL; int fl = 0; HRESULT hr; int i;
    static const int want[] = { 0xb100, 0xb000, 0xa100, 0xa000, 0x9300, 0x9100 };
    GetDesc1(ad, &d);
    Put("== adapter "); Dec(index); Put(": ");
    for (i = 0; i < 127 && d.Description[i]; i++) { char c[2]; c[0] = (char)(d.Description[i] < 128 ? d.Description[i] : '?'); c[1] = 0; Put(c); }
    Put("\r\n   vendor "); Hex(d.VendorId, 4); Put(" device "); Hex(d.DeviceId, 4); Put(" flags "); Hex(d.Flags, 2);
    Put(" dedicated "); Dec(d.DedicatedVideoMemory >> 20); Put(" MB shared "); Dec(d.SharedSystemMemory >> 20); Put(" MB\r\n");
    if (d.Flags & 2) { Put("   software adapter, skipped\r\n"); return; }
    {   /* D3D12 first: only device creation (feature level 11_0), the object is released at once */
        void *d12 = NULL;
        Put("   D3D12CreateDevice...");
        hr = D3D12CreateDevice(ad, 0xb000, &IID_D3D12Device, &d12); Hr("", hr);
        if (SUCCEEDED(hr) && d12) Release(d12);
    }
    Put("   D3D11CreateDevice...\r\n");
    hr = D3D11CreateDevice(ad, 0, NULL, 0, want, 6, 7, &dev, &fl, &ctx);
    if (hr == E_INVALIDARG) hr = D3D11CreateDevice(ad, 0, NULL, 0, want + 1, 5, 7, &dev, &fl, &ctx);
    Hr("   D3D11CreateDevice", hr);
    if (FAILED(hr)) return;
    Put("   feature level "); Hex((unsigned)fl, 4); Put("\r\n");
    {
        TEX2D_DESC td; void *rt = NULL, *st = NULL, *rtv = NULL; char *z;
        MAPPED m; float red[4]; LARGE_INTEGER f, t0, t1;
        red[0] = 1.0f; red[1] = 0.25f; red[2] = 0.5f; red[3] = 1.0f;
        for (z = (char *)&td, i = 0; i < (int)sizeof(td); i++) z[i] = 0;
        td.Width = 256; td.Height = 256; td.MipLevels = 1; td.ArraySize = 1; td.Format = 28;   /* R8G8B8A8_UNORM */
        td.SampleDesc.Count = 1; td.Usage = 0; td.BindFlags = 0x20;                             /* DEFAULT, RENDER_TARGET */
        hr = CreateTexture2D(dev, &td, &rt); Hr("   CreateTexture2D(render target)", hr);
        if (FAILED(hr)) goto done;
        hr = CreateRTV(dev, rt, &rtv); Hr("   CreateRenderTargetView", hr);
        if (FAILED(hr)) goto done;
        td.Usage = 3; td.BindFlags = 0; td.CPUAccessFlags = 0x20000;                            /* STAGING, CPU read */
        hr = CreateTexture2D(dev, &td, &st); Hr("   CreateTexture2D(staging)", hr);
        if (FAILED(hr)) goto done;
        Put("   clear + copy + map...\r\n");
        CtxClear(ctx, rtv, red);
        CtxCopy(ctx, st, rt);
        hr = CtxMap(ctx, st, &m); Hr("   Map", hr);
        if (SUCCEEDED(hr)) {
            Put("   pixel[0] = "); Hex(*(unsigned *)m.pData, 8); Put(" (expected ff8040ff)\r\n");
            CtxUnmap(ctx, st);
        }
        hr = RemovedReason(dev); Hr("   GetDeviceRemovedReason", hr);
        QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
        for (i = 0; i < 200; i++) {
            red[0] = (float)(i & 255) / 255.0f;
            CtxClear(ctx, rtv, red);
            CtxCopy(ctx, st, rt);
            if (SUCCEEDED(CtxMap(ctx, st, &m))) CtxUnmap(ctx, st);
        }
        QueryPerformanceCounter(&t1);
        Put("   200 rounds of clear+readback: "); Dec((unsigned long long)((t1.QuadPart - t0.QuadPart) * 1000 / f.QuadPart)); Put(" ms\r\n");
        hr = RemovedReason(dev); Hr("   GetDeviceRemovedReason", hr);
        {   /* 15 s of 1024x1024 rounds: something for the debugger to look at (GPU registers) and a rate to compare */
            void *rt2 = NULL, *st2 = NULL, *rtv2 = NULL; unsigned long long n = 0; unsigned first = 0;
            td.Width = 1024; td.Height = 1024; td.Usage = 0; td.BindFlags = 0x20; td.CPUAccessFlags = 0;
            if (SUCCEEDED(CreateTexture2D(dev, &td, &rt2)) && SUCCEEDED(CreateRTV(dev, rt2, &rtv2))) {
                td.Usage = 3; td.BindFlags = 0; td.CPUAccessFlags = 0x20000;
                if (SUCCEEDED(CreateTexture2D(dev, &td, &st2))) {
                    Put("   15 s load, 1024x1024...\r\n");
                    QueryPerformanceCounter(&t0);
                    do {
                        red[1] = (float)(n & 255) / 255.0f;
                        CtxClear(ctx, rtv2, red);
                        CtxCopy(ctx, st2, rt2);
                        if (SUCCEEDED(CtxMap(ctx, st2, &m))) { first = ((unsigned *)m.pData)[1024 * 512 + 512]; CtxUnmap(ctx, st2); }
                        n++;
                        QueryPerformanceCounter(&t1);
                    } while ((t1.QuadPart - t0.QuadPart) < 15 * f.QuadPart);
                    Put("   rounds: "); Dec(n); Put(", last centre pixel "); Hex(first, 8); Put("\r\n");
                    hr = RemovedReason(dev); Hr("   GetDeviceRemovedReason", hr);
                }
            }
            if (rtv2) Release(rtv2);
            if (st2) Release(st2);
            if (rt2) Release(rt2);
        }
done:
        if (rtv) Release(rtv);
        if (st) Release(st);
        if (rt) Release(rt);
    }
    Release(ctx); Release(dev);
}

void __stdcall Entry(void) {
    void *fac = NULL, *ad; HRESULT hr; UINT i;
    gOut = CreateFileA("C:\\lav\\d3dtest.txt", 0x40000000, 1, NULL, 2, 0, NULL);
    Put("d3dtest (arm64)\r\n");
    hr = CreateDXGIFactory1(&IID_Factory1, &fac); Hr("CreateDXGIFactory1", hr);
    if (SUCCEEDED(hr)) {
        for (i = 0; EnumAdapters1(fac, i, &ad) == S_OK; i++) { TestAdapter(ad, (int)i); Release(ad); }
        Release(fac);
    }
    Put("done\r\n"); CloseHandle(gOut);
    ExitProcess(0);
}
