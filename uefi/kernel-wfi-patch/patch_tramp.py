s = open("gen_table.py").read()
start = s.index("tramp = asm([")
end = s.index("tab = [(STUB")
new = '''KEBUGCHECKEX = 0x3c5700
MMGETVIRT = 0x4ad810
CODEPHYS = 0xf46f40      # HalpInterruptGlobalStartupCodePhysical
def adrp(pc, target, rd):
    imm = ((target & ~0xfff) - (pc & ~0xfff)) >> 12
    return 0x90000000 | ((imm & 3) << 29) | (((imm >> 2) & 0x7FFFF) << 5) | rd
tramp = asm(["mrs x11, CNTVCT_EL0",
             "sub x11, x11, x10",
             "movz x12, #0xE800",
             "movk x12, #0x036E, lsl #16",   # 0x036EE800 = 57.6M ticks = 3 s at 19.2 MHz
             "cmp x11, x12",
             "b.hs 1f",
             "dmb ishst",                    # original instruction
             "ret",
             "1: nop",                       # adrp x0, HalpInterruptGlobalStartupCodePhysical
             "ldr x0, [x0, #0xF40]",
             "mov x9, #0xfff",
             "bic x20, x0, x9",              # startup page physical
             "mov x0, x20",
             "nop",                          # bl MmGetVirtualForPhysical
             "mov x1, #0",
             "mov x2, #0",
             "cbz x0, 2f",
             "add x9, x0, #0xF00",
             "dc civac, x9",
             "dsb sy",
             "ldr x1, [x0, #0xF00]",         # x0 as delivered to the AP
             "ldr x2, [x0, #0xF08]",         # DAIF as delivered to the AP
             "2: mov x3, x20",
             "ldr x8, [x24]",
             "ldr x4, [x8, #0x88]",          # AP start flag (still set)
             "movz w0, #0x5641",
             "movk w0, #0x4C41, lsl #16",    # bugcheck code 0x4C415641 'LAVA'
             "nop",                          # bl KeBugCheckEx
             "b ."])
tramp[8] = adrp(TRAMP + 4 * 8, CODEPHYS, 0)
tramp[13] = b_rel(TRAMP + 4 * 13, MMGETVIRT, link=True)
tramp[27] = b_rel(TRAMP + 4 * 27, KEBUGCHECKEX, link=True)
'''
s = s[:start] + new + s[end:]
open("gen_table.py", "w").write(s)
print("gen_table.py updated")
