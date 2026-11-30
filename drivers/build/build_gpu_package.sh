#!/bin/bash
# Stage-1 GPU packages: patched + test-signed qcdxkm8998.sys (kmdpatch + renderonly sets) and
# qcsmmu8998.sys, unmodified user-mode drivers, LavPil -> driver/package_gpu.
# Run: MSYS_NO_PATHCONV=1 wsl -d Ubuntu-24.04 -u root -- bash "/mnt/c/.../driver/build_gpu_package.sh"
set -e
P="/mnt/c/lavender-rn7"; G="$P/ref/gpu_donor"
export OUT=/root/lav/gpu2/install/pkg WITH_WOW=1 WITH_ARM32=0
export KMD_PATCHES="$G/work2/kmdpatch/patches.json:$G/work2/renderonly/patches.json"
# K1+K2 (private data +0x9c = 1, see specs2/umd_open.md): without them every Qualcomm UMD refuses the adapter.
# The reviewed list wins when the reviewer wrote one.
UMD_FIX="$G/work3/umd/patches.json"; [ -f "$G/work3/umd/patches.reviewed.json" ] && UMD_FIX="$G/work3/umd/patches.reviewed.json"
[ -f "$UMD_FIX" ] && export KMD_PATCHES="$KMD_PATCHES:$UMD_FIX"
# D1 (DxgkDdiCreateAllocation: no display-MMU path for D3D12 allocations, see specs2/d3d12_open.md)
D3D12_FIX="$G/work4/d3d12/patches.json"; [ -f "$G/work4/d3d12/patches.reviewed.json" ] && D3D12_FIX="$G/work4/d3d12/patches.reviewed.json"
[ -f "$D3D12_FIX" ] && export KMD_PATCHES="$KMD_PATCHES:$D3D12_FIX"
export SMMU_PATCHES="$G/work2/smmu/patches.json"
# dxgkrnl (DpiFdoValidateKmdAndPnpVersionMatch) starts a display miniport only when its FILE version equals the
# INF DriverVer, so both carry the same fixed build number (the package on the phone has 1747; raise both together).
QCDX_BUILD="${QCDX_BUILD:-1747}"
export DRIVERVER_QCDX="$(date +%m/%d/%Y),22.18.1078.$QCDX_BUILD"
export LAVPIL_SYS="$P/driver/package_lavpil/lavpil.sys" LAVPIL_INF="$P/driver/package_lavpil/lavpil.inf"
bash "$G/work2/install/package_gpu.sh"
# UMD patches (RB_CCU_CNTL fix for D3D12, one instruction per file; list: work6/draw/patches_umd.json, ids U1_*).
# Applied to the COPIES in $OUT/lavqcdx (donor files are never touched), old bytes checked, SKIP_IDS honoured.
# Done before the copy to driver/package_gpu, i.e. before any catalog/hash taken from the final package.
UMD_PATCHES="${UMD_PATCHES:-$G/work6/draw/patches_umd.json}"
if [ -f "$UMD_PATCHES" ]; then
  echo "== UMD patches ($UMD_PATCHES; SKIP_IDS=${SKIP_IDS:-})"
  rm -rf "$OUT/.umdwork"
  python3 -I "$G/work2/install/tools/apply_patches.py" --src "$OUT/lavqcdx" --out "$OUT/.umdwork" --skip "${SKIP_IDS:-}" "$UMD_PATCHES" | tee -a "$OUT/MANIFEST.txt"
  [ "${PIPESTATUS[0]}" = 0 ] || { echo "BUILD ERROR: UMD patching failed (old bytes differ or bad list), see lines above"; exit 1; }
  if ls "$OUT/.umdwork"/* >/dev/null 2>&1; then
    cp "$OUT/.umdwork"/* "$OUT/lavqcdx/"
    (cd "$OUT/lavqcdx" && for f in $(ls "$OUT/.umdwork"); do sha256sum "$f"; done) | sed 's/^/UMD patched, sha256 /' | tee -a "$OUT/MANIFEST.txt"
  fi
  rm -rf "$OUT/.umdwork"
fi
rm -rf "$P/driver/package_gpu"; mkdir -p "$P/driver/package_gpu"
cp -r "$OUT"/lavqcdx "$OUT"/lavqcsmmu "$OUT"/lavpil "$OUT"/*.reg "$OUT"/MANIFEST.txt "$P/driver/package_gpu/" 2>/dev/null || true
bash "$P/driver/fix_qcdx_version.sh" "$QCDX_BUILD"
grep -n "^DriverVer" "$P/driver/package_gpu/lavqcdx/lavqcdx8998.inf"
du -sh "$P/driver/package_gpu"; ls "$P/driver/package_gpu" "$P/driver/package_gpu/lavqcsmmu" "$P/driver/package_gpu/lavpil"
