//
// gpu_power.h - Adreno 512 (SDM660) power and clock helper for a boot-start Windows driver.
//
// Stage 1 (render-only): the GPU and its SMMU (0x05040000) are switched on once at boot and are
// kept on, at one fixed core clock, for as long as Windows runs. Nobody else touches GPUCC: the
// donor KMD qcdxkm8998 leaves clocks and power to a PEP, and there is no PEP on this phone.
//
// Sources of every register and step: ref\gpu_donor\specs2\power.md (Linux mainline gdsc.c,
// gpucc-sdm660.c, gcc-sdm660.c, clk-alpha-pll.c, clk-rcg2.c, clk-branch.c and the Xiaomi
// lavender-q-oss kernel: gpucc-sdm660.c, gdsc-regulator.c, msm_gfx_ldo.c, kgsl_pwrctrl.c,
// adreno_a5xx.c, sdm660-gpu.dtsi, msm-gdsc-660.dtsi, sdm660-regulator.dtsi).
//
// Self-contained: needs only <ntddk.h>. Call at IRQL == PASSIVE_LEVEL (it maps registers with
// MmMapIoSpaceEx and busy-waits with KeStallExecutionProcessor, at most a few ms per call).
// Calls are serialised internally; a second concurrent caller gets STATUS_DEVICE_BUSY.
//
#pragma once
#include <ntddk.h>

//
// Compile-time options (define before including, or on the compiler command line).
//
#ifndef LAV_GPU_MAX_KHZ
#define LAV_GPU_MAX_KHZ         266000  // stage 1 ceiling. 370000 = SVS, only after the checks in power.md 6.5
#endif
#ifndef LAV_GPU_ENABLE_GPLL0
#define LAV_GPU_ENABLE_GPLL0    0       // 1 = also allow 240000 / 200000 kHz from GCC GPLL0 (not in any Qualcomm table)
#endif
#ifndef LAV_GPU_ENABLE_RBCPR
#define LAV_GPU_ENABLE_RBCPR    1       // gpucc_rbcpr_clk on, as both Linux drivers list it for the GPU
#endif
#ifndef LAV_GPU_FIX_BHS
#define LAV_GPU_FIX_BHS         1       // put the GFX LDO block back to "BHS under GDSC control" if found otherwise (GX off only)
#endif
#ifndef LAV_GPU_STATUS_EXTRA
#define LAV_GPU_STATUS_EXTRA    0       // 1 = LavGpuStatus also reads TCSR mem-acc, QFPROM speed bin, SMMU IDR0
#endif                                  //     (enable after the same reads were done once with kd, see power_kd.txt R18-R21)

//
// LavGpuSetFixedClock() accepts exactly these values (kHz). Anything above LAV_GPU_MAX_KHZ is refused.
//
#define LAV_GPU_KHZ_XO          19200   // RCG on XO, no PLL
#define LAV_GPU_KHZ_160         160000  // GPU PLL 640 MHz, PLL post-div 2, RCG /2   (MinSVS)
#define LAV_GPU_KHZ_266         266000  // GPU PLL 532 MHz, RCG /2                   (LowSVS) <- recommended stage 1
#define LAV_GPU_KHZ_370         370000  // GPU PLL 740 MHz, RCG /2                   (SVS)    <- later step
#define LAV_GPU_KHZ_GPLL0_240   240000  // GPLL0 600 MHz, RCG /2.5 (only with LAV_GPU_ENABLE_GPLL0)
#define LAV_GPU_KHZ_GPLL0_200   200000  // GPLL0 600 MHz, RCG /3   (only with LAV_GPU_ENABLE_GPLL0)

//
// Progress codes (LAV_GPU_STATUS.Step and gLavGpuTrace[0]); an error is 0xE0 | step-that-failed.
//
#define LAV_GPU_STEP_MAPPED     0x01
#define LAV_GPU_STEP_GCC        0x02    // gcc_gpu_cfg_ahb + gcc_bimc_gfx running
#define LAV_GPU_STEP_CXO        0x03    // gpucc_cxo_clk running
#define LAV_GPU_STEP_CX         0x04    // GPU CX GDSC on
#define LAV_GPU_STEP_ROOT       0x05    // gfx3d RCG root forced on (ROOT_EN) with a running source
#define LAV_GPU_STEP_BHS        0x06    // GFX LDO block checked (BHS under GDSC control)
#define LAV_GPU_STEP_GX         0x07    // GPU GX GDSC on
#define LAV_GPU_STEP_RBBMTIMER  0x08
#define LAV_GPU_STEP_RBCPR      0x09
#define LAV_GPU_STEP_MEMCLK     0x0A    // gcc_gpu_bimc_gfx running
#define LAV_GPU_STEP_CORECLK    0x0B    // gpucc_gfx3d_clk running (+RETAIN_MEM/PERIPH)
#define LAV_GPU_STEP_DONE       0x0C    // RBBM_STATUS read back without hanging
#define LAV_GPU_STEP_PLL        0x10    // LavGpuSetFixedClock: PLL locked
#define LAV_GPU_STEP_SWITCHED   0x11    // LavGpuSetFixedClock: RCG on the new source
#define LAV_GPU_STEP_ERROR      0xE0

typedef struct _LAV_GPU_STATUS {
    ULONG    Step;                  // last LAV_GPU_STEP_* reached by the last PowerOn/SetFixedClock call
    NTSTATUS LastStatus;
    ULONG    Flags;                 // LAV_GPU_FLAG_*
    ULONG    Gfx3dKhz;              // decoded from RCG + PLL registers (0 = unknown)
    // GCC (0x00100000)
    ULONG    GccGpuCfgAhbCbcr;      // 0x00171004  bit0 EN, bit31 CLK_OFF
    ULONG    GccGpuBimcGfxCbcr;     // 0x00171010
    ULONG    GccGpuMisc;            // 0x00171028  (Xiaomi kernel sets bits 1:0 = 3)
    ULONG    GccBimcGfxCbcr;        // 0x0017106C
    ULONG    GccGpll0Vote;          // 0x0015200C  bit4 gcc_gpu_gpll0_clk, bit3 gcc_gpu_gpll0_div_clk
    // GPUCC (0x05065000)
    ULONG    Pll[2][10];            // GPU_PLL0 0x05065000 / GPU_PLL1 0x05065040: MODE, L, ALPHA, ALPHA_U,
                                    // USER_CTL, USER_CTL_U, CONFIG_CTL, TEST_CTL, TEST_CTL_U, STATUS
    ULONG    GpuDebugMux;           // 0x05065120
    ULONG    GxDomainMisc;          // 0x05065130  bit0 GMEM_CLAMP_IO, bit4 GMEM_RESET
    ULONG    CxBcr;                 // 0x05066000
    ULONG    CxGdscr;               // 0x05066004
    ULONG    CxGdsHwCtrl;           // 0x05066008  bit31 = CX power status
    ULONG    CxoCbcr;               // 0x05066020
    ULONG    RbcprCmd, RbcprCfg, RbcprCbcr;          // 0x05066030 / 0x05066034 / 0x05066054
    ULONG    Gfx3dCmd, Gfx3dCfg;    // 0x05066070 / 0x05066074
    ULONG    GxBcr;                 // 0x05066090
    ULONG    GxGdscr;               // 0x05066094
    ULONG    Gfx3dCbcr;             // 0x05066098
    ULONG    RbbmTimerCmd, RbbmTimerCfg, RbbmTimerCbcr;   // 0x050660B0 / 0x050660B4 / 0x050660D0
    ULONG    LdoPwrSwitchCtl;       // 0x0506E01C
    ULONG    LdoPwrSwitchStatus;    // 0x0506E028
    // Only when it is safe to read them (see Flags)
    ULONG    GpuReg2;               // 0x05000008  (0x02372482 measured)
    ULONG    RbbmStatus;            // 0x050013D4
    ULONG    SmmuIdr0;              // 0x05040020  (LAV_GPU_STATUS_EXTRA)
    ULONG    MemAccSel;             // 0x01FCF004  bit0 (LAV_GPU_STATUS_EXTRA)
    ULONG    SpeedBin;              // QFPROM 0x007841A0 bits 28:21 (LAV_GPU_STATUS_EXTRA)
} LAV_GPU_STATUS, *PLAV_GPU_STATUS;

#define LAV_GPU_FLAG_GPUCC_OK   0x0001  // gcc_gpu_cfg_ahb running -> GPUCC was read
#define LAV_GPU_FLAG_CX_ON      0x0002
#define LAV_GPU_FLAG_GX_ON      0x0004
#define LAV_GPU_FLAG_CORE_ON    0x0008  // gfx3d branch running
#define LAV_GPU_FLAG_GPU_READ   0x0010  // GpuReg2 / RbbmStatus valid
#define LAV_GPU_FLAG_SMMU_READ  0x0020
#define LAV_GPU_FLAG_EXTRA_READ 0x0040
#define LAV_GPU_FLAG_BHS_FIXED  0x0100  // the LDO block had to be put back to BHS mode
#define LAV_GPU_FLAG_BHS_ODD    0x0200  // LDO block not in BHS-under-GDSC mode while GX was already on (left alone)
#define LAV_GPU_FLAG_CX_GDSCR   0x0400  // CX on according to GDSCR bit31 only (GDS_HW_CTRL never showed it)
#define LAV_GPU_FLAG_WARN_RCG   0x0800  // an RCG update did not complete in time (rbbmtimer / rbcpr)
#define LAV_GPU_FLAG_WARN_HALT  0x1000  // a branch kept CLK_OFF=1 after enable (non-fatal ones)

//
// kd: dd <driver>!gLavGpuTrace L14   (0x14 = 20 entries, filled at the end of every PowerOn/SetFixedClock)
//  [0] step  [1] NTSTATUS  [2] CX GDSCR  [3] CX GDS_HW_CTRL  [4] GX GDSCR  [5] gfx3d CMD  [6] gfx3d CFG
//  [7] gfx3d CBCR  [8] PLL0 MODE  [9] PLL1 MODE  [10] LDO PWRSWITCH_CTL  [11] LDO PWRSWITCH_STATUS
//  [12] RBBM_STATUS  [13] GPU reg 2  [14] LAV_GPU_FLAG_* of the last PowerOn  [15] call counter
//  [16] kHz requested by the last SetFixedClock  [17] gfx3d kHz decoded from the registers
//  [18] GCC gpu_cfg_ahb CBCR  [19] GCC gpu_bimc_gfx CBCR
//
#define LAV_GPU_TRACE_N 20
extern volatile ULONG gLavGpuTrace[LAV_GPU_TRACE_N];

//
// Bring the GPU from whatever the boot chain (or an earlier call) left to "ready for qcdxkm":
// GCC interface/memory clocks, gpucc_cxo, CX GDSC, gfx3d RCG root on XO, GX GDSC, rbbmtimer,
// rbcpr, gcc_gpu_bimc_gfx, gfx3d branch with RETAIN_MEM/RETAIN_PERIPH. Core clock = XO 19.2 MHz
// unless an earlier LavGpuSetFixedClock() already moved it. Idempotent: never resets a GX domain
// that is already powered, never powers anything down.
//
NTSTATUS LavGpuPowerOn(VOID);

//
// Move gfx3d_clk_src to one fixed rate (see LAV_GPU_KHZ_*). PLL rates: the GPU PLL that is NOT
// feeding the RCG is reprogrammed and locked first, then the RCG switches glitch-free (both
// sources running, ROOT_EN forced), then the previously used PLL is switched off.
// Needs only gcc_gpu_cfg_ahb + gpucc_cxo (it makes sure of both); the GX domain may be on or off.
//
NTSTATUS LavGpuSetFixedClock(_In_ ULONG Khz);

//
// Read back everything above without changing anything. Never touches a register whose
// access could hang the bus: GPUCC only when gcc_gpu_cfg_ahb runs, GPU core registers only when
// CX+GX are on and the gfx3d branch runs, SMMU only when CX is on and its three clocks run.
//
NTSTATUS LavGpuStatus(_Out_ PLAV_GPU_STATUS St);

//
// Debug only (~15 ms busy wait): measure a clock with the GCC debug counter (Xiaomi clk-debug.c).
// Which: 0 = gpucc_gfx3d_clk, 1 = gcc_bimc_gfx_clk, 2 = bimc_clk (DDR controller). Returns kHz, 0 = off/failed.
//
#define LAV_GPU_MEASURE_GFX3D   0
#define LAV_GPU_MEASURE_BIMCGFX 1
#define LAV_GPU_MEASURE_BIMC    2
ULONG LavGpuMeasureKhz(_In_ ULONG Which);

//
// Release the register mappings (driver unload only; the hardware stays as it is).
//
VOID LavGpuUnmap(VOID);
