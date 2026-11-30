# Add a "WinPE from RAM" boot entry on the phone (whole eMMC exported over USB as GPT disk)
$ErrorActionPreference = 'Continue'
$log = "$PSScriptRoot\setup_winpe.log"
Start-Transcript -Path $log -Force | Out-Null

$disk = Get-Disk | Where-Object { $_.FriendlyName -match 'File-Stor Gadget' -and $_.BusType -eq 'USB' -and $_.PartitionStyle -eq 'GPT' }
if (@($disk).Count -ne 1) { "phone GPT disk not found"; Stop-Transcript; exit 1 }
$n = $disk.Number

"== remove letters from Qualcomm partitions"
foreach ($p in Get-Partition -DiskNumber $n | Where-Object { $_.DriveLetter -and $_.PartitionNumber -ne 66 }) {
  mountvol.exe "$($p.DriveLetter):\" /D; "p$($p.PartitionNumber) $($p.DriveLetter): removed"
}
$win = (Get-Partition -DiskNumber $n -PartitionNumber 66).DriveLetter
if (-not $win) { "windows partition has no letter"; Stop-Transcript; exit 2 }
"windows = ${win}:"

"== copy WinPE"
New-Item -ItemType Directory -Force "${win}:\winpe" | Out-Null
Copy-Item 'C:\lavender-rn7\windows\winpe\boot.wim' "${win}:\winpe\boot.wim" -Force
Copy-Item "${win}:\Windows\Boot\DVD\EFI\boot.sdi" "${win}:\winpe\boot.sdi" -Force
Get-ChildItem "${win}:\winpe" | Select-Object Name, Length
Write-VolumeCache -DriveLetter $win

"== ESP -> T:"
"select disk $n`r`nselect partition 67`r`nassign letter=T`r`nexit" | Out-File "$env:TEMP\lav_dp.txt" -Encoding ascii
diskpart.exe /s "$env:TEMP\lav_dp.txt" | Select-Object -Last 1
$bcd = 'T:\EFI\Microsoft\Boot\BCD'
if (-not (Test-Path $bcd)) { "BCD not found"; Stop-Transcript; exit 3 }
Copy-Item $bcd "$PSScriptRoot\BCD.before_winpe" -Force

"== BCD ramdisk entry"
bcdedit.exe /store $bcd /create '{ramdiskoptions}' /d 'WinPE ramdisk'
bcdedit.exe /store $bcd /set '{ramdiskoptions}' ramdisksdidevice "partition=${win}:"
bcdedit.exe /store $bcd /set '{ramdiskoptions}' ramdisksdipath '\winpe\boot.sdi'
$out = bcdedit.exe /store $bcd /create /d 'WinPE ARM64 (RAM)' /application osloader
$out
$g = [regex]::Match(($out -join ' '), '\{[0-9a-fA-F-]{36}\}').Value
if (-not $g) { "no guid"; Stop-Transcript; exit 4 }
$rd = "ramdisk=[${win}:]\winpe\boot.wim,{ramdiskoptions}"
foreach ($kv in @(
  @('device', $rd), @('osdevice', $rd), @('path', '\windows\system32\winload.efi'),
  @('systemroot', '\windows'), @('winpe', 'yes'), @('detecthal', 'yes'), @('locale', 'ru-RU'),
  @('testsigning', 'on'), @('nointegritychecks', 'on'), @('bootmenupolicy', 'Legacy'),
  @('sos', 'on'), @('numproc', '1'), @('bootuxdisabled', 'off'))) {
  bcdedit.exe /store $bcd /set $g $kv[0] $kv[1] | Out-Null
  "set $($kv[0]) = $($kv[1]) rc=$LASTEXITCODE"
}
bcdedit.exe /store $bcd /displayorder $g /addfirst
bcdedit.exe /store $bcd /default $g
bcdedit.exe /store $bcd /timeout 5
bcdedit.exe /store $bcd /enum all
Write-VolumeCache -DriveLetter T

"== remove T:"
"select disk $n`r`nselect partition 67`r`nremove letter=T`r`nexit" | Out-File "$env:TEMP\lav_dp.txt" -Encoding ascii
diskpart.exe /s "$env:TEMP\lav_dp.txt" | Select-Object -Last 1
"letters left on phone disk:"; Get-Partition -DiskNumber $n | Where-Object DriveLetter | Select-Object PartitionNumber, DriveLetter
"DONE"
Stop-Transcript | Out-Null
