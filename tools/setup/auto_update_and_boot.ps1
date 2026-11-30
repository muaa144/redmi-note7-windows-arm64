# Wait for TWRP -> (MTP off) -> export p66/p67 over USB -> copy WinPE boot.wim (retries) -> reboot to fastboot -> boot UEFI
param([string]$Uefi = 'Mu-lavender-msm.img')
$ErrorActionPreference = 'Continue'
$P   = 'C:\lavender-rn7'
$adb = "$P\tools\platform-tools\adb.exe"
$fb  = "$P\tools\platform-tools\fastboot.exe"

function Wait-Recovery($sec) { for ($i = 0; $i -lt $sec/2; $i++) { if ((& $adb devices) -match 'recovery') { return $true }; Start-Sleep 2 }; return $false }

"[1] waiting for TWRP (adb recovery)..."
if (-not (Wait-Recovery 600)) { "no TWRP"; exit 1 }

"[2] switch TWRP USB to adb-only (stop MTP from grabbing the port later)"
& $adb shell 'setprop sys.usb.config adb' | Out-Null
Start-Sleep 8
if (-not (Wait-Recovery 60)) { "adb lost after MTP off"; exit 2 }
Start-Sleep 4

$ok = $false
for ($try = 1; $try -le 3 -and -not $ok; $try++) {
  "[3] export partitions (try $try)"
  & $adb push "$P\windows\usb_msc.sh" /tmp/usb_msc.sh | Out-Null
  & $adb shell 'sed -i "s/\r$//" /tmp/usb_msc.sh; (setsid nohup sh /tmp/usb_msc.sh > /tmp/msc.log 2>&1 &)'
  $w = $null
  for ($i = 0; $i -lt 40 -and -not $w; $i++) { Start-Sleep 2; $w = (Get-Volume -FileSystemLabel WinARM -ErrorAction SilentlyContinue).DriveLetter }
  if (-not $w) { "    WinARM did not appear"; Wait-Recovery 60 | Out-Null; continue }
  if ((Get-Partition -DriveLetter $w | Get-Disk).FriendlyName -notmatch 'File-Stor Gadget') { "WinARM is not on the phone"; exit 3 }
  "[4] copy boot.wim -> ${w}:"
  try {
    Copy-Item "$P\windows\winpe\boot.wim" "${w}:\winpe\boot.wim" -Force -ErrorAction Stop
    Write-VolumeCache -DriveLetter $w -ErrorAction Stop
    $a = (Get-FileHash "$P\windows\winpe\boot.wim").Hash; $b = (Get-FileHash "${w}:\winpe\boot.wim" -ErrorAction Stop).Hash
    "    hash local=$($a.Substring(0,16)) phone=$($b.Substring(0,16))"
    $ok = ($a -eq $b)
  } catch { "    copy failed: $($_.Exception.Message)"; Wait-Recovery 60 | Out-Null }
}
if (-not $ok) { "copy failed 3 times"; exit 4 }

"[5] reboot to fastboot"
& $adb reboot bootloader
for ($i = 0; $i -lt 60; $i++) { if ((& $fb devices) -match 'fastboot') { break }; Start-Sleep 2 }
for ($i = 0; $i -lt 300 -and -not (Test-Path "$P\windows\$Uefi"); $i++) { Start-Sleep 2 }
"[6] boot $Uefi"
& $fb boot "$P\windows\$Uefi"
"DONE"
