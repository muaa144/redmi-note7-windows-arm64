#!/bin/bash
# Build Mu-Silicium for lavender = LAVS0001 DSDT (LavSDHC eMMC) + patched GTDT:
#   * arch timer PPIs flagged "Always On" (they never stop: Windows here only uses WFI idle)
#   * memory-mapped platform timer block (0x17920000, GSIV 40/39) removed, so the HAL can not
#     pick it as its idle wake-up / clock source (Windows froze whenever the system went idle).
# Output: windows/Mu-lavender-msm-gt.img      usage: build_mu_gt.sh [--tables-only]
set -e
W="/mnt/c/lavender-rn7/windows"
S=/root/lav/Mu-Silicium
A=$S/Silicium-ACPI
SL=$A/Silicon/Qualcomm/Starlord
INF=$A/Platforms/Xiaomi/lavender/AcpiTables.inf
T=/tmp/lavgt; rm -rf $T; mkdir -p $T

# --- DSDT (same as build_mu_msm.sh)
cp "$W/acpi/DsdtLavenderMsm.asl" $T/DsdtLavenderMsm.asl
sed -i 's/\r$//' $T/DsdtLavenderMsm.asl
iasl -p $T/DSDT_LavMsm $T/DsdtLavenderMsm.asl | tail -1

# --- GTDT: decompile stock, patch, recompile
cp $SL/GTDT.aml $T/GTDT.aml
( cd $T && iasl -d GTDT.aml >/dev/null 2>&1 )
D=$T/GTDT.dsl
sed -i -E 's/^(\[[0-9A-F]+h [0-9]+ [0-9]+h\] +(EL1|NEL1|VT|NEL2) Flags \(decoded below\) : )00000000/\100000004/' $D
sed -i -E 's/^( +Always On : )0/\11/' $D
sed -i -E 's/^(\[[0-9A-F]+h [0-9]+ [0-9]+h\] +Platform Timer Count : )00000001/\100000000/' $D
sed -i -E 's/^(\[[0-9A-F]+h [0-9]+ [0-9]+h\] +Platform Timer Offset : )00000060/\100000000/' $D
# drop everything from the first subtable on
sed -i -E '/Subtable Type : 00 \[Generic Timer Block\]/,$d' $D
( cd $T && iasl GTDT.dsl | tail -1 )
( cd $T && iasl -d -p GTDT_check GTDT.aml >/dev/null 2>&1; grep -E "Length|Flags|Always On|Platform Timer" GTDT_check.dsl )
cp $T/GTDT.aml "$W/acpi/GTDT_lavender_patched.aml"
[ "$1" = "--tables-only" ] && { echo "tables only: OK"; exit 0; }

# --- build
cp $T/DSDT_LavMsm.aml $SL/DSDT_LavMsm.aml
cp $T/GTDT.aml $SL/GTDT_Lav.aml
cp $INF $T/AcpiTables.inf.orig
sed -i 's@Starlord/DSDT_Minimal.aml@Starlord/DSDT_LavMsm.aml@; s@Starlord/GTDT.aml@Starlord/GTDT_Lav.aml@' $INF
grep -n "DSDT\|GTDT" $INF
cd $S
export CLANGPDB_AARCH64_PREFIX=aarch64-linux-gnu-
export PATH=/root/lav/venv/bin:$PATH
rc=0
python build_uefi.py -d lavender > /tmp/silicium_build_gt.log 2>&1 || rc=$?
cp $T/AcpiTables.inf.orig $INF            # restore stock ACPI list
echo "build rc=$rc"; tail -4 /tmp/silicium_build_gt.log
[ $rc -eq 0 ] && cp Mu-lavender.img "$W/Mu-lavender-msm-gt.img" && ls -la "$W/Mu-lavender-msm-gt.img"
