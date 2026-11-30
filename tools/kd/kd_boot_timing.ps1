# Where does the time before the Windows spinner go?  Run right after auto_full_windows.ps1 started
# the UEFI (it leaves host timestamps in kd_logs\boot_times.txt), with kd.exe already listening.
#   1. waits for the kernel to connect to the debugger (host time = "kernel debugger transport up")
#   2. pauses the kernel once and reads winload's own stopwatch (LOADER_PERFORMANCE_DATA, in ticks
#      of the ARM generic counter = 19.2 MHz, counting since the SoC reset), then lets it go
# Result: reset -> fastboot, fastboot idle, UEFI + boot manager, winload, kernel entry -> debugger.
param([int]$Timeout = 300, [double]$TickHz = 19200000)
$ErrorActionPreference = 'Stop'
$dir = Join-Path $PSScriptRoot 'kd_logs'
$log = (Get-Content (Join-Path $dir 'current.txt')).Trim()
$t0 = Get-Date; $conn = $null
while (((Get-Date) - $t0).TotalSeconds -lt $Timeout) {
  if ((Get-Content $log -Raw) -match 'Connected to target') { $conn = Get-Date; break }
  Start-Sleep -Milliseconds 300
}
if (-not $conn) { throw 'kernel never connected to the debugger' }
function Ptr($lines, $field) {
  $m = $lines | Select-String ("\+0x[0-9a-f]+\s+" + $field + "\s+:\s+(0x)?([0-9a-f]{8})``([0-9a-f]{8})") | Select-Object -First 1
  if (-not $m) { return $null }
  return $m.Matches[0].Groups[2].Value + $m.Matches[0].Groups[3].Value
}
$perf = @{}
try {
  $r = & "$PSScriptRoot\kd_cmd.ps1" -Break 'dt nt!_LOADER_PARAMETER_BLOCK poi(nt!KeLoaderBlock) Extension' -Timeout 90
  $ext = Ptr $r 'Extension'
  if ($ext) {
    # LoaderPerformanceData is a structure embedded in the extension (+0x088 on 19041), not a pointer,
    # and the whole loader block is freed a few seconds into the boot: read it in this same pause
    $r = & "$PSScriptRoot\kd_cmd.ps1" "dt nt!_LOADER_PARAMETER_EXTENSION 0x$ext LoaderPerformanceData" -Timeout 40
    $m = $r | Select-String '\+0x([0-9a-f]+)\s+LoaderPerformanceData' | Select-Object -First 1
    $lp = if ($m) { "$ext+0x$($m.Matches[0].Groups[1].Value)" } else { $null }
    if ($lp) {
      $r = & "$PSScriptRoot\kd_cmd.ps1" "dt nt!_LOADER_PERFORMANCE_DATA 0x$lp" -Timeout 40
      foreach ($l in $r) { if ($l -match '\+0x[0-9a-f]+\s+(\w+)\s+:\s+(0x[0-9a-f`]+|\d+)') { $v = $Matches[2] -replace '`', ''; $perf[$Matches[1]] = if ($v -like '0x*') { [Convert]::ToUInt64($v.Substring(2), 16) } else { [uint64]$v } } }
    } else { "no LoaderPerformanceData pointer: $(($r | Select-Object -Last 3) -join ' | ')" }
  } else { "no Extension pointer (KeLoaderBlock already freed?): $(($r | Select-Object -Last 3) -join ' | ')" }
} finally { & "$PSScriptRoot\kd_cmd.ps1" -NoWait 'g' | Out-Null }

$ts = @{}
foreach ($l in (Get-Content (Join-Path $dir 'boot_times.txt') -ErrorAction SilentlyContinue)) { $p = $l -split ' ', 2; $ts[$p[0]] = [datetime]$p[1] }
"--- host clock"
if ($ts.reset -and $ts.fastboot) { "reset -> fastboot ready      {0,6:F1} s" -f ($ts.fastboot - $ts.reset).TotalSeconds }
if ($ts.fastboot -and $ts.booted) { "fastboot idle + image upload {0,6:F1} s" -f ($ts.booted - $ts.fastboot).TotalSeconds }
if ($ts.booted) { "UEFI start -> debugger up    {0,6:F1} s   <- the pause on the logo" -f ($conn - $ts.booted).TotalSeconds }
"--- winload stopwatch (ticks / $TickHz)"
foreach ($k in ($perf.Keys | Sort-Object { $perf[$_] })) { "{0,-28} {1,14} ticks {2,8:F1} s" -f $k, $perf[$k], ($perf[$k] / $TickHz) }
if ($perf.StartTime -and $perf.EndTime) {
  $wl = ($perf.EndTime - $perf.StartTime) / $TickHz
  "winload (StartTime..EndTime) {0,6:F1} s" -f $wl
  if ($ts.booted) {
    $total = ($conn - $ts.booted).TotalSeconds
    if ($ts.reset) {
      $pre = $perf.StartTime / $TickHz - ($ts.booted - $ts.reset).TotalSeconds
      "UEFI + boot manager          {0,6:F1} s   (winload start since reset, minus time spent before the UEFI started)" -f $pre
      "kernel entry -> debugger up  {0,6:F1} s   (the rest)" -f ($total - $pre - $wl)
    }
  }
}
