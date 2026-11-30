#!/bin/bash
# Build the x64 flavour of a d3dtest program for running ON THIS PC (checks vtable slots / API use before the phone builds)
#   build_d3dtest_x64.sh [name ...]      default: d3dtext        -> driver/out/<name>_x64.exe
# Import libraries: generated with llvm-dlltool from the x86 .def files in driver/x86lib (the @N decoration stripped) into /root/lav/x64lib.
set -e
P="/mnt/c/lavender-rn7"; L=/root/lav/x64lib
O=/root/lav/d3dtest_x64; mkdir -p $O $L "$P/driver/out"
for n in kernel32 user32 d3d9 dxgi d3d11 d3d12 d2d1 dwrite; do
  tr -d '\r' < "$P/driver/x86lib/$n.def" | sed 's/@[0-9]*$//' > $L/$n.def
  llvm-dlltool -m i386:x86-64 -d $L/$n.def -l $L/$n.lib
done
[ $# -gt 0 ] || set -- d3dtext
clang-cl --target=x86_64-pc-windows-msvc /c /nologo /O2 /GS- /Zl "/Fo$O/fltused.obj" "$P/driver/x86lib/fltused.c"
for n in "$@"; do
  clang-cl --target=x86_64-pc-windows-msvc /clang:-fno-builtin /c /nologo /W3 /O2 /GS- /Zl "/Fo$O/$n.obj" "$P/driver/src/d3dtest/$n.c"
  lld-link /nologo /SUBSYSTEM:WINDOWS /MACHINE:X64 /NODEFAULTLIB /ENTRY:Entry /OUT:$O/${n}_x64.exe $O/$n.obj $O/fltused.obj \
    "$L/d3d11.lib" "$L/d3d12.lib" "$L/d3d9.lib" "$L/dxgi.lib" "$L/d2d1.lib" "$L/dwrite.lib" "$L/user32.lib" "$L/kernel32.lib"
  cp $O/${n}_x64.exe "$P/driver/out/${n}_x64.exe"; ls -l "$P/driver/out/${n}_x64.exe" | awk '{print $5, $NF}'
done
