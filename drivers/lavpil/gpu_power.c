//
// gpu_power.c - Adreno 512 (SDM660 "lavender") power / clock bring-up for Windows, stage 1.
//
// What it does, in this order (the reasoning, with file:line evidence, is in specs2\power.md):
//
//   GCC   gcc_gpu_cfg_ahb_clk 0x00171004 (gates every GPUCC/GPU/SMMU register access)
//         gcc_bimc_gfx_clk    0x0017106C (Xiaomi gcc-sdm660.c keeps it on all the time)
//   GPUCC gpucc_cxo_clk       0x05066020 (XO into GPUCC: PLL reference, RCG XO input)
//         GPU CX GDSC         0x05066004, status 0x05066008 bit31
//         gfx3d RCG root      0x05066070 ROOT_EN with a running source (Xiaomi force-enable-root-clk)
//         GFX LDO block       0x0506E01C must be "BHS under GDSC control" (Xiaomi msm_gfx_ldo.c)
//         GPU GX GDSC         BCR 0x05066090 pulse, GMEM_RESET pulse + unclamp 0x05065130,
//                             GDSCR 0x05066094 SW_COLLAPSE=0, poll bit31
//         rbbmtimer           RCG 0x050660B0 = XO, branch 0x050660D0
//         rbcpr (optional)    RCG 0x05066030 = XO, branch 0x05066054
//   GCC   gcc_gpu_bimc_gfx_clk 0x00171010 (GPU/SMMU -> BIMC path)
//   GPUCC gpucc_gfx3d_clk     0x05066098 RETAIN_MEM|RETAIN_PERIPH, then EN, poll CLK_OFF=0
//
// and, separately, LavGpuSetFixedClock(): GPU_PLL0/1 (alpha PLL at 0x05065000 / 0x05065040,
// CONFIG_CTL 0x4001055B) locked at 2 x F, gfx3d RCG switched to it with divider 2.
//
// Register access: MmMapIoSpaceEx(PAGE_NOCACHE) + READ/WRITE_REGISTER_ULONG (DSB on ARM64).
// Every write is read back before any delay, so the delay starts after the write landed.
//
#include <ntddk.h>
#include "gpu_power.h"

// ------------------------------------------------------------------------------------------
// Physical addresses
// ------------------------------------------------------------------------------------------
#define GCC_GPU_PAGE            0x00171000ULL
#define  GCC_GPU_CFG_AHB_CBCR   0x004
#define  GCC_GPU_BIMC_GFX_CBCR  0x010
#define  GCC_GPU_MISC           0x028
#define  GCC_BIMC_GFX_CBCR      0x06C
#define GCC_VOTE_PAGE           0x00152000ULL
#define  GCC_GPLL0_VOTE         0x00C           // bit4 gcc_gpu_gpll0_clk, bit3 gcc_gpu_gpll0_div_clk
#define   GCC_GPU_GPLL0_EN      0x10u
#define GCC_DBG_PAGE            0x00162000ULL   // GCC base 0x00100000 + 0x62000 (Xiaomi dtsi clock_debug)
#define  GCC_DEBUG_CLK_CTL      0x000
#define  GCC_FRQ_MEASURE_CTL    0x004
#define  GCC_FRQ_MEASURE_STATUS 0x008
#define GCC_XO4_PAGE            0x00143000ULL
#define  GCC_XO_DIV4_CBCR       0x008

#define GPUCC_PHYS              0x05065000ULL
#define GPUCC_SIZE              0xA000          // 0x05065000..0x0506EFFF (GFX LDO block at +0x9000)
#define  GPU_PLL0               0x0000
#define  GPU_PLL1               0x0040
#define   PLL_MODE              0x00
#define   PLL_L_VAL             0x04
#define   PLL_ALPHA_VAL         0x08
#define   PLL_ALPHA_VAL_U       0x0C
#define   PLL_USER_CTL          0x10
#define   PLL_CONFIG_CTL        0x18
#define  GPU_DEBUG_MUX          0x0120
#define  GPU_GX_DOMAIN_MISC     0x0130
#define  GPU_CX_BCR             0x1000
#define  GPU_CX_GDSCR           0x1004
#define  GPU_CX_GDS_HW_CTRL     0x1008
#define  GPUCC_CXO_CBCR         0x1020
#define  RBCPR_CMD_RCGR         0x1030
#define  RBCPR_CBCR             0x1054
#define  GFX3D_CMD_RCGR         0x1070
#define  GPU_GX_BCR             0x1090
#define  GPU_GX_GDSCR           0x1094
#define  GFX3D_CBCR             0x1098
#define  RBBMTIMER_CMD_RCGR     0x10B0
#define  RBBMTIMER_CBCR         0x10D0
#define  LDO_PWRSWITCH_CTL      0x901C          // 0x0506E01C
#define  LDO_PWRSWITCH_STATUS   0x9028          // 0x0506E028

#define GPU_PHYS                0x05000000ULL   // read only for status, and only when clocked
#define  GPU_REG2               0x0008
#define  A5XX_RBBM_STATUS       0x13D4
#define SMMU_PHYS               0x05040000ULL
#define  SMMU_IDR0              0x0020
#define TCSR_MEMACC_PAGE        0x01FCF000ULL
#define  TCSR_MEMACC            0x004
#define QFPROM_PAGE             0x00784000ULL
#define  QFPROM_GPU_SPEED_BIN   0x1A0           // 0x00780000 + 0x41A0, bits 28:21

// ------------------------------------------------------------------------------------------
// Bits
// ------------------------------------------------------------------------------------------
#define CBCR_EN                 0x00000001u
#define CBCR_HWCG               0x00000002u
#define CBCR_ARES               0x00000004u
#define CBCR_RETAIN_PERIPH      0x00002000u     // FORCE_MEM_PERIPH_ON
#define CBCR_RETAIN_MEM         0x00004000u     // FORCE_MEM_CORE_ON
#define CBCR_NOC_FSM_MASK       0x70000000u
#define CBCR_NOC_FSM_ON         0x20000000u
#define CBCR_CLK_OFF            0x80000000u

#define GDSC_SW_COLLAPSE        0x00000001u
#define GDSC_HW_CONTROL         0x00000002u
#define GDSC_SW_OVERRIDE        0x00000004u
#define GDSC_CLK_DIS_WAIT_MASK  0x0000F000u     // [15:12], mainline gdsc_init() writes 2 (gdsc.c:439-453)
#define GDSC_CLK_DIS_WAIT_2     0x00002000u     // also the value read on a cold boot (0x00222001)
#define GDSC_PWR_ON             0x80000000u
#define BCR_BLK_ARES            0x00000001u
#define GMEM_CLAMP_IO           0x00000001u
#define GMEM_RESET              0x00000010u

#define RCG_UPDATE              0x00000001u
#define RCG_ROOT_EN             0x00000002u
#define RCG_ROOT_OFF            0x80000000u
#define RCG_CFG                 0x4             // CFG_RCGR = CMD_RCGR + 4
#define RCG_CFG_MASK            0x0000371Fu     // SRC_DIV[4:0], SRC_SEL[10:8], MODE[13:12]
#define RCG_SRC_XO              0
#define RCG_SRC_PLL0            1
#define RCG_SRC_PLL1            3
#define RCG_SRC_GPLL0           5
#define RCG_DIV_1               1               // 2*1-1
#define RCG_CFG_XO              ((RCG_SRC_XO << 8) | RCG_DIV_1)

#define PLL_OUTCTRL             0x00000001u
#define PLL_BYPASSNL            0x00000002u
#define PLL_RESET_N             0x00000004u
#define PLL_VOTE_FSM_ENA        0x00100000u
#define PLL_VOTE_FSM_RESET      0x00200000u
#define PLL_LOCK_DET            0x80000000u
#define PLL_RUNNING             (PLL_OUTCTRL | PLL_BYPASSNL | PLL_RESET_N)
#define PLL_USER_MASK           0x01300F01u     // main out bit0, post-div [11:8], VCO [21:20], alpha_en bit24
#define PLL_ALPHA_EN            0x01000000u
#define PLL_CONFIG_CTL_VAL      0x4001055Bu     // gpucc-sdm660.c (both kernels)

#define LDO_BHS_UNDER_SW_CTL    0x00000001u
#define LDO_BHS_EN_FEW          0x00000002u
#define LDO_BHS_EN_REST         0x00000004u
#define LDO_UNDER_SW_CTRL       0x00000010u
#define LDO_ACK_SW_OVR          0x00000100u
#define LDO_PWR_SRC_SEL         0x00000200u     // 1 = LDO, 0 = BHS
#define LDO_CLAMP_IO            0x80000000u
#define LDO_NOT_BHS_MASK        (LDO_BHS_UNDER_SW_CTL | LDO_ACK_SW_OVR | LDO_PWR_SRC_SEL | LDO_CLAMP_IO)

#define DBG_CNT_EN              0x00100000u
#define DBG_CNT_DONE            0x02000000u
#define DBG_CNT_MASK            0x01FFFFFFu

// Timeouts (microseconds)
#define T_BRANCH_US             200             // clk-branch.c (both kernels)
#define T_RCG_US                500             // clk-rcg2.c update_config / force enable
#define T_CX_US                 4000            // Xiaomi msm-gdsc-660.dtsi qcom,gds-timeout=2000, polled twice
#define T_GX_US                 2000            // mainline gdsc.c STATUS_POLL_TIMEOUT_US (Xiaomi: 100)
#define T_PLL_LOCK_US           1500            // mainline clk-alpha-pll.c wait_for_pll (Xiaomi: 100)

// ------------------------------------------------------------------------------------------
// Frequency table (power.md 6.2; PLL values computed like Xiaomi clk-alpha-pll.c, pllcalc.py)
// ------------------------------------------------------------------------------------------
typedef struct _LAV_GPU_FREQ {
    ULONG Khz;
    UCHAR Src;          // RCG_SRC_*; PLL entries use RCG_SRC_PLL0 as "any GPU PLL"
    UCHAR Div;          // CFG SRC_DIV field (2*div-1)
    ULONG L, Alpha, AlphaU, UserCtl;
} LAV_GPU_FREQ;

static const LAV_GPU_FREQ gLavGpuFreq[] = {
    { LAV_GPU_KHZ_XO,  RCG_SRC_XO,   RCG_DIV_1, 0, 0, 0, 0 },
    { LAV_GPU_KHZ_160, RCG_SRC_PLL0, 3, 0x21, 0x55555600, 0x55, 0x01200101 },  // 640 MHz VCO, post-div 2
    { LAV_GPU_KHZ_266, RCG_SRC_PLL0, 3, 0x1B, 0x55555600, 0xB5, 0x01200001 },  // 532 MHz
    { LAV_GPU_KHZ_370, RCG_SRC_PLL0, 3, 0x26, 0xAAAAAB00, 0x8A, 0x01200001 },  // 740 MHz
#if LAV_GPU_ENABLE_GPLL0
    { LAV_GPU_KHZ_GPLL0_240, RCG_SRC_GPLL0, 4, 0, 0, 0, 0 },                   // 600 / 2.5
    { LAV_GPU_KHZ_GPLL0_200, RCG_SRC_GPLL0, 5, 0, 0, 0, 0 },                   // 600 / 3
#endif
};

// ------------------------------------------------------------------------------------------
// State
// ------------------------------------------------------------------------------------------
volatile ULONG gLavGpuTrace[LAV_GPU_TRACE_N];

static volatile ULONG *gGcc;        // 0x00171000
static volatile ULONG *gVote;       // 0x00152000
static volatile ULONG *gCc;         // 0x05065000, GPUCC_SIZE
static LONG gLavGpuBusy;

static __forceinline ULONG
Rd(_In_ volatile ULONG *Base, _In_ ULONG Off)
{
    return READ_REGISTER_ULONG((volatile ULONG *)((volatile UCHAR *) Base + Off));
}

static __forceinline VOID
Wr(_In_ volatile ULONG *Base, _In_ ULONG Off, _In_ ULONG Val)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)((volatile UCHAR *) Base + Off), Val);
    (VOID) READ_REGISTER_ULONG((volatile ULONG *)((volatile UCHAR *) Base + Off));   // posted write landed
}

static BOOLEAN
Poll(_In_ volatile ULONG *Base, _In_ ULONG Off, _In_ ULONG Mask, _In_ ULONG Want, _In_ ULONG Us)
{
    ULONG I;
    for (I = 0; I < Us; I++) {
        if ((Rd(Base, Off) & Mask) == Want) {
            return TRUE;
        }
        KeStallExecutionProcessor(1);
    }
    return (BOOLEAN)((Rd(Base, Off) & Mask) == Want);
}

static volatile ULONG *
MapPhys(_In_ ULONGLONG Pa, _In_ SIZE_T Len)
{
    PHYSICAL_ADDRESS P;
    P.QuadPart = (LONGLONG) Pa;
    return (volatile ULONG *) MmMapIoSpaceEx(P, Len, PAGE_READWRITE | PAGE_NOCACHE);
}

static VOID
Unmap(_In_opt_ volatile ULONG *Va, _In_ SIZE_T Len)
{
    if (Va != NULL) {
        MmUnmapIoSpace((PVOID) Va, Len);
    }
}

static BOOLEAN
LavEnter(VOID)
{
    if (KeGetCurrentIrql() > DISPATCH_LEVEL) {
        return FALSE;
    }
    return (BOOLEAN)(InterlockedCompareExchange(&gLavGpuBusy, 1, 0) == 0);
}

static VOID
LavLeave(VOID)
{
    InterlockedExchange(&gLavGpuBusy, 0);
}

static BOOLEAN
LavMapCore(VOID)
{
    if (gGcc == NULL)  gGcc  = MapPhys(GCC_GPU_PAGE, PAGE_SIZE);
    if (gVote == NULL) gVote = MapPhys(GCC_VOTE_PAGE, PAGE_SIZE);
    if (gCc == NULL)   gCc   = MapPhys(GPUCC_PHYS, GPUCC_SIZE);
    return (BOOLEAN)(gGcc != NULL && gVote != NULL && gCc != NULL);
}

VOID
LavGpuUnmap(VOID)
{
    if (!LavEnter()) {
        return;
    }
    Unmap(gGcc, PAGE_SIZE);  gGcc = NULL;
    Unmap(gVote, PAGE_SIZE); gVote = NULL;
    Unmap(gCc, GPUCC_SIZE);  gCc = NULL;
    LavLeave();
}

static BOOLEAN
BranchRunning(_In_ ULONG V)
{
    // clk-branch.c clk_branch2_check_halt(): CLK_OFF clear, or NoC FSM reports ON
    return (BOOLEAN)(((V & CBCR_CLK_OFF) == 0) || ((V & CBCR_NOC_FSM_MASK) == CBCR_NOC_FSM_ON));
}

//
// clk_branch_enable(): set EN, voted branches wait 5 us first (Xiaomi clk-branch.c), then poll
// CLK_OFF for 200 us. A branch in hardware clock-gating mode has no meaningful halt bit.
//
static BOOLEAN
BranchEnable(_In_ volatile ULONG *Base, _In_ ULONG Off, _In_ BOOLEAN Voted)
{
    ULONG V = Rd(Base, Off);
    ULONG I;

    if ((V & CBCR_EN) == 0) {
        Wr(Base, Off, V | CBCR_EN);
    }
    if (Voted) {
        KeStallExecutionProcessor(5);
    }
    for (I = 0; I <= T_BRANCH_US; I++) {
        V = Rd(Base, Off);
        if ((V & CBCR_HWCG) || BranchRunning(V)) {
            return TRUE;
        }
        KeStallExecutionProcessor(1);
    }
    return FALSE;
}

//
// RCG2 helpers (clk-rcg2.c): force the root on (ROOT_EN, wait ROOT_OFF=0), latch a new CFG
// (UPDATE, wait until hardware clears it).
//
static BOOLEAN
RcgRootOn(_In_ ULONG Cmd)
{
    ULONG C = Rd(gCc, Cmd);
    if ((C & RCG_ROOT_EN) == 0) {
        Wr(gCc, Cmd, C | RCG_ROOT_EN);
    }
    return Poll(gCc, Cmd, RCG_ROOT_OFF, 0, T_RCG_US);
}

static BOOLEAN
RcgSetCfg(_In_ ULONG Cmd, _In_ ULONG NewCfg)
{
    ULONG Cfg = Rd(gCc, Cmd + RCG_CFG);
    Wr(gCc, Cmd + RCG_CFG, (Cfg & ~RCG_CFG_MASK) | (NewCfg & RCG_CFG_MASK));
    Wr(gCc, Cmd, Rd(gCc, Cmd) | RCG_UPDATE);
    if (!Poll(gCc, Cmd, RCG_UPDATE, 0, T_RCG_US)) {
        return FALSE;
    }
    return (BOOLEAN)((Rd(gCc, Cmd + RCG_CFG) & RCG_CFG_MASK) == (NewCfg & RCG_CFG_MASK));
}

static BOOLEAN
PllRunning(_In_ ULONG Pll)
{
    ULONG M = Rd(gCc, Pll + PLL_MODE);
    return (BOOLEAN)(((M & PLL_RUNNING) == PLL_RUNNING) && (M & PLL_LOCK_DET));
}

static BOOLEAN
SourceRunning(_In_ ULONG Sel)
{
    switch (Sel) {
    case RCG_SRC_XO:    return TRUE;
    case RCG_SRC_PLL0:  return PllRunning(GPU_PLL0);
    case RCG_SRC_PLL1:  return PllRunning(GPU_PLL1);
    case RCG_SRC_GPLL0: return (BOOLEAN)((Rd(gVote, GCC_GPLL0_VOTE) & GCC_GPU_GPLL0_EN) != 0);
    default:            return FALSE;
    }
}

//
// clk_alpha_pll_disable() (both kernels): OUTCTRL off, 1 us, then RESET_N and BYPASSNL off.
//
static VOID
PllOff(_In_ ULONG Pll)
{
    ULONG M = Rd(gCc, Pll + PLL_MODE);
    if (M & PLL_OUTCTRL) {
        Wr(gCc, Pll + PLL_MODE, M & ~PLL_OUTCTRL);
        KeStallExecutionProcessor(1);
    }
    M = Rd(gCc, Pll + PLL_MODE);
    Wr(gCc, Pll + PLL_MODE, M & ~(PLL_RESET_N | PLL_BYPASSNL));
}

//
// clk_alpha_pll_configure() + clk_alpha_pll_set_rate() + clk_alpha_pll_enable().
// The caller guarantees the RCG does not select this PLL.
//
static NTSTATUS
PllProgram(_In_ ULONG Pll, _In_ const LAV_GPU_FREQ *F)
{
    ULONG M;

    PllOff(Pll);
    M = Rd(gCc, Pll + PLL_MODE);
    if (M & (PLL_VOTE_FSM_ENA | PLL_VOTE_FSM_RESET)) {          // neither kernel runs the GPU PLLs in FSM mode
        Wr(gCc, Pll + PLL_MODE, M & ~(PLL_VOTE_FSM_ENA | PLL_VOTE_FSM_RESET));
    }
    Wr(gCc, Pll + PLL_L_VAL, F->L);
    Wr(gCc, Pll + PLL_ALPHA_VAL, F->Alpha);
    Wr(gCc, Pll + PLL_ALPHA_VAL_U, F->AlphaU);
    Wr(gCc, Pll + PLL_CONFIG_CTL, PLL_CONFIG_CTL_VAL);
    Wr(gCc, Pll + PLL_USER_CTL, (Rd(gCc, Pll + PLL_USER_CTL) & ~PLL_USER_MASK) | F->UserCtl);

    Wr(gCc, Pll + PLL_MODE, Rd(gCc, Pll + PLL_MODE) | PLL_BYPASSNL);
    KeStallExecutionProcessor(5);                               // "H/W requires a 5us delay"
    Wr(gCc, Pll + PLL_MODE, Rd(gCc, Pll + PLL_MODE) | PLL_RESET_N);
    if (!Poll(gCc, Pll + PLL_MODE, PLL_LOCK_DET, PLL_LOCK_DET, T_PLL_LOCK_US)) {
        PllOff(Pll);
        return STATUS_IO_TIMEOUT;
    }
    Wr(gCc, Pll + PLL_MODE, Rd(gCc, Pll + PLL_MODE) | PLL_OUTCTRL);
    return STATUS_SUCCESS;
}

static ULONG
DecodeKhz(_In_ ULONG Cfg, _In_ const ULONG (*Pll)[10], _In_ ULONG Vote)
{
    ULONG Sel = (Cfg >> 8) & 7, Div = Cfg & 0x1F, Pd, Shift = 0;
    ULONGLONG Hz, A40;
    const ULONG *P;

    switch (Sel) {
    case RCG_SRC_XO:
        Hz = 19200000ULL;
        break;
    case RCG_SRC_PLL0:
    case RCG_SRC_PLL1:
        P = Pll[(Sel == RCG_SRC_PLL0) ? 0 : 1];
        if ((P[0] & PLL_RUNNING) != PLL_RUNNING) {
            return 0;
        }
        A40 = (P[4] & PLL_ALPHA_EN) ? ((((ULONGLONG)(P[3] & 0xFF)) << 32) | P[2]) : 0;
        Hz = 19200000ULL * (P[1] & 0xFFFF) + ((19200000ULL * (A40 >> 8)) >> 32);
        Pd = (P[4] >> 8) & 0xF;
        while (Pd) { Shift++; Pd >>= 1; }                      // >> fls(post_div), clk-alpha-pll.c
        Hz >>= Shift;
        break;
    case RCG_SRC_GPLL0:
        if ((Vote & GCC_GPU_GPLL0_EN) == 0) {
            return 0;
        }
        Hz = 600000000ULL;
        break;
    default:
        return 0;
    }
    if (Div) {
        Hz = Hz * 2 / (Div + 1);
    }
    return (ULONG)(Hz / 1000);
}

static VOID
Trace(_In_ ULONG Step, _In_ NTSTATUS St)
{
    ULONG Pll[2][10], P, I;

    gLavGpuTrace[0] = Step;
    gLavGpuTrace[1] = (ULONG) St;
    if (gGcc != NULL) {
        gLavGpuTrace[18] = Rd(gGcc, GCC_GPU_CFG_AHB_CBCR);
        gLavGpuTrace[19] = Rd(gGcc, GCC_GPU_BIMC_GFX_CBCR);
    }
    if (gCc != NULL && gGcc != NULL && gVote != NULL && BranchRunning(Rd(gGcc, GCC_GPU_CFG_AHB_CBCR))) {
        for (P = 0; P < 2; P++) {
            for (I = 0; I < 10; I++) {
                Pll[P][I] = Rd(gCc, (P ? GPU_PLL1 : GPU_PLL0) + I * 4);
            }
        }
        gLavGpuTrace[17] = DecodeKhz(Rd(gCc, GFX3D_CMD_RCGR + RCG_CFG), (const ULONG (*)[10]) Pll,
                                     Rd(gVote, GCC_GPLL0_VOTE));
        gLavGpuTrace[2]  = Rd(gCc, GPU_CX_GDSCR);
        gLavGpuTrace[3]  = Rd(gCc, GPU_CX_GDS_HW_CTRL);
        gLavGpuTrace[4]  = Rd(gCc, GPU_GX_GDSCR);
        gLavGpuTrace[5]  = Rd(gCc, GFX3D_CMD_RCGR);
        gLavGpuTrace[6]  = Rd(gCc, GFX3D_CMD_RCGR + RCG_CFG);
        gLavGpuTrace[7]  = Rd(gCc, GFX3D_CBCR);
        gLavGpuTrace[8]  = Rd(gCc, GPU_PLL0 + PLL_MODE);
        gLavGpuTrace[9]  = Rd(gCc, GPU_PLL1 + PLL_MODE);
        gLavGpuTrace[10] = Rd(gCc, LDO_PWRSWITCH_CTL);
        gLavGpuTrace[11] = Rd(gCc, LDO_PWRSWITCH_STATUS);
    }
}

#define FAIL(step, st) do { Step = LAV_GPU_STEP_ERROR | (step); Status = (st); goto out; } while (0)

//
// GCC interface clocks + gpucc_cxo. Shared by PowerOn and SetFixedClock.
//
static NTSTATUS
LavBase(_Out_ PULONG Step)
{
    //
    // gcc_gpu_cfg_ahb_clk: "This clock is used for all GPUCC register access" (Xiaomi
    // gcc-sdm660.c:2753). Nothing in 0x0504xxxx-0x0506xxxx may be touched before it runs.
    //
    if (!BranchEnable(gGcc, GCC_GPU_CFG_AHB_CBCR, TRUE)) {
        *Step = LAV_GPU_STEP_ERROR | LAV_GPU_STEP_GCC;
        return STATUS_DEVICE_NOT_READY;
    }
    (VOID) BranchEnable(gGcc, GCC_BIMC_GFX_CBCR, TRUE);        // checked again before the core clock
    *Step = LAV_GPU_STEP_GCC;

    if (!BranchEnable(gCc, GPUCC_CXO_CBCR, FALSE)) {
        *Step = LAV_GPU_STEP_ERROR | LAV_GPU_STEP_CXO;
        return STATUS_DEVICE_NOT_READY;
    }
    *Step = LAV_GPU_STEP_CXO;
    return STATUS_SUCCESS;
}

static BOOLEAN
CxIsOn(VOID)
{
    ULONG G = Rd(gCc, GPU_CX_GDSCR);
    return (BOOLEAN)(((G & GDSC_SW_COLLAPSE) == 0) &&
                     ((Rd(gCc, GPU_CX_GDS_HW_CTRL) & GDSC_PWR_ON) || (G & GDSC_PWR_ON)));
}

static BOOLEAN
GxIsOn(VOID)
{
    ULONG G = Rd(gCc, GPU_GX_GDSCR);
    return (BOOLEAN)(((G & GDSC_SW_COLLAPSE) == 0) && (G & GDSC_PWR_ON));
}

NTSTATUS
LavGpuPowerOn(VOID)
{
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Step = 0, Flags = 0, G, D, B, V, Sel;
    volatile ULONG *Gpu;

    if (!LavEnter()) {
        return STATUS_DEVICE_BUSY;
    }
    gLavGpuTrace[15]++;
    if (!LavMapCore()) {
        FAIL(LAV_GPU_STEP_MAPPED, STATUS_INSUFFICIENT_RESOURCES);
    }
    Step = LAV_GPU_STEP_MAPPED;

    // 1. GCC + gpucc_cxo
    Status = LavBase(&Step);
    if (!NT_SUCCESS(Status)) {
        goto out;
    }

    // 2. GPU CX GDSC (gdsc_enable(), Xiaomi gdsc-regulator.c:155-308; status register = hw-ctrl-addr)
    G = Rd(gCc, GPU_CX_GDSCR);
    if (G & (GDSC_HW_CONTROL | GDSC_SW_OVERRIDE)) {             // probe: HW trigger and SW override off
        G &= ~(GDSC_HW_CONTROL | GDSC_SW_OVERRIDE);
        Wr(gCc, GPU_CX_GDSCR, G);
    }
    if (!CxIsOn()) {
        Wr(gCc, GPU_CX_GDSCR, Rd(gCc, GPU_CX_GDSCR) & ~GDSC_SW_COLLAPSE);
        KeStallExecutionProcessor(1);                           // 8 XO cycles before the status is valid
        if (!Poll(gCc, GPU_CX_GDS_HW_CTRL, GDSC_PWR_ON, GDSC_PWR_ON, T_CX_US)) {
            if (Rd(gCc, GPU_CX_GDSCR) & GDSC_PWR_ON) {
                Flags |= LAV_GPU_FLAG_CX_GDSCR;
            } else {
                FAIL(LAV_GPU_STEP_CX, STATUS_IO_TIMEOUT);
            }
        }
    }
    Step = LAV_GPU_STEP_CX;

    // 3. gfx3d RCG root on with a running source BEFORE the GX GDSC ("qcom,force-enable-root-clk")
    Sel = (Rd(gCc, GFX3D_CMD_RCGR + RCG_CFG) >> 8) & 7;
    if (!SourceRunning(Sel)) {
        (VOID) RcgSetCfg(GFX3D_CMD_RCGR, RCG_CFG_XO);           // park on XO (always running)
    }
    if (!RcgRootOn(GFX3D_CMD_RCGR)) {
        FAIL(LAV_GPU_STEP_ROOT, STATUS_IO_TIMEOUT);
    }
    Step = LAV_GPU_STEP_ROOT;

    // 4. GFX LDO block: GX must be fed by the BHS switch under GDSC control (msm_gfx_ldo.c enable_bhs_mode)
    V = Rd(gCc, LDO_PWRSWITCH_CTL);
    if (V & LDO_NOT_BHS_MASK) {
        if (GxIsOn()) {
            Flags |= LAV_GPU_FLAG_BHS_ODD;                      // never re-route a live rail
        } else {
#if LAV_GPU_FIX_BHS
            V &= ~LDO_CLAMP_IO;           Wr(gCc, LDO_PWRSWITCH_CTL, V);    // msm_gfx_ldo_init()
            V |= LDO_UNDER_SW_CTRL;       Wr(gCc, LDO_PWRSWITCH_CTL, V);    // enable_bhs_mode() ...
            V &= ~LDO_PWR_SRC_SEL;        Wr(gCc, LDO_PWRSWITCH_CTL, V);
            V &= ~LDO_BHS_EN_FEW;         Wr(gCc, LDO_PWRSWITCH_CTL, V);
            V &= ~LDO_BHS_EN_REST;        Wr(gCc, LDO_PWRSWITCH_CTL, V);
            V &= ~LDO_ACK_SW_OVR;         Wr(gCc, LDO_PWRSWITCH_CTL, V);    // switch_mode_to_bhs() end
            V &= ~LDO_BHS_UNDER_SW_CTL;   Wr(gCc, LDO_PWRSWITCH_CTL, V);
            Flags |= LAV_GPU_FLAG_BHS_FIXED;
#else
            Flags |= LAV_GPU_FLAG_BHS_ODD;
#endif
        }
    }
    Step = LAV_GPU_STEP_BHS;

    // 5. GPU GX GDSC (Xiaomi gdsc_enable() with sw-reset, reset-aon-logic, domain-addr)
    //    gdsc_init() first: HW trigger off, SW override off, CLK_DIS_WAIT = 2. The last one undoes
    //    LavSDHC v0.36-v0.39 "GX GDSCR |= bit14" (meant as RETAIN_MEM, it set CLK_DIS_WAIT to 6).
    //    Mainline writes these fields whatever the GDSC state is, so it is safe with GX on.
    G = Rd(gCc, GPU_GX_GDSCR);
    if ((G & (GDSC_HW_CONTROL | GDSC_SW_OVERRIDE)) ||
        (G & GDSC_CLK_DIS_WAIT_MASK) != GDSC_CLK_DIS_WAIT_2) {
        G = (G & ~(GDSC_HW_CONTROL | GDSC_SW_OVERRIDE | GDSC_CLK_DIS_WAIT_MASK)) | GDSC_CLK_DIS_WAIT_2;
        Wr(gCc, GPU_GX_GDSCR, G);
    }
    if (!GxIsOn()) {
        B = Rd(gCc, GPU_GX_BCR);
        Wr(gCc, GPU_GX_BCR, B | BCR_BLK_ARES);                  // block reset >= 1 us
        KeStallExecutionProcessor(1);
        Wr(gCc, GPU_GX_BCR, B & ~BCR_BLK_ARES);
        D = Rd(gCc, GPU_GX_DOMAIN_MISC);
        Wr(gCc, GPU_GX_DOMAIN_MISC, D | GMEM_RESET);            // AON/GMEM reset >= 1 us
        KeStallExecutionProcessor(1);
        Wr(gCc, GPU_GX_DOMAIN_MISC, D & ~GMEM_RESET);
        D = Rd(gCc, GPU_GX_DOMAIN_MISC);
        Wr(gCc, GPU_GX_DOMAIN_MISC, D & ~GMEM_CLAMP_IO);        // unclamp BEFORE power-up
        Wr(gCc, GPU_GX_GDSCR, Rd(gCc, GPU_GX_GDSCR) & ~GDSC_SW_COLLAPSE);
        KeStallExecutionProcessor(1);
        if (!Poll(gCc, GPU_GX_GDSCR, GDSC_PWR_ON, GDSC_PWR_ON, T_GX_US)) {
            FAIL(LAV_GPU_STEP_GX, STATUS_IO_TIMEOUT);
        }
        KeStallExecutionProcessor(2);                           // clocks not within 400 ns of memory power-up
    } else if (Rd(gCc, GPU_GX_DOMAIN_MISC) & GMEM_CLAMP_IO) {
        Wr(gCc, GPU_GX_DOMAIN_MISC, Rd(gCc, GPU_GX_DOMAIN_MISC) & ~GMEM_CLAMP_IO);
    }
    Step = LAV_GPU_STEP_GX;

    // 6. rbbmtimer 19.2 MHz from XO (CFG 0x000 = bypass, also XO / 1, is accepted as is)
    V = Rd(gCc, RBBMTIMER_CMD_RCGR + RCG_CFG) & RCG_CFG_MASK;
    if (V != RCG_CFG_XO && V != 0) {
        if (!RcgSetCfg(RBBMTIMER_CMD_RCGR, RCG_CFG_XO)) {
            Flags |= LAV_GPU_FLAG_WARN_RCG;
        }
    }
    if (!BranchEnable(gCc, RBBMTIMER_CBCR, FALSE)) {
        FAIL(LAV_GPU_STEP_RBBMTIMER, STATUS_IO_TIMEOUT);
    }
    Step = LAV_GPU_STEP_RBBMTIMER;

#if LAV_GPU_ENABLE_RBCPR
    // 7. rbcpr 19.2 MHz from XO (only a clock for the GFX CPR block; non-fatal)
    V = Rd(gCc, RBCPR_CMD_RCGR + RCG_CFG) & RCG_CFG_MASK;
    if (V != RCG_CFG_XO && V != 0) {
        if (!RcgSetCfg(RBCPR_CMD_RCGR, RCG_CFG_XO)) {
            Flags |= LAV_GPU_FLAG_WARN_RCG;
        }
    }
    if (!BranchEnable(gCc, RBCPR_CBCR, FALSE)) {
        Flags |= LAV_GPU_FLAG_WARN_HALT;
    }
#endif
    Step = LAV_GPU_STEP_RBCPR;

    // 8. memory path: gcc_bimc_gfx (again) + gcc_gpu_bimc_gfx (kgsl: after the rails, before core_clk)
    if (!BranchEnable(gGcc, GCC_BIMC_GFX_CBCR, TRUE) ||
        !BranchEnable(gGcc, GCC_GPU_BIMC_GFX_CBCR, TRUE)) {
        FAIL(LAV_GPU_STEP_MEMCLK, STATUS_IO_TIMEOUT);
    }
    Step = LAV_GPU_STEP_MEMCLK;

    // 9. gpucc_gfx3d_clk: RETAIN_PERIPH + RETAIN_MEM first (adreno_a5xx.c a5xx_clk_set_options, A512),
    //    ARES must be clear, then EN and wait for the clock (clk-branch.c BRANCH_HALT)
    V = Rd(gCc, GFX3D_CBCR);
    D = (V & ~CBCR_ARES) | CBCR_RETAIN_MEM | CBCR_RETAIN_PERIPH;
    if (D != V) {
        Wr(gCc, GFX3D_CBCR, D);
        KeStallExecutionProcessor(1);                           // clk_cbcr_set_flags(): mb(); udelay(1)
    }
    if (!BranchEnable(gCc, GFX3D_CBCR, FALSE)) {
        FAIL(LAV_GPU_STEP_CORECLK, STATUS_IO_TIMEOUT);
    }
    Step = LAV_GPU_STEP_CORECLK;

    // 10. Proof of life: two GPU registers, only now that CX, GX and the core clock are on
    if (CxIsOn() && GxIsOn() && BranchRunning(Rd(gCc, GFX3D_CBCR))) {
        Gpu = MapPhys(GPU_PHYS, 0x2000);
        if (Gpu != NULL) {
            gLavGpuTrace[13] = Rd(Gpu, GPU_REG2);
            gLavGpuTrace[12] = Rd(Gpu, A5XX_RBBM_STATUS);
            Unmap(Gpu, 0x2000);
            Step = LAV_GPU_STEP_DONE;
        }
    }

out:
    gLavGpuTrace[14] = Flags;
    Trace(Step, Status);
    LavLeave();
    return Status;
}

NTSTATUS
LavGpuSetFixedClock(_In_ ULONG Khz)
{
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Step = 0, I, Cfg, Cur, NewSel = RCG_SRC_XO, Pll = GPU_PLL0, NewCfg;
    const LAV_GPU_FREQ *F = NULL;

    for (I = 0; I < RTL_NUMBER_OF(gLavGpuFreq); I++) {
        if (gLavGpuFreq[I].Khz == Khz) {
            F = &gLavGpuFreq[I];
        }
    }
    if (F == NULL || Khz > LAV_GPU_MAX_KHZ) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!LavEnter()) {
        return STATUS_DEVICE_BUSY;
    }
    gLavGpuTrace[15]++;
    gLavGpuTrace[16] = Khz;
    if (!LavMapCore()) {
        FAIL(LAV_GPU_STEP_MAPPED, STATUS_INSUFFICIENT_RESOURCES);
    }
    Status = LavBase(&Step);
    if (!NT_SUCCESS(Status)) {
        goto out;
    }

    Cfg = Rd(gCc, GFX3D_CMD_RCGR + RCG_CFG);
    Cur = (Cfg >> 8) & 7;

    if (F->Src == RCG_SRC_XO) {
        NewSel = RCG_SRC_XO;
    } else if (F->Src == RCG_SRC_GPLL0) {
        if ((Rd(gVote, GCC_GPLL0_VOTE) & GCC_GPU_GPLL0_EN) == 0) {
            Wr(gVote, GCC_GPLL0_VOTE, Rd(gVote, GCC_GPLL0_VOTE) | GCC_GPU_GPLL0_EN);
        }
        KeStallExecutionProcessor(10);                          // BRANCH_HALT_DELAY
        NewSel = RCG_SRC_GPLL0;
    } else {
        //
        // Already there? (same PLL setting, locked, RCG on it with the same divider)
        //
        if ((Cur == RCG_SRC_PLL0 || Cur == RCG_SRC_PLL1) && (Cfg & 0x1F) == F->Div) {
            Pll = (Cur == RCG_SRC_PLL0) ? GPU_PLL0 : GPU_PLL1;
            if (PllRunning(Pll) &&
                (Rd(gCc, Pll + PLL_L_VAL) & 0xFFFF) == F->L &&
                Rd(gCc, Pll + PLL_ALPHA_VAL) == F->Alpha &&
                (Rd(gCc, Pll + PLL_ALPHA_VAL_U) & 0xFF) == F->AlphaU &&
                (Rd(gCc, Pll + PLL_USER_CTL) & PLL_USER_MASK) == F->UserCtl) {
                Step = LAV_GPU_STEP_SWITCHED;
                goto out;
            }
        }
        //
        // Ping-pong (Xiaomi clk_gfx3d_src_determine_rate): RCG on PLL0 -> use PLL1, otherwise PLL0.
        // The PLL we reprogram is therefore never the one feeding the GPU.
        //
        Pll = (Cur == RCG_SRC_PLL0) ? GPU_PLL1 : GPU_PLL0;
        NewSel = (Pll == GPU_PLL0) ? RCG_SRC_PLL0 : RCG_SRC_PLL1;
        Status = PllProgram(Pll, F);
        if (!NT_SUCCESS(Status)) {
            FAIL(LAV_GPU_STEP_PLL, Status);                     // RCG untouched, GPU still on its old clock
        }
        Step = LAV_GPU_STEP_PLL;
    }

    //
    // Switch: root forced on (FORCE_ENABLE_RCGR), both old and new source running, then UPDATE.
    //
    if (!SourceRunning(Cur)) {
        FAIL(LAV_GPU_STEP_SWITCHED, STATUS_INVALID_DEVICE_STATE);   // old source dead: a switch could stall
    }
    if (!RcgRootOn(GFX3D_CMD_RCGR)) {
        FAIL(LAV_GPU_STEP_SWITCHED, STATUS_IO_TIMEOUT);
    }
    NewCfg = (NewSel << 8) | F->Div;
    if (!RcgSetCfg(GFX3D_CMD_RCGR, NewCfg)) {
        FAIL(LAV_GPU_STEP_SWITCHED, STATUS_IO_TIMEOUT);         // leave every source running
    }
    Step = LAV_GPU_STEP_SWITCHED;

    //
    // The old PLL is no longer used: switch it off (clk_alpha_pll_disable).
    //
    if (Cur == RCG_SRC_PLL0 && NewSel != RCG_SRC_PLL0) {
        PllOff(GPU_PLL0);
    } else if (Cur == RCG_SRC_PLL1 && NewSel != RCG_SRC_PLL1) {
        PllOff(GPU_PLL1);
    }

out:
    Trace(Step, Status);
    LavLeave();
    return Status;
}

NTSTATUS
LavGpuStatus(_Out_ PLAV_GPU_STATUS St)
{
    ULONG I, P;
    volatile ULONG *M;

    RtlZeroMemory(St, sizeof(*St));
    if (!LavEnter()) {
        return STATUS_DEVICE_BUSY;
    }
    St->Step = gLavGpuTrace[0];
    St->LastStatus = (NTSTATUS) gLavGpuTrace[1];
    if (!LavMapCore()) {
        LavLeave();
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    St->GccGpuCfgAhbCbcr  = Rd(gGcc, GCC_GPU_CFG_AHB_CBCR);
    St->GccGpuBimcGfxCbcr = Rd(gGcc, GCC_GPU_BIMC_GFX_CBCR);
    St->GccGpuMisc        = Rd(gGcc, GCC_GPU_MISC);
    St->GccBimcGfxCbcr    = Rd(gGcc, GCC_BIMC_GFX_CBCR);
    St->GccGpll0Vote      = Rd(gVote, GCC_GPLL0_VOTE);

    if (BranchRunning(St->GccGpuCfgAhbCbcr)) {
        St->Flags |= LAV_GPU_FLAG_GPUCC_OK;
        for (P = 0; P < 2; P++) {
            for (I = 0; I < 10; I++) {
                St->Pll[P][I] = Rd(gCc, (P ? GPU_PLL1 : GPU_PLL0) + I * 4);
            }
        }
        St->GpuDebugMux        = Rd(gCc, GPU_DEBUG_MUX);
        St->GxDomainMisc       = Rd(gCc, GPU_GX_DOMAIN_MISC);
        St->CxBcr              = Rd(gCc, GPU_CX_BCR);
        St->CxGdscr            = Rd(gCc, GPU_CX_GDSCR);
        St->CxGdsHwCtrl        = Rd(gCc, GPU_CX_GDS_HW_CTRL);
        St->CxoCbcr            = Rd(gCc, GPUCC_CXO_CBCR);
        St->RbcprCmd           = Rd(gCc, RBCPR_CMD_RCGR);
        St->RbcprCfg           = Rd(gCc, RBCPR_CMD_RCGR + RCG_CFG);
        St->RbcprCbcr          = Rd(gCc, RBCPR_CBCR);
        St->Gfx3dCmd           = Rd(gCc, GFX3D_CMD_RCGR);
        St->Gfx3dCfg           = Rd(gCc, GFX3D_CMD_RCGR + RCG_CFG);
        St->GxBcr              = Rd(gCc, GPU_GX_BCR);
        St->GxGdscr            = Rd(gCc, GPU_GX_GDSCR);
        St->Gfx3dCbcr          = Rd(gCc, GFX3D_CBCR);
        St->RbbmTimerCmd       = Rd(gCc, RBBMTIMER_CMD_RCGR);
        St->RbbmTimerCfg       = Rd(gCc, RBBMTIMER_CMD_RCGR + RCG_CFG);
        St->RbbmTimerCbcr      = Rd(gCc, RBBMTIMER_CBCR);
        St->LdoPwrSwitchCtl    = Rd(gCc, LDO_PWRSWITCH_CTL);
        St->LdoPwrSwitchStatus = Rd(gCc, LDO_PWRSWITCH_STATUS);
        St->Gfx3dKhz = DecodeKhz(St->Gfx3dCfg, (const ULONG (*)[10]) St->Pll, St->GccGpll0Vote);

        if (CxIsOn())                          St->Flags |= LAV_GPU_FLAG_CX_ON;
        if (GxIsOn())                          St->Flags |= LAV_GPU_FLAG_GX_ON;
        if (BranchRunning(St->Gfx3dCbcr))      St->Flags |= LAV_GPU_FLAG_CORE_ON;

        if ((St->Flags & (LAV_GPU_FLAG_CX_ON | LAV_GPU_FLAG_GX_ON | LAV_GPU_FLAG_CORE_ON)) ==
            (LAV_GPU_FLAG_CX_ON | LAV_GPU_FLAG_GX_ON | LAV_GPU_FLAG_CORE_ON)) {
            M = MapPhys(GPU_PHYS, 0x2000);
            if (M != NULL) {
                St->GpuReg2 = Rd(M, GPU_REG2);
                St->RbbmStatus = Rd(M, A5XX_RBBM_STATUS);
                St->Flags |= LAV_GPU_FLAG_GPU_READ;
                Unmap(M, 0x2000);
            }
        }
#if LAV_GPU_STATUS_EXTRA
        if ((St->Flags & LAV_GPU_FLAG_CX_ON) && BranchRunning(St->GccBimcGfxCbcr) &&
            BranchRunning(St->GccGpuBimcGfxCbcr)) {
            M = MapPhys(SMMU_PHYS, PAGE_SIZE);
            if (M != NULL) {
                St->SmmuIdr0 = Rd(M, SMMU_IDR0);
                St->Flags |= LAV_GPU_FLAG_SMMU_READ;
                Unmap(M, PAGE_SIZE);
            }
        }
#endif
    }
#if LAV_GPU_STATUS_EXTRA
    M = MapPhys(TCSR_MEMACC_PAGE, PAGE_SIZE);
    if (M != NULL) {
        St->MemAccSel = Rd(M, TCSR_MEMACC);
        Unmap(M, PAGE_SIZE);
    }
    M = MapPhys(QFPROM_PAGE, PAGE_SIZE);
    if (M != NULL) {
        St->SpeedBin = (Rd(M, QFPROM_GPU_SPEED_BIN) >> 21) & 0xFF;
        Unmap(M, PAGE_SIZE);
    }
    St->Flags |= LAV_GPU_FLAG_EXTRA_READ;
#endif
    LavLeave();
    return STATUS_SUCCESS;
}

//
// Xiaomi clk-debug.c run_measurement(): XO/4 = 4.8 MHz reference, 'Ticks' reference periods.
//
static ULONG
RunMeasure(_In_ volatile ULONG *Dbg, _In_ ULONG Ticks)
{
    ULONG I;

    Wr(Dbg, GCC_FRQ_MEASURE_CTL, Ticks);
    for (I = 0; I < 2000 && (Rd(Dbg, GCC_FRQ_MEASURE_STATUS) & DBG_CNT_DONE); I++) {
        KeStallExecutionProcessor(1);
    }
    Wr(Dbg, GCC_FRQ_MEASURE_CTL, DBG_CNT_EN | Ticks);
    for (I = 0; I < 50000 && !(Rd(Dbg, GCC_FRQ_MEASURE_STATUS) & DBG_CNT_DONE); I++) {
        KeStallExecutionProcessor(1);
    }
    if ((Rd(Dbg, GCC_FRQ_MEASURE_STATUS) & DBG_CNT_DONE) == 0) {
        return 0xFFFFFFFF;
    }
    return Rd(Dbg, GCC_FRQ_MEASURE_STATUS) & DBG_CNT_MASK;
}

ULONG
LavGpuMeasureKhz(_In_ ULONG Which)
{
    volatile ULONG *Dbg = NULL, *Xo4 = NULL;
    ULONG Sel, D, X, Short, Full, Khz = 0;
    ULONGLONG Hz;

    if (Which > LAV_GPU_MEASURE_BIMC || !LavEnter()) {
        return 0;
    }
    if (!LavMapCore()) {
        goto out;
    }
    Dbg = MapPhys(GCC_DBG_PAGE, PAGE_SIZE);
    Xo4 = MapPhys(GCC_XO4_PAGE, PAGE_SIZE);
    if (Dbg == NULL || Xo4 == NULL) {
        goto out;
    }
    if (Which == LAV_GPU_MEASURE_GFX3D) {
        if (!BranchRunning(Rd(gGcc, GCC_GPU_CFG_AHB_CBCR))) {
            goto out;
        }
        // GPU debug mux (0x05065120): select gfx3d (0x008), post-div bits 18:17 = 0, enable bit16
        D = Rd(gCc, GPU_DEBUG_MUX);
        Wr(gCc, GPU_DEBUG_MUX, (D & ~(0x3FFu | 0x60000u)) | 0x008u | 0x10000u);
        Sel = 0x13D;
    } else if (Which == LAV_GPU_MEASURE_BIMCGFX) {
        Sel = 0x0AC;
    } else {
        Sel = 0x19D;
    }
    // GCC debug mux: select, clear post-div bits 15:12, enable bit16
    D = Rd(Dbg, GCC_DEBUG_CLK_CTL);
    Wr(Dbg, GCC_DEBUG_CLK_CTL, (D & ~(0xF000u | 0x3FFu)) | Sel | 0x10000u);
    X = Rd(Xo4, GCC_XO_DIV4_CBCR);
    Wr(Xo4, GCC_XO_DIV4_CBCR, X | CBCR_EN);

    Short = RunMeasure(Dbg, 0x1000);                            // ~1 ms
    Full = RunMeasure(Dbg, 0x10000);                            // ~14 ms
    Wr(Xo4, GCC_XO_DIV4_CBCR, X);

    if (Short != 0xFFFFFFFF && Full != 0xFFFFFFFF && Full != Short) {
        Hz = ((ULONGLONG) Full * 10 + 15) * 4800000ULL / (0x10000ULL * 10 + 35);
        Khz = (ULONG)(Hz / 1000);
    }
out:
    Unmap(Dbg, PAGE_SIZE);
    Unmap(Xo4, PAGE_SIZE);
    LavLeave();
    return Khz;
}
