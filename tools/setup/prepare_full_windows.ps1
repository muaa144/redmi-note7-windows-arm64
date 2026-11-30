# Prepare the INSTALLED Windows 10 Pro ARM64 on the phone (p66 exported as WinARM, p67 as ESP):
#   inject LavSDHC driver, unattend.xml (skip OOBE, autologon), crash settings, make it the BCD default.
$ErrorActionPreference = 'Continue'
$log = "$PSScriptRoot\prepare_full_windows.log"
Start-Transcript -Path $log -Force | Out-Null
$w = (Get-Volume -FileSystemLabel WinARM -ErrorAction SilentlyContinue).DriveLetter
$e = (Get-Volume -FileSystemLabel ESP -ErrorAction SilentlyContinue).DriveLetter
"WinARM=$w ESP=$e"
if (-not $w -or -not $e) { "phone volumes missing"; Stop-Transcript; exit 1 }
foreach ($l in $w, $e) { if ((Get-Partition -DriveLetter $l | Get-Disk).FriendlyName -notmatch 'File-Stor Gadget') { "$l is not the phone"; Stop-Transcript; exit 2 } }

"== full diagnostic dump -> windows\phone_dump (every TWRP visit; analysed on the PC, see evtx_timeline.ps1)"
# everything collect_all_logs.ps1 takes: all event logs, boot traces, WER, registry exports and
# C:\lav\blackbox.log (the LavTouch on-disk log). Read-only towards the phone; the last 6 dumps are kept.
try {
  $dumpRoot = "$PSScriptRoot\phone_dump"
  $dump = "$dumpRoot\{0:yyyyMMdd_HHmmss}" -f (Get-Date)
  & "$PSScriptRoot\collect_all_inner.ps1" -W $w -Out $dump
  if (Test-Path "$dump\_done.txt") {
    $dump | Set-Content "$dumpRoot\current.txt"
    "full dump saved: $dump ($((Get-ChildItem $dump -Recurse -File -Force | Measure-Object).Count) files)"
    Get-ChildItem $dumpRoot -Directory | Sort-Object Name -Descending | Select-Object -Skip 6 | ForEach-Object { Remove-Item $_.FullName -Recurse -Force -ErrorAction SilentlyContinue }
  } else { "full dump FAILED (no _done.txt)" }
} catch { "full dump FAILED: $($_.Exception.Message)" }

"== phone logs -> windows\phone_logs (event logs, setupapi, driver registry state; analysed on the PC)"
$pl = "$PSScriptRoot\phone_logs\{0:yyyyMMdd_HHmmss}" -f (Get-Date)
New-Item -ItemType Directory -Force $pl | Out-Null
robocopy "${w}:\Windows\System32\winevt\Logs" "$pl\evtx" System.evtx Application.evtx "Microsoft-Windows-Kernel-PnP%4*.evtx" "Microsoft-Windows-CodeIntegrity%4Operational.evtx" "Microsoft-Windows-Kernel-Boot%4Operational.evtx" "Microsoft-Windows-DeviceSetupManager%4Admin.evtx" "Microsoft-Windows-UserPnp%4*.evtx" "Microsoft-Windows-Diagnostics-Performance%4Operational.evtx" "Microsoft-Windows-Winlogon%4Operational.evtx" "Microsoft-Windows-Shell-Core%4Operational.evtx" "Microsoft-Windows-User Profile Service%4Operational.evtx" "Microsoft-Windows-AppReadiness%4*.evtx" "Microsoft-Windows-GroupPolicy%4Operational.evtx" "Microsoft-Windows-AppXDeploymentServer%4Operational.evtx" /B /R:0 /W:0 /NP /NFL /NDL | Out-Null
robocopy "${w}:\Windows\INF" "$pl\INF" setupapi*.log /B /R:0 /W:0 /NP /NFL /NDL | Out-Null
robocopy "${w}:\Windows\Minidump" "$pl\Minidump" /E /B /R:0 /W:0 /NP /NFL /NDL | Out-Null
if (Test-Path "${w}:\Windows\MEMORY.DMP") { "MEMORY.DMP on the phone: $((Get-Item "${w}:\Windows\MEMORY.DMP").Length) bytes (not copied)" | Set-Content "$pl\memory_dmp.txt" }
reg.exe load HKLM\LAV_LOG "${w}:\Windows\System32\config\SYSTEM" | Out-Null
if ($LASTEXITCODE -eq 0) {
  foreach ($k in 'Services\lavtouch','Services\vhf','Services\lavsdhc','Enum\ACPI\LAVT0001','Enum\ACPI\LAVS0001','Enum\VHF','Enum\HID') {
    reg.exe query "HKLM\LAV_LOG\ControlSet001\$k" /s 2>&1 | Set-Content ("$pl\reg_" + ($k -replace '\\','_') + '.txt') -Encoding UTF8
  }
  [gc]::Collect(); Start-Sleep 1
  reg.exe unload HKLM\LAV_LOG | Out-Null
}
foreach ($f in Get-ChildItem "$pl\evtx" -Filter *.evtx -ErrorAction SilentlyContinue) {
  try {
    Get-WinEvent -Path $f.FullName -MaxEvents 600 -ErrorAction Stop |
      ForEach-Object { '{0:yyyy-MM-dd HH:mm:ss} {1,5} {2,-11} {3} | {4}' -f $_.TimeCreated, $_.Id, $_.LevelDisplayName, $_.ProviderName, (($_.Message -replace '\s+', ' ')) } |
      Set-Content ("$pl\" + $f.BaseName + '.txt') -Encoding UTF8
  } catch { "(no events / unreadable: $($_.Exception.Message))" | Set-Content ("$pl\" + $f.BaseName + '.txt') }
}
"phone logs saved: $pl ($((Get-ChildItem $pl -Recurse -File | Measure-Object).Count) files)"

"== registry health check"
$cfg = "${w}:\Windows\System32\config"
reg.exe load HKLM\LAV_TEST "$cfg\SOFTWARE" | Out-Null
$ok = ($LASTEXITCODE -eq 0)
[gc]::Collect(); Start-Sleep 1
if ($ok) { reg.exe unload HKLM\LAV_TEST | Out-Null }
"SOFTWARE hive loads: $ok"
if (-not $ok) {
  "restoring pristine hives"
  Get-ChildItem "$PSScriptRoot\hives_pristine\config" -File | ForEach-Object { Copy-Item $_.FullName (Join-Path $cfg $_.Name) -Force -ErrorAction SilentlyContinue }
}

"== driver (remove old lavsdhc packages first)"
dism.exe /Image:"${w}:\" /Get-Drivers | Select-String -Pattern 'oem\d+\.inf' -Context 0,1 | ForEach-Object {
  if ($_.Context.PostContext -match 'lavsdhc') { $n = ($_.Line -split ':')[-1].Trim(); "removing $n"; dism.exe /Image:"${w}:\" /Remove-Driver /Driver:$n | Select-Object -Last 1 }
}
dism.exe /Image:"${w}:\" /Add-Driver /Driver:"C:\lavender-rn7\driver\package\lavsdhc.inf" /ForceUnsigned
dism.exe /Image:"${w}:\" /Get-Drivers | Select-String -Pattern 'lavsdhc' -Context 1,2
# the boot-start service always loads System32\drivers\lavsdhc.sys: make sure it IS the new build
$pkg = "C:\lavender-rn7\driver\package\lavsdhc.sys"
$sys = "${w}:\Windows\System32\drivers\lavsdhc.sys"
$hp = (Get-FileHash $pkg).Hash
$hs = if (Test-Path $sys) { (Get-FileHash $sys).Hash } else { 'none' }
if ($hp -ne $hs) { "drivers\lavsdhc.sys was old ($($hs.Substring(0,8))) -> overwriting"; Copy-Item $pkg $sys -Force }
"lavsdhc.sys in image matches package: $(((Get-FileHash $sys).Hash) -eq $hp)"
# PnP reinstalls the device from the driver store (oem0 = old build): refresh every stored copy too
Get-ChildItem "${w}:\Windows\System32\DriverStore\FileRepository" -Directory -Filter 'lavsdhc.inf_*' -ErrorAction SilentlyContinue | ForEach-Object {
  $f = Join-Path $_.FullName 'lavsdhc.sys'
  if ((Test-Path $f) -and ((Get-FileHash $f).Hash -ne $hp)) {
    takeown.exe /F $f /A | Out-Null; icacls.exe $f /grant '*S-1-5-32-544:F' | Out-Null
    Copy-Item $pkg $f -Force
    "driver store copy refreshed: $($_.Name) matches=$(((Get-FileHash $f).Hash) -eq $hp)"
  }
}

"== LavTouch (NT36672A touchscreen, ACPI\LAVT0001) - WDM 0.2.x, kd logging (LAVTOUCH: lines)"
$tp = "C:\lavender-rn7\driver\package_lavtouch"
if (Test-Path "$tp\lavtouch.inf") {
  dism.exe /Image:"${w}:\" /Add-Driver /Driver:"$tp\lavtouch.inf" /ForceUnsigned | Select-Object -Last 2
  $th = (Get-FileHash "$tp\lavtouch.sys").Hash
  Get-ChildItem "${w}:\Windows\System32\DriverStore\FileRepository" -Directory -Filter 'lavtouch.inf_*' -ErrorAction SilentlyContinue | ForEach-Object {
    $f = Join-Path $_.FullName 'lavtouch.sys'
    if ((Test-Path $f) -and ((Get-FileHash $f).Hash -ne $th)) {
      takeown.exe /F $f /A | Out-Null; icacls.exe $f /grant '*S-1-5-32-544:F' | Out-Null
      Copy-Item "$tp\lavtouch.sys" $f -Force
    }
    "lavtouch store copy $($_.Name) matches=$(((Get-FileHash $f).Hash) -eq $th)"
  }
  $ts = "${w}:\Windows\System32\drivers\lavtouch.sys"
  if ((Test-Path $ts) -and ((Get-FileHash $ts).Hash -ne $th)) {
    takeown.exe /F $ts /A | Out-Null; icacls.exe $ts /grant '*S-1-5-32-544:F' | Out-Null
    Copy-Item "$tp\lavtouch.sys" $ts -Force
  }
  if (Test-Path $ts) { "lavtouch.sys in drivers matches=$(((Get-FileHash $ts).Hash) -eq $th)" }
}

"== unattend"
New-Item -ItemType Directory -Force "${w}:\Windows\Panther" | Out-Null
Copy-Item "$PSScriptRoot\unattend.xml" "${w}:\Windows\Panther\unattend.xml" -Force
Get-Item "${w}:\Windows\Panther\unattend.xml" | Select-Object FullName, Length

"== crash settings"
reg.exe load HKLM\LAV_SYS "${w}:\Windows\System32\config\SYSTEM" | Out-Null
reg.exe add "HKLM\LAV_SYS\ControlSet001\Control\CrashControl" /v AutoReboot /t REG_DWORD /d 0 /f | Out-Null
reg.exe add "HKLM\LAV_SYS\ControlSet001\Control\CrashControl" /v DisplayParameters /t REG_DWORD /d 1 /f | Out-Null
reg.exe query "HKLM\LAV_SYS\ControlSet001\Control\CrashControl" /v AutoReboot
# Windows on the phone sees the whole eMMC: never give drive letters to the Qualcomm FAT
# partitions (modem/dsp/...) - it wrote System Volume Information into modem.
reg.exe add "HKLM\LAV_SYS\ControlSet001\Services\mountmgr" /v NoAutoMount /t REG_DWORD /d 1 /f | Out-Null
# kernel debugger: show every DbgPrint (LavSDHC/LavTrace messages) in the host kd log
reg.exe add "HKLM\LAV_SYS\ControlSet001\Control\Session Manager\Debug Print Filter" /v DEFAULT /t REG_DWORD /d 0xFFFFFFFF /f | Out-Null
$md = 'HKLM:\LAV_SYS\MountedDevices'
if (Test-Path $md) {
  (Get-Item $md).Property | Where-Object { $_ -match '^\\DosDevices\\[D-Z]:$' } | ForEach-Object {
    Remove-ItemProperty -Path $md -Name $_ -ErrorAction SilentlyContinue; "MountedDevices: removed $_"
  }
}
"NoAutoMount set"
# Multi-core: the CPUs never wake up from WFI on this firmware, so tell the kernel never to idle
# (Processor power management > "Processor idle disable" = 1): idle threads spin instead of WFI.
foreach ($scheme in '381b4222-f694-41f0-9685-ff5bb260df2e','8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c','a1841308-3541-4fab-bc81-f71556f20b4a') {
  $k = "HKLM\LAV_SYS\ControlSet001\Control\Power\User\PowerSchemes\$scheme\54533251-82be-4824-96c1-47b60b740d00\5d76a2ca-e8c0-402f-a133-2158492d58ad"
  reg.exe add $k /v ACSettingIndex /t REG_DWORD /d 1 /f | Out-Null
  reg.exe add $k /v DCSettingIndex /t REG_DWORD /d 1 /f | Out-Null
}
"IDLEDISABLE=1 set (processor idle disabled)"
# Speed: Windows enters the firmware (SMC, Spectre-v2/BTI workaround) on every user->kernel entry
# (ntoskrnl FrontendBtiSmcKi*Handler). Turn the CVE-2017-5715/5754 mitigations off (bits 0|1).
$mm = 'HKLM\LAV_SYS\ControlSet001\Control\Session Manager\Memory Management'
reg.exe add $mm /v FeatureSettingsOverride /t REG_DWORD /d 3 /f | Out-Null
reg.exe add $mm /v FeatureSettingsOverrideMask /t REG_DWORD /d 3 /f | Out-Null
"FeatureSettingsOverride=3 (Spectre v2 SMC mitigation off)"
# KMDF runtime check (2026-11-02: kd showed neither WDFLDR.SYS nor Wdf01000.sys loaded, and
# lavtouch.sys - which imports WDFLDR - failed with 0xC0000018)
foreach ($f in 'Wdf01000.sys','WDFLDR.SYS','vhf.sys') {
  $p = "${w}:\Windows\System32\drivers\$f"
  if (Test-Path $p) { "KMDF file $f : $((Get-Item $p).Length) bytes, ver $((Get-Item $p).VersionInfo.FileVersion)" } else { "KMDF file $f : MISSING" }
}
foreach ($s in 'Wdf01000','WdfLdr') {
  $q = reg.exe query "HKLM\LAV_SYS\ControlSet001\Services\$s" 2>$null
  "KMDF service $s : " + (($q | Select-String -Pattern 'Start|ImagePath|Group|Type ') -join ' | ')
}
# LavTouch resumed: demand start (PnP loads it for ACPI\LAVT0001)
reg.exe query 'HKLM\LAV_SYS\ControlSet001\Services\lavtouch' /v Start 2>$null | Out-Null
if ($LASTEXITCODE -eq 0) { reg.exe add 'HKLM\LAV_SYS\ControlSet001\Services\lavtouch' /v Start /t REG_DWORD /d 3 /f | Out-Null; "lavtouch service enabled (Start=3)" }
# Windows Setup interrupted by a crash leaves ChildCompletion\setup.exe = 1 ("running") and then shows
# "The computer restarted unexpectedly..." forever. 3 = completed -> windeploy continues to OOBE.
$cc = 'HKLM:\LAV_SYS\Setup\Status\ChildCompletion'
if ((Test-Path $cc) -and ((Get-ItemProperty $cc -ErrorAction SilentlyContinue).'setup.exe' -eq 1)) {
  Set-ItemProperty -Path $cc -Name 'setup.exe' -Value 3 -Type DWord; "ChildCompletion setup.exe 1 -> 3 (setup unblocked)"
}
"ChildCompletion setup.exe = $((Get-ItemProperty $cc -ErrorAction SilentlyContinue).'setup.exe')"
# No touch / no power key in Windows yet -> every shutdown is a hard reset -> the NTFS dirty bit
# starts a long "Scanning and repairing drive" on every boot. Exclude C: from autochk (= chkntfs /x C:);
# NTFS log replay at mount still keeps the volume consistent.
reg.exe add "HKLM\LAV_SYS\ControlSet001\Control\Session Manager" /v BootExecute /t REG_MULTI_SZ /d "autocheck autochk /k:C *" /f | Out-Null
"autochk: C: excluded (no boot-time disk scan after hard resets)"
# Speed (slow eMMC, no network): background disk hogs seen in kd during the black screen after
# "Welcome" - telemetry, Superfetch, search indexer, Edge updater. Disabled, not removed.
foreach ($svc in 'DiagTrack','dmwappushservice','SysMain','WSearch','edgeupdate','edgeupdatem','MapsBroker') {
  reg.exe query "HKLM\LAV_SYS\ControlSet001\Services\$svc" /v Start 2>$null | Out-Null
  if ($LASTEXITCODE -eq 0) { reg.exe add "HKLM\LAV_SYS\ControlSet001\Services\$svc" /v Start /t REG_DWORD /d 4 /f | Out-Null; "service $svc disabled" }
}
[gc]::Collect(); Start-Sleep 1
reg.exe unload HKLM\LAV_SYS

"== speed: policies (SOFTWARE hive) + first-logon installers"
reg.exe load HKLM\LAV_SW "${w}:\Windows\System32\config\SOFTWARE" | Out-Null
reg.exe add 'HKLM\LAV_SW\Policies\Microsoft\Windows\OneDrive' /v DisableFileSyncNGSC /t REG_DWORD /d 1 /f | Out-Null
reg.exe add 'HKLM\LAV_SW\Policies\Microsoft\Windows\DataCollection' /v AllowTelemetry /t REG_DWORD /d 0 /f | Out-Null
reg.exe add 'HKLM\LAV_SW\Policies\Microsoft\Windows\AppCompat' /v AITEnable /t REG_DWORD /d 0 /f | Out-Null
reg.exe add 'HKLM\LAV_SW\Policies\Microsoft\Windows\AppCompat' /v DisableInventory /t REG_DWORD /d 1 /f | Out-Null
reg.exe add 'HKLM\LAV_SW\Policies\Microsoft\Windows\Windows Search' /v AllowCortana /t REG_DWORD /d 0 /f | Out-Null
reg.exe add 'HKLM\LAV_SW\Policies\Microsoft\EdgeUpdate' /v UpdateDefault /t REG_DWORD /d 0 /f | Out-Null
reg.exe delete 'HKLM\LAV_SW\Microsoft\Windows\CurrentVersion\Run' /v OneDriveSetup /f 2>$null | Out-Null
# visible CPU benchmark / stability test at logon (no touch or mouse yet)
New-Item -ItemType Directory -Force "${w}:\lav" | Out-Null
Copy-Item "$PSScriptRoot\lav_cpu_test.ps1" "${w}:\lav\lav_cpu_test.ps1" -Force
# 2026-11-02: 30 min stable at max clocks -> no longer started at logon (C:\lav\lav_cpu_test.ps1 stays)
reg.exe delete 'HKLM\LAV_SW\Microsoft\Windows\CurrentVersion\Run' /v LavCpuTest /f 2>$null | Out-Null
"LavCpuTest autostart removed"
[gc]::Collect(); Start-Sleep 1
reg.exe unload HKLM\LAV_SW
"policies: OneDrive off, telemetry 0, compat appraiser/inventory off, Edge auto-update off"
# OneDriveSetup also sits in every user's Run key (and in the default profile for new users)
Get-ChildItem "${w}:\Users" -Directory -ErrorAction SilentlyContinue | ForEach-Object {
  $nt = Join-Path $_.FullName 'NTUSER.DAT'
  if (Test-Path $nt -PathType Leaf) {
    reg.exe load HKLM\LAV_U "$nt" 2>$null | Out-Null
    if ($LASTEXITCODE -eq 0) {
      reg.exe delete 'HKLM\LAV_U\Software\Microsoft\Windows\CurrentVersion\Run' /v OneDriveSetup /f 2>$null | Out-Null
      reg.exe delete 'HKLM\LAV_U\Software\Microsoft\Windows\CurrentVersion\Run' /v OneDrive /f 2>$null | Out-Null
      # software-rendered UI (Basic Display + WARP on the CPU): drop animations, transparency, shadows
      reg.exe add 'HKLM\LAV_U\Software\Microsoft\Windows\CurrentVersion\Explorer\VisualEffects' /v VisualFXSetting /t REG_DWORD /d 2 /f | Out-Null
      reg.exe add 'HKLM\LAV_U\Control Panel\Desktop' /v UserPreferencesMask /t REG_BINARY /d 9012038010000000 /f | Out-Null
      reg.exe add 'HKLM\LAV_U\Control Panel\Desktop' /v DragFullWindows /t REG_SZ /d 0 /f | Out-Null
      reg.exe add 'HKLM\LAV_U\Control Panel\Desktop' /v FontSmoothing /t REG_SZ /d 2 /f | Out-Null
      reg.exe add 'HKLM\LAV_U\Control Panel\Desktop\WindowMetrics' /v MinAnimate /t REG_SZ /d 0 /f | Out-Null
      reg.exe add 'HKLM\LAV_U\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize' /v EnableTransparency /t REG_DWORD /d 0 /f | Out-Null
      reg.exe add 'HKLM\LAV_U\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced' /v TaskbarAnimations /t REG_DWORD /d 0 /f | Out-Null
      reg.exe add 'HKLM\LAV_U\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced' /v ListviewShadow /t REG_DWORD /d 0 /f | Out-Null
      reg.exe add 'HKLM\LAV_U\Software\Microsoft\Windows\DWM' /v EnableAeroPeek /t REG_DWORD /d 0 /f | Out-Null
      "user $($_.Name): visual effects off (animations, transparency, shadows)"
      [gc]::Collect(); Start-Sleep 1
      reg.exe unload HKLM\LAV_U | Out-Null
      "user $($_.Name): OneDrive autostart removed"
    }
  }
}
# CompatTelRunner (Compatibility Appraiser) scans the whole disk after logon: rename it out of the way
$ctr = "${w}:\Windows\System32\CompatTelRunner.exe"
if (Test-Path $ctr) {
  takeown.exe /f $ctr | Out-Null; icacls.exe $ctr /grant '*S-1-5-32-544:F' | Out-Null
  Rename-Item $ctr 'CompatTelRunner.exe.lavoff' -Force -ErrorAction SilentlyContinue
  "CompatTelRunner.exe renamed: $(-not (Test-Path $ctr))"
}

"== AppX StateRepository (2026-11-13: both .srd databases corrupt since the first boots - zero-filled"
"   pages after a hard power-off - so every logon waited 20 x 16 s for PreRegisterAllInboxPackages)"
# one-shot, on windows\fix_staterepo.flag: move the databases aside; Windows creates fresh ones on
# the next boot and re-registers the inbox packages (first logon after this is slow once)
$ar = "${w}:\ProgramData\Microsoft\Windows\AppRepository"
# every visit: SQLite integrity check of local copies (WSL python); corrupt again => same reset
$chk = "$PSScriptRoot\staterepo_check"
Remove-Item $chk -Recurse -Force -ErrorAction SilentlyContinue
& robocopy.exe $ar $chk 'StateRepository-*' /B /COPY:DT /R:0 /W:0 /NP /NFL /NDL /NJH /NJS | Out-Null
attrib.exe -r -s -h "$chk\*" 2>&1 | Out-Null
$wp = '/mnt/' + $PSScriptRoot.Substring(0, 1).ToLower() + ($PSScriptRoot.Substring(2) -replace '\\', '/')
$srd = @(& wsl.exe -d Ubuntu-24.04 -u root -- python3 "$wp/srd_check.py" "$wp/staterepo_check" 2>$null | Where-Object { $_ -match '^SRD ' })
$srd | ForEach-Object { "StateRepository check: $_" }
if ($srd.Count -eq 0) { "StateRepository check: not run (WSL unavailable)" }
if ($srd -match '^SRD CORRUPT') { New-Item -ItemType File -Force "$PSScriptRoot\fix_staterepo.flag" | Out-Null }
if (Test-Path "$PSScriptRoot\fix_staterepo.flag") {
  $bad = "$ar\lavbad_{0:yyyyMMdd_HHmmss}" -f (Get-Date)
  & robocopy.exe $ar $bad 'StateRepository-*' /B /MOV /COPYALL /R:0 /W:0 /NP /NFL /NDL /NJH /NJS | Out-Null
  $left = @(Get-ChildItem $ar -Filter 'StateRepository-*' -File -Force -ErrorAction SilentlyContinue).Count
  $moved = @(Get-ChildItem $bad -Force -ErrorAction SilentlyContinue).Count
  "StateRepository reset: moved $moved files to $bad, still in place: $left (robocopy rc=$LASTEXITCODE)"
  if ($left -eq 0 -and $moved -gt 0) { Remove-Item "$PSScriptRoot\fix_staterepo.flag" -Force }
} else { "StateRepository reset: no flag, skipped" }
# clean shutdown from the desktop (hard power-offs are what corrupted the databases)
try {
  $pd = "${w}:\Users\Public\Desktop"
  $ws = New-Object -ComObject WScript.Shell
  foreach ($s in @(@('Shutdown', '/s /t 0', 27), @('Restart', '/r /t 0', 238))) {
    $lnk = $ws.CreateShortcut("$pd\$($s[0]).lnk")
    $lnk.TargetPath = 'C:\Windows\System32\shutdown.exe'; $lnk.Arguments = $s[1]
    $lnk.IconLocation = "C:\Windows\System32\shell32.dll,$($s[2])"; $lnk.Save()
  }
  "desktop shortcuts: Shutdown, Restart -> $(@(Get-ChildItem $pd -Filter *.lnk -Force | Where-Object Name -match 'Shutdown|Restart').Count) files"
} catch { "desktop shortcuts failed: $($_.Exception.Message)" }

"== BCD: installed Windows becomes default"
$bcd = "${e}:\EFI\Microsoft\Boot\BCD"
bcdedit.exe /store $bcd /default '{f9ddffcd-d5f2-11f1-af78-3cefa5c5bad0}'
bcdedit.exe /store $bcd /set '{f9ddffcd-d5f2-11f1-af78-3cefa5c5bad0}' bootuxdisabled off
bcdedit.exe /store $bcd /set '{f9ddffcd-d5f2-11f1-af78-3cefa5c5bad0}' disabledynamictick yes
# LavWFI UEFI images (Mu-lav-wfi-cN.img) decide the core count through the MADT: no numproc in BCD.
bcdedit.exe /store $bcd /deletevalue '{f9ddffcd-d5f2-11f1-af78-3cefa5c5bad0}' numproc 2>$null | Out-Null
"numproc removed (core count comes from the UEFI MADT)"
"== kernel debugger: KDNET over USB-EEM (DWC3 0x0A800000 = DBG2 entry 1 in the Mu-lav-wfi images)"
# host: windbg -k net:port=50005,key=your.kdnet.key.here   (USB cable to the PC; no host = Windows boots normally)
# this BCD (made by bcdboot for the phone) has no {dbgsettings} object: create it, and also put the
# settings directly on the Windows loader entry so they apply whatever the inherit chain is
bcdedit.exe /store $bcd /enum '{dbgsettings}' 2>$null | Out-Null
if ($LASTEXITCODE -ne 0) { bcdedit.exe /store $bcd /create '{dbgsettings}' /d "Debugger Settings" }
foreach ($o in '{dbgsettings}', '{f9ddffcd-d5f2-11f1-af78-3cefa5c5bad0}') {
  bcdedit.exe /store $bcd /set $o debugtype NET
  bcdedit.exe /store $bcd /set $o hostip 169.254.255.255
  bcdedit.exe /store $bcd /set $o port 50005
  bcdedit.exe /store $bcd /set $o key your.kdnet.key.here
  bcdedit.exe /store $bcd /set $o busparams 1
  # 2026-11-14: the ~60 s with only the logo on screen is the kernel bringing up this debugger
  # transport (measured: kernel clock starts ~5-14 s after the UEFI, the debugger connects ~57 s
  # later, always with a 169.254.x.x address = DHCP was tried and timed out). No DHCP server exists
  # on the USB link, so go straight to the link-local address.
  bcdedit.exe /store $bcd /set $o dhcp No
}
if (Test-Path "$PSScriptRoot\kd_off.flag") {
  bcdedit.exe /store $bcd /set '{f9ddffcd-d5f2-11f1-af78-3cefa5c5bad0}' debug off; "kernel debugger OFF (kd_off.flag)"
} else {
  bcdedit.exe /store $bcd /set '{f9ddffcd-d5f2-11f1-af78-3cefa5c5bad0}' debug on
}
bcdedit.exe /store $bcd /enum '{dbgsettings}'
bcdedit.exe /store $bcd /enum '{f9ddffcd-d5f2-11f1-af78-3cefa5c5bad0}' | Select-String -Pattern 'dynamictick|numproc|debug|hostip|port|key|busparams|inherit'
bcdedit.exe /store $bcd /enum '{bootmgr}' | Select-String -Pattern 'default|timeout'
# Adreno 512 stage 1 (render-only qcdxkm trial): packages, gate, one-shot trial boot entry.
# Runs only when windows\gpu_stage1.flag exists; the other gpu_*.flag files select what it does
# (see prepare_gpu_fragment.ps1). Without the flag nothing GPU-related is touched.
if (Test-Path "$PSScriptRoot\gpu_stage1.flag") {
  try { & "$PSScriptRoot\prepare_gpu_fragment.ps1" -W $w -E $e } catch { "GPU stage 1 fragment FAILED: $($_.Exception.Message)" }
  # hibernation / fast startup off: after resume from S4 TrustZone has lost the zap while the drivers believe it is loaded
  reg.exe load HKLM\LAV_PWR "${w}:\Windows\System32\config\SYSTEM" | Out-Null
  if ($LASTEXITCODE -eq 0) {
    reg.exe add 'HKLM\LAV_PWR\ControlSet001\Control\Power' /v HibernateEnabled /t REG_DWORD /d 0 /f | Out-Null
    reg.exe add 'HKLM\LAV_PWR\ControlSet001\Control\Session Manager\Power' /v HiberbootEnabled /t REG_DWORD /d 0 /f | Out-Null
    reg.exe add 'HKLM\LAV_PWR\ControlSet001\Control\Power' /v PlatformAoAcOverride /t REG_DWORD /d 0 /f | Out-Null
    [gc]::Collect(); Start-Sleep 1; reg.exe unload HKLM\LAV_PWR | Out-Null
    "power: hibernation, fast startup and modern standby off"
  }
}
Write-VolumeCache -DriveLetter $w
Write-VolumeCache -DriveLetter $e
"DONE"
Stop-Transcript | Out-Null
