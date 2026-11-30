/*++

LavPil - PAS state machine and image loading (the Linux mdt_loader.c sequence).

  LOAD  = INIT_IMAGE(pas, phys(metadata)) ; MEM_SETUP(pas, ZapBase, span) ; copy PT_LOAD segments
          to ZapBase + (p_paddr - min_paddr), zero p_memsz - p_filesz
          (mdt_loader.c __qcom_mdt_pas_init :231-294, qcom_mdt_load_no_init :336-438)
  AUTH  = AUTH_AND_RESET(pas)                                (adreno_gpu.c zap_shader_load_mdt)
  UNLOAD= depends on ReloadPolicy (see lavpil.h)

  metadata = the whole a512_zap.mdt (ELF header + phdrs + hash segment, 6684 bytes), copied into a
  physically contiguous, page aligned, non-cached buffer below 4 GB that stays allocated (and is
  not touched) until the next INIT_IMAGE. The carve-out is mapped only while copying, as device
  memory, written with aligned 32-bit stores, and unmapped (after "dsb sy") before AUTH.
--*/
#include "lavpil.h"
#include "zap_a512.h"

#define PT_LOAD_T               1u
#define QCOM_MDT_TYPE_MASK      (7u << 24)
#define QCOM_MDT_TYPE_HASH      (2u << 24)
#define QCOM_MDT_RELOCATABLE    (1u << 27)

#define GCC_GPU_PAGE            0x00171000ull   /* GCC base 0x00100000 + 0x71000 */
#define GCC_GPU_CFG_AHB_CBCR    0x004           /* gcc-sdm660.c gcc_gpu_cfg_ahb_clk  0x71004 */
#define GCC_GPU_BIMC_GFX_CBCR   0x010           /*             gcc_gpu_bimc_gfx_clk 0x71010 */
#define GCC_BIMC_GFX_CBCR       0x06C           /*             gcc_bimc_gfx_clk     0x7106c */
#define GPUCC_PAGE              0x05066000ull   /* GPUCC base 0x05065000 + 0x1000 */
#define GPUCC_CX_GDSCR          0x004           /* gpucc-sdm660.c gpu_cx_gdsc 0x1004 */
#define GPUCC_GX_GDSCR          0x094           /*                gpu_gx_gdsc 0x1094 */
#define GPUCC_GFX3D_CBCR        0x098           /*                gpucc_gfx3d_clk 0x1098 */
#define BIT31                   0x80000000u     /* GDSC PWR_ON (gdsc.c:21), CBCR CLK_OFF (clk-branch.h:63) */

typedef struct _ELF32_PHDR_L {
    ULONG Type, Offset, Vaddr, Paddr, Filesz, Memsz, Flags, Align;
} ELF32_PHDR_L;

static VOID
LavGetPhdr(_In_ const LAVZAP_LAYOUT *L, _In_ ULONG I, _Out_ ELF32_PHDR_L *P)
{
    RtlCopyMemory(P, LavZapMdt + L->PhOff + I * sizeof(ELF32_PHDR_L), sizeof(*P));
}

static BOOLEAN
LavPhdrLoadable(_In_ const ELF32_PHDR_L *P)                 // mdt_loader.c:55-67
{
    return P->Type == PT_LOAD_T && (P->Flags & QCOM_MDT_TYPE_MASK) != QCOM_MDT_TYPE_HASH && P->Memsz != 0;
}

static const LAVZAP_BLOB *
LavFindBlob(_In_ ULONG Phdr)
{
    ULONG I;
    for (I = 0; I < RTL_NUMBER_OF(LavZapBlobs); I++) {
        if (LavZapBlobs[I].Phdr == Phdr) {
            return &LavZapBlobs[I];
        }
    }
    return NULL;
}

static __inline VOID
LavDsb(VOID)
{
    __asm__ volatile("dsb sy" ::: "memory");
}

//
// Copies for device / non-cached mappings: no unaligned accesses, no DC ZVA, no memcpy idioms.
//
static VOID
LavCopyToIo(_Out_writes_bytes_(Len) volatile UCHAR *Dst, _In_reads_bytes_(Len) const UCHAR *Src, _In_ SIZE_T Len)
{
    SIZE_T I = 0;
    while (I < Len && (((ULONG_PTR) (Dst + I)) & 3) != 0) {
        Dst[I] = Src[I];
        I++;
    }
    for (; I + 4 <= Len; I += 4) {
        ULONG V = (ULONG) Src[I] | ((ULONG) Src[I + 1] << 8) | ((ULONG) Src[I + 2] << 16) | ((ULONG) Src[I + 3] << 24);
        *(volatile ULONG *) (Dst + I) = V;
    }
    for (; I < Len; I++) {
        Dst[I] = Src[I];
    }
}

static VOID
LavZeroIo(_Out_writes_bytes_(Len) volatile UCHAR *Dst, _In_ SIZE_T Len)
{
    SIZE_T I = 0;
    while (I < Len && (((ULONG_PTR) (Dst + I)) & 3) != 0) {
        Dst[I++] = 0;
    }
    for (; I + 4 <= Len; I += 4) {
        *(volatile ULONG *) (Dst + I) = 0;
    }
    for (; I < Len; I++) {
        Dst[I] = 0;
    }
}

//
// Validate the embedded image with the same rules as Linux and compute the load layout.
//
NTSTATUS
LavZapParse(_Out_ LAVZAP_LAYOUT *L)
{
    const UCHAR *M = LavZapMdt;
    USHORT PhEntSize, PhNum;
    ULONG PhOff, I, HashSeg = 0, MaxAddr = 0, MinAddr = 0xFFFFFFFFu;
    ELF32_PHDR_L P, P0;

    RtlZeroMemory(L, sizeof(*L));
    if (sizeof(LavZapMdt) < 52 || M[0] != 0x7F || M[1] != 'E' || M[2] != 'L' || M[3] != 'F' ||
        M[4] != 1 /* ELFCLASS32 */ || M[5] != 1 /* little endian */) {
        return LAVST(LAVSTG_IMAGE, 1);
    }
    RtlCopyMemory(&PhOff, M + 28, 4);
    RtlCopyMemory(&PhEntSize, M + 42, 2);
    RtlCopyMemory(&PhNum, M + 44, 2);
    if (PhEntSize != sizeof(ELF32_PHDR_L) || PhNum < 2 || PhNum > 32 ||
        (ULONG64) PhOff + (ULONG64) PhNum * PhEntSize > sizeof(LavZapMdt)) {
        return LAVST(LAVSTG_IMAGE, 2);
    }
    L->PhOff = PhOff;
    L->PhNum = PhNum;
    LavGetPhdr(L, 0, &P0);
    if (P0.Type == PT_LOAD_T) {
        return LAVST(LAVSTG_IMAGE, 3);
    }
    for (I = 1; I < PhNum; I++) {
        LavGetPhdr(L, I, &P);
        if ((P.Flags & QCOM_MDT_TYPE_MASK) == QCOM_MDT_TYPE_HASH) {
            HashSeg = I;
            break;
        }
    }
    if (HashSeg == 0) {
        return LAVST(LAVSTG_IMAGE, 4);
    }
    LavGetPhdr(L, HashSeg, &P);
    if ((ULONG64) P0.Filesz + P.Filesz != sizeof(LavZapMdt)) {   // split mdt, hash packed after the headers
        return LAVST(LAVSTG_IMAGE, 5);
    }
    L->MdataSize = P0.Filesz + P.Filesz;

    for (I = 0; I < PhNum; I++) {
        const LAVZAP_BLOB *B;
        LavGetPhdr(L, I, &P);
        if (!LavPhdrLoadable(&P)) {
            continue;
        }
        if (P.Filesz > P.Memsz || (ULONG64) P.Paddr + P.Memsz > 0xFFFFF000ull) {
            return LAVST(LAVSTG_IMAGE, 6);
        }
        if (P.Flags & QCOM_MDT_RELOCATABLE) {
            L->Relocatable = TRUE;
        }
        if (P.Paddr < MinAddr) {
            MinAddr = P.Paddr;
        }
        if (((P.Paddr + P.Memsz + 0xFFFu) & ~0xFFFu) > MaxAddr) {
            MaxAddr = (P.Paddr + P.Memsz + 0xFFFu) & ~0xFFFu;
        }
        if (P.Filesz != 0) {
            B = LavFindBlob(I);
            if (B == NULL || B->Size != P.Filesz) {
                return LAVST(LAVSTG_IMAGE, 7);
            }
        }
    }
    if (MinAddr >= MaxAddr) {
        return LAVST(LAVSTG_IMAGE, 8);
    }
    L->MinAddr = MinAddr;
    L->Span = MaxAddr - MinAddr;
    if (L->Span != LAVZAP_SPAN_EXPECTED) {
        return LAVST(LAVSTG_IMAGE, 9);
    }
    return STATUS_SUCCESS;
}

//
// TRUE when [Base, Base+Size) overlaps memory that Windows manages as RAM: writing there would
// corrupt the OS, and TZ locking it would make every later access an XPU violation.
//
static BOOLEAN
LavRangeIsRam(_In_ ULONG64 Base, _In_ ULONG64 Size)
{
    PPHYSICAL_MEMORY_RANGE R = MmGetPhysicalMemoryRanges();
    BOOLEAN Hit = FALSE;
    ULONG I;
    if (R == NULL) {
        LAVLOG("MmGetPhysicalMemoryRanges failed - cannot check the carve-out\n");
        return FALSE;
    }
    for (I = 0; R[I].BaseAddress.QuadPart != 0 || R[I].NumberOfBytes.QuadPart != 0; I++) {
        ULONG64 B = (ULONG64) R[I].BaseAddress.QuadPart;
        ULONG64 E = B + (ULONG64) R[I].NumberOfBytes.QuadPart;
        if (Base < E && Base + Size > B) {
            LAVLOG("carve-out %llx+%llx overlaps Windows RAM %llx..%llx\n", Base, Size, B, E);
            Hit = TRUE;
            break;
        }
    }
    ExFreePoolWithTag(R, 0);
    return Hit;
}

//
// Called from START_DEVICE: validate the image and the carve-out, allocate the metadata buffer.
// The result is remembered in Ctx->LastStatus; a failure here makes every LOAD fail cleanly.
//
NTSTATUS
LavPasPrepare(_Inout_ PDEVICE_CONTEXT Ctx)
{
    PHYSICAL_ADDRESS Lo, Hi, Bd;
    NTSTATUS St;

    St = LavZapParse(&Ctx->Zap);
    if (!NT_SUCCESS(St)) {
        LAVLOG("embedded %s failed validation: %08lx\n", LAVZAP_NAME, St);
        return St;
    }
    LAVLOG("%s: metadata %lu bytes, span %lx (min %lx), relocatable %u\n", LAVZAP_NAME,
           Ctx->Zap.MdataSize, Ctx->Zap.Span, Ctx->Zap.MinAddr, (ULONG) Ctx->Zap.Relocatable);
    if (gLavParams.ZapBase == 0 && Ctx->ZapVa == NULL) {
        // The image goes into ordinary RAM that we take from Windows for good (as the Xiaomi kernel does
        // with dma_alloc): TrustZone protects exactly these pages after AUTH and they are never used again.
        PHYSICAL_ADDRESS ZLo, ZHi, ZBd;
        SIZE_T ZSize = ROUND_TO_PAGES(Ctx->Zap.Span);
        ZLo.QuadPart = 0; ZHi.QuadPart = 0xFFFFFFFFLL; ZBd.QuadPart = 0;
        Ctx->ZapVa = MmAllocateContiguousMemorySpecifyCache(ZSize, ZLo, ZHi, ZBd, MmNonCached);
        if (Ctx->ZapVa == NULL) {
            LAVLOG("no contiguous memory for the image\n");
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        gLavParams.ZapBase = (ULONG64) MmGetPhysicalAddress(Ctx->ZapVa).QuadPart;
        gLavParams.ZapSize = (ULONG) ZSize;
        LAVLOG("image memory allocated: va %p pa %llx size %lx\n", Ctx->ZapVa, gLavParams.ZapBase, gLavParams.ZapSize);
    }
    if ((gLavParams.ZapBase & 0xFFF) != 0 || gLavParams.ZapSize < Ctx->Zap.Span ||
        gLavParams.ZapBase + gLavParams.ZapSize > 0x100000000ull) {
        LAVLOG("bad carve-out %llx size %lx\n", gLavParams.ZapBase, gLavParams.ZapSize);
        return LAVST(LAVSTG_REGION, 1);
    }
    if ((gLavParams.ZapBase & 0xFFFFF) != 0) {
        LAVLOG("warning: carve-out %llx is not 1 MB aligned (segment p_align is 1 MB)\n", gLavParams.ZapBase);
    }
    if (Ctx->ZapVa == NULL && LavRangeIsRam(gLavParams.ZapBase, gLavParams.ZapSize)) {   // fixed carve-out only
        return LAVST(LAVSTG_REGION, 2);
    }
    Lo.QuadPart = 0;
    Hi.QuadPart = 0xFFFFFFFFLL;                 // keep the metadata below 4 GB (legacy TZ took u32)
    Bd.QuadPart = 0;
    Ctx->MdataAlloc = ROUND_TO_PAGES(Ctx->Zap.MdataSize);
    Ctx->Mdata = MmAllocateContiguousMemorySpecifyCache(Ctx->MdataAlloc, Lo, Hi, Bd, MmNonCached);
    if (Ctx->Mdata == NULL) {
        LAVLOG("no contiguous memory for the metadata\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Ctx->MdataPa = MmGetPhysicalAddress(Ctx->Mdata);
    LAVLOG("metadata buffer %p pa %llx (%Iu bytes), carve-out %llx size %lx\n", Ctx->Mdata,
           (ULONG64) Ctx->MdataPa.QuadPart, Ctx->MdataAlloc, gLavParams.ZapBase, gLavParams.ZapSize);
    return STATUS_SUCCESS;
}

VOID
LavPasRelease(_Inout_ PDEVICE_CONTEXT Ctx)
{
    if (Ctx->Mdata != NULL) {
        MmFreeContiguousMemorySpecifyCache(Ctx->Mdata, Ctx->MdataAlloc, MmNonCached);
        Ctx->Mdata = NULL;
    }
}

//
// Read-only look at the GPU power state (GCC first: GPUCC is not touched if its AHB clock is off).
// Returns TRUE if CX and GX GDSCs are on and the core and AHB clocks run.
//
static BOOLEAN
LavGpuPowered(_Out_writes_(6) ULONG *Raw)
{
    PHYSICAL_ADDRESS Pa;
    volatile ULONG *G;
    BOOLEAN On = FALSE;

    RtlZeroMemory(Raw, 6 * sizeof(ULONG));
    Pa.QuadPart = GCC_GPU_PAGE;
    G = (volatile ULONG *) MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READONLY | PAGE_NOCACHE);
    if (G == NULL) {
        return FALSE;
    }
    Raw[0] = G[GCC_GPU_CFG_AHB_CBCR / 4];
    Raw[1] = G[GCC_GPU_BIMC_GFX_CBCR / 4];
    Raw[2] = G[GCC_BIMC_GFX_CBCR / 4];
    MmUnmapIoSpace((PVOID) G, PAGE_SIZE);
    if ((Raw[0] & BIT31) == 0) {                 // AHB clock running -> GPUCC may be read
        Pa.QuadPart = GPUCC_PAGE;
        G = (volatile ULONG *) MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READONLY | PAGE_NOCACHE);
        if (G != NULL) {
            Raw[3] = G[GPUCC_CX_GDSCR / 4];
            Raw[4] = G[GPUCC_GX_GDSCR / 4];
            Raw[5] = G[GPUCC_GFX3D_CBCR / 4];
            MmUnmapIoSpace((PVOID) G, PAGE_SIZE);
            // CX and GX on, core clock running, and both GPU<->memory bus clocks running: without
            // gcc_gpu_bimc_gfx / gcc_bimc_gfx an access to the GPU SMMU or to GMEM hangs the bus.
            On = (Raw[3] & BIT31) && (Raw[4] & BIT31) && !(Raw[5] & BIT31) &&
                 !(Raw[1] & BIT31) && !(Raw[2] & BIT31);
        }
    }
    LAVLOG("gpu power: ahb_cbcr %08lx gpu_bimc %08lx bimc_gfx %08lx cx %08lx gx %08lx gfx3d %08lx -> %s\n",
           Raw[0], Raw[1], Raw[2], Raw[3], Raw[4], Raw[5], On ? "on" : "OFF");
    return On;
}

static VOID
LavCleanup(_Inout_ PDEVICE_CONTEXT Ctx, _In_ PCSTR Why)
{
    LAV_SMC_RESULT R;
    if (gLavParams.CleanupOnError) {
        NTSTATUS St = LavPasShutdown(gLavParams.PasId, &R);
        Ctx->TzCalls++;
        LAVLOG("cleanup after %s: SHUTDOWN -> %08lx\n", Why, St);
        if (NT_SUCCESS(St)) {
            Ctx->State = PasIdle;
            return;
        }
    }
    Ctx->State = PasFailed;
}

//
// Copy the loadable segments into the carve-out. It is mapped only for the copy, as device memory;
// every step is traced so that a hang shows where it happened.
//
static NTSTATUS
LavCopySegments(_Inout_ PDEVICE_CONTEXT Ctx, _In_ ULONG64 Reloc, _In_ ULONG64 MapSize)
{
    const LAVZAP_LAYOUT *L = &Ctx->Zap;
    PHYSICAL_ADDRESS Pa;
    volatile UCHAR *Va;
    ELF32_PHDR_L P;
    NTSTATUS St = STATUS_SUCCESS;
    ULONG I, First;

    Pa.QuadPart = (LONGLONG) gLavParams.ZapBase;
    LAVLOG("copy: %s %llx+%llx\n", Ctx->ZapVa != NULL ? "own image memory" : "mapping carve-out", gLavParams.ZapBase, MapSize);
    Va = Ctx->ZapVa != NULL ? (volatile UCHAR *) Ctx->ZapVa
                            : (volatile UCHAR *) MmMapIoSpaceEx(Pa, (SIZE_T) MapSize, PAGE_READWRITE | PAGE_NOCACHE);
    if (Va == NULL) {
        LAVLOG("cannot map carve-out %llx+%llx\n", gLavParams.ZapBase, MapSize);
        return LAVST(LAVSTG_REGION, 3);
    }
    LAVLOG("copy: mapped at %p, reading\n", Va);
    First = *(volatile ULONG *) Va;
    LAVLOG("copy: first word %08lx, clearing\n", First);
    LavZeroIo(Va, (SIZE_T) MapSize);
    LAVLOG("copy: cleared\n");
    for (I = 0; I < L->PhNum; I++) {
        const LAVZAP_BLOB *B;
        LONG64 Off;
        LavGetPhdr(L, I, &P);
        if (!LavPhdrLoadable(&P)) {
            continue;
        }
        Off = (LONG64) P.Paddr - (LONG64) Reloc;            // mdt_loader.c:396-401
        if (Off < 0 || (ULONG64) Off + P.Memsz > MapSize) {
            St = LAVST(LAVSTG_REGION, 4);
            break;
        }
        if (P.Filesz != 0) {
            B = LavFindBlob(I);
            LavCopyToIo(Va + Off, B->Data, B->Size);
        }
        // p_memsz > p_filesz: already zero (whole window cleared above), mdt_loader.c:430-431
        LAVLOG("segment %lu: paddr %lx -> %llx, %lx/%lx bytes\n", I, P.Paddr,
               gLavParams.ZapBase + (ULONG64) Off, P.Filesz, P.Memsz);
    }
    LavDsb();
    if (Ctx->ZapVa == NULL) {
        MmUnmapIoSpace((PVOID) Va, (SIZE_T) MapSize);
    }
    LAVLOG("copy: done -> %08lx\n", St);
    return St;
}

//
// Carve-out access test without any TrustZone call (SelfTest 4): read, write a pattern, read it
// back, restore. Tells "this physical range cannot be touched at all" from "TZ closed it".
//
NTSTATUS
LavRegionTest(VOID)
{
    PHYSICAL_ADDRESS Pa;
    volatile ULONG *Va;
    ULONG Old, Back;

    Pa.QuadPart = (LONGLONG) gLavParams.ZapBase;
    LAVLOG("region test: mapping %llx+2000\n", gLavParams.ZapBase);
    Va = (volatile ULONG *) MmMapIoSpaceEx(Pa, 0x2000, PAGE_READWRITE | PAGE_NOCACHE);
    if (Va == NULL) {
        return LAVST(LAVSTG_REGION, 3);
    }
    LAVLOG("region test: mapped at %p, reading\n", Va);
    Old = Va[0];
    LAVLOG("region test: read %08lx, writing\n", Old);
    Va[0] = 0xA5A55A5Au;
    LavDsb();
    Back = Va[0];
    LAVLOG("region test: read back %08lx, second page\n", Back);
    Va[0x1000 / 4] = 0x5A5AA5A5u;
    LavDsb();
    LAVLOG("region test: second page reads %08lx, restoring\n", Va[0x1000 / 4]);
    Va[0] = Old;
    LavDsb();
    MmUnmapIoSpace((PVOID) Va, 0x2000);
    LAVLOG("region test: done\n");
    return Back == 0xA5A55A5Au ? STATUS_SUCCESS : LAVST(LAVSTG_REGION, 6);
}

//
// The full LOAD half of the PAS sequence. Caller holds Ctx->Lock and the SMC guard.
// LoadOrder 0: INIT_IMAGE, MEM_SETUP, copy (Linux order).  LoadOrder 1: copy, INIT_IMAGE, MEM_SETUP -
// nothing touches the carve-out after MEM_SETUP (for a TZ that closes the region at that point).
//
static NTSTATUS
LavPasFullLoad(_Inout_ PDEVICE_CONTEXT Ctx)
{
    const LAVZAP_LAYOUT *L = &Ctx->Zap;
    ULONG64 Reloc, MapSize;
    NTSTATUS St;

    if (L->Relocatable) {
        Reloc = L->MinAddr;
        MapSize = L->Span;
    } else {
        Reloc = gLavParams.ZapBase;
        MapSize = gLavParams.ZapSize;
    }
    if (gLavParams.LoadOrder == 1) {
        St = LavCopySegments(Ctx, Reloc, MapSize);          // no TZ call made yet: state stays Idle
        if (!NT_SUCCESS(St)) {
            return St;
        }
    }
    // metadata -> INIT_IMAGE (refreshed every time: TZ gets it as an RW buffer)
    LavCopyToIo((volatile UCHAR *) Ctx->Mdata, LavZapMdt, L->MdataSize);
    LavZeroIo((volatile UCHAR *) Ctx->Mdata + L->MdataSize, Ctx->MdataAlloc - L->MdataSize);
    LavDsb();
    St = LavPasInitImage(gLavParams.PasId, (ULONG64) Ctx->MdataPa.QuadPart, &Ctx->LastSmc);
    Ctx->TzCalls++;
    if (!NT_SUCCESS(St)) {
        LAVLOG("INIT_IMAGE failed %08lx (x0 %llx x1 %llx)\n", St, Ctx->LastSmc.X[0], Ctx->LastSmc.X[1]);
        LavCleanup(Ctx, "INIT_IMAGE");
        return St;
    }
    // MEM_SETUP for relocatable images (mdt_loader.c:283-290): the carve-out, span bytes
    if (L->Relocatable) {
        St = LavPasMemSetup(gLavParams.PasId, gLavParams.ZapBase, L->Span, &Ctx->LastSmc);
        Ctx->TzCalls++;
        if (!NT_SUCCESS(St)) {
            LAVLOG("MEM_SETUP(%llx, %lx) failed %08lx\n", gLavParams.ZapBase, L->Span, St);
            LavCleanup(Ctx, "MEM_SETUP");
            return St;
        }
    }
    if (gLavParams.LoadOrder != 1) {
        St = LavCopySegments(Ctx, Reloc, MapSize);
        if (!NT_SUCCESS(St)) {
            LavCleanup(Ctx, "copy");
            return St;
        }
    }
    Ctx->State = PasLoaded;
    return STATUS_SUCCESS;
}

static NTSTATUS
LavEnsureProbed(_Inout_ PDEVICE_CONTEXT Ctx)
{
    if (!Ctx->Probed) {
        Ctx->ProbeBits = LavScmProbe();
        Ctx->Probed = TRUE;
    }
    return (Ctx->ProbeBits & 3u) ? STATUS_SUCCESS : LAVST(LAVSTG_PROBE, 1);
}

//
// IOCTL_PIL_TZ_LOAD_IMAGE
//
NTSTATUS
LavPasLoad(_Inout_ PDEVICE_CONTEXT Ctx, _Out_ PULONG64 LoadedAt)
{
    NTSTATUS St;
    LAV_SMC_RESULT R;

    *LoadedAt = gLavParams.ZapBase;
    if (gLavParams.DryRun) {
        LAVLOG("LOAD: dry run, no TZ call\n");
        Ctx->ClientLoaded = TRUE;
        return STATUS_SUCCESS;
    }
    if (Ctx->Mdata == NULL) {
        return NT_SUCCESS(Ctx->PrepareStatus) ? LAVST(LAVSTG_REGION, 5) : Ctx->PrepareStatus;   // prepare failed
    }
    if (Ctx->State == PasAuthed && gLavParams.ReloadPolicy != ReloadFull) {
        LAVLOG("LOAD: zap already authenticated, retained (policy %lu)\n", gLavParams.ReloadPolicy);
        Ctx->ClientLoaded = TRUE;
        return STATUS_SUCCESS;
    }
    if (Ctx->State == PasFailed && !gLavParams.RetryAfterFail) {
        // TZ already refused once this boot: do not hammer it from every power-up/restart of qcdxkm.
        // The original failure stays in Diag (LastStatus of that request, LastX0/LastX1).
        LAVLOG("LOAD: an earlier TZ call failed this boot - refused without SMC (RetryAfterFail=0)\n");
        return LAVST(LAVSTG_REQUEST, 0x20);
    }
    // qcdxkm sends AUTH right after LOAD, so check the GPU power here already: a LOAD that cannot be
    // followed by AUTH would only leave a half-initialised PAS session in TZ.
    if (gLavParams.PowerCheck != 0 && !LavGpuPowered(Ctx->PwrRaw) && gLavParams.PowerCheck == 1) {
        return LAVST(LAVSTG_POWER, (Ctx->PwrRaw[0] & BIT31) ? 1 : 2);
    }
    St = LavGuardEnter();
    if (!NT_SUCCESS(St)) {
        return St;
    }
    St = LavEnsureProbed(Ctx);
    if (NT_SUCCESS(St) && Ctx->State != PasIdle) {
        // Anything but Idle means TZ may still own (and XPU-protect) the carve-out: after AUTH it is
        // locked, after a failure its state is unknown. Writing there again is an XPU violation, so
        // a reload is only allowed after a SHUTDOWN that TZ confirmed.
        NTSTATUS Sd = LavPasShutdown(gLavParams.PasId, &R);
        Ctx->TzCalls++;
        Ctx->LastSmc = R;
        LAVLOG("LOAD over state %u: SHUTDOWN first -> %08lx\n", (ULONG) Ctx->State, Sd);
        if (NT_SUCCESS(Sd)) {
            Ctx->State = PasIdle;
        } else {
            Ctx->State = PasFailed;
            St = Sd;                            // no load: the region may still be protected
        }
    }
    if (NT_SUCCESS(St)) {
        St = LavPasFullLoad(Ctx);
    }
    LavGuardLeave();
    if (NT_SUCCESS(St)) {
        Ctx->ClientLoaded = TRUE;
    }
    return St;
}

//
// IOCTL_PIL_TZ_AUTH_IMAGE_AND_RESET (the 4-byte input is uninitialised in qcdxkm and ignored)
//
NTSTATUS
LavPasAuth(_Inout_ PDEVICE_CONTEXT Ctx)
{
    NTSTATUS St;
    ULONG *Raw = Ctx->PwrRaw;

    if (gLavParams.DryRun) {
        LAVLOG("AUTH: dry run, no TZ call\n");
        return STATUS_SUCCESS;
    }
    if (Ctx->State == PasAuthed) {
        if (gLavParams.ReloadPolicy == ReloadResume && Ctx->UnloadedSinceAuth) {
            St = LavGuardEnter();
            if (!NT_SUCCESS(St)) {
                return St;
            }
            St = LavPasSetRemoteState(0, gLavParams.PasId, gLavParams.ResumeAtomic != 0, &Ctx->LastSmc);
            Ctx->TzCalls++;
            LavGuardLeave();
            LAVLOG("AUTH: zap resume -> %08lx\n", St);
            if (NT_SUCCESS(St)) {
                Ctx->UnloadedSinceAuth = FALSE;
            }
            return St;
        }
        LAVLOG("AUTH: already authenticated, nothing to do\n");
        return STATUS_SUCCESS;
    }
    if (Ctx->State != PasLoaded) {
        LAVLOG("AUTH in state %u refused\n", (ULONG) Ctx->State);
        return LAVST(LAVSTG_REQUEST, 0x10 | (ULONG) Ctx->State);
    }
    if (gLavParams.PowerCheck != 0 && !LavGpuPowered(Raw) && gLavParams.PowerCheck == 1) {
        return LAVST(LAVSTG_POWER, (Raw[0] & BIT31) ? 1 : 2);
    }
    St = LavGuardEnter();
    if (!NT_SUCCESS(St)) {
        return St;
    }
    St = LavPasAuthAndReset(gLavParams.PasId, &Ctx->LastSmc);
    Ctx->TzCalls++;
    if (NT_SUCCESS(St)) {
        Ctx->State = PasAuthed;
        Ctx->UnloadedSinceAuth = FALSE;
        LAVLOG("AUTH_AND_RESET ok - zap shader is running\n");
    } else {
        LAVLOG("AUTH_AND_RESET failed %08lx (x0 %llx x1 %llx)\n", St, Ctx->LastSmc.X[0], Ctx->LastSmc.X[1]);
        LavCleanup(Ctx, "AUTH_AND_RESET");
    }
    LavGuardLeave();
    return St;
}

//
// IOCTL_PIL_UNLOAD_IMAGE (qcdxkm ignores the result and clears its "zap loaded" bit anyway)
//
NTSTATUS
LavPasUnload(_Inout_ PDEVICE_CONTEXT Ctx)
{
    NTSTATUS St;
    LAV_SMC_RESULT R;

    Ctx->ClientLoaded = FALSE;
    if (gLavParams.DryRun) {
        LAVLOG("UNLOAD: dry run\n");
        return STATUS_SUCCESS;
    }
    if (gLavParams.ReloadPolicy != ReloadFull) {
        Ctx->UnloadedSinceAuth = (Ctx->State == PasAuthed);
        LAVLOG("UNLOAD: state %u kept in TZ (policy %lu)\n", (ULONG) Ctx->State, gLavParams.ReloadPolicy);
        return STATUS_SUCCESS;
    }
    if (Ctx->State == PasIdle) {
        return STATUS_SUCCESS;
    }
    St = LavGuardEnter();
    if (!NT_SUCCESS(St)) {
        return St;
    }
    St = LavPasShutdown(gLavParams.PasId, &R);
    Ctx->LastSmc = R;
    Ctx->TzCalls++;
    LavGuardLeave();
    Ctx->State = NT_SUCCESS(St) ? PasIdle : PasFailed;
    LAVLOG("UNLOAD: SHUTDOWN -> %08lx\n", St);
    return St;
}
