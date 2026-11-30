s = open("gen_table.py").read()
s = s.replace('''                               f"--defsym=KiIpiServiceRoutine=0x{KBASE + 0x2a6440:x}"])''',
'''                               f"--defsym=KiIpiServiceRoutine=0x{KBASE + 0x2a6440:x}",
                               f"--defsym=G=0x{KBASE + SYMS['G']:x}",
                               f"--defsym=KiIdleLoopAfterWfi=0x{KBASE + 0x3814f0:x}"])''')
s = s.replace('''        (0x2a6440,  0xA9BC53F3, b_rel(0x2a6440, js["t_ipi"]))]''',
'''        (0x2a6440,  0xA9BC53F3, b_rel(0x2a6440, js["t_ipi"])),
        (0x3814ec,  0xD503201F, b_rel(0x3814ec, js["t_idle"]))]                    # KiIdleLoop wfi (nop by then)''')
open("gen_table.py", "w").write(s)
t = open("test.c").read()
t = t.replace("if (mode == 0) for (int k = 0; k < ntab; k++) if (lav_table[k][0] == o && lav_table[k][1] == a && lav_table[k][2] == b) ok = 1;",
 "if (mode == 0) for (int k = 0; k < ntab; k++) if (lav_table[k][0] == o && (lav_table[k][1] == a || (a == 0xD503207F && lav_table[k][1] == 0xD503201F)) && lav_table[k][2] == b) ok = 1;")
open("test.c", "w").write(t)
print("gen:", s.count("t_idle"), "test:", t.count("0xD503207F && lav_table"))
