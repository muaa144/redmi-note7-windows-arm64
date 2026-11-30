# Full test cycle that only needs the phone in FASTBOOT:
#   fastboot boot TWRP (RAM) -> export p66/p67 -> copy WinPE boot.wim -> reboot bootloader -> fastboot boot UEFI
param([string]$Uefi = 'Mu-lavender-msm.img', [string]$Twrp = 'twrp_trim.img')
$ErrorActionPreference = 'Continue'
$P   = 'C:\lavender-rn7'
$adb = "$P\tools\platform-tools\adb.exe"
$fb  = "$P\tools\platform-tools\fastboot.exe"

function Wait-Fastboot($sec) { for ($i = 0; $i -lt $sec/2; $i++) { if ((& $fb devices) -match 'fastboot') { return $true }; Start-Sleep 2 }; return $false }

"[1] waiting for fastboot..."
if (-not (Wait-Fastboot 900)) { "no fastboot"; exit 1 }
"[2] fastboot boot $Twrp"
& $fb boot "$P\windows\$Twrp"
$ok = $false
for ($i = 0; $i -lt 60; $i++) { if ((& $adb devices) -match 'recovery') { $ok = $true; break }; Start-Sleep 2 }
if (-not $ok) { "TWRP did not come up from RAM (bootloader probably fell back to boot partition)"; exit 2 }
Start-Sleep 12

"[3] export partitions"
& $adb push "$P\windows\usb_msc.sh" /tmp/usb_msc.sh | Out-Null
& $adb shell 'sed -i "s/\r$//" /tmp/usb_msc.sh; (setsid nohup sh /tmp/usb_msc.sh > /tmp/msc.log 2>&1 &)'
$w = $null
for ($i = 0; $i -lt 40 -and -not $w; $i++) { Start-Sleep 2; $w = (Get-Volume -FileSystemLabel WinARM -ErrorAction SilentlyContinue).DriveLetter }
if (-not $w) { "WinARM volume did not appear"; exit 3 }
if ((Get-Partition -DriveLetter $w | Get-Disk).FriendlyName -notmatch 'File-Stor Gadget') { "WinARM is not on the phone"; exit 4 }

"[4] copy boot.wim -> ${w}:"
Copy-Item "$P\windows\winpe\boot.wim" "${w}:\winpe\boot.wim" -Force
Write-VolumeCache -DriveLetter $w
$a = (Get-FileHash "$P\windows\winpe\boot.wim").Hash; $b = (Get-FileHash "${w}:\winpe\boot.wim").Hash
"    match=$($a -eq $b)"
if ($a -ne $b) { exit 5 }

"[5] reboot bootloader + boot $Uefi"
& $adb reboot bootloader
if (-not (Wait-Fastboot 120)) { "fastboot did not return"; exit 6 }
& $fb boot "$P\windows\$Uefi"
"DONE"
