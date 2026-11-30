/*
 * DSDT for Redmi Note 7 (lavender, SDM660) on Mu-Silicium:
 * Starlord DSDT_Minimal (8 CPUs) + eMMC controller SDHC1 described as a generic
 * SD Host Controller (PNP0D40) so that the inbox Windows sdbus/sdstor driver can try it.
 * SDHC1 from mainline Linux sdm660.dtsi: reg 0x0c0c4000 (hc), GIC_SPI 110 (hc_irq) -> GSIV 142.
 */
DefinitionBlock ("DSDT_LavSdc.aml", "DSDT", 2, "QCOMM ", "SDM660 ", 4)
{
    Scope (\_SB)
    {
        Device (CPU0) { Name (_HID, "ACPI0007") Name (_UID, 0) Method (_STA, 0, NotSerialized) { Return (0x0F) } }
        Device (CPU1) { Name (_HID, "ACPI0007") Name (_UID, 1) Method (_STA, 0, NotSerialized) { Return (0x0F) } }
        Device (CPU2) { Name (_HID, "ACPI0007") Name (_UID, 2) Method (_STA, 0, NotSerialized) { Return (0x0F) } }
        Device (CPU3) { Name (_HID, "ACPI0007") Name (_UID, 3) Method (_STA, 0, NotSerialized) { Return (0x0F) } }
        Device (CPU4) { Name (_HID, "ACPI0007") Name (_UID, 4) Method (_STA, 0, NotSerialized) { Return (0x0F) } }
        Device (CPU5) { Name (_HID, "ACPI0007") Name (_UID, 5) Method (_STA, 0, NotSerialized) { Return (0x0F) } }
        Device (CPU6) { Name (_HID, "ACPI0007") Name (_UID, 6) Method (_STA, 0, NotSerialized) { Return (0x0F) } }
        Device (CPU7) { Name (_HID, "ACPI0007") Name (_UID, 7) Method (_STA, 0, NotSerialized) { Return (0x0F) } }

        Device (SDC1)
        {
            Name (_HID, "PNP0D40")      // SDA standard compliant SD host controller
            Name (_UID, 0)
            Name (_CCA, 0)              // not cache coherent
            Method (_STA, 0, NotSerialized) { Return (0x0F) }
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x0C0C4000, 0x00001000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 142 }
            })
            Device (EMMC)               // embedded, non-removable card in slot 0
            {
                Name (_ADR, 0x00000008)
                Method (_RMV, 0, NotSerialized) { Return (0) }
            }
        }
    }
}
