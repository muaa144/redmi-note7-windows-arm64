# Inject LavSDHC driver into WinPE boot.wim and refresh the on-screen diagnostics
$ErrorActionPreference = 'Continue'
$log = "$PSScriptRoot\add_driver_winpe.log"
Start-Transcript -Path $log -Force | Out-Null
$wim = "$PSScriptRoot\winpe\boot.wim"
$mnt = "$PSScriptRoot\winpe\mount"
$pkg = 'C:\lavender-rn7\driver\package\lavsdhc.inf'
New-Item -ItemType Directory -Force $mnt | Out-Null
dism.exe /Cleanup-Wim | Out-Null
dism.exe /Mount-Wim /WimFile:"$wim" /Index:1 /MountDir:"$mnt" | Select-Object -Last 1
if ($LASTEXITCODE -ne 0) { Stop-Transcript; exit 1 }
"== remove older lavsdhc (if any)"
dism.exe /Image:"$mnt" /Get-Drivers | Select-String -Pattern 'oem\d+\.inf' -Context 0,1 | ForEach-Object {
  if ($_.Context.PostContext -match 'lavsdhc') { $n = ($_.Line -split ':')[-1].Trim(); dism.exe /Image:"$mnt" /Remove-Driver /Driver:$n | Select-Object -Last 1 }
}
"== add driver"
dism.exe /Image:"$mnt" /Add-Driver /Driver:"$pkg" /ForceUnsigned
dism.exe /Image:"$mnt" /Get-Drivers | Select-String -Pattern 'lavsdhc' -Context 1,4
"== WinPE crash settings: keep BSOD on screen, show parameters"
reg.exe load HKLM\PE_SYS "$mnt\Windows\System32\config\SYSTEM" | Out-Null
foreach ($cs in 'ControlSet001') {
  reg.exe add "HKLM\PE_SYS\$cs\Control\CrashControl" /v AutoReboot /t REG_DWORD /d 0 /f | Out-Null
  reg.exe add "HKLM\PE_SYS\$cs\Control\CrashControl" /v DisplayParameters /t REG_DWORD /d 1 /f | Out-Null
}
reg.exe query "HKLM\PE_SYS\ControlSet001\Control\CrashControl" /v AutoReboot
[gc]::Collect(); Start-Sleep 1
reg.exe unload HKLM\PE_SYS
$sn = @(
  '@echo off',
  'title LavenderOS x Windows PE',
  'color 0D',
  'mode con cols=60 lines=80',
  'echo   LavSDHC test - Windows PE ARM64 on Redmi Note 7',
  'echo ===== SD HOST (LavSDHC) =====',
  'pnputil /enum-devices /class SDHost',
  'echo ===== DISKS =====',
  'pnputil /enum-devices /class DiskDrive',
  'echo ===== VOLUMES =====',
  'mountvol | find ":\"'
) -join "`r`n"
Set-Content -Path "$mnt\Windows\System32\startnet.cmd" -Value $sn -Encoding ASCII
"== unmount commit"
dism.exe /Unmount-Wim /MountDir:"$mnt" /Commit | Select-Object -Last 1
"unmount exit: $LASTEXITCODE"
Stop-Transcript | Out-Null
