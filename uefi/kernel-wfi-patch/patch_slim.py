g = open("gen_table.py").read()
start = g.index("tab += [(WAIT,")
end = g.index("tab += [(POOL + 4*i, 0, n) for i, n in enumerate(ipi)]")
g = g[:start] + '''tab += [(0x9b4f30,  0x97E72074, b_rel(0x9b4f30, ts["t_hsnp"], link=True)),         # maps the FB, band 0
        (0x26e7fc,  0xD518CBA8, b_rel(0x26e7fc, js["t_sgi"], link=True)),          # broadcast SGI -> targeted
        (0x296dd4,  0xD538CC08, b_rel(0x296dd4, js["t_ack"], link=True))]          # IRQ trace on the 2nd CPU
''' + g[end:]
open("gen_table.py", "w").write(g)
s = open("instr.S").read()
a = s.index("        .global t_smc")
b = s.index("        .global paint")
s = s[:a] + s[b:]
open("instr.S", "w").write(s)
i2 = open("instr2.S").read()
a = i2.index("// LavIPI trace:")
b = i2.index("// LavAck trace:")
i2 = i2[:a] + i2[b:]
open("instr2.S", "w").write(i2)
print("slimmed")
