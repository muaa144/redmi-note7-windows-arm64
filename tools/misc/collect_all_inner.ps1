# Elevated part of collect_all_logs.ps1: copy every diagnostic artefact from the exported Windows
# volume of the phone to $Out. Read-only towards the phone (hives are loaded from the local copies).
param([string]$W, [string]$Out)
$ErrorActionPreference = 'Continue'
New-Item -ItemType Directory -Force $Out | Out-Null
$log = "$Out\_collect.log"
function L($s) { "$(Get-Date -Format HH:mm:ss) $s" | Add-Content $log -Encoding UTF8 }
function RC($src, $dst, [string[]]$files = @(), [switch]$Flat) {
  if (-not (Test-Path -LiteralPath $src)) { L "missing  $src"; return }
  $a = @($src, $dst) + $files + @('/B', '/COPY:DT', '/DCOPY:T', '/R:0', '/W:0', '/NP', '/NFL', '/NDL', '/NJH', '/NJS', '/XJ')
  if (-not $Flat) { $a += '/E' }
  & robocopy.exe @a | Out-Null
  L "rc=$LASTEXITCODE  $src"
}
$r = "${W}:"
L "start, volume $r"

# --- event logs, boot traces, diagnostics
RC "$r\Windows\System32\winevt\Logs" "$Out\evtx"
RC "$r\Windows\System32\WDI" "$Out\WDI"
RC "$r\Windows\System32\LogFiles" "$Out\LogFiles"
RC "$r\Windows\Logs" "$Out\WinLogs"
RC "$r\Windows\Prefetch" "$Out\Prefetch"
RC "$r\Windows\Panther" "$Out\Panther"
RC "$r\Windows\INF" "$Out\INF" @('setupapi*.log') -Flat
RC "$r\Windows\Minidump" "$Out\Minidump"
RC "$r\Windows\LiveKernelReports" "$Out\LiveKernelReports"
RC "$r\Windows\debug" "$Out\debug"
RC "$r\Windows\System32\SleepStudy" "$Out\SleepStudy"
RC "$r\Windows\System32\Tasks" "$Out\Tasks"
RC "$r\Windows\System32\SRU" "$Out\SRU"
RC "$r\Windows\appcompat\Programs" "$Out\appcompat"
RC "$r\Windows\Temp" "$Out\WinTemp" @('*.log', '*.txt', '*.etl')
RC "$r\Windows" "$Out\WinRoot" @('ntbtlog.txt', 'WindowsUpdate.log', 'setupact.log', 'setuperr.log', '*.log') -Flat
RC "$r\Windows\SoftwareDistribution" "$Out\SoftwareDistribution" @('ReportingEvents.log') -Flat
RC "$r\ProgramData\Microsoft\Windows\WER" "$Out\WER"
RC "$r\ProgramData\Microsoft\Windows Defender\Support" "$Out\DefenderSupport"
RC "$r\ProgramData\USOShared\Logs" "$Out\USOLogs"
RC "$r\lav" "$Out\lav"

# --- registry hives (with their transaction logs, so the local copy can replay them)
RC "$r\Windows\System32\config" "$Out\hives" @('SYSTEM*', 'SOFTWARE*', 'DEFAULT*') -Flat
$users = @()
foreach ($u in (Get-ChildItem "$r\Users" -Directory -Force -ErrorAction SilentlyContinue)) {
  if ($u.Attributes -band [IO.FileAttributes]::ReparsePoint) { continue }
  if (-not (Test-Path -LiteralPath "$($u.FullName)\NTUSER.DAT")) { continue }
  $n = $u.Name; $users += $n
  RC $u.FullName "$Out\users\$n" @('NTUSER.DAT*') -Flat
  RC "$($u.FullName)\AppData\Local\Microsoft\Windows" "$Out\users\$n\UsrClass" @('UsrClass.dat*') -Flat
  RC "$($u.FullName)\AppData\Local\Microsoft\Windows\WER" "$Out\users\$n\WER"
  RC "$($u.FullName)\AppData\Local\CrashDumps" "$Out\users\$n\CrashDumps"
  RC "$($u.FullName)\AppData\Local\Temp" "$Out\users\$n\Temp" @('*.log', '*.txt') -Flat
  Get-ChildItem "$($u.FullName)\AppData\Roaming\Microsoft\Windows\Start Menu\Programs\Startup" -Force -ErrorAction SilentlyContinue |
    Select-Object Name, Length | Out-String | Set-Content "$Out\users\$n\startup_folder.txt" -Encoding UTF8
}
L "users: $($users -join ', ')"

# --- registry exports from the LOCAL copies (nothing is written to the phone)
New-Item -ItemType Directory -Force "$Out\reg" | Out-Null
function Exp($key, $file) { reg.exe export $key "$Out\reg\$file" /y 2>&1 | Out-Null; L "reg rc=$LASTEXITCODE  $key" }
attrib.exe -r -s -h "$Out\hives\*" 2>&1 | Out-Null
reg.exe load HKLM\LAVD_SYS "$Out\hives\SYSTEM" 2>&1 | Out-Null; L "load SYSTEM rc=$LASTEXITCODE"
Exp 'HKLM\LAVD_SYS' 'SYSTEM.reg'
[gc]::Collect(); Start-Sleep 1
reg.exe unload HKLM\LAVD_SYS 2>&1 | Out-Null
reg.exe load HKLM\LAVD_SW "$Out\hives\SOFTWARE" 2>&1 | Out-Null; L "load SOFTWARE rc=$LASTEXITCODE"
$sw = [ordered]@{
  'Microsoft\Windows NT\CurrentVersion'                     = 'SW_WinNT_CurrentVersion.reg'
  'Microsoft\Windows\CurrentVersion\Run'                    = 'SW_Run.reg'
  'Microsoft\Windows\CurrentVersion\RunOnce'                = 'SW_RunOnce.reg'
  'Microsoft\Windows\CurrentVersion\Explorer'               = 'SW_Explorer.reg'
  'Microsoft\Windows\CurrentVersion\Policies'               = 'SW_CV_Policies.reg'
  'Microsoft\Windows\CurrentVersion\Authentication'         = 'SW_Authentication.reg'
  'Microsoft\Windows\CurrentVersion\OOBE'                   = 'SW_OOBE.reg'
  'Microsoft\Windows\CurrentVersion\AppReadiness'           = 'SW_AppReadiness.reg'
  'Microsoft\Windows\CurrentVersion\Appx'                   = 'SW_Appx.reg'
  'Microsoft\Windows\CurrentVersion\Setup'                  = 'SW_Setup.reg'
  'Microsoft\Windows\CurrentVersion\Group Policy'           = 'SW_GroupPolicy.reg'
  'Microsoft\Windows\CurrentVersion\Diagnostics'            = 'SW_Diagnostics.reg'
  'Microsoft\Windows\Windows Error Reporting'               = 'SW_WER.reg'
  'Microsoft\Active Setup'                                  = 'SW_ActiveSetup.reg'
  'Microsoft\Windows Defender'                              = 'SW_Defender.reg'
  'Policies'                                                = 'SW_Policies.reg'
}
foreach ($k in $sw.Keys) { Exp "HKLM\LAVD_SW\$k" $sw[$k] }
[gc]::Collect(); Start-Sleep 1
reg.exe unload HKLM\LAVD_SW 2>&1 | Out-Null
$i = 0
foreach ($n in $users) {
  $i++
  $h = "$Out\users\$n\NTUSER.DAT"
  if (-not (Test-Path -LiteralPath $h)) { continue }
  attrib.exe -r -s -h "$Out\users\$n\*" 2>&1 | Out-Null
  reg.exe load "HKU\LAVD_U$i" $h 2>&1 | Out-Null; L "load NTUSER $n rc=$LASTEXITCODE"
  Exp "HKU\LAVD_U$i" "USER_$n.reg"
  [gc]::Collect(); Start-Sleep 1
  reg.exe unload "HKU\LAVD_U$i" 2>&1 | Out-Null
}

# --- listings
Get-Volume -DriveLetter $W | Format-List DriveLetter, FileSystemLabel, Size, SizeRemaining | Out-String | Set-Content "$Out\_volume.txt" -Encoding UTF8
Get-ChildItem "$r\" -Force -ErrorAction SilentlyContinue | Select-Object Mode, Length, LastWriteTime, Name |
  Format-Table -AutoSize | Out-String -Width 300 | Add-Content "$Out\_volume.txt" -Encoding UTF8
Get-ChildItem "$r\Windows" -File -Force -ErrorAction SilentlyContinue | Select-Object Length, LastWriteTime, Name |
  Format-Table -AutoSize | Out-String -Width 300 | Add-Content "$Out\_volume.txt" -Encoding UTF8
Get-ChildItem $Out -Recurse -File -Force | Select-Object Length, LastWriteTime, FullName |
  Format-Table -AutoSize | Out-String -Width 400 | Set-Content "$Out\_list.txt" -Encoding UTF8
L "done"
"done" | Set-Content "$Out\_done.txt"
