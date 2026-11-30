# Install Windows 10 Pro ARM64 onto Redmi Note 7 (partitions exported over USB: WinARM = OS, ESP = boot)
$ErrorActionPreference = 'Continue'
$log = "$PSScriptRoot\install_windows.log"
Start-Transcript -Path $log -Force | Out-Null

$esd = 'C:\lavender-rn7\downloads\win10arm64\win10_arm64_ru.esd'
$win = (Get-Volume -FileSystemLabel 'WinARM').DriveLetter
$esp = (Get-Volume -FileSystemLabel 'ESP').DriveLetter
"Windows -> ${win}:   ESP -> ${esp}:"
if (-not $win -or -not $esp) { "phone volumes not found"; Stop-Transcript; exit 1 }
# safety: both volumes must live on the phone's USB gadget disks
foreach ($l in $win, $esp) {
  $d = Get-Partition -DriveLetter $l | Get-Disk
  if ($d.BusType -ne 'USB' -or $d.FriendlyName -notmatch 'File-Stor Gadget') { "volume ${l}: is not the phone ($($d.FriendlyName)) - abort"; Stop-Transcript; exit 2 }
}

"== DISM apply (index 6 = Windows 10 Pro) $(Get-Date)"
dism.exe /Apply-Image /ImageFile:"$esd" /Index:6 /ApplyDir:"${win}:\"
"dism exit: $LASTEXITCODE  $(Get-Date)"
if ($LASTEXITCODE -ne 0) { Stop-Transcript; exit 3 }

"== bcdboot"
bcdboot.exe "${win}:\Windows" /s "${esp}:" /f UEFI
"bcdboot exit: $LASTEXITCODE"

$bcd = "${esp}:\EFI\Microsoft\Boot\BCD"
"== BCD tweaks"
bcdedit.exe /store $bcd /set "{default}" testsigning on
bcdedit.exe /store $bcd /set "{default}" nointegritychecks on
bcdedit.exe /store $bcd /set "{default}" recoveryenabled no
bcdedit.exe /store $bcd /set "{default}" bootstatuspolicy IgnoreAllFailures
bcdedit.exe /store $bcd /set "{bootmgr}" displaybootmenu no
bcdedit.exe /store $bcd /enum all | Select-String -Pattern 'identifier|device|path|description|testsigning|nointegrity|recovery'

"== ESP"
Get-ChildItem "${esp}:\EFI" -Recurse -Depth 2 | Select-Object FullName | Format-Table -AutoSize
"DONE $(Get-Date)"
Stop-Transcript | Out-Null
