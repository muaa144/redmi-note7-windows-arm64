#!/bin/bash
# Display stage-1 TRIAL variant of the Adreno KMD: qcdxkm8998.sys as a full display driver (MDSS/DSI) on SDM660.
# Output ONLY: driver/out/qcdxkm8998_disp1.sys (+ .manifest.txt). driver/package_gpu is NOT touched (render-only
# package stays byte-identical). Spec: ref/gpu_donor/specs2/display_stage1.md, patch lists:
#   work2/kmdpatch/patches.json            P1alt P2b P2d P3a-c PEP_OPTIONAL P7a P7b (all 9, as render-only)
#   work3/umd/patches.json                 K1 K2 (only the qcdxkm8998.sys entries are taken, --file filter)
#   work2/renderonly/patches.json          ONLY RO-D3 (MPO off), RO-D4 (gamma caps 0), RO-E1/E2 (no brightness iface)
#   work7/display/patches_disp.json        DS1-DS8 (14-nm PHY map + table A), MR1 MR2 (MDP 3.2 -> 3.0)
#   work7/display/patches_disp1.json       PS1 PS1b (synthetic POST frame 0x9D400000), DSK1-DSK7 (keep DSI/PHY/PLL)
# NOT applied: RO-A1..A3, RO-B1..B4, RO-C1..C6, RO-D1/D2/D5, RO-F1 (render-only cuts), work4 D1 (display VA pool exists).
# File version = 22.18.1078.$QCDX_BUILD (same rule as fix_qcdx_version.sh: DriverVer of the installed INF).
# Run: MSYS_NO_PATHCONV=1 wsl -d Ubuntu-24.04 -u root -- bash "/mnt/c/lavender-rn7/driver/build_disp1.sh"
set -e
P="/mnt/c/lavender-rn7"; G="$P/ref/gpu_donor"
DQ="$G/novago/repo/drivers/qcdx8998.inf_arm64_1e5e1a0b4b1d523e"
W="$G/work2/install"; K="$P/driver/testcert"
QCDX_BUILD="${QCDX_BUILD:-1747}"
T=/root/lav/gpu7/disp1; rm -rf "$T"; mkdir -p "$T/p"
OUTF="$P/driver/out/qcdxkm8998_disp1.sys"; MAN="$P/driver/out/qcdxkm8998_disp1.manifest.txt"
LISTS=("$G/work2/kmdpatch/patches.json" "$G/work3/umd/patches.json" "$G/work2/renderonly/patches.json"
       "$G/work7/display/patches_disp.json" "$G/work7/display/patches_disp1.json")
SKIP="RO-A1,RO-A2,RO-A3,RO-B1,RO-B2,RO-B3,RO-B4,RO-C1,RO-C2,RO-C3,RO-C4,RO-C5,RO-C6,RO-D1,RO-D2,RO-D5,RO-F1${EXTRA_SKIP:+,$EXTRA_SKIP}"
{
echo "build_disp1.sh  $(date -Iseconds)"
echo "donor sha256 $(sha256sum "$DQ/qcdxkm8998.sys" | cut -d' ' -f1)"
echo "lists: ${LISTS[*]}"; echo "skip: $SKIP"
} > "$T/manifest.txt"
python3 -I "$W/tools/apply_patches.py" --src "$DQ" --out "$T/p" --file qcdxkm8998.sys --skip "$SKIP" "${LISTS[@]}" | tee -a "$T/manifest.txt"
[ "${PIPESTATUS[0]}" = 0 ] || { echo "BUILD ERROR: patching failed"; exit 1; }
# expected set: 9 kmdpatch + K1 K2 + 4 RO + 10 DS/MR + 9 disp1 = 34
N=$(grep -c '^OK\|^ok\|applied' "$T/manifest.txt" || true); echo "patch lines reported: $N" | tee -a "$T/manifest.txt"
# file version (same code as driver/fix_qcdx_version.sh), then sign once
python3 - "$T/p/qcdxkm8998.sys" "$QCDX_BUILD" <<'EOF' | tee -a "$T/manifest.txt"
import struct, sys
p, n = sys.argv[1], int(sys.argv[2])
d = bytearray(open(p, 'rb').read())
i = d.find(struct.pack('<I', 0xFEEF04BD))
assert i > 0 and d.find(struct.pack('<I', 0xFEEF04BD), i + 4) < 0, 'VS_FIXEDFILEINFO not unique'
ms, ls = struct.unpack_from('<II', d, i + 8)
struct.pack_into('<I', d, i + 12, (ls & 0xffff0000) | n)
ls2 = struct.unpack_from('<I', d, i + 12)[0]
print('file version %d.%d.%d.%d -> %d.%d.%d.%d' % (ms >> 16, ms & 0xffff, ls >> 16, ls & 0xffff, ms >> 16, ms & 0xffff, ls2 >> 16, ls2 & 0xffff))
open(p, 'wb').write(d)
EOF
osslsigncode remove-signature -in "$T/p/qcdxkm8998.sys" -out "$T/nosig.sys" >/dev/null 2>&1 || cp "$T/p/qcdxkm8998.sys" "$T/nosig.sys"
osslsigncode sign -pkcs12 "$K/lav_test.pfx" -pass lav -h sha256 -n "qcdxkm8998 (lavender, display trial disp1)" -in "$T/nosig.sys" -out "$T/signed.sys" >/dev/null
python3 -I "$W/tools/pe_check.py" --fix "$T/signed.sys" | tee -a "$T/manifest.txt"
osslsigncode verify -in "$T/signed.sys" 2>&1 | grep -E "Signature verification|Message digest|Calculated" | head -3 | tee -a "$T/manifest.txt" || true
mkdir -p "$P/driver/out"; cp "$T/signed.sys" "$OUTF"
echo "sha256 $(sha256sum "$OUTF" | cut -d' ' -f1)  $(stat -c %s "$OUTF") bytes  -> driver/out/qcdxkm8998_disp1.sys" | tee -a "$T/manifest.txt"
sed -e 's/\r$//' -e 's/$/\r/' "$T/manifest.txt" > "$MAN"
echo DONE
