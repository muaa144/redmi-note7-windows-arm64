/*
 * lavsvc.h - Stage-1 provider for the three device interfaces that
 *            qcdxkm8998.sys waits for inside DxgkDdiStartDevice:
 *              OsService  {41C66D2A-A9F1-40CA-A329-AE096C03EE68}
 *              SCM        {AE865C08-4A07-404D-BE51-D9A0465E23E5}
 *              SecSvc     {16A1AB50-7413-4875-893D-2E5AA0B79888}
 *
 * This is a self-contained ADD-ON to LavPil (ACPI LPIL / HID LAVP0001).
 * It replaces no existing LavPil code; it is called from four LavPil sites.
 *
 * WHY: qcdxkm fn_140290db8 (OsService) and fn_140291118 (SCM, SecSvc) each call
 * fn_14027dc98 -> IoRegisterPlugPlayNotification(EventCategoryDeviceInterfaceChange=2,
 * flags=PNPNOTIFY_DEVICE_INTERFACE_INCLUDE_EXISTING_INTERFACES=1) and then
 * KeWaitForSingleObject for 30 s. Missing any of the three -> 0xC0000001 and
 * StartDevice fails with Code 10 (renderonly.md section 8, renderonly.review section 4).
 * Because qcdxkm passes INCLUDE_EXISTING_INTERFACES, an interface that LavPil has
 * already enabled fires the arrival callback immediately: no 30 s delay.
 *
 * HOOKS INTO lavpil.c (add `LAVSVC Svc;` and `PDEVICE_OBJECT Pdo;` to DEVICE_CONTEXT):
 *
 *   (1) AddDevice, right after the existing IoRegisterDeviceInterface(PDO, PIL):
 *          Ctx->Pdo = Pdo;                             // the ACPI PDO LavPil attaches to
 *          status = LavSvcRegister(&Ctx->Svc, Ctx->Pdo);
 *
 *   (2) IRP_MN_START_DEVICE, after the lower driver returns and after the existing
 *       IoSetDeviceInterfaceState(&Ctx->PilLink, TRUE):
 *          LavSvcEnable(&Ctx->Svc);                    // enable all three BEFORE GPU0 starts
 *       If LavGpuGateDecide(NULL) closed the gate (install.md), skip BOTH the PIL
 *       enable and LavSvcEnable so GPU0/MMU1 stay held by _DEP.
 *
 *   (3) IRP_MN_STOP_DEVICE / IRP_MN_SURPRISE_REMOVAL / IRP_MN_REMOVE_DEVICE:
 *          LavSvcDisable(&Ctx->Svc);                   // on remove, then:
 *          LavSvcCleanup(&Ctx->Svc);
 *
 *   (4) LavIoctl, reached from BOTH IRP_MJ_DEVICE_CONTROL and
 *       IRP_MJ_INTERNAL_DEVICE_CONTROL, BEFORE the PIL (0x9C41xxxx) switch:
 *          if (LavSvcDispatchIoctl(&Ctx->Svc, Code, InBuf, InLen,
 *                                  OutBuf, OutLen, &Irp->IoStatus)) {
 *              Status = Irp->IoStatus.Status;          // complete and return
 *              goto complete;
 *          }
 *       OsService IOCTL 0xC35140D4/0xC35140D8 arrive as IRP_MJ_INTERNAL_DEVICE_CONTROL
 *       (qcdxkm uses WdfIoTargetSendInternalIoctlSynchronously, slot +0x5e0), so the
 *       dispatch MUST be wired into the internal path too.
 *
 * All three interfaces are registered on the SAME LavPil device as the PIL interface,
 * so every consumer open (IoGetDeviceObjectPointer + WdfIoTargetOpen) lands on the
 * one LavPil dispatch; requests are told apart by IoControlCode alone. The device must
 * stay non-exclusive (IoCreateDevice Exclusive=FALSE) - LavPil already is.
 */

#ifndef LAVSVC_H
#define LAVSVC_H

#include <wdm.h>

/* IOCTL codes qcdxkm issues to these interfaces (proven, see ifaces.md). */
#define IOCTL_LAV_OSSVC_START     0xC35140D4u   /* fn_140273698, INTERNAL, start   */
#define IOCTL_LAV_OSSVC_TEARDOWN  0xC35140D8u   /* fn_140290bb8, INTERNAL, teardown*/
#define IOCTL_LAV_SCM_SYSCALL     0x00568004u   /* ae865c08/16a1ab50 SCM syscall   */

typedef struct _LAVSVC {
    PDEVICE_OBJECT  Pdo;              /* ACPI PDO the interfaces are registered on   */
    UNICODE_STRING  OsServiceLink;    /* 41c66d2a symbolic link                      */
    UNICODE_STRING  ScmLink;          /* ae865c08 symbolic link                      */
    UNICODE_STRING  SecLink;          /* 16a1ab50 symbolic link                      */
    BOOLEAN         OsServiceReg, ScmReg, SecReg;
    BOOLEAN         OsServiceOn,  ScmOn,  SecOn;

    /* Diagnostic counters (mirror to Services\lavpil\Parameters\Diag if wanted).  */
    volatile LONG   OsStartCount;     /* 0xC35140D4 answered                         */
    volatile LONG   OsTeardownCount;  /* 0xC35140D8 answered                         */
    volatile LONG   ScmCount;         /* 0x00568004 seen (NOT expected in stage 1)   */
    volatile LONG   UnknownCount;     /* any other code reaching the dispatch        */
} LAVSVC, *PLAVSVC;

/* Register the three device interface classes on Pdo. Call once from AddDevice. */
NTSTATUS LavSvcRegister(_Inout_ PLAVSVC Svc, _In_ PDEVICE_OBJECT Pdo);

/* Enable all three (IoSetDeviceInterfaceState TRUE). Call from START_DEVICE, before GPU0. */
NTSTATUS LavSvcEnable(_Inout_ PLAVSVC Svc);

/* Disable all three. Call from REMOVE/STOP. */
VOID LavSvcDisable(_Inout_ PLAVSVC Svc);

/* Free the symbolic-link strings. Call from REMOVE after LavSvcDisable. */
VOID LavSvcCleanup(_Inout_ PLAVSVC Svc);

/*
 * Dispatch one device-control request. Returns TRUE if Code belongs to one of the
 * three interfaces (Ios filled in); FALSE if the caller should keep handling it
 * (e.g. a PIL 0x9C41xxxx code). Must run at PASSIVE_LEVEL (it does no real work).
 */
BOOLEAN LavSvcDispatchIoctl(_Inout_ PLAVSVC Svc,
                            _In_ ULONG Code,
                            _In_reads_bytes_opt_(InLen) PVOID InBuf,
                            _In_ ULONG InLen,
                            _Out_writes_bytes_opt_(OutLen) PVOID OutBuf,
                            _In_ ULONG OutLen,
                            _Out_ PIO_STATUS_BLOCK Ios);

#endif /* LAVSVC_H */
