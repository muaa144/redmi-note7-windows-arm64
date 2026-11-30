#!/bin/bash
# Test-sign lavsdhc.sys with a self-made code-signing cert and assemble the driver package.
set -e
D="$(cd "$(dirname "$0")" && pwd)"
K="$D/testcert"; P="$D/package"
mkdir -p "$K" "$P"
if [ ! -f "$K/lav_test.pfx" ]; then
  openssl req -x509 -newkey rsa:2048 -sha256 -days 3650 -nodes \
    -keyout "$K/lav_test.key" -out "$K/lav_test.crt" \
    -subj "/CN=project lavender rn7 TEST/O=LavenderOS" \
    -addext "extendedKeyUsage=codeSigning" -addext "keyUsage=digitalSignature" 2>/dev/null
  openssl pkcs12 -export -inkey "$K/lav_test.key" -in "$K/lav_test.crt" -out "$K/lav_test.pfx" -passout pass:lav 2>/dev/null
fi
rm -f "$P/lavsdhc.sys"
osslsigncode sign -pkcs12 "$K/lav_test.pfx" -pass lav -h sha256 -n "LavSDHC" \
  -in "$D/out/lavsdhc.sys" -out "$P/lavsdhc.sys" >/dev/null
cp "$D/src/lavsdhc/lavsdhc.inf" "$P/"
sed -i 's/\r$//; s/$/\r/' "$P/lavsdhc.inf"
osslsigncode verify -in "$P/lavsdhc.sys" 2>&1 | grep -E "Signer|Subject:|Message digest|Signature verification" | head -4
ls -la "$P"
