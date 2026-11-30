# TWRP -> MTP off -> verify/restore modem -> export p66/p67 -> prepare installed Windows (UAC)
#      -> reboot to fastboot -> boot Mu-lavender-msm (BCD default = installed Windows 10 Pro)
param([switch]$Flash, [string]$FlashImg = '', [string]$BootImg = '', [switch]$NoDebug)
# -NoDebug: kernel debugger off in BCD (the elevated prepare script sees windows\kd_off.flag)
if ($NoDebug) { New-Item -ItemType File -Force "C:\lavender-rn7\windows\kd_off.flag" | Out-Null }
else { Remove-Item "C:\lavender-rn7\windows\kd_off.flag" -ErrorAction SilentlyContinue }
$ErrorActionPreference = 'Continue'
$P   = 'C:\lavender-rn7'
$adb = "$P\tools\platform-tools\adb.exe"
$fb  = "$P\tools\platform-tools\fastboot.exe"
$ModemRef = 'cc23af3cbdcd73775c550eec39ebccbb69f4da670cef96ff00b5f1f35e70a91c'
function Wait-Recovery($sec) { for ($i = 0; $i -lt $sec/2; $i++) { if ((& $adb devices) -match 'recovery') { return $true }; Start-Sleep 2 }; return $false }

"[1] waiting for TWRP..."
if (-not (Wait-Recovery 900)) { "no TWRP"; exit 1 }
# freeze the TWRP UI process so it can never re-enable MTP and re-enumerate USB under us
& $adb shell 'kill -STOP $(pidof recovery) 2>/dev/null; echo recovery frozen: $(cat /proc/$(pidof recovery)/status | grep State)'
Start-Sleep 2

"[2] modem check"
$h = ((& $adb shell 'sha256sum /dev/block/by-name/modem') -split '\s+')[0]
"    modem=$($h.Substring(0,16))"
if ($h -ne $ModemRef) {
  "    modem changed by Windows -> restoring from backup"
  & $adb push "$P\backup\modem.img" /tmp/modem.img | Out-Null
  & $adb shell "dd if=/tmp/modem.img of=/dev/block/by-name/modem bs=1048576 2>/dev/null; sync; rm /tmp/modem.img"
  $h = ((& $adb shell 'echo 3 > /proc/sys/vm/drop_caches; sha256sum /dev/block/by-name/modem') -split '\s+')[0]
  "    modem now=$($h.Substring(0,16)) ok=$($h -eq $ModemRef)"
}

"[2b] touchscreen recon -> windows\touch_recon.txt"
$rc = & $adb shell 'echo == i2c; for d in /sys/bus/i2c/devices/*; do echo "$d name=$(cat $d/name 2>/dev/null) drv=$(basename $(readlink $d/driver) 2>/dev/null)"; done; echo == input; cat /proc/bus/input/devices; echo == dmesg; dmesg | grep -i -E "nvt|novatek|fts|focal|touch|himax|goodix|synaptics|ilitek| tp" | head -200; echo == props; getprop | grep -i -E "touch|panel|lcd|tp_"; echo == cmdline; cat /proc/cmdline'
$rc | Set-Content "$P\windows\touch_recon.txt" -Encoding UTF8
"    lines: $($rc.Count)"
if ($Flash -and (Test-Path "$P\windows\boot_before_windows.img")) {
  "[2c] LavenderOS boot backup already exists (windows\boot_before_windows.img) - keeping it"
} elseif ($Flash) {
  "[2c] backup current boot (LavenderOS) -> windows\boot_before_windows.img"
  & $adb shell 'dd if=/dev/block/by-name/boot of=/tmp/boot_cur.img 2>/dev/null; sha256sum /tmp/boot_cur.img'
  & $adb pull /tmp/boot_cur.img "$P\windows\boot_before_windows.img"
  & $adb shell 'rm /tmp/boot_cur.img'
  if (-not (Test-Path "$P\windows\boot_before_windows.img")) { "boot backup FAILED - not flashing"; $Flash = $false }
}

"[3] export partitions"
& $adb push "$P\windows\usb_msc.sh" /tmp/usb_msc.sh | Out-Null
& $adb shell 'sed -i "s/\r$//" /tmp/usb_msc.sh; (setsid nohup sh /tmp/usb_msc.sh > /tmp/msc.log 2>&1 &)'
$w = $null
for ($i = 0; $i -lt 40 -and -not $w; $i++) { Start-Sleep 2; $w = (Get-Volume -FileSystemLabel WinARM -ErrorAction SilentlyContinue).DriveLetter }
if (-not $w) { "WinARM did not appear"; exit 3 }
Start-Sleep 10
if (-not (Get-Volume -FileSystemLabel WinARM -ErrorAction SilentlyContinue)) { "WinARM vanished again"; exit 3 }
"    WinARM = ${w}: (stable)"

"[4] prepare installed Windows (UAC)"
$log = "$P\windows\prepare_full_windows.log"; Remove-Item $log -ErrorAction SilentlyContinue
Start-Process powershell.exe -Verb RunAs -Wait -ArgumentList "-NoProfile -ExecutionPolicy Bypass -File `"$P\windows\prepare_full_windows.ps1`""
if (-not (Test-Path $log)) { "UAC canceled - nothing changed"; exit 4 }
Get-Content $log -Encoding UTF8 | Select-String -Pattern 'StateRepository|shortcuts|full dump|dhcp|restored|loads|phone logs|KMDF|visual effects|debugger OFF|autochk|LavCpuTest|lavtouch|service |policies|OneDrive|CompatTel|debugtype|busparams|hostip|debug  |IDLEDISABLE|FeatureSettings|LavTouch|lavtouch|dynamictick|numproc|UEFI =|matches|ChildCompletion|refreshed|overwriting|NoAutoMount|MountedDevices|ssfully|Error|Ошибка|Original File|unattend.xml|AutoReboot|default|DONE|phone|missing' | ForEach-Object { "    $_" }

"[5] reboot to fastboot + boot UEFI"
# host timestamps for kd_boot_timing.ps1 (the phone's own clocks only start inside Windows)
$bt = "$P\windows\kd_logs\boot_times.txt"
"reset $((Get-Date).ToString('o'))" | Set-Content $bt
& $adb reboot bootloader
for ($i = 0; $i -lt 240; $i++) { if ((& $fb devices) -match 'fastboot') { break }; Start-Sleep -Milliseconds 500 }
"fastboot $((Get-Date).ToString('o'))" | Add-Content $bt
if ($FlashImg -or $BootImg) {
  # -FlashImg: image written to the boot partition (safe default), -BootImg: image booted once from RAM
  if ($FlashImg) { "    FLASHING boot partition with $FlashImg"; & $fb flash boot "$P\windows\$FlashImg" }
  if ($BootImg)  { "    RAM-booting $BootImg"; & $fb boot "$P\windows\$BootImg" } else { & $fb reboot }
} else {
  $img = "$P\windows\Mu-lavender-msm-gt.img"
  if (-not (Test-Path $img)) { $img = "$P\windows\Mu-lavender-msm.img" }
  "    UEFI = $img"
  if ($Flash) { "    FLASHING boot partition"; & $fb flash boot $img; & $fb reboot } else { & $fb boot $img }
}
"booted $((Get-Date).ToString('o'))" | Add-Content $bt
"    UEFI started at $(Get-Date -Format HH:mm:ss.f)"
"DONE"
