# Update WinPE boot.wim: TargetPath X:\, cmd autostart + on-screen diagnostics (disks, problem devices)
$ErrorActionPreference = 'Continue'
$log = "$PSScriptRoot\fix_winpe.log"
Start-Transcript -Path $log -Force | Out-Null
$wim = "$PSScriptRoot\winpe\boot.wim"
$mnt = "$PSScriptRoot\winpe\mount"
New-Item -ItemType Directory -Force $mnt | Out-Null
dism.exe /Cleanup-Wim | Out-Null
"== mount"
dism.exe /Mount-Wim /WimFile:"$wim" /Index:1 /MountDir:"$mnt"
if ($LASTEXITCODE -ne 0) { Stop-Transcript; exit 1 }
dism.exe /Image:"$mnt" /Set-TargetPath:X:\ | Select-Object -Last 1
$ini = "[LaunchApps]`r`n%SYSTEMROOT%\System32\cmd.exe, /k %SYSTEMROOT%\System32\startnet.cmd`r`n"
Set-Content -Path "$mnt\Windows\System32\winpeshl.ini" -Value $ini -Encoding ASCII
$sn = @(
  '@echo off',
  'title LavenderOS x Windows PE',
  'color 0D',
  'mode con cols=60 lines=200',
  'echo.',
  'echo   Windows PE ARM64 on Redmi Note 7 (lavender)',
  'echo   UEFI: Project Silicium   Setup: project lavender rn7',
  'ver',
  'echo.',
  'echo ===== DISKS =====',
  'echo list disk> X:\dp.txt',
  'echo list volume>> X:\dp.txt',
  'diskpart /s X:\dp.txt',
  'echo.',
  'echo ===== STORAGE / SD DEVICES =====',
  'pnputil /enum-devices /class SDHost',
  'pnputil /enum-devices /class DiskDrive',
  'echo.',
  'echo ===== PROBLEM DEVICES =====',
  'pnputil /enum-devices /problem'
) -join "`r`n"
Set-Content -Path "$mnt\Windows\System32\startnet.cmd" -Value $sn -Encoding ASCII
Get-Content "$mnt\Windows\System32\startnet.cmd"
"== unmount commit"
dism.exe /Unmount-Wim /MountDir:"$mnt" /Commit | Select-Object -Last 1
"unmount exit: $LASTEXITCODE"
Get-Item $wim | Select-Object Name, Length, LastWriteTime
Stop-Transcript | Out-Null
