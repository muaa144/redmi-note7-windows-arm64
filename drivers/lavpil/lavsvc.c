/*
 * lavsvc.c - Stage-1 provider for qcdxkm8998.sys OsService / SCM / SecSvc interfaces.
 * See lavsvc.h for the contract and the four LavPil hook points.
 *
 * Scope of work this module actually does in stage 1 (GRAPHICS-only, render-only,
 * DisableTzMDSSRestore=1, SecureCarveoutSize=0; RO + kmdpatch sets applied):
 *   - publish the three device interface classes so the three 30 s waits succeed;
 *   - answer OsService start IOCTL 0xC35140D4 with 0xC0000010 (qcdxkm treats it as
 *     success: fn_140273698 compares the reply to the literal 0xC0000010 at
 *     0x140273878 and maps it to w19=0);
 *   - answer OsService teardown 0xC35140D8 with success;
 *   - never be asked a real SCM syscall: the only synchronous ae865c08 SCM consumer in
 *     StartDevice is fn_140276ef8 (SCM id 0x02000C02, MDSS restore), gated off by
 *     [adapter+0x341c]==0 i.e. DisableTzMDSSRestore=1 (gate at 0x140291c00, call at
 *     0x140291c10). Every other ae865c08/16a1ab50 consumer (fn_1402677d8, fn_140276740,
 *     fn_140276b28, fn_14029a940, fn_14029aea8) is an indirect vtable / QueryInterface /
 *     escape method, not reached on the render-only start path.
 *
 * If a device trial ever shows 0x00568004 arriving in stage 1, the SCM request/response
 * buffer must be decoded (DAL/SCM descriptor) and the triggering config removed (confirm
 * DisableTzMDSSRestore=1, or use SMMU "Variant B" CTXI so qcsmmu never maps a secure CB).
 * Until then the stub returns STATUS_NOT_SUPPORTED, which is non-fatal for every caller:
 * the gated qcdxkm path never runs it, and qcsmmu maps on a secure CB would get a clean
 * operation error (0xE0461702), not a bugcheck.
 */

#include <initguid.h>     /* instantiate the DEFINE_GUIDs below in this object */
#include "lavsvc.h"

/* ---- Interface class GUIDs (bytes verified in qcdxkm .rdata, ifaces.md) ---- */
/* 0x14013d780 */ DEFINE_GUID(GUID_LAV_OSSERVICE,
    0x41c66d2a, 0xa9f1, 0x40ca, 0xa3, 0x29, 0xae, 0x09, 0x6c, 0x03, 0xee, 0x68);
/* 0x14013e298 */ DEFINE_GUID(GUID_LAV_SCM,
    0xae865c08, 0x4a07, 0x404d, 0xbe, 0x51, 0xd9, 0xa0, 0x46, 0x5e, 0x23, 0xe5);
/* 0x14013e2d8 */ DEFINE_GUID(GUID_LAV_SECSVC,
    0x16a1ab50, 0x7413, 0x4875, 0x89, 0x3d, 0x2e, 0x5a, 0xa0, 0xb7, 0x98, 0x88);

#define LAVSVC_TAG 'vSaL'   /* 'LaSv' */

#if DBG
#define LAVSVC_LOG(fmt, ...) \
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "LAVSVC: " fmt, __VA_ARGS__)
#else
#define LAVSVC_LOG(fmt, ...) ((void)0)
#endif

_Use_decl_annotations_
NTSTATUS
LavSvcRegister(PLAVSVC Svc, PDEVICE_OBJECT Pdo)
{
    NTSTATUS st;

    PAGED_CODE();
    RtlZeroMemory(Svc, sizeof(*Svc));
    Svc->Pdo = Pdo;

    st = IoRegisterDeviceInterface(Pdo, &GUID_LAV_OSSERVICE, NULL, &Svc->OsServiceLink);
    if (!NT_SUCCESS(st)) {
        LAVSVC_LOG("IoRegisterDeviceInterface(OsService) = %08lx\n", st);
        goto fail;
    }
    Svc->OsServiceReg = TRUE;

    st = IoRegisterDeviceInterface(Pdo, &GUID_LAV_SCM, NULL, &Svc->ScmLink);
    if (!NT_SUCCESS(st)) {
        LAVSVC_LOG("IoRegisterDeviceInterface(SCM) = %08lx\n", st);
        goto fail;
    }
    Svc->ScmReg = TRUE;

    st = IoRegisterDeviceInterface(Pdo, &GUID_LAV_SECSVC, NULL, &Svc->SecLink);
    if (!NT_SUCCESS(st)) {
        LAVSVC_LOG("IoRegisterDeviceInterface(SecSvc) = %08lx\n", st);
        goto fail;
    }
    Svc->SecReg = TRUE;

    LAVSVC_LOG("registered 3 interfaces on PDO %p\n", Pdo);
    return STATUS_SUCCESS;

fail:
    LavSvcCleanup(Svc);
    return st;
}

static NTSTATUS
LavSvcSetOne(PUNICODE_STRING Link, BOOLEAN On, PBOOLEAN Flag)
{
    NTSTATUS st;

    if (Link->Buffer == NULL || Link->Length == 0) {
        return STATUS_SUCCESS;              /* never registered - nothing to toggle */
    }
    st = IoSetDeviceInterfaceState(Link, On);
    if (NT_SUCCESS(st)) {
        *Flag = On;
    } else {
        LAVSVC_LOG("IoSetDeviceInterfaceState(%wZ, %u) = %08lx\n", Link, (ULONG)On, st);
    }
    return st;
}

_Use_decl_annotations_
NTSTATUS
LavSvcEnable(PLAVSVC Svc)
{
    NTSTATUS st, first = STATUS_SUCCESS;

    PAGED_CODE();
    /* Enable all three even if one fails, so qcdxkm can open whichever did come up. */
    st = LavSvcSetOne(&Svc->OsServiceLink, TRUE, &Svc->OsServiceOn);
    if (!NT_SUCCESS(st) && NT_SUCCESS(first)) first = st;
    st = LavSvcSetOne(&Svc->ScmLink,       TRUE, &Svc->ScmOn);
    if (!NT_SUCCESS(st) && NT_SUCCESS(first)) first = st;
    st = LavSvcSetOne(&Svc->SecLink,       TRUE, &Svc->SecOn);
    if (!NT_SUCCESS(st) && NT_SUCCESS(first)) first = st;

    LAVSVC_LOG("enable: OsService=%u SCM=%u SecSvc=%u\n",
               Svc->OsServiceOn, Svc->ScmOn, Svc->SecOn);
    return first;
}

_Use_decl_annotations_
VOID
LavSvcDisable(PLAVSVC Svc)
{
    PAGED_CODE();
    if (Svc->OsServiceOn) { (VOID)IoSetDeviceInterfaceState(&Svc->OsServiceLink, FALSE); Svc->OsServiceOn = FALSE; }
    if (Svc->ScmOn)       { (VOID)IoSetDeviceInterfaceState(&Svc->ScmLink,       FALSE); Svc->ScmOn       = FALSE; }
    if (Svc->SecOn)       { (VOID)IoSetDeviceInterfaceState(&Svc->SecLink,       FALSE); Svc->SecOn       = FALSE; }
}

_Use_decl_annotations_
VOID
LavSvcCleanup(PLAVSVC Svc)
{
    PAGED_CODE();
    if (Svc->OsServiceReg) { RtlFreeUnicodeString(&Svc->OsServiceLink); Svc->OsServiceReg = FALSE; }
    if (Svc->ScmReg)       { RtlFreeUnicodeString(&Svc->ScmLink);       Svc->ScmReg       = FALSE; }
    if (Svc->SecReg)       { RtlFreeUnicodeString(&Svc->SecLink);       Svc->SecReg       = FALSE; }
}

_Use_decl_annotations_
BOOLEAN
LavSvcDispatchIoctl(PLAVSVC Svc,
                    ULONG Code,
                    PVOID InBuf,
                    ULONG InLen,
                    PVOID OutBuf,
                    ULONG OutLen,
                    PIO_STATUS_BLOCK Ios)
{
    UNREFERENCED_PARAMETER(InBuf);
    UNREFERENCED_PARAMETER(InLen);

    Ios->Information = 0;

    switch (Code) {

    case IOCTL_LAV_OSSVC_START:
        /*
         * fn_140273698 sends a 0x60-byte input (type word {2,1}, the OsService device
         * object, and three qcdxkm callbacks at +0x50/+0x58/+0x60). The donor OsService
         * returns STATUS_INVALID_DEVICE_REQUEST and qcdxkm turns exactly that value into
         * success (literal 0xC0000010 at 0x140273878, branch 0x1402737e4). Returning the
         * same value keeps the callbacks unregistered, which is what we want: nothing on
         * the TZ side will try to call back into qcdxkm. Output buffer is not read.
         */
        InterlockedIncrement(&Svc->OsStartCount);
        Ios->Status = STATUS_INVALID_DEVICE_REQUEST;   /* 0xC0000010 -> qcdxkm success */
        LAVSVC_LOG("OsService START (0xC35140D4) -> 0xC0000010\n");
        return TRUE;

    case IOCTL_LAV_OSSVC_TEARDOWN:
        /* fn_140290bb8, 4-byte input; result only logged by qcdxkm. */
        InterlockedIncrement(&Svc->OsTeardownCount);
        Ios->Status = STATUS_SUCCESS;
        LAVSVC_LOG("OsService TEARDOWN (0xC35140D8) -> SUCCESS\n");
        return TRUE;

    case IOCTL_LAV_SCM_SYSCALL:
        /*
         * Not expected in a render-only GRAPHICS-only stage-1 start (see file header).
         * If it ever arrives, fail it cleanly: the gated qcdxkm MDSS path never runs it,
         * and qcsmmu secure-CB map would see a normal operation error, never a bugcheck.
         * Zero any output so no stack data leaks back to the caller.
         */
        InterlockedIncrement(&Svc->ScmCount);
        if (OutBuf != NULL && OutLen != 0) {
            RtlZeroMemory(OutBuf, OutLen);
        }
        Ios->Status = STATUS_NOT_SUPPORTED;            /* 0xC00000BB */
        LAVSVC_LOG("SCM syscall (0x00568004) seen - NOT expected in stage 1; -> NOT_SUPPORTED\n");
        return TRUE;

    default:
        /* Not one of ours: let LavPil handle it (PIL 0x9C41xxxx etc.). */
        InterlockedIncrement(&Svc->UnknownCount);
        return FALSE;
    }
}
