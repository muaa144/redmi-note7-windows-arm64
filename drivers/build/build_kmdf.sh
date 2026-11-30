#!/bin/bash
# Build an ARM64 KMDF (1.21) kernel driver with clang-cl + lld-link in WSL against the WDK NuGet.
#   usage: build_kmdf.sh <src-dir> <out-name> [extra libs...]
set -e
SRC="$1"; NAME="$2"; shift 2
D="$(cd "$(dirname "$0")" && pwd)"
OUT="$D/out/$NAME"; mkdir -p "$OUT"
W=/root/lav/wdk
WDK=$W/microsoft.windows.wdk.arm64/c
SDK=$W/microsoft.windows.sdk.cpp/c
VER=10.0.28000.0
KM_INC=$WDK/Include/$VER/km
CRT_INC=$WDK/Include/$VER/km/crt
SH_INC=$(find $W -type d -path "*Include/$VER/shared" | head -1)
KMDF_INC=/root/lav/wdfinc121     # case-fixed copy of Include/wdf/kmdf/1.21
KM_LIB=$WDK/Lib/$VER/km/ARM64
KMDF_LIB=$WDK/Lib/wdf/kmdf/ARM64/1.21

CFLAGS=(--target=aarch64-pc-windows-msvc /c /nologo /W3 /O2 /GS- /Gy /Zl /kernel
  /D_ARM64_ /DARM64 /D_WIN64 /D_KERNEL_MODE /DNTDDI_VERSION=0x0A000007 /D_WIN32_WINNT=0x0A00
  /DWINVER=0x0A00 /DWINNT=1 /DPOOL_NX_OPTIN=1 /DNDEBUG
  /DKMDF_VERSION_MAJOR=1 /DKMDF_VERSION_MINOR=21
  -Wno-microsoft-anon-tag -Wno-pragma-pack -Wno-ignored-pragma-intrinsic -Wno-unknown-pragmas
  -Wno-ignored-attributes -Wno-unused-value -Wno-microsoft-enum-forward-reference
  -fms-compatibility -fms-extensions -Wno-visibility -Wno-unused-but-set-variable -Wno-uninitialized
  "/I$KM_INC" "/I$CRT_INC" "/I$SH_INC" "/I$KMDF_INC" "/I$SRC")

rm -f "$OUT"/*.obj
for c in "$SRC"/*.c; do
  clang-cl "${CFLAGS[@]}" "/Fo$OUT/$(basename "${c%.c}").obj" "$c"
done
lld-link /nologo /DRIVER /SUBSYSTEM:NATIVE /MACHINE:ARM64 /NODEFAULTLIB /ENTRY:FxDriverEntry \
  /RELEASE /OPT:REF /OPT:ICF /INTEGRITYCHECK:NO /TSAWARE:NO /MERGE:_TEXT=.text /MERGE:.impcall=.rdata /MERGE:PAGE=.text /MERGE:INIT=.text \
  "/OUT:$OUT/$NAME.sys" "/MAP:$OUT/$NAME.map" "$OUT"/*.obj \
  "$KMDF_LIB/wdfdriverentry.lib" "$KMDF_LIB/wdfldr.lib" \
  "$KM_LIB/ntoskrnl.lib" "$KM_LIB/hal.lib" "$@"
ls -la "$OUT/$NAME.sys"
llvm-readobj --coff-imports "$OUT/$NAME.sys" | grep -E "Name:" | sort -u
