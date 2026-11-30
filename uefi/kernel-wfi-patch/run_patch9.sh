cd "/mnt/c/lavender-rn7/windows/kep_wfi"
python3 gen_table.py | grep -E "LavIPI|LavTrace|entries|^  0x"
bash run_test.sh
python3 -c "import os; print('shellcode start (must be >= 0x338):', hex(0x1090 - 208 - os.path.getsize('blob.bin')))"
grep -n "global" instr.S instr2.S
