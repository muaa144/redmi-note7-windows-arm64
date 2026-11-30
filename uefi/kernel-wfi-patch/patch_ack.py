s = open("instr2.S").read()
old = """        mrs   x9, MPIDR_EL1
        ands  x9, x9, #0xff
        mov   x1, #6
        ldr   w2, =0xFF0060FF
        b.eq  1f
        mov   x1, #7
        ldr   w2, =0xFF00FF00
1:      bl    paint
        ldp   x11, x30, [sp, #0x20]"""
new = """        mrs   x9, MPIDR_EL1
        ands  x9, x9, #0xff
        b.eq  1f                        // boot CPU: nothing (v4)
        mov   x1, #7
        ldr   w2, =0xFF00FF00
        bl    paint
1:      ldp   x11, x30, [sp, #0x20]"""
assert old in s
s = s.replace(old, new)
s += """
// LavAck trace: "bl t_ack" replaces "mrs x8, ICC_IAR1_EL1" in KiInterruptException (GICv3 fast
// path, taken for EVERY interrupt). On a secondary CPU: band 6 yellow = it took a PPI/SPI (e.g.
// its own timer tick), band 7 green = it took an SGI (IPI). x8 = IAR as before; everything else
// preserved (x30 is scratch at this point of the exception handler but is restored anyway).
        .global t_ack
t_ack:
        mrs   x8, ICC_IAR1_EL1
        stp   x1, x2, [sp, #-0x40]!
        stp   x9, x10, [sp, #0x10]
        stp   x11, x12, [sp, #0x20]
        str   x30, [sp, #0x30]
        mrs   x9, MPIDR_EL1
        ands  x9, x9, #0xff
        b.eq  2f
        and   w12, w8, #0xffffff
        mov   x1, #6
        ldr   w2, =0xFFFFFF00
        cmp   w12, #16
        b.hs  1f
        mov   x1, #7
        ldr   w2, =0xFF00FF00
1:      bl    paint
2:      ldr   x30, [sp, #0x30]
        ldp   x11, x12, [sp, #0x20]
        ldp   x9, x10, [sp, #0x10]
        ldp   x1, x2, [sp], #0x40
        ret
        .ltorg
"""
open("instr2.S", "w").write(s)
g = open("gen_table.py").read()
g = g.replace("""        (0x3814ec,  0xD503201F, b_rel(0x3814ec, js["t_idle"]))]""",
"""        (0x3814ec,  0xD503201F, b_rel(0x3814ec, js["t_idle"])),
        (0x296dd4,  0xD538CC08, b_rel(0x296dd4, js["t_ack"], link=True))]          # KiInterruptException IAR read""")
open("gen_table.py", "w").write(g)
print("ok", g.count("t_ack"))
