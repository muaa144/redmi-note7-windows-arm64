/*
 * Minimal DSDT for Redmi Note 7 (lavender, Snapdragon 660).
 * Only what really exists and what Windows needs to reach the boot disk:
 *   - 8 CPUs (UIDs match MADT Processor UID 0..7)
 *   - SDHC1 (eMMC) as a standard SD host controller (PNP0D40) at 0x0C0C4000, GIC SPI 110 (ID 142)
 * Values from mainline Linux sdm660.dtsi (sdhc_1: reg 0xc0c4000, interrupts GIC_SPI 110).
 */
DefinitionBlock ("Dsdt660.aml", "DSDT", 2, "LAVOS ", "SDM660  ", 1)
{
    Scope (\_SB)
    {
        Device (CPU0) { Name (_HID, "ACPI0007") Name (_UID, 0) }
        Device (CPU1) { Name (_HID, "ACPI0007") Name (_UID, 1) }
        Device (CPU2) { Name (_HID, "ACPI0007") Name (_UID, 2) }
        Device (CPU3) { Name (_HID, "ACPI0007") Name (_UID, 3) }
        Device (CPU4) { Name (_HID, "ACPI0007") Name (_UID, 4) }
        Device (CPU5) { Name (_HID, "ACPI0007") Name (_UID, 5) }
        Device (CPU6) { Name (_HID, "ACPI0007") Name (_UID, 6) }
        Device (CPU7) { Name (_HID, "ACPI0007") Name (_UID, 7) }

        // eMMC controller (SDHC1)
        Device (SDC1)
        {
            Name (_HID, "PNP0D40")
            Name (_UID, 0)
            Name (_CCA, 0)
            Method (_STA, 0) { Return (0xF) }
            Method (_CRS, 0, Serialized)
            {
                Name (RBUF, ResourceTemplate ()
                {
                    Memory32Fixed (ReadWrite, 0x0C0C4000, 0x00001000)
                    Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 142 }
                })
                Return (RBUF)
            }
            // embedded, non-removable eMMC card in slot 0
            Device (EMMC)
            {
                Name (_ADR, 0x00000008)
                Method (_RMV, 0) { Return (0) }
            }
        }
    }
}
