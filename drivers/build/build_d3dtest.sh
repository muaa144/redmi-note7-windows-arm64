#!/bin/bash
# Build the ARM64 user-mode test programs of driver/src/d3dtest (no CRT, no SDK headers) -> driver/out/<name>.exe
#   build_d3dtest.sh [name ...]      default: every .c in the directory (d3dtest, d3dup, ...)
set -e
P="/mnt/c/lavender-rn7"; SDKA=/root/lav/wdk/microsoft.windows.sdk.cpp.arm64/c
O=/root/lav/d3dtest; mkdir -p $O "$P/driver/out"
L=$(dirname "$(find $SDKA -iname d3d11.lib | head -1)")
K="$L/$(ls $L | grep -i '^kernel32.lib$')"
[ $# -gt 0 ] || set -- $(cd "$P/driver/src/d3dtest" && ls *.c | sed 's/\.c$//')
for n in "$@"; do
  clang-cl --target=aarch64-pc-windows-msvc /c /nologo /W3 /O2 /GS- /Zl "/Fo$O/$n.obj" "$P/driver/src/d3dtest/$n.c"
  lld-link /nologo /SUBSYSTEM:WINDOWS /MACHINE:ARM64 /NODEFAULTLIB /ENTRY:Entry /OUT:$O/$n.exe $O/$n.obj \
    "$L/d3d11.lib" "$L/d3d12.lib" "$L/d3d9.lib" "$L/dxgi.lib" "$L/d2d1.lib" "$L/dwrite.lib" "$L/$(ls $L | grep -i "^user32.lib$")" "$L/$(ls $L | grep -i "^gdi32.lib$")" "$K"
  cp $O/$n.exe "$P/driver/out/$n.exe"; ls -l "$P/driver/out/$n.exe" | awk '{print $5, $NF}'
done
