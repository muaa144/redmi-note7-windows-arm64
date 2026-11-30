cd "/mnt/c/lavender-rn7/windows/kep_wfi"
python3 patch_idle.py
python3 gen_table.py | grep -E "LavIPI|LavTrace|entries|0x3814ec"
bash run_test.sh
