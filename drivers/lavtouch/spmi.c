/*++

Polled SPMI register reads through the SDM660 PMIC arbiter (version 3, core 0x0800F000).
Protocol re-implemented from mainline Linux drivers/spmi/spmi-pmic-arb.c and proven by hand on the
running phone with the kernel debugger (windows\kd_spmi.ps1) before it went into the driver:

  core + 0x800 + 4*apid : channel mapping, ppid (sid << 8 | peripheral) in bits 19..8
  observer 0x09400000 + 0x8000*apid : CMD +0x00, STATUS +0x08, RDATA0 +0x18, RDATA1 +0x1C
  CMD = (opcode << 27) | (register offset << 4) | (bytes - 1), opcode 1 = extended register read long
  STATUS bit 0 done, bit 1 failure, bit 2 denied, bit 3 dropped

Reads plus a one-byte write (SpmiWrite, used only for the charger enable bits). Not thread safe: only the LavTouch
polling thread calls it.
--*/

#include <ntddk.h>
#include "spmi.h"

#define SPMI_CORE      0x0800F000ULL
#define SPMI_OBSRVR    0x09400000ULL
#define SPMI_CHANNELS  512
#define SPMI_CACHE     8

#define SPMI_CHNLS     0x08400000ULL    // write channels: CMD +0x00, STATUS +0x08, WDATA0 +0x10

typedef struct _SPMI_CHAN {
    ULONG Ppid;
    ULONG Apid;
    volatile ULONG *Obs;
    volatile ULONG *Wr;
} SPMI_CHAN;

static volatile ULONG *gCore;
static SPMI_CHAN gChan[SPMI_CACHE];
static ULONG gChans;

static PVOID
SpmiMap(_In_ ULONGLONG Pa)
{
    PHYSICAL_ADDRESS P;
    P.QuadPart = Pa;
    return MmMapIoSpaceEx(P, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
}

static volatile ULONG *
SpmiChannel(_In_ ULONG Ppid)
{
    ULONG I, Apid = SPMI_CHANNELS;

    for (I = 0; I < gChans; I++) {
        if (gChan[I].Ppid == Ppid) {
            return gChan[I].Obs;
        }
    }
    if (gChans >= SPMI_CACHE) {
        return NULL;
    }
    if (gCore == NULL) {
        gCore = (volatile ULONG *) SpmiMap(SPMI_CORE);
        if (gCore == NULL) {
            return NULL;
        }
    }
    for (I = 0; I < SPMI_CHANNELS; I++) {                  // last match wins (as in kd_spmi.ps1)
        ULONG V = gCore[(0x800 + 4 * I) / 4];
        if (V != 0 && ((V >> 8) & 0xFFF) == Ppid) {
            Apid = I;
        }
    }
    if (Apid == SPMI_CHANNELS) {
        return NULL;
    }
    gChan[gChans].Ppid = Ppid;
    gChan[gChans].Apid = Apid;
    gChan[gChans].Wr = NULL;
    gChan[gChans].Obs = (volatile ULONG *) SpmiMap(SPMI_OBSRVR + 0x8000ULL * Apid);
    if (gChan[gChans].Obs == NULL) {
        return NULL;
    }
    return gChan[gChans++].Obs;
}

ULONG
SpmiRead(_In_ ULONG Sid, _In_ ULONG Addr, _Out_writes_(Len) UCHAR *Buf, _In_ ULONG Len)
{
    volatile ULONG *Obs;
    ULONG I, St = 0;
    ULONGLONG Data;

    if (Len == 0 || Len > 8) {
        return 100;
    }
    Obs = SpmiChannel((Sid << 8) | (Addr >> 8));
    if (Obs == NULL) {
        return 101;
    }
    Obs[0] = (1u << 27) | ((Addr & 0xFF) << 4) | (Len - 1);
    for (I = 0; I < 2000; I++) {                           // up to ~10 ms
        St = Obs[0x08 / 4];
        if (St & 0xF) {
            break;
        }
        KeStallExecutionProcessor(5);
    }
    if ((St & 0xF) != 1) {
        return 0x200 | (St & 0xF);                         // 0x200 = timeout, else failure bits
    }
    Data = Obs[0x18 / 4];
    if (Len > 4) {
        Data |= ((ULONGLONG) Obs[0x1C / 4]) << 32;
    }
    for (I = 0; I < Len; I++) {
        Buf[I] = (UCHAR) (Data >> (8 * I));
    }
    return 0;
}

//
// One-byte register write (opcode 0 = extended register write long). Proven by hand with
// kd_spmi.ps1 -Write on the charger enable registers. Callers must only write registers whose
// meaning they took from the vendor kernel: PMIC writes can change supply voltages.
//
ULONG
SpmiWrite(_In_ ULONG Sid, _In_ ULONG Addr, _In_ UCHAR Value)
{
    ULONG I, St = 0, Ppid = (Sid << 8) | (Addr >> 8);
    SPMI_CHAN *C = NULL;

    if (SpmiChannel(Ppid) == NULL) {
        return 101;
    }
    for (I = 0; I < gChans; I++) {
        if (gChan[I].Ppid == Ppid) {
            C = &gChan[I];
        }
    }
    if (C == NULL) {
        return 101;
    }
    if (C->Wr == NULL) {
        C->Wr = (volatile ULONG *) SpmiMap(SPMI_CHNLS + 0x8000ULL * C->Apid);
        if (C->Wr == NULL) {
            return 102;
        }
    }
    C->Wr[0x10 / 4] = Value;
    C->Wr[0] = (0u << 27) | ((Addr & 0xFF) << 4) | 0;
    for (I = 0; I < 2000; I++) {
        St = C->Wr[0x08 / 4];
        if (St & 0xF) {
            break;
        }
        KeStallExecutionProcessor(5);
    }
    return ((St & 0xF) == 1) ? 0 : (0x200 | (St & 0xF));
}

VOID
SpmiUnmap(VOID)
{
    ULONG I;
    for (I = 0; I < gChans; I++) {
        MmUnmapIoSpace((PVOID) gChan[I].Obs, PAGE_SIZE);
        if (gChan[I].Wr != NULL) {
            MmUnmapIoSpace((PVOID) gChan[I].Wr, PAGE_SIZE);
        }
    }
    gChans = 0;
    if (gCore != NULL) {
        MmUnmapIoSpace((PVOID) gCore, PAGE_SIZE);
        gCore = NULL;
    }
}
