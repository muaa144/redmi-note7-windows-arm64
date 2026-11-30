#!/bin/bash
# Test-sign lavtouch.sys with the project test cert and assemble package_lavtouch/.
set -e
D="$(cd "$(dirname "$0")" && pwd)"
K="$D/testcert"; P="$D/package_lavtouch"
mkdir -p "$P"; rm -f "$P/lavtouch.sys"
osslsigncode sign -pkcs12 "$K/lav_test.pfx" -pass lav -h sha256 -n "LavTouch" \
  -in "$D/out/lavtouch/lavtouch.sys" -out "$P/lavtouch.sys" >/dev/null
cp "$D/src/lavtouch/lavtouch.inf" "$P/"
sed -i 's/\r$//; s/$/\r/' "$P/lavtouch.inf"
ls -la "$P"
