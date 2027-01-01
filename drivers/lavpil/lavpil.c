/*++

LavPil - WDM plumbing: DriverEntry, AddDevice, PnP, power, create/close, device control,
registry parameters, diagnostics and the SMC crash-loop guard.

Device: ACPI\LAVP0001 (no resources). Interface: {E2EB84C1-4068-4994-A48F-F3AC0D38DC29}, enabled
after START_DEVICE. qcdxkm8998.sys finds it with IoGetDeviceInterfaces (no waiting), opens it twice
(IoGetDeviceObjectPointer and WdfIoTargetOpen by name, GENERIC_READ|GENERIC_WRITE) and sends
IRP_MJ_DEVICE_CONTROL through WdfIoTargetSendIoctlSynchronously at PASSIVE_LEVEL.
--*/
#include "lavpil.h"
#include "gpu_power.h"

// {E2EB84C1-4068-4994-A48F-F3AC0D38DC29}  qcdxkm8998.sys PAGEDATA 0x14034a038
static const GUID LavPilInterfaceGuid =
    { 0xe2eb84c1, 0x4068, 0x4994, { 0xa4, 0x8f, 0xf3, 0xac, 0x0d, 0x38, 0xdc, 0x29 } };
// {C7E8FDE3-884C-42C4-8226-BBD6AF3E2281}  GFXSUC, qcdxkm8998.sys PAGEDATA 0x14034a028
static const GUID LavGfxSucGuid =
    { 0xc7e8fde3, 0x884c, 0x42c4, { 0x82, 0x26, 0xbb, 0xd6, 0xaf, 0x3e, 0x22, 0x81 } };

LAVPIL_PARAMS gLavParams;
static UNICODE_STRING gRegPath;
static WCHAR gRegPathBuf[256];

DRIVER_INITIALIZE DriverEntry;
static DRIVER_ADD_DEVICE LavAddDevice;
static DRIVER_UNLOAD LavUnload;
static DRIVER_DISPATCH LavPnp, LavPower, LavPass, LavCreateClose, LavIoctl, LavInternalIoctl;

// ------------------------------------------------------------------------------------------------
// registry
// ------------------------------------------------------------------------------------------------

static NTSTATUS
LavOpenKey(_In_ BOOLEAN Diag, _In_ BOOLEAN Create, _Out_ HANDLE *Key)
{
    WCHAR Buf[320];
    UNICODE_STRING Path;
    OBJECT_ATTRIBUTES Oa;
    HANDLE Params = NULL;
    NTSTATUS St;

    *Key = NULL;
    RtlInitEmptyUnicodeString(&Path, Buf, sizeof(Buf));
    St = RtlAppendUnicodeStringToString(&Path, &gRegPath);
    if (NT_SUCCESS(St)) {
        St = RtlAppendUnicodeToString(&Path, L"\\Parameters");
    }
    if (!NT_SUCCESS(St)) {
        return St;
    }
    InitializeObjectAttributes(&Oa, &Path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    St = Create ? ZwCreateKey(&Params, KEY_ALL_ACCESS, &Oa, 0, NULL, REG_OPTION_NON_VOLATILE, NULL)
                : ZwOpenKey(&Params, KEY_READ, &Oa);
    if (!NT_SUCCESS(St) || !Diag) {
        *Key = Params;
        return St;
    }
    {
        UNICODE_STRING Sub = RTL_CONSTANT_STRING(L"Diag");
        InitializeObjectAttributes(&Oa, &Sub, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, Params, NULL);
        St = Create ? ZwCreateKey(Key, KEY_ALL_ACCESS, &Oa, 0, NULL, REG_OPTION_NON_VOLATILE, NULL)
                    : ZwOpenKey(Key, KEY_READ, &Oa);
        ZwClose(Params);
    }
    return St;
}

static BOOLEAN
LavRegQuery(_In_ HANDLE Key, _In_ PCWSTR Name, _Out_ ULONG64 *Value)
{
    UCHAR Buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 16];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PKEY_VALUE_PARTIAL_INFORMATION) Buf;
    UNICODE_STRING N;
    ULONG Len;

    *Value = 0;
    if (Key == NULL) {
        return FALSE;
    }
    RtlInitUnicodeString(&N, Name);
    if (!NT_SUCCESS(ZwQueryValueKey(Key, &N, KeyValuePartialInformation, Info, sizeof(Buf), &Len))) {
        return FALSE;
    }
    if (Info->Type == REG_DWORD && Info->DataLength == 4) {
        ULONG V;
        RtlCopyMemory(&V, Info->Data, 4);
        *Value = V;
        return TRUE;
    }
    if (Info->Type == REG_QWORD && Info->DataLength == 8) {
        RtlCopyMemory(Value, Info->Data, 8);
        return TRUE;
    }
    return FALSE;
}

static ULONG
LavRegDword(_In_ HANDLE Key, _In_ PCWSTR Name, _In_ ULONG Default)
{
    ULONG64 V;
    return LavRegQuery(Key, Name, &V) ? (ULONG) V : Default;
}

static VOID
LavRegSet(_In_ HANDLE Key, _In_ PCWSTR Name, _In_ ULONG Type, _In_reads_bytes_(Size) const VOID *Data, _In_ ULONG Size)
{
    UNICODE_STRING N;
    RtlInitUnicodeString(&N, Name);
    ZwSetValueKey(Key, &N, 0, Type, (PVOID) Data, Size);
}

static VOID
LavRegSetDword(_In_ HANDLE Key, _In_ PCWSTR Name, _In_ ULONG Value)
{
    LavRegSet(Key, Name, REG_DWORD, &Value, sizeof(Value));
}

static VOID
LavRegSetQword(_In_ HANDLE Key, _In_ PCWSTR Name, _In_ ULONG64 Value)
{
    LavRegSet(Key, Name, REG_QWORD, &Value, sizeof(Value));
}

static VOID
LavReadParams(VOID)
{
    HANDLE K = NULL;
    ULONG64 V;

    LavOpenKey(FALSE, FALSE, &K);                         // missing key = all defaults
    gLavParams.ZapBase        = LavRegQuery(K, L"ZapBase", &V) ? V : 0ull;
    gLavParams.ZapSize        = LavRegDword(K, L"ZapSize", 0x00A00000u);
    gLavParams.PasId          = LavRegDword(K, L"PasId", 13);
    gLavParams.ReloadPolicy   = LavRegDword(K, L"ReloadPolicy", ReloadRetain);
    gLavParams.EnableSmc      = LavRegDword(K, L"EnableSmc", 1);
    gLavParams.DryRun         = LavRegDword(K, L"DryRun", 0);
    gLavParams.SmcGuardLimit  = LavRegDword(K, L"SmcGuardLimit", 2);
    gLavParams.PowerCheck     = LavRegDword(K, L"PowerCheck", 1);
    gLavParams.ProbeAtStart   = LavRegDword(K, L"ProbeAtStart", 0);
    gLavParams.CleanupOnError = LavRegDword(K, L"CleanupOnError", 0);
    gLavParams.ResumeAtomic   = LavRegDword(K, L"ResumeAtomic", 1);
    gLavParams.RetryAfterFail = LavRegDword(K, L"RetryAfterFail", 0);
    gLavParams.DeferLoadErrors = LavRegDword(K, L"DeferLoadErrors", 1);
    gLavParams.SelfTest       = LavRegDword(K, L"SelfTest", 0);
    gLavParams.LoadOrder      = LavRegDword(K, L"LoadOrder", 0);
    if (K != NULL) {
        ZwClose(K);
    }
    if (gLavParams.ReloadPolicy > ReloadFull) {
        gLavParams.ReloadPolicy = ReloadRetain;
    }
    LAVLOG("params: ZapBase %llx ZapSize %lx PasId %lu ReloadPolicy %lu EnableSmc %lu DryRun %lu "
           "Guard %lu PowerCheck %lu ProbeAtStart %lu CleanupOnError %lu ResumeAtomic %lu RetryAfterFail %lu\n",
           gLavParams.ZapBase, gLavParams.ZapSize, gLavParams.PasId, gLavParams.ReloadPolicy,
           gLavParams.EnableSmc, gLavParams.DryRun, gLavParams.SmcGuardLimit, gLavParams.PowerCheck,
           gLavParams.ProbeAtStart, gLavParams.CleanupOnError, gLavParams.ResumeAtomic,
           gLavParams.RetryAfterFail);
    LAVLOG("params: DeferLoadErrors %lu SelfTest %lu LoadOrder %lu\n", gLavParams.DeferLoadErrors, gLavParams.SelfTest,
           gLavParams.LoadOrder);
}

//
// Diagnostics for offline reading (TWRP / reg load): Services\LavPil\Parameters\Diag.
//
VOID
LavDiagSave(_In_ PDEVICE_CONTEXT Ctx, _In_ PCWSTR Event)
{
    HANDLE K;
    UNICODE_STRING E;
    static const CHAR Ver[] = LAVPIL_VERSION;
    WCHAR VerW[16];
    ULONG I;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !NT_SUCCESS(LavOpenKey(TRUE, TRUE, &K))) {
        return;
    }
    for (I = 0; I < RTL_NUMBER_OF(VerW) - 1 && Ver[I] != 0; I++) {
        VerW[I] = (WCHAR) Ver[I];
    }
    VerW[I] = 0;
    RtlInitUnicodeString(&E, Event);
    LavRegSet(K, L"Event", REG_SZ, E.Buffer, E.Length + sizeof(WCHAR));
    LavRegSet(K, L"Version", REG_SZ, VerW, (I + 1) * sizeof(WCHAR));
    LavRegSetDword(K, L"State", (ULONG) Ctx->State);
    LavRegSetDword(K, L"LastStatus", (ULONG) Ctx->LastStatus);
    LavRegSetDword(K, L"LastLoadError", (ULONG) Ctx->LastLoadError);
    LavRegSetDword(K, L"DeferredStatus", (ULONG) Ctx->DeferredStatus);
    LavRegSetQword(K, L"LastX0", Ctx->LastSmc.X[0]);
    LavRegSetQword(K, L"LastX1", Ctx->LastSmc.X[1]);
    LavRegSetDword(K, L"LastInterrupted", Ctx->LastSmc.Interrupted);
    LavRegSetDword(K, L"LastBusy", Ctx->LastSmc.Busy);
    LavRegSetDword(K, L"ProbeBits", Ctx->ProbeBits);
    LavRegSetDword(K, L"LoadCount", Ctx->LoadCount);
    LavRegSetDword(K, L"AuthCount", Ctx->AuthCount);
    LavRegSetDword(K, L"UnloadCount", Ctx->UnloadCount);
    LavRegSetDword(K, L"TzCalls", Ctx->TzCalls);
    LavRegSetDword(K, L"Opens", (ULONG) Ctx->Opens);
    LavRegSetQword(K, L"MetadataPa", (ULONG64) Ctx->MdataPa.QuadPart);
    LavRegSetDword(K, L"PrepareStatus", (ULONG) Ctx->PrepareStatus);
    LavRegSetDword(K, L"PwrGccGpuCfgAhb", Ctx->PwrRaw[0]);
    LavRegSetDword(K, L"PwrGccGpuBimcGfx", Ctx->PwrRaw[1]);
    LavRegSetDword(K, L"PwrGccBimcGfx", Ctx->PwrRaw[2]);
    LavRegSetDword(K, L"PwrCxGdscr", Ctx->PwrRaw[3]);
    LavRegSetDword(K, L"PwrGxGdscr", Ctx->PwrRaw[4]);
    LavRegSetDword(K, L"PwrGfx3dCbcr", Ctx->PwrRaw[5]);
    ZwFlushKey(K);
    ZwClose(K);
}

//
// SMC crash-loop guard: the counter is raised and flushed to disk before the first SMC of a
// request and cleared when TZ has answered. If the SMC never returns (bugcheck, hang, forced
// reboot), the counter stays raised; after SmcGuardLimit such boots LavPil stops calling TZ and
// every LOAD fails cleanly (Basic Display keeps working). Reset: set Diag\SmcGuard to 0 offline.
//
NTSTATUS
LavGuardEnter(VOID)
{
    HANDLE K;
    ULONG G;

    if (!gLavParams.EnableSmc) {
        LAVLOG("SMC disabled by EnableSmc=0\n");
        return LAVST(LAVSTG_GUARD, 1);
    }
    if (gLavParams.SmcGuardLimit == 0) {
        return STATUS_SUCCESS;
    }
    if (!NT_SUCCESS(LavOpenKey(TRUE, TRUE, &K))) {
        return STATUS_SUCCESS;                            // registry not writable: no guard, go on
    }
    G = LavRegDword(K, L"SmcGuard", 0);
    if (G >= gLavParams.SmcGuardLimit) {
        ZwClose(K);
        LAVLOG("SMC guard tripped (%lu unfinished SMC sessions) - TZ calls disabled\n", G);
        return LAVST(LAVSTG_GUARD, 2);
    }
    LavRegSetDword(K, L"SmcGuard", G + 1);
    ZwFlushKey(K);
    ZwClose(K);
    return STATUS_SUCCESS;
}

VOID
LavGuardLeave(VOID)
{
    HANDLE K;
    if (gLavParams.SmcGuardLimit == 0 || !NT_SUCCESS(LavOpenKey(TRUE, TRUE, &K))) {
        return;
    }
    LavRegSetDword(K, L"SmcGuard", 0);
    ZwFlushKey(K);
    ZwClose(K);
}

// ------------------------------------------------------------------------------------------------
// PnP / power plumbing (same shape as LavTouch wdm.c.inc)
// ------------------------------------------------------------------------------------------------

static NTSTATUS
LavSyncCompletion(_In_ PDEVICE_OBJECT Dev, _In_ PIRP Irp, _In_opt_ PVOID Event)
{
    UNREFERENCED_PARAMETER(Dev);
    UNREFERENCED_PARAMETER(Irp);
    KeSetEvent((PKEVENT) Event, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS
LavForwardAndWait(_In_ PDEVICE_CONTEXT Ctx, _In_ PIRP Irp)
{
    KEVENT Ev;
    NTSTATUS St;
    KeInitializeEvent(&Ev, NotificationEvent, FALSE);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, LavSyncCompletion, &Ev, TRUE, TRUE, TRUE);
    St = IoCallDriver(Ctx->Lower, Irp);
    if (St == STATUS_PENDING) {
        KeWaitForSingleObject(&Ev, Executive, KernelMode, FALSE, NULL);
        St = Irp->IoStatus.Status;
    }
    return St;
}

static NTSTATUS
LavStart(_Inout_ PDEVICE_CONTEXT Ctx)
{
    NTSTATUS St;
    ULONG GateDiag = 0;

    // Per-boot gate (install.md 3.3): on a boot without the GPU trial option nothing is offered to
    // qcdxkm/qcsmmu and no SMC is ever issued; failing the start keeps GPU0 and MMU1 held by _DEP.
    Ctx->GateOpen = LavGpuGateDecide(&GateDiag);
    LavGpuGateSaveDiag(GateDiag);
    LAVLOG("gpu gate: %s (diag %04lx)\n", Ctx->GateOpen ? "OPEN" : "closed", GateDiag);
    if (!Ctx->GateOpen) {
        return STATUS_DEVICE_NOT_READY;
    }

    // H7000 (SDM660): there is no PEP/RPM client here.  Power up the GPU and its GPUCC clocks
    // ourselves before qcdxkm8998 touches the hardware.  On the lavender reference this was done
    // by LavSDHC at boot; LavPil is the dependency of GPU0/MMU1, so doing it here is equivalent.
    {
        NTSTATUS PwrSt;
        NTSTATUS ClkSt = STATUS_SUCCESS;
        HANDLE K = NULL;

        PwrSt = LavGpuPowerOn();
        if (NT_SUCCESS(PwrSt)) {
            ClkSt = LavGpuSetFixedClock(LAV_GPU_KHZ_266);
        }
        LAVLOG("gpu power -> %08lx, fixed clock -> %08lx\n", PwrSt, ClkSt);
        if (NT_SUCCESS(LavOpenKey(TRUE, TRUE, &K))) {
            LavRegSetDword(K, L"GpuPowerStatus", (ULONG) PwrSt);
            LavRegSetDword(K, L"GpuClockStatus", (ULONG) ClkSt);
            ZwFlushKey(K);
            ZwClose(K);
        }
        if (!NT_SUCCESS(PwrSt)) {
            LAVLOG("GPU power-on failed, not enabling the PIL interface\n");
            return PwrSt;
        }
    }

    KeWaitForSingleObject(&Ctx->Lock, Executive, KernelMode, FALSE, NULL);
    if (Ctx->Mdata == NULL) {
        Ctx->PrepareStatus = LavPasPrepare(Ctx);
        Ctx->LastStatus = Ctx->PrepareStatus;
    }
    if (gLavParams.ProbeAtStart && NT_SUCCESS(Ctx->PrepareStatus) && !Ctx->Probed && !gLavParams.DryRun) {
        if (NT_SUCCESS(LavGuardEnter())) {
            Ctx->ProbeBits = LavScmProbe();
            Ctx->Probed = TRUE;
            LavGuardLeave();
        }
    }
    LavDiagSave(Ctx, L"start");
    KeReleaseMutex(&Ctx->Lock, FALSE);

    if (Ctx->IfName.Buffer != NULL && !Ctx->IfEnabled) {
        St = IoSetDeviceInterfaceState(&Ctx->IfName, TRUE);
        Ctx->IfEnabled = NT_SUCCESS(St);
        LAVLOG("interface %wZ enable -> %08lx\n", &Ctx->IfName, St);
    }
    St = LavSvcEnable(&Ctx->Svc);               // the three interfaces qcdxkm waits 30 s for
    LAVLOG("OsService/SCM/SecSvc interfaces enable -> %08lx\n", St);
    return STATUS_SUCCESS;
}

static VOID
LavStop(_Inout_ PDEVICE_CONTEXT Ctx)
{
    LAV_SMC_RESULT R;

    LavSvcDisable(&Ctx->Svc);
    if (Ctx->IfEnabled) {
        IoSetDeviceInterfaceState(&Ctx->IfName, FALSE);
        Ctx->IfEnabled = FALSE;
    }
    KeWaitForSingleObject(&Ctx->Lock, Executive, KernelMode, FALSE, NULL);
    if (gLavParams.ReloadPolicy == ReloadFull && !gLavParams.DryRun &&
        (Ctx->State == PasAuthed || Ctx->State == PasLoaded) && NT_SUCCESS(LavGuardEnter())) {
        LAVLOG("remove: SHUTDOWN -> %08lx\n", LavPasShutdown(gLavParams.PasId, &R));
        LavGuardLeave();
        Ctx->State = PasIdle;
    }
    LavPasRelease(Ctx);
    KeReleaseMutex(&Ctx->Lock, FALSE);
}

static NTSTATUS
LavPnp(_In_ PDEVICE_OBJECT Dev, _Inout_ PIRP Irp)
{
    PDEVICE_CONTEXT Ctx = (PDEVICE_CONTEXT) Dev->DeviceExtension;
    PIO_STACK_LOCATION Sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS St;

    switch (Sp->MinorFunction) {
    case IRP_MN_START_DEVICE:
        St = LavForwardAndWait(Ctx, Irp);
        LAVLOG("START_DEVICE lower -> %08lx\n", St);
        if (NT_SUCCESS(St)) {
            St = LavStart(Ctx);             // image/carve-out problems do not fail the start: LOAD reports them
            Ctx->Started = NT_SUCCESS(St);
        }
        Irp->IoStatus.Status = St;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return St;

    case IRP_MN_QUERY_STOP_DEVICE:
    case IRP_MN_QUERY_REMOVE_DEVICE:
        // the GPU depends on what TZ holds for us and qcdxkm keeps our file objects: refuse
        if (Ctx->State == PasLoaded || Ctx->State == PasAuthed || Ctx->Opens > 0) {
            LAVLOG("veto query-stop/remove (state %u, opens %ld)\n", (ULONG) Ctx->State, Ctx->Opens);
            Irp->IoStatus.Status = STATUS_DEVICE_BUSY;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return STATUS_DEVICE_BUSY;
        }
        Irp->IoStatus.Status = STATUS_SUCCESS;
        break;

    case IRP_MN_SURPRISE_REMOVAL:
        LavStop(Ctx);
        Irp->IoStatus.Status = STATUS_SUCCESS;
        break;

    case IRP_MN_REMOVE_DEVICE:
        LAVLOG("REMOVE_DEVICE\n");
        LavStop(Ctx);
        Irp->IoStatus.Status = STATUS_SUCCESS;
        IoSkipCurrentIrpStackLocation(Irp);
        St = IoCallDriver(Ctx->Lower, Irp);
        if (Ctx->IfName.Buffer != NULL) {
            RtlFreeUnicodeString(&Ctx->IfName);
        }
        LavSvcCleanup(&Ctx->Svc);
        IoDetachDevice(Ctx->Lower);
        IoDeleteDevice(Dev);
        return St;

    case IRP_MN_CANCEL_REMOVE_DEVICE:
    case IRP_MN_CANCEL_STOP_DEVICE:
    case IRP_MN_STOP_DEVICE:
        Irp->IoStatus.Status = STATUS_SUCCESS;
        break;

    default:
        break;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Ctx->Lower, Irp);
}

static NTSTATUS
LavPower(_In_ PDEVICE_OBJECT Dev, _Inout_ PIRP Irp)
{
    PDEVICE_CONTEXT Ctx = (PDEVICE_CONTEXT) Dev->DeviceExtension;
    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(Ctx->Lower, Irp);
}

static NTSTATUS
LavPass(_In_ PDEVICE_OBJECT Dev, _Inout_ PIRP Irp)
{
    PDEVICE_CONTEXT Ctx = (PDEVICE_CONTEXT) Dev->DeviceExtension;
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Ctx->Lower, Irp);
}

//
// IRP_MJ_CREATE / CLEANUP / CLOSE: qcdxkm opens the interface twice per connection
// (IoGetDeviceObjectPointer + WdfIoTargetOpen) - any number of opens is fine.
//
static NTSTATUS
LavCreateClose(_In_ PDEVICE_OBJECT Dev, _Inout_ PIRP Irp)
{
    PDEVICE_CONTEXT Ctx = (PDEVICE_CONTEXT) Dev->DeviceExtension;
    PIO_STACK_LOCATION Sp = IoGetCurrentIrpStackLocation(Irp);

    if (Sp->MajorFunction == IRP_MJ_CREATE) {
        LONG N = InterlockedIncrement(&Ctx->Opens);
        LAVLOG("open #%ld (requestor %s)\n", N, Irp->RequestorMode == KernelMode ? "kernel" : "user");
    } else if (Sp->MajorFunction == IRP_MJ_CLOSE) {
        InterlockedDecrement(&Ctx->Opens);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static BOOLEAN
LavGuidIs(_In_reads_bytes_(16) const VOID *P, _In_ const GUID *G)
{
    return RtlCompareMemory(P, G, sizeof(GUID)) == sizeof(GUID);
}

//
// IRP_MJ_DEVICE_CONTROL. All three codes are METHOD_BUFFERED: input in SystemBuffer, output written
// back to SystemBuffer, IoStatus.Information = bytes of output.
//
static NTSTATUS
LavIoctl(_In_ PDEVICE_OBJECT Dev, _Inout_ PIRP Irp)
{
    PDEVICE_CONTEXT Ctx = (PDEVICE_CONTEXT) Dev->DeviceExtension;
    PIO_STACK_LOCATION Sp = IoGetCurrentIrpStackLocation(Irp);
    ULONG Code = Sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG InLen = Sp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutLen = Sp->Parameters.DeviceIoControl.OutputBufferLength;
    PUCHAR Buf = (PUCHAR) Irp->AssociatedIrp.SystemBuffer;
    ULONG_PTR Info = 0;
    PCWSTR Event = L"ioctl";
    NTSTATUS St;

    if (Irp->RequestorMode != KernelMode) {
        St = STATUS_ACCESS_DENIED;
        goto done;
    }
    if (Code == IOCTL_LAV_OSSVC_START || Code == IOCTL_LAV_OSSVC_TEARDOWN || Code == IOCTL_LAV_SCM_SYSCALL) {
        IO_STATUS_BLOCK Ios;
        Ios.Status = STATUS_NOT_SUPPORTED;
        Ios.Information = 0;
        if (LavSvcDispatchIoctl(&Ctx->Svc, Code, Buf, InLen, Buf, OutLen, &Ios)) {
            LAVLOG("svc ioctl %08lx in %lu out %lu -> %08lx\n", Code, InLen, OutLen, Ios.Status);
            Irp->IoStatus = Ios;
            St = Ios.Status;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return St;
        }
    }
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        St = LAVST(LAVSTG_REQUEST, 0xF0);
        if (Code == IOCTL_PIL_TZ_LOAD_IMAGE && gLavParams.DeferLoadErrors) {
            InterlockedExchange((volatile LONG *) &Ctx->DeferredStatus, St);    // reported by the next AUTH
            St = STATUS_SUCCESS;
        }
        goto done;
    }
    KeWaitForSingleObject(&Ctx->Lock, Executive, KernelMode, FALSE, NULL);
    switch (Code) {
    case IOCTL_PIL_TZ_LOAD_IMAGE: {
        WCHAR Path[64];
        ULONG I, N;
        ULONG64 At = 0;
        LAVPIL_LOAD_IN Hdr;

        Event = L"load";
        Ctx->LoadCount++;
        if (Buf == NULL || InLen < FIELD_OFFSET(LAVPIL_LOAD_IN, Path)) {
            St = LAVST(LAVSTG_REQUEST, 1);
            goto load_failed;
        }
        RtlCopyMemory(&Hdr, Buf, FIELD_OFFSET(LAVPIL_LOAD_IN, Path));
        N = (InLen - FIELD_OFFSET(LAVPIL_LOAD_IN, Path)) / sizeof(WCHAR);
        for (I = 0; I < N && I < RTL_NUMBER_OF(Path) - 1; I++) {
            RtlCopyMemory(&Path[I], Buf + FIELD_OFFSET(LAVPIL_LOAD_IN, Path) + I * sizeof(WCHAR), sizeof(WCHAR));
            if (Path[I] == 0) {
                break;
            }
        }
        Path[I] = 0;
        LAVLOG("LOAD in %lu out %lu subsys %08lx pas %lu path '%ws'\n", InLen, OutLen,
               Hdr.Subsystem.Data1, Hdr.PasId, Path);
        if (!LavGuidIs(&Hdr.Subsystem, &LavGfxSucGuid)) {
            St = STATUS_NOT_SUPPORTED;          // e.g. the Venus image of the video path
            break;
        }
        if (Hdr.PasId != gLavParams.PasId) {
            St = LAVST(LAVSTG_REQUEST, 3);
            goto load_failed;
        }
        Ctx->DeferredStatus = STATUS_SUCCESS;
        St = LavPasLoad(Ctx, &At);
    load_failed:
        // Every failure of a zap LOAD is held back and returned by the following AUTH: on a failed
        // LOAD qcdxkm clears its zap-enable bit and would start the CP with no zap at the next power-up.
        // The only immediate error is a LOAD for another subsystem GUID (STATUS_NOT_SUPPORTED above).
        if (!NT_SUCCESS(St)) {
            Ctx->LastLoadError = St;
            if (gLavParams.DeferLoadErrors) {
                // keep qcdxkm's zap path armed (e6c bit 9): the error comes back from AUTH
                LAVLOG("LOAD failed %08lx - deferred to AUTH (DeferLoadErrors=1)\n", St);
                Ctx->DeferredStatus = St;
                St = STATUS_SUCCESS;
                At = 0;
            }
        }
        if (NT_SUCCESS(St) && OutLen >= sizeof(ULONG64)) {
            RtlCopyMemory(Buf, &At, sizeof(At));    // qcpil returns a 64-bit address here; qcdxkm ignores it
            Info = sizeof(ULONG64);
        }
        break;
    }
    case IOCTL_PIL_TZ_AUTH_IMAGE_AND_RESET:
        Event = L"auth";
        Ctx->AuthCount++;
        LAVLOG("AUTH in %lu out %lu\n", InLen, OutLen);
        if (!NT_SUCCESS(Ctx->DeferredStatus)) {
            St = Ctx->DeferredStatus;               // the LOAD before this AUTH really failed
            Ctx->DeferredStatus = STATUS_SUCCESS;
            LAVLOG("AUTH: returning the deferred LOAD error %08lx (no TZ call)\n", St);
            break;
        }
        St = LavPasAuth(Ctx);
        break;

    case IOCTL_PIL_UNLOAD_IMAGE:
        Event = L"unload";
        Ctx->UnloadCount++;
        Ctx->DeferredStatus = STATUS_SUCCESS;
        LAVLOG("UNLOAD in %lu out %lu\n", InLen, OutLen);
        if (Buf != NULL && InLen >= sizeof(GUID) && !LavGuidIs(Buf, &LavGfxSucGuid)) {
            St = STATUS_NOT_SUPPORTED;
            break;
        }
        St = LavPasUnload(Ctx);
        break;

    default:
        LAVLOG("unsupported IOCTL %08lx (in %lu out %lu)\n", Code, InLen, OutLen);
        St = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }
    Ctx->LastStatus = St;
    LAVLOG("%ws -> %08lx (state %u)\n", Event, St, (ULONG) Ctx->State);
    if (!NT_SUCCESS(St) || Ctx->DiagState != (LONG) Ctx->State || Ctx->DiagStatus != St) {
        Ctx->DiagState = (LONG) Ctx->State;     // registry write + flush only when something changed
        Ctx->DiagStatus = St;
        LavDiagSave(Ctx, Event);
    }
    KeReleaseMutex(&Ctx->Lock, FALSE);

done:
    Irp->IoStatus.Status = St;
    Irp->IoStatus.Information = NT_SUCCESS(St) ? Info : 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return St;
}

//
// qcdxkm sends the external IOCTL (WdfIoTargetSendIoctlSynchronously, slot 0x5d0 at 0x14027ded8);
// the internal path only takes our three codes and passes everything else to ACPI below.
//
static NTSTATUS
LavInternalIoctl(_In_ PDEVICE_OBJECT Dev, _Inout_ PIRP Irp)
{
    ULONG Code = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode;
    if (Code == IOCTL_PIL_TZ_LOAD_IMAGE || Code == IOCTL_PIL_TZ_AUTH_IMAGE_AND_RESET ||
        Code == IOCTL_PIL_UNLOAD_IMAGE || Code == IOCTL_LAV_OSSVC_START ||
        Code == IOCTL_LAV_OSSVC_TEARDOWN || Code == IOCTL_LAV_SCM_SYSCALL) {
        return LavIoctl(Dev, Irp);
    }
    return LavPass(Dev, Irp);
}

static NTSTATUS
LavAddDevice(_In_ PDRIVER_OBJECT Driver, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT Fdo;
    PDEVICE_CONTEXT Ctx;
    NTSTATUS St;

    St = IoCreateDevice(Driver, sizeof(DEVICE_CONTEXT), NULL, FILE_DEVICE_UNKNOWN,
                        FILE_DEVICE_SECURE_OPEN, FALSE, &Fdo);
    if (!NT_SUCCESS(St)) {
        LAVLOG("IoCreateDevice -> %08lx\n", St);
        return St;
    }
    Ctx = (PDEVICE_CONTEXT) Fdo->DeviceExtension;
    RtlZeroMemory(Ctx, sizeof(*Ctx));
    Ctx->Self = Fdo;
    Ctx->Pdo = Pdo;
    Ctx->State = PasIdle;
    KeInitializeMutex(&Ctx->Lock, 0);
    Ctx->Lower = IoAttachDeviceToDeviceStack(Fdo, Pdo);
    if (Ctx->Lower == NULL) {
        IoDeleteDevice(Fdo);
        return STATUS_NO_SUCH_DEVICE;
    }
    Fdo->Flags |= (Ctx->Lower->Flags & DO_POWER_PAGABLE);
    Fdo->Flags |= DO_BUFFERED_IO;
    St = IoRegisterDeviceInterface(Pdo, &LavPilInterfaceGuid, NULL, &Ctx->IfName);
    LAVLOG("AddDevice: IoRegisterDeviceInterface -> %08lx\n", St);
    if (!NT_SUCCESS(St)) {
        Ctx->IfName.Buffer = NULL;              // the device still starts; qcdxkm will not find it
    }
    St = LavSvcRegister(&Ctx->Svc, Pdo);
    LAVLOG("AddDevice: LavSvcRegister -> %08lx\n", St);
    Ctx->DiagState = -1;
    Fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static VOID
LavUnload(_In_ PDRIVER_OBJECT Driver)
{
    UNREFERENCED_PARAMETER(Driver);
    LAVLOG("unload\n");
}

//
// Stand-alone TrustZone trial (Parameters\SelfTest): every step is traced, the result goes to Diag.
// The context is static: after a successful AUTH the zap stays in TZ until the next boot, and a later
// PnP start of the real device on the same boot would find TZ busy - the trial is for boots where
// qcdxkm does not run.
//
static DEVICE_CONTEXT gSelfTestCtx;

static VOID
LavSelfTest(VOID)
{
    PDEVICE_CONTEXT Ctx = &gSelfTestCtx;
    ULONG64 At = 0;
    NTSTATUS St;

    RtlZeroMemory(Ctx, sizeof(*Ctx));
    KeInitializeMutex(&Ctx->Lock, 0);
    Ctx->State = PasIdle;
    LAVLOG("selftest level %lu begin\n", gLavParams.SelfTest);
    if (gLavParams.SelfTest == 4) {
        St = LavRegionTest();
        Ctx->LastStatus = St;
        LavDiagSave(Ctx, L"regiontest");
        LAVLOG("selftest end: region test %08lx\n", St);
        return;
    }
    St = LavGuardEnter();
    if (NT_SUCCESS(St)) {
        Ctx->ProbeBits = LavScmProbe();
        Ctx->Probed = TRUE;
        LavGuardLeave();
        St = (Ctx->ProbeBits & 3u) ? STATUS_SUCCESS : LAVST(LAVSTG_PROBE, 1);
    }
    LAVLOG("selftest: probe bits %08lx -> %08lx\n", Ctx->ProbeBits, St);
    if (NT_SUCCESS(St) && gLavParams.SelfTest >= 2) {
        Ctx->PrepareStatus = LavPasPrepare(Ctx);
        St = Ctx->PrepareStatus;
        LAVLOG("selftest: prepare -> %08lx\n", St);
        if (NT_SUCCESS(St)) {
            St = LavPasLoad(Ctx, &At);
            LAVLOG("selftest: LOAD -> %08lx (state %u, at %llx)\n", St, (ULONG) Ctx->State, At);
        }
        if (NT_SUCCESS(St) && gLavParams.SelfTest >= 3) {
            St = LavPasAuth(Ctx);
            LAVLOG("selftest: AUTH -> %08lx (state %u)\n", St, (ULONG) Ctx->State);
        }
    }
    Ctx->LastStatus = St;
    LavDiagSave(Ctx, L"selftest");
    LAVLOG("selftest end: %08lx, state %u, TZ calls %lu, x0 %llx x1 %llx\n", St, (ULONG) Ctx->State,
           Ctx->TzCalls, Ctx->LastSmc.X[0], Ctx->LastSmc.X[1]);
    LavPasRelease(Ctx);
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    ULONG I;

    RtlInitEmptyUnicodeString(&gRegPath, gRegPathBuf, sizeof(gRegPathBuf));
    RtlCopyUnicodeString(&gRegPath, RegistryPath);
    LAVLOG("DriverEntry %s (%wZ)\n", LAVPIL_VERSION, RegistryPath);
    LavReadParams();
    for (I = 0; I <= IRP_MJ_MAXIMUM_FUNCTION; I++) {
        DriverObject->MajorFunction[I] = LavPass;
    }
    DriverObject->MajorFunction[IRP_MJ_PNP] = LavPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = LavPower;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = LavCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = LavCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = LavCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = LavIoctl;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = LavInternalIoctl;
    DriverObject->DriverExtension->AddDevice = LavAddDevice;
    DriverObject->DriverUnload = LavUnload;
    if (gLavParams.SelfTest != 0) {
        LavSelfTest();
        return STATUS_UNSUCCESSFUL;             // on purpose: the image unloads, the test can be repeated
    }
    return STATUS_SUCCESS;
}
