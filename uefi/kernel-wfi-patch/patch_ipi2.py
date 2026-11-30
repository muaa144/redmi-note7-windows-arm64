s = open("gen_table.py").read()
s = s.replace('''                               f"--defsym=KeNumberProcessors=0x{KBASE + 0x1007404:x}"])''',
'''                               f"--defsym=KeNumberProcessors=0x{KBASE + 0x1007404:x}",
                               f"--defsym=KiIpiServiceRoutine=0x{KBASE + 0x2a6440:x}"])''')
s = s.replace('''        b = open(f"{t}/j.bin", "rb").read()
    return list(struct.unpack(f"<{len(b)//4}I", b))
ipi = link_ipi()''', '''        b = open(f"{t}/j.bin", "rb").read()
        js = {}
        for l in subprocess.check_output(["llvm-nm", f"{t}/j.elf"], text=True).splitlines():
            p = l.split()
            if len(p) == 3: js[p[2]] = int(p[0], 16) - KBASE
    return list(struct.unpack(f"<{len(b)//4}I", b)), js
ipi, js = link_ipi()''')
s = s.replace('''        (0x26e7fc,  0xD518CBA8, b_rel(0x26e7fc, POOL, link=True))]                 # broadcast SGI -> t_sgi''',
'''        (0x26e7fc,  0xD518CBA8, b_rel(0x26e7fc, js["t_sgi"], link=True)),          # broadcast SGI -> t_sgi
        (0x2a6440,  0xA9BC53F3, b_rel(0x2a6440, js["t_ipi"]))]                     # KiIpiServiceRoutine entry''')
open("gen_table.py", "w").write(s)
print("ok", s.count("t_ipi"))
