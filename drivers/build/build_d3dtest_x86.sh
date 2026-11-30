#!/bin/bash
# Build the 32-bit x86 flavour of the user-mode test programs of driver/src/d3dtest (no CRT, no SDK headers) -> driver/out/<name>_x86.exe
#   build_d3dtest_x86.sh [name ...]      default: d3d9win d3d12draw d3ddraw d3dtext
# Import libraries: driver/x86lib/mk_x86lib.sh generates them (llvm-dlltool, from the .def files there) into /root/lav/x86lib;
# they are generated here when missing. The programs are __stdcall everywhere, so the linker symbols are _Name@N
# /clang:-fno-builtin: no memset/memcpy calls generated from loops (no CRT).
# (the entry point is "void __stdcall Entry(void)" = _Entry@0).
set -e
P="/mnt/c/lavender-rn7"; L=/root/lav/x86lib
O=/root/lav/d3dtest_x86; mkdir -p $O "$P/driver/out"
[ -f $L/d3d12.lib ] && [ -f $L/kernel32.lib ] && [ -f $L/user32.lib ] && [ -f $L/d2d1.lib ] && [ -f $L/dwrite.lib ] || bash "$P/driver/x86lib/mk_x86lib.sh" > /dev/null
[ $# -gt 0 ] || set -- d3d9win d3d12draw d3ddraw d3dtext
# no CRT: the x86 compiler references __fltused in every object that uses floating point; x86lib/fltused.c defines it
clang-cl --target=i686-pc-windows-msvc /c /nologo /O2 /GS- /Zl "/Fo$O/fltused.obj" "$P/driver/x86lib/fltused.c"
for n in "$@"; do
  clang-cl --target=i686-pc-windows-msvc /arch:SSE2 /clang:-fno-builtin /c /nologo /W3 /O2 /GS- /Zl "/Fo$O/$n.obj" "$P/driver/src/d3dtest/$n.c"
  lld-link /nologo /SUBSYSTEM:WINDOWS /MACHINE:X86 /NODEFAULTLIB /ENTRY:Entry@0 /OUT:$O/${n}_x86.exe $O/$n.obj $O/fltused.obj \
    "$L/d3d11.lib" "$L/d3d12.lib" "$L/d3d9.lib" "$L/dxgi.lib" "$L/d2d1.lib" "$L/dwrite.lib" "$L/user32.lib" "$L/kernel32.lib"
  cp $O/${n}_x86.exe "$P/driver/out/${n}_x86.exe"; ls -l "$P/driver/out/${n}_x86.exe" | awk '{print $5, $NF}'
done
