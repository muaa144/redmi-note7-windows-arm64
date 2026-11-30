# Offline tuning of the installed Windows on the phone (WinARM volume exported over USB), elevated.
# Single slow core + home-made storage: switch off heavy background services, Windows Update,
# display-off / sleep timeouts. Every change is logged; nothing outside the WinARM volume is touched.
$ErrorActionPreference = 'Continue'
$log = "$PSScriptRoot\tune_windows.log"
Start-Transcript -Path $log -Force | Out-Null
$w = (Get-Volume -FileSystemLabel WinARM -ErrorAction SilentlyContinue).DriveLetter
if (-not $w) { "WinARM missing"; Stop-Transcript; exit 1 }
if ((Get-Partition -DriveLetter $w | Get-Disk).FriendlyName -notmatch 'File-Stor Gadget') { "$w is not the phone"; Stop-Transcript; exit 2 }

reg.exe load HKLM\LAV_SYS "${w}:\Windows\System32\config\SYSTEM" | Out-Null
reg.exe load HKLM\LAV_SW  "${w}:\Windows\System32\config\SOFTWARE" | Out-Null

"== services -> disabled (Start=4)"
$svc = 'WinDefend','WdNisSvc','WdNisDrv','WdFilter','WdBoot','Sense','SecurityHealthService',
       'WSearch','SysMain','DiagTrack','dmwappushservice','edgeupdate','edgeupdatem','MicrosoftEdgeElevationService',
       'MapsBroker','wuauserv','UsoSvc','WaaSMedicSvc','BITS','DoSvc','NcbService','CDPSvc','WerSvc'
foreach ($s in $svc) {
  $k = "HKLM\LAV_SYS\ControlSet001\Services\$s"
  reg.exe query $k /v Start 2>$null | Out-Null
  if ($LASTEXITCODE -eq 0) { reg.exe add $k /v Start /t REG_DWORD /d 4 /f | Out-Null; "  $s disabled" } else { "  $s (not present)" }
}

"== power: never turn the display off, never sleep, no hibernation"
$base = 'HKLM\LAV_SYS\ControlSet001\Control\Power\User\PowerSchemes'
foreach ($scheme in '381b4222-f694-41f0-9685-ff5bb260df2e','8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c','a1841308-3541-4fab-bc81-f71556f20b4a') {
  foreach ($pair in @(@('7516b95f-f776-4464-8c53-06167f40cc99','3c0bc021-c8a8-4e07-a973-6b14cbcb2b7e'),   # display off
                      @('7516b95f-f776-4464-8c53-06167f40cc99','90959d22-d6a1-49b9-af93-bce885ad335b'),   # adaptive display
                      @('238c9fa8-0aad-41ed-83f4-97be242c8f20','29f6c1db-86da-48c5-9fdb-f2b67b1f44da'),   # sleep after
                      @('238c9fa8-0aad-41ed-83f4-97be242c8f20','9d7815a6-7ee4-497e-8888-515a05f02364'))) { # hibernate after
    $k = "$base\$scheme\$($pair[0])\$($pair[1])"
    reg.exe add $k /v ACSettingIndex /t REG_DWORD /d 0 /f | Out-Null
    reg.exe add $k /v DCSettingIndex /t REG_DWORD /d 0 /f | Out-Null
  }
}
reg.exe add 'HKLM\LAV_SYS\ControlSet001\Control\Power' /v HibernateEnabled /t REG_DWORD /d 0 /f | Out-Null
reg.exe add 'HKLM\LAV_SYS\ControlSet001\Control\Power' /v HibernateEnabledDefault /t REG_DWORD /d 0 /f | Out-Null
"  display/sleep/hibernate timeouts = never, hibernation off"

"== policies: Defender off, no Windows Update, no lock screen, no Edge updates"
reg.exe add 'HKLM\LAV_SW\Policies\Microsoft\Windows Defender' /v DisableAntiSpyware /t REG_DWORD /d 1 /f | Out-Null
reg.exe add 'HKLM\LAV_SW\Policies\Microsoft\Windows Defender\Real-Time Protection' /v DisableRealtimeMonitoring /t REG_DWORD /d 1 /f | Out-Null
reg.exe add 'HKLM\LAV_SW\Policies\Microsoft\Windows\WindowsUpdate\AU' /v NoAutoUpdate /t REG_DWORD /d 1 /f | Out-Null
reg.exe add 'HKLM\LAV_SW\Policies\Microsoft\Windows\Personalization' /v NoLockScreen /t REG_DWORD /d 1 /f | Out-Null
reg.exe add 'HKLM\LAV_SW\Policies\Microsoft\EdgeUpdate' /v UpdateDefault /t REG_DWORD /d 0 /f | Out-Null
reg.exe add 'HKLM\LAV_SW\Microsoft\Windows\CurrentVersion\Policies\System' /v EnableFirstLogonAnimation /t REG_DWORD /d 0 /f | Out-Null
# belt and braces: apply the power plan again from inside Windows at the next logon
reg.exe add 'HKLM\LAV_SW\Microsoft\Windows\CurrentVersion\RunOnce' /v LavPower /t REG_SZ /d 'cmd /c powercfg -change -monitor-timeout-ac 0 & powercfg -change -monitor-timeout-dc 0 & powercfg -change -standby-timeout-ac 0 & powercfg -change -standby-timeout-dc 0 & powercfg -h off' /f | Out-Null
"  done"

[gc]::Collect(); Start-Sleep 1
reg.exe unload HKLM\LAV_SW
reg.exe unload HKLM\LAV_SYS
Write-VolumeCache -DriveLetter $w
"DONE"
Stop-Transcript | Out-Null
