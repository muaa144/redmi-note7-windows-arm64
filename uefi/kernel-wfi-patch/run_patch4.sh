cd "/mnt/c/lavender-rn7/windows/kep_wfi"
python3 gen_table.py | grep -v "^  0x2000"
bash run_test.sh
clang --target=aarch64-linux-gnu -c instr2.S -o /tmp/j.o && ld.lld -o /tmp/j.elf -Ttext=0x14093f410 -e t_sgi -z norelro --no-rosegment /tmp/j.o --defsym=paint=0x140552f78 --defsym=KeNumberProcessors=0x141007404 2>/dev/null; llvm-objdump -d --no-show-raw-insn /tmp/j.elf | grep -E "adrp|ldrb|bl\s"
