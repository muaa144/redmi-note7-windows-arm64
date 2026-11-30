/*++

LavPil - SMC layer: Qualcomm SCM "ARMv8" calling convention, 64-bit, SIP owner.

  x0  = function id: 0x40000000 (SMC64) | 0x02000000 (owner SIP) | svc << 8 | cmd,
        plus 0x80000000 for "atomic" (fast) calls; PAS calls are standard (yielding) calls
        (MiCode scm.c:672 x0 = fn_id | SMC64_MASK; mainline qcom_scm-smc.c:166-176).
  x1  = arginfo: number of arguments in bits 3:0, 2-bit type per argument from bit 4
        (VAL = 0, RO = 1, RW = 2)                    (MiCode include/soc/qcom/scm.h:56-76)
  x2..x5 = arguments 0..3; x6 = 0 on the first call (session id)
  return: x0 = 0 ok / negative error / 1 = INTERRUPTED; x1..x3 = results.
  INTERRUPTED: re-issue the SMC with exactly the registers TZ returned (x0 = 1, x6 = the session
  id TZ handed back) until x0 != 1             (MiCode scm.c:382-427, the vendor kernel of this phone)
  -12 (SCM_V2_EBUSY): sleep 30 ms and repeat the whole call, at most 67 times (scm.c:48-49, 700-718).

The SMC itself is one "smc #0" in inline assembly. TZ preserves x18-x30 (SMCCC); x7-x17 are
declared clobbered like MiCode does. x18 (KPCR on Windows) is never touched.
--*/
#include "lavpil.h"

#define QCOM_SCM_INTERRUPTED    1ull
#define QCOM_SCM_V2_EBUSY       ((ULONG64) (LONG64) -12)
#define SCM_EBUSY_WAIT_MS       30
#define SCM_EBUSY_MAX_RETRY     67
#define SCM_INTERRUPT_MAX       1000000u

#define SMC64_STD(svc, cmd)     (0x42000000ull | ((ULONG64) (svc) << 8) | (cmd))
#define SMC64_FAST(svc, cmd)    (0xC2000000ull | ((ULONG64) (svc) << 8) | (cmd))
#define SIP_FNID(svc, cmd)      (0x02000000ull | ((ULONG64) (svc) << 8) | (cmd))     /* SCM_SIP_FNID */

#define SCM_SVC_BOOT            0x01
#define SCM_SVC_PIL             0x02
#define SCM_SVC_INFO            0x06
#define SCM_INFO_IS_CALL_AVAIL  0x01
#define PAS_INIT_IMAGE          0x01
#define PAS_MEM_SETUP           0x02
#define PAS_AUTH_AND_RESET      0x05
#define PAS_SHUTDOWN            0x06
#define PAS_IS_SUPPORTED        0x07
#define BOOT_SET_REMOTE_STATE   0x0A

#define SCM_ARGS1               0x01ull
#define SCM_ARGS2               0x02ull
#define SCM_ARGS3               0x03ull
#define SCM_ARGS2_VAL_RW        0x82ull     /* SCM_ARGS(2, SCM_VAL, SCM_RW) = 2 | 2 << 6 */

__declspec(noinline) static VOID
LavSmcRaw(_Inout_updates_(7) ULONG64 *R)
{
    register ULONG64 r0 __asm__("x0") = R[0];
    register ULONG64 r1 __asm__("x1") = R[1];
    register ULONG64 r2 __asm__("x2") = R[2];
    register ULONG64 r3 __asm__("x3") = R[3];
    register ULONG64 r4 __asm__("x4") = R[4];
    register ULONG64 r5 __asm__("x5") = R[5];
    register ULONG64 r6 __asm__("x6") = R[6];

    __asm__ volatile("smc #0"
                     : "+r"(r0), "+r"(r1), "+r"(r2), "+r"(r3), "+r"(r4), "+r"(r5), "+r"(r6)
                     :
                     : "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17",
                       "memory");
    R[0] = r0; R[1] = r1; R[2] = r2; R[3] = r3; R[4] = r4; R[5] = r5; R[6] = r6;
}

//
// One SCM call with the INTERRUPTED and EBUSY handling. Must run at PASSIVE/APC level (it may sleep
// on EBUSY). The thread is pinned to CPU 0 for the whole call so that an interrupted call is
// always resumed on the CPU that started it (Linux does not pin; this is just the cautious choice).
// Returns STATUS_SUCCESS when TZ answered (whatever x0 is) - LavScmToStatus interprets x0/x1.
//
NTSTATUS
LavSmcCall(_In_ ULONG64 Fn, _In_ ULONG64 ArgInfo, _In_ ULONG64 A0, _In_ ULONG64 A1,
           _In_ ULONG64 A2, _In_ ULONG64 A3, _Out_ LAV_SMC_RESULT *Res)
{
    GROUP_AFFINITY Aff, Old;
    ULONG64 R[7];
    ULONG Intr = 0, Busy = 0;
    NTSTATUS St = STATUS_SUCCESS;
    LARGE_INTEGER Wait;

    RtlZeroMemory(Res, sizeof(*Res));
    RtlZeroMemory(R, sizeof(R));
    if (KeGetCurrentIrql() > APC_LEVEL) {
        LAVLOG("SMC %llx refused at IRQL %u\n", Fn, (ULONG) KeGetCurrentIrql());
        return LAVST(LAVSTG_SMCEXEC, 0xF1);
    }
    RtlZeroMemory(&Aff, sizeof(Aff));
    Aff.Mask = 1;
    Aff.Group = 0;
    KeSetSystemGroupAffinityThread(&Aff, &Old);

    for (;;) {
        R[0] = Fn; R[1] = ArgInfo; R[2] = A0; R[3] = A1; R[4] = A2; R[5] = A3; R[6] = 0;
        LavSmcRaw(R);
        while (R[0] == QCOM_SCM_INTERRUPTED) {
            if (++Intr > SCM_INTERRUPT_MAX) {
                St = LAVST(LAVSTG_SMCEXEC, 0xF2);
                goto out;
            }
            LavSmcRaw(R);                       // x0 = 1, x1..x6 as returned by TZ
        }
        if (R[0] == QCOM_SCM_V2_EBUSY && (Fn & 0x80000000ull) == 0) {
            if (Busy >= SCM_EBUSY_MAX_RETRY) {
                St = LAVST(LAVSTG_SMCEXEC, 0xF3);
                break;
            }
            Busy++;
            Wait.QuadPart = -10000LL * SCM_EBUSY_WAIT_MS;
            KeDelayExecutionThread(KernelMode, FALSE, &Wait);
            continue;
        }
        break;
    }
out:
    KeRevertToUserGroupAffinityThread(&Old);
    Res->X[0] = R[0]; Res->X[1] = R[1]; Res->X[2] = R[2]; Res->X[3] = R[3];
    Res->Interrupted = Intr;
    Res->Busy = Busy;
    LAVLOG("SMC %08llx(%llx, %llx, %llx, %llx) -> x0=%llx x1=%llx x2=%llx (intr %lu, busy %lu)\n",
           Fn, A0, A1, A2, A3, R[0], R[1], R[2], Intr, Busy);
    return St;
}

//
// x0 != 0 -> error n = -x0 (1 SCM_ERROR, 2 EINVAL_ARG, 3 EINVAL_ADDR, 4 EOPNOTSUPP, 5 ENOMEM,
// 12 V2_EBUSY, 55 EBUSY); PAS calls also fail when x1 != 0 (MiCode subsys-pil-tz.c returns
// desc.ret[0], mainline qcom_scm.c returns "ret ? : res.result[0]").
//
NTSTATUS
LavScmToStatus(_In_ ULONG Stage, _In_ const LAV_SMC_RESULT *Res, _In_ BOOLEAN CheckX1)
{
    LONG64 X0 = (LONG64) Res->X[0];
    if (X0 == 0) {
        if (CheckX1 && Res->X[1] != 0) {
            return LAVST(Stage, 0x80 | (ULONG) (Res->X[1] & 0x7F));
        }
        return STATUS_SUCCESS;
    }
    if (X0 < 0) {
        return LAVST(Stage, (ULONG) ((-X0) & 0x7F));
    }
    return LAVST(Stage, 0x40 | (ULONG) (X0 & 0x3F));      // 2 = WAITQ_SLEEP (not expected on this TZ)
}

static BOOLEAN
LavScmIsCallAvailable(_In_ ULONG Svc, _In_ ULONG Cmd)
{
    LAV_SMC_RESULT R;
    if (!NT_SUCCESS(LavSmcCall(SMC64_STD(SCM_SVC_INFO, SCM_INFO_IS_CALL_AVAIL), SCM_ARGS1,
                               SIP_FNID(Svc, Cmd), 0, 0, 0, &R))) {
        return FALSE;
    }
    return R.X[0] == 0 && R.X[1] != 0;
}

//
// Probe bits:  0 ARMv8-64 convention answered (MiCode form of the probe, scm.c:571-586)
//              1 ARMv8-64 convention answered (mainline form, qcom_scm.c:257-298)
//              2..5 INIT_IMAGE / MEM_SETUP / AUTH_AND_RESET / SHUTDOWN reported available
//              6 PAS_IS_SUPPORTED available, 7 PAS_IS_SUPPORTED(PasId) == 1
//              8 BOOT SET_REMOTE_STATE available
//             31 probe ran
// Only bits 0/1 are required; the rest is diagnostics (MiCode never asks, mainline does).
//
ULONG
LavScmProbe(VOID)
{
    LAV_SMC_RESULT R;
    ULONG Bits = 0x80000000u;

    if (NT_SUCCESS(LavSmcCall(SMC64_FAST(SCM_SVC_INFO, SCM_INFO_IS_CALL_AVAIL), SCM_ARGS1,
                              0x80000000ull | SIP_FNID(SCM_SVC_INFO, SCM_INFO_IS_CALL_AVAIL), 0, 0, 0, &R)) &&
        R.X[0] == 0 && R.X[1] != 0) {
        Bits |= 1u << 0;
    } else if (NT_SUCCESS(LavSmcCall(SMC64_FAST(SCM_SVC_INFO, SCM_INFO_IS_CALL_AVAIL), SCM_ARGS1,
                                     SIP_FNID(SCM_SVC_INFO, SCM_INFO_IS_CALL_AVAIL), 0, 0, 0, &R)) &&
               R.X[0] == 0 && R.X[1] != 0) {
        Bits |= 1u << 1;
    }
    if ((Bits & 3u) == 0) {
        LAVLOG("probe: no ARMv8-64 SCM answer - PAS calls will not be tried\n");
        return Bits;
    }
    if (LavScmIsCallAvailable(SCM_SVC_PIL, PAS_INIT_IMAGE))     Bits |= 1u << 2;
    if (LavScmIsCallAvailable(SCM_SVC_PIL, PAS_MEM_SETUP))      Bits |= 1u << 3;
    if (LavScmIsCallAvailable(SCM_SVC_PIL, PAS_AUTH_AND_RESET)) Bits |= 1u << 4;
    if (LavScmIsCallAvailable(SCM_SVC_PIL, PAS_SHUTDOWN))       Bits |= 1u << 5;
    if (LavScmIsCallAvailable(SCM_SVC_PIL, PAS_IS_SUPPORTED)) {
        Bits |= 1u << 6;
        if (NT_SUCCESS(LavSmcCall(SMC64_STD(SCM_SVC_PIL, PAS_IS_SUPPORTED), SCM_ARGS1,
                                  gLavParams.PasId, 0, 0, 0, &R)) && R.X[0] == 0 && R.X[1] == 1) {
            Bits |= 1u << 7;
        }
    }
    if (LavScmIsCallAvailable(SCM_SVC_BOOT, BOOT_SET_REMOTE_STATE)) Bits |= 1u << 8;
    LAVLOG("probe bits %08lx\n", Bits);
    return Bits;
}

NTSTATUS
LavPasInitImage(_In_ ULONG PasId, _In_ ULONG64 MdataPa, _Out_ LAV_SMC_RESULT *Res)
{
    NTSTATUS St = LavSmcCall(SMC64_STD(SCM_SVC_PIL, PAS_INIT_IMAGE), SCM_ARGS2_VAL_RW,
                             PasId, MdataPa, 0, 0, Res);
    return NT_SUCCESS(St) ? LavScmToStatus(LAVSTG_INIT, Res, TRUE) : St;
}

NTSTATUS
LavPasMemSetup(_In_ ULONG PasId, _In_ ULONG64 Addr, _In_ ULONG64 Size, _Out_ LAV_SMC_RESULT *Res)
{
    NTSTATUS St = LavSmcCall(SMC64_STD(SCM_SVC_PIL, PAS_MEM_SETUP), SCM_ARGS3,
                             PasId, Addr, Size, 0, Res);
    return NT_SUCCESS(St) ? LavScmToStatus(LAVSTG_MEMSETUP, Res, TRUE) : St;
}

NTSTATUS
LavPasAuthAndReset(_In_ ULONG PasId, _Out_ LAV_SMC_RESULT *Res)
{
    NTSTATUS St = LavSmcCall(SMC64_STD(SCM_SVC_PIL, PAS_AUTH_AND_RESET), SCM_ARGS1,
                             PasId, 0, 0, 0, Res);
    return NT_SUCCESS(St) ? LavScmToStatus(LAVSTG_AUTH, Res, TRUE) : St;
}

NTSTATUS
LavPasShutdown(_In_ ULONG PasId, _Out_ LAV_SMC_RESULT *Res)
{
    NTSTATUS St = LavSmcCall(SMC64_STD(SCM_SVC_PIL, PAS_SHUTDOWN), SCM_ARGS1,
                             PasId, 0, 0, 0, Res);
    return NT_SUCCESS(St) ? LavScmToStatus(LAVSTG_SHUTDOWN, Res, TRUE) : St;
}

//
// SET_REMOTE_STATE(state 0 = SCM_GPU_ZAP_SHADER_RESUME, pas): MiCode adreno_a5xx.c:2256-2272 uses
// scm_call2_atomic (0xC200010A), mainline a5xx_gpu.c:642-660 a standard call (0x4200010A).
//
NTSTATUS
LavPasSetRemoteState(_In_ ULONG State, _In_ ULONG PasId, _In_ BOOLEAN Atomic, _Out_ LAV_SMC_RESULT *Res)
{
    ULONG64 Fn = Atomic ? SMC64_FAST(SCM_SVC_BOOT, BOOT_SET_REMOTE_STATE)
                        : SMC64_STD(SCM_SVC_BOOT, BOOT_SET_REMOTE_STATE);
    NTSTATUS St = LavSmcCall(Fn, SCM_ARGS2, State, PasId, 0, 0, Res);
    return NT_SUCCESS(St) ? LavScmToStatus(LAVSTG_RESUME, Res, TRUE) : St;
}
