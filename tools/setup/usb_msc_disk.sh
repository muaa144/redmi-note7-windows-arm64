#!/sbin/sh
# TWRP: export the WHOLE eMMC (GPT) to the PC as one USB disk, KEEP adb.
# Run detached:  setsid nohup sh /tmp/usb_msc_disk.sh >/tmp/msc.log 2>&1 &
G=/config/usb_gadget/g1
C=$G/configs/b.1
M=$G/functions/mass_storage.0
sleep 1
echo "" > $G/UDC
for l in $C/f*; do
  t=$(readlink $l)
  case "$t" in *mtp*|*mass_storage*) rm -f $l;; esac
done
echo "" > $M/lun.0/file 2>/dev/null
[ -d $M/lun.1 ] && { echo "" > $M/lun.1/file 2>/dev/null; rmdir $M/lun.1 2>/dev/null; }
echo 0 > $M/lun.0/ro; echo 0 > $M/lun.0/cdrom; echo 0 > $M/lun.0/removable
echo /dev/block/mmcblk0 > $M/lun.0/file
echo 0xff4a > $G/idProduct
ln -s $M $C/f9
i=0
until echo a800000.dwc3 > $G/UDC 2>/dev/null; do i=$((i+1)); [ $i -gt 60 ] && break; sleep 0.5; done
echo "tries=$i links: $(for l in $C/f*; do echo -n "$(basename $l)->$(basename $(readlink $l)) "; done) lun0=$(cat $M/lun.0/file) udc=$(cat $G/UDC)"
