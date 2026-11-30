// Lav kernel errata for Mu-Silicium KernelErrataPatcher (Snapdragon 660 / lavender), NTOSKRNL only
// (the first image in LoaderBlock->LoadOrderListHead):
//
//  1. LavWFI (generic scan): every WFI (0xD503207F) -> NOP. A core that executes WFI under this
//     firmware is never woken by the generic timer. The ARM ARM allows WFI to complete at once and
//     KiIdleLoop re-enables interrupts right after it, so the patched idle loop just polls.
//
//  2. LavAP (fixed-RVA table for NTOSKRNL 10.0.19041, TimeDateStamp 0xE40AD59B; every original
//     word is verified first - all or nothing):
//     - HalpStartupStub: mask DAIF on entry instead of hanging in "b ." when the firmware entered
//       the AP with IRQs unmasked; log x0 (PSCI context_id) and the entry DAIF at startup page
//       +0xF00 / +0xF08 (read back by LavSDHC);
//     - KeStartAllProcessors: give up waiting for an AP after 3 s (CNTVCT) and take the normal
//       "processor did not start" path, so Windows continues on the CPUs that did start.
//
// ABI (same as the other KEP blobs): x0 = OsLoaderBlock, x1 = KernelAddress - both preserved;
// clobbers x2-x14; no stack; falls through to the next blob / TransferToKernel.
    add   x9, x0, #0x10          // &LoaderBlock->LoadOrderListHead
    ldr   x8, [x9]               // Flink -> KLDR_DATA_TABLE_ENTRY of ntoskrnl
    cmp   x8, x9
    b.eq  9f
    ldr   x2, [x8, #0x30]        // DllBase
    ldr   w4, [x8, #0x40]        // SizeOfImage
    mov   x13, x2
    add   x4, x2, x4
// 2026-11-14: with LAV_KEEP_WFI defined (build_mu_wfi.sh --idle) the scan is left out and the
// kernel keeps its WFI. Tried on the running phone first (the five idle-path WFI were written back
// with the kernel debugger): all 8 cores kept running and the battery went from 334 mA discharge
// to a small charge - the "never woken" behaviour of the single-core days is gone, most likely it
// was the firmware memory map / timer table problems that were fixed later.
.ifndef LAV_KEEP_WFI
    movz  w6, #0x207F
    movk  w6, #0xD503, lsl #16   // wfi
    movz  w7, #0x201F
    movk  w7, #0xD503, lsl #16   // nop
1:  cmp   x2, x4
    b.hs  5f
    ldr   w3, [x2]
    cmp   w3, w6
    b.ne  2f
    str   w7, [x2]
    dc    cvau, x2
    dsb   ish
    ic    ivau, x2
    dsb   ish
2:  add   x2, x2, #4
    b     1b
.endif
5:  adr   x10, 7f                // table: (rva, expected, new) * N
    adr   x11, 8f
    mov   x12, x10
6:  cmp   x12, x11               // pass 1: verify every expected word
    b.hs  61f
    ldr   w3, [x12]
    ldr   w5, [x12, #4]
    ldr   w14, [x13, x3]
    cmp   w14, w5
    b.ne  9f                     // different kernel build: leave it alone
    add   x12, x12, #12
    b     6b
61: mov   x12, x10               // pass 2: apply
62: cmp   x12, x11
    b.hs  9f
    ldr   w3, [x12]
    ldr   w5, [x12, #8]
    add   x14, x13, x3
    str   w5, [x14]
    dc    cvau, x14
    dsb   ish
    ic    ivau, x14
    dsb   ish
    add   x12, x12, #12
    b     62b
    .balign 4
7:
    .include "lav_table.inc"
8:
9:  isb
