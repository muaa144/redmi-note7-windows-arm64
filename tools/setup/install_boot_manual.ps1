# 1) remove drive letters from Qualcomm partitions on the phone disk (keep only p66 = Windows)
# 2) build Windows boot files + BCD on phone ESP (p67) manually (host bcdboot wants EX bins missing in Win10 19041)
$ErrorActionPreference = 'Continue'
$log = "$PSScriptRoot\install_boot_manual.log"
Start-Transcript -Path $log -Force | Out-Null

$disk = Get-Disk | Where-Object { $_.FriendlyName -match 'File-Stor Gadget' -and $_.BusType -eq 'USB' -and $_.PartitionStyle -eq 'GPT' }
if (@($disk).Count -ne 1) { "phone disk not found"; Stop-Transcript; exit 1 }
$n = $disk.Number

"== remove letters from Qualcomm partitions"
foreach ($p in Get-Partition -DiskNumber $n | Where-Object { $_.DriveLetter -and $_.PartitionNumber -ne 66 }) {
  $dl = "$($p.DriveLetter):\"
  mountvol.exe $dl /D
  "p$($p.PartitionNumber) $dl removed (rc=$LASTEXITCODE)"
}
$win = (Get-Partition -DiskNumber $n -PartitionNumber 66).DriveLetter
"windows = ${win}:"

"== assign T: to ESP"
"select disk $n`r`nselect partition 67`r`nassign letter=T`r`nexit" | Out-File "$env:TEMP\lav_dp.txt" -Encoding ascii
diskpart.exe /s "$env:TEMP\lav_dp.txt" | Select-Object -Last 2
if (-not (Test-Path 'T:\')) { "ESP letter failed"; Stop-Transcript; exit 3 }

"== copy boot files"
New-Item -ItemType Directory -Force 'T:\EFI\Microsoft\Boot', 'T:\EFI\Boot' | Out-Null
robocopy.exe "${win}:\Windows\Boot\EFI" 'T:\EFI\Microsoft\Boot' /E /NFL /NDL /NJH /NP | Select-Object -Last 4
robocopy.exe "${win}:\Windows\Boot\Fonts" 'T:\EFI\Microsoft\Boot\Fonts' /E /NFL /NDL /NJH /NP | Select-Object -Last 4
Copy-Item 'T:\EFI\Microsoft\Boot\bootmgfw.efi' 'T:\EFI\Boot\bootaa64.efi' -Force

"== create BCD"
$bcd = 'T:\EFI\Microsoft\Boot\BCD'
if (Test-Path $bcd) { Remove-Item $bcd -Force }
bcdedit.exe /createstore $bcd
bcdedit.exe /store $bcd /create '{bootmgr}' /d 'Windows Boot Manager'
bcdedit.exe /store $bcd /set '{bootmgr}' device partition=T:
bcdedit.exe /store $bcd /set '{bootmgr}' path \EFI\Microsoft\Boot\bootmgfw.efi
bcdedit.exe /store $bcd /set '{bootmgr}' locale ru-RU
bcdedit.exe /store $bcd /set '{bootmgr}' timeout 0
$out = bcdedit.exe /store $bcd /create /d 'Windows 10 ARM64 on Redmi Note 7' /application osloader
$out
$guid = [regex]::Match(($out -join ' '), '\{[0-9a-fA-F-]{36}\}').Value
if (-not $guid) { "no loader guid"; Stop-Transcript; exit 4 }
foreach ($kv in @(
  @('device', "partition=${win}:"), @('osdevice', "partition=${win}:"),
  @('path', '\Windows\system32\winload.efi'), @('systemroot', '\Windows'),
  @('locale', 'ru-RU'), @('testsigning', 'on'), @('nointegritychecks', 'on'),
  @('recoveryenabled', 'no'), @('bootstatuspolicy', 'IgnoreAllFailures'), @('bootmenupolicy', 'Standard'))) {
  bcdedit.exe /store $bcd /set $guid $kv[0] $kv[1] | Out-Null
  "set $($kv[0]) = $($kv[1]) rc=$LASTEXITCODE"
}
bcdedit.exe /store $bcd /set '{bootmgr}' default $guid
bcdedit.exe /store $bcd /set '{bootmgr}' displayorder $guid
bcdedit.exe /store $bcd /enum all

"== ESP tree"
Get-ChildItem 'T:\EFI' -Recurse -Depth 1 -File | Select-Object FullName, Length | Format-Table -AutoSize
"== remove T:"
"select disk $n`r`nselect partition 67`r`nremove letter=T`r`nexit" | Out-File "$env:TEMP\lav_dp.txt" -Encoding ascii
diskpart.exe /s "$env:TEMP\lav_dp.txt" | Select-Object -Last 2
"remaining letters on phone disk:"
Get-Partition -DiskNumber $n | Where-Object DriveLetter | Select-Object PartitionNumber, DriveLetter
"DONE"
Stop-Transcript | Out-Null
