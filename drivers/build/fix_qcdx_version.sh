#!/bin/bash
# dxgkrnl (DpiFdoValidateKmdAndPnpVersionMatch) refuses a display driver whose kernel driver FILE version
# differs from the PnP driver version (INF DriverVer). The package installed on the phone carries
# DriverVer 22.18.1078.<N>; this sets the file version of the patched qcdxkm8998.sys to the same number
# and re-signs it.   usage: fix_qcdx_version.sh <N>   -> driver/package_gpu/lavqcdx/qcdxkm8998.sys
set -e
N="${1:?build number (4th part of the installed DriverVer)}"
P="/mnt/c/lavender-rn7"
F="$P/driver/package_gpu/lavqcdx/qcdxkm8998.sys"
T=/root/lav/gpu3/qcdxver; mkdir -p $T; rm -f $T/nosig.sys $T/signed.sys     # osslsigncode refuses to overwrite its output
osslsigncode remove-signature -in "$F" -out $T/nosig.sys >/dev/null
python3 - "$T/nosig.sys" "$N" <<'EOF'
import struct, sys
p, n = sys.argv[1], int(sys.argv[2])
d = bytearray(open(p, 'rb').read())
i = d.find(struct.pack('<I', 0xFEEF04BD))
assert i > 0 and d.find(struct.pack('<I', 0xFEEF04BD), i + 4) < 0, 'VS_FIXEDFILEINFO not unique'
ms, ls = struct.unpack_from('<II', d, i + 8)
print('file version was %d.%d.%d.%d' % (ms >> 16, ms & 0xffff, ls >> 16, ls & 0xffff))
struct.pack_into('<I', d, i + 12, (ls & 0xffff0000) | n)
ls = struct.unpack_from('<I', d, i + 12)[0]
print('file version now %d.%d.%d.%d' % (ms >> 16, ms & 0xffff, ls >> 16, ls & 0xffff))
open(p, 'wb').write(d)
EOF
osslsigncode sign -pkcs12 "$P/driver/testcert/lav_test.pfx" -pass lav -h sha256 -n "qcdxkm8998 (lavender)" -in $T/nosig.sys -out $T/signed.sys >/dev/null
python3 -I "$P/ref/gpu_donor/work2/install/tools/pe_check.py" --fix $T/signed.sys
osslsigncode verify -in $T/signed.sys 2>&1 | grep -E "Signature verification" | head -1
cp $T/signed.sys "$F"; ls -l "$F" | awk '{print $5, $NF}'
