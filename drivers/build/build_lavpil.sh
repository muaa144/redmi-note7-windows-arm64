#!/bin/bash
# Build (in a WSL scratch dir), test-sign and package LavPil -> driver/package_lavpil.
# Run: MSYS_NO_PATHCONV=1 wsl -d Ubuntu-24.04 -u root -- bash "/mnt/c/.../driver/build_lavpil.sh"
set -e
D="$(cd "$(dirname "$0")" && pwd)"
K="$D/testcert"; P="$D/package_lavpil"
bash "$D/../ref/gpu_donor/work3/lavpil_build.sh" | tail -6
B=/root/lav/gpu3/lavpil_build_base
mkdir -p "$P"; rm -f "$P/lavpil.sys"
osslsigncode sign -pkcs12 "$K/lav_test.pfx" -pass lav -h sha256 -n "LavPil" \
  -in "$B/lavpil.sys" -out "$P/lavpil.sys" >/dev/null
cp "$D/src/lavpil/lavpil.inf" "$P/"; cp "$B/lavpil.map" "$P/"
sed -i 's/\r$//; s/$/\r/' "$P/lavpil.inf"
osslsigncode verify -in "$P/lavpil.sys" 2>&1 | grep -E "Subject:|Signature verification" | head -3
ls -la "$P" | awk 'NR>1{print $5, $NF}'
