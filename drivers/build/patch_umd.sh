#!/bin/bash
# Byte-patch a copy of a Qualcomm user-mode driver for a test on the phone.
#   patch_umd.sh <dll name> <out tag> <file offset hex>:<old hex>:<new hex> [...]
# Source = the unmodified file of driver/package_gpu/lavqcdx; result = driver/out/umd_<tag>/<dll name>.
# Every old byte string is checked; the PE checksum is not touched (user-mode DLL, not enforced).
set -e
P="/mnt/c/lavender-rn7"
N="$1"; TAG="$2"; shift 2
mkdir -p "$P/driver/out/umd_$TAG"
python3 -I - "$P/driver/package_gpu/lavqcdx/$N" "$P/driver/out/umd_$TAG/$N" "$@" <<'EOF'
import sys, hashlib
src, dst, pats = sys.argv[1], sys.argv[2], sys.argv[3:]
d = bytearray(open(src, 'rb').read())
print('source sha256', hashlib.sha256(d).hexdigest()[:16], len(d), 'bytes')
for p in pats:
    off, old, new = p.split(':'); off = int(off, 16); old = bytes.fromhex(old); new = bytes.fromhex(new)
    assert len(old) == len(new), p
    cur = bytes(d[off:off + len(old)])
    assert cur == old, 'at 0x%x expected %s, file has %s' % (off, old.hex(), cur.hex())
    d[off:off + len(new)] = new
    print('patched 0x%x: %s -> %s' % (off, old.hex(), new.hex()))
open(dst, 'wb').write(d)
print('written', dst, hashlib.sha256(d).hexdigest()[:16])
EOF
