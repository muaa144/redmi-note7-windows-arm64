# Install Windows boot files to the phone ESP (whole eMMC exported over USB as GPT disk)
$ErrorActionPreference = 'Continue'
$log = "$PSScriptRoot\install_boot.log"
Start-Transcript -Path $log -Force | Out-Null

$disk = Get-Disk | Where-Object { $_.FriendlyName -match 'File-Stor Gadget' -and $_.BusType -eq 'USB' -and $_.PartitionStyle -eq 'GPT' }
if (@($disk).Count -ne 1) { "phone disk not found / ambiguous"; Stop-Transcript; exit 1 }
$n = $disk.Number
$win = (Get-Partition -DiskNumber $n -PartitionNumber 66).DriveLetter
$espPart = Get-Partition -DiskNumber $n -PartitionNumber 67
if ($espPart.GptType -ne '{c12a7328-f81f-11d2-ba4b-00a0c93ec93b}') { "p67 is not ESP - abort"; Stop-Transcript; exit 2 }
"disk=$n  windows=${win}:"

"== assign letter to ESP"
"select disk $n`r`nselect partition 67`r`nassign letter=T`r`nexit" | Out-File "$env:TEMP\lav_dp.txt" -Encoding ascii
diskpart.exe /s "$env:TEMP\lav_dp.txt"
if (-not (Test-Path 'T:\')) { "ESP letter assign failed"; Stop-Transcript; exit 3 }

"== bcdboot"
bcdboot.exe "${win}:\Windows" /s T: /f UEFI /v
"bcdboot exit: $LASTEXITCODE"

$bcd = 'T:\EFI\Microsoft\Boot\BCD'
if (Test-Path $bcd) {
  "== BCD tweaks"
  bcdedit.exe /store $bcd /set "{default}" testsigning on
  bcdedit.exe /store $bcd /set "{default}" nointegritychecks on
  bcdedit.exe /store $bcd /set "{default}" recoveryenabled no
  bcdedit.exe /store $bcd /set "{default}" bootstatuspolicy IgnoreAllFailures
  bcdedit.exe /store $bcd /set "{bootmgr}" displaybootmenu no
  bcdedit.exe /store $bcd /enum all
}
"== ESP content"
Get-ChildItem 'T:\EFI' -Recurse -Depth 1 | Select-Object FullName
"== remove ESP letter"
"select disk $n`r`nselect partition 67`r`nremove letter=T`r`nexit" | Out-File "$env:TEMP\lav_dp.txt" -Encoding ascii
diskpart.exe /s "$env:TEMP\lav_dp.txt" | Select-Object -Last 2
"DONE"
Stop-Transcript | Out-Null
