/*
 * LavPil ACPI device - proposal for windows\acpi\DsdtLavenderMsm.asl (inside Scope (\_SB)).
 * No resources: the zap carve-out (UEFI MemoryMapLib "ZAP" 0xFED00000/0xA00000, EfiReservedMemoryType)
 * comes from Services\LavPil\Parameters (ZapBase/ZapSize), not from _CRS, so the PnP memory
 * arbiter is never asked about a firmware-reserved range.
 */
Device (LPIL)
{
    Name (_HID, "LAVP0001")
    Name (_UID, Zero)
    Method (_STA, 0, NotSerialized)
    {
        Return (0x0F)
    }
}

/*
 * And in \_SB.GPU0 (gpu0_sdm660_draft.asl, line ~55):
 *     Name (_DEP, Package () { \_SB.LPIL, ... })
 * so that ACPI does not start GPU0 before LavPil's interface is enabled (qcdxkm does not wait:
 * IoGetDeviceInterfaces + IoGetDeviceObjectPointer, see specs2\pil.md section 1).
 */
