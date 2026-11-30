/*++

Copyright (c) 2002-2014  Microsoft Corporation

Module Name:

    sdhc.c

Abstract:

    This file contains the code that interfaces with standard host controller
    implementations.

Author:

    Greg Garbern (greggar) 01-May-2014

Environment:

    Kernel mode only.

Revision History:

    Greg Garbern (greggar) 12-June-2014

--*/

#include <ntddk.h>
#include <sdport.h>
#include "sdhc.h"

//
// v0.30 I/O statistics (one request at a time, so plain globals are enough). Read with kd:
//   dq lavsdhc!gIoCmds L6  ->  cmds, blocks (512 B), total QPC, max QPC, errors, (t0)
//
volatile LONGLONG gIoCmds, gIoBlocks, gIoQpc, gIoMaxQpc, gIoErrs, gIoT0;
volatile ULONG gIoBlk;
volatile ULONG gIoSpeed;    // v0.31: last SDPORT_BUS_SPEED set by sdport (2 = High, 6 = DDR50, 8 = HS200)
volatile ULONG gIoKhz;      // v0.32: core clock actually programmed (kHz)
volatile ULONG gTunePass;   // v0.32: good-phase mask of the last tuning (bit n = phase n)
volatile LONG  gTunePhase;  // v0.32: selected phase (-1 = tuning failed)
volatile ULONG gTuneRuns;   // v0.32: number of tuning executions
volatile ULONG gTuneErr;    // v0.32: INT|ERR status of the last failed tuning command
volatile ULONG gTuneDiff;   // v0.33: mismatching bytes of the last failed tuning read
volatile ULONG gIoLastErr;  // v0.34: last error: cmd index << 24 | direction << 16 | error status
volatile ULONG gIoErrDataCrc, gIoErrDataTo, gIoErrCmdCrc;   // v0.34: error counts by type
VOID SdhcMsmApplyTiming(_In_ PSDHC_EXTENSION SdhcExtension);
BOOLEAN SdhcMsmTuningRead(_In_ PSDHC_EXTENSION SdhcExtension);
//
// v0.40: HS200 at the full 192 MHz, guarded three ways so a bad link can never cost data:
//   1. after tuning, a read self-test (LAV_HS_VERIFY single-block reads, each compared with the
//      first read of the same block) - any error or difference -> back to 100 MHz before Windows
//      sends its first request at the new speed;
//   2. while running, LAV_HS_ERR_LIMIT failed data requests -> back to 100 MHz for the rest of the
//      boot (the failed requests are retried by the storage stack at the safe speed);
//   3. 100 MHz is the mode that has been in use since v0.34 (HS200 timing, fixed feedback clock).
//   kd: dd lavsdhc!gHsMaxKhz L8  -> cap, errors at high speed, fallback (0 no, 1 pending, 2 done,
//       3 self-test failed), self-test reads ok / failed / different, last failing status, reason
//
#ifndef LAV_HS200_MAX_KHZ
#define LAV_HS200_MAX_KHZ 192000
#endif
#define LAV_HS_VERIFY     256
#define LAV_HS_ERR_LIMIT  3
volatile ULONG gHsMaxKhz = LAV_HS200_MAX_KHZ;
volatile ULONG gHsErrs;
volatile ULONG gHsFallback;
volatile ULONG gHsVerify[5];
BOOLEAN SdhcMsmVerifyRead(_In_ PSDHC_EXTENSION SdhcExtension, _In_ ULONG Lba, _Out_ PULONG Sum);
//
// v0.41: HS400. The port driver only ever sees HS200: it brings the card to HS200 at 192 MHz and
// asks for tuning. At the end of a successful tuning + read self-test the driver itself walks
// card and host on to HS400 (the sequence of Linux mmc_select_hs400 + sdhci-msm), repeats the
// read self-test against the checksums taken in HS200, and on ANY failure walks back to HS200
// (mmc_hs400_to_hs200). Three failed data requests while in HS400 also walk back.
//   kd: dd lavsdhc!gHs400 L10
//   [0] 0 not tried, 1 running in HS400, 2 walked back to HS200, 3 walk back failed
//   [1] last step reached (10..19 enter, 30..39 leave)   [2] status / card response at that step
//   [3] self-test reads ok   [4] failed   [5] different from HS200   [6] DLL status after calibration
//   [7] card RCA   [8] data errors seen in HS400   [9] why it walked back (step, or 99 = runtime errors)
//
#ifndef LAV_HS400
#define LAV_HS400 1
#endif
volatile ULONG gHs400[10];
volatile ULONG gHs400Cmd16;         // v0.42: CMD16 from the port driver answered with CMD13 while in HS400
volatile ULONG gCmdTrace[129];      // v0.42: command history ring (see SdhcSendCommand)
static ULONG gHsSum[64];            // checksums of blocks 0..63 as read in HS200 (self-test)
VOID SdhcMsmEnterHs400(_In_ PSDHC_EXTENSION SdhcExtension);
VOID SdhcMsmLeaveHs400(_In_ PSDHC_EXTENSION SdhcExtension, _In_ ULONG Why);

#ifdef ALLOC_PRAGMA
    #pragma alloc_text(INIT, DriverEntry)
#endif

//-----------------------------------------------------------------------------
// SlotExtension routines.
//-----------------------------------------------------------------------------

NTSTATUS
DriverEntry(
    _In_ PVOID DriverObject,
    _In_ PVOID RegistryPath
    )

/*++

Routine Description:

    This routine is the entry point for the standard sdhsot miniport driver.

Arguments:

    DriverObject - DriverObject for the standard host controller.

    RegistryPath - Registry path for this standard host controller.

Return Value:

    NTSTATUS

--*/

{

    SDPORT_INITIALIZATION_DATA InitializationData;

    RtlZeroMemory(&InitializationData, sizeof(InitializationData));
    InitializationData.StructureSize = sizeof(InitializationData);

    //
    // Initialize the entry points/callbacks for the miniport interface.
    //

    InitializationData.GetSlotCount = SdhcGetSlotCount;
    InitializationData.GetSlotCapabilities = SdhcGetSlotCapabilities;
    InitializationData.Initialize = SdhcSlotInitialize;
    InitializationData.IssueBusOperation = SdhcSlotIssueBusOperation;
    InitializationData.GetCardDetectState = SdhcSlotGetCardDetectState;
    InitializationData.GetWriteProtectState = SdhcSlotGetWriteProtectState;
    InitializationData.Interrupt = SdhcSlotInterrupt;
    InitializationData.IssueRequest = SdhcSlotIssueRequest;
    InitializationData.GetResponse = SdhcSlotGetResponse;
    InitializationData.ToggleEvents = SdhcSlotToggleEvents;
    InitializationData.ClearEvents = SdhcSlotClearEvents;
    InitializationData.RequestDpc = SdhcRequestDpc;
    InitializationData.SaveContext = SdhcSaveContext;
    InitializationData.RestoreContext = SdhcRestoreContext;
    InitializationData.PowerControlCallback = SdhcPoFxPowerControlCallback;
    InitializationData.Cleanup = SdhcCleanup;

    //
    // Provide the number of slots and their size.
    //

    InitializationData.PrivateExtensionSize = sizeof(SDHC_EXTENSION);
    InitializationData.CrashdumpSupported = TRUE;

    //
    // Hook up the IRP dispatch routines.
    //
    
    return SdPortInitialize(DriverObject, RegistryPath, &InitializationData);
}

NTSTATUS
SdhcGetSlotCount(
    _In_ PSD_MINIPORT Miniport,
    _Out_ PUCHAR SlotCount
    )

/*++

Routine Description:

    Return the number of slots present on this controller.

Arguments:

    Argument - Functional device object for this controller.

Return value:

    STATUS_UNSUCCESSFUL - PCI config space was unable to be queried.

    STATUS_INVALID_PARAMETER - Invalid underlying bus type for the miniport.

    STATUS_SUCCESS - SlotCount returned properly.

--*/

{

    SDPORT_BUS_TYPE BusType;
    UCHAR Data;
    NTSTATUS Status;

    *SlotCount = 0;
    BusType = Miniport->ConfigurationInfo.BusType;
    switch (BusType) {
    case SdBusTypeAcpi:

        //
        // We don't currently have a mechanism to query the slot count for ACPI
        // enumerated host controllers. Default to one slot.
        //

        *SlotCount = 1;
        Status = STATUS_SUCCESS;
        break;

    case SdBusTypePci:
        Data = 0;
        Status = SdPortGetPciConfigSpace(Miniport, 
                                         SDHC_PCICFG_SLOT_INFORMATION,
                                         &Data,
                                         sizeof(Data));

        if (!NT_SUCCESS(Status)) {
            return Status;
        }

        *SlotCount = (Data >> 4) + 1;
        if ((*SlotCount) > 6) {

            NT_ASSERT((*SlotCount) <= 6);

            Status = STATUS_UNSUCCESSFUL;
        }

        SdhcInitializePciConfigSpace(Miniport);
        Status = STATUS_SUCCESS;
        break;

    default:

        NT_ASSERT((BusType == SdBusTypeAcpi) || (BusType == SdBusTypePci));

        *SlotCount = 1;
        Status = STATUS_INVALID_PARAMETER;
        break;
    }

    return Status;
}

VOID
SdhcGetSlotCapabilities(
    _In_ PVOID PrivateExtension,
    _Out_ PSDPORT_CAPABILITIES Capabilities
    )

/*++

Routine Description:

    Override for miniport to provide host register mapping information if the
    memory range provideed by the underlying bus isn't sufficient.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

    Capabilities - Miniport provided capabilities.

Return value:

    STATUS_SUCCESS - Capabilities returned successfully.

--*/

{

    PSDHC_EXTENSION SdhcExtension;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    RtlCopyMemory(Capabilities, 
                  &SdhcExtension->Capabilities,
                  sizeof(SdhcExtension->Capabilities));
}

NTSTATUS
SdhcSlotInitialize(
    _In_ PVOID PrivateExtension,
    _In_ PHYSICAL_ADDRESS PhysicalBase,
    _In_ PVOID VirtualBase,
    _In_ ULONG Length,
    _In_ BOOLEAN CrashdumpMode
    )

/*++

Routine Description:

    Initialize the miniport for standard host controllers.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

    PhysicalBase - Physical base address of the host controller register space.

    VirtualBase - Mapped register space.

    Length - Length of the host register set in bytes.

    CrashdumpMode - whether this miniport is being used for crashdump.

Return value:

    NTSTATUS

--*/

{

    PSDPORT_CAPABILITIES Capabilities;
    SDHC_CAPABILITIES_REGISTER CapabilitiesReg;
    SDHC_CAPABILITIES2_REGISTER Capabilities2Reg;
    ULONG CurrentLimits;
    ULONG CurrentLimitMax;
    ULONG CurrentLimitMask;
    ULONG CurrentLimitShift;
    UCHAR Index;
    PSDHC_EXTENSION SdhcExtension;
    USHORT SpecVersion;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;

    //
    // Initialize the SDHC_EXTENSION register space.
    //

    SdhcExtension->PhysicalBaseAddress = PhysicalBase;
    SdhcExtension->BaseAddress = VirtualBase;
    SdhcExtension->BaseAddressSpaceSize = Length;
    SdhcExtension->BaseAddressDebug = 
        (PSD_HOST_CONTROLLER_REGISTERS) VirtualBase;

    //
    // Check whether the driver is in crashdump mode.
    //

    SdhcExtension->CrashdumpMode = CrashdumpMode;

    //
    // Initialize host capabilities.
    //

    Capabilities = (PSDPORT_CAPABILITIES) &SdhcExtension->Capabilities;
    CapabilitiesReg.AsUlong =
        SdhcReadRegisterUlong(SdhcExtension, SDHC_CAPABILITIES);

    Capabilities2Reg.AsUlong =
        SdhcReadRegisterUlong(SdhcExtension, SDHC_CAPABILITIES2);

    SpecVersion = SdhcReadRegisterUshort(SdhcExtension, SDHC_VERSION);
    Capabilities->SpecVersion = SpecVersion & 0xFF;
    Capabilities->MaximumOutstandingRequests = SDHC_MAX_OUTSTANDING_REQUESTS;
    Capabilities->MaximumBlockSize =
        (USHORT)(512 << CapabilitiesReg.MaxBlockLength);

    Capabilities->MaximumBlockCount = 0xFFFF;
    Capabilities->BaseClockFrequencyKhz =
        CapabilitiesReg.BaseClockFrequency * 1000;

    Capabilities->DmaDescriptorSize =
        sizeof(SDHC_ADMA2_DESCRIPTOR_TABLE_ENTRY) +
        (CapabilitiesReg.SystemBus64Support ?
        sizeof(ULONGLONG) : sizeof(ULONG));

    Capabilities->AlignmentRequirement = 
        (CapabilitiesReg.SystemBus64Support ? 
            sizeof(ULONGLONG) : sizeof(ULONG)) - 1;

    //
    // For small transfers (SDIO) we want to use PIO for performance,
    // for both reads and writes <= 64 bytes.
    //

    //
    // LavSDHC: PIO data path is unreliable on the MSM controller (bus test CMD19 hung waiting for
    // buffer-write-ready). ADMA2 is proven to work (EXT_CSD read), so use DMA for every transfer.
    //

    Capabilities->PioTransferMaxThreshold = 0;
    Capabilities->Flags.UsePioForRead = FALSE;
    Capabilities->Flags.UsePioForWrite = FALSE;

    if (CapabilitiesReg.Adma2Support) {
        Capabilities->Supported.ScatterGatherDma = 1;
    }

    if (CapabilitiesReg.SystemBus64Support) {
        Capabilities->Supported.Address64Bit = 1;
    }

    if (CapabilitiesReg.Support8BitBus) {
        Capabilities->Supported.BusWidth8Bit = 1;
    }

    if (CapabilitiesReg.HighSpeedSupport) {
        Capabilities->Supported.HighSpeed = 1;
    }

    if (Capabilities2Reg.SDR50Support) {
        Capabilities->Supported.SDR50 = 1;
        Capabilities->Supported.SignalingVoltage18V = 1;
    }

    if (Capabilities2Reg.DDR50Support) {
        Capabilities->Supported.DDR50 = 1;
        Capabilities->Supported.SignalingVoltage18V = 1;
    }

    if (Capabilities2Reg.SDR104Support) {
        Capabilities->Supported.SDR104 = 1;
        Capabilities->Supported.SignalingVoltage18V = 1;
    }

    Capabilities->Supported.HS200 = 0;
    Capabilities->Supported.HS400 = 0;

    if (Capabilities2Reg.DriverTypeA) {
        Capabilities->Supported.DriverTypeA = 1;
    }

    if (Capabilities2Reg.DriverTypeC) {
        Capabilities->Supported.DriverTypeC = 1;
    }

    if (Capabilities2Reg.DriverTypeD) {
        Capabilities->Supported.DriverTypeD = 1;
    }

    Capabilities->Supported.DriverTypeB = 1;

    if (Capabilities2Reg.UseTuningForSDR50) {
        Capabilities->Supported.TuningForSDR50 = 1;
    }

    if (Capabilities2Reg.RetuningTimerCount != 0) {
        Capabilities->TuningTimerCountInSeconds =
            (1 << (Capabilities2Reg.RetuningTimerCount - 1));
    }

    if (Capabilities2Reg.RetuningModes == 0) {
        Capabilities->Supported.SoftwareTuning = 1;
    }

    Capabilities->Supported.AutoCmd12 = 1;
    if (SpecVersion >= SDHC_SPEC_VERSION_3) {
        Capabilities->Supported.AutoCmd23 = 1;
    }

    if (CapabilitiesReg.Voltage18) {
        Capabilities->Supported.Voltage18V = 1;
    }

    if (CapabilitiesReg.Voltage30) {
        Capabilities->Supported.Voltage30V = 1;
    }

    if (CapabilitiesReg.Voltage33) {
        Capabilities->Supported.Voltage33V = 1;
    }

    //
    // Find the current limits suppported by the controller.
    //

    CurrentLimitMask = 0;
    CurrentLimitShift = 0;
    if (Capabilities->Supported.Voltage33V) {
        CurrentLimitMask = 0xFF;
        CurrentLimitShift = 0;

    } else if (Capabilities->Supported.Voltage30V) {
        CurrentLimitMask = 0xFF00;
        CurrentLimitShift = 8;

    } else if (Capabilities->Supported.Voltage18V) {
        CurrentLimitMask = 0xFF0000;
        CurrentLimitShift = 16;
    }

    CurrentLimits = SdhcReadRegisterUlong(SdhcExtension, SDHC_MAXIMUM_CURRENT);
    CurrentLimitMax = 
        ((CurrentLimits & CurrentLimitMask) >> CurrentLimitShift) * 4;

    if (CurrentLimitMax >= 800) {
        Capabilities->Supported.Limit800mA = 1;
    }

    if (CurrentLimitMax >= 600) {
        Capabilities->Supported.Limit600mA = 1;
    }

    if (CurrentLimitMax >= 400) {
        Capabilities->Supported.Limit400mA = 1;
    }

    if (CurrentLimitMax >= 200) {
        Capabilities->Supported.Limit200mA = 1;
    }

    //
    // LavSDHC / Qualcomm SDHCI-MSM v5 overrides (SDM660 SDCC1 = embedded eMMC):
    //  - base clock field is broken on MSM (SDHCI_QUIRK_CAP_CLOCK_BASE_BROKEN), clock comes from GCC
    //  - keep it simple and robust: 8-bit, High Speed (<= 50 MHz), no UHS / HS200 / tuning
    //  - fixed, non-removable card
    //

    SdhcExtension->Removable = FALSE;
    Capabilities->BaseClockFrequencyKhz = 50000;
    Capabilities->Supported.BusWidth8Bit = 1;
    Capabilities->Supported.HighSpeed = 1;
    Capabilities->Supported.SDR50 = 0;
    Capabilities->Supported.DDR50 = 0;          // v0.31 test: sdport never selects DDR50 for eMMC
    Capabilities->Supported.SDR104 = 0;
    Capabilities->Supported.HS200 = 1;          // v0.32: 192 MHz SDR, CM DLL tuning (SdhcExecuteTuning)
    Capabilities->Supported.HS400 = 0;
    Capabilities->Supported.SignalingVoltage18V = 1;   // eMMC VCCQ and the pads are 1.8 V already
    Capabilities->Supported.TuningForSDR50 = 0;
    Capabilities->Supported.SoftwareTuning = 0;
    Capabilities->Supported.Voltage18V = 1;
    Capabilities->Supported.Voltage33V = 1;
    MsmInitialize(SdhcExtension);

    //
    // Initialize our array of outstanding requests to keep track
    // of what operations are in flight.
    //

    for (Index = 0;
         Index < Capabilities->MaximumOutstandingRequests;
         Index += 1) {

        RtlZeroMemory(&SdhcExtension->OutstandingRequests[Index], 
                      sizeof(PSDPORT_REQUEST));
    }

    return STATUS_SUCCESS;
}

NTSTATUS
SdhcSlotIssueBusOperation(
    _In_ PVOID PrivateExtension,
    _In_ PSDPORT_BUS_OPERATION BusOperation
    )

/*++

Routine Description:

    Issue host bus operation specified by BusOperation.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

    BusOperation - Bus operation to perform.

Return value:

    NTSTATUS - Return value of the bus operation performed.

--*/

{

    PSDHC_EXTENSION SdhcExtension;
    NTSTATUS Status;

    Status = STATUS_INVALID_PARAMETER;
    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    switch (BusOperation->Type) {
    case SdResetHost:
        Status = SdhcResetHost(SdhcExtension, 
                               BusOperation->Parameters.ResetType);

        break;

    case SdSetClock:
        Status = SdhcSetClock(SdhcExtension,
                              BusOperation->Parameters.FrequencyKhz);

        break;

    case SdSetVoltage:
        Status = SdhcSetVoltage(SdhcExtension,
                                BusOperation->Parameters.Voltage);

        break;

    case SdSetBusWidth:
        Status = SdhcSetBusWidth(SdhcExtension,
                                 BusOperation->Parameters.BusWidth);

        break;

    case SdSetBusSpeed:
        Status = SdhcSetSpeed(SdhcExtension, BusOperation->Parameters.BusSpeed);
        break;

    case SdSetSignalingVoltage:
        Status = 
            SdhcSetSignaling(
                SdhcExtension, 
                (BOOLEAN)(BusOperation->Parameters.SignalingVoltage == 
                          SdSignalingVoltage18));

        break;

    case SdSetDriveStrength:
        //Status = SdhcSetDriveStrength(SdhcExtension,
        //                            BusOperation->Parameters.DriveStrength);
        break;

    case SdSetDriverType:
        //Status = SdhcSetDriverType(SdhcExtension,
        //                         BusOperation->Parameters.DriverType);

        break;

    case SdSetPresetValue:

        //
        // MSM: preset values are broken (SDHCI_QUIRK2_PRESET_VALUE_BROKEN), never enable them.
        //

        Status = STATUS_SUCCESS;
        break;

    case SdSetBlockGapInterrupt:
        Status = SdhcEnableBlockGapInterrupt(
                    SdhcExtension,
                    BusOperation->Parameters.BlockGapIntEnabled);

        break;

    case SdExecuteTuning:
        Status = SdhcExecuteTuning(SdhcExtension);
        break;

    default:
        Status = STATUS_INVALID_PARAMETER;
        break; 
    }

    //
    // LavSDHC/MSM: register writes done by bus operations (HOST_CONTROL2 signaling, power,
    // speed, ...) can raise a PWRCTL request; the controller stalls until it is answered.
    //

    {
        ULONG Pending = 0;
        ULONG Waited;
        for (Waited = 0; Waited < 1000; Waited += 20) {
            Pending |= MsmPwrCtlAck(SdhcExtension);
            KeStallExecutionProcessor(20);
        }
        MsmBar(SdhcExtension, 7, (Pending << 8) | ((ULONG) BusOperation->Type & 0xFF), 16);
        MsmLine(SdhcExtension, "BUS", (ULONG) BusOperation->Type,
                *(PULONG) &BusOperation->Parameters, (ULONG) Status);
    }

    return Status;
}

BOOLEAN
SdhcSlotGetCardDetectState(
    _In_ PVOID PrivateExtension
    )

/*++

Routine Description:

    Determine whether a card is inserted in the slot.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

Return value:

    TRUE - Card is inserted.

    FALSE - Slot is empty.

--*/

{

    PSDHC_EXTENSION SdhcExtension;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    return SdhcIsCardInserted(SdhcExtension);
}

BOOLEAN
SdhcSlotGetWriteProtectState(
    _In_ PVOID PrivateExtension
    )

/*++

Routine Description:

    Determine whether the slot write protection is engaged.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

Return value:

    TRUE - Slot is write protected.

    FALSE - Slot is writable.

--*/

{

    PSDHC_EXTENSION SdhcExtension;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    return SdhcIsWriteProtected(SdhcExtension);
}

BOOLEAN
SdhcSlotInterrupt(
    _In_ PVOID PrivateExtension,
    _Out_ PULONG Events,
    _Out_ PULONG Errors,
    _Out_ PBOOLEAN CardChange,
    _Out_ PBOOLEAN SdioInterrupt,
    _Out_ PBOOLEAN Tuning
    )

/*++

Routine Description:

    Level triggered DIRQL interrupt handler (ISR) for this controller.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

Return value:

    Whether the interrupt is handled.

--*/

{

    PSDHC_EXTENSION SdhcExtension;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    *Events = (ULONG) SdhcGetInterruptStatus(SdhcExtension);

    //
    // If there aren't any events to handle, then we don't need to
    // process anything.
    //

    if (*Events == 0) {
        return FALSE;
    }

    if (*Events & SDHC_IS_ERROR_INTERRUPT) {
        *Errors = (ULONG) SdhcGetErrorStatus(SdhcExtension);
    }

    //
    // LavSDHC: eMMC CMD19 BUS_TEST_W does not return a CRC status token, so the data phase never
    // completes on this controller (data timeout counts SD clocks: ~2^27 @ 400 kHz = minutes).
    // Once the command response arrives, give the 8-byte pattern time to go out, reset the DAT
    // line and report transfer-complete ourselves (Linux likewise ignores data errors on CMD19).
    //

    if ((SdhcExtension->MsmLastCmd == 19) &&
        ((*Events & SDHC_IS_CMD_COMPLETE) != 0) &&
        ((*Events & SDHC_IS_ERROR_INTERRUPT) == 0)) {

        ULONG Tries;

        KeStallExecutionProcessor(2000);
        SdhcWriteRegisterUchar(SdhcExtension, SDHC_RESET, SDHC_RESET_DAT);
        for (Tries = 0; Tries < 1000; Tries++) {
            MsmPwrCtlAck(SdhcExtension);
            if ((SdhcReadRegisterUchar(SdhcExtension, SDHC_RESET) & SDHC_RESET_DAT) == 0) {
                break;
            }
            KeStallExecutionProcessor(10);
        }

        *Events |= SDHC_IS_TRANSFER_COMPLETE;
        SdhcExtension->MsmLastCmd = 0x100 | 19;           // handle once
        MsmLog(SdhcExtension, 5, 19);                      // type 5: synthesized TC for bus test
    }

    MsmLine(SdhcExtension, "INT", *Events,
            (*Events & SDHC_IS_ERROR_INTERRUPT) ? *Errors : 0,
            SdhcReadRegisterUlong(SdhcExtension, SDHC_PRESENT_STATE));

    MsmNoteResult(SdhcExtension, *Events,
                  (*Events & SDHC_IS_ERROR_INTERRUPT) ? *Errors : 0);

    //
    // If a card has changed, notify the port driver.
    //

    if (*Events & SDHC_IS_CARD_DETECT) {
        *CardChange = TRUE;
    }

    //
    // If we have an external SDIO interrupt, notify the port driver.
    //
    
    if (*Events & SDHC_IS_CARD_INTERRUPT) {
        *SdioInterrupt = TRUE; 
    }

    //
    // If there's a tuning request, notify the port driver.
    //

    if (*Events & SDHC_IS_TUNING_INTERRUPT) {
        *Tuning = TRUE;
    }

    //
    // Acknowledge/clear interrupt status. Request completions will occur in
    // the port driver's slot completion DPC. We need to make the members of 
    // SDPORT_REQUEST that only the port driver uses opaque to the miniport.
    // See how Storport does this (if it does).
    //

    SdhcAcknowledgeInterrupts(SdhcExtension, (USHORT) *Events);

    //
    // LavSDHC: TC bookkeeping for MsmRescueTc(). A TC that arrives after the request was already
    // completed by polling must not reach sdport (it would complete the request twice).
    //

    if (*Events & SDHC_IS_TRANSFER_COMPLETE) {
        InterlockedIncrement(&SdhcExtension->MsmIsrTc);
        if (SdhcExtension->MsmSwallowTc) {
            SdhcExtension->MsmSwallowTc = FALSE;
            *Events &= ~SDHC_IS_TRANSFER_COMPLETE;
            MsmLine(SdhcExtension, "SWAL", *Events, 0, 0);
        }
    }

    *Events &= ~(SDHC_IS_CARD_DETECT |
                 SDHC_IS_CARD_INTERRUPT |
                 SDHC_IS_TUNING_INTERRUPT);

    return (*Events != 0) || (*CardChange) || (*SdioInterrupt) || (*Tuning);
}

NTSTATUS
SdhcSlotIssueRequest(
    _In_ PVOID PrivateExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    Issue hardware request specified by Request.

Arguments:

    PrivateExtension - This driver's device extension (SdhcExtension).

    Request - Request operation to perform.

Return value:

    NTSTATUS - Return value of the request performed.

--*/

{

    ULONG Index;
    PSDHC_EXTENSION SdhcExtension;
    NTSTATUS Status;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;

    //
    // Insert the request onto the outstanding requests list.
    //

    //
    // LavSDHC: one request at a time. The sample left the (synchronously completed) ADMA
    // StartTransfer request in the table forever, so the table held a stale pointer and a new
    // command request was never recorded. Track command requests only, always in slot 0.
    //

    UNREFERENCED_PARAMETER(Index);
    if (Request->Type != SdRequestTypeStartTransfer) {
        SdhcExtension->OutstandingRequests[0] = Request;
    }

    //
    // Dispatch the request based off of the request type.
    //

    switch (Request->Type) {
    case SdRequestTypeCommandNoTransfer:
    case SdRequestTypeCommandWithTransfer:
        Status = SdhcSendCommand(SdhcExtension, Request);
        break;

    case SdRequestTypeStartTransfer:
        Status = SdhcStartTransfer(SdhcExtension, Request);
        break;

    default:
        Status = STATUS_NOT_SUPPORTED;
        break;
    }

    return Status;
}

VOID
SdhcSlotGetResponse(
    _In_ PVOID PrivateExtension,
    _In_ PSDPORT_COMMAND Command,
    _Out_ PVOID ResponseBuffer
    )

/*++

Routine Description:

    Return the response data for a given command back to the port driver.

Arguments:

    PrivateExtension - This driver's device extension (SdhcExtension).

    Command - Command for which we're getting the response.

    ResponseBuffer - Response data for the given command.

Return value:

    None.

--*/

{

    PSDHC_EXTENSION SdhcExtension;
    NTSTATUS Status;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    Status = SdhcGetResponse(SdhcExtension, Command, ResponseBuffer);
    NT_ASSERT(NT_SUCCESS(Status));
}

VOID
SdhcRequestDpc(
    _In_ PVOID PrivateExtension,
    _Inout_ PSDPORT_REQUEST Request,
    _In_ ULONG Events,
    _In_ ULONG Errors
    )

/*++

Routine Description:

    DPC for interrupts associated with the given request.

Arguments:

    PrivateExtension - This driver's device extension (SdhcExtension).

    Request - Request operation to perform.

Return value:

    NTSTATUS - Return value of the request performed.

--*/

{

    ULONG Index;
    PSDHC_EXTENSION SdhcExtension;
    NTSTATUS Status;

    //
    // Clear the request's required events if they have completed.
    //

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;

    //
    // LavSDHC v0.17: a request we already completed ourselves (lost-TC rescue) may still get
    // its late events from sdport. Completing it again corrupts the I/O stack: ignore them.
    //

    if ((PVOID) Request == SdhcExtension->MsmRescuedReq) {
        MsmLine(SdhcExtension, "IGN", Events, Errors,
                ((ULONG) Request->Command.Index << 16) | (Request->RequiredEvents & 0xFFFF));
        return;
    }

    Request->RequiredEvents &= ~Events;
    MsmLine(SdhcExtension, "DPC", Events, Errors,
            ((ULONG) Request->Command.Index << 16) | (Request->RequiredEvents & 0xFFFF));
    Index = 0;                                     // single slot (see SdhcSlotIssueRequest)

    //
    // LavSDHC: the MSM controller sometimes never raises TRANSFER_COMPLETE for an ADMA data
    // command. Right after its command-complete, poll for the end of the transfer ourselves.
    //

    if ((Errors == 0) &&
        (Request->RequiredEvents == SDHC_IS_TRANSFER_COMPLETE) &&
        ((Events & SDHC_IS_CMD_COMPLETE) != 0) &&
        (Request->Command.TransferMethod == SdTransferMethodSgDma) &&
        MsmRescueTc(SdhcExtension)) {

        Request->RequiredEvents = 0;
        SdhcExtension->MsmRescuedReq = Request;
    }

    //
    // If there are errors, we need to fail whatever outstanding request
    // was on the bus. Otherwise, the request succeeded.
    // 
    // TODO: There's a race condition here--it's possible for a request
    // to get a transfer complete interrupt and then later receive an
    // error interrupt for the same transfer. It might be mitigated by
    // handling request completion in a DPC for ISR.
    //

    //
    // LavSDHC v0.19: every request is completed exactly ONCE. When CC and TC arrive as two separate
    // interrupts, sdport runs this DPC a second time with Events == 0; the sample then completed
    // the already finished request again (seen after CMD6 cache flush -> next command froze).
    // MsmRescuedReq ("completed") is cleared when the next command is sent.
    //

    if (((Errors != 0) || (Request->RequiredEvents == 0)) && (gIoT0 != 0)) {
        LONGLONG Dt = KeQueryPerformanceCounter(NULL).QuadPart - gIoT0;   // v0.30 I/O statistics
        gIoT0 = 0;
        gIoCmds++;
        gIoBlocks += gIoBlk;
        gIoQpc += Dt;
        if (Dt > gIoMaxQpc) {
            gIoMaxQpc = Dt;
        }
        if (Errors != 0) {
            gIoErrs++;
            gIoLastErr = (Errors & 0xFFFF) | ((ULONG) Request->Command.Index << 24) |
                         (((ULONG) Request->Command.TransferDirection & 0xF) << 16);
            if (Errors & 0x0020) gIoErrDataCrc++;           // data CRC
            if (Errors & 0x0010) gIoErrDataTo++;            // data timeout
            if (Errors & 0x0002) gIoErrCmdCrc++;            // command CRC
            if (SdhcExtension->MsmHs400) {
                gHs400[2] = gIoLastErr;                     // v0.41: errors in HS400
                if ((++gHs400[8] >= LAV_HS_ERR_LIMIT) && (gHsFallback == 0)) {
                    gHsFallback = 4;                        // walk back to HS200 before the next command
                }
            } else if (SdhcExtension->MsmHs200 && (SdhcExtension->MsmCardKhz > 100000)) {
                gHsVerify[3] = gIoLastErr;                  // v0.40: errors at 192 MHz
                if ((++gHsErrs >= LAV_HS_ERR_LIMIT) && (gHsFallback == 0)) {
                    gHsFallback = 1;                        // applied before the next command
                }
            }
        }
    }

    if (Errors) {
        Request->RequiredEvents = 0;
        SdhcExtension->OutstandingRequests[Index] = NULL;
        SdhcExtension->MsmRescuedReq = Request;
        Status = SdhcConvertErrorToStatus((USHORT) Errors);
        SdPortCompleteRequest(Request, Status);

    } else if (Request->RequiredEvents == 0) {
        if (Request->Status != STATUS_MORE_PROCESSING_REQUIRED) {
            Request->Status = STATUS_SUCCESS;
        }

        SdhcExtension->OutstandingRequests[Index] = NULL;
        SdhcExtension->MsmRescuedReq = Request;
        MsmLine(SdhcExtension, "DONE", (ULONG) Request->Status, (ULONG) Request->Command.Index, 0);
        SdPortCompleteRequest(Request, Request->Status);
    }
}

VOID
SdhcSlotToggleEvents(
    _In_ PVOID PrivateExtension,
    _In_ ULONG EventMask,
    _In_ BOOLEAN Enable
    )

/*++

Routine Description:

    Enable or disable the given event mask.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

    Events - The event mask to toggle.

    Enable - TRUE to enable, FALSE to disable.

Return value:

    None.

--*/

{

    USHORT InterruptMask;
    PSDHC_EXTENSION SdhcExtension;

    InterruptMask = SdhcConvertEventsToHwMask(EventMask);
    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    MsmLine(SdhcExtension, "TOG", EventMask, (ULONG) Enable,
            SdhcReadRegisterUshort(SdhcExtension, SDHC_INTERRUPT_SIGNAL_ENABLE));
    if (Enable) {
        SdhcEnableInterrupt(SdhcExtension, 
                            InterruptMask);

    } else {
        SdhcDisableInterrupt(SdhcExtension, 
                             InterruptMask);
    }
}

VOID
SdhcSlotClearEvents(
    _In_ PVOID PrivateExtension,
    _In_ ULONG EventMask
    )

{

    USHORT Interrupts;
    PSDHC_EXTENSION SdhcExtension;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    Interrupts = SdhcConvertEventsToHwMask(EventMask);
    MsmLine(SdhcExtension, "CLR", EventMask, Interrupts,
            SdhcReadRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS));
    SdhcAcknowledgeInterrupts(SdhcExtension, Interrupts);
}

VOID
SdhcSaveContext(
    _In_ PVOID PrivateExtension
    )

/*++

Routine Description:

    Save slot register context.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

Return value:

    None.

--*/

{
    UNREFERENCED_PARAMETER(PrivateExtension);
}

VOID
SdhcRestoreContext(
    _In_ PVOID PrivateExtension
    )

/*++

Routine Description:

    Restore slot register context from a previously saved context.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

Return value:

    None.

--*/

{
    UNREFERENCED_PARAMETER(PrivateExtension);
}

NTSTATUS
SdhcPoFxPowerControlCallback(
    _In_ PSD_MINIPORT Miniport,
    _In_ LPCGUID PowerControlCode,
    _In_reads_bytes_opt_(InputBufferSize) PVOID InputBuffer,
    _In_ SIZE_T InputBufferSize,
    _Out_writes_bytes_opt_(OutputBufferSize) PVOID OutputBuffer,
    _In_ SIZE_T OutputBufferSize,
    _Out_opt_ PSIZE_T BytesReturned
    )

/*++

Routine Description:

    Handle any PoFxPowerControl callbacks.

Arguments:

    Miniport - Miniport interface for the controller.

    PowerControlCode - GUID defining a platform-specific PoFxPowerControl
                       method.

    InputBuffer - Buffer containing any input arguments.

    InputBufferSize - Size of InputBuffer in bytes.

    OutputBuffer - Buffer containing any output results.

    OutputBufferSize - Size of OutputBuffer in bytes.

    BytesReturned - Number of bytes returned.

Return value:

    NTSTATUS

--*/

{

    UNREFERENCED_PARAMETER(Miniport);
    UNREFERENCED_PARAMETER(PowerControlCode);
    UNREFERENCED_PARAMETER(InputBuffer);
    UNREFERENCED_PARAMETER(InputBufferSize);
    UNREFERENCED_PARAMETER(OutputBuffer);
    UNREFERENCED_PARAMETER(OutputBufferSize);
    UNREFERENCED_PARAMETER(BytesReturned);

    return STATUS_NOT_IMPLEMENTED;
}

VOID
SdhcCleanup(
    _In_ PSD_MINIPORT Miniport
    )

/*++

Routine Description:

    Cleanup any memory allocations done during the lifetime of the driver.

Arguments:

    Miniport - Miniport interface for the controller.

Return value:

    NTSTATUS

--*/

{

    UNREFERENCED_PARAMETER(Miniport);
}

//-----------------------------------------------------------------------------
// Host routine implementations.
//-----------------------------------------------------------------------------

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcResetHost(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ UCHAR ResetType
    )

/*++

Routine Description:

    Execute a soft reset to the socket specified.

Arguments:

    SdhcExtension - Host controller specific driver context.

    ResetType - Either full, CMD, or DAT reset.

Return value:

    STATUS_SUCCESS - Reset succeeded.

    STATUS_INVALID_PARAMETER - Invalid reset type chosen.

--*/

{

    UCHAR HostControl;
    UCHAR Reset;
    UCHAR Retries;
    UCHAR Mask;

    switch (ResetType) {
    case SdResetTypeAll:
        Mask = SDHC_RESET_ALL;
        break;

    case SdResetTypeCmd:
        Mask = SDHC_RESET_CMD;
        break;

    case SdResetTypeDat:
        Mask = SDHC_RESET_DAT;
        break;

    default:
        return STATUS_INVALID_PARAMETER;
    }

    //
    // Reset the host controller.
    //

    Retries = 200;
    SdhcWriteRegisterUchar(SdhcExtension, SDHC_RESET, Mask);
    do {
        Retries -= 1;
        if (Retries == 0) {
            MsmBeacon(SdhcExtension, 2, 0xFFFF0000);   // red: reset never completed
            return STATUS_IO_TIMEOUT;
        }

        //
        // MSM: a full reset turns the bus off and the controller waits for the
        // power-control handshake before it lets the reset bit drop.
        //

        MsmPwrCtlAck(SdhcExtension);
        Reset = SdhcReadRegisterUchar(SdhcExtension, SDHC_RESET);

        if ((Reset & Mask) != 0) {
            SdPortWait(1000);
        }

    } while ((Reset & Mask) != 0);

    if (Mask == SDHC_RESET_ALL) {
        MsmPwrCtlPoll(SdhcExtension, 2000);
        MsmVendorSpec(SdhcExtension, TRUE);            // POR value + 1.8 V IO pads after full reset
        MsmBeacon(SdhcExtension, 2, 0xFF00FF00);       // green: full reset ok
    }

    //
    // Set the max HW timeout for bus operations.
    //

    SdhcWriteRegisterUchar(SdhcExtension,
                           SDHC_TIMEOUT_CONTROL,
                           SDHC_TC_MAX_DATA_TIMEOUT);

    //
    // Clear detection interrupt after reset, we will pick up the
    // status from the present state register
    //

    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_INTERRUPT_STATUS,
                            0xFFFF);

    //
    // Initialize DMA if the controller supports it.
    //

    HostControl = SdhcReadRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL);
    HostControl &= ~SDHC_HC_DMA_SELECT_MASK;
    if (SdhcExtension->Capabilities.Supported.ScatterGatherDma) {
        if (SdhcExtension->Capabilities.Supported.Address64Bit) {
            HostControl |= SDHC_HC_DMA_SELECT_ADMA64;

        } else {
            HostControl |= SDHC_HC_DMA_SELECT_ADMA32;
        }
    }

    SdhcWriteRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL, HostControl);
    return STATUS_SUCCESS;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcSetClock(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG Frequency
    )

/*++

Routine Description:

    Set the clock to a given frequency.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Frequency - The target frequency.

Return value:

    STATUS_SUCCESS - The clock was successfuly set.

    STATUS_IO_TIMEOUT - The clock did not stabilize in time.

--*/

{

    ULONG ActualFrequency;
    USHORT ClockControl;
    ULONG Delay;
    USHORT Mask;
    UCHAR Retries;
    
    UNREFERENCED_PARAMETER(Frequency);

    ClockControl = SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
    ClockControl &= ~(SDHC_CC_CLOCK_ENABLE | SDHC_CC_INTERNAL_CLOCK_ENABLE);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);
    //
    // MSM: card clock is produced by GCC SDCC1_APPS RCG; the SDHCI divider is not used,
    // so program the RCG and enable the internal clock with divider = 0.
    //

    // v0.34: HS200 timing capped at 100 MHz (fixed feedback clock, no tuning).
    // v0.40: the cap is the run-time variable gHsMaxKhz (192 MHz unless a self-test or I/O errors
    // took it back to 100 MHz, see SdhcExecuteTuning / SdhcMsmFallback).
    if (SdhcExtension->MsmHs200 && (Frequency > gHsMaxKhz)) {
        Frequency = gHsMaxKhz;
    }
    SdhcExtension->MsmCardKhz = Frequency;
    //
    // v0.41: while the driver runs the card in HS400 a clock request above 100 MHz keeps that
    // mode (core clock = 2 x card clock, HC_SELECT_IN stays). A lower clock means the port driver
    // is starting over (it does not know about HS400): give the host back its default set-up.
    //
    if (SdhcExtension->MsmHs400 && (Frequency <= 100000)) {
        MsmHs400Host(SdhcExtension, FALSE);
        SdhcExtension->MsmHs400 = FALSE;
        gHs400[0] = 4;                              // left: the port driver changed the clock
    }
    if (SdhcExtension->MsmHs200 && (Frequency > 100000) && !SdhcExtension->MsmHs400) {
        MsmHcSelectDefault(SdhcExtension);          // v0.32: free running MCLK, HC_SELECT_IN off
    }
    ActualFrequency = MsmSetCoreClockKhz(SdhcExtension,
                                         (SdhcExtension->MsmDdr || SdhcExtension->MsmHs400)
                                             ? 2 * Frequency : Frequency);
    gIoKhz = ActualFrequency;
    UNREFERENCED_PARAMETER(ActualFrequency);
    ClockControl = SDHC_CC_INTERNAL_CLOCK_ENABLE;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);

    //
    // Now the frequency is set, delay a few times to wait for it to become
    // stable.
    //

    Retries = 100;
    Mask = SDHC_CC_CLOCK_STABLE;
    do {
        Retries -= 1;
        if (Retries == 0) {
            return STATUS_IO_TIMEOUT;
        }

        ClockControl = 
            SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
        
        if ((ClockControl & Mask) == 0) {
            SdPortWait(1000);
        }

    } while ((ClockControl & Mask) == 0);

    //
    // Clock is now stable, now enable it.
    //

    ClockControl |= SDHC_CC_CLOCK_ENABLE;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);

    //
    // Some hardware need more time here to stabilize, but minimize latency
    // for fixed eMMC devices during runtime Dx transitions.
    //

    Delay = (SdhcExtension->Removable) ? (10 * 1000) : 50;
    SdPortWait(Delay);
    SdhcMsmApplyTiming(SdhcExtension);
    return STATUS_SUCCESS;
}

//
// v0.32 (Linux sdhci_msm_set_uhs_signaling): in HS200 the UHS mode field is SDR104 only while
// the card clock is above 100 MHz; at or below 100 MHz the feedback clock must be used (UHS
// field 0) and the DLL is held in reset/power-down.
//
VOID
SdhcMsmApplyTiming(
    _In_ PSDHC_EXTENSION SdhcExtension
    )
{
    USHORT Hc2;
    if (!SdhcExtension->MsmHs200) {
        return;
    }
    Hc2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2) & ~SDHC_HC2_UHS_MODES;
    if (SdhcExtension->MsmCardKhz > 100000) {
        Hc2 |= SDHC_HC2_SDR104;
    } else {
        MsmDllDisable(SdhcExtension);
    }
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2, Hc2);
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcSetVoltage(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ SDPORT_BUS_VOLTAGE Voltage
    )

/*++

Routine Description:

    Set the slot's voltage profile.

Arguments:

    SdhcExtension - Host controller specific driver context.

    VoltageProfile - Indicates which power voltage to use. If 0, turn off the
                     power

Return value:

    STATUS_SUCCESS - The bus voltage was successfully switched.

    STATUS_INVALID_PARAMETER - The voltage profile provided was invalid.

    STATUS_IO_TIMEOUT - The bus voltage did not stabilize in time.

--*/

{

    ULONG Delay;
    UCHAR Mask;
    UCHAR PowerControl;
    UCHAR PowerControlCheck;
    UCHAR Retries;

    //
    // Wait 10ms if the slot is removable; otherwise, only wait 50us.
    //

    Delay = (SdhcExtension->Removable) ? (10*  1000) : 50;
    SdPortWait(Delay);

    //
    // Use the highest voltage capable.
    //

    switch (Voltage) {
    case SdBusVoltage33:
        PowerControl = SDHC_PC_3_3V;
        break;

    case SdBusVoltage30:
        PowerControl = SDHC_PC_3_0V;
        break;

    case SdBusVoltage18:
        PowerControl = SDHC_PC_1_8V;
        break;

    case SdBusVoltageOff:
        PowerControl = 0;
        break;

    default:

        NT_ASSERTMSG("SDHC - Voltage profile invalid.", FALSE);

        return STATUS_INVALID_PARAMETER;
    }

    //
    // MSM (SDHCI_QUIRK_SINGLE_POWER_WRITE): write voltage and bus power in one go, then
    // service the power-control handshake (BUS_ON / BUS_OFF) the controller raises.
    //

    UNREFERENCED_PARAMETER(Mask);
    UNREFERENCED_PARAMETER(Retries);
    if (PowerControl != 0) {
        PowerControl |= SDHC_PC_BUS_POWER;
    }

    SdhcWriteRegisterUchar(SdhcExtension, SDHC_POWER_CONTROL, PowerControl);
    MsmPwrCtlPoll(SdhcExtension, 5000);
    PowerControlCheck = SdhcReadRegisterUchar(SdhcExtension, SDHC_POWER_CONTROL);
    MsmBeacon(SdhcExtension, 5, (PowerControlCheck == PowerControl) ? 0xFF00FF00 : 0xFFFFA500);
    SdPortWait(Delay);
    return STATUS_SUCCESS;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcSetBusWidth(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ UCHAR Width
    )

/*++

Routine Description:

    Set bus width for host controller.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Width - The data bus width of the slot.

Return value:

    STATUS_SUCCESS - The bus width was properly changed.

--*/

{

    UCHAR HostControl;

    HostControl = SdhcReadRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL);
    HostControl &= ~(SDHC_HC_DATA_WIDTH_4BIT | SDHC_HC_DATA_WIDTH_8BIT);
    switch (Width) {
    case 1:
        break;

    case 4:
        HostControl |= SDHC_HC_DATA_WIDTH_4BIT;
        break;
    case 8:
        HostControl |= SDHC_HC_DATA_WIDTH_8BIT;
        break;

    default:

        NT_ASSERTMSG("SDHC - Provided bus width is invalid", FALSE);

        break;
    }

    SdhcWriteRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL, HostControl);
    return STATUS_SUCCESS;
}

NTSTATUS
SdhcSetSpeed(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ SDPORT_BUS_SPEED Speed
    )

/*++

Routine Description:

    Based on the capabilities of card and host, turns on the maximum performing
    speed mode for the host. Caller is expected to know the capabilities of the
    card before setting the speed mode.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Speed - Bus speed to set.

Return value:

    STATUS_SUCCESS - The selected speed mode was successfully set.

    STATUS_INVALID_PARAMETER - The speed mode selected is not valid.

--*/

{

    NTSTATUS Status;
    USHORT UhsMode;

    //
    // v0.31 DDR: the MSM core clock must run at twice the card clock in DDR modes
    // (Linux sdhci-msm msm_get_clock_mult_for_bus_mode). Re-program it right away;
    // later SdhcSetClock calls apply the factor too.
    //
    {
        BOOLEAN Ddr = (BOOLEAN)(Speed == SdBusSpeedDDR50);
        if (Ddr != SdhcExtension->MsmDdr) {
            SdhcExtension->MsmDdr = Ddr;
            if (SdhcExtension->MsmCardKhz != 0) {
                MsmSetCoreClockKhz(SdhcExtension, Ddr ? 2 * SdhcExtension->MsmCardKhz
                                                      : SdhcExtension->MsmCardKhz);
            }
        }
        gIoSpeed = (ULONG) Speed;                       // kd: which mode sdport selected
        if (SdhcExtension->MsmHs400 && (Speed != SdBusSpeedHS200)) {
            MsmHs400Host(SdhcExtension, FALSE);         // v0.41: the port driver starts over
            SdhcExtension->MsmHs400 = FALSE;
            gHs400[0] = 4;
        }
        SdhcExtension->MsmHs200 = (BOOLEAN)(Speed == SdBusSpeedHS200);
        if (Speed == SdBusSpeedHS200) {
            SdhcSetHighSpeed(SdhcExtension, TRUE);      // Linux keeps HISPD set in HS200 too
            UhsMode = SdhcGetHwUhsMode(Speed);
            Status = SdhcSetUhsMode(SdhcExtension, UhsMode);
            SdhcMsmApplyTiming(SdhcExtension);          // SDR104 only above 100 MHz
            return Status;
        }
        MsmDllDisable(SdhcExtension);                   // no DLL in the other modes
    }

    switch (Speed) {
    case SdBusSpeedNormal:
        Status = SdhcSetHighSpeed(SdhcExtension, FALSE);
        break;

    case SdBusSpeedHigh:
        Status = SdhcSetHighSpeed(SdhcExtension, TRUE);
        break;

    case SdBusSpeedSDR12:
    case SdBusSpeedSDR25:
    case SdBusSpeedSDR50:
    case SdBusSpeedDDR50:
    case SdBusSpeedSDR104:
    case SdBusSpeedHS200:
    case SdBusSpeedHS400:
        UhsMode = SdhcGetHwUhsMode(Speed);
        Status = SdhcSetUhsMode(SdhcExtension, UhsMode);
        break;

    default:

        NT_ASSERTMSG("SDHC - Invalid speed mode selected.", FALSE);

        Status = STATUS_INVALID_PARAMETER;
        break;
    }

    return Status;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcSetHighSpeed(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ BOOLEAN Enable
    )

/*++

Routine Description:

    Based on the capabilities of card and host, enables or disables high speed.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Enable - TRUE to enable high speed, FALSE to disable.

Return value:

    STATUS_SUCCESS - High speed was successfully enabled.

--*/

{

    UCHAR HostControl;

    HostControl = SdhcReadRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL);
    HostControl &= ~SDHC_HC_ENABLE_HIGH_SPEED;
    if (Enable) {
        HostControl |= SDHC_HC_ENABLE_HIGH_SPEED;
    }

    SdhcWriteRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL, HostControl);
    return STATUS_SUCCESS;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcSetUhsMode(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ USHORT Mode
    )

/*++

Routine Description:

    Based on the capabilities of card and host, turns on the maximum performing
    speed mode for the host. Caller is expected to know the capabilities of the
    card before setting the speed mode.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Mode - UHS mode to set.

Return value:

    STATUS_SUCCESS - Mode requested is set on the controller.

    STATUS_INVALID_PARAMETER - The mode selected is not a UHS mode.

--*/

{
    
    USHORT ClockControl;
    USHORT HostControl2;

    HostControl2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2);

    //
    // If we're already in the requested mode, return.
    //

    if ((HostControl2 & SDHC_HC2_UHS_MODES) == Mode) {
        return STATUS_SUCCESS;
    }

    ClockControl = SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
    ClockControl &= ~SDHC_CC_CLOCK_ENABLE;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);
    SdPortWait(10 * 1000);

    //
    // Set the UHS mode.
    //

    HostControl2 &= ~SDHC_HC2_UHS_MODES;
    HostControl2 |= Mode;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2, HostControl2);
    ClockControl = SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
    ClockControl |= SDHC_CC_CLOCK_ENABLE;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);
    SdPortWait(10 * 1000);
    return STATUS_SUCCESS;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcSetSignaling(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ BOOLEAN Enable
    )

/*++

Routine Description:

    Set signaling voltage (1.8V or 3.3V).

Arguments:

    SdhcExtension - Host controller specific driver context.

    Enable - TRUE for 1.8V signaling, FALSE for default 3.3V.

Return value:

    STATUS_SUCCESS - Signaling voltage switch successful.

    STATUS_UNSUCCESSFUL - Signaling voltage switch unsuccessful.

--*/

{

    USHORT ClockControl;
    ULONG DatLines;
    USHORT HostControl2;
    USHORT Mask;

    //
    // v0.32 MSM eMMC: VCCQ is a fixed 1.8 V rail and the IO pads are already in 1.8 V mode
    // (MsmVendorSpec), so there is no SD-style voltage switch. Just reflect the request in
    // HOST_CONTROL2 and answer the PWRCTL IO request the controller raises for it.
    //
    {
        ULONG Waited;
        HostControl2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2);
        if (Enable) {
            HostControl2 |= SDHC_HC2_1_8V_SIGNALING;
        } else {
            HostControl2 &= ~SDHC_HC2_1_8V_SIGNALING;
        }
        SdhcWriteRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2, HostControl2);
        for (Waited = 0; Waited < 2000; Waited += 20) {
            MsmPwrCtlAck(SdhcExtension);
            KeStallExecutionProcessor(20);
        }
        UNREFERENCED_PARAMETER(ClockControl);
        UNREFERENCED_PARAMETER(DatLines);
        UNREFERENCED_PARAMETER(Mask);
        return STATUS_SUCCESS;
    }

#if 0
    //
    // Disable the bus clock.
    //

    ClockControl = SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
    ClockControl &= ~SDHC_CC_CLOCK_ENABLE;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);
    SdPortWait(10000);

    //
    // DAT[3:0] must be all zeroes.
    //

    DatLines = 0;
    DatLines = 
        SDHC_PS_DAT_3_0 &
        SdhcReadRegisterUlong(SdhcExtension, SDHC_PRESENT_STATE);

    if (DatLines != 0) {
        return STATUS_UNSUCCESSFUL;
    }

    //
    // Set the signaling voltage.
    //

    HostControl2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2);
    Mask = SDHC_HC2_1_8V_SIGNALING;
    if (Enable) {
        HostControl2 |= Mask;

    } else {
        HostControl2 &= ~Mask;
    }

    SdhcWriteRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2, HostControl2);
    SdPortWait(5000);
    HostControl2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2);

    //
    // Make sure the signaling voltage latched.
    //

    if (Enable) {
        if ((HostControl2 & Mask) == 0) {
            return STATUS_UNSUCCESSFUL;
        }
        
    } else {
        if ((HostControl2 & Mask) != 0) {
            return STATUS_UNSUCCESSFUL;
        }
    }

    //
    // Reenable the bus clock.
    //

    ClockControl = SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
    ClockControl |= SDHC_CC_CLOCK_ENABLE;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);
    SdPortWait(10000);

    //
    // DAT[3:0] must be all ones.
    //

    DatLines = 0;
    DatLines =
        SDHC_PS_DAT_3_0 &
        SdhcReadRegisterUlong(SdhcExtension, SDHC_PRESENT_STATE);

    if (DatLines != SDHC_PS_DAT_3_0) {
        return STATUS_UNSUCCESSFUL;
    }

    return STATUS_SUCCESS;
#endif
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcExecuteTuning(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    Tune the bus sampling point due to variations in voltage,
    temperature, and time.

    Caller guarantees that the bus is in a UHS mode that
    requires tuning.

Arguments:

    SdhcExtension - Host controller specific driver context.

Return value:

    STATUS_SUCCESS - Tuning successful.

--*/

{
    //
    // v0.32 MSM HS200 tuning (Linux sdhci_msm_execute_tuning): the SDCC5 core has no SDHCI
    // hardware tuning; sweep the 16 CM DLL output phases, read the 128-byte CMD21 tuning block
    // at every phase and keep the phases whose read is error-free AND matches the pattern.
    // CMD21 is issued directly (PIO, polled, controller interrupts masked) - no request is
    // outstanding while sdport executes tuning.
    //
    ULONG Try, Phase, Pass = 0, SigEn, StatEn;
    LONG Pick = -1;
    NTSTATUS Status;

    gTuneRuns++;
    if (!SdhcExtension->MsmHs200 || (SdhcExtension->MsmCardKhz <= 100000)) {
        return STATUS_SUCCESS;                             // fixed feedback clock, no tuning
    }
    if (SdhcExtension->MsmHs400) {
        return STATUS_SUCCESS;                             // v0.41: no retuning in DDR mode (Linux too)
    }

    SigEn = SdhcReadRegisterUlong(SdhcExtension, SDHC_INTERRUPT_SIGNAL_ENABLE);
    StatEn = SdhcReadRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS_ENABLE);
    SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_SIGNAL_ENABLE, 0);
    SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS_ENABLE, 0x03FF003B);

    Status = STATUS_IO_DEVICE_ERROR;
    for (Try = 0; Try < 10; Try++) {
        Pass = 0;
        if (!NT_SUCCESS(MsmDllInit(SdhcExtension, SdhcExtension->MsmCurrentKhz))) {
            continue;
        }
        for (Phase = 0; Phase < 16; Phase++) {
            if (NT_SUCCESS(MsmDllSetPhase(SdhcExtension, Phase)) &&
                SdhcMsmTuningRead(SdhcExtension)) {
                Pass |= 1u << Phase;
            }
        }
        if ((Pass != 0) && (Pass != 0xFFFF)) {
            break;                                         // a real window: done
        }
        if ((Pass == 0xFFFF) && (Try >= 2)) {
            break;                                         // Linux retries "all good" a few times
        }
    }
    gTunePass = Pass;
    Pick = MsmPickPhase(Pass);
    if ((Pick >= 0) && NT_SUCCESS(MsmDllSetPhase(SdhcExtension, (ULONG) Pick))) {
        Status = STATUS_SUCCESS;
    } else {
        Pick = -1;
    }
    gTunePhase = Pick;

    //
    // v0.40 read self-test at the chosen phase: LAV_HS_VERIFY single-block reads over 64 blocks
    // (the start of the user area), CDR on as for every real read. Every block is read four
    // times; a controller error, or data that differs from the first read of that block, fails
    // the test. Nothing is written.
    //
    if (NT_SUCCESS(Status)) {
        ULONG I, Lba, S;
        BOOLEAN Bad = FALSE;
        gHsVerify[0] = gHsVerify[1] = gHsVerify[2] = 0;
        for (I = 0; I < LAV_HS_VERIFY; I++) {
            Lba = I % 64;
            if (!SdhcMsmVerifyRead(SdhcExtension, Lba, &S)) {
                gHsVerify[1]++;
                Bad = TRUE;
            } else if ((I >= 64) && (S != gHsSum[Lba])) {
                gHsVerify[2]++;
                Bad = TRUE;
            } else {
                if (I < 64) {
                    gHsSum[Lba] = S;
                }
                gHsVerify[0]++;
            }
        }
        if (Bad) {
            Status = STATUS_IO_DEVICE_ERROR;
            gHsVerify[4] = 2;                               // reason: self-test
        } else if (LAV_HS400 && (gHs400[0] == 0)) {
            SdhcMsmEnterHs400(SdhcExtension);               // v0.41: one attempt per boot
        }
    } else {
        gHsVerify[4] = 1;                                   // reason: no usable phase
    }

    SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS, 0xFFFFFFFF);
    SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS_ENABLE, StatEn);
    SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_SIGNAL_ENABLE, SigEn);

    //
    // Tuning or the self-test failed: do not report it (the port driver would give up on the
    // card); run the bus at 100 MHz with the fixed feedback clock instead, as v0.34..v0.39 did.
    //
    if (!NT_SUCCESS(Status)) {
        gHsMaxKhz = 100000;
        gHsFallback = 3;
        SdhcSetClock(SdhcExtension, 100000);
        Status = STATUS_SUCCESS;
    }
    return Status;
}

//
// One CMD21 (SEND_TUNING_BLOCK, 8-bit bus: 128 bytes) by PIO. TRUE = no error and the data
// equals the JEDEC tuning pattern (Linux tuning_blk_pattern_8bit, drivers/mmc/core/mmc_ops.c).
//
static const UCHAR SdhcTuningPattern8[128] = {
    0xff, 0xff, 0x00, 0xff, 0xff, 0xff, 0x00, 0x00, 0xff, 0xff, 0xcc, 0xcc, 0xcc, 0x33, 0xcc, 0xcc,
    0xcc, 0x33, 0x33, 0xcc, 0xcc, 0xcc, 0xff, 0xff, 0xff, 0xee, 0xff, 0xff, 0xff, 0xee, 0xee, 0xff,
    0xff, 0xff, 0xdd, 0xff, 0xff, 0xff, 0xdd, 0xdd, 0xff, 0xff, 0xff, 0xbb, 0xff, 0xff, 0xff, 0xbb,
    0xbb, 0xff, 0xff, 0xff, 0x77, 0xff, 0xff, 0xff, 0x77, 0x77, 0xff, 0x77, 0xbb, 0xdd, 0xee, 0xff,
    0xff, 0xff, 0xff, 0x00, 0xff, 0xff, 0xff, 0x00, 0x00, 0xff, 0xff, 0xcc, 0xcc, 0xcc, 0x33, 0xcc,
    0xcc, 0xcc, 0x33, 0x33, 0xcc, 0xcc, 0xcc, 0xff, 0xff, 0xff, 0xee, 0xff, 0xff, 0xff, 0xee, 0xee,
    0xff, 0xff, 0xff, 0xdd, 0xff, 0xff, 0xff, 0xdd, 0xdd, 0xff, 0xff, 0xff, 0xbb, 0xff, 0xff, 0xff,
    0xbb, 0xbb, 0xff, 0xff, 0xff, 0x77, 0xff, 0xff, 0xff, 0x77, 0x77, 0xff, 0x77, 0xbb, 0xdd, 0xee,
};

static VOID
SdhcMsmResetLines(
    _In_ PSDHC_EXTENSION SdhcExtension
    )
{
    ULONG I;
    SdhcWriteRegisterUchar(SdhcExtension, SDHC_RESET, SDHC_RESET_CMD | SDHC_RESET_DAT);
    for (I = 0; I < 1000; I++) {
        if ((SdhcReadRegisterUchar(SdhcExtension, SDHC_RESET) & (SDHC_RESET_CMD | SDHC_RESET_DAT)) == 0) {
            break;
        }
        KeStallExecutionProcessor(10);
    }
}

BOOLEAN
SdhcMsmTuningRead(
    _In_ PSDHC_EXTENSION SdhcExtension
    )
{
    //
    // v0.33: ADMA2 instead of PIO (v0.32 got command-complete but never buffer-read-ready: the
    // MSM PIO data path does not work, every other transfer of this driver uses ADMA2 too).
    //
    volatile UCHAR *Va = SdhcExtension->MsmTuneVa;
    volatile ULONG *D;
    ULONG I, Is = 0, Diff = 0;
    ULONG DataPa;
    BOOLEAN Ok = FALSE;

    if (Va == NULL) {
        gTuneErr = 0xDEAD0001;
        return FALSE;
    }
    for (I = 0; I < 1000; I++) {                           // CMD + DAT inhibit clear (10 ms)
        if ((SdhcReadRegisterUlong(SdhcExtension, SDHC_PRESENT_STATE) & 3) == 0) {
            break;
        }
        KeStallExecutionProcessor(10);
    }
    for (I = 0; I < 128; I++) {
        Va[0x100 + I] = 0;                                 // no stale pattern from the last phase
    }
    DataPa = SdhcExtension->MsmTunePa.LowPart + 0x100;
    D = (volatile ULONG *) Va;                             // one descriptor: VALID|END, TRAN, 128 B
    D[0] = SDHC_ADMA2_ATTRIBUTE_VALID | SDHC_ADMA2_ATTRIBUTE_END |
           (SDHC_ADMA2_ACTION_TRAN << 4) | (128u << 16);
    D[1] = DataPa;
    D[2] = (ULONG) SdhcExtension->MsmTunePa.HighPart;      // 96-bit descriptor in ADMA64 mode
    D[3] = 0;
    KeMemoryBarrier();

    SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS, 0xFFFFFFFF);
    SdhcWriteRegisterUlong(SdhcExtension, SDHC_ADMA_SYSADDR_LOW, SdhcExtension->MsmTunePa.LowPart);
    if (SdhcExtension->Capabilities.Supported.Address64Bit) {
        SdhcWriteRegisterUlong(SdhcExtension, SDHC_ADMA_SYSADDR_HIGH,
                               (ULONG) SdhcExtension->MsmTunePa.HighPart);
    }
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_BLOCK_SIZE, 128);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_BLOCK_COUNT, 1);
    SdhcWriteRegisterUlong(SdhcExtension, SDHC_ARGUMENT, 0);
    MsmCdr(SdhcExtension, FALSE);                          // v0.40: no CDR for the tuning command (Linux)
    SdhcExtension->MsmLastCmd = 21;
    // TRANSFER_MODE = read, single block, DMA; COMMAND = 21, data present, CRC+index check, R1
    SdhcWriteRegisterUlong(SdhcExtension, SDHC_TRANSFER_MODE, (0x153Au << 16) | 0x0011);

    for (I = 0; I < 5000; I++) {                           // transfer complete (50 ms)
        Is = SdhcReadRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS);
        if (Is & (SDHC_IS_ERROR_INTERRUPT | SDHC_IS_TRANSFER_COMPLETE)) {
            break;
        }
        KeStallExecutionProcessor(10);
    }
    KeMemoryBarrier();
    if (((Is & SDHC_IS_ERROR_INTERRUPT) == 0) && ((Is & SDHC_IS_TRANSFER_COMPLETE) != 0)) {
        for (I = 0; I < 128; I++) {
            if (Va[0x100 + I] != SdhcTuningPattern8[I]) {
                Diff++;
            }
        }
        Ok = (BOOLEAN)(Diff == 0);
    }
    if (!Ok) {
        gTuneDiff = Diff;
    }
    if (!Ok) {
        gTuneErr = Is;
        SdhcMsmResetLines(SdhcExtension);
    }
    SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS, 0xFFFFFFFF);
    SdhcExtension->MsmLastCmd = 0;
    return Ok;
}

//
// v0.40: one CMD17 (READ_SINGLE_BLOCK, 512 bytes, sector addressing) by ADMA2 into the tuning
// page, polled, with CDR on like a real read. TRUE = no controller error; *Sum = simple checksum
// of the 512 bytes (the caller compares repeated reads of the same block).
//
BOOLEAN
SdhcMsmVerifyRead(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG Lba,
    _Out_ PULONG Sum
    )
{
    volatile UCHAR *Va = SdhcExtension->MsmTuneVa;
    volatile ULONG *D;
    ULONG I, Is = 0, S = 0;
    BOOLEAN Ok = FALSE;

    *Sum = 0;
    if (Va == NULL) {
        return FALSE;
    }
    for (I = 0; I < 1000; I++) {                           // CMD + DAT inhibit clear (10 ms)
        if ((SdhcReadRegisterUlong(SdhcExtension, SDHC_PRESENT_STATE) & 3) == 0) {
            break;
        }
        KeStallExecutionProcessor(10);
    }
    D = (volatile ULONG *) Va;                             // one descriptor: VALID|END, TRAN, 512 B
    D[0] = SDHC_ADMA2_ATTRIBUTE_VALID | SDHC_ADMA2_ATTRIBUTE_END |
           (SDHC_ADMA2_ACTION_TRAN << 4) | (512u << 16);
    D[1] = SdhcExtension->MsmTunePa.LowPart + 0x200;
    D[2] = (ULONG) SdhcExtension->MsmTunePa.HighPart;
    D[3] = 0;
    KeMemoryBarrier();

    SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS, 0xFFFFFFFF);
    SdhcWriteRegisterUlong(SdhcExtension, SDHC_ADMA_SYSADDR_LOW, SdhcExtension->MsmTunePa.LowPart);
    if (SdhcExtension->Capabilities.Supported.Address64Bit) {
        SdhcWriteRegisterUlong(SdhcExtension, SDHC_ADMA_SYSADDR_HIGH,
                               (ULONG) SdhcExtension->MsmTunePa.HighPart);
    }
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_BLOCK_SIZE, 512);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_BLOCK_COUNT, 1);
    SdhcWriteRegisterUlong(SdhcExtension, SDHC_ARGUMENT, Lba);
    MsmCdr(SdhcExtension, TRUE);
    SdhcExtension->MsmLastCmd = 17;
    // TRANSFER_MODE = read, single block, DMA; COMMAND = 17, data present, CRC+index check, R1
    SdhcWriteRegisterUlong(SdhcExtension, SDHC_TRANSFER_MODE, (0x113Au << 16) | 0x0011);

    for (I = 0; I < 10000; I++) {                          // transfer complete (100 ms)
        Is = SdhcReadRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS);
        if (Is & (SDHC_IS_ERROR_INTERRUPT | SDHC_IS_TRANSFER_COMPLETE)) {
            break;
        }
        KeStallExecutionProcessor(10);
    }
    KeMemoryBarrier();
    if (((Is & SDHC_IS_ERROR_INTERRUPT) == 0) && ((Is & SDHC_IS_TRANSFER_COMPLETE) != 0)) {
        for (I = 0; I < 512; I++) {
            S = (S << 1 | S >> 31) ^ Va[0x200 + I];
        }
        *Sum = S;
        Ok = TRUE;
    } else {
        gHsVerify[3] = Is;
        SdhcMsmResetLines(SdhcExtension);
    }
    SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS, 0xFFFFFFFF);
    SdhcExtension->MsmLastCmd = 0;
    return Ok;
}

//
// v0.41 HS400 helpers. All of them are polled and expect the caller to have masked the controller
// interrupt signals (as SdhcExecuteTuning does) and that no port-driver request is in flight.
//

// A command without data. Busy = R1b (the card holds DAT0 low until it is done, e.g. CMD6).
static BOOLEAN
SdhcMsmCmd(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG Index,
    _In_ ULONG Argument,
    _In_ BOOLEAN Busy,
    _Out_ PULONG Response
    )
{
    ULONG I, Is = 0, Need = Busy ? 0x3 : 0x1;              // command complete (+ transfer complete)
    BOOLEAN Ok = FALSE;

    *Response = 0;
    for (I = 0; I < 50000; I++) {                          // CMD + DAT inhibit clear (500 ms)
        if ((SdhcReadRegisterUlong(SdhcExtension, SDHC_PRESENT_STATE) & 3) == 0) {
            break;
        }
        KeStallExecutionProcessor(10);
    }
    SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS, 0xFFFFFFFF);
    SdhcWriteRegisterUlong(SdhcExtension, SDHC_ARGUMENT, Argument);
    SdhcExtension->MsmLastCmd = Index;
    // TRANSFER_MODE = 0; COMMAND = index, CRC + index check, 48-bit response (with busy for R1b)
    SdhcWriteRegisterUlong(SdhcExtension, SDHC_TRANSFER_MODE,
                           ((Index << 8) | (Busy ? 0x1Bu : 0x1Au)) << 16);
    for (I = 0; I < 100000; I++) {                         // up to 1 s (CMD6 may take hundreds of ms)
        Is |= SdhcReadRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS);
        if ((Is & SDHC_IS_ERROR_INTERRUPT) || ((Is & Need) == Need)) {
            break;
        }
        KeStallExecutionProcessor(10);
    }
    if (((Is & SDHC_IS_ERROR_INTERRUPT) == 0) && ((Is & Need) == Need)) {
        *Response = SdhcReadRegisterUlong(SdhcExtension, SDHC_RESPONSE);
        Ok = TRUE;
    } else {
        *Response = Is;
        SdhcMsmResetLines(SdhcExtension);
    }
    SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS, 0xFFFFFFFF);
    SdhcExtension->MsmLastCmd = 0;
    return Ok;
}

// CMD6 SWITCH: write one EXT_CSD byte (access 3 = write byte, command set 1 = normal).
static BOOLEAN
SdhcMsmSwitch(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG ExtCsdIndex,
    _In_ ULONG Value
    )
{
    ULONG R;
    BOOLEAN Ok = SdhcMsmCmd(SdhcExtension, 6, 0x03000000 | (ExtCsdIndex << 16) | (Value << 8) | 1, TRUE, &R);
    gHs400[2] = R;
    return Ok;
}

// CMD13 SEND_STATUS: no SWITCH_ERROR (bit 7) and the card back in the transfer state (4).
static BOOLEAN
SdhcMsmStatusOk(
    _In_ PSDHC_EXTENSION SdhcExtension
    )
{
    ULONG R = 0, Try;
    for (Try = 0; Try < 50; Try++) {
        if (SdhcMsmCmd(SdhcExtension, 13, gHs400[7] << 16, FALSE, &R)) {
            gHs400[2] = R;
            if (R & 0x80) {
                return FALSE;                              // SWITCH_ERROR
            }
            if (((R >> 9) & 0xF) == 4) {
                return TRUE;
            }
        } else {
            gHs400[2] = R | 0x80000000;
        }
        KeStallExecutionProcessor(1000);
    }
    return FALSE;
}

// Core clock change with the card clock stopped (what SdhcSetClock does, without its caps).
static VOID
SdhcMsmRawClock(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG CoreKhz
    )
{
    USHORT Cc;
    ULONG I;
    Cc = SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
    Cc &= ~(SDHC_CC_CLOCK_ENABLE | SDHC_CC_INTERNAL_CLOCK_ENABLE);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, Cc);
    gIoKhz = MsmSetCoreClockKhz(SdhcExtension, CoreKhz);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, SDHC_CC_INTERNAL_CLOCK_ENABLE);
    for (I = 0; I < 100; I++) {
        Cc = SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
        if (Cc & SDHC_CC_CLOCK_STABLE) {
            break;
        }
        KeStallExecutionProcessor(1000);
    }
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, (USHORT)(Cc | SDHC_CC_CLOCK_ENABLE));
    KeStallExecutionProcessor(100);
}

static VOID
SdhcMsmUhsField(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ BOOLEAN Sdr104
    )
{
    USHORT Hc2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2) & ~SDHC_HC2_UHS_MODES;
    if (Sdr104) {
        Hc2 |= SDHC_HC2_SDR104;
    }
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2, Hc2);
}

// 256 single-block reads compared with the HS200 checksums. Counters in gHs400[3..5].
static BOOLEAN
SdhcMsmVerifyAgainstHs200(
    _In_ PSDHC_EXTENSION SdhcExtension
    )
{
    ULONG I, S;
    BOOLEAN Bad = FALSE;
    gHs400[3] = gHs400[4] = gHs400[5] = 0;
    for (I = 0; I < LAV_HS_VERIFY; I++) {
        if (!SdhcMsmVerifyRead(SdhcExtension, I % 64, &S)) {
            gHs400[4]++;
            Bad = TRUE;
        } else if (S != gHsSum[I % 64]) {
            gHs400[5]++;
            Bad = TRUE;
        } else {
            gHs400[3]++;
        }
    }
    return (BOOLEAN) !Bad;
}

//
// HS200 (192 MHz, tuned, self-tested) -> HS400. EXT_CSD bytes: 185 HS_TIMING (1 HS, 2 HS200,
// 3 HS400), 183 BUS_WIDTH (2 = 8 bit, 6 = 8 bit dual data rate).
//
VOID
SdhcMsmEnterHs400(
    _In_ PSDHC_EXTENSION SdhcExtension
    )
{
    ULONG DllStatus = 0;

    if (gHs400[7] == 0) {                                  // no RCA seen: cannot address the card
        gHs400[1] = 10;
        gHs400[9] = 10;
        gHs400[0] = 2;
        return;
    }
    // 11: host down to high-speed timing at 50 MHz (fixed feedback clock, DLL off)
    gHs400[1] = 11;
    SdhcMsmUhsField(SdhcExtension, FALSE);
    MsmDllDisable(SdhcExtension);
    MsmHcSelectDefault(SdhcExtension);
    SdhcMsmRawClock(SdhcExtension, 50000);
    // 12: card HS200 -> HS
    gHs400[1] = 12;
    if (!SdhcMsmSwitch(SdhcExtension, 185, 1) || !SdhcMsmStatusOk(SdhcExtension)) goto fail;
    // 13: card bus 8 bit -> 8 bit DDR
    gHs400[1] = 13;
    if (!SdhcMsmSwitch(SdhcExtension, 183, 6) || !SdhcMsmStatusOk(SdhcExtension)) goto fail;
    // 14: card HS -> HS400 (from here on the card answers with HS400 timing)
    gHs400[1] = 14;
    if (!SdhcMsmSwitch(SdhcExtension, 185, 3)) goto fail;
    // 15: host HS400: MCLK/2 into the DLL, HC_SELECT_IN = HS400, core clock 384 MHz
    gHs400[1] = 15;
    MsmHs400Host(SdhcExtension, TRUE);
    SdhcMsmUhsField(SdhcExtension, TRUE);
    SdhcMsmRawClock(SdhcExtension, 2 * 192000);
    // 16: DLL back to the tuned phase + strobe (DDR) calibration
    gHs400[1] = 16;
    if (!NT_SUCCESS(MsmHs400Calibrate(SdhcExtension, 192000, (ULONG) gTunePhase, &DllStatus))) {
        gHs400[6] = DllStatus;
        gHs400[2] = DllStatus;
        goto fail;
    }
    gHs400[6] = DllStatus;
    // 17: the card must be in the transfer state without a switch error
    gHs400[1] = 17;
    if (!SdhcMsmStatusOk(SdhcExtension)) goto fail;
    // 18: read self-test against the HS200 checksums
    gHs400[1] = 18;
    if (!SdhcMsmVerifyAgainstHs200(SdhcExtension)) goto fail;

    gHs400[1] = 19;
    SdhcExtension->MsmHs400 = TRUE;
    gHs400[0] = 1;
    return;

fail:
    SdhcMsmLeaveHs400(SdhcExtension, gHs400[1]);
}

//
// Back to HS200 at 192 MHz with the tuned phase (Linux mmc_hs400_to_hs200). Also the way out
// when a step of SdhcMsmEnterHs400 failed half way: every card step is safe to repeat.
//
VOID
SdhcMsmLeaveHs400(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG Why
    )
{
    BOOLEAN Ok = TRUE;

    gHs400[9] = Why;
    SdhcExtension->MsmHs400 = FALSE;
    // 31: host to high-speed timing at 50 MHz
    gHs400[1] = 31;
    MsmHs400Host(SdhcExtension, FALSE);
    SdhcMsmUhsField(SdhcExtension, FALSE);
    MsmDllDisable(SdhcExtension);
    SdhcMsmRawClock(SdhcExtension, 50000);
    // 32: card -> HS, 33: bus -> 8 bit single data rate, 34: card -> HS200
    gHs400[1] = 32;
    Ok = SdhcMsmSwitch(SdhcExtension, 185, 1) && SdhcMsmStatusOk(SdhcExtension);
    if (Ok) {
        gHs400[1] = 33;
        Ok = SdhcMsmSwitch(SdhcExtension, 183, 2) && SdhcMsmStatusOk(SdhcExtension);
    }
    if (Ok) {
        gHs400[1] = 34;
        Ok = SdhcMsmSwitch(SdhcExtension, 185, 2);
    }
    // 35: host HS200 at 192 MHz, DLL at the tuned phase
    if (Ok) {
        gHs400[1] = 35;
        SdhcMsmUhsField(SdhcExtension, TRUE);
        SdhcMsmRawClock(SdhcExtension, 192000);
        Ok = NT_SUCCESS(MsmDllInit(SdhcExtension, 192000)) &&
             NT_SUCCESS(MsmDllSetPhase(SdhcExtension, (ULONG) gTunePhase)) &&
             SdhcMsmStatusOk(SdhcExtension);
    }
    if (Ok) {
        gHs400[1] = 36;
        Ok = SdhcMsmVerifyAgainstHs200(SdhcExtension);
    }
    if (Ok) {
        gHs400[1] = 39;
        gHs400[0] = 2;                                     // HS200 at 192 MHz again
        return;
    }
    //
    // The card did not come back cleanly. If it is in HS200 timing (steps 35/36) the proven
    // 100 MHz mode still applies; otherwise the port driver will see errors and reset the card.
    //
    gHs400[0] = 3;
    gHsMaxKhz = 100000;
    gHsFallback = 3;
    SdhcSetClock(SdhcExtension, 100000);
}

#if 0
VOID
SdhcExecuteTuningSampleUnused(
    _In_ PSDHC_EXTENSION SdhcExtension
    )
{

    USHORT HostControl2;
    //UCHAR Retries;
    SDPORT_REQUEST TuningRequest;

    HostControl2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2);

    NT_ASSERT((HostControl2 & SDHC_HC2_EXECUTE_TUNING) == 0);

    //
    // Disable controller events
    //
    // Technically, all controller events should be disabled at tuning execute
    // time, but some controllers do not follow this requirement.
    //

    if ((HostControl2 & SDHC_HC2_EXECUTE_TUNING) == 0) {
        HostControl2 |= SDHC_HC2_EXECUTE_TUNING;
        SdhcWriteRegisterUshort(SdhcExtension,
                                SDHC_HOST_CONTROL2,
                                HostControl2);
    }

    RtlZeroMemory(&TuningRequest, sizeof(TuningRequest));
    TuningRequest.Command.TransferType = SdTransferTypeSingleBlock;
    TuningRequest.Command.TransferDirection = SdTransferDirectionRead;
    TuningRequest.Command.Class = SdCommandClassStandard;
    TuningRequest.Command.ResponseType = SdResponseTypeR1;
    if (SdhcExtension->SpeedMode == SdhcSpeedModeSDR104) {
        TuningRequest.Command.Index = 19;
        TuningRequest.Command.BlockSize = 64;

    } else {
        TuningRequest.Command.Index = 21;
        TuningRequest.Command.BlockSize = 128;
    }

    //
    // TODO: Implement rest of tuning logic as described in
    // SD Host Controller Specification. This is needed for
    // SDR104, HS200, and HS400 modes, and sometimes for SDR50.
    //

    //
    // Execute the data transfer.
    //

    //Status = SdhcBuildTransfer()

    return STATUS_SUCCESS;
}
#endif

VOID
SdhcSetLed(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ BOOLEAN Enable
    )

/*++

Routine Description:

    Turn the controller activity LED on/off.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Enable - Indicate whether to enable or disable the LED.

Return value:

    None.

--*/

{

    UCHAR HostControl;

    HostControl = SdhcReadRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL);
    if (Enable) {
        HostControl |= SDHC_HC_LED_POWER;

    } else {
        HostControl &= ~SDHC_HC_LED_POWER;
    }

    SdhcWriteRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL, HostControl);
}

NTSTATUS
SdhcSetPresetValue(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ BOOLEAN Enable
    )

/*++

Routine Description:

    Enable or disable setting of preset values. Caller must
    ensure that the controller supports preset value.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Enable - Indicate whether to enable or disable preset values.

Return value:

    None.

--*/

{

    USHORT HostControl2;

    HostControl2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2);

    NT_ASSERT((HostControl2 & SDHC_HC2_ENABLE_PRESET_VALUE) != 0);

    HostControl2 &= ~SDHC_HC2_ENABLE_PRESET_VALUE;
    if (Enable) {
        HostControl2 |= SDHC_HC2_ENABLE_PRESET_VALUE;
    }

    SdhcWriteRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2, HostControl2);
    return STATUS_SUCCESS;
}

NTSTATUS
SdhcEnableBlockGapInterrupt(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ BOOLEAN Enable
    )

/*++

Routine Description:

    Enables block gap interrupts for SDIO cards in 4-bit mode.
    Caller has responsibility to make sure this is only called for
    appropriate devices.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Enable - Enable or disable block gap interrupts.

Return value:

    None.

--*/

{

    UCHAR Control;

    Control = SdhcReadRegisterUchar(SdhcExtension, SDHC_BLOCKGAP_CONTROL);
    if (Enable) {
        Control |= SDHC_BGC_INTERRUPT_ENABLE;

    } else {
        Control &= ~SDHC_BGC_INTERRUPT_ENABLE;
    }

    SdhcWriteRegisterUchar(SdhcExtension, SDHC_BLOCKGAP_CONTROL, Control);
    return STATUS_SUCCESS;
}

VOID
SdhcSetBlockGapControl(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ BOOLEAN Continue,
    _In_ BOOLEAN RequestStop
    )

/*++

Routine Description:

    Enable block gap interrupt requests.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Continue - Continue after the next block gap.

    RequestStop - Request the block gap interrupt request.

Return value:

    None.

--*/

{

    UCHAR BlockGapControl;

    BlockGapControl = SdhcReadRegisterUchar(SdhcExtension,
                                            SDHC_BLOCKGAP_CONTROL);

    BlockGapControl &= ~SDHC_BGC_CONTINUE;
    BlockGapControl &= ~SDHC_BGC_STOP_NEXT_GAP;  
    if (Continue) {
        BlockGapControl |= SDHC_BGC_CONTINUE;
    }

    if (RequestStop) {
        BlockGapControl |= SDHC_BGC_STOP_NEXT_GAP;
    }
}

VOID
SdhcEnableInterrupt(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG NormalInterruptMask
    )

/*++

Routine Description:

    Set the host event mask to the new value specified.

Arguments:

    SdhcExtension - Host controller specific driver context.

    NormalInterruptMask - The new normal events to set.

Return value:

    None.

--*/

{

    USHORT InterruptEnable;

    InterruptEnable =
        SdhcReadRegisterUshort(SdhcExtension, SDHC_INTERRUPT_SIGNAL_ENABLE);

    InterruptEnable |= NormalInterruptMask;

    //
    // Enable the interrupt signals from controller to OS.
    //

    if (!SdhcExtension->CrashdumpMode) {
        SdhcWriteRegisterUshort(SdhcExtension,
                                SDHC_INTERRUPT_SIGNAL_ENABLE,
                                InterruptEnable);

        SdhcWriteRegisterUshort(SdhcExtension,
                                SDHC_ERROR_SIGNAL_ENABLE,
                                0xFFFF);
    }

    //
    // Enable the interrupt signals on the controller.
    //

    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_INTERRUPT_STATUS_ENABLE,
                            (USHORT)(SdhcReadRegisterUshort(SdhcExtension,
                                                            SDHC_INTERRUPT_STATUS_ENABLE) |
                                     InterruptEnable));

    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_ERROR_STATUS_ENABLE,
                            0xFFFF);
}

VOID
SdhcDisableInterrupt(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG NormalInterruptMask
    )

/*++

Routine Description:

    Set the host event mask to the new value specified.

Arguments:

    SdhcExtension - Host controller specific driver context.

    NormalInterruptMask - Normal Interrupts to disable.

Return value:

    None.

--*/

{

    USHORT InterruptDisable;

    InterruptDisable =
        SdhcReadRegisterUshort(SdhcExtension, SDHC_INTERRUPT_SIGNAL_ENABLE);

    InterruptDisable &= ~NormalInterruptMask;

    //
    // LavSDHC fix: do NOT touch STATUS_ENABLE (normal or error). Only the interrupt SIGNAL is
    // masked below; status latching stays on, otherwise an event that fires while masked
    // (e.g. a fast DMA finishing before sdport re-enables TRANSFER_COMPLETE) is lost and
    // the request hangs forever.
    //

    //
    // Disable the interrupt signals from controller to OS.
    //

    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_INTERRUPT_SIGNAL_ENABLE,
                            InterruptDisable);

    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_ERROR_SIGNAL_ENABLE,
                            0);
}

__forceinline
USHORT
SdhcGetInterruptStatus(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    Get current pending events from the interrupt status. This function does
    not acknowledge the interrupt. The caller should acknowledge or disable
    the corresponding events.

Arguments:

    SdhcExtension - Host controller specific driver context.

Return value:

    The event mask.

--*/

{

    USHORT InterruptStatus;

    InterruptStatus = 
        SdhcReadRegisterUshort(SdhcExtension, SDHC_INTERRUPT_STATUS);

    //
    // 0xFFFF means HC is no longer accessible. This interrupt does not belong
    // to us.
    //

    if (InterruptStatus == 0xFFFF) {
        return 0;
    }

    return InterruptStatus;
}

__forceinline
USHORT
SdhcGetErrorStatus(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    This routine returns the current error status, if any.

Arguments:

    SdhcExtension - Host controller specific driver context.

Return value:

    The error interrupt status.

--*/

{

    return SdhcReadRegisterUshort(SdhcExtension, SDHC_ERROR_STATUS);
}

__forceinline
USHORT
SdhcGetAutoCmd12ErrorStatus(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    This routine returns the current Auto CMD12 error status, if any.

Arguments:

    SdhcExtension - Host controller specific driver context.

Return value:

    The Auto CMD12 error status.

--*/

{

    return SdhcReadRegisterUshort(SdhcExtension, SDHC_AUTO_CMD12_ERROR_STATUS);
}

USHORT
SdhcGetAdmaErrorStatus(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    This routine returns the current ADMA error status, if any.

Arguments:

    SdhcExtension - Host controller specific driver context.

Return value:

    The ADMA error status.

--*/

{

    return SdhcReadRegisterUshort(SdhcExtension, SDHC_ADMA_ERROR_STATUS);
}

VOID
SdhcAcknowledgeInterrupts(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ USHORT Interrupts
    )

/*++

Routine Description:

    Acknowlege the interrupts specified.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Interrupts - event mask to acknowledge (single event only)

Return value:

    None.

--*/

{

    if ((Interrupts & SDHC_IS_ERROR_INTERRUPT) != 0) {

        //
        // The Auto CMD12 error interrupt status bit of some Ricoh controllers
        // can't get cleared by writing to the error status register alone.
        // Write all-ones and all-zeroes to the Auto CMD12 error status register
        // first to work around this issue. This write should have no effect on
        // other types of controllers since the register should be read-only
        // according to the spec.
        //

        SdhcWriteRegisterUshort(SdhcExtension, 
                                SDHC_AUTO_CMD12_ERROR_STATUS,
                                0xFFFF);

        SdhcWriteRegisterUshort(SdhcExtension,
                                SDHC_AUTO_CMD12_ERROR_STATUS,
                                0x0);

        //
        // Clear the error interrupt by writing all-ones.
        //

        SdhcWriteRegisterUshort(SdhcExtension, SDHC_ERROR_STATUS, 0xFFFF);
        Interrupts &= ~SDHC_IS_ERROR_INTERRUPT;
    }

    //
    // Clear other interrupts in the interrupt status register.
    //

    SdhcWriteRegisterUshort(SdhcExtension, SDHC_INTERRUPT_STATUS, Interrupts);
}

BOOLEAN
SdhcIsCardInserted(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    To detect whether there is a card in the socket.

Arguments:

    SdhcExtension - Host controller specific driver context.

Return value:

    BOOLEAN value to indicate whether there is a card in the socket.

--*/

{

    //
    // MSM: card-detect is not wired for the embedded eMMC (SDHCI_QUIRK_BROKEN_CARD_DETECTION),
    // the card is soldered on board and always present.
    //

    MsmBeacon(SdhcExtension, 8, 0xFF00FFFF);   // cyan: sdport asked for the card
    return TRUE;
}

BOOLEAN
SdhcIsWriteProtected(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    To detect whether the card is write protected.

Arguments:

    SdhcExtension - Host controller specific driver context.

Return value:

    BOOLEAN value to indicate whether the card is write protected.

--*/

{

    ULONG PresentState;
    BOOLEAN WriteProtected;

    //
    // Write protect is active low.
    //

    PresentState = SdhcReadRegisterUlong(SdhcExtension, SDHC_PRESENT_STATE);
    WriteProtected = (BOOLEAN) ((PresentState & SDHC_PS_WRITE_PROTECT) == 0);
    return WriteProtected;
}

NTSTATUS
SdhcSendCommand(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    This routine takes the SD command package and writes it to the appropriate
    registers on the host controller. It also computes the proper flag
    settings.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Request - Supplies the descriptor for this SD command

Return value:

    STATUS_SUCCESS - Command successfully sent.

    STATUS_INVALID_PARAMETER - Invalid command response type specified.

--*/

{

    PSDPORT_COMMAND Command;
    USHORT CommandType;
    USHORT CommandReg;
    NTSTATUS Status;
    USHORT TransferMode;

    //
    // Initialize transfer parameters if this command is a data command.
    //

    Command = &Request->Command;
    if ((Command->TransferType != SdTransferTypeNone) &&
        (Command->TransferType != SdTransferTypeUndefined)) {
        gIoT0 = KeQueryPerformanceCounter(NULL).QuadPart;      // v0.30 I/O statistics
        gIoBlk = Command->BlockCount;
    }
    //
    // v0.40: too many failed data requests at 192 MHz -> from this command on the bus runs at the
    // proven 100 MHz again (no request is in flight here; the card stays in HS200 timing).
    //
    if ((gHsFallback == 1) && SdhcExtension->MsmHs200 && (SdhcExtension->MsmCardKhz > 100000)) {
        gHsMaxKhz = 100000;
        SdhcSetClock(SdhcExtension, 100000);
        gHsFallback = 2;
    }
    //
    // v0.41: too many failed data requests in HS400 -> walk card and host back to HS200 (polled,
    // controller interrupt signals masked meanwhile). The HS200 error limit applies afterwards.
    //
    if ((gHsFallback == 4) && SdhcExtension->MsmHs400) {
        ULONG SigEn = SdhcReadRegisterUlong(SdhcExtension, SDHC_INTERRUPT_SIGNAL_ENABLE);
        ULONG StatEn = SdhcReadRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS_ENABLE);
        SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_SIGNAL_ENABLE, 0);
        SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS_ENABLE, 0x03FF003B);
        gHsFallback = 0;
        gHsErrs = 0;
        SdhcMsmLeaveHs400(SdhcExtension, 99);
        SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS, 0xFFFFFFFF);
        SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS_ENABLE, StatEn);
        SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_SIGNAL_ENABLE, SigEn);
    }
    // the relative card address, needed for the driver's own CMD13 (taken from the port driver's CMD7)
    if ((Command->Index == 7) && ((Command->Argument >> 16) != 0)) {
        gHs400[7] = Command->Argument >> 16;
    }
    MsmNoteCommand(SdhcExtension, (ULONG) Command->Index);
    MsmLine(SdhcExtension, "CMD", (ULONG) Command->Index, Command->Argument,
            ((ULONG) Command->BlockCount << 16) | (ULONG) Command->BlockSize);
    MsmPwrCtlAck(SdhcExtension);                       // answer anything still pending before a command

    //
    // LavSDHC: SDHCI silently drops a COMMAND write while Command Inhibit (CMD) / (DAT) is set
    // (e.g. the card still holds DAT0 busy after an R1b CMD6 SWITCH). Wait like Linux
    // sdhci_send_command() does; if the lines never free up, reset CMD/DAT and go on.
    //

    {
        ULONG PresentState = 0;
        ULONG InhibitMask = SDHC_PS_CMD_INHIBIT;
        ULONG Tries;

        if (((Command->TransferType != SdTransferTypeNone) &&
             (Command->TransferType != SdTransferTypeUndefined)) ||
            (Command->ResponseType == SdResponseTypeR1B) ||
            (Command->ResponseType == SdResponseTypeR5B)) {

            InhibitMask |= SDHC_PS_DAT_INHIBIT;
        }

        for (Tries = 0; Tries < 10000; Tries++) {                       // up to ~100 ms
            PresentState = SdhcReadRegisterUlong(SdhcExtension, SDHC_PRESENT_STATE);
            if ((PresentState & InhibitMask) == 0) {
                break;
            }
            KeStallExecutionProcessor(10);
        }

        MsmBar(SdhcExtension, 6, PresentState, 32);
        if ((PresentState & InhibitMask) != 0) {
            MsmBeacon(SdhcExtension, 13, 0xFFFF0000);                   // red: had to reset lines
            SdhcResetHost(SdhcExtension, SdResetTypeCmd);
            SdhcResetHost(SdhcExtension, SdResetTypeDat);
        } else {
            MsmBeacon(SdhcExtension, 13, 0xFF00FF00);                   // green: lines were free
        }
    }

    if ((Command->TransferType != SdTransferTypeNone) &&
        (Command->TransferType != SdTransferTypeUndefined)) {

        Status = SdhcBuildTransfer(SdhcExtension, Request);
        if (!NT_SUCCESS(Status)) {
            MsmLog(SdhcExtension, 7, (ULONG) Status);
            return Status;
        }
    }

    //
    // Set the response parameters based off the given response type.
    //

    {
        ULONG Arg = Command->Argument;
        ULONG Idx = Command->Index;
        //
        // v0.42: CMD16 (SET_BLOCKLEN) is illegal in dual data rate modes. The port driver, which
        // believes the card is in HS200, sends CMD16(512) while it finishes its set-up; in v0.41
        // the card in HS400 did not answer it and Windows stopped with INACCESSIBLE_BOOT_DEVICE
        // (the controller's COMMAND register still held 0x101A, argument 0x200). In HS400 the
        // block length is fixed at 512 bytes anyway, so the card is asked for its status instead:
        // CMD13 has the same R1 response, and the port driver gets an error-free card status.
        //
        if (SdhcExtension->MsmHs400 && (Idx == 16)) {
            Idx = 13;
            Arg = gHs400[7] << 16;
            gHs400Cmd16++;
        }
        // v0.42: the last 64 commands of the port driver, for the next unexplained stop
        //   kd: dd lavsdhc!gCmdTrace L81  -> [0] count, then pairs (index << 24 | count & 0xFFFFFF, argument)
        {
            ULONG N = gCmdTrace[0]++;
            gCmdTrace[1 + (N % 64) * 2] = (Idx << 24) | (N & 0x00FFFFFF);
            gCmdTrace[2 + (N % 64) * 2] = Arg;
        }
        SdhcWriteRegisterUlong(SdhcExtension, SDHC_ARGUMENT, Arg);
        CommandReg = (USHORT)(Idx << 8);
    }
    switch (Command->ResponseType) {
    case SdResponseTypeNone:
        break;

    case SdResponseTypeR1:
    case SdResponseTypeR5:
    case SdResponseTypeR6:
        CommandReg |= SDHC_CMD_RESPONSE_48BIT_NOBUSY | 
                      SDHC_CMD_CRC_CHECK_ENABLE | 
                      SDHC_CMD_INDEX_CHECK_ENABLE;
        break;

    case SdResponseTypeR1B:
    case SdResponseTypeR5B:
        CommandReg |= SDHC_CMD_RESPONSE_48BIT_WBUSY |
                      SDHC_CMD_CRC_CHECK_ENABLE | 
                      SDHC_CMD_INDEX_CHECK_ENABLE;
        break;

    case SdResponseTypeR2:
        CommandReg |= SDHC_CMD_RESPONSE_136BIT | 
                      SDHC_CMD_CRC_CHECK_ENABLE;
        break;

    case SdResponseTypeR3:
    case SdResponseTypeR4:
        CommandReg |= SDHC_CMD_RESPONSE_48BIT_NOBUSY;
        break;
    
    default:

        NT_ASSERTMSG("SDHC - Invalid response type", FALSE);

        return STATUS_INVALID_PARAMETER;
    }

    if (Request->Command.TransferType != SdTransferTypeNone) {
        TransferMode = 0;
        CommandReg |= SDHC_CMD_DATA_PRESENT;

    } else {
        TransferMode = 
            SdhcReadRegisterUshort(SdhcExtension, SDHC_TRANSFER_MODE);

        TransferMode &= ~SDHC_TM_DMA_ENABLE;
        TransferMode &= ~SDHC_TM_AUTO_CMD12_ENABLE;
        TransferMode &= ~SDHC_TM_AUTO_CMD23_ENABLE;
        SdhcWriteRegisterUshort(SdhcExtension,
                                SDHC_TRANSFER_MODE,
                                TransferMode);
    }

    switch (Command->Type) {
    case SdCommandTypeSuspend:
        CommandType = SDHC_CMD_TYPE_SUSPEND;
        break;

    case SdCommandTypeResume:
        CommandType = SDHC_CMD_TYPE_RESUME;
        break;

    case SdCommandTypeAbort:
        CommandType = SDHC_CMD_TYPE_ABORT;
        break;

    default:
        CommandType = 0;
        break;
    }

    //
    // Set the bitmask for the required events that will fire after
    // writing to the command register. Depending on the response
    // type or whether the command involves data transfer, we will need
    // to wait on a number of different events.
    //
    
    Request->RequiredEvents = SDHC_IS_CMD_COMPLETE;
    if ((Command->ResponseType == SdResponseTypeR1B) ||
        (Command->ResponseType == SdResponseTypeR5B)) {

        Request->RequiredEvents |= SDHC_IS_TRANSFER_COMPLETE;
    }

    if (Request->Command.TransferMethod == SdTransferMethodSgDma) {
        Request->RequiredEvents |= SDHC_IS_TRANSFER_COMPLETE;

    } else if (Request->Command.TransferMethod == SdTransferMethodPio) {
        if (Request->Command.TransferDirection == SdTransferDirectionRead) {
            Request->RequiredEvents |= SDHC_IS_BUFFER_READ_READY;

        } else {
            Request->RequiredEvents |= SDHC_IS_BUFFER_WRITE_READY;
        }
    }

    //
    // Issue the actual command.
    //

    CommandReg |= CommandType;
    SdhcExtension->MsmSwallowTc = FALSE;           // a late TC can only belong to the old command
    SdhcExtension->MsmRescuedReq = NULL;
    InterlockedExchange(&SdhcExtension->MsmIsrTc, 0);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_COMMAND, CommandReg);

    //
    // We must wait until the request completes.
    //

    return STATUS_PENDING;
}

NTSTATUS
SdhcGetResponse(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_COMMAND Command,
    _Out_ PVOID ResponseBuffer
    )

/*++

Routine Description:

    This routine reads the response of the SD card which is sent over
    the command line, and stores it in the specified buffer

Arguments:

    SdhcExtension - Host controller specific driver context.

    Request - Supplies the descriptor for this SD command.

Return value:

    STATUS_SUCCESS - Response successfully returned.

    STATUS_INVALID_PARAMETER - Invalid response length.

--*/

{

    UCHAR Index;
    PUCHAR Response;
    UCHAR ResponseLength;

    ResponseLength = SdhcGetResponseLength(Command);
    if (ResponseLength > 16) {
        return STATUS_INVALID_PARAMETER;
    }

    Response = (PUCHAR) ResponseBuffer;
    for (Index = 0; Index < ResponseLength; Index += 1) {

#pragma prefast(suppress: 22103, "Response length is guaranteed to be <= ResponseLength.")

        Response[Index] = 
            SdhcReadRegisterUchar(SdhcExtension, SDHC_RESPONSE + Index);
    }

    return STATUS_SUCCESS;
}

NTSTATUS
SdhcSetTransferMode(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    This routine sets up the host for a data transfer.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Command - Supplies the descriptor for this SD command.

Return value:

    STATUS_SUCCESS - Transfer mode successfully set.

    STATUS_INVALID_PARAMETER - Invalid command transfer parameters.

--*/

{

    USHORT BlockCount;
    USHORT BlockSize;
    USHORT TransferMode;

    NT_ASSERT(Request->Command.TransferMethod != SdTransferMethodUndefined);

    BlockCount = Request->Command.BlockCount;
    if (Request->Command.BlockSize > 2048) {

        NT_ASSERTMSG("SDHC - Invalid block size for command", FALSE);

        return STATUS_INVALID_PARAMETER;
    }

    if ((Request->Command.TransferDirection != SdTransferDirectionRead) &&
        (Request->Command.TransferDirection != SdTransferDirectionWrite)) {

        return STATUS_INVALID_PARAMETER;
    }

    TransferMode = 0;
    TransferMode &= ~(SDHC_TM_AUTO_CMD12_ENABLE |
                      SDHC_TM_AUTO_CMD23_ENABLE |
                      SDHC_TM_DMA_ENABLE |
                      SDHC_TM_BLKCNT_ENABLE |
                      SDHC_TM_MULTIBLOCK);

    // if (Command->TransferType = TransferTypeMultiBlockNoStop) {

    //}

    if (BlockCount > 1) {
        TransferMode |= SDHC_TM_MULTIBLOCK;
        TransferMode |= SDHC_TM_BLKCNT_ENABLE;
        TransferMode |= SDHC_TM_AUTO_CMD12_ENABLE;
    }

    if (Request->Command.TransferMethod == SdTransferMethodSgDma) {
        TransferMode |= SDHC_TM_DMA_ENABLE;

    } else {

        NT_ASSERT(Request->Command.TransferMethod == SdTransferMethodPio);

    }

    BlockSize = Request->Command.BlockSize;
    TransferMode &= ~SDHC_TM_TRANSFER_READ;
    if (Request->Command.TransferDirection == SdTransferDirectionRead) {
        TransferMode |= SDHC_TM_TRANSFER_READ;
    }

    //
    // v0.40: with the DLL in use (HS200 above 100 MHz) clock-data recovery is on for reads only
    //
    if (SdhcExtension->MsmHs200 && (SdhcExtension->MsmCardKhz > 100000)) {
        MsmCdr(SdhcExtension,
               (BOOLEAN)(Request->Command.TransferDirection == SdTransferDirectionRead));
    }

    SdhcWriteRegisterUlong(SdhcExtension, SDHC_SYSADDR, BlockCount);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_BLOCK_SIZE, BlockSize);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_BLOCK_COUNT, BlockCount);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_TRANSFER_MODE, TransferMode);
    return STATUS_SUCCESS;
}

VOID
SdhcReadDataPort(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _Out_writes_all_(Length) PUCHAR Buffer,
    _In_ SIZE_T Length
    )

/*++

Routine Description:

    The data port must be accessed maintaining DWORD alignment. So for example:

        IN DWORD 130
        IN DWORD 130

    is the same as

        IN USHORT 130
        IN USHORT 132
        IN UCHAR  130
        IN UCHAR  131
        IN UCHAR  132
        IN UCHAR  133

Arguments:

    SdhcExtension - Host controller specific driver context.

    Buffer - Data buffer to read.

    Length - Length of the data buffer in bytes.

Return value:

    None.

--*/

{

    PUCHAR Port;

    Port = (PUCHAR) SdhcExtension->BaseAddress + SDHC_DATA_PORT;
    while (Length >= sizeof(ULONG)) {
        SdhcReadRegisterBufferUlong(SdhcExtension,
                                    SDHC_DATA_PORT,
                                    (PULONG) Buffer,
                                    1);

        Buffer += sizeof(ULONG);
        Length -= sizeof(ULONG);
    }

    if (Length >= sizeof(USHORT)) {
        SdhcReadRegisterBufferUshort(SdhcExtension,
                                     SDHC_DATA_PORT,
                                     (PUSHORT) Buffer,
                                     1);

        Buffer += sizeof(USHORT);
        Length -= sizeof(USHORT);
    }

    if (Length >= sizeof(UCHAR)) {
        SdhcReadRegisterBufferUchar(SdhcExtension, 
                                    SDHC_DATA_PORT + sizeof(USHORT),
                                    Buffer,
                                    1);
    }
}

VOID
SdhcWriteDataPort(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_reads_(Length) PUCHAR Buffer,
    _In_ ULONG Length
    )

/*++

Routine Description:

    The data port must be accessed maintaining DWORD alignment. So for example:

        IN DWORD 130
        IN DWORD 130

    is the same as

        IN USHORT 130
        IN USHORT 132
        IN UCHAR  130
        IN UCHAR  131
        IN UCHAR  132
        IN UCHAR  133

Arguments:

    SdhcExtension - Host controller specific driver context.

    Buffer - Data buffer to write.

    Length - Length of the data buffer in bytes.

Return value:

    None.

--*/

{

    while (Length >= sizeof(ULONG)) {
        SdhcWriteRegisterBufferUlong(SdhcExtension,
                                     SDHC_DATA_PORT,
                                     (PULONG) Buffer,
                                     1);

        Buffer += sizeof(ULONG);
        Length -= sizeof(ULONG);
    }

    if (Length >= sizeof(USHORT)) {
        SdhcWriteRegisterBufferUshort(SdhcExtension,
                                      SDHC_DATA_PORT,
                                      (PUSHORT) Buffer,
                                      1);

        Buffer += sizeof(USHORT);
        Length -= sizeof(USHORT);
    }

    if (Length >= sizeof(UCHAR)) {
        SdhcWriteRegisterBufferUchar(SdhcExtension,
                                     SDHC_DATA_PORT + sizeof(USHORT),
                                     Buffer,
                                     1);
    }

    NT_ASSERT((SdhcReadRegisterUshort(SdhcExtension, SDHC_ERROR_STATUS) & 
              SDHC_ES_BAD_DATA_SPACE_ACCESS) == 0);
}

NTSTATUS
SdhcBuildTransfer(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    Prepare the transfer request.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Command - The command for which we're building the transfer request.

Return value:

    NTSTATUS

--*/

{

    NTSTATUS Status;

    NT_ASSERT(Request->Command.TransferType != SdTransferTypeNone);

    NT_ASSERT(Request->Command.TransferMethod != SdTransferMethodUndefined);

    switch (Request->Command.TransferMethod) {
    case SdTransferMethodPio:
        Status = SdhcBuildPioTransfer(SdhcExtension, Request);
        break;

    case SdTransferMethodSgDma:
        Status = SdhcBuildAdmaTransfer(SdhcExtension, Request);
        break;

    default:
        Status = STATUS_NOT_SUPPORTED;
        break;
    }

    return Status;
}

NTSTATUS
SdhcStartTransfer(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    Execute the transfer request.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Request - The command for which we're building the transfer request.

Return value:

    NTSTATUS

--*/

{

    NTSTATUS Status;

    NT_ASSERT(Request->Command.TransferType != SdTransferTypeNone);

    switch (Request->Command.TransferMethod) {
    case SdTransferMethodPio:
        Status = SdhcStartPioTransfer(SdhcExtension, Request);
        break;

    case SdTransferMethodSgDma:
        Status = SdhcStartAdmaTransfer(SdhcExtension, Request);
        break;

    default:
        Status = STATUS_NOT_SUPPORTED;
        break;
    }

    return Status;
}

NTSTATUS
SdhcBuildPioTransfer(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    Prepare the PIO transfer request.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Request - The command for which we're building the transfer.

Return value:

    NTSTATUS

--*/

{

    return SdhcSetTransferMode(SdhcExtension, Request);
}


NTSTATUS
SdhcBuildAdmaTransfer(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    Prepare the ADMA2 transfer request.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Request - The command for which we're building the transfer.

Return value:

    NTSTATUS

--*/

{

    NTSTATUS Status;
    ULONG TransferLength;

    Status = SdhcSetTransferMode(SdhcExtension, Request);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    NT_ASSERT(Request->Command.ScatterGatherList != NULL);

    //
    // Create the ADMA2 descriptor table in the host's DMA buffer.
    //

    Status = 
        SdhcCreateAdmaDescriptorTable(
            Request, 
            (BOOLEAN) SdhcExtension->Capabilities.Supported.Address64Bit,
            &TransferLength);

    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    MsmLine(SdhcExtension, "DMA",
            (Request->Command.ScatterGatherList->NumberOfElements << 24) |
            (ULONG)(Request->Command.ScatterGatherList->Elements[0].Address.HighPart & 0xFFFFFF),
            TransferLength,
            Request->Command.ScatterGatherList->Elements[0].Address.LowPart);

    SdhcWriteRegisterUlong(SdhcExtension, 
                           SDHC_ADMA_SYSADDR_LOW, 
                           Request->Command.DmaPhysicalAddress.LowPart);

    if (SdhcExtension->Capabilities.Supported.Address64Bit) {
        SdhcWriteRegisterUlong(SdhcExtension,
                               SDHC_ADMA_SYSADDR_HIGH,
                               Request->Command.DmaPhysicalAddress.HighPart);
    } else {

        NT_ASSERT(Request->Command.DmaPhysicalAddress.HighPart == 0);

    }

    return STATUS_SUCCESS;
}

NTSTATUS
SdhcStartPioTransfer(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    Execute the PIO transfer request.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Request - The command for which we're building the transfer.

Return value:

    NTSTATUS

--*/

{
    MsmBeacon(SdhcExtension, 11, 0xFFFFFF00);

    NT_ASSERT((Request->Command.TransferDirection == SdTransferDirectionRead) ||
              (Request->Command.TransferDirection == SdTransferDirectionWrite));

    if (Request->Command.TransferDirection == SdTransferDirectionRead) {
        SdhcReadDataPort(SdhcExtension,
                         Request->Command.DataBuffer,
                         Request->Command.BlockSize);

    } else {
        SdhcWriteDataPort(SdhcExtension,
                          Request->Command.DataBuffer,
                          Request->Command.BlockSize);
    }

    Request->Command.BlockCount -= 1;
    if (Request->Command.BlockCount >= 1) {
        Request->Command.DataBuffer += Request->Command.BlockSize;
        if (Request->Command.TransferDirection == SdTransferDirectionRead) {
            Request->RequiredEvents |= SDHC_IS_BUFFER_READ_READY;

        } else {
            Request->RequiredEvents |= SDHC_IS_BUFFER_WRITE_READY;
        }

        Request->Status = STATUS_MORE_PROCESSING_REQUIRED;

    } else {

        NT_ASSERT(Request->Command.BlockCount == 0);

        Request->RequiredEvents |= SDHC_IS_TRANSFER_COMPLETE;
        Request->Status = STATUS_SUCCESS;
    }

    return STATUS_PENDING;
}

NTSTATUS
SdhcStartAdmaTransfer(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    Execute the ADMA2 transfer request.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Request - The command for which we're building the transfer.

Return value:

    NTSTATUS

--*/

{
    MsmBeacon(SdhcExtension, 12, 0xFF0000FF);
    MsmLine(SdhcExtension, "STX", (ULONG) Request->Command.Index, Request->RequiredEvents, 0);

    UNREFERENCED_PARAMETER(SdhcExtension);

    Request->Status = STATUS_SUCCESS;
    SdPortCompleteRequest(Request, Request->Status);
    return STATUS_SUCCESS;
}

USHORT
SdhcCalcClockFrequency(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG TargetFrequency,
    _Out_opt_ PULONG ActualFrequency
    )

/*++

Routine Description:

    Execute the ADMA2 transfer request.

Arguments:

    SdhcExtension - Host controller specific driver context.

    TargetFrequency - The frequency in kHz to which we want to set the bus.

    ActualFrequency - The actual frequency to which the bus is set.

Return value:

    ClockControl - The value of the Clock Control register to be written.

--*/

{

    ULONG BaseFrequency;
    USHORT ClockControl;
    ULONG Divisor;
    USHORT SpecVersion;

    *ActualFrequency = 0;
    BaseFrequency = SdhcExtension->Capabilities.BaseClockFrequencyKhz;
    Divisor = MAX(BaseFrequency / TargetFrequency, 1);

    NT_ASSERT(Divisor > 0);

    SpecVersion = SdhcReadRegisterUshort(SdhcExtension, SDHC_VERSION) & 0xFF;
    if (SpecVersion > SDHC_SPEC_VERSION_3) {

        //
        // Calculate the fastest available clock frequency which is <= 
        // tthe requested frequency.
        //

        Divisor = 1;
        while (((BaseFrequency / Divisor) > TargetFrequency) &&
               (Divisor < SDHC_MAX_CLOCK_DIVISOR)) {

            Divisor <<= 1;
        }

        *ActualFrequency = BaseFrequency / Divisor;
        Divisor >>= 1;
        ClockControl = ((USHORT) Divisor << 8);

    } else {

        //
        // Host controller version 3.0 supports the 10-bit divided clock mode.
        //

        Divisor = BaseFrequency / TargetFrequency;
        Divisor >>= 1;
        if ((TargetFrequency < BaseFrequency) &&
            (TargetFrequency * 2 * Divisor != BaseFrequency)) {

            Divisor += 1;
        }

        if (Divisor > SDHC_MAX_CLOCK_DIVISOR_SPEC_3 / 2) {
            Divisor = SDHC_MAX_CLOCK_DIVISOR_SPEC_3 / 2;
        }

        if (Divisor == 0) {
            *ActualFrequency = BaseFrequency;

        } else {
            *ActualFrequency = BaseFrequency / Divisor;
            *ActualFrequency >>= 1;
        }

        ClockControl = ((USHORT) Divisor & 0xFF) << 8;
        Divisor >>= 8;
        ClockControl |= ((USHORT) Divisor & 0x03) << 6;
    }

    NT_ASSERT((BaseFrequency <= TargetFrequency) ? (Divisor == 0) : TRUE);

    return ClockControl;
}

NTSTATUS
SdhcCreateAdmaDescriptorTable(
    _In_ PSDPORT_REQUEST Request,
    _In_ BOOLEAN Use64BitDescriptor,
    _Out_ PULONG TotalTransferLength
    )

/*++

Routine Description:

    This routine creates a ADMA descriptor table based on scattor gatther list
    given by Sglist.

Arguments:

    Socket - Supplies the pointer to the socket

    Request - Data transfer request for which to build the descriptor table.

    TotalTransferLength - Supplies the pointer to return the total transfer 
                          length of the descriptor table

Return value:

    Whether the table was successfully created.

--*/

{

    PUCHAR Buffer;
    PSDHC_ADMA2_DESCRIPTOR_TABLE_ENTRY Descriptor;
    ULONG NumberOfElements;
    PHYSICAL_ADDRESS NextAddress;
    ULONG NextLength;
    ULONG RemainingLength;
    PSCATTER_GATHER_ELEMENT SglistElement;
    
    Buffer = Request->Command.DmaVirtualAddress;
    Descriptor = NULL;
    NumberOfElements = Request->Command.ScatterGatherList->NumberOfElements;
    SglistElement = &Request->Command.ScatterGatherList->Elements[0];
    *TotalTransferLength = 0;

    NT_ASSERT(NumberOfElements > 0);

    //
    // Iterate through each element in the SG list and convert it into the
    // descriptor table required by the controller.
    //

    while (NumberOfElements > 0) {
        RemainingLength = SglistElement->Length;
        NextAddress.QuadPart = SglistElement->Address.QuadPart;

        NT_ASSERT(RemainingLength > 0);

        while (RemainingLength > 0) {
            Descriptor = (PSDHC_ADMA2_DESCRIPTOR_TABLE_ENTRY) Buffer;
            Buffer += sizeof(SDHC_ADMA2_DESCRIPTOR_TABLE_ENTRY);

            NT_ASSERT((ULONG_PTR) Buffer <
                      (ULONG_PTR) Request->Command.DmaVirtualAddress + 
                                  Request->Command.Length);

            NextLength = MIN(SDHC_ADMA2_MAX_LENGTH_PER_ENTRY, RemainingLength);
            RemainingLength -= NextLength;

            //
            // Set the entry attributes and length.
            //

            Descriptor->AsUlong = 0;
            Descriptor->Action = SDHC_ADMA2_ACTION_TRAN;
            Descriptor->Attribute = SDHC_ADMA2_ATTRIBUTE_VALID;
            Descriptor->Length = NextLength;
            *TotalTransferLength += NextLength;

            //
            // Set the address field.
            //

            if (Use64BitDescriptor) {

                //
                // LavSDHC/ARM64 fix: the 64-bit address field of a 96-bit ADMA2 descriptor
                // sits at offset 4 (only 4-byte aligned). A single 64-bit store there raises
                // STATUS_DATATYPE_MISALIGNMENT on ARM64 because the descriptor buffer is
                // non-cached DMA memory. Write it as two 32-bit halves; volatile keeps the
                // compiler from merging them back into one 64-bit store.
                //

                ((volatile ULONG *) Buffer)[0] = NextAddress.LowPart;
                ((volatile ULONG *) Buffer)[1] = (ULONG) NextAddress.HighPart;
                Buffer += sizeof(LONGLONG);

            } else {

                //
                // The HighPart should not be a non-zero value, since in the
                // DMA adapter object, we declared that this device only
                // supports 32-bit addressing.
                //

                NT_ASSERT(NextAddress.HighPart == 0);

                *((PULONG) Buffer) = NextAddress.LowPart;
                Buffer += sizeof(ULONG);
            }

            NextAddress.QuadPart += NextLength;
        }

        SglistElement += 1;
        NumberOfElements -= 1;

        //
        // Set the END bit if we're at the last element.
        //

        if (NumberOfElements == 0) {
            Descriptor->Attribute |= SDHC_ADMA2_ATTRIBUTE_END;
        }
    }

    return STATUS_SUCCESS;
}

VOID
SdhcInitializePciConfigSpace(
    _In_ PSD_MINIPORT Miniport
    )

/*++

Routine Description:

    This routine updates the PCI configuration space.

Arguments:

    Argument - Pointer to the functional device object extension for the SD host controller

Return value:

    None.

--*/

{








    if (Miniport->ConfigurationInfo.BusType != SdBusTypePci) {
        return;
    }

    //
    // Some PCI based controllers require access to PCI configuration
    // space to enable certain features. In order to do this, sdport
    // provides two APIs, SdPortGetPciConfigSpace and 
    // SdPortSetPciConfigSpace to access various PCI configuration 
    // registers. For example, to access offset 0xA0 and unset bit
    // 31 (hypothetically to turn on or off a feature):
    //  
    // ULONG PciConfig;
    //
    // PciConfig = 0;
    // SdPortGetPciConfigSpace(Miniport,
    //                         0xA0,
    //                         (PUCHAR)&PciConfig,
    //                         sizeof(PciConfig));
    //
    // PciConfig &= ~(1 << 31);
    // SdPortSetPciConfigSpace(Miniport,
    //                         0xA0,
    //                         (PUCHAR)&PciConfig,
    //                         sizeof(PciConfig));
    //
    























































































































}
