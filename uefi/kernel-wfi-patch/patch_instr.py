s = open("gen_table.py").read()
anchor = "tab += [(TRAMP + 4*i, 0, n) for i, n in enumerate(tramp)]\n"
assert anchor in s
if "LavTrace" not in s:
    block = '''# --- LavTrace: on-screen bands around HalStartNextProcessor / PSCI CPU_ON (instr.S)
TRACE = 0x552e40
assert TRAMP + 4 * len(tramp) <= TRACE
def link_trace():
    with tempfile.TemporaryDirectory() as t:
        subprocess.check_call(["clang", "--target=aarch64-linux-gnu", "-c", "instr.S", "-o", f"{t}/i.o"])
        subprocess.check_call(["ld.lld", "-o", f"{t}/i.elf", f"-Ttext=0x{0x140000000 + TRACE:x}", "-e", "t_hsnp",
                               "--defsym=MmMapIoSpaceEx=0x140303850", "--defsym=HalStartNextProcessor=0x14037d100",
                               "--defsym=_guard_dispatch_icall=0x14020c880", "--defsym=G=0x141005400",
                               "-z", "norelro", "--no-rosegment", f"{t}/i.o"])
        subprocess.check_call(["llvm-objcopy", "-O", "binary", "--only-section=.text", f"{t}/i.elf", f"{t}/i.bin"])
        b = open(f"{t}/i.bin", "rb").read()
        syms = {}
        for l in subprocess.check_output(["llvm-nm", f"{t}/i.elf"], text=True).splitlines():
            p = l.split()
            if len(p) == 3: syms[p[2]] = int(p[0], 16) - 0x140000000
    return list(struct.unpack(f"<{len(b)//4}I", b)), syms
trace, tsym = link_trace()
assert tsym["t_hsnp"] == TRACE and TRACE + 4 * len(trace) <= 0x553000, (hex(TRACE + 4 * len(trace)))
tab += [(TRACE + 4*i, 0, n) for i, n in enumerate(trace)]
tab += [(0x9b4f30, 0x97E72074, b_rel(0x9b4f30, tsym["t_hsnp"], link=True)),   # KeStartAllProcessors
        (0x37d2c8, 0x97FA3D6E, b_rel(0x37d2c8, tsym["t_smc"], link=True))]    # PsciCpuOn
print(f"LavTrace: {len(trace)} words at {TRACE:#x}..{TRACE + 4*len(trace):#x}, t_smc at {tsym['t_smc']:#x}")
'''
    s = s.replace(anchor, anchor + block)
    open("gen_table.py", "w").write(s)
print("gen_table.py has LavTrace")
