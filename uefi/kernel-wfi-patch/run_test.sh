set -e
cd "/mnt/c/lavender-rn7/windows/kep_wfi"
python3 gen_table.py > /dev/null
aarch64-linux-gnu-gcc -O1 -static -o /tmp/wfitest test.c testblob.S
echo "== real kernel";            qemu-aarch64 /tmp/wfitest /root/lav/ntos/ntoskrnl.exe 0
echo "== other build (mismatch)"; qemu-aarch64 /tmp/wfitest /root/lav/ntos/ntoskrnl.exe 1
clang --target=aarch64-linux-gnu -c blob.S -o /tmp/blob.o
llvm-objcopy -O binary --only-section=.text /tmp/blob.o blob.bin
echo "blob size: $(stat -c %s blob.bin) bytes"
