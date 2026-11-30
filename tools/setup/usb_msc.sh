#!/sbin/sh
# TWRP: export p66 (Windows NTFS) and p67 (ESP) to the PC as USB disks, KEEP adb.
# Run detached:  setsid nohup sh /tmp/usb_msc.sh >/tmp/msc.log 2>&1 &
G=/config/usb_gadget/g1
C=$G/configs/b.1
M=$G/functions/mass_storage.0
sleep 1
echo "" > $G/UDC
for l in $C/f*; do                                 # drop only MTP/old mass-storage links, keep ffs.adb
  t=$(readlink $l)
  case "$t" in *mtp*|*mass_storage*) rm -f $l;; esac
done
mkdir -p $M/lun.1
for L in lun.0 lun.1; do echo 0 > $M/$L/ro; echo 0 > $M/$L/cdrom; echo 1 > $M/$L/removable; done
echo /dev/block/mmcblk0p66 > $M/lun.0/file
echo /dev/block/mmcblk0p67 > $M/lun.1/file
echo 0xff49 > $G/idProduct
ln -s $M $C/f9
i=0
until echo a800000.dwc3 > $G/UDC 2>/dev/null; do i=$((i+1)); [ $i -gt 60 ] && break; sleep 0.5; done
echo "tries=$i links: $(for l in $C/f*; do echo -n "$(basename $l)->$(basename $(readlink $l)) "; done) udc=$(cat $G/UDC)"
