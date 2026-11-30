/*
 * lavgpugate.h - per-boot GPU gate for stage 1 (render-only Adreno 512 on SDM660 "lavender").
 * Design: ref\gpu_donor\specs2\install.md section 3.3 / 3.4.
 *
 * Why a per-boot gate and not a failed-boot counter: until SMSS calls NtInitializeRegistry, nt!CmpNoWrite
 * is TRUE and no hive data reaches the disk (CmpFinishSystemHivesLoad+0x6c clears it; it is reached only
 * through NtInitializeRegistry+0x5c -> CmCompleteRegistryInitialization+0xc4). The GPU drivers are PnP
 * demand-start drivers that the kernel loads before SMSS, so a counter written by a boot driver in a boot
 * that then bugchecks is never persisted. The gate therefore keeps NO state: it derives the decision from
 * the BCD load options of THIS boot (one-shot "bcdedit /bootsequence" entry with loadoptions LAVGPU=1)
 * and from one value that only the PC (prepare_gpu_fragment.ps1) writes.
 *
 * Single knob: HKLM\SYSTEM\CurrentControlSet\Services\lavsdhc\Parameters\GpuGate (REG_DWORD)
 *   0 or missing  GPU never enabled (safe default)
 *   1             enabled only on boots whose SystemStartOptions contain "LAVGPU=1"
 *   2             always enabled (steady state, after many good trial boots)
 *
 * Callers:
 *   lavsdhc DriverEntry (boot start, group "System Bus Extender", initialised before every GPU driver):
 *       ULONG diag; BOOLEAN on = LavGpuGateDecide(&diag);
 *       LavGpuGateApplyServices(on, &diag);         // Start of QCDX / qcsmmu := 3 or 4 (in memory)
 *       if (on) { power helper: GPU + SMMU clocks/GDSCs on }   // owned by the power engineer
 *       LavGpuGateSaveDiag(diag);                   // persisted only if this boot reaches SMSS
 *   lavpil StartDevice: if (!LavGpuGateDecide(NULL)) do not enable the PIL interface and fail the start
 *       (no SMC is ever issued on a non-GPU boot; with GPU0._DEP = {MMU1, FPIL} GPU0 is also held).
 */
#pragma once
#include <ntddk.h>

#define LAVGPU_GATE_OFF       0u
#define LAVGPU_GATE_BOOTOPT   1u
#define LAVGPU_GATE_ON        2u

/* diag bits (Parameters\GpuGateLast) */
#define LAVGPU_DIAG_OPTION    0x0001u   /* "LAVGPU=1" found in SystemStartOptions */
#define LAVGPU_DIAG_ENABLED   0x0002u   /* decision: GPU enabled on this boot */
#define LAVGPU_DIAG_MODE_SHIFT 4        /* bits 4..7: GpuGate value (clamped to 0..3) */
#define LAVGPU_DIAG_OPTS_FAIL 0x0100u   /* SystemStartOptions unreadable -> treated as absent */
#define LAVGPU_DIAG_QCDX      0x1000u   /* Services\QCDX exists, Start written */
#define LAVGPU_DIAG_QCSMMU    0x2000u   /* Services\qcsmmu exists, Start written */
#define LAVGPU_DIAG_SET_FAIL  0x4000u   /* a Start write failed */

BOOLEAN  LavGpuGateDecide(_Out_opt_ PULONG Diag);
NTSTATUS LavGpuGateApplyServices(_In_ BOOLEAN Enable, _Inout_opt_ PULONG Diag);
VOID     LavGpuGateSaveDiag(_In_ ULONG Diag);
