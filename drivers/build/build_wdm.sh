#!/bin/bash
# Build an ARM64 Windows kernel driver (sdport miniport) with clang-cl + lld-link in WSL,
# using the official Microsoft WDK/SDK NuGet packages unpacked in /root/lav/wdk.
#   usage: build.sh <src-dir> <out-name>
set -e
SRC="$1"; NAME="$2"; shift 2
OUT="$(dirname "$0")/out"; mkdir -p "$OUT"
W=/root/lav/wdk
WDK=$W/microsoft.windows.wdk.arm64/c
SDK=$W/microsoft.windows.sdk.cpp/c
SDKA=$W/microsoft.windows.sdk.cpp.arm64/c
VER=10.0.28000.0
KM_INC=$WDK/Include/$VER/km
CRT_INC=$WDK/Include/$VER/km/crt
SH_INC=$(find $W -type d -path "*Include/$VER/shared" | head -1)
KM_LIB=$WDK/Lib/$VER/km/ARM64

CFLAGS=(--target=aarch64-pc-windows-msvc /c /nologo /W3 /O2 /GS- /Gy /Zl /kernel
  /D_ARM64_ /DARM64 /D_WIN64 /D_KERNEL_MODE /DNTDDI_VERSION=0x0A000007 /D_WIN32_WINNT=0x0A00
  /DWINVER=0x0A00 /DWINNT=1 /DPOOL_NX_OPTIN=1 /DPOOL_ZERO_DOWN_LEVEL_SUPPORT=1 /DNDEBUG
  -Wno-microsoft-anon-tag -Wno-pragma-pack -Wno-ignored-pragma-intrinsic -Wno-unknown-pragmas
  -Wno-ignored-attributes -Wno-unused-value -Wno-microsoft-enum-forward-reference
  -fms-compatibility -fms-extensions -Wno-visibility -Wno-unused-but-set-variable -Wno-uninitialized
  "/I$KM_INC" "/I$CRT_INC" "/I$SH_INC" "/I$SRC")

rm -f "$OUT"/*.obj
for c in "$SRC"/*.c; do
  clang-cl "${CFLAGS[@]}" "/Fo$OUT/$(basename "${c%.c}").obj" "$c"
done
lld-link /nologo /DRIVER /SUBSYSTEM:NATIVE /MACHINE:ARM64 /NODEFAULTLIB /ENTRY:DriverEntry \
  /RELEASE /OPT:REF /OPT:ICF /INTEGRITYCHECK:NO /TSAWARE:NO /MERGE:_TEXT=.text /MERGE:.impcall=.rdata /MERGE:PAGE=.text /MERGE:INIT=.text \
  "/OUT:$OUT/$NAME.sys" "/MAP:$OUT/$NAME.map" "$OUT"/*.obj \
  "$KM_LIB/ntoskrnl.lib" "$KM_LIB/hal.lib" "$@"
ls -la "$OUT/$NAME.sys"
