# Build the fixed-RVA patch table for NTOSKRNL 10.0.19041 (TimeDateStamp 0xE40AD59B, the image
# installed on the phone). Every entry: (rva, expected_original_word, new_word). The blob verifies
# every expected word first and applies nothing if any differs.
import struct, subprocess, tempfile
def asm(lines):
    with tempfile.TemporaryDirectory() as t:
        open(f"{t}/a.s", "w").write(".text\n" + "\n".join(lines) + "\n")
        subprocess.check_call(["clang", "--target=aarch64-linux-gnu", "-c", f"{t}/a.s", "-o", f"{t}/a.o"])
        subprocess.check_call(["llvm-objcopy", "-O", "binary", "--only-section=.text", f"{t}/a.o", f"{t}/a.bin"])
        b = open(f"{t}/a.bin", "rb").read()
    return list(struct.unpack(f"<{len(b)//4}I", b))
def b_rel(frm, to, link=False):
    return (0x94000000 if link else 0x14000000) | (((to - frm) // 4) & 0x3FFFFFF)

KBASE = 0x140000000
STUB  = 0x2000e0          # HalpStartupStub (AP entry via PSCI CPU_ON)
WAIT  = 0x9b4f44          # KeStartAllProcessors: wait loop for the AP start flag
TRACE = 0x552db0          # zero slack after the end of .text (VS ends at 0x552da4), same RX page
SLACK_END = 0x553000
SYMS = {"MmMapIoSpaceEx": 0x303850, "HalStartNextProcessor": 0x37d100, "_guard_dispatch_icall": 0x20c880,
        "MmGetVirtualForPhysical": 0x4ad810, "KeBugCheckEx": 0x3c5700, "KiSystemStartup": 0x927880,
        "CodePhys": 0xf46f40,     # HalpInterruptGlobalStartupCodePhysical
        "G": 0x1005400}           # 8 bytes in the zero .data slack (VS ends at 0x1005318): framebuffer VA

# 1. AP entry: log x0 / DAIF, mask DAIF instead of hanging in "b ."
stub_old = [0xD53B4221, 0x37380041, 0x14000000, 0xD50341DF, 0x10FFFFE1, 0xD281FFE2, 0x8A220021, 0x91008002]
stub_new = asm(["mrs x3, DAIF", "msr DAIFSet, #0xf", "adr x1, .", "mov x2, #0xfff", "bic x1, x1, x2",
                "str x0, [x1, #0xF00]", "str x3, [x1, #0xF08]", "add x2, x0, #0x20"])

# 2. LavTrace code (instr.S) linked at TRACE
def link_trace():
    with tempfile.TemporaryDirectory() as t:
        subprocess.check_call(["clang", "--target=aarch64-linux-gnu", "-c", "instr.S", "-o", f"{t}/i.o"])
        cmd = ["ld.lld", "-o", f"{t}/i.elf", f"-Ttext=0x{KBASE + TRACE:x}", "-e", "t_hsnp",
               "-z", "norelro", "--no-rosegment", f"{t}/i.o"]
        cmd += [f"--defsym={k}=0x{KBASE + v:x}" for k, v in SYMS.items()]
        subprocess.check_call(cmd)
        subprocess.check_call(["llvm-objcopy", "-O", "binary", "--only-section=.text", f"{t}/i.elf", f"{t}/i.bin"])
        b = open(f"{t}/i.bin", "rb").read()
        syms = {}
        for l in subprocess.check_output(["llvm-nm", f"{t}/i.elf"], text=True).splitlines():
            p = l.split()
            if len(p) == 3: syms[p[2]] = int(p[0], 16) - KBASE
    return list(struct.unpack(f"<{len(b)//4}I", b)), syms
trace, ts = link_trace()
assert TRACE + 4 * len(trace) <= SLACK_END, f"trace too big: ends {TRACE + 4*len(trace):#x}"

# 3. LavIPI (instr2.S) linked into the zero slack of the non-paged POOLCODE section
POOL, POOL_END = 0x93f410, 0x940000      # POOLCODE VA 0x93f000, VS 0x404
def link_ipi():
    with tempfile.TemporaryDirectory() as t:
        subprocess.check_call(["clang", "--target=aarch64-linux-gnu", "-c", "instr2.S", "-o", f"{t}/j.o"])
        subprocess.check_call(["ld.lld", "-o", f"{t}/j.elf", f"-Ttext=0x{KBASE + POOL:x}", "-e", "t_sgi",
                               "-z", "norelro", "--no-rosegment", f"{t}/j.o",
                               f"--defsym=paint=0x{KBASE + ts['paint']:x}",
                               f"--defsym=KeNumberProcessors=0x{KBASE + 0x1007404:x}",
                               f"--defsym=G=0x{KBASE + SYMS['G']:x}",
                               f"--defsym=LOG=0x{KBASE + 0x1005410:x}"])     # 16 + 64*16 bytes, .data slack
        subprocess.check_call(["llvm-objcopy", "-O", "binary", "--only-section=.text", f"{t}/j.elf", f"{t}/j.bin"])
        b = open(f"{t}/j.bin", "rb").read()
        js = {}
        for l in subprocess.check_output(["llvm-nm", f"{t}/j.elf"], text=True).splitlines():
            p = l.split()
            if len(p) == 3: js[p[2]] = int(p[0], 16) - KBASE
    return list(struct.unpack(f"<{len(b)//4}I", b)), js
ipi, js = link_ipi()
assert POOL + 4 * len(ipi) <= POOL_END

KISS = SYMS["KiSystemStartup"]
tab  = [(STUB + 4*i, o, n) for i, (o, n) in enumerate(zip(stub_old, stub_new))]
tab += [(TRACE + 4*i, 0, n) for i, n in enumerate(trace)]
tab += [(0x9b4f30,  0x97E72074, b_rel(0x9b4f30, ts["t_hsnp"], link=True)),         # maps the FB, band 0
        (0x26e7fc,  0xD518CBA8, b_rel(0x26e7fc, js["t_sgi"], link=True)),          # broadcast SGI -> targeted
        # KeZeroPages: "at s1e1r, x20" -> "b <memset path>": never use AT + DC ZVA (the secondary CPU
        # stopped executing EL1 code inside the DC ZVA loop of MiZeroLargePageThread)
        (0x294748,  0xD5087814, b_rel(0x294748, 0x2947c4)),
        (0x296dd4,  0xD538CC08, b_rel(0x296dd4, js["t_log"], link=True))]          # CPU1 interrupt ring log
# t_ack (IRQ trace on the 2nd CPU) removed: it painted ~38000 uncached pixels inside EVERY interrupt
# on the secondary CPU, which made the 2-core system crawl (KD showed it still alive minutes later)
tab += [(POOL + 4*i, 0, n) for i, n in enumerate(ipi)]
print(f"LavIPI: {len(ipi)} words at {POOL:#x}")
print(f"LavTrace: {len(trace)} words at {TRACE:#x}..{TRACE + 4*len(trace):#x} (slack ends {SLACK_END:#x})")
print("symbols:", {k: hex(v) for k, v in ts.items() if k.startswith("t_")})
with open("lav_table.inc", "w") as f:
    f.write(f"// generated by gen_table.py: {len(tab)} entries (rva, expected, new)\n")
    for r, o, n in tab: f.write(f"    .word 0x{r:08X}, 0x{o:08X}, 0x{n:08X}\n")
with open("lav_table.h", "w") as f:
    f.write("static const unsigned int lav_table[][3] = {\n")
    for r, o, n in tab: f.write(f"  {{0x{r:08X}u, 0x{o:08X}u, 0x{n:08X}u}},\n")
    f.write("};\n")
print(f"{len(tab)} entries")
for r, o, n in tab:
    if not (TRACE <= r < SLACK_END): print(f"  {r:#08x}: {o:08X} -> {n:08X}")
