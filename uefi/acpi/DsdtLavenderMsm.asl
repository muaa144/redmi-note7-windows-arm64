/*
 * DSDT for Redmi Note 7 (lavender, SDM660) on Mu-Silicium:
 * Starlord DSDT_Minimal (8 CPUs) + eMMC controller SDHC1 described as a generic
 * SD Host Controller (PNP0D40) so that the inbox Windows sdbus/sdstor driver can try it.
 * SDHC1 from mainline Linux sdm660.dtsi: reg 0x0c0c4000 (hc), GIC_SPI 110 (hc_irq) -> GSIV 142.
 */
DefinitionBlock ("DSDT_LavMsm.aml", "DSDT", 2, "QCOMM ", "SDM660 ", 5)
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
            Name (_HID, "LAVS0001")     // LavSDHC: Qualcomm SDHCI-MSM v5 miniport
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

        //
        // LavTouch: Novatek NT36672A touch controller on BLSP1 QUP1 I2C (0x0C175000, addr 0x01/0x62),
        // IRQ GPIO67 / reset GPIO66. The driver programs QUP, GCC clocks and TLMM pins itself,
        // so no resources are declared (Windows has no Qualcomm I2C/GPIO controller drivers).
        //
        Device (TCH0)
        {
            Name (_HID, "LAVT0001")
            Name (_UID, 0)
            Method (_STA, 0, NotSerialized) { Return (0x0F) }
        }

        //
        // Kernel debugger ports referenced by DBG2 (namepaths \_SB.UARD and \_SB.URS0):
        // blsp1 UART 0x0C170000 and the Synopsys DWC3 USB controller 0x0A800000 (KDNET USB-EEM).
        //
        Device (UARD)
        {
            Name (_HID, "LAVD0001")
            Name (_UID, 0)
            Method (_STA, 0, NotSerialized) { Return (0x0F) }
            Name (_CRS, ResourceTemplate () { Memory32Fixed (ReadWrite, 0x0C170000, 0x00001000) })
        }
        Device (URS0)
        {
            Name (_HID, "LAVD0002")
            Name (_UID, 0)
            Method (_STA, 0, NotSerialized) { Return (0x0F) }
            Name (_CRS, ResourceTemplate () { Memory32Fixed (ReadWrite, 0x0A800000, 0x000FFFFF) })
        }
    }
}
