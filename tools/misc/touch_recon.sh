#!/sbin/sh
# Touchscreen reconnaissance in TWRP (read-only): NT36672A on i2c-1 @0x62.
# Dumps the device-tree nodes of the touch controller and its I2C (QUP) bus, GPIO/TLMM info,
# clocks and the live register-level facts we need for a Windows driver.
DT=/proc/device-tree
echo "== i2c adapters"
for a in /sys/bus/i2c/devices/i2c-*; do
  echo "$a -> $(readlink -f $a)"
done
echo "== NVT-ts device"
d=/sys/bus/i2c/devices/1-0062
echo "path: $(readlink -f $d)"
of=$(readlink -f $d/of_node)
echo "of_node: $of"
if [ -d "$of" ]; then
  for p in $of/*; do
    n=$(basename $p)
    [ -f "$p" ] || continue
    printf "  %s = " "$n"
    if strings "$p" 2>/dev/null | grep -q .; then strings "$p" | tr '\n' ' '; fi
    printf " [hex:"; od -An -tx1 -v "$p" | tr -d '\n' | cut -c1-200; echo "]"
  done
fi
echo "== parent I2C bus node"
pof=$(readlink -f /sys/bus/i2c/devices/i2c-1/of_node 2>/dev/null)
[ -z "$pof" ] && pof=$(dirname "$of")
echo "bus of_node: $pof"
for p in $pof/*; do
  n=$(basename $p)
  [ -f "$p" ] || continue
  printf "  %s = " "$n"
  strings "$p" 2>/dev/null | tr '\n' ' '
  printf " [hex:"; od -An -tx1 -v "$p" | tr -d '\n' | cut -c1-260; echo "]"
done
echo "== aliases"
for p in $DT/aliases/*; do echo "  $(basename $p) = $(cat $p)"; done 2>/dev/null | grep -i -E "i2c|spi|serial|qup"
echo "== interrupts / gpio for NVT"
grep -i -E "nvt|NVT|1-0062|qup|i2c" /proc/interrupts
echo "== gpio debug (TLMM)"
cat /sys/kernel/debug/gpio 2>/dev/null | grep -i -E "nvt|ts|touch|irq|rst|reset" | head -40
ls /sys/kernel/debug/pinctrl 2>/dev/null
for f in /sys/kernel/debug/pinctrl/*/pinmux-pins; do grep -i -E "c175000|c176000|c177000|c178000|c179000|c17a000|i2c|qup|nvt|ts" $f 2>/dev/null | head -30; done
echo "== clocks"
cat /sys/kernel/debug/clk/clk_summary 2>/dev/null | grep -i -E "blsp|qup" | head -30
ls /sys/kernel/debug/clk 2>/dev/null | grep -i -E "blsp1_qup|blsp1_ahb|blsp2" | head -20
echo "== NVT sysfs / proc"
ls /proc | grep -i -E "nvt|tp|touch"
ls /sys/bus/i2c/drivers/NVT-ts 2>/dev/null
cat /proc/nvt_fw_version 2>/dev/null
echo "== dmesg nvt"
dmesg | grep -i -E "nvt|novatek|NVT" | head -80
echo "== iomem (qup / tlmm)"
grep -i -E "qup|i2c|tlmm|pinctrl|blsp" /proc/iomem
echo "== done"
