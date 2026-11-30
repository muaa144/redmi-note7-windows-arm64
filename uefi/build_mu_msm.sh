#!/bin/bash
# Build Mu-Silicium for lavender with SDHC1 (eMMC) exposed to Windows as generic PNP0D40.
# Output: windows/Mu-lavender-msm.img   (the plain Mu-lavender.img stays as is)
set -e
W="/mnt/c/lavender-rn7/windows"
S=/root/lav/Mu-Silicium
A=$S/Silicium-ACPI
INF=$A/Platforms/Xiaomi/lavender/AcpiTables.inf
cp "$W/acpi/DsdtLavenderMsm.asl" /tmp/DsdtLavenderMsm.asl
sed -i 's/\r$//' /tmp/DsdtLavenderMsm.asl
iasl -p /tmp/DSDT_LavMsm /tmp/DsdtLavenderMsm.asl | tail -2
cp /tmp/DSDT_LavMsm.aml $A/Silicon/Qualcomm/Starlord/DSDT_LavMsm.aml
cp $INF /tmp/AcpiTables.inf.orig
sed -i 's@Starlord/DSDT_Minimal.aml@Starlord/DSDT_LavMsm.aml@' $INF
grep -n DSDT $INF
cd $S
export CLANGPDB_AARCH64_PREFIX=aarch64-linux-gnu-
export PATH=/root/lav/venv/bin:$PATH
rc=0
python build_uefi.py -d lavender > /tmp/silicium_build_msm.log 2>&1 || rc=$?
cp /tmp/AcpiTables.inf.orig $INF            # restore stock ACPI list
echo "build rc=$rc"; tail -4 /tmp/silicium_build_msm.log
[ $rc -eq 0 ] && cp Mu-lavender.img "$W/Mu-lavender-msm.img" && ls -la "$W/Mu-lavender-msm.img"
