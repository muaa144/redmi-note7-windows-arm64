/*++
    h7000cpu.sys - fixed APCS CPU PLL boost for the H7000 (SDM660)

    Windows has no CPU frequency driver for SDM660. The boot chain leaves the
    silver PLL near 1382.4 MHz and the gold cluster on GPLL0 at 600 MHz.
    This driver mirrors the proven-live approach from lavender's lavsdhc
    (drivers/lavsdhc/msm.c): ramp the APCS PLL L_VAL in small steps, check
    PLL_STATUS bit 16 lock after each step, switch the gold RCG from GPLL0 to
    the PLL early output once the PLL has locked at 1113.6 MHz, and ramp the
    running gold PLL to its target. Voltages are NOT touched.

    Defaults: silver 0x60 (1843.2 MHz), gold 0x73 (2208.0 MHz).
    H7000_GOLD_L can be overridden at build time (0x80 = 2457.6 MHz) but the
    lavender project explicitly did not validate 2457.6 without a higher
    voltage/APM switch.
--*/

#include <ntddk.h>

#define H7000_SILVER_PLL        0x17916000UL
#define H7000_GOLD_PLL          0x17816000UL
#define H7000_GOLD_RCG          0x17811000UL
#define H7000_SILVER_RCG        0x17911000UL
#define H7000_EFUSE_PAGE        0x00784000UL
#define H7000_EFUSE_OFFSET      0x130U
#ifndef H7000_SILVER_L
#define H7000_SILVER_L          0x60U
#endif
#define H7000_GOLD_SWITCH_L     0x3AU
#ifndef H7000_GOLD_L
#define H7000_GOLD_L            0x73U
#endif

typedef struct _H7000_CPU_STATUS {
    ULONG Stage;
    ULONG TargetSilver;
    ULONG TargetGold;
    ULONG SilverBefore;
    ULONG SilverAfter;
    ULONG SilverSteps;
    ULONG SilverFailures;
    ULONG SilverRcgBefore;
    ULONG SilverRcgAfter;
    ULONG SilverRcgSource;
    ULONG SilverRcgUpdateWaits;
    ULONG SilverPllLocked;
    ULONG GoldBefore;
    ULONG GoldSwitchL;
    ULONG GoldSwitchSteps;
    ULONG GoldSwitchFailures;
    ULONG RcgCfgBefore;
    ULONG RcgCfgAfter;
    ULONG RcgSource;
    ULONG RcgUpdateWaits;
    ULONG GoldAfter;
    ULONG GoldSteps;
    ULONG GoldFailures;
    ULONG EfuseRaw;
    ULONG Speedbin;
} H7000_CPU_STATUS;

static H7000_CPU_STATUS gCpu;

static VOID
H7000RampPll(
    _In_ ULONG Phys,
    _In_ ULONG Target,
    _Out_ ULONG *Before,
    _Out_ ULONG *After,
    _Out_ ULONG *Steps,
    _Out_ ULONG *Failures
    )
{
    PHYSICAL_ADDRESS Pa;
    volatile ULONG *Pll;
    ULONG L, Next, Wait;

    *Before = 0;
    *After = 0;
    *Steps = 0;
    *Failures = 0;

    Pa.QuadPart = Phys;
    Pll = (volatile ULONG *)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (Pll == NULL) {
        *Failures = 0xFFFFFFFFU;
        return;
    }

    L = Pll[1] & 0xFFU;                     // PLL_L_VAL
    *Before = L;
    while ((L < Target) && (L >= 0x20U)) {
        Next = (L + 8U < Target) ? L + 8U : Target;
        Pll[1] = Next;
        for (Wait = 0; Wait < 1000U; Wait++) {
            KeStallExecutionProcessor(1);
            if (Pll[0x2C / 4] & (1U << 16)) {
                break;
            }
        }
        if ((Pll[0x2C / 4] & (1U << 16)) == 0) {
            Pll[1] = L;                     // lost lock: roll back
            *Failures = *Failures + 1;
            break;
        }
        L = Next;
        *Steps = *Steps + 1;
        KeStallExecutionProcessor(200);
    }

    *After = Pll[1] & 0xFFU;
    MmUnmapIoSpace((PVOID)Pll, PAGE_SIZE);
}

static BOOLEAN
H7000RcgSwitch(
    _In_ volatile ULONG *Rcg,
    _In_ ULONG Source,
    _Inout_ ULONG *WaitCount
    )
{
    ULONG Cfg;
    ULONG Wait;

    Cfg = Rcg[0x54 / 4];
    Rcg[0x54 / 4] = (Cfg & ~0x700U) | ((Source & 7U) << 8);
    Rcg[0x50 / 4] = 1U;                       // CMD_UPDATE
    for (Wait = 0; (Wait < 2000U) && (Rcg[0x50 / 4] & 1U); Wait++) {
        KeStallExecutionProcessor(1);
        if (WaitCount != NULL) {
            *WaitCount = *WaitCount + 1;
        }
    }
    return (BOOLEAN)(((Rcg[0x54 / 4] >> 8) & 7U) == Source);
}

static VOID
H7000ReadEfuse(
    VOID
    )
{
    PHYSICAL_ADDRESS Pa;
    volatile ULONG *Efuse;

    gCpu.Speedbin = 0xFFU;
    Pa.QuadPart = H7000_EFUSE_PAGE;
    Efuse = (volatile ULONG *)MmMapIoSpaceEx(
                                  Pa,
                                  PAGE_SIZE,
                                  PAGE_READWRITE | PAGE_NOCACHE
                                  );
    if (Efuse != NULL) {
        gCpu.EfuseRaw = Efuse[H7000_EFUSE_OFFSET / 4];
        gCpu.Speedbin = (gCpu.EfuseRaw >> 29) & 7U;
        MmUnmapIoSpace((PVOID)Efuse, PAGE_SIZE);
    }
}

//
// v2 silver path: move the little cluster to GPLL0 (600 MHz) while retuning
// its PLL, so the PLL is idle and can be locked/checked without running the
// CPU from an unlocked clock. Then return to the PLL early output.
//
static VOID
H7000BoostSilver(
    VOID
    )
{
    PHYSICAL_ADDRESS Pa;
    volatile ULONG *Rcg;
    volatile ULONG *Pll;
    ULONG WaitCount;
    BOOLEAN OnGpll0;
    BOOLEAN Locked;
    ULONG Wait;

    Rcg = NULL;
    Pll = NULL;
    WaitCount = 0;
    OnGpll0 = FALSE;
    Locked = FALSE;

    Pa.QuadPart = H7000_SILVER_RCG;
    Rcg = (volatile ULONG *)MmMapIoSpaceEx(
                                  Pa,
                                  PAGE_SIZE,
                                  PAGE_READWRITE | PAGE_NOCACHE
                                  );
    Pa.QuadPart = H7000_SILVER_PLL;
    Pll = (volatile ULONG *)MmMapIoSpaceEx(
                                  Pa,
                                  PAGE_SIZE,
                                  PAGE_READWRITE | PAGE_NOCACHE
                                  );

    if ((Rcg != NULL) && (Pll != NULL)) {
        gCpu.SilverRcgBefore = Rcg[0x54 / 4];
        gCpu.SilverRcgSource = (gCpu.SilverRcgBefore >> 8) & 7U;

        if (gCpu.SilverRcgSource == 5U) {
            if (H7000RcgSwitch(Rcg, 4U, &WaitCount)) {
                OnGpll0 = TRUE;
                KeStallExecutionProcessor(100);
            }
        } else if (gCpu.SilverRcgSource == 4U) {
            OnGpll0 = TRUE;
        }

        if (OnGpll0) {
            H7000RampPll(
                H7000_SILVER_PLL,
                H7000_SILVER_L,
                &gCpu.SilverBefore,
                &gCpu.SilverAfter,
                &gCpu.SilverSteps,
                &gCpu.SilverFailures
                );

            Locked = (BOOLEAN)((Pll[0x2C / 4] & (1U << 16)) != 0);
            for (Wait = 0; (Wait < 2000U) && !Locked; Wait++) {
                KeStallExecutionProcessor(1);
                Locked = (BOOLEAN)((Pll[0x2C / 4] & (1U << 16)) != 0);
            }
            gCpu.SilverPllLocked = Locked ? 1U : 0U;

            if (Locked) {
                if (H7000RcgSwitch(Rcg, 5U, &WaitCount)) {
                    KeStallExecutionProcessor(100);
                }
            }
            // If not locked, leave the cluster on GPLL0 (600 MHz) rather
            // than switching to an unlocked PLL.
        }

        gCpu.SilverRcgAfter = Rcg[0x54 / 4];
        gCpu.SilverRcgSource = (gCpu.SilverRcgAfter >> 8) & 7U;
        gCpu.SilverRcgUpdateWaits = WaitCount;
    }

    if (Rcg != NULL) {
        MmUnmapIoSpace((PVOID)Rcg, PAGE_SIZE);
    }
    if (Pll != NULL) {
        MmUnmapIoSpace((PVOID)Pll, PAGE_SIZE);
    }
}

static VOID
H7000SwitchGoldMux(
    VOID
    )
{
    PHYSICAL_ADDRESS Pa;
    volatile ULONG *Rcg;
    volatile ULONG *Pll;
    ULONG Wait;

    Rcg = NULL;
    Pll = NULL;
    Pa.QuadPart = H7000_GOLD_RCG;
    Rcg = (volatile ULONG *)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    Pa.QuadPart = H7000_GOLD_PLL;
    Pll = (volatile ULONG *)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);

    if (Rcg != NULL) {
        gCpu.RcgCfgBefore = Rcg[0x54 / 4];
        gCpu.RcgSource = (gCpu.RcgCfgBefore >> 8) & 7U;

        if ((Pll != NULL) &&
            (gCpu.GoldSwitchL == H7000_GOLD_SWITCH_L) &&
            (Pll[0x2C / 4] & (1U << 16)) &&
            (gCpu.RcgSource == 4U)) {       // still on GPLL0
            Rcg[0x54 / 4] = (Rcg[0x54 / 4] & ~0x700U) | 0x500U;
            Rcg[0x50 / 4] = 1U;             // CMD_UPDATE
            for (Wait = 0; (Wait < 2000U) && (Rcg[0x50 / 4] & 1U); Wait++) {
                KeStallExecutionProcessor(1);
                gCpu.RcgUpdateWaits = gCpu.RcgUpdateWaits + 1;
            }
        }

        gCpu.RcgCfgAfter = Rcg[0x54 / 4];
        gCpu.RcgSource = (gCpu.RcgCfgAfter >> 8) & 7U;
    }

    if (Rcg != NULL) {
        MmUnmapIoSpace((PVOID)Rcg, PAGE_SIZE);
    }
    if (Pll != NULL) {
        MmUnmapIoSpace((PVOID)Pll, PAGE_SIZE);
    }
}

static VOID
H7000CpuBoost(
    VOID
    )
{
    ULONG UnusedBefore, UnusedAfter, UnusedSteps, UnusedFailures;

    gCpu.TargetSilver = H7000_SILVER_L;
    gCpu.TargetGold = H7000_GOLD_L;

    // Gold path. The silver mux experiment is run separately after a status write.
    H7000RampPll(
        H7000_GOLD_PLL,
        H7000_GOLD_SWITCH_L,
        &gCpu.GoldBefore,
        &gCpu.GoldSwitchL,
        &gCpu.GoldSwitchSteps,
        &gCpu.GoldSwitchFailures
        );

    H7000SwitchGoldMux();

    if (gCpu.RcgSource == 5U) {             // running from the PLL early output
        H7000RampPll(
            H7000_GOLD_PLL,
            H7000_GOLD_L,
            &UnusedBefore,
            &gCpu.GoldAfter,
            &gCpu.GoldSteps,
            &gCpu.GoldFailures
            );
    } else {
        gCpu.GoldAfter = gCpu.GoldSwitchL;
    }

}

static VOID
H7000SetDword(
    _In_ HANDLE Key,
    _In_ PCWSTR Name,
    _In_ ULONG Value
    )
{
    UNICODE_STRING ValueName;

    RtlInitUnicodeString(&ValueName, Name);
    ZwSetValueKey(Key, &ValueName, 0, REG_DWORD, &Value, (ULONG)sizeof(Value));
}

static VOID
H7000WriteStatus(
    _In_ PUNICODE_STRING RegistryPath
    )
{
    WCHAR PathBuffer[256];
    UNICODE_STRING Path;
    OBJECT_ATTRIBUTES Oa;
    HANDLE Key;
    NTSTATUS St;

    if (RegistryPath == NULL) {
        return;
    }

    RtlInitEmptyUnicodeString(&Path, PathBuffer, sizeof(PathBuffer));
    St = RtlAppendUnicodeStringToString(&Path, RegistryPath);
    if (NT_SUCCESS(St)) {
        St = RtlAppendUnicodeToString(&Path, L"\\Parameters");
    }
    if (!NT_SUCCESS(St)) {
        return;
    }

    InitializeObjectAttributes(
        &Oa,
        &Path,
        OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE,
        NULL,
        NULL
        );
    Key = NULL;
    St = ZwCreateKey(
            &Key,
            KEY_ALL_ACCESS,
            &Oa,
            0,
            NULL,
            REG_OPTION_NON_VOLATILE,
            NULL
            );
    if (!NT_SUCCESS(St) || (Key == NULL)) {
        return;
    }

    H7000SetDword(Key, L"Stage", gCpu.Stage);
    H7000SetDword(Key, L"TargetSilver", gCpu.TargetSilver);
    H7000SetDword(Key, L"TargetGold", gCpu.TargetGold);
    H7000SetDword(Key, L"SilverBefore", gCpu.SilverBefore);
    H7000SetDword(Key, L"SilverAfter", gCpu.SilverAfter);
    H7000SetDword(Key, L"SilverSteps", gCpu.SilverSteps);
    H7000SetDword(Key, L"SilverFailures", gCpu.SilverFailures);
    H7000SetDword(Key, L"SilverRcgBefore", gCpu.SilverRcgBefore);
    H7000SetDword(Key, L"SilverRcgAfter", gCpu.SilverRcgAfter);
    H7000SetDword(Key, L"SilverRcgSource", gCpu.SilverRcgSource);
    H7000SetDword(Key, L"SilverRcgUpdateWaits", gCpu.SilverRcgUpdateWaits);
    H7000SetDword(Key, L"SilverPllLocked", gCpu.SilverPllLocked);
    H7000SetDword(Key, L"GoldBefore", gCpu.GoldBefore);
    H7000SetDword(Key, L"GoldSwitchL", gCpu.GoldSwitchL);
    H7000SetDword(Key, L"GoldSwitchSteps", gCpu.GoldSwitchSteps);
    H7000SetDword(Key, L"GoldSwitchFailures", gCpu.GoldSwitchFailures);
    H7000SetDword(Key, L"RcgCfgBefore", gCpu.RcgCfgBefore);
    H7000SetDword(Key, L"RcgCfgAfter", gCpu.RcgCfgAfter);
    H7000SetDword(Key, L"RcgSource", gCpu.RcgSource);
    H7000SetDword(Key, L"RcgUpdateWaits", gCpu.RcgUpdateWaits);
    H7000SetDword(Key, L"GoldAfter", gCpu.GoldAfter);
    H7000SetDword(Key, L"GoldSteps", gCpu.GoldSteps);
    H7000SetDword(Key, L"GoldFailures", gCpu.GoldFailures);
    H7000SetDword(Key, L"EfuseRaw", gCpu.EfuseRaw);
    H7000SetDword(Key, L"Speedbin", gCpu.Speedbin);
    ZwClose(Key);
}

NTSTATUS
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath
    )
{
    UNREFERENCED_PARAMETER(DriverObject);

    gCpu.Stage = 1;
    gCpu.TargetSilver = H7000_SILVER_L;
    gCpu.TargetGold = H7000_GOLD_L;
    H7000WriteStatus(RegistryPath);

    H7000ReadEfuse();
    gCpu.Stage = 2;
    H7000WriteStatus(RegistryPath);

    H7000CpuBoost();
    gCpu.Stage = 3;
    H7000WriteStatus(RegistryPath);

    H7000BoostSilver();
    gCpu.Stage = 4;
    H7000WriteStatus(RegistryPath);

    return STATUS_SUCCESS;
}
