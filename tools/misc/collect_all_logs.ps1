# TWRP -> MTP off -> verify/restore modem -> export p66/p67 -> copy EVERYTHING diagnostic from the
# installed Windows to windows\phone_dump\<time> (elevated, read-only towards the phone). No reboot.
$ErrorActionPreference = 'Continue'
$P   = 'C:\lavender-rn7'
$adb = "$P\tools\platform-tools\adb.exe"
$ModemRef = 'cc23af3cbdcd73775c550eec39ebccbb69f4da670cef96ff00b5f1f35e70a91c'
function Wait-Recovery($sec) { for ($i = 0; $i -lt $sec/2; $i++) { if ((& $adb devices) -match 'recovery') { return $true }; Start-Sleep 2 }; return $false }

"[1] waiting for TWRP..."
if (-not (Wait-Recovery 1800)) { "no TWRP"; exit 1 }
& $adb shell 'for p in $(pidof recovery); do kill -STOP $p; done; echo recovery frozen'
Start-Sleep 2

"[2] modem check"
$h = ((& $adb shell 'sha256sum /dev/block/by-name/modem') -split '\s+')[0]
if ($h -ne $ModemRef) {
  "    modem changed -> restoring from backup"
  & $adb push "$P\backup\modem.img" /tmp/modem.img | Out-Null
  & $adb shell "dd if=/tmp/modem.img of=/dev/block/by-name/modem bs=1048576 2>/dev/null; sync; rm /tmp/modem.img"
  $h = ((& $adb shell 'echo 3 > /proc/sys/vm/drop_caches; sha256sum /dev/block/by-name/modem') -split '\s+')[0]
}
"    modem ok=$($h -eq $ModemRef)"

"[3] export partitions"
& $adb push "$P\windows\usb_msc.sh" /tmp/usb_msc.sh | Out-Null
& $adb shell 'sed -i "s/\r$//" /tmp/usb_msc.sh; (setsid nohup sh /tmp/usb_msc.sh > /tmp/msc.log 2>&1 &)'
$w = $null
for ($i = 0; $i -lt 40 -and -not $w; $i++) { Start-Sleep 2; $w = (Get-Volume -FileSystemLabel WinARM -ErrorAction SilentlyContinue).DriveLetter }
if (-not $w) { "WinARM did not appear"; exit 3 }
Start-Sleep 10
if (-not (Get-Volume -FileSystemLabel WinARM -ErrorAction SilentlyContinue)) { "WinARM vanished again"; exit 3 }
"    WinARM = ${w}:"

"[4] collect (UAC)"
$out = "$P\windows\phone_dump\{0:yyyyMMdd_HHmmss}" -f (Get-Date)
Start-Process powershell.exe -Verb RunAs -Wait -ArgumentList "-NoProfile -ExecutionPolicy Bypass -File `"$P\windows\collect_all_inner.ps1`" -W $w -Out `"$out`""
if (-not (Test-Path "$out\_done.txt")) { "UAC canceled or collect failed: $out"; exit 4 }
$out | Set-Content "$P\windows\phone_dump\current.txt"
Get-Content "$out\_collect.log" -Encoding UTF8 | ForEach-Object { "    $_" }
$sz = (Get-ChildItem $out -Recurse -File -Force | Measure-Object Length -Sum)
"    files: $($sz.Count), total MB: $([int]($sz.Sum / 1MB))"
"DONE -> $out (phone stays in TWRP, partitions exported)"
