cd "/mnt/c/lavender-rn7/windows/kep_wfi"
python3 patch_tramp.py
python3 gen_table.py | tail -30
bash run_test.sh
