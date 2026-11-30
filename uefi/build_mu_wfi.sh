#!/bin/bash
# Build Mu-Silicium for lavender with:
#   * DSDT LAVS0001 (LavSDHC) + LAVT0001 (LavTouch), patched GTDT  (same as build_mu_gt.sh)
#   * LavWFI kernel erratum: KernelErrataPatcher replaces every WFI in NTOSKRNL with NOP
#     (windows/kep_wfi/wfi_blob.inc, verified in qemu-aarch64 on the real 19041 kernel)
#   * MADT with only the first N cores enabled (N = 1, 2, 4, 8) -> one image per N:
#       windows/Mu-lav-wfi-c1.img  c2  c4  c8
# The Mu tree is restored afterwards (ShellCode.h, AcpiTables.inf).   usage: build_mu_wfi.sh [--tables-only]
set -e
W="/mnt/c/lavender-rn7/windows"
S=/root/lav/Mu-Silicium
A=$S/Silicium-ACPI
SL=$A/Silicon/Qualcomm/Starlord
INF=$A/Platforms/Xiaomi/lavender/AcpiTables.inf
SC=$S/Silicon/Qualcomm/QcomPkg/Library/ErrataPatchesLib/ShellCode.h
T=/tmp/lavwfi; rm -rf $T; mkdir -p $T

# --- DSDT + GTDT (as in build_mu_gt.sh)
# --idle-gpu: the --idle image with the stage-1 GPU devices in the DSDT (acpi/DsdtLavenderGpu.asl) -> Mu-lav-wfi-c8-idle-gpu.img
DSDT_SRC=DsdtLavenderMsm.asl; GPUSUF=""
[ "$1" = "--idle-gpu" ] && { DSDT_SRC=DsdtLavenderGpu.asl; GPUSUF="-gpu"; set -- --idle; echo "GPU build: DSDT = $DSDT_SRC"; }
[ "$1" = "--idle-gpu-disp" ] && { DSDT_SRC=DsdtLavenderGpuDisp.asl; GPUSUF="-gpu-disp"; set -- --idle; echo "DISPLAY TRIAL build: DSDT = $DSDT_SRC (specs2/display_stage1.md)"; }
cp "$W/acpi/$DSDT_SRC" $T/DsdtLavenderMsm.asl; sed -i 's/\r$//' $T/DsdtLavenderMsm.asl
iasl -p $T/DSDT_LavMsm $T/DsdtLavenderMsm.asl | tail -1
cp $SL/GTDT.aml $T/GTDT.aml; ( cd $T && iasl -d GTDT.aml >/dev/null 2>&1 )
D=$T/GTDT.dsl
sed -i -E 's/^(\[[0-9A-F]+h [0-9]+ [0-9]+h\] +(EL1|NEL1|VT|NEL2) Flags \(decoded below\) : )00000000/\100000004/' $D
sed -i -E 's/^( +Always On : )0/\11/' $D
sed -i -E 's/^(\[[0-9A-F]+h [0-9]+ [0-9]+h\] +Platform Timer Count : )00000001/\100000000/' $D
sed -i -E 's/^(\[[0-9A-F]+h [0-9]+ [0-9]+h\] +Platform Timer Offset : )00000060/\100000000/' $D
sed -i -E '/Subtable Type : 00 \[Generic Timer Block\]/,$d' $D
( cd $T && iasl GTDT.dsl | tail -1 )

# --- MADT variants: keep the first N GICC entries enabled
cp $SL/APIC.aml $T/APIC.aml; ( cd $T && iasl -d APIC.aml >/dev/null 2>&1 )
for N in 1 2 4 8; do
  awk -v N=$N '
    /Subtable Type : 0B \[Generic Interrupt Controller\]/ { g++ }
    /Flags \(decoded below\)/ && g > N && g > 0 && !done[g]++ { sub(/: 00000001/, ": 00000000") }
    /Processor Enabled : 1/ && g > N { sub(/: 1/, ": 0") }
    { print }' $T/APIC.dsl > $T/APIC_c$N.dsl
  ( cd $T && iasl APIC_c$N.dsl >/dev/null 2>&1 ) || { echo "iasl APIC_c$N failed"; exit 1; }
  ( cd $T && iasl -d -p chk_c$N APIC_c$N.aml >/dev/null 2>&1; echo "c$N: enabled GICC = $(grep -c 'Processor Enabled : 1' chk_c$N.dsl)" )
done

# --- LavWFI shell code bytes
# --idle: leave the kernel's WFI alone (cores really sleep when idle) -> Mu-lav-wfi-c8-idle.img
BLOB="$W/kep_wfi/blob.S"
[ "$1" = "--idle" ] && { { echo "    .set LAV_KEEP_WFI, 1"; cat "$W/kep_wfi/blob.S"; } > $T/blob_idle.S; BLOB=$T/blob_idle.S; echo "IDLE build: WFI -> NOP scan left out"; }
clang --target=aarch64-linux-gnu -c "$BLOB" -I "$W/kep_wfi" -o $T/blob.o
llvm-objcopy -O binary --only-section=.text $T/blob.o $T/blob.bin
BYTES=$(xxd -p -c 4 $T/blob.bin | sed 's/\(..\)\(..\)\(..\)\(..\)/  0x\1, 0x\2, 0x\3, 0x\4,/' | tr a-f A-F | sed 's/0X/0x/g')
echo "LavWFI blob: $(stat -c %s $T/blob.bin) bytes"
# --- DBG2 (KDNET USB-EEM on the DWC3 controller + Qualcomm UART) from the SDM845 table
python3 "$W/acpi/make_dbg2.py" $A/Silicon/Qualcomm/Napali/DBG2.aml $T/DBG2_Lav.aml
( cd $T && iasl -d -p dbg2chk DBG2_Lav.aml >/dev/null 2>&1; grep -E "Info Count|Port Type|Port Subtype|Address :" dbg2chk.dsl )
[ "$1" = "--tables-only" ] && { echo "tables only: OK"; exit 0; }
REL=RELEASE; LIST="1 2 4 8"; SUF=""
[ "$1" = "--debug" ] && { REL=DEBUG; LIST="2"; SUF="-dbg"; echo "DEBUG build (on-screen UEFI log), c2 only"; }
[ "$1" = "--idle" ] && { LIST="8"; SUF="-idle$GPUSUF"; }

# --- patch the Mu tree (restored at the end, also on failure)
DSCI=$S/Silicon/Silicium/SiliciumPkg/SiliciumPkg.dsc.inc
cp $SC $T/ShellCode.h.orig; cp $INF $T/AcpiTables.inf.orig; cp $DSCI $T/SiliciumPkg.dsc.inc.orig
restore() { cp $T/ShellCode.h.orig $SC; cp $T/AcpiTables.inf.orig $INF; cp $T/SiliciumPkg.dsc.inc.orig $DSCI; }
trap restore EXIT
# --idle images also drop the 3 s boot-menu wait of the UEFI (PcdPlatformBootTimeOut)
[ "$1" = "--idle" ] && { sed -i 's/PcdPlatformBootTimeOut|3/PcdPlatformBootTimeOut|0/' $DSCI; grep -n "PcdPlatformBootTimeOut" $DSCI; }
# append the blob as the last one (runs right before TransferToKernel); lavender sets
# HAS_PSCI_MEMPROTECT_FAILING_ERRATA=1, so it is guarded by that flag in this local build
python3 - "$SC" "$BYTES" <<'PY'
import sys
p, b = sys.argv[1], sys.argv[2]
s = open(p).read()
i = s.rindex('};')
blk = "#if HAS_PSCI_MEMPROTECT_FAILING_ERRATA == 1\n  // LavWFI: NTOSKRNL wfi -> nop (lavender local build)\n" + b + "\n#endif\n"
open(p, 'w').write(s[:i] + blk + s[i:])
PY
grep -c "LavWFI" $SC
cp $T/DSDT_LavMsm.aml $SL/DSDT_LavMsm.aml
cp $T/GTDT.aml $SL/GTDT_Lav.aml
cp $T/DBG2_Lav.aml $SL/DBG2_Lav.aml
cd $S
export CLANGPDB_AARCH64_PREFIX=aarch64-linux-gnu-
export PATH=/root/lav/venv/bin:$PATH
for N in $LIST; do
  cp $T/APIC_c$N.aml $SL/APIC_Lav.aml
  cp $T/AcpiTables.inf.orig $INF
  sed -i 's@Starlord/DSDT_Minimal.aml@Starlord/DSDT_LavMsm.aml@; s@Starlord/GTDT.aml@Starlord/GTDT_Lav.aml@; s@Starlord/APIC.aml@Starlord/APIC_Lav.aml@' $INF
  sed -i '/Starlord\/GTDT_Lav.aml/a\  ASL|Starlord/DBG2_Lav.aml' $INF
  grep -c "DBG2_Lav" $INF
  rc=0
  python build_uefi.py -d lavender -r $REL > /tmp/silicium_build_wfi_c$N.log 2>&1 || rc=$?
  echo "c$N build rc=$rc"
  [ $rc -eq 0 ] || { tail -15 /tmp/silicium_build_wfi_c$N.log; exit 1; }
  cp Mu-lavender.img "$W/Mu-lav-wfi-c$N$SUF.img"
done
ls -la "$W"/Mu-lav-wfi-c*.img
