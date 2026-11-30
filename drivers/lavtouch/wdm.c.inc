/*++

LavTouch 0.2.0 - WDM plumbing (PnP / power / AddDevice / DriverEntry). The touch logic itself
(beacons, VHF reports, the polling thread) is in lavtouch.c; this file is #included at its end so
everything stays in one translation unit.

--*/

static NTSTATUS
LavStartThread(_In_ PDEVICE_CONTEXT Ctx)
{
    HANDLE H;
    OBJECT_ATTRIBUTES Oa;
    NTSTATUS St;

    Ctx->Stop = 0;
    InitializeObjectAttributes(&Oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    St = PsCreateSystemThread(&H, THREAD_ALL_ACCESS, &Oa, NULL, NULL, LavPollThread, Ctx);
    LavBeacon(4, NT_SUCCESS(St) ? B_GREEN : B_RED);
    if (!NT_SUCCESS(St)) {
        return St;
    }
    St = ObReferenceObjectByHandle(H, SYNCHRONIZE, *PsThreadType, KernelMode, (PVOID *) &Ctx->Thread, NULL);
    ZwClose(H);
    return St;
}

static VOID
LavStopThread(_In_ PDEVICE_CONTEXT Ctx)
{
    if (Ctx->Thread != NULL) {
        InterlockedExchange(&Ctx->Stop, 1);
        KeWaitForSingleObject(Ctx->Thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Ctx->Thread);
        Ctx->Thread = NULL;
    }
}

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

NTSTATUS
LavPnp(_In_ PDEVICE_OBJECT Dev, _Inout_ PIRP Irp)
{
    PDEVICE_CONTEXT Ctx = (PDEVICE_CONTEXT) Dev->DeviceExtension;
    PIO_STACK_LOCATION Sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS St;

    switch (Sp->MinorFunction) {
    case IRP_MN_START_DEVICE:
        St = LavForwardAndWait(Ctx, Irp);
        LAVBB("START_DEVICE lower -> %08lx\n", St);
        if (NT_SUCCESS(St)) {
            if (Ctx->Vhf != NULL) {
                NTSTATUS Vs = VhfStart(Ctx->Vhf);
                LAVBB("VhfStart -> %08lx\n", Vs);
                LavBeacon(3, NT_SUCCESS(Vs) ? B_GREEN : B_RED);
            }
            if (!Ctx->Started) {
                Ctx->Started = TRUE;
                LavStartThread(Ctx);
            }
            St = STATUS_SUCCESS;                           // touch problems must not fail the device
        }
        Irp->IoStatus.Status = St;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return St;

    case IRP_MN_REMOVE_DEVICE:
        LAVBB("REMOVE_DEVICE\n");
        LavStopThread(Ctx);
        if (Ctx->BattClass != NULL) {
            BatteryClassUnload(Ctx->BattClass);
            Ctx->BattClass = NULL;
        }
        if (Ctx->Vhf != NULL) {
            VhfDelete(Ctx->Vhf, TRUE);
            Ctx->Vhf = NULL;
        }
        Irp->IoStatus.Status = STATUS_SUCCESS;
        IoSkipCurrentIrpStackLocation(Irp);
        St = IoCallDriver(Ctx->Lower, Irp);
        IoDetachDevice(Ctx->Lower);
        IoDeleteDevice(Dev);
        return St;

    case IRP_MN_SURPRISE_REMOVAL:
    case IRP_MN_QUERY_REMOVE_DEVICE:
    case IRP_MN_CANCEL_REMOVE_DEVICE:
    case IRP_MN_QUERY_STOP_DEVICE:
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

NTSTATUS
LavPower(_In_ PDEVICE_OBJECT Dev, _Inout_ PIRP Irp)
{
    PDEVICE_CONTEXT Ctx = (PDEVICE_CONTEXT) Dev->DeviceExtension;
    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(Ctx->Lower, Irp);
}

NTSTATUS
LavPass(_In_ PDEVICE_OBJECT Dev, _Inout_ PIRP Irp)
{
    PDEVICE_CONTEXT Ctx = (PDEVICE_CONTEXT) Dev->DeviceExtension;
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Ctx->Lower, Irp);
}

//
// 0.4.0: the battery class driver's clients (compbatt) open the device and send battery IOCTLs
//
NTSTATUS
LavCreateClose(_In_ PDEVICE_OBJECT Dev, _Inout_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(Dev);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS
LavIoctl(_In_ PDEVICE_OBJECT Dev, _Inout_ PIRP Irp)
{
    PDEVICE_CONTEXT Ctx = (PDEVICE_CONTEXT) Dev->DeviceExtension;
    if (Ctx->BattClass != NULL) {
        NTSTATUS St = BatteryClassIoctl(Ctx->BattClass, Irp);      // completes what it handles
        if (St != STATUS_NOT_SUPPORTED) {
            return St;
        }
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Ctx->Lower, Irp);
}

NTSTATUS
LavAddDevice(_In_ PDRIVER_OBJECT Driver, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT Fdo;
    PDEVICE_CONTEXT Ctx;
    VHF_CONFIG Cfg;
    NTSTATUS St;

    LavBeacon(1, B_WHITE);
    St = IoCreateDevice(Driver, sizeof(DEVICE_CONTEXT), NULL, FILE_DEVICE_UNKNOWN,
                        FILE_DEVICE_SECURE_OPEN, FALSE, &Fdo);
    LAVBB("IoCreateDevice -> %08lx\n", St);
    if (!NT_SUCCESS(St)) {
        LavBeacon(1, B_RED);
        return St;
    }
    Ctx = (PDEVICE_CONTEXT) Fdo->DeviceExtension;
    RtlZeroMemory(Ctx, sizeof(*Ctx));
    Ctx->Self = Fdo;
    Ctx->Pdo = Pdo;
    Ctx->Lower = IoAttachDeviceToDeviceStack(Fdo, Pdo);
    if (Ctx->Lower == NULL) {
        IoDeleteDevice(Fdo);
        LavBeacon(1, B_RED);
        return STATUS_NO_SUCH_DEVICE;
    }
    Fdo->Flags |= (Ctx->Lower->Flags & (DO_POWER_PAGABLE | DO_BUFFERED_IO | DO_DIRECT_IO));
    LavBeacon(1, B_GREEN);

    VHF_CONFIG_INIT(&Cfg, Fdo, sizeof(gReportDescriptor), (PUCHAR) gReportDescriptor);
    Cfg.VendorID = 0x2717;          // Xiaomi
    Cfg.ProductID = 0x7A01;
    Cfg.VersionNumber = 0x0002;
    St = VhfCreate(&Cfg, &Ctx->Vhf);
    LAVBB("VhfCreate -> %08lx\n", St);
    LavBeacon(2, NT_SUCCESS(St) ? B_GREEN : B_RED);
    if (!NT_SUCCESS(St)) {
        Ctx->Vhf = NULL;                                   // the device still starts, just no touch
    }
    Fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

VOID
LavUnload(_In_ PDRIVER_OBJECT Driver)
{
    UNREFERENCED_PARAMETER(Driver);
    LAVBB("unload\n");
    LavLogClose();
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    ULONG I;
    UNREFERENCED_PARAMETER(RegistryPath);
    KeInitializeMutex(&gLogLock, 0);                       // black box log (lavtouch.c)
    gLogInit = TRUE;
    LavBeacon(0, B_WHITE);
    LAVBB("DriverEntry (WDM 0.6.1: touch, remote, power key, battery, charging, black box, rotation)\n");
    for (I = 0; I <= IRP_MJ_MAXIMUM_FUNCTION; I++) {
        DriverObject->MajorFunction[I] = LavPass;
    }
    DriverObject->MajorFunction[IRP_MJ_PNP] = LavPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = LavPower;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = LavCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = LavCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = LavCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = LavIoctl;
    DriverObject->DriverExtension->AddDevice = LavAddDevice;
    DriverObject->DriverUnload = LavUnload;
    return STATUS_SUCCESS;
}
