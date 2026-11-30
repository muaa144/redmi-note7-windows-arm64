/*++

LavTouch - touchscreen for Windows 10 ARM64 on the Xiaomi Redmi Note 7 (lavender, SDM660).

  Novatek NT36672A (TDDI) on BLSP1 QUP1 I2C, read by polling. The driver has no Qualcomm bus
  drivers to lean on, so it switches on the GCC clocks, muxes the TLMM pins and drives the QUP
  I2C controller (qcom,i2c-qup-v2.2.1, FIFO mode, V2 tags) itself - see qupi2c.c.

  Touches are handed to Windows through the inbox Virtual HID Framework (vhf.sys) as an
  absolute pointing device: finger down = left button down at that spot, move = drag,
  finger up = button up. (A full multi-touch digitizer collection is a later step.)

  Device: ACPI\LAVT0001 (Mu-Silicium DSDT, no resources).
--*/

//
// 0.2.x: plain WDM (PnP plumbing in wdm.c.inc); VHF works with WDM function drivers too. The KMDF
// version is kept as lavtouch_kmdf.c.bak.
// Why 0.1.x never loaded (CM_PROB_DRIVER_FAILED_LOAD, 0xC0000018 STATUS_CONFLICTING_ADDRESSES,
// DriverEntry never ran): lld-link sets IMAGE_DLLCHARACTERISTICS_TERMINAL_SERVER_AWARE (0x8000)
// by default, and nt!MiObtainSectionForDriver treats that bit on a NATIVE image as "session-space
// driver" and refuses a normal load. Fixed with /TSAWARE:NO in the build scripts. LavSDHC had the
// same bit but is loaded by winload (boot start), which does not look at it.
//
#include <ntddk.h>
#include <vhf.h>
#include <batclass.h>
#include "qupi2c.h"
#include "spmi.h"

#ifndef LAV_DRAW_BEACONS
#define LAV_DRAW_BEACONS 0
#endif
#define SCREEN_W   1080
#define SCREEN_H   2340
#define POLL_MS    10

//
// HID report descriptor: one absolute pointer with 2 buttons, X/Y 0..32767 (report id 1).
//
static const UCHAR gReportDescriptor[] = {
    0x05, 0x01,             // Usage Page (Generic Desktop)
    0x09, 0x02,             // Usage (Mouse)
    0xA1, 0x01,             // Collection (Application)
    0x85, 0x01,             //   Report ID (1)
    0x09, 0x01,             //   Usage (Pointer)
    0xA1, 0x00,             //   Collection (Physical)
    0x05, 0x09,             //     Usage Page (Button)
    0x19, 0x01,             //     Usage Minimum (1)
    0x29, 0x02,             //     Usage Maximum (2)
    0x15, 0x00,             //     Logical Minimum (0)
    0x25, 0x01,             //     Logical Maximum (1)
    0x95, 0x02,             //     Report Count (2)
    0x75, 0x01,             //     Report Size (1)
    0x81, 0x02,             //     Input (Data, Var, Abs)
    0x95, 0x01,             //     Report Count (1)
    0x75, 0x06,             //     Report Size (6)
    0x81, 0x03,             //     Input (Const)
    0x05, 0x01,             //     Usage Page (Generic Desktop)
    0x09, 0x30,             //     Usage (X)
    0x09, 0x31,             //     Usage (Y)
    0x16, 0x00, 0x00,       //     Logical Minimum (0)
    0x26, 0xFF, 0x7F,       //     Logical Maximum (32767)
    0x75, 0x10,             //     Report Size (16)
    0x95, 0x02,             //     Report Count (2)
    0x81, 0x02,             //     Input (Data, Var, Abs)
    0xC0,                   //   End Collection
    0xC0,                   // End Collection
    // 0.3.0: keyboard (report id 2) - only used by the remote-control mailbox below
    0x05, 0x01,             // Usage Page (Generic Desktop)
    0x09, 0x06,             // Usage (Keyboard)
    0xA1, 0x01,             // Collection (Application)
    0x85, 0x02,             //   Report ID (2)
    0x05, 0x07,             //   Usage Page (Keyboard)
    0x19, 0xE0,             //   Usage Minimum (LeftControl)
    0x29, 0xE7,             //   Usage Maximum (Right GUI)
    0x15, 0x00,             //   Logical Minimum (0)
    0x25, 0x01,             //   Logical Maximum (1)
    0x75, 0x01,             //   Report Size (1)
    0x95, 0x08,             //   Report Count (8)
    0x81, 0x02,             //   Input (Data, Var, Abs)   modifiers
    0x95, 0x01,             //   Report Count (1)
    0x75, 0x08,             //   Report Size (8)
    0x81, 0x01,             //   Input (Const)            reserved
    0x95, 0x06,             //   Report Count (6)
    0x75, 0x08,             //   Report Size (8)
    0x15, 0x00,             //   Logical Minimum (0)
    0x26, 0xFF, 0x00,       //   Logical Maximum (255)
    0x05, 0x07,             //   Usage Page (Keyboard)
    0x19, 0x00,             //   Usage Minimum (0)
    0x29, 0xFF,             //   Usage Maximum (255)
    0x81, 0x00,             //   Input (Data, Array)
    0xC0,                   // End Collection
    // 0.4.0: system control (report id 3) - the hardware power key (PM660 PON KPDPWR, read over SPMI)
    0x05, 0x01,             // Usage Page (Generic Desktop)
    0x09, 0x80,             // Usage (System Control)
    0xA1, 0x01,             // Collection (Application)
    0x85, 0x03,             //   Report ID (3)
    0x19, 0x81,             //   Usage Minimum (System Power Down)
    0x29, 0x83,             //   Usage Maximum (System Wake Up)
    0x15, 0x00,             //   Logical Minimum (0)
    0x25, 0x01,             //   Logical Maximum (1)
    0x75, 0x01,             //   Report Size (1)
    0x95, 0x03,             //   Report Count (3)
    0x81, 0x02,             //   Input (Data, Var, Abs)
    0x95, 0x05,             //   Report Count (5)
    0x81, 0x03,             //   Input (Const)
    0xC0                    // End Collection
};

//
// Remote control (0.3.0). The host kernel debugger writes a command into gRemote (ed/eb at
// lavtouch+RVA, RVA from the link map) and bumps Seq last; the poll thread replays it as HID
// input. See windows\kd_input.ps1.
//   Op 1 click  2 double click  3 right click  4 move  5 drag A0,A1 -> A2,A3
//      6 keys: Count pairs (modifier bits, HID usage) in Keys[], each pressed and released
//
typedef struct _LAV_REMOTE {
    ULONG Magic;            // +0x00 'LAVR'
    volatile ULONG Seq;     // +0x04 written by the host, last
    volatile ULONG Done;    // +0x08 Seq of the last command the driver finished
    ULONG Op;               // +0x0C
    ULONG A[4];             // +0x10
    ULONG Count;            // +0x20
    UCHAR Keys[512];        // +0x24  key pairs, or the NUL-terminated NT path for Op 7/8
    ULONG Result;           // +0x224 NTSTATUS of Op 7/8
    ULONG Len;              // +0x228 bytes written / read
    ULONG Pad;              // +0x22C
    PUCHAR Buf;             // +0x230 transfer buffer (host: .readmem / .writemem)
    ULONG BufSize;          // +0x238
    ULONG Pad2;             // +0x23C
    LONGLONG FileSize;      // +0x240 Op 8: size of the file
} LAV_REMOTE;
//   Op 7 write A[0] bytes from Buf to the file at offset A[1] (offset 0 = create / truncate)
//   Op 8 read up to A[0] bytes at offset A[1] into Buf
#define LAV_XFER_SIZE 0x400000
volatile LAV_REMOTE gRemote = { 0x5256414C };

#pragma pack(push, 1)
typedef struct _KEY_REPORT {
    UCHAR ReportId;
    UCHAR Mods;
    UCHAR Reserved;
    UCHAR Keys[6];
} KEY_REPORT;
#pragma pack(pop)

#pragma pack(push, 1)
typedef struct _POINTER_REPORT {
    UCHAR  ReportId;
    UCHAR  Buttons;
    USHORT X;
    USHORT Y;
} POINTER_REPORT;
#pragma pack(pop)

//
// 0.4.0 battery: PM660 fuel gauge + charger registers (offsets and scaling from the Xiaomi kernel,
// qpnp-fg-gen3.c / fg-reg.h / smb-reg.h), read by the polling thread and cached here; the battery
// class callbacks (battc.sys) only return the cache. Checked by hand over kd first: SOC raw 0x9b
// = 61 %, 3.852 V, 32 C, USB plugged, charger status 7.
//
#define LAV_BATT_TAG        1
#define LAV_BATT_FULL_MWH   15400       // 4000 mAh x 3.85 V nominal (Redmi Note 7)
typedef struct _LAV_BATT {
    BOOLEAN Valid;
    BOOLEAN Online;                     // USB input present
    ULONG   Percent;                    // 0..100
    ULONG   MilliVolt;
    LONG    MilliAmp;                   // > 0 = discharging (fuel gauge convention)
    ULONG   ChargerStatus;              // 0 trickle 1 pre 2 fast 3 full-on 4 taper 5 done 6 inhibit 7 disabled
    ULONG   DeciKelvin;
    ULONG   Reads, Errors;
} LAV_BATT;
volatile LAV_BATT gBatt;

typedef struct _DEVICE_CONTEXT {
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT Lower;
    PDEVICE_OBJECT Pdo;
    PVOID       BattClass;
    BOOLEAN     PwrDown;
    VHFHANDLE   Vhf;
    PKTHREAD    Thread;
    volatile LONG Stop;
    BOOLEAN     I2cReady;
    BOOLEAN     Started;
} DEVICE_CONTEXT, *PDEVICE_CONTEXT;

DRIVER_INITIALIZE DriverEntry;
DRIVER_ADD_DEVICE LavAddDevice;
DRIVER_UNLOAD LavUnload;
DRIVER_DISPATCH LavPnp;
DRIVER_DISPATCH LavPower;
DRIVER_DISPATCH LavPass;
DRIVER_DISPATCH LavCreateClose;
DRIVER_DISPATCH LavIoctl;

//
// Debug beacons: a row of 40x40 squares at the bottom-left of the framebuffer (0x9D400000,
// 1080x2340 ARGB, same mapping LavSDHC uses). 0 DriverEntry, 1 DeviceAdd, 2 VhfCreate, 3 VhfStart,
// 4 D0Entry/thread, 5 QupInit, 6 NvtInit, 7 heartbeat (alternates per I2C read), 8 touch sent.
//
#define B_WHITE  0xFFFFFFFF
#define B_GREEN  0xFF00FF00
#define B_RED    0xFFFF0000
#define B_YELLOW 0xFFFFFF00
#define B_BLUE   0xFF0060FF
#define B_CYAN   0xFF00FFFF
#define B_MAG    0xFFFF00FF
static volatile ULONG *gFb;

//
// 0.1.3: every beacon also goes to the kernel debugger (host kd log), readable without the screen
//
//
// 0.5.0 black box: every log line also goes to C:\lav\blackbox.log (time, uptime, text), so a
// freeze or a hard power-off can be analysed afterwards from the TWRP dump even when no debugger
// was attached. Important lines (LAVBB: start/stop, battery and USB changes, power key, charging,
// a heartbeat every ~30 s) are written through to the disk BEFORE they are sent to the debugger:
// if the debugger transport is what blocks, the last line in the file shows it. Ordinary lines
// (LAVLOG) are collected in memory and written with the next important line or every ~2.5 s.
//
#include <ntstrsafe.h>
#include <stdarg.h>
#define LAVLOG(...) LavLog(FALSE, __VA_ARGS__)
#define LAVBB(...)  LavLog(TRUE, __VA_ARGS__)
#define LAV_BB_MAX  (2 * 1024 * 1024)

static KMUTEX  gLogLock;
static BOOLEAN gLogInit;
static CHAR    gLogPend[8192];
static ULONG   gLogPendLen;
static HANDLE  gLogFile;

static VOID
LavLogFlushLocked(VOID)
{
    IO_STATUS_BLOCK Io;
    NTSTATUS St;

    if (gLogPendLen == 0 || KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return;
    }
    if (gLogFile == NULL) {
        UNICODE_STRING U = RTL_CONSTANT_STRING(L"\\??\\C:\\lav\\blackbox.log");
        OBJECT_ATTRIBUTES Oa;
        FILE_STANDARD_INFORMATION Fi;
        ULONG Pass;
        InitializeObjectAttributes(&Oa, &U, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
        for (Pass = 0; Pass < 2 && gLogFile == NULL; Pass++) {     // pass 1 = start over when too big
            St = ZwCreateFile(&gLogFile, FILE_APPEND_DATA | SYNCHRONIZE, &Oa, &Io, NULL,
                              FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_DELETE,
                              Pass == 0 ? FILE_OPEN_IF : FILE_OVERWRITE_IF,
                              FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE | FILE_WRITE_THROUGH,
                              NULL, 0);
            if (!NT_SUCCESS(St)) {                         // C: not there yet (early boot): keep collecting
                gLogFile = NULL;
                if (gLogPendLen > sizeof(gLogPend) - 512) {
                    gLogPendLen = 0;
                }
                return;
            }
            if (Pass == 0 && NT_SUCCESS(ZwQueryInformationFile(gLogFile, &Io, &Fi, sizeof(Fi), FileStandardInformation)) &&
                Fi.EndOfFile.QuadPart > LAV_BB_MAX) {
                ZwClose(gLogFile);
                gLogFile = NULL;
            }
        }
        if (gLogFile == NULL) {
            return;
        }
    }
    ZwWriteFile(gLogFile, NULL, NULL, NULL, &Io, gLogPend, gLogPendLen, NULL, NULL);
    gLogPendLen = 0;
}

static VOID
LavLogFlush(VOID)
{
    if (!gLogInit || KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return;
    }
    KeWaitForSingleObject(&gLogLock, Executive, KernelMode, FALSE, NULL);
    LavLogFlushLocked();
    KeReleaseMutex(&gLogLock, FALSE);
}

static VOID
LavLogClose(VOID)
{
    if (!gLogInit || KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return;
    }
    KeWaitForSingleObject(&gLogLock, Executive, KernelMode, FALSE, NULL);
    LavLogFlushLocked();
    if (gLogFile != NULL) {
        ZwClose(gLogFile);
        gLogFile = NULL;
    }
    KeReleaseMutex(&gLogLock, FALSE);
}

static VOID
LavLog(_In_ BOOLEAN Important, _In_z_ const char *Fmt, ...)
{
    CHAR Text[256];
    va_list Args;

    Text[0] = 0;
    va_start(Args, Fmt);
    RtlStringCbVPrintfA(Text, sizeof(Text), Fmt, Args);
    va_end(Args);

    if (gLogInit && KeGetCurrentIrql() == PASSIVE_LEVEL) {
        LARGE_INTEGER Now;
        TIME_FIELDS Tf;
        CHAR Line[320];
        size_t Len = 0;
        KeQuerySystemTime(&Now);
        RtlTimeToTimeFields(&Now, &Tf);
        RtlStringCbPrintfA(Line, sizeof(Line), "%02d-%02d %02d:%02d:%02d up=%lu %s", Tf.Month, Tf.Day, Tf.Hour,
                           Tf.Minute, Tf.Second, (ULONG) (KeQueryInterruptTime() / 10000000ULL), Text);
        RtlStringCbLengthA(Line, sizeof(Line), &Len);
        KeWaitForSingleObject(&gLogLock, Executive, KernelMode, FALSE, NULL);
        if (gLogPendLen + Len > sizeof(gLogPend)) {
            LavLogFlushLocked();
            if (gLogPendLen + Len > sizeof(gLogPend)) {
                gLogPendLen = 0;                           // file not available: drop the oldest text
            }
        }
        RtlCopyMemory(gLogPend + gLogPendLen, Line, Len);
        gLogPendLen += (ULONG) Len;
        if (Important) {
            LavLogFlushLocked();
        }
        KeReleaseMutex(&gLogLock, FALSE);
    }
    DbgPrint("LAVTOUCH: %s", Text);
}

static VOID
LavBeacon(_In_ ULONG Slot, _In_ ULONG Color)
{
    ULONG X, Y, X0 = 20 + Slot * 50, Y0 = 2240;
    static ULONG Last[16];
    if (Slot < 16 && Last[Slot] != Color) {               // log changes only (heartbeat toggles)
        Last[Slot] = Color;
        if (Slot != 7 && Slot != 8) {
            LAVLOG("beacon %lu = %08lx\n", Slot, Color);
        }
    }
    if (gFb == NULL) {
        PHYSICAL_ADDRESS Pa;
        Pa.QuadPart = 0x9D400000ULL;
        gFb = (volatile ULONG *) MmMapIoSpaceEx(Pa, 1080 * 2340 * 4, PAGE_READWRITE | PAGE_NOCACHE);
        if (gFb == NULL) return;
    }
    //
    // 0.6.1: the squares are no longer painted (they sat on top of the desktop, and the same
    // information is in the kd log and in C:\lav\blackbox.log). The framebuffer stays mapped:
    // the host takes its screenshots through gFb (windows\kd_screenshot.ps1).
    //
#if LAV_DRAW_BEACONS
    for (Y = Y0; Y < Y0 + 40; Y++) {
        for (X = X0; X < X0 + 40; X++) {
            gFb[Y * 1080 + X] = Color;
        }
    }
#else
    UNREFERENCED_PARAMETER(X);
    UNREFERENCED_PARAMETER(Y);
    UNREFERENCED_PARAMETER(X0);
    UNREFERENCED_PARAMETER(Y0);
#endif
}

static VOID
LavSleep(_In_ ULONG Ms)
{
    LARGE_INTEGER D;
    D.QuadPart = -(LONGLONG) Ms * 10000;
    KeDelayExecutionThread(KernelMode, FALSE, &D);
}

//
// 0.6.0 display rotation. The panel is 1080x2340 portrait; Windows can turn the desktop (the
// Basic Display driver rotates in software). An absolute HID pointer is not rotated by Windows,
// so the driver follows the orientation Windows stores for the display
//   HKLM\SYSTEM\CurrentControlSet\Control\GraphicsDrivers\Configuration\<monitor set>\00\00
//   "Rotation" = 1 identity, 2 = 90, 3 = 180, 4 = 270
// (re-read every ~2.5 s by the polling thread) and maps panel coordinates to desktop coordinates.
// Transform 1 was measured on the phone: in landscape the desktop's top-left corner is the panel's
// bottom-left one. gXformOverride (mailbox op 9) forces a transform if the guess for 2/4 is wrong.
//
volatile ULONG gDispRot = 1;                // as read from the registry
volatile ULONG gXformOverride = 0xFF;       // 0..3 = forced transform, 0xFF = follow gDispRot

static ULONG
LavXform(VOID)
{
    ULONG O = gXformOverride;
    if (O <= 3) {
        return O;
    }
    switch (gDispRot) {
    case 2:  return 1;
    case 3:  return 2;
    case 4:  return 3;
    default: return 0;
    }
}

// X, Y are DESKTOP coordinates (what a correctly turned screenshot shows)
static VOID
LavSend(_In_ PDEVICE_CONTEXT Ctx, _In_ UCHAR Buttons, _In_ ULONG X, _In_ ULONG Y)
{
    POINTER_REPORT R;
    HID_XFER_PACKET P;
    ULONG W = (LavXform() & 1) ? SCREEN_H : SCREEN_W;
    ULONG H = (LavXform() & 1) ? SCREEN_W : SCREEN_H;
    if (X >= W) X = W - 1;
    if (Y >= H) Y = H - 1;
    R.ReportId = 1;
    R.Buttons = Buttons;
    R.X = (USHORT)((X * 32767) / (W - 1));
    R.Y = (USHORT)((Y * 32767) / (H - 1));
    P.reportBuffer = (PUCHAR) &R;
    P.reportBufferLen = sizeof(R);
    P.reportId = 1;
    if (Ctx->Vhf == NULL) {
        return;
    }
    {
        static ULONG Sent;
        NTSTATUS St = VhfReadReportSubmit(Ctx->Vhf, &P);
        if ((++Sent <= 40) || ((Sent % 200) == 0) || !NT_SUCCESS(St)) {
            LAVLOG("report #%lu btn=%u x=%lu y=%lu -> %08lx\n", Sent, Buttons, X, Y, St);
        }
        LavBeacon(8, NT_SUCCESS(St) ? (Buttons ? B_MAG : B_CYAN) : B_RED);
    }
}

// X, Y are PANEL coordinates (what the touch controller reports)
static VOID
LavSendTouch(_In_ PDEVICE_CONTEXT Ctx, _In_ UCHAR Buttons, _In_ ULONG X, _In_ ULONG Y)
{
    if (X >= SCREEN_W) X = SCREEN_W - 1;
    if (Y >= SCREEN_H) Y = SCREEN_H - 1;
    switch (LavXform()) {
    case 1:  LavSend(Ctx, Buttons, SCREEN_H - 1 - Y, X); break;                 // landscape (measured)
    case 2:  LavSend(Ctx, Buttons, SCREEN_W - 1 - X, SCREEN_H - 1 - Y); break;  // portrait flipped
    case 3:  LavSend(Ctx, Buttons, Y, SCREEN_W - 1 - X); break;                 // landscape flipped
    default: LavSend(Ctx, Buttons, X, Y); break;
    }
}

static VOID
LavReadRotation(VOID)
{
    static const WCHAR Base[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\GraphicsDrivers\\Configuration";
    UNICODE_STRING U;
    OBJECT_ATTRIBUTES Oa;
    HANDLE K = NULL;
    ULONG Index, Len, Best = 0;
    ULONGLONG BestTime = 0;
    BOOLEAN Found = FALSE;

    RtlInitUnicodeString(&U, Base);
    InitializeObjectAttributes(&Oa, &U, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&K, KEY_READ, &Oa))) {
        return;
    }
    for (Index = 0; Index < 8; Index++) {                  // normally exactly one monitor set
        UCHAR Buf[700];
        PKEY_BASIC_INFORMATION Bi = (PKEY_BASIC_INFORMATION) Buf;
        WCHAR Path[340];
        HANDLE K1 = NULL, K2 = NULL;
        ULONGLONG Time = 1;
        UCHAR Vb[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 16];
        PKEY_VALUE_PARTIAL_INFORMATION Pi = (PKEY_VALUE_PARTIAL_INFORMATION) Vb;
        UNICODE_STRING Vn;
        ULONG N;

        if (!NT_SUCCESS(ZwEnumerateKey(K, Index, KeyBasicInformation, Bi, sizeof(Buf), &Len))) {
            break;
        }
        N = Bi->NameLength / sizeof(WCHAR);
        if (N == 0 || N > 320) {
            continue;
        }
        RtlCopyMemory(Path, Bi->Name, Bi->NameLength);
        Path[N] = 0;
        RtlInitUnicodeString(&U, Path);
        InitializeObjectAttributes(&Oa, &U, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, K, NULL);
        if (!NT_SUCCESS(ZwOpenKey(&K1, KEY_READ, &Oa))) {
            continue;
        }
        RtlInitUnicodeString(&Vn, L"Timestamp");
        if (NT_SUCCESS(ZwQueryValueKey(K1, &Vn, KeyValuePartialInformation, Pi, sizeof(Vb), &Len)) && Pi->DataLength == 8) {
            RtlCopyMemory(&Time, Pi->Data, 8);
        }
        RtlInitUnicodeString(&U, L"00\\00");
        InitializeObjectAttributes(&Oa, &U, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, K1, NULL);
        if (NT_SUCCESS(ZwOpenKey(&K2, KEY_READ, &Oa))) {
            RtlInitUnicodeString(&Vn, L"Rotation");
            if (NT_SUCCESS(ZwQueryValueKey(K2, &Vn, KeyValuePartialInformation, Pi, sizeof(Vb), &Len)) &&
                Pi->Type == REG_DWORD && Pi->DataLength == 4) {
                ULONG R;
                RtlCopyMemory(&R, Pi->Data, 4);
                if (R >= 1 && R <= 4 && (!Found || Time > BestTime)) {
                    Found = TRUE;
                    BestTime = Time;
                    Best = R;
                }
            }
            ZwClose(K2);
        }
        ZwClose(K1);
    }
    ZwClose(K);
    if (Found && Best != gDispRot) {
        LAVBB("display rotation %lu -> %lu (transform %lu)\n", gDispRot, Best, (Best == 2) ? 1UL : (Best == 3) ? 2UL : (Best == 4) ? 3UL : 0UL);
        gDispRot = Best;
    }
}

static VOID
LavSendKey(_In_ PDEVICE_CONTEXT Ctx, _In_ UCHAR Mods, _In_ UCHAR Usage)
{
    KEY_REPORT R;
    HID_XFER_PACKET P;
    RtlZeroMemory(&R, sizeof(R));
    R.ReportId = 2;
    R.Mods = Mods;
    R.Keys[0] = Usage;
    P.reportBuffer = (PUCHAR) &R;
    P.reportBufferLen = sizeof(R);
    P.reportId = 2;
    if (Ctx->Vhf != NULL) {
        VhfReadReportSubmit(Ctx->Vhf, &P);
    }
}

//
// Power key: PM660 PON peripheral, INT_RT_STS (sid 0, 0x0810) bit 0 = KPDPWR pressed. Reported as
// HID System Power Down; what Windows does with it is the "power button action" power setting.
//
static VOID
LavPollPowerKey(_In_ PDEVICE_CONTEXT Ctx)
{
    UCHAR V = 0, R[2];
    HID_XFER_PACKET P;
    BOOLEAN Down;

    if (SpmiRead(0, 0x0810, &V, 1) != 0) {
        return;
    }
    Down = (V & 1) != 0;
    if (Down == Ctx->PwrDown) {
        return;
    }
    Ctx->PwrDown = Down;
    LAVBB("power key %s\n", Down ? "down" : "up");
    R[0] = 3;
    R[1] = Down ? 1 : 0;
    P.reportBuffer = R;
    P.reportBufferLen = sizeof(R);
    P.reportId = 3;
    if (Ctx->Vhf != NULL) {
        VhfReadReportSubmit(Ctx->Vhf, &P);
    }
}

//
// 0.4.1 charging. The boot chain leaves the PM660 charger with charging switched off (status 7,
// CHGR_CFG2 0x1051 = 0xC3, CHARGING_ENABLE_CMD 0x1042 = 0), so under Windows the battery only
// drained. Do what the Xiaomi kernel does in smb2_init_hw() + smblib_chg_disable_vote_callback():
// charge enable under software control, active high (clear CFG2 bits 7 and 6), then set the enable
// command bit. Float voltage (0x1070 = 4.395 V), charge current, input current limit and the
// temperature limits are left exactly as the boot chain programmed them; the charger hardware
// keeps doing CC/CV, termination and temperature cut-off by itself.
// Tried by hand first: status 7 -> 3 (full-on charge), battery current +291 mA -> -89 mA.
//
// 0.4.2 charger watchdog. 0.4.1 charged for about two minutes and then the charger switched itself
// off again: the boot chain arms the charger watchdog (WD_CFG 0x1651 = 0x62, timer runs while USB
// is plugged; 0x1653 bit 7 = "bite disables charging"). The Xiaomi kernel pets it from the bark
// interrupt (smblib_wdog_bark_irq_handler: BARK_BITE_WDOG_PET 0x1643 bit 0). Without interrupts
// here the polling thread pets it every ~10 s. The protection stays intact: if Windows hangs, the
// petting stops and the hardware cuts the charge by itself. After a bite the enable command has to
// be toggled 0 -> 1 (writing 1 over 1 did nothing); tried by hand: status 7 -> 3, -138 mA.
//
static VOID
LavEnableCharging(VOID)
{
    static ULONG Calls;
    UCHAR Cfg2 = 0;
    ULONG A, B = 0;

    if ((Calls++ % 12) != 0) {                             // at most one attempt per ~30 s
        return;
    }
    A = SpmiRead(0, 0x1051, &Cfg2, 1);
    if (A == 0 && (Cfg2 & 0xC0) != 0) {
        A = SpmiWrite(0, 0x1051, (UCHAR) (Cfg2 & ~0xC0));
    }
    if (A == 0) {
        SpmiWrite(0, 0x1643, 0x01);                        // pet first, or it bites again at once
        SpmiWrite(0, 0x1042, 0x00);
        B = SpmiWrite(0, 0x1042, 0x01);
    }
    LAVBB("charging enable (call %lu): cfg2 was %02x, write status %lx %lx\n", Calls, Cfg2, A, B);
}

static VOID
LavPollBattery(_In_ PDEVICE_CONTEXT Ctx)
{
    UCHAR Soc = 0, Vi[4] = {0}, Chg = 0, Usb = 0, T[2] = {0};
    ULONG Raw, Percent, Old = gBatt.Percent;
    BOOLEAN OldOnline = gBatt.Online, OldValid = gBatt.Valid;
    ULONG OldChg = gBatt.ChargerStatus;
    LONG I;

    gBatt.Reads++;
    if (SpmiRead(0, 0x4009, &Soc, 1) || SpmiRead(0, 0x41A0, Vi, 4) ||
        SpmiRead(0, 0x1006, &Chg, 1) || SpmiRead(0, 0x1310, &Usb, 1)) {
        gBatt.Errors++;
        return;
    }
    Raw = Soc;                                             // fg_get_msoc(): 0 and 255 are the end points
    Percent = (Raw == 0) ? 0 : (Raw == 255) ? 100 : (((Raw - 1) * 98 + 126) / 253 + 1);
    I = (SHORT) (Vi[2] | (Vi[3] << 8));
    gBatt.Percent = Percent;
    gBatt.MilliVolt = (ULONG) (((ULONGLONG) (Vi[0] | (Vi[1] << 8)) * 122070) / 1000000);
    gBatt.MilliAmp = (LONG) (((LONGLONG) I * 488281) / 1000000);
    gBatt.ChargerStatus = Chg & 7;
    gBatt.Online = (Usb & 0x10) != 0;
    if (SpmiRead(0, 0x4150, T, 2) == 0) {
        gBatt.DeciKelvin = (((ULONG) T[0] | ((ULONG) (T[1] & 7) << 8)) * 25) / 10;   // 0.25 K per LSB
    }
    gBatt.Valid = TRUE;
    if (gBatt.Online) {
        static ULONG Pet;
        if ((Pet++ % 4) == 0) {                            // ~every 10 s (bark timeout is 128 s)
            SpmiWrite(0, 0x1643, 0x01);
        }
        if (gBatt.ChargerStatus == 7) {                    // USB present but charging switched off
            LavEnableCharging();
        }
    }
    if (!OldValid || Old != Percent || OldOnline != gBatt.Online || OldChg != gBatt.ChargerStatus) {
        LAVBB("battery %lu%% %lu mV %ld mA usb=%u chg=%lu temp=%lu.%lu K\n", Percent, gBatt.MilliVolt,
               gBatt.MilliAmp, gBatt.Online, gBatt.ChargerStatus, gBatt.DeciKelvin / 10, gBatt.DeciKelvin % 10);
        if (Ctx->BattClass != NULL) {
            BatteryClassStatusNotify(Ctx->BattClass);
        }
    }
    {
        static ULONG Beat;
        if ((Beat++ % 4) == 3) {                           // heartbeat every ~10 s, written through
            LAVBB("alive batt=%lu%% %ld mA usb=%u chg=%lu temp=%lu K touch=%u\n", Percent, gBatt.MilliAmp,
                  gBatt.Online, gBatt.ChargerStatus, gBatt.DeciKelvin / 10, Ctx->I2cReady);
        } else {
            LavLogFlush();                                 // ordinary lines collected since the last poll
        }
    }
}

//
// battc.sys miniport callbacks (PASSIVE_LEVEL): cache only, no hardware access here
//
static NTSTATUS
LavBattQueryTag(_In_ PVOID Context, _Out_ PULONG BatteryTag)
{
    UNREFERENCED_PARAMETER(Context);
    if (!gBatt.Valid) {
        *BatteryTag = BATTERY_TAG_INVALID;
        return STATUS_NO_SUCH_DEVICE;
    }
    *BatteryTag = LAV_BATT_TAG;
    return STATUS_SUCCESS;
}

static NTSTATUS
LavBattQueryInformation(_In_ PVOID Context, _In_ ULONG BatteryTag, _In_ BATTERY_QUERY_INFORMATION_LEVEL Level,
                        _In_ LONG AtRate, _Out_writes_bytes_to_opt_(BufferLength, *ReturnedLength) PVOID Buffer,
                        _In_ ULONG BufferLength, _Out_ PULONG ReturnedLength)
{
    BATTERY_INFORMATION Bi;
    ULONG Temp;
    PVOID Src = NULL;
    ULONG Len = 0;
    static const WCHAR Name[] = L"LavBatt PM660";
    static const WCHAR Maker[] = L"Xiaomi";
    static const WCHAR Unique[] = L"LAVBATT0001";

    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(AtRate);
    *ReturnedLength = 0;
    if (BatteryTag != LAV_BATT_TAG || !gBatt.Valid) {
        return STATUS_NO_SUCH_DEVICE;
    }
    switch (Level) {
    case BatteryInformation:
        RtlZeroMemory(&Bi, sizeof(Bi));
        Bi.Capabilities = BATTERY_SYSTEM_BATTERY;
        Bi.Technology = 1;                                 // rechargeable
        Bi.Chemistry[0] = 'L'; Bi.Chemistry[1] = 'I'; Bi.Chemistry[2] = 'O'; Bi.Chemistry[3] = 'N';
        Bi.DesignedCapacity = LAV_BATT_FULL_MWH;
        Bi.FullChargedCapacity = LAV_BATT_FULL_MWH;
        Bi.DefaultAlert1 = LAV_BATT_FULL_MWH * 5 / 100;
        Bi.DefaultAlert2 = LAV_BATT_FULL_MWH * 10 / 100;
        Src = &Bi; Len = sizeof(Bi);
        break;
    case BatteryTemperature:
        Temp = gBatt.DeciKelvin;
        Src = &Temp; Len = sizeof(Temp);
        break;
    case BatteryDeviceName:
        Src = (PVOID) Name; Len = sizeof(Name);
        break;
    case BatteryManufactureName:
        Src = (PVOID) Maker; Len = sizeof(Maker);
        break;
    case BatteryUniqueID:
        Src = (PVOID) Unique; Len = sizeof(Unique);
        break;
    default:
        return STATUS_INVALID_DEVICE_REQUEST;
    }
    *ReturnedLength = Len;
    if (Buffer == NULL || BufferLength < Len) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    RtlCopyMemory(Buffer, Src, Len);
    return STATUS_SUCCESS;
}

static NTSTATUS
LavBattQueryStatus(_In_ PVOID Context, _In_ ULONG BatteryTag, _Out_ PBATTERY_STATUS Status)
{
    LONG Ma = gBatt.MilliAmp;
    ULONG Chg = gBatt.ChargerStatus;

    UNREFERENCED_PARAMETER(Context);
    if (BatteryTag != LAV_BATT_TAG || !gBatt.Valid) {
        return STATUS_NO_SUCH_DEVICE;
    }
    Status->PowerState = 0;
    if (gBatt.Online) {
        Status->PowerState |= BATTERY_POWER_ON_LINE;
    }
    if (gBatt.Online && Chg <= 4 && Ma < 0) {
        Status->PowerState |= BATTERY_CHARGING;
    } else if (!gBatt.Online || Ma > 20) {
        Status->PowerState |= BATTERY_DISCHARGING;
    }
    if (gBatt.Percent <= 3) {
        Status->PowerState |= BATTERY_CRITICAL;
    }
    Status->Capacity = (LAV_BATT_FULL_MWH * gBatt.Percent) / 100;
    Status->Voltage = gBatt.MilliVolt;
    Status->Rate = -(LONG) (((LONGLONG) Ma * (LONG) gBatt.MilliVolt) / 1000);   // mW, + = charging
    return STATUS_SUCCESS;
}

static NTSTATUS
LavBattSetInformation(_In_ PVOID Context, _In_ ULONG BatteryTag, _In_ BATTERY_SET_INFORMATION_LEVEL Level,
                      _In_opt_ PVOID Buffer)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(BatteryTag);
    UNREFERENCED_PARAMETER(Level);
    UNREFERENCED_PARAMETER(Buffer);
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS
LavBattSetStatusNotify(_In_ PVOID Context, _In_ ULONG BatteryTag, _In_ PBATTERY_NOTIFY Notify)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Notify);                        // every change is notified anyway
    return (BatteryTag == LAV_BATT_TAG) ? STATUS_SUCCESS : STATUS_NO_SUCH_DEVICE;
}

static NTSTATUS
LavBattDisableStatusNotify(_In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    return STATUS_SUCCESS;
}

static VOID
LavBattRegister(_In_ PDEVICE_CONTEXT Ctx)
{
    BATTERY_MINIPORT_INFO Info;
    NTSTATUS St;

    if (Ctx->BattClass != NULL || Ctx->Pdo == NULL) {
        return;
    }
    RtlZeroMemory(&Info, sizeof(Info));
    Info.MajorVersion = BATTERY_CLASS_MAJOR_VERSION;
    Info.MinorVersion = BATTERY_CLASS_MINOR_VERSION;
    Info.Context = Ctx;
    Info.QueryTag = LavBattQueryTag;
    Info.QueryInformation = LavBattQueryInformation;
    Info.SetInformation = LavBattSetInformation;
    Info.QueryStatus = LavBattQueryStatus;
    Info.SetStatusNotify = LavBattSetStatusNotify;
    Info.DisableStatusNotify = LavBattDisableStatusNotify;
    Info.Pdo = Ctx->Pdo;
    Info.DeviceName = NULL;
    St = BatteryClassInitializeDevice(&Info, &Ctx->BattClass);
    LAVBB("BatteryClassInitializeDevice -> %08lx\n", St);
    if (!NT_SUCCESS(St)) {
        Ctx->BattClass = NULL;
    }
}

static VOID
LavClick(_In_ PDEVICE_CONTEXT Ctx, _In_ UCHAR Button, _In_ ULONG X, _In_ ULONG Y)
{
    LavSend(Ctx, 0, X, Y);
    LavSleep(40);
    LavSend(Ctx, Button, X, Y);
    LavSleep(70);
    LavSend(Ctx, 0, X, Y);
}

static NTSTATUS
LavFileIo(_In_ BOOLEAN Write)
{
    CHAR Name[300];
    ANSI_STRING A;
    UNICODE_STRING U;
    OBJECT_ATTRIBUTES Oa;
    IO_STATUS_BLOCK Io;
    HANDLE H = NULL;
    NTSTATUS St;
    LARGE_INTEGER Off;
    PUCHAR Buf = gRemote.Buf;
    ULONG Len = gRemote.A[0], I;

    gRemote.Len = 0;
    gRemote.FileSize = 0;
    if (Buf == NULL) return STATUS_INSUFFICIENT_RESOURCES;
    if (Len > gRemote.BufSize) return STATUS_INVALID_PARAMETER;
    for (I = 0; I < sizeof(Name) - 1 && gRemote.Keys[I] != 0; I++) {
        Name[I] = (CHAR) gRemote.Keys[I];
    }
    Name[I] = 0;
    RtlInitAnsiString(&A, Name);
    St = RtlAnsiStringToUnicodeString(&U, &A, TRUE);
    if (!NT_SUCCESS(St)) return St;
    InitializeObjectAttributes(&Oa, &U, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    Off.QuadPart = gRemote.A[1];
    if (Write) {
        St = ZwCreateFile(&H, FILE_WRITE_DATA | SYNCHRONIZE, &Oa, &Io, NULL, FILE_ATTRIBUTE_NORMAL,
                          FILE_SHARE_READ, Off.QuadPart == 0 ? FILE_OVERWRITE_IF : FILE_OPEN_IF,
                          FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
        if (NT_SUCCESS(St)) {
            St = ZwWriteFile(H, NULL, NULL, NULL, &Io, Buf, Len, &Off, NULL);
            if (NT_SUCCESS(St)) gRemote.Len = (ULONG) Io.Information;
            ZwClose(H);
        }
    } else {
        St = ZwCreateFile(&H, FILE_READ_DATA | SYNCHRONIZE, &Oa, &Io, NULL, FILE_ATTRIBUTE_NORMAL,
                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                          FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
        if (NT_SUCCESS(St)) {
            FILE_STANDARD_INFORMATION Fi;
            if (NT_SUCCESS(ZwQueryInformationFile(H, &Io, &Fi, sizeof(Fi), FileStandardInformation))) {
                gRemote.FileSize = Fi.EndOfFile.QuadPart;
            }
            St = ZwReadFile(H, NULL, NULL, NULL, &Io, Buf, Len, &Off, NULL);
            if (NT_SUCCESS(St)) {
                gRemote.Len = (ULONG) Io.Information;
            } else if (St == STATUS_END_OF_FILE) {
                St = STATUS_SUCCESS;
            }
            ZwClose(H);
        }
    }
    RtlFreeUnicodeString(&U);
    return St;
}

static VOID
LavRemote(_In_ PDEVICE_CONTEXT Ctx)
{
    ULONG Seq = gRemote.Seq, Op = gRemote.Op, I, N;
    ULONG X = gRemote.A[0], Y = gRemote.A[1], X2 = gRemote.A[2], Y2 = gRemote.A[3];

    LAVBB("remote #%lu op=%lu a=%lu,%lu,%lu,%lu n=%lu\n", Seq, Op, X, Y, X2, Y2, gRemote.Count);
    switch (Op) {
    case 1:
        LavClick(Ctx, 1, X, Y);
        break;
    case 2:
        LavClick(Ctx, 1, X, Y);
        LavSleep(120);
        LavClick(Ctx, 1, X, Y);
        break;
    case 3:
        LavClick(Ctx, 2, X, Y);
        break;
    case 4:
        LavSend(Ctx, 0, X, Y);
        break;
    case 5:
        LavSend(Ctx, 0, X, Y);
        LavSleep(40);
        LavSend(Ctx, 1, X, Y);
        for (I = 1; I <= 16; I++) {
            LavSleep(25);
            LavSend(Ctx, 1, (ULONG)((LONG) X + ((LONG) X2 - (LONG) X) * (LONG) I / 16),
                            (ULONG)((LONG) Y + ((LONG) Y2 - (LONG) Y) * (LONG) I / 16));
        }
        LavSleep(60);
        LavSend(Ctx, 0, X2, Y2);
        break;
    case 6:
        N = gRemote.Count;
        if (N > sizeof(gRemote.Keys) / 2) N = sizeof(gRemote.Keys) / 2;
        for (I = 0; I < N && !Ctx->Stop; I++) {
            UCHAR Mods = gRemote.Keys[I * 2], Usage = gRemote.Keys[I * 2 + 1];
            if (Mods && Usage) {                    // modifier goes down first, like a person
                LavSendKey(Ctx, Mods, 0);
                LavSleep(20);
            }
            LavSendKey(Ctx, Mods, Usage);
            LavSleep(30);
            LavSendKey(Ctx, 0, 0);
            LavSleep(30);
        }
        break;
    case 7:
    case 8:
        gRemote.Result = (ULONG) LavFileIo(Op == 7);
        LAVBB("remote file op=%lu -> %08lx len=%lu\n", Op, gRemote.Result, gRemote.Len);
        break;
    case 9:                                           // force a touch transform (0..3), 255 = automatic
        gXformOverride = X;
        break;
    default:
        break;
    }
    gRemote.Done = Seq;
}

static VOID
LavPollThread(_In_ PVOID Param)
{
    PDEVICE_CONTEXT Ctx = (PDEVICE_CONTEXT) Param;
    UCHAR B[16];
    BOOLEAN Down = FALSE;
    ULONG LastX = 0, LastY = 0, Fails = 0;

    // stay out of the way while Windows boots (20 s; was 60 s on one core), then poll
    {
        ULONG W;
        for (W = 0; W < 20 && !Ctx->Stop; W++) {
            LavSleep(1000);
        }
    }
    KeSetPriorityThread(KeGetCurrentThread(), 9);
    LavBeacon(5, B_YELLOW);
    if (gRemote.Buf == NULL) {
        gRemote.Buf = (PUCHAR) ExAllocatePoolWithTag(NonPagedPoolNx, LAV_XFER_SIZE, 'XvaL');
        gRemote.BufSize = gRemote.Buf ? LAV_XFER_SIZE : 0;
    }
    LAVBB("remote mailbox ready, buf=%p\n", gRemote.Buf);

    while (!Ctx->Stop) {
        static ULONG Tick;
        if (gRemote.Seq != gRemote.Done) {           // command from the host debugger
            LavRemote(Ctx);
        }
        Tick++;
        if ((Tick % 5) == 0) {                       // ~every 60 ms
            LavPollPowerKey(Ctx);
        }
        if ((Tick % 200) == 1) {                     // ~every 2.5 s
            LavReadRotation();
            LavPollBattery(Ctx);
            if (gBatt.Valid && Ctx->BattClass == NULL) {
                LavBattRegister(Ctx);
            }
        }
        if (!Ctx->I2cReady) {
            ULONG Q = QupInit(), N = Q ? 0xFFFF : NvtInit();
            LAVBB("QupInit=%lx NvtInit=%lx\n", Q, N);
            LavBeacon(5, Q == 0 ? B_GREEN : B_RED);
            LavBeacon(6, Q != 0 ? B_WHITE : (N == 0 ? B_GREEN : B_RED));
            Ctx->I2cReady = (Q == 0) && (N == 0);
            if (!Ctx->I2cReady) {
                LavSleep(500);
                continue;
            }
        }

        //
        // first finger only: offset 0 of the event buffer, 1 + 6 bytes
        //
        RtlZeroMemory(B, sizeof(B));
        B[0] = 0x00;
        if (QupXfer(0x01, B, 1, B + 1, 7) != 0) {
            static ULONG Errs;
            if ((++Errs <= 20) || ((Errs % 500) == 0)) {
                LAVLOG("i2c read failed (#%lu)\n", Errs);
            }
            LavBeacon(7, B_RED);
            if (++Fails > 50) {                      // bus wedged: re-init
                Ctx->I2cReady = FALSE;
                Fails = 0;
            }
            LavSleep(POLL_MS);
            continue;
        }
        Fails = 0;
        {
            static ULONG Beat;
            if ((++Beat % 25) == 0) LavBeacon(7, ((Beat / 25) & 1) ? B_BLUE : B_GREEN);
            if ((Beat <= 3) || ((Beat % 3000) == 0)) {          // raw event bytes, ~every 30 s
                LAVLOG("poll #%lu raw %02x %02x %02x %02x %02x %02x %02x\n", Beat,
                       B[1], B[2], B[3], B[4], B[5], B[6], B[7]);
            }
            if (B[1] != 0 && B[1] != 0xFF) {                      // anything that looks like an event
                static ULONG Ev;
                if (++Ev <= 30) {
                    LAVLOG("event raw %02x %02x %02x %02x %02x %02x %02x\n",
                           B[1], B[2], B[3], B[4], B[5], B[6], B[7]);
                }
            }
        }

        {
            ULONG Id = B[1] >> 3, St = B[1] & 7;
            ULONG X = ((ULONG) B[2] << 4) | (B[4] >> 4);
            ULONG Y = ((ULONG) B[3] << 4) | (B[4] & 0x0F);
            BOOLEAN Touch = (Id != 0) && (Id <= 10) && (St == 1 || St == 2) &&
                            (X < SCREEN_W) && (Y < SCREEN_H);
            if (Touch) {
                if (!Down) {
                    LavSendTouch(Ctx, 0, X, Y);      // move the pointer there first
                    Down = TRUE;
                }
                LavSendTouch(Ctx, 1, X, Y);
                LastX = X;
                LastY = Y;
            } else if (Down) {
                LavSendTouch(Ctx, 0, LastX, LastY);
                Down = FALSE;
            }
        }
        LavSleep(POLL_MS);
    }
    if (gRemote.Buf != NULL) {                       // the driver can be unloaded and replaced live
        PUCHAR B = gRemote.Buf;
        gRemote.Buf = NULL;
        gRemote.BufSize = 0;
        ExFreePoolWithTag(B, 'XvaL');
    }
    SpmiUnmap();
    LavLogFlush();
    PsTerminateSystemThread(STATUS_SUCCESS);
}

#include "wdm.c.inc"
