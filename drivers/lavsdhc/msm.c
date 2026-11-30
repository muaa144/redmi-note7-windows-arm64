/*++

LavSDHC - Qualcomm SDHCI-MSM v5 support for the Microsoft SDHC sdport miniport sample.
Target: Snapdragon 660 (SDM660) SDCC1 / eMMC, Xiaomi Redmi Note 7 (lavender).

Hardware facts (from mainline Linux drivers/mmc/host/sdhci-msm.c, drivers/clk/qcom/gcc-sdm660.c,
arch/arm64/boot/dts/qcom/sdm630.dtsi). Code here is an independent implementation.

  * SDHC1 "hc" registers: 0x0C0C4000 (standard SDHCI layout + vendor regs)
  * v5 power-control handshake registers (offsets from hc base):
      PWRCTL_STATUS 0x240, PWRCTL_MASK 0x244, PWRCTL_CLEAR 0x248, PWRCTL_CTL 0x24C
    After SW reset / power-control / 1.8V switch the controller raises a request
    (STATUS bit0 BUS_OFF, bit1 BUS_ON, bit2 IO_LOW, bit3 IO_HIGH) and waits until software
    clears it and answers BUS_SUCCESS(bit0) / IO_SUCCESS(bit2) in PWRCTL_CTL.
  * The MSM controller does not use the SDHCI internal clock divider: card clock comes
    from GCC SDCC1_APPS RCG at 0x0011602C (CMD, CFG, M, N, D), parents XO(0) GPLL0(1)
    GPLL4(5) GPLL0_EARLY_DIV(6).
--*/

#include <ntddk.h>
#include <sdport.h>
#include "sdhc.h"

#define MSM_PWRCTL_STATUS   0x240
#define MSM_PWRCTL_MASK     0x244
#define MSM_PWRCTL_CLEAR    0x248
#define MSM_PWRCTL_CTL      0x24C

#define PWRCTL_BUS_OFF      0x1
#define PWRCTL_BUS_ON       0x2
#define PWRCTL_IO_LOW       0x4
#define PWRCTL_IO_HIGH      0x8
#define PWRCTL_BUS_SUCCESS  0x1
#define PWRCTL_IO_SUCCESS   0x4

#define GCC_SDCC1_RCG_PAGE  0x00116000ULL
#define GCC_SDCC1_RCG_OFF   0x2C            // CMD_RCGR within the page

#define RCG_CMD 0
#define RCG_CFG 1
#define RCG_M   2
#define RCG_N   3
#define RCG_D   4

#define FB_PHYS             0x9D400000ULL

static ULONG gBeacon[16];
static ULONG gBar[8];
static ULONG gBarBits[8];
static PSDHC_EXTENSION gExt;
NTSYSAPI PVOID NTAPI RtlPcToFileHeader(_In_ PVOID PcValue, _Out_ PVOID *BaseOfImage);   // ntoskrnl export
static KBUGCHECK_CALLBACK_RECORD gBcRec;
static KTIMER gWatchTimer;
static KDPC   gWatchDpc;
static volatile LONG gOnce;
static LONGLONG gQpcFreq;          // performance counter frequency
static LONGLONG gQpc0;             // counter at first init
static volatile LONGLONG gLastTickQpc;
static ULONG gRearms;
static volatile LONG gInRearm;
#define LAV_VERSION "V28"
// 0 = quiet (release): nothing is drawn on screen until a bugcheck; 1 = live debug overlay
#ifndef LAV_OVERLAY
#define LAV_OVERLAY 0        // v0.29: off - it drew ~1400 text lines/s into uncached video memory, also from the ISR
#endif
static volatile BOOLEAN gOverlay = LAV_OVERLAY;
extern UCHAR __ImageBase;
#define FB_W                1080
#define FB_H                2340

static ULONG
MsmRead(_In_ PSDHC_EXTENSION Ext, _In_ ULONG Off)
{
    return SdPortReadRegisterUlong(Ext->BaseAddress, Off);
}

static VOID
MsmWrite(_In_ PSDHC_EXTENSION Ext, _In_ ULONG Off, _In_ ULONG Val)
{
    SdPortWriteRegisterUlong(Ext->BaseAddress, Off, Val);
}

VOID
MsmBeacon(_In_ PSDHC_EXTENSION Ext, _In_ ULONG Slot, _In_ ULONG Color)
{
    ULONG X, Y, X0, Y0;
    if (Slot < 16) {
        gBeacon[Slot] = Color;
    }
    if (!gOverlay || Ext->MsmFb == NULL) {
        return;
    }
    //
    // vertical column at the right screen edge (the console window does not reach it):
    // slot 0 at the top, 110 px per slot
    //
    X0 = FB_W - 110;
    Y0 = 260 + Slot * 110;
    for (Y = Y0; Y < Y0 + 90 && Y < FB_H; Y++) {
        for (X = X0; X < X0 + 90 && X < FB_W; X++) {
            Ext->MsmFb[Y * FB_W + X] = Color;
        }
    }
}

//
// Binary debug bars in the free strip right of the console window:
//   row 0: last command index (8 bits)   row 1: last error status (16 bits)
//   row 2: successful commands (8 bits)  row 3: errors (8 bits)
// bit=1 white, bit=0 dark grey, MSB on the left, 4-bit groups separated.
//
VOID
MsmBar(_In_ PSDHC_EXTENSION Ext, _In_ ULONG Row, _In_ ULONG Value, _In_ ULONG Bits)
{
    ULONG I, X, Y, X0, Y0, Cw, Gap;
    if (Row < 8) {
        gBar[Row] = Value;
        gBarBits[Row] = Bits;
    }
    if (!gOverlay || Ext->MsmFb == NULL) {
        return;
    }
    Cw  = (Bits > 16) ? 5 : 10;
    Gap = (Bits > 16) ? 2 : 4;
    Y0 = 1720 + Row * 70;
    X0 = 860;
    for (I = 0; I < Bits; I++) {
        ULONG Bit = Bits - 1 - I;
        ULONG Color = ((Value >> Bit) & 1) ? 0xFFFFFFFF : 0xFF303040;
        for (Y = Y0; Y < Y0 + 50; Y++) {
            for (X = X0; X < X0 + Cw && X < FB_W; X++) {
                Ext->MsmFb[Y * FB_W + X] = Color;
            }
        }
        X0 += Cw + 1;
        if ((Bit % 4) == 0) {
            X0 += Gap;
        }
    }
}

//
// ===== On-screen TEXT console (readable from a photo) =====
// 56-line ring, 2x scaled 5x7 font, left side of the screen; one blank line marks the write head.
// A status line (yellow) at the top is refreshed by the watchdog DPC every 500 ms.
//
#include "font.h"
#define CON_LINES   56
#define CON_X       10
#define CON_Y       120
#define CON_LH      20
#define CON_CW      12
#define CON_COLS    66
static volatile LONG gConSeq;

static VOID
MsmText(_In_ PSDHC_EXTENSION Ext, _In_ ULONG X0, _In_ ULONG Y0, _In_z_ const char *Str, _In_ ULONG Color)
{
    ULONG I, R, C, X, Y;
    for (I = 0; Str[I] != 0 && I < CON_COLS; I++) {
        UCHAR Ch = (UCHAR) Str[I];
        const UCHAR *G;
        if (Ch >= 'a' && Ch <= 'z') { Ch = (UCHAR)(Ch - 32); }
        if (Ch < 0x20 || Ch > 0x5F) { Ch = '?'; }
        G = MsmFont[Ch - 0x20];
        for (R = 0; R < 7; R++) {
            for (C = 0; C < 5; C++) {
                ULONG On = (G[R] >> (4 - C)) & 1;
                for (Y = 0; Y < 2; Y++) {
                    for (X = 0; X < 2; X++) {
                        Ext->MsmFb[(Y0 + R * 2 + Y) * FB_W + X0 + I * CON_CW + C * 2 + X] = On ? Color : 0xFF000000;
                    }
                }
            }
        }
        for (Y = 0; Y < 14; Y++) {                                   // inter-char gap
            for (X = 10; X < CON_CW; X++) {
                Ext->MsmFb[(Y0 + Y) * FB_W + X0 + I * CON_CW + X] = 0xFF000000;
            }
        }
    }
}

static VOID
MsmClearLine(_In_ PSDHC_EXTENSION Ext, _In_ ULONG Y0)
{
    ULONG X, Y;
    for (Y = Y0; Y < Y0 + CON_LH; Y++) {
        for (X = CON_X; X < CON_X + CON_COLS * CON_CW; X++) {
            Ext->MsmFb[Y * FB_W + X] = 0xFF000000;
        }
    }
}

static char *
MsmHex(_Out_writes_(9) char *P, _In_ ULONG V, _In_ ULONG Digits)
{
    ULONG I;
    for (I = 0; I < Digits; I++) {
        ULONG N = (V >> ((Digits - 1 - I) * 4)) & 0xF;
        *P++ = (char)(N < 10 ? '0' + N : 'A' + N - 10);
    }
    return P;
}

//
// Milliseconds since driver init, from the free-running ARM generic counter (works even if the
// kernel clock interrupt stops), and from the kernel interrupt time (advanced by clock ticks).
//
static ULONG
MsmQpcMs(VOID)
{
    LARGE_INTEGER Now = KeQueryPerformanceCounter(NULL);
    if (gQpcFreq == 0) {
        return 0;
    }
    return (ULONG)(((Now.QuadPart - gQpc0) * 1000) / gQpcFreq);
}

static ULONG
MsmItMs(VOID)
{
    return (ULONG)(KeQueryInterruptTime() / 10000);
}

static VOID MsmRearmWatchdog(_In_ PSDHC_EXTENSION Ext);

VOID
MsmLine(_In_ PSDHC_EXTENSION Ext, _In_z_ const char *Tag, _In_ ULONG A, _In_ ULONG B, _In_ ULONG C)
{
    char Buf[72];
    char *P = Buf;
    ULONG Seq, Slot, I;
    if (Ext == NULL || Ext->MsmFb == NULL) {
        return;
    }
    if (!gOverlay) {
        MsmRearmWatchdog(Ext);
        return;
    }
    Seq = (ULONG) InterlockedIncrement(&gConSeq);
    Slot = Seq % CON_LINES;
    P = MsmHex(P, Seq, 3); *P++ = ' ';
    for (I = 0; I < 4 && Tag[I] != 0; I++) { *P++ = Tag[I]; }
    for (; I < 4; I++) { *P++ = ' '; }
    *P++ = ' '; P = MsmHex(P, A, 8); *P++ = ' '; P = MsmHex(P, B, 8); *P++ = ' '; P = MsmHex(P, C, 8);
    *P++ = ' '; P = MsmHex(P, MsmQpcMs(), 5);                         // ms since init
    *P = 0;
    MsmClearLine(Ext, CON_Y + Slot * CON_LH);
    MsmText(Ext, CON_X, CON_Y + Slot * CON_LH, Buf, 0xFFFFFFFF);
    MsmClearLine(Ext, CON_Y + ((Slot + 1) % CON_LINES) * CON_LH);   // write head marker
    MsmRearmWatchdog(Ext);
}

//
// If the periodic watchdog DPC has not run for 1.5 s (by the hardware counter), restart its
// timer from here (only at IRQL <= DISPATCH_LEVEL) and log RARM:
//   A = kernel interrupt-time ms (frozen => kernel clock is dead), B = re-arm count,
//   C = ms since the last watchdog tick.
//
static VOID
MsmRearmWatchdog(_In_ PSDHC_EXTENSION Ext)
{
    LARGE_INTEGER Now, Due;
    LONGLONG Gap;
    if ((gOnce == 0) || (gQpcFreq == 0) || (KeGetCurrentIrql() > DISPATCH_LEVEL)) {
        return;
    }
    Now = KeQueryPerformanceCounter(NULL);
    Gap = Now.QuadPart - gLastTickQpc;
    if (Gap < (gQpcFreq * 3) / 2) {
        return;
    }
    if (InterlockedCompareExchange(&gInRearm, 1, 0) != 0) {
        return;
    }
    gLastTickQpc = Now.QuadPart;
    gRearms++;
    KeCancelTimer(&gWatchTimer);
    Due.QuadPart = -5000000;
    KeSetTimerEx(&gWatchTimer, Due, 500, &gWatchDpc);
    MsmLine(Ext, "RARM", MsmItMs(), gRearms, (ULONG)((Gap * 1000) / gQpcFreq));
    InterlockedExchange(&gInRearm, 0);
}

VOID
MsmStatusLine(_In_ PSDHC_EXTENSION Ext, _In_z_ const char *Str)
{
    if (!gOverlay || Ext == NULL || Ext->MsmFb == NULL) {
        return;
    }
    MsmClearLine(Ext, 80);
    MsmText(Ext, CON_X, 80, Str, 0xFFFFFF00);
}

//
// Touch-probe result rows: always drawn (also in the quiet build), green, near the screen bottom.
//
VOID
MsmProbeLine(_In_ ULONG Row, _In_z_ const char *Tag, _In_ ULONG A, _In_ ULONG B, _In_ ULONG C)
{
    char Buf[64];
    char *P = Buf;
    ULONG I, Y = 1640 + Row * CON_LH;
    if (gExt == NULL || gExt->MsmFb == NULL) {
        return;
    }
    for (I = 0; I < 4 && Tag[I] != 0; I++) { *P++ = Tag[I]; }
    for (; I < 4; I++) { *P++ = ' '; }
    *P++ = ' '; P = MsmHex(P, A, 8); *P++ = ' '; P = MsmHex(P, B, 8); *P++ = ' '; P = MsmHex(P, C, 8);
    *P = 0;
    MsmClearLine(gExt, Y);
    MsmText(gExt, CON_X, Y, Buf, 0xFF40FF40);
}

//
// Event log ("black box"): ring of the last 16 events drawn on the LEFT side of the screen,
// one 16-bit row per event: [type:4][value:12]. The newest row gets a red marker.
//   1 cmd sent (index)   2 interrupt (events)   3 error (error bits)   4 bus op (type)
//   7 build transfer failed (status)   8 bus op failed (status)
//
static ULONG gLogIdx;
static ULONG gLog[16];

static VOID
MsmLogRow(_In_ PSDHC_EXTENSION Ext, _In_ ULONG Row, _In_ ULONG Value, _In_ BOOLEAN Newest)
{
    ULONG I, X, Y, X0 = 60, Y0 = 300 + Row * 58;
    for (Y = Y0; Y < Y0 + 44; Y++) {                         // marker column
        for (X = 30; X < 50; X++) {
            Ext->MsmFb[Y * FB_W + X] = Newest ? 0xFFFF0000 : 0xFF101010;
        }
    }
    for (I = 0; I < 16; I++) {
        ULONG Bit = 15 - I;
        ULONG Color = ((Value >> Bit) & 1) ? ((Bit >= 12) ? 0xFFFFFF00 : 0xFFFFFFFF) : 0xFF303040;
        for (Y = Y0; Y < Y0 + 44; Y++) {
            for (X = X0; X < X0 + 16; X++) {
                Ext->MsmFb[Y * FB_W + X] = Color;
            }
        }
        X0 += 18;
        if ((Bit % 4) == 0) {
            X0 += 8;
        }
    }
}

VOID
MsmLog(_In_ PSDHC_EXTENSION Ext, _In_ ULONG Type, _In_ ULONG Value)
{
    static const char *Tags[16] = { "?", "CMD", "INT", "ERR", "BUS", "B19", "DMA", "BTF",
                                    "BUSF", "DMAH", "STX", "WDOG", "?", "?", "?", "?" };
    MsmLine(Ext, Tags[Type & 0xF], Value, 0, 0);
    return;
}

static VOID
MsmLogOldUnused(_In_ PSDHC_EXTENSION Ext, _In_ ULONG Type, _In_ ULONG Value)
{
    ULONG Row = gLogIdx % 16, Prev = (gLogIdx + 15) % 16;
    gLog[Row] = ((Type & 0xF) << 12) | (Value & 0xFFF);
    gLogIdx++;
    if (Ext->MsmFb == NULL) {
        return;
    }
    if (gLogIdx > 1) {
        MsmLogRow(Ext, Prev, gLog[Prev], FALSE);
    }
    MsmLogRow(Ext, Row, gLog[Row], TRUE);
}

VOID
MsmNoteCommand(_In_ PSDHC_EXTENSION Ext, _In_ ULONG Index)
{
    Ext->MsmLastCmd = Index;
    MsmBar(Ext, 0, Index, 8);
}

VOID
MsmNoteResult(_In_ PSDHC_EXTENSION Ext, _In_ ULONG Events, _In_ ULONG Errors)
{
    if (Events & 0x8000) {                       // error interrupt
        Ext->MsmErrCount++;
        Ext->MsmLastErr = Errors;
        MsmBar(Ext, 1, Errors, 16);
        MsmBar(Ext, 3, Ext->MsmErrCount, 8);
        MsmBeacon(Ext, 7, 0xFFFF0000);           // red (sticky): some command failed
    } else if (Events & 0x0001) {                // command complete
        Ext->MsmOkCount++;
        MsmBar(Ext, 2, Ext->MsmOkCount, 8);
        MsmBeacon(Ext, 6, 0xFF00FF00);           // green (sticky): the card answered
    }
    if (Events & 0x0002) {                       // transfer complete
        MsmBeacon(Ext, 10, 0xFF00FF00);          // green: data moved
    }
}

//
// CORE_VENDOR_SPEC (0x20C on v5): power-on value 0xA9C (MCLK_SEL default, CLK_PWRSAVE off),
// plus IO_PAD_PWR_SWITCH_EN (bit15) and IO_PAD_PWR_SWITCH (bit16) = pads in 1.8 V mode,
// because the eMMC VCCQ on this board is 1.8 V only (same as Linux for 1.8V-only vqmmc).
//
#define MSM_VENDOR_SPEC        0x20C
#define VS_POR_VAL             0xA9C
#define VS_CLK_PWRSAVE         (1u << 1)
#define VS_PAD_PWR_SWITCH_EN   (1u << 15)
#define VS_PAD_PWR_SWITCH      (1u << 16)

VOID
MsmVendorSpec(_In_ PSDHC_EXTENSION Ext, _In_ BOOLEAN PorReset)
{
    ULONG V = PorReset ? VS_POR_VAL : MsmRead(Ext, MSM_VENDOR_SPEC);
    V |= VS_PAD_PWR_SWITCH_EN | VS_PAD_PWR_SWITCH;
    V &= ~VS_CLK_PWRSAVE;
    MsmWrite(Ext, MSM_VENDOR_SPEC, V);
}

//
// One handshake round: if the controller has a pending power request, clear it and answer.
// Returns the request bits that were handled (0 = nothing pending).
//
ULONG
MsmPwrCtlAck(_In_ PSDHC_EXTENSION Ext)
{
    ULONG Status, Ack = 0, Retry = 10;

    Status = MsmRead(Ext, MSM_PWRCTL_STATUS) & 0xF;
    if (Status == 0) {
        return 0;
    }
    MsmWrite(Ext, MSM_PWRCTL_CLEAR, Status);
    while ((MsmRead(Ext, MSM_PWRCTL_STATUS) & Status) && Retry--) {   // first clear pulse can be lost
        MsmWrite(Ext, MSM_PWRCTL_CLEAR, Status);
        KeStallExecutionProcessor(10);
    }
    if (Status & (PWRCTL_BUS_ON | PWRCTL_BUS_OFF)) {
        Ack |= PWRCTL_BUS_SUCCESS;     // regulators are already handled by firmware/PMIC
    }
    if (Status & (PWRCTL_IO_LOW | PWRCTL_IO_HIGH | PWRCTL_BUS_ON | PWRCTL_BUS_OFF)) {
        Ack |= PWRCTL_IO_SUCCESS;
    }
    MsmWrite(Ext, MSM_PWRCTL_CTL, Ack);
    MsmVendorSpec(Ext, FALSE);         // keep IO pads in 1.8 V mode (Linux does this on every PWRCTL irq)
    MsmBeacon(Ext, 9, 0xFFFF00FF);     // magenta: at least one PWRCTL request was answered
    return Status;
}

VOID
MsmPwrCtlPoll(_In_ PSDHC_EXTENSION Ext, _In_ ULONG TimeoutUs)
{
    ULONG Waited = 0;
    while (Waited < TimeoutUs) {
        MsmPwrCtlAck(Ext);
        KeStallExecutionProcessor(20);
        Waited += 20;
    }
}

typedef struct {
    ULONG Khz;
    ULONG Src;      // parent_map cfg value
    ULONG PreDiv;   // "h" from the freq table
    ULONG M;
    ULONG N;
} MSM_FREQ;

static const MSM_FREQ MsmFreqTable[] = {
    {   400, 0, 12, 1, 4 },     // XO 19.2 MHz / 12 * 1/4
    { 25000, 6,  6, 1, 2 },     // GPLL0_EARLY_DIV 300 MHz / 6 * 1/2
    { 50000, 6,  6, 0, 0 },     // GPLL0_EARLY_DIV 300 MHz / 6
    {100000, 6,  3, 0, 0 },     // GPLL0_EARLY_DIV 300 MHz / 3  (v0.31: DDR50 = 2 x 50 MHz core clock)
    {192000, 5,  8, 0, 0 },     // GPLL4 1536 MHz / 8           (v0.32: HS200, gcc-sdm660 ftbl)
    {384000, 5,  4, 0, 0 },     // GPLL4 1536 MHz / 4           (v0.41: HS400 = 2 x 192 MHz core clock)
};

ULONG
MsmSetCoreClockKhz(_In_ PSDHC_EXTENSION Ext, _In_ ULONG TargetKhz)
{
    const MSM_FREQ *F = &MsmFreqTable[0];
    ULONG I, Cfg, Old, Mask, Tries;
    volatile ULONG *R = Ext->MsmRcg;

    for (I = 0; I < ARRAYSIZE(MsmFreqTable); I++) {        // floor: highest rate <= target
        if (MsmFreqTable[I].Khz <= TargetKhz) {
            F = &MsmFreqTable[I];
        }
    }
    if (R == NULL) {
        return 0;
    }
    if (Ext->MsmCurrentKhz == F->Khz) {
        return F->Khz;
    }

    Cfg = (2 * F->PreDiv - 1) | (F->Src << 8);
    if (F->N != 0 && F->M != F->N) {
        R[RCG_M] = F->M & 0xFF;
        R[RCG_N] = (~(F->N - F->M)) & 0xFF;
        R[RCG_D] = (~F->N) & 0xFF;            // 50% duty
        Cfg |= (2 << 12);                     // dual-edge MND mode
    }
    Mask = 0x1F | (7 << 8) | (3 << 12) | (1 << 20);
    Old = R[RCG_CFG];
    R[RCG_CFG] = (Old & ~Mask) | Cfg;
    R[RCG_CMD] = R[RCG_CMD] | 1;              // CMD_UPDATE
    for (Tries = 0; Tries < 1000 && (R[RCG_CMD] & 1); Tries++) {
        KeStallExecutionProcessor(1);
    }
    MsmBeacon(Ext, (F->Khz <= 400) ? 3 : 4, (R[RCG_CMD] & 1) ? 0xFFFF0000 : 0xFF00FF00);
    Ext->MsmCurrentKhz = F->Khz;
    return F->Khz;
}

//
// v0.32 HS200 support: CM DLL (programmable delay line) of the SDCC5 core, ported from Linux
// drivers/mmc/host/sdhci-msm.c for this controller revision (MCI version 0x1000006b:
// major 1, minor 0x6b -> use_14lpp_dll_reset, CM DLL (not CDCLP533), no tassadar DLL).
//
#define MSM_DLL_CONFIG       0x200
#define MSM_DLL_STATUS       0x208
#define MSM_VENDOR_SPEC3     0x250
#define MSM_DLL_CONFIG_2     0x254
#define DLL_LOCK             (1u << 7)
#define DLL_EN               (1u << 16)
#define DLL_CDR_EN           (1u << 17)
#define DLL_CK_OUT_EN        (1u << 18)
#define DLL_CDR_EXT_EN       (1u << 19)
#define DLL_PDN              (1u << 29)
#define DLL_RST              (1u << 30)
#define DLL_CLOCK_DISABLE    (1u << 21)     // DLL_CONFIG_2
#define DLL_FLL_CYCLE_CNT    (1u << 18)     // DLL_CONFIG_2
#define VS3_PWRSAVE_DLL      (1u << 3)
#define VS_MCLK_SEL_MASK     (3u << 8)
#define VS_MCLK_SEL_DFLT     (2u << 8)
#define VS_SELECT_IN_EN      (1u << 18)
#define VS_SELECT_IN_MASK    (7u << 19)
#define MSM_XO_KHZ           19200

VOID
MsmHcSelectDefault(_In_ PSDHC_EXTENSION Ext)
{
    ULONG V = MsmRead(Ext, MSM_VENDOR_SPEC3);
    MsmWrite(Ext, MSM_VENDOR_SPEC3, V & ~VS3_PWRSAVE_DLL);
    V = MsmRead(Ext, MSM_VENDOR_SPEC);
    V = (V & ~VS_MCLK_SEL_MASK) | VS_MCLK_SEL_DFLT;
    V &= ~(VS_SELECT_IN_EN | VS_SELECT_IN_MASK);
    MsmWrite(Ext, MSM_VENDOR_SPEC, V);
}

VOID
MsmDllDisable(_In_ PSDHC_EXTENSION Ext)
{
    MsmWrite(Ext, MSM_DLL_CONFIG, MsmRead(Ext, MSM_DLL_CONFIG) | DLL_RST);
    MsmWrite(Ext, MSM_DLL_CONFIG, MsmRead(Ext, MSM_DLL_CONFIG) | DLL_PDN);
}

static VOID
MsmDllSetFreq(_In_ PSDHC_EXTENSION Ext, _In_ ULONG CardKhz)
{
    static const ULONG Limits[8] = { 112000, 125000, 137000, 150000, 162000, 175000, 187000, 200000 };
    ULONG I, F = 0, C;
    for (I = 0; I < 8; I++) {
        if (CardKhz <= Limits[I]) { F = I; break; }
    }
    C = MsmRead(Ext, MSM_DLL_CONFIG) & ~(7u << 24);
    MsmWrite(Ext, MSM_DLL_CONFIG, C | (F << 24));
}

NTSTATUS
MsmDllInit(_In_ PSDHC_EXTENSION Ext, _In_ ULONG CardKhz)
{
    ULONG C, C2, Mclk, Wait;

    MsmWrite(Ext, MSM_VENDOR_SPEC, MsmRead(Ext, MSM_VENDOR_SPEC) & ~VS_CLK_PWRSAVE);
    MsmWrite(Ext, MSM_DLL_CONFIG, MsmRead(Ext, MSM_DLL_CONFIG) & ~DLL_CK_OUT_EN);
    MsmWrite(Ext, MSM_DLL_CONFIG_2, MsmRead(Ext, MSM_DLL_CONFIG_2) | DLL_CLOCK_DISABLE);
    MsmWrite(Ext, MSM_DLL_CONFIG, MsmRead(Ext, MSM_DLL_CONFIG) | DLL_RST);
    MsmWrite(Ext, MSM_DLL_CONFIG, MsmRead(Ext, MSM_DLL_CONFIG) | DLL_PDN);
    MsmDllSetFreq(Ext, CardKhz);

    C2 = MsmRead(Ext, MSM_DLL_CONFIG_2);
    Mclk = (C2 & DLL_FLL_CYCLE_CNT) ? (CardKhz * 8 + MSM_XO_KHZ / 2) / MSM_XO_KHZ
                                    : (CardKhz * 4 + MSM_XO_KHZ / 2) / MSM_XO_KHZ;
    C2 = (C2 & ~(0xFFu << 10)) | ((Mclk & 0xFF) << 10);
    MsmWrite(Ext, MSM_DLL_CONFIG_2, C2);
    KeStallExecutionProcessor(5);

    MsmWrite(Ext, MSM_DLL_CONFIG, MsmRead(Ext, MSM_DLL_CONFIG) & ~DLL_RST);
    MsmWrite(Ext, MSM_DLL_CONFIG, MsmRead(Ext, MSM_DLL_CONFIG) & ~DLL_PDN);
    MsmDllSetFreq(Ext, CardKhz);
    MsmWrite(Ext, MSM_DLL_CONFIG_2, MsmRead(Ext, MSM_DLL_CONFIG_2) & ~DLL_CLOCK_DISABLE);
    MsmWrite(Ext, MSM_DLL_CONFIG, MsmRead(Ext, MSM_DLL_CONFIG) | DLL_EN);
    MsmWrite(Ext, MSM_DLL_CONFIG, MsmRead(Ext, MSM_DLL_CONFIG) | DLL_CK_OUT_EN);

    for (Wait = 0; Wait < 500; Wait++) {                  // Linux: 50 us
        C = MsmRead(Ext, MSM_DLL_STATUS);
        if (C & DLL_LOCK) {
            return STATUS_SUCCESS;
        }
        KeStallExecutionProcessor(1);
    }
    return STATUS_IO_TIMEOUT;
}

static NTSTATUS
MsmDllPollCkOut(_In_ PSDHC_EXTENSION Ext, _In_ BOOLEAN On)
{
    ULONG Wait;
    for (Wait = 0; Wait < 500; Wait++) {                  // Linux: 50 us
        BOOLEAN Cur = (BOOLEAN)((MsmRead(Ext, MSM_DLL_CONFIG) & DLL_CK_OUT_EN) != 0);
        if (Cur == On) {
            return STATUS_SUCCESS;
        }
        KeStallExecutionProcessor(1);
    }
    return STATUS_IO_TIMEOUT;
}

NTSTATUS
MsmDllSetPhase(_In_ PSDHC_EXTENSION Ext, _In_ ULONG Phase)
{
    static const UCHAR Grey[16] = { 0x0, 0x1, 0x3, 0x2, 0x6, 0x7, 0x5, 0x4,
                                    0xc, 0xd, 0xf, 0xe, 0xa, 0xb, 0x9, 0x8 };
    ULONG C;
    NTSTATUS St;

    if (Phase > 15) {
        return STATUS_INVALID_PARAMETER;
    }
    C = MsmRead(Ext, MSM_DLL_CONFIG);
    C &= ~(DLL_CDR_EN | DLL_CK_OUT_EN);
    C |= (DLL_CDR_EXT_EN | DLL_EN);
    MsmWrite(Ext, MSM_DLL_CONFIG, C);
    St = MsmDllPollCkOut(Ext, FALSE);
    if (!NT_SUCCESS(St)) {
        return St;
    }
    C = MsmRead(Ext, MSM_DLL_CONFIG) & ~(0xFu << 20);
    MsmWrite(Ext, MSM_DLL_CONFIG, C | ((ULONG) Grey[Phase] << 20));
    MsmWrite(Ext, MSM_DLL_CONFIG, MsmRead(Ext, MSM_DLL_CONFIG) | DLL_CK_OUT_EN);
    St = MsmDllPollCkOut(Ext, TRUE);
    if (!NT_SUCCESS(St)) {
        return St;
    }
    C = MsmRead(Ext, MSM_DLL_CONFIG);
    C |= DLL_CDR_EN;
    C &= ~DLL_CDR_EXT_EN;
    MsmWrite(Ext, MSM_DLL_CONFIG, C);
    return STATUS_SUCCESS;
}

//
// v0.40 clock-data recovery switch (Xiaomi kernel sdhci_msm_toggle_cdr, called from sdhci.c
// sdhci_set_transfer_mode): CDR lets the DLL follow the data coming FROM the card, so it is on
// only for data reads; for writes and for the tuning command it must be off (external CDR
// enable), otherwise the sampling phase wanders while nothing is being received. v0.32/v0.33 left
// it on all the time - the most likely reason for the ~28 % I/O errors seen at 192 MHz.
//
VOID
MsmCdr(_In_ PSDHC_EXTENSION Ext, _In_ BOOLEAN Enable)
{
    ULONG C = MsmRead(Ext, MSM_DLL_CONFIG);
    if (Enable) {
        C |= DLL_CDR_EN;
        C &= ~DLL_CDR_EXT_EN;
    } else {
        C &= ~DLL_CDR_EN;
        C |= DLL_CDR_EXT_EN;
    }
    MsmWrite(Ext, MSM_DLL_CONFIG, C);
}

//
// v0.41 HS400, host side (Xiaomi kernel sdhci-msm.c: sdhci_msm_set_clock, the HS400 branch;
// sdhci_msm_hs400_dll_calibration; sdhci_msm_cm_dll_sdc4_calibration). This controller is SDCC5
// minor 0x6b: CM DLL (no CDCLP533), 14lpp DLL (PWRSAVE_DLL stays off), rclk_delay_fix (minor >=
// 0x49: the strobe delay is programmed through DDR_CONFIG_2).
//
#define MSM_DDR_CONFIG_2         0x25C
#define MSM_DDR_CONFIG_2_POR     0x80040873
#define DLL_CMD_DAT_TRACK_SEL    (1u << 0)      // DLL_CONFIG
#define DLL_DDR_CAL_EN           (1u << 0)      // DLL_CONFIG_2
#define DLL_DDR_LOCK             (1u << 11)     // DLL_STATUS
#define VS_MCLK_SEL_HS400        (3u << 8)
#define VS_SELECT_IN_HS400       (6u << 19)

VOID
MsmHs400Host(_In_ PSDHC_EXTENSION Ext, _In_ BOOLEAN On)
{
    ULONG V;
    if (On) {
        // DLL input = divided clock (free running MCLK/2), mode through HC_SELECT_IN
        V = MsmRead(Ext, MSM_VENDOR_SPEC);
        V = (V & ~VS_MCLK_SEL_MASK) | VS_MCLK_SEL_HS400;
        MsmWrite(Ext, MSM_VENDOR_SPEC, V);
        V = MsmRead(Ext, MSM_VENDOR_SPEC);
        MsmWrite(Ext, MSM_VENDOR_SPEC, (V & ~VS_SELECT_IN_MASK) | VS_SELECT_IN_HS400 | VS_SELECT_IN_EN);
    } else {
        MsmWrite(Ext, MSM_DLL_CONFIG_2, MsmRead(Ext, MSM_DLL_CONFIG_2) & ~DLL_DDR_CAL_EN);
        MsmWrite(Ext, MSM_DLL_CONFIG, MsmRead(Ext, MSM_DLL_CONFIG) & ~DLL_CMD_DAT_TRACK_SEL);
        MsmHcSelectDefault(Ext);                           // free running MCLK, HC_SELECT_IN off
    }
}

//
// Reset the tuning block, put back the phase found by the HS200 tuning (retuning in DDR mode is
// not possible), let the DLL track CMD/DAT, then calibrate the strobe delay (CM_DLL_SDC4).
// Returns the DLL status register in *DllStatus; success = DDR_DLL_LOCK seen.
//
NTSTATUS
MsmHs400Calibrate(_In_ PSDHC_EXTENSION Ext, _In_ ULONG CardKhz, _In_ ULONG Phase, _Out_ PULONG DllStatus)
{
    NTSTATUS St;
    ULONG Wait, S = 0;

    *DllStatus = 0;
    St = MsmDllInit(Ext, CardKhz);
    if (!NT_SUCCESS(St)) {
        return St;
    }
    St = MsmDllSetPhase(Ext, Phase);
    if (!NT_SUCCESS(St)) {
        return St;
    }
    MsmWrite(Ext, MSM_DLL_CONFIG, MsmRead(Ext, MSM_DLL_CONFIG) | DLL_CMD_DAT_TRACK_SEL);
    MsmWrite(Ext, MSM_DDR_CONFIG_2, MSM_DDR_CONFIG_2_POR);
    MsmWrite(Ext, MSM_DLL_CONFIG_2, MsmRead(Ext, MSM_DLL_CONFIG_2) | DLL_DDR_CAL_EN);
    for (Wait = 0; Wait < 500; Wait++) {                   // Linux: 1 ms
        S = MsmRead(Ext, MSM_DLL_STATUS);
        if (S & DLL_DDR_LOCK) {
            break;
        }
        KeStallExecutionProcessor(10);
    }
    *DllStatus = S;
    return (S & DLL_DDR_LOCK) ? STATUS_SUCCESS : STATUS_IO_TIMEOUT;
}

//
// Linux msm_find_most_appropriate_phase(): longest run of consecutive good phases (circular,
// 15 -> 0 wraps), then the phase at 3/4 of that run. Pass is a 16-bit mask of good phases.
//
LONG
MsmPickPhase(_In_ ULONG Pass)
{
    LONG Best = -1, BestLen = 0, Start, Len, Idx;
    if ((Pass & 0xFFFF) == 0) {
        return -1;
    }
    if ((Pass & 0xFFFF) == 0xFFFF) {
        return 11;                                        // all good: 3/4 of 16, minus one
    }
    for (Start = 0; Start < 16; Start++) {
        if (!(Pass & (1u << Start)) || (Pass & (1u << ((Start + 15) % 16)))) {
            continue;                                     // not the first phase of a run
        }
        for (Len = 0; Len < 16 && (Pass & (1u << ((Start + Len) % 16))); Len++) {
        }
        if (Len > BestLen) {
            BestLen = Len;
            Best = Start;
        }
    }
    Idx = (BestLen * 3) / 4;
    if (Idx) {
        Idx--;
    }
    return (Best + Idx) % 16;
}

//
// Live register monitor: a periodic DPC (every 500 ms) paints the controller state at the
// bottom-left so a hang shows WHERE the hardware is stuck. A heartbeat cell toggles each tick.
//   row 0 PRESENT_STATE (0x24)        row 1 INT|ERR status (0x30)
//   row 2 ADMA err (0x54) << 16 | remaining block count   row 3 ADMA address low (0x58)
//   row 4 TRANSFER_MODE|COMMAND (0x0C)
//
static ULONG  gBeat;
static ULONG  gStallTicks;
static ULONG  gRescues;

static VOID
MsmWatchRow(_In_ PSDHC_EXTENSION Ext, _In_ ULONG Row, _In_ ULONG Value)
{
    ULONG I, X, Y, X0 = 30, Y0 = 1300 + Row * 60;
    for (I = 0; I < 32; I++) {
        ULONG Bit = 31 - I;
        ULONG Color = ((Value >> Bit) & 1) ? 0xFF80FFFF : 0xFF203040;
        for (Y = Y0; Y < Y0 + 40; Y++) {
            for (X = X0; X < X0 + 9; X++) {
                Ext->MsmFb[Y * FB_W + X] = Color;
            }
        }
        X0 += 10;
        if ((Bit % 4) == 0) {
            X0 += 3;
        }
    }
}

static VOID
MsmWatchDpc(_In_ PKDPC Dpc, _In_opt_ PVOID Context, _In_opt_ PVOID A1, _In_opt_ PVOID A2)
{
    PSDHC_EXTENSION Ext = gExt;
    ULONG X, Y;
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(A1);
    UNREFERENCED_PARAMETER(A2);
    gLastTickQpc = KeQueryPerformanceCounter(NULL).QuadPart;
    if (Ext == NULL || Ext->MsmFb == NULL) {
        return;
    }
    {
        char Buf[80], *P = Buf;
        PSDPORT_REQUEST R0 = Ext->OutstandingRequests[0];
        const char *T;
        T = LAV_VERSION " RQ="; while (*T) { *P++ = *T++; } P = MsmHex(P, R0 ? R0->RequiredEvents : 0xFFFF, 4);
        T = " PS=";    while (*T) { *P++ = *T++; } P = MsmHex(P, MsmRead(Ext, 0x24), 8);
        T = " BC=";    while (*T) { *P++ = *T++; } P = MsmHex(P, MsmRead(Ext, 0x04) >> 16, 4);
        T = " IS=";    while (*T) { *P++ = *T++; } P = MsmHex(P, MsmRead(Ext, 0x30), 8);
        T = " T";      while (*T) { *P++ = *T++; } P = MsmHex(P, gBeat, 3);
        T = " Q=";     while (*T) { *P++ = *T++; } P = MsmHex(P, MsmQpcMs(), 5);
        T = " R";      while (*T) { *P++ = *T++; } P = MsmHex(P, gRescues + (gRearms << 8), 3);
        *P = 0;
        MsmStatusLine(Ext, Buf);
    }
    //
    // Watchdog: a data request that only waits for TRANSFER_COMPLETE while the controller is
    // idle (no CMD/DAT inhibit, no read/write transfer active) and the block counter has run
    // down to 0 lost its TC event. Complete it ourselves after 2 consecutive idle ticks.
    //
    {
        PSDPORT_REQUEST R = Ext->OutstandingRequests[0];
        ULONG Ps = MsmRead(Ext, 0x24);
        ULONG BlockCount = MsmRead(Ext, 0x04) >> 16;
        if ((R != NULL) &&
            (R->RequiredEvents == 0x0002) &&                    // SDHC_IS_TRANSFER_COMPLETE
            ((Ps & 0x307) == 0) &&                              // CMD/DAT inhibit, DAT active, R/W active
            (BlockCount == 0)) {
            gStallTicks++;
            if (gStallTicks >= 2) {
                gStallTicks = 0;
                gRescues++;
                MsmWrite(Ext, 0x30, 0x0002);                    // ack a stale TC, if any
                Ext->MsmSwallowTc = TRUE;
                R->RequiredEvents = 0;
                Ext->MsmRescuedReq = R;
                Ext->OutstandingRequests[0] = NULL;
                if (R->Status != STATUS_MORE_PROCESSING_REQUIRED) {
                    R->Status = STATUS_SUCCESS;
                }
                MsmLog(Ext, 11, gRescues);
                MsmBar(Ext, 5, gRescues, 8);                    // row 5: lost-TC rescues
                SdPortCompleteRequest(R, R->Status);
            }
        } else {
            gStallTicks = 0;
        }
    }

    gBeat++;
    if (gOverlay)
    for (Y = 1250; Y < 1290; Y++) {                            // heartbeat
        for (X = 30; X < 70; X++) {
            Ext->MsmFb[Y * FB_W + X] = (gBeat & 1) ? 0xFFFFFF00 : 0xFF0000FF;
        }
    }
}

//
// Called by the kernel while the blue screen is up: repaint all beacons and bars on top of it,
// plus our image base (row 4 = low 32 bits) so the faulting address can be matched to lavsdhc.sys.
//
static VOID
MsmBugCheckCallback(_In_ PVOID Buffer, _In_ ULONG Length)
{
    ULONG I;
    gOverlay = TRUE;                                           // always paint on a bugcheck
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(Length);
    if (gExt == NULL || gExt->MsmFb == NULL) {
        return;
    }
    for (I = 0; I < 16; I++) {
        if (gBeacon[I] != 0) {
            MsmBeacon(gExt, I, gBeacon[I]);
        }
    }
    for (I = 0; I < 16 && I < gLogIdx; I++) {
        MsmLogRow(gExt, I, gLog[I], (BOOLEAN)(I == (gLogIdx + 15) % 16));
    }
    gBar[4] = (ULONG)(ULONG_PTR)&__ImageBase; gBarBits[4] = 32;
    gBar[5] = (ULONG)((ULONG_PTR)&__ImageBase >> 32); gBarBits[5] = 32;
    for (I = 0; I < 8; I++) {
        if (gBarBits[I] != 0) {
            MsmBar(gExt, I, gBar[I], gBarBits[I]);
        }
    }
}

//
// v0.20 anti-idle + clock probe. Windows froze every time the system went completely idle
// (no I/O, everyone waiting on timers). A priority-1 system thread spins forever, so the CPU
// never enters the idle loop / WFI, and every 250 ms (by the hardware counter) it prints
//   "BZ IT=<kernel interrupt time ms> Q=<hardware counter ms> L=<loops>"   (cyan, y = 100)
// IT frozen while Q runs => the kernel clock interrupt is dead. It also re-arms our watchdog.
//
static WORK_QUEUE_ITEM gBusyWork;
static volatile ULONG gBusyLoops;
//
// v0.28 sticky diagnostics: kept in globals and redrawn by the busy thread every 250 ms at the
// bottom of the screen (rows 0..7, MsmProbeLine), so the ring log can never scroll them away.
//
typedef struct { char Tag[5]; ULONG A, B, C; BOOLEAN Used; } MSM_STICKY;
static MSM_STICKY gSticky[8];
static VOID
MsmSticky(_In_ ULONG Row, _In_z_ const char *Tag, _In_ ULONG A, _In_ ULONG B, _In_ ULONG C)
{
    ULONG I;
    if (Row >= 8) return;
    for (I = 0; I < 4 && Tag[I] != 0; I++) gSticky[Row].Tag[I] = Tag[I];
    gSticky[Row].Tag[I] = 0;
    gSticky[Row].A = A; gSticky[Row].B = B; gSticky[Row].C = C; gSticky[Row].Used = TRUE;
    MsmProbeLine(Row, gSticky[Row].Tag, A, B, C);
}

static VOID
MsmBusyThread(_In_ PVOID Ctx)
{
    LONGLONG Next = 0;
    ULONG Cpu = (ULONG)(ULONG_PTR) Ctx;
    KeSetSystemAffinityThreadEx((KAFFINITY) 1 << Cpu);     // v0.23: one spinner per processor
    KeSetPriorityThread(KeGetCurrentThread(), LOW_PRIORITY + 1);
    for (;;) {
        LONGLONG Now = KeQueryPerformanceCounter(NULL).QuadPart;
        if (Cpu != 0) {
            KeStallExecutionProcessor(20);
            continue;
        }
        gBusyLoops++;
        if ((Now >= Next) && (gExt != NULL) && (gExt->MsmFb != NULL) && (gQpcFreq != 0)) {
            char Buf[64], *P = Buf;
            const char *T;
            Next = Now + gQpcFreq / 4;
            T = "BZ IT="; while (*T) { *P++ = *T++; } P = MsmHex(P, MsmItMs(), 8);
            T = " Q=";    while (*T) { *P++ = *T++; } P = MsmHex(P, MsmQpcMs(), 8);
            T = " L=";    while (*T) { *P++ = *T++; } P = MsmHex(P, gBusyLoops, 8);
            *P = 0;
            if (gOverlay) {
                MsmClearLine(gExt, 100);
            MsmText(gExt, CON_X, 100, Buf, 0xFF00FFFF);
            }
            MsmRearmWatchdog(gExt);
            { ULONG R; for (R = 0; R < 8; R++) if (gSticky[R].Used) MsmProbeLine(R, gSticky[R].Tag, gSticky[R].A, gSticky[R].B, gSticky[R].C); }
        }
        KeStallExecutionProcessor(20);
    }
}

//
// v0.39 keep-awake thread. Since the UEFI image no longer turns the kernel's WFI into NOP
// (Mu-lav-wfi-c8-idle.img) the cores really sleep, which took the phone from 330 mA discharge to
// ~140 mA charge on a PC port. But when the WHOLE system went idle the next timer did not wake it:
// the LavTouch black box (C:\lav\blackbox.log, 2026-11-14) shows a 20 x 1 s start-up delay that
// took over two minutes of wall time and only ended when the debugger broke in. One core that
// never enters the idle loop keeps the clock interrupt alive; the other seven still sleep
// (measured cost ~40 mA). Lowest priority, so it only uses time nobody else wants on CPU0.
//
#ifndef LAV_KEEP_AWAKE
#define LAV_KEEP_AWAKE 1
#endif
volatile ULONG gKeepAwake;          // kd: loop counter, proves the thread runs

static VOID
MsmKeepAwakeThread(_In_ PVOID Ctx)
{
    UNREFERENCED_PARAMETER(Ctx);
    KeSetSystemAffinityThreadEx((KAFFINITY) 1);            // CPU0
    KeSetPriorityThread(KeGetCurrentThread(), LOW_PRIORITY + 1);
    for (;;) {
        gKeepAwake++;
        KeStallExecutionProcessor(50);
    }
}

static VOID
MsmStartKeepAwake(_In_opt_ PVOID Ctx)
{
    HANDLE H;
    OBJECT_ATTRIBUTES Oa;
    UNREFERENCED_PARAMETER(Ctx);
    InitializeObjectAttributes(&Oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(PsCreateSystemThread(&H, THREAD_ALL_ACCESS, &Oa, NULL, NULL, MsmKeepAwakeThread, NULL))) {
        ZwClose(H);
    }
}

static VOID
MsmStartBusy(_In_opt_ PVOID Ctx)
{
    HANDLE H;
    OBJECT_ATTRIBUTES Oa;
    NTSTATUS St;
    ULONG Cpu, Count;
    UNREFERENCED_PARAMETER(Ctx);
    Count = KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS);
    if (Count > 64) Count = 64;
    for (Cpu = 0; Cpu < Count; Cpu++) {
        InitializeObjectAttributes(&Oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
        St = PsCreateSystemThread(&H, THREAD_ALL_ACCESS, &Oa, NULL, NULL, MsmBusyThread, (PVOID)(ULONG_PTR) Cpu);
        if (NT_SUCCESS(St)) {
            ZwClose(H);
        }
        if (gExt != NULL) {
            MsmLine(gExt, "BUSY", (ULONG) St, Cpu, Count);
        }
    }
    // v0.23: the touch probe moved into the LavTouch driver (it owns the QUP I2C now)
}

//
// v0.35 CPU clocks. Windows has no CPU frequency driver for SDM660, so the clusters keep what
// the boot chain left: silver PLL L=0x48 (1382 MHz), gold PLL L=0x20 (614 MHz). Like the OSM
// does (qcom,l-val-base 0x17916004 / 0x17816004 in the Xiaomi dtsi), write L_VAL of the running
// cluster PLL, in small steps, and require PLL_STATUS (0x2C) bit 16 = lock after every step; on
// a missing lock go back to the last locked value and stop. Targets = the msm-cpufreq maxima of
// the Xiaomi tree (silver 1843.2 MHz, gold 2208 MHz). Voltages are NOT touched. Verified by hand
// with kd first (both clusters stepped up to these values, system kept running).
//   kd: dd lavsdhc!gCpuL -> silver L, gold L, steps done, lock failures
//
#ifndef LAV_SILVER_L
#define LAV_SILVER_L 0x60       // 96 x 19.2 MHz = 1843.2 MHz
#endif
#ifndef LAV_GOLD_L
#define LAV_GOLD_L   0x73       // 115 x 19.2 MHz = 2208.0 MHz (v0.38; v0.37 had 0x5B = 1747.2 MHz)
#endif
#define LAV_GOLD_SWITCH_L 0x3A  // 1113.6 MHz: where the mux moves from GPLL0 to the PLL
//
// v0.38 (2026-11-14): gold target 2208 MHz. Stepped up by hand on the live phone first
// (1113 -> 1747 -> 1958 -> 2150 -> 2208 MHz, rail untouched at 868 mV, which is above the Xiaomi
// CPR floor of 844 mV for this corner): SHA-256 cross-check on all 8 cores passed at every step.
// Same order here: unused PLL to 1113 MHz, mux GPLL0 -> PLL, then ramp the running PLL.
// Not yet proven by a long soak test; roll back = package_v037 (1747 MHz).
//
//
// v0.37 (2026-11-14, measured on the live phone with QueryThreadCycleTime): the gold cluster never
// ran from its PLL. Its clock mux (APCS CFG_RCGR 0x17811054, CMD_RCGR 0x17811050; Xiaomi dtsi
// qcom,apcs-cfg-rcgr / clock-osm.c GPLL_SEL 0x400, PLL_EARLY_SEL 0x500) was left on GPLL0 = 600 MHz
// by the boot chain, so ramping the PLL changed nothing: cpu4-7 = 599 MHz, cpu0-3 = 1841 MHz.
// Now: ramp the (unused) PLL, then switch the mux to the PLL early output like the silver cluster
// (its CFG_RCGR already reads 0x501). The gold rail (PM660 S2+S3, read over SPMI) sits at 868 mV =
// the Xiaomi CPR ceiling of the 1747.2 MHz corner, so 1747 MHz needs no voltage change; anything
// faster needs more voltage AND the array power mux (APM) switch - not done here.
// Verified by hand first: cpu4-7 = 1745 MHz, SHA-256 cross-check on all 8 cores OK.
//
#define LAV_GOLD_RCG 0x17811000 // +0x50 CMD_RCGR, +0x54 CFG_RCGR
volatile ULONG gCpuL[4];
volatile ULONG gHandoff[13];        // v0.39: controller state as left by the firmware (see MsmInitialize)

static VOID
MsmRampPll(_In_ ULONG Phys, _In_ ULONG Target, _In_ ULONG Slot)
{
    PHYSICAL_ADDRESS Pa;
    volatile ULONG *Pll;
    ULONG L, Next, Wait;

    Pa.QuadPart = Phys;
    Pll = (volatile ULONG *) MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (Pll == NULL) {
        return;
    }
    L = Pll[1] & 0xFF;                                     // PLL_L_VAL
    while ((L < Target) && (L >= 0x20)) {
        Next = (L + 8 < Target) ? L + 8 : Target;
        Pll[1] = Next;
        for (Wait = 0; Wait < 1000; Wait++) {              // up to 1 ms
            KeStallExecutionProcessor(1);
            if (Pll[0x2C / 4] & (1u << 16)) {
                break;
            }
        }
        if ((Pll[0x2C / 4] & (1u << 16)) == 0) {
            Pll[1] = L;                                    // no lock: back to the last good value
            gCpuL[3]++;
            break;
        }
        L = Next;
        gCpuL[2]++;
        KeStallExecutionProcessor(200);
    }
    gCpuL[Slot] = Pll[1] & 0xFF;
    MmUnmapIoSpace((PVOID) Pll, PAGE_SIZE);
}

//
// v0.36 Adreno 512 power-up (the sequence first done by hand with kd on 2026-11-02, from Linux
// gpucc-sdm660.c + gdsc.c): GPUCC 0x05065000: CX GDSC on, GX GDSC on (BCR pulse, AON reset,
// unclamp IO, PWR_ON, retain mem), gfx3d + rbbmtimer clocked from XO 19.2 MHz, GCC bimc_gfx on.
// Only reads RBBM_STATUS if the core clock really runs (otherwise the read would hang the bus).
//   kd: dd lavsdhc!gGpu L6 -> CX GDSCR, GX GDSCR, gfx3d CBCR, RBBM_STATUS, step reached, 0
//
volatile ULONG gGpu[6];

//
// v0.43 Adreno stage 1 (render-only qcdxkm trial). Everything here happens only on a boot whose gate
// is open (lavgpugate.h: Parameters\GpuGate = 1 plus the one-shot BCD option LAVGPU=1, or GpuGate = 2);
// on every other boot the driver behaves exactly like v0.42.
//   gate open : services QCDX / qcsmmu are switched to demand start for this boot (in memory),
//               the full power-up of ref\gpu_donor\specs2\power.md runs (adds gcc_gpu_bimc_gfx,
//               gpucc_cxo, rbcpr, ROOT_EN, RETAIN bits, CLK_DIS_WAIT fix) and the core clock is
//               moved to LAV_GPU_BOOT_KHZ.
//   gate closed: the two services are forced to disabled for this boot.
//   kd: dd lavsdhc!gGpuStage1 L4 -> gate diag, gate open, PowerOn status, SetFixedClock status
//       dd lavsdhc!gLavGpuTrace L14 (see gpu_power.h)
//
#include "gpu_power.h"
#include "lavgpugate.h"
#define LAV_GPU_BOOT_KHZ    LAV_GPU_KHZ_266     // proven live through kd on 2026-11-15 (measured 266.0 MHz)
volatile ULONG gGpuStage1[4];

static VOID
MsmGpuStage1(VOID)
{
    ULONG Diag = 0;
    BOOLEAN On;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {              // registry access needs PASSIVE_LEVEL
        gGpuStage1[0] = 0xE0000000u | KeGetCurrentIrql();
        return;
    }
    On = LavGpuGateDecide(&Diag);
    LavGpuGateApplyServices(On, &Diag);
    gGpuStage1[1] = On;
    if (On) {
        gGpuStage1[2] = (ULONG) LavGpuPowerOn();
        if (gGpuStage1[2] == 0 && LAV_GPU_BOOT_KHZ != LAV_GPU_KHZ_XO) {
            gGpuStage1[3] = (ULONG) LavGpuSetFixedClock(LAV_GPU_BOOT_KHZ);
        }
    }
    gGpuStage1[0] = Diag;
    LavGpuGateSaveDiag(Diag);
}

static BOOLEAN
MsmPollBit(_In_ volatile ULONG *Reg, _In_ ULONG Mask, _In_ BOOLEAN Set, _In_ ULONG Us)
{
    ULONG I;
    for (I = 0; I < Us; I++) {
        if (((*Reg & Mask) != 0) == Set) {
            return TRUE;
        }
        KeStallExecutionProcessor(1);
    }
    return (BOOLEAN)(((*Reg & Mask) != 0) == Set);
}

static VOID
MsmGpuPowerUp(VOID)
{
    PHYSICAL_ADDRESS Pa;
    volatile ULONG *Cc, *Gcc, *Gpu;

    Pa.QuadPart = 0x05065000;
    Cc = (volatile ULONG *) MmMapIoSpaceEx(Pa, 0x2000, PAGE_READWRITE | PAGE_NOCACHE);
    Pa.QuadPart = 0x00171000;
    Gcc = (volatile ULONG *) MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (Cc == NULL || Gcc == NULL) {
        gGpu[4] = 0xE1;
        goto out;
    }
#define CC(o) Cc[(o) / 4]
    // GCC: GPU cfg AHB must already run (it gives access to GPUCC), memory path on
    if (Gcc[0x004 / 4] & 0x80000000) {                    // GCC_GPU_CFG_AHB_CBCR off -> GPUCC unreachable
        gGpu[4] = 0xE2;
        goto out;
    }
    Gcc[0x06c / 4] |= 1;                                   // GCC_BIMC_GFX_CBCR
    gGpu[4] = 1;

    // CX GDSC
    CC(0x1004) &= ~1u;
    if (!MsmPollBit(&CC(0x1004), 0x80000000, TRUE, 1000)) { gGpu[4] = 0xE3; goto done; }
    gGpu[4] = 2;

    // GX GDSC: SW_RESET (GPU_GX_BCR 0x1090), AON reset pulse + unclamp (0x130), on, retain mem
    CC(0x1090) = 1; KeStallExecutionProcessor(1); CC(0x1090) = 0;
    CC(0x0130) |= (1u << 4); KeStallExecutionProcessor(1); CC(0x0130) &= ~(1u << 4);
    CC(0x0130) &= ~1u;
    CC(0x1094) &= ~1u;
    if (!MsmPollBit(&CC(0x1094), 0x80000000, TRUE, 1000)) { gGpu[4] = 0xE4; goto done; }
    CC(0x1094) |= (1u << 14);
    KeStallExecutionProcessor(1);
    gGpu[4] = 3;

    // gfx3d + rbbmtimer from XO, branches on
    CC(0x1074) = 0; CC(0x1070) = 1;                        // gfx3d RCG: XO, CMD_UPDATE
    MsmPollBit(&CC(0x1070), 1, FALSE, 1000);
    CC(0x10b4) = 0; CC(0x10b0) = 1;                        // rbbmtimer RCG: XO
    MsmPollBit(&CC(0x10b0), 1, FALSE, 1000);
    CC(0x10d0) |= 1;
    CC(0x1098) |= 1;                                       // GPUCC_GFX3D_CBCR
    if (!MsmPollBit(&CC(0x1098), 0x80000000, FALSE, 1000)) { gGpu[4] = 0xE5; goto done; }
    gGpu[4] = 4;

    Pa.QuadPart = 0x05000000;
    Gpu = (volatile ULONG *) MmMapIoSpaceEx(Pa, 0x2000, PAGE_READWRITE | PAGE_NOCACHE);
    if (Gpu != NULL) {
        gGpu[3] = Gpu[0x13d4 / 4];                         // A5XX_RBBM_STATUS
        gGpu[4] = 5;
        MmUnmapIoSpace((PVOID) Gpu, 0x2000);
    }
done:
    gGpu[0] = CC(0x1004);
    gGpu[1] = CC(0x1094);
    gGpu[2] = CC(0x1098);
#undef CC
out:
    if (Cc != NULL) MmUnmapIoSpace((PVOID) Cc, 0x2000);
    if (Gcc != NULL) MmUnmapIoSpace((PVOID) Gcc, PAGE_SIZE);
}

static VOID
MsmCpuBoost(VOID)
{
    MsmRampPll(0x17916000, LAV_SILVER_L, 0);               // pwrcl PLL: CPU0-3
    MsmRampPll(0x17816000, LAV_GOLD_SWITCH_L, 1);          // perfcl PLL (still unused): CPU4-7
    //
    // gold mux: GPLL0 -> PLL early output, only when the PLL really reached 1113 MHz and is locked
    //
    if (gCpuL[1] == LAV_GOLD_SWITCH_L) {
        PHYSICAL_ADDRESS Pa;
        volatile ULONG *Rcg, *Pll;
        ULONG Wait;
        Pa.QuadPart = LAV_GOLD_RCG;
        Rcg = (volatile ULONG *) MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        Pa.QuadPart = 0x17816000;
        Pll = (volatile ULONG *) MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        if (Rcg != NULL && Pll != NULL && (Pll[0x2C / 4] & (1u << 16)) &&
            ((Rcg[0x54 / 4] >> 8) & 7) == 4) {             // still on GPLL0
            Rcg[0x54 / 4] = (Rcg[0x54 / 4] & ~0x700u) | 0x500u;
            Rcg[0x50 / 4] = 1;                             // CMD_UPDATE
            for (Wait = 0; Wait < 2000 && (Rcg[0x50 / 4] & 1); Wait++) {
                KeStallExecutionProcessor(1);
            }
        }
        if (Rcg != NULL) {
            gCpuL[3] |= (Rcg[0x54 / 4] & 0x700) << 8;      // kd: gCpuL[3] bits 16-18 = gold mux source
            MmUnmapIoSpace((PVOID) Rcg, PAGE_SIZE);
        }
        if (Pll != NULL) MmUnmapIoSpace((PVOID) Pll, PAGE_SIZE);
    }
    if (((gCpuL[3] >> 16) & 7) == 5) {                     // running from the PLL: ramp to the target
        MsmRampPll(0x17816000, LAV_GOLD_L, 1);
    }
}

VOID
MsmInitialize(_In_ PSDHC_EXTENSION Ext)
{
    PHYSICAL_ADDRESS Pa;

    Ext->MsmRcg = NULL;
    Ext->MsmFb = NULL;
    Ext->MsmCurrentKhz = 0;
    if (Ext->CrashdumpMode) {
        return;
    }

    Pa.QuadPart = FB_PHYS;
    Ext->MsmFb = (volatile ULONG *) MmMapIoSpaceEx(Pa, FB_W * FB_H * 4, PAGE_READWRITE | PAGE_NOCACHE);
    MsmBeacon(Ext, 0, 0xFFFFFFFF);            // white: our driver is alive

    Pa.QuadPart = GCC_SDCC1_RCG_PAGE;
    {
        PUCHAR Page = (PUCHAR) MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        if (Page != NULL) {
            Ext->MsmRcg = (volatile ULONG *)(Page + GCC_SDCC1_RCG_OFF);
        }
    }
    MsmBeacon(Ext, 1, Ext->MsmRcg ? 0xFF00FF00 : 0xFFFF0000);

    //
    // v0.39: how did the firmware leave the controller? The Windows loader takes ~90 s to read
    // ~40 MB through the UEFI block driver (stock Qualcomm SdccDxe), i.e. under 1 MB/s. Snapshot
    // of the SDHCI and clock registers before this driver touches anything, first call only:
    //   kd: dd lavsdhc!gHandoff L10
    //   [0] 0x24 PRESENT_STATE  [1] 0x28 HOST_CTRL1|POWER|BLKGAP|WAKEUP (bit 1 high speed, bit 5 8-bit,
    //   bit 2 4-bit)  [2] 0x2C CLOCK_CTRL|TIMEOUT|RESET  [3] 0x3C ACMD_ERR|HOST_CTRL2 (bits 16-18 UHS mode:
    //   3 = SDR104/HS200)  [4] 0x20C VENDOR_SPEC  [5] 0x200 DLL_CONFIG  [6..10] GCC SDCC1 CMD_RCGR, CFG_RCGR
    //   (bits 8-10 source, bits 0-4 divider 2n-1), M, N, D  [11] 0xFC SLOT_INT|HC_VERSION  [12] marker
    //
    if (gHandoff[12] == 0) {
        ULONG I;
        static const USHORT Reg[6] = { 0x24, 0x28, 0x2C, 0x3C, MSM_VENDOR_SPEC, 0x200 };
        for (I = 0; I < 6; I++) {
            gHandoff[I] = MsmRead(Ext, Reg[I]);
        }
        if (Ext->MsmRcg != NULL) {
            for (I = 0; I < 5; I++) {
                gHandoff[6 + I] = Ext->MsmRcg[I];
            }
        }
        gHandoff[11] = MsmRead(Ext, 0xFC);
        gHandoff[12] = 0x4C415648;                         // 'HVAL': filled
    }

    // v0.33: DMA page for HS200 tuning reads (the MSM PIO data path does not work)
    {
        static volatile UCHAR *gTuneVa;                    // globals: zero at load, allocated once
        static PHYSICAL_ADDRESS gTunePa;
        if (gTuneVa == NULL) {
            PHYSICAL_ADDRESS Lo, Hi, Bd;
            Lo.QuadPart = 0;
            Hi.QuadPart = 0xFFFFFFFF;
            Bd.QuadPart = 0;
            gTuneVa = (volatile UCHAR *) MmAllocateContiguousMemorySpecifyCache(PAGE_SIZE, Lo, Hi, Bd, MmNonCached);
            if (gTuneVa != NULL) {
                gTunePa = MmGetPhysicalAddress((PVOID) gTuneVa);
            }
        }
        Ext->MsmTuneVa = gTuneVa;
        Ext->MsmTunePa = gTunePa;
    }

    // vendor spec to POR value + 1.8 V pads, enable power-request reporting,
    // answer anything left pending by UEFI
    MsmVendorSpec(Ext, TRUE);
    MsmWrite(Ext, MSM_PWRCTL_MASK, 0xF);

    //
    // sdport may call Initialize again (power management / reinit): register the bugcheck
    // callback and start the watchdog timer only ONCE; afterwards just retarget gExt.
    // (Re-initializing a running KTIMER corrupts the timer list.)
    //
    gExt = Ext;
    if (InterlockedCompareExchange(&gOnce, 1, 0) == 0) {
        LARGE_INTEGER Due, Freq;
        gQpc0 = KeQueryPerformanceCounter(&Freq).QuadPart;
        gLastTickQpc = gQpc0;
        gQpcFreq = Freq.QuadPart;
        KeInitializeCallbackRecord(&gBcRec);
        KeRegisterBugCheckCallback(&gBcRec, MsmBugCheckCallback, NULL, 0, (PUCHAR)"LavSDHC");
        Due.QuadPart = -5000000;                               // 500 ms
        KeInitializeTimer(&gWatchTimer);
        KeInitializeDpc(&gWatchDpc, MsmWatchDpc, NULL);
        KeSetTimerEx(&gWatchTimer, Due, 500, &gWatchDpc);
        //
        // v0.29: no busy spinner threads any more. The "idle freeze" they worked around was a core
        // stopped by the XPU while zeroing TZ/hypervisor memory that the UEFI memory map wrongly
        // handed to Windows (fixed in Mu MemoryMapLib). Spinning 8 cores only burned CPU time.
        //
        // v0.39: one lowest-priority thread on CPU0 instead (see MsmKeepAwakeThread)
        //
        if (LAV_KEEP_AWAKE) {
            ExInitializeWorkItem(&gBusyWork, MsmStartKeepAwake, NULL);
            ExQueueWorkItem(&gBusyWork, DelayedWorkQueue);
        }
    }
    MsmCpuBoost();
    if (gGpu[4] == 0) {
        MsmGpuPowerUp();                                   // v0.36: once per boot
        MsmGpuStage1();                                    // v0.43: GPU trial boots only (gate)
    }
    MsmLine(Ext, "INIT", (ULONG) gOnce, (ULONG)(ULONG_PTR) Ext, 0x25);
    //
    // v0.25 multi-core diagnostics: GIC distributor (0x17A00000) TYPER (bit25 No1N = no 1-of-N SPI
    // routing), CTLR, IIDR; and the processor count Windows started.
    //
    {
        PHYSICAL_ADDRESS GicPa;
        volatile ULONG *Gicd;
        GicPa.QuadPart = 0x17A00000ULL;
        Gicd = (volatile ULONG *) MmMapIoSpaceEx(GicPa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        if (Gicd != NULL) {
            MsmLine(Ext, "GICD", Gicd[0x004 / 4], Gicd[0x000 / 4], Gicd[0x008 / 4]);
            MsmSticky(0, "GICD", Gicd[0x004 / 4], Gicd[0x000 / 4], Gicd[0x008 / 4]);
            MmUnmapIoSpace((PVOID) Gicd, PAGE_SIZE);
        }
        MsmLine(Ext, "CPUS", KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS), KeGetCurrentProcessorNumberEx(NULL), 0);
        MsmSticky(1, "CPUS", KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS), KeGetCurrentProcessorNumberEx(NULL), 0);
    }
    //
    // v0.26 AP start log: the patched HalpStartupStub (Mu LavAP erratum) stores x0 (PSCI context_id)
    // and the entry DAIF at startup page +0xF00/+0xF08. Find the page through the kernel global
    // HalpInterruptGlobalStartupCodePhysical (RVA 0xF46F40, NTOSKRNL 19041 TimeDateStamp 0xE40AD59B).
    //   APX0 = x0 high, x0 low, startup code phys   APDF = DAIF, page phys low
    //
    {
        PVOID NtBase = NULL;
        RtlPcToFileHeader((PVOID) KeBugCheckEx, &NtBase);
        if (NtBase != NULL) {
            PUCHAR B = (PUCHAR) NtBase;
            ULONG Ts = *(ULONG UNALIGNED *)(B + *(ULONG UNALIGNED *)(B + 0x3C) + 8);
            if (Ts == 0xE40AD59B) {
                ULONG64 CodePhys = *(volatile ULONG64 *)(B + 0xF46F40);
                //
                // v0.27: did the Mu KEP shell code patch this kernel? (.text only - INIT is gone by now)
                //   KPT1 = KiIdleLoop wfi site (D503201F = nop -> patched, D503207F = original wfi)
                //          HalpStartupStub+8 (10000001 = patched "adr x1,.", 14000000 = original "b .")
                //          .text slack trampoline (D53BE04B = patched, 00000000 = original)
                //   KPT2 = PoIdle wfi site, PpmIdleDefaultExecute wfi site, kernel base low
                //
                MsmLine(Ext, "KPT1", *(volatile ULONG *)(B + 0x3814EC), *(volatile ULONG *)(B + 0x2000E8),
                        *(volatile ULONG *)(B + 0x552DB0));
                MsmLine(Ext, "KPT2", *(volatile ULONG *)(B + 0x4DF144), *(volatile ULONG *)(B + 0x380E10),
                        (ULONG)(ULONG_PTR) B);
                MsmSticky(2, "KPT1", *(volatile ULONG *)(B + 0x3814EC), *(volatile ULONG *)(B + 0x2000E8),
                          *(volatile ULONG *)(B + 0x552DB0));
                MsmSticky(3, "KPT2", *(volatile ULONG *)(B + 0x4DF144), *(volatile ULONG *)(B + 0x380E10),
                          (ULONG)(ULONG_PTR) B);
                PHYSICAL_ADDRESS Pa;
                PUCHAR Va;
                Pa.QuadPart = (LONGLONG)(CodePhys & ~0xFFFull);
                Va = (CodePhys != 0) ? (PUCHAR) MmGetVirtualForPhysical(Pa) : NULL;
                if (Va != NULL) {
                    ULONG64 X0, Daif;
                    __asm__ volatile("dc civac, %0\n\tdsb sy" :: "r"(Va + 0xF00) : "memory");
                    X0 = *(volatile ULONG64 *)(Va + 0xF00);
                    Daif = *(volatile ULONG64 *)(Va + 0xF08);
                    MsmLine(Ext, "APX0", (ULONG)(X0 >> 32), (ULONG) X0, (ULONG) CodePhys);
                    MsmSticky(4, "APX0", (ULONG)(X0 >> 32), (ULONG) X0, (ULONG) CodePhys);
                    MsmLine(Ext, "APDF", (ULONG) Daif, (ULONG) Pa.QuadPart, (ULONG)(CodePhys >> 32));
                    MsmSticky(5, "APDF", (ULONG) Daif, (ULONG) Pa.QuadPart, (ULONG)(CodePhys >> 32));
                } else {
                    MsmLine(Ext, "APVA", (ULONG)(CodePhys >> 32), (ULONG) CodePhys, 0);
                }
            } else {
                MsmLine(Ext, "NTTS", Ts, 0, 0);
            }
        }
    }
    MsmPwrCtlPoll(Ext, 2000);
}

//
// Lost TRANSFER_COMPLETE rescue without timers. Called from the request DPC right after the
// command-complete of an ADMA data command, when only TC is still missing. Busy-polls the
// controller for up to 50 ms (the TC interrupt can still preempt us: it runs at DIRQL):
//   * the ISR saw TC meanwhile                 -> FALSE, the normal path completes the request
//   * TC latched in INT_STATUS, no ISR for 2 ms -> ack it, log LTC1, TRUE (interrupt not delivered)
//   * controller idle, block count 0, no TC    -> log LTC0, TRUE (TC never latched)
//   * error pending / still busy after 50 ms   -> FALSE (ISR / watchdog handle it)
// On TRUE the caller completes the request; a TC that shows up later is swallowed by the ISR.
//
BOOLEAN
MsmRescueTc(_In_ PSDHC_EXTENSION Ext)
{
    LONG Seen = 0;                       // v0.18: MsmIsrTc counts TCs of the CURRENT command (reset on send)
    ULONG I, Latched = 0, Idle = 0, Is = 0, Ps = 0;

    //
    // v0.17: writes latch TC a few ms AFTER the bus goes idle (card programming), so "idle without
    // TC" must last 30 ms before we call the TC lost (v0.16 gave up after 2 ms and the late TC then
    // completed the request a second time). Total budget 100 ms.
    //
    for (I = 0; I < 10000; I++) {                              // 10000 x 10 us = 100 ms
        ULONG Bc;
        if (Ext->MsmIsrTc != Seen) {
            return FALSE;
        }
        Is = MsmRead(Ext, 0x30);
        Ps = MsmRead(Ext, 0x24);
        Bc = MsmRead(Ext, 0x04) >> 16;
        if (Is & 0x8000) {
            return FALSE;
        }
        if (Is & 0x0002) {
            Idle = 0;
            if (++Latched >= 200) {
                Ext->MsmSwallowTc = TRUE;
                MsmWrite(Ext, 0x30, 0x0002);
                if (Ext->MsmIsrTc != Seen) {                    // the ISR won the race after all
                    Ext->MsmSwallowTc = FALSE;
                    return FALSE;
                }
                gRescues++;
                MsmLine(Ext, "LTC1", Is, Ps, I);
                MsmBar(Ext, 5, gRescues, 8);
                return TRUE;
            }
        } else if (((Ps & 0x307) == 0) && (Bc == 0)) {
            Latched = 0;
            if (++Idle >= 3000) {
                Ext->MsmSwallowTc = TRUE;
                if (Ext->MsmIsrTc != Seen) {
                    Ext->MsmSwallowTc = FALSE;
                    return FALSE;
                }
                gRescues++;
                MsmLine(Ext, "LTC0", Is, Ps, I);
                MsmBar(Ext, 5, gRescues, 8);
                return TRUE;
            }
        } else {
            Latched = 0;
            Idle = 0;
        }
        KeStallExecutionProcessor(10);
    }
    MsmLine(Ext, "LTCT", Is, Ps, MsmRead(Ext, 0x04));
    return FALSE;
}
