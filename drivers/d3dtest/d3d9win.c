/*
 * d3d9win.c - a real Direct3D 9 window (what old PC games use), ARM64, no CRT, no SDK headers.
 * Writes C:\lav\d3d9win.txt: the adapter Direct3D 9 picked, device creation, and the frame rate of 12 seconds of
 * Clear + two colour-interpolated triangles (fixed function, pre-transformed vertices) + Present in an 800x600 window.
 * Run it with a "high performance" GPU preference to get the Adreno (see specs2\default_gpu.md).
 */
typedef void *HANDLE; typedef unsigned long DWORD; typedef unsigned int UINT; typedef long HRESULT; typedef int BOOL;
#ifdef _M_IX86      /* 32-bit x86 build: SIZE_T / WPARAM / LPARAM are 32-bit, output files get an _x86 suffix, no 64-bit runtime helpers (no CRT) */
typedef unsigned long SIZE_T;
#define OUT_TXT "C:\\lav\\d3d9win_x86.txt"
#define OUT_RAW "C:\\lav\\d3d9_rt_x86.raw"
#define BANNER  "d3d9win (x86)\r\n"
#else
typedef unsigned long long SIZE_T;
#define OUT_TXT "C:\\lav\\d3d9win.txt"
#define OUT_RAW "C:\\lav\\d3d9_rt.raw"
#define BANNER  "d3d9win (arm64)\r\n"
#endif
typedef long long LONGLONG;
typedef union { LONGLONG QuadPart; } LARGE_INTEGER;
typedef struct { HANDLE hwnd; UINT message; SIZE_T wParam; SIZE_T lParam; DWORD time; long x, y; DWORD priv; } MSG;
#define NULL ((void *)0)
#define FAILED(hr) ((HRESULT)(hr) < 0)
#define SUCCEEDED(hr) ((HRESULT)(hr) >= 0)
__declspec(dllimport) HANDLE __stdcall CreateFileA(const char *, DWORD, DWORD, void *, DWORD, DWORD, HANDLE);
__declspec(dllimport) BOOL __stdcall WriteFile(HANDLE, const void *, DWORD, DWORD *, void *);
__declspec(dllimport) BOOL __stdcall FlushFileBuffers(HANDLE);
__declspec(dllimport) BOOL __stdcall CloseHandle(HANDLE);
__declspec(dllimport) void __stdcall ExitProcess(UINT);
__declspec(dllimport) BOOL __stdcall QueryPerformanceCounter(LARGE_INTEGER *);
__declspec(dllimport) BOOL __stdcall QueryPerformanceFrequency(LARGE_INTEGER *);
__declspec(dllimport) HANDLE __stdcall CreateWindowExA(DWORD, const char *, const char *, DWORD, int, int, int, int, HANDLE, HANDLE, HANDLE, void *);
__declspec(dllimport) BOOL __stdcall ShowWindow(HANDLE, int);
__declspec(dllimport) BOOL __stdcall PeekMessageA(MSG *, HANDLE, UINT, UINT, UINT);
__declspec(dllimport) SIZE_T __stdcall DispatchMessageA(const MSG *);
__declspec(dllimport) BOOL __stdcall DestroyWindow(HANDLE);
__declspec(dllimport) void *__stdcall Direct3DCreate9(UINT);
typedef struct { char Driver[512]; char Description[512]; char DeviceName[32]; LARGE_INTEGER DriverVersion;
                 DWORD VendorId, DeviceId, SubSysId, Revision; unsigned char Guid[16]; DWORD Whql; } ADAPTER_ID9;
typedef struct { UINT BackBufferWidth, BackBufferHeight; int BackBufferFormat; UINT BackBufferCount; int MultiSampleType; DWORD MultiSampleQuality;
                 int SwapEffect; HANDLE hDeviceWindow; BOOL Windowed; BOOL EnableAutoDepthStencil; int AutoDepthStencilFormat; DWORD Flags;
                 UINT FullScreen_RefreshRateInHz; UINT PresentationInterval; } PRESENT_PARAMS;
typedef struct { float x, y, z, rhw; DWORD color; } VTX;
#define VT(o, n) ((*(void ***)(o))[n])
#define Release(o)                    ((unsigned long (__stdcall *)(void *))VT(o, 2))(o)
#define GetAdapterCount(d)            ((UINT (__stdcall *)(void *))VT(d, 4))(d)
#define GetAdapterIdentifier(d, a, i) ((HRESULT (__stdcall *)(void *, UINT, DWORD, ADAPTER_ID9 *))VT(d, 5))(d, a, 0, i)
#define CreateDevice(d, hw, fl, pp, o) ((HRESULT (__stdcall *)(void *, UINT, int, HANDLE, DWORD, PRESENT_PARAMS *, void **))VT(d, 16))(d, 0, 1, hw, fl, pp, o)
#define Present(v)                    ((HRESULT (__stdcall *)(void *, void *, void *, HANDLE, void *))VT(v, 17))(v, NULL, NULL, NULL, NULL)
#define BeginScene(v)                 ((HRESULT (__stdcall *)(void *))VT(v, 41))(v)
#define EndScene(v)                   ((HRESULT (__stdcall *)(void *))VT(v, 42))(v)
#define Clear(v, c)                   ((HRESULT (__stdcall *)(void *, DWORD, void *, DWORD, DWORD, float, DWORD))VT(v, 43))(v, 0, NULL, 1, c, 1.0f, 0)
#define DrawPrimitiveUP(v, n, p)      ((HRESULT (__stdcall *)(void *, int, UINT, const void *, UINT))VT(v, 83))(v, 4, n, p, sizeof(VTX))
typedef struct { int Pitch; void *pBits; } LOCKED_RECT;
#define GetRenderTargetData(v, rt, dst) ((HRESULT (__stdcall *)(void *, void *, void *))VT(v, 32))(v, rt, dst)
#define CreateOffscreen(v, w, h, pp)  ((HRESULT (__stdcall *)(void *, UINT, UINT, int, int, void **, HANDLE *))VT(v, 36))(v, w, h, 22, 2, pp, NULL)
#define GetRenderTarget(v, pp)        ((HRESULT (__stdcall *)(void *, DWORD, void **))VT(v, 38))(v, 0, pp)
#define LockRect(s, lr)               ((HRESULT (__stdcall *)(void *, LOCKED_RECT *, void *, DWORD))VT(s, 13))(s, lr, NULL, 0x10)
#define UnlockRect(s)                 ((HRESULT (__stdcall *)(void *))VT(s, 14))(s)
#define SetFVF(v, f)                  ((HRESULT (__stdcall *)(void *, DWORD))VT(v, 89))(v, f)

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
static ADAPTER_ID9 gId;

void __stdcall Entry(void) {
    void *d3d, *dev = NULL; HANDLE wnd; PRESENT_PARAMS pp; HRESULT hr; char *z; UINT i, n; MSG msg; LARGE_INTEGER f, t0, t1; unsigned long long frames = 0, bad = 0;
    gOut = CreateFileA(OUT_TXT, 0x40000000, 1, NULL, 2, 0, NULL);
    Put(BANNER);
    d3d = Direct3DCreate9(32);
    if (!d3d) { Put("Direct3DCreate9 failed\r\n"); goto end; }
    n = GetAdapterCount(d3d); Put("adapters: "); Dec(n); Put("\r\n");
    for (i = 0; i < n; i++) if (SUCCEEDED(GetAdapterIdentifier(d3d, i, &gId))) {
        Put("  ["); Dec(i); Put("] "); Put(gId.Description); Put(" | driver "); Put(gId.Driver); Put(" | vendor "); Hex(gId.VendorId, 4); Put(" device "); Hex(gId.DeviceId, 4); Put("\r\n");
    }
    wnd = CreateWindowExA(0x8 /* topmost */, "STATIC", "Adreno 512 - Direct3D 9", 0x10CF0000 /* overlapped window, visible */, 200, 100, 816, 639, NULL, NULL, NULL, NULL);
    if (!wnd) { Put("CreateWindow failed\r\n"); goto end; }
    ShowWindow(wnd, 5);
    for (z = (char *)&pp, i = 0; i < sizeof(pp); i++) z[i] = 0;
    pp.BackBufferWidth = 800; pp.BackBufferHeight = 600; pp.BackBufferCount = 1; pp.SwapEffect = 1; pp.hDeviceWindow = wnd; pp.Windowed = 1;
    pp.PresentationInterval = 0x80000000;                                  /* immediate: measure the GPU, not vsync */
    hr = CreateDevice(d3d, wnd, 0x40 /* hardware vertex processing */, &pp, &dev);
    Put("CreateDevice(HAL, hardware VP) -> "); Hex((unsigned)hr, 8); Put("\r\n");
    if (FAILED(hr)) { hr = CreateDevice(d3d, wnd, 0x20, &pp, &dev); Put("CreateDevice(HAL, software VP) -> "); Hex((unsigned)hr, 8); Put("\r\n"); }
    if (FAILED(hr)) goto end;
    SetFVF(dev, 0x44);                                                     /* D3DFVF_XYZRHW | D3DFVF_DIFFUSE */
    QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
    do {
        VTX v[6]; float s = (float)U64MOD(frames, 400) + 100.0f; DWORD k = (DWORD)(frames & 255);
        while (PeekMessageA(&msg, NULL, 0, 0, 1)) DispatchMessageA(&msg);
        v[0].x = 400; v[0].y = 40;  v[0].color = 0xffff0000; v[1].x = 760; v[1].y = 560; v[1].color = 0xff00ff00; v[2].x = 40; v[2].y = 560; v[2].color = 0xff0000ff;
        v[3].x = s; v[3].y = 60; v[3].color = 0xffffffff; v[4].x = s + 120; v[4].y = 180; v[4].color = 0xffffff00; v[5].x = s - 120; v[5].y = 180; v[5].color = 0xff00ffff;
        for (i = 0; i < 6; i++) { v[i].z = 0.5f; v[i].rhw = 1.0f; }
        if (FAILED(Clear(dev, 0xff000000 | (k << 16) | 0x2040))) bad++;
        if (SUCCEEDED(BeginScene(dev))) { if (FAILED(DrawPrimitiveUP(dev, 2, v))) bad++; EndScene(dev); } else bad++;
        hr = Present(dev); if (FAILED(hr)) bad++;
        frames++;
        QueryPerformanceCounter(&t1);
    } while ((t1.QuadPart - t0.QuadPart) < 5 * f.QuadPart);
    Put("frames in 5 s: "); Dec(frames); Put(" = "); Dec(U64DIV(frames, 5)); Put(" fps (800x600, no vsync), failed calls "); Dec(bad); Put(", last Present "); Hex((unsigned)hr, 8); Put("\r\n");
    {   /* one static frame read back from the back buffer BEFORE Present: is the rendered frame itself right? */
        void *rt = NULL, *sys = NULL; LOCKED_RECT lr; VTX v[3]; HANDLE raw; DWORD wr; UINT x, y; unsigned long long badclear = 0, badblocks = 0, blocks = 0;
        v[0].x = 400; v[0].y = 40; v[0].color = 0xffff0000; v[1].x = 760; v[1].y = 560; v[1].color = 0xff00ff00; v[2].x = 40; v[2].y = 560; v[2].color = 0xff0000ff;
        for (i = 0; i < 3; i++) { v[i].z = 0.5f; v[i].rhw = 1.0f; }
        Clear(dev, 0xff472040);
        if (SUCCEEDED(BeginScene(dev))) { DrawPrimitiveUP(dev, 1, v); EndScene(dev); }
        hr = GetRenderTarget(dev, &rt); if (SUCCEEDED(hr)) hr = CreateOffscreen(dev, 800, 600, &sys);
        if (SUCCEEDED(hr)) hr = GetRenderTargetData(dev, rt, sys);
        Put("GetRenderTargetData -> "); Hex((unsigned)hr, 8); Put("\r\n");
        if (SUCCEEDED(hr) && SUCCEEDED(LockRect(sys, &lr))) {
            raw = CreateFileA(OUT_RAW, 0x40000000, 1, NULL, 2, 0, NULL);
            for (y = 0; y < 600; y++) WriteFile(raw, (char *)lr.pBits + (SIZE_T)y * lr.Pitch, 3200, &wr, NULL);
            CloseHandle(raw);
            for (y = 0; y < 36; y += 4) for (x = 0; x < 800; x += 16) {          /* rows 0..35 are above every triangle: pure clear colour */
                UINT xx, yy, bad = 0;
                for (yy = 0; yy < 4; yy++) for (xx = 0; xx < 16; xx++) if ((((DWORD *)((char *)lr.pBits + (SIZE_T)(y + yy) * lr.Pitch))[x + xx] & 0xffffff) != 0x472040) bad++;
                blocks++; badclear += bad; if (bad) badblocks++;
            }
            UnlockRect(sys);
            Put("back buffer rows 0..35 (clear colour 472040): wrong pixels "); Dec(badclear); Put(" of 28800, wrong 16x4 blocks "); Dec(badblocks); Put(" of "); Dec(blocks);
            Put(", pitch "); Dec((unsigned)lr.Pitch); Put("\r\n");
        }
        Present(dev);
        { LARGE_INTEGER a0, a1; QueryPerformanceCounter(&a0); do { while (PeekMessageA(&msg, NULL, 0, 0, 1)) DispatchMessageA(&msg); QueryPerformanceCounter(&a1); } while ((a1.QuadPart - a0.QuadPart) < 6 * f.QuadPart); }
        if (sys) Release(sys); if (rt) Release(rt);
    }
    Release(dev); DestroyWindow(wnd);
end:
    if (d3d) Release(d3d);
    Put("done\r\n"); CloseHandle(gOut);
    ExitProcess(0);
}
