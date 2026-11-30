cd "/mnt/c/lavender-rn7/windows/kep_wfi"
python3 patch_instr.py
python3 gen_table.py | grep -E "entries|LavTrace|0x9b4f30|0x37d2c8"
bash run_test.sh
# disassemble the linked trace code for review
clang --target=aarch64-linux-gnu -c instr.S -o /tmp/i.o && ld.lld -o /tmp/i.elf -Ttext=0x140552e40 -e t_hsnp --defsym=MmMapIoSpaceEx=0x140303850 --defsym=HalStartNextProcessor=0x14037d100 --defsym=_guard_dispatch_icall=0x14020c880 --defsym=G=0x141005400 -z norelro --no-rosegment /tmp/i.o && llvm-objdump -d --no-show-raw-insn /tmp/i.elf | grep -E "bl\s|adrp|ldr\s+x9, \[x9|str\s+x0, \[x9" 
