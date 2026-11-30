cd "/mnt/c/lavender-rn7/windows/kep_wfi"
python3 patch_ipi2.py
python3 gen_table.py | grep -E "LavIPI|LavTrace|entries|0x2a6440|0x26e7fc"
bash run_test.sh
