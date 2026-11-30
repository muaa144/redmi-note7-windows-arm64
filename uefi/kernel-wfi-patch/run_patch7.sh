cd "/mnt/c/lavender-rn7/windows/kep_wfi"
python3 patch_ack.py
python3 gen_table.py | grep -E "LavIPI|entries|0x296dd4"
bash run_test.sh
python3 - <<'PY'
print("shellcode start (must be >= 0x338):", hex(0x1090 - 208 - __import__('os').path.getsize('blob.bin')))
PY
