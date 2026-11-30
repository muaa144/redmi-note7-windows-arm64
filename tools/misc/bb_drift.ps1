# Pull C:\lav\blackbox.log from the phone and show how much kernel "interrupt time" (up=, advanced
# by clock ticks) falls behind the wall clock: lost ticks = cores that slept through their timer.
#   bb_drift.ps1 [-Last 16]     (host tool; needs the kernel debugger link)
param([int]$Last = 16)
$tmp = Join-Path $env:TEMP 'lav_bb.txt'
& "$PSScriptRoot\kd_file.ps1" -Pull $tmp -Remote 'C:\lav\blackbox.log' | Out-Null
$rows = foreach ($l in (Get-Content $tmp)) {
  if ($l -match '^(\d\d)-(\d\d) (\d\d):(\d\d):(\d\d) up=(\d+) alive') {
    [pscustomobject]@{ Wall = [int]$Matches[3] * 3600 + [int]$Matches[4] * 60 + [int]$Matches[5]; Up = [int]$Matches[6]; Text = $l }
  }
}
$rows = @($rows | Select-Object -Last $Last)
if ($rows.Count -lt 2) { 'not enough heartbeat lines'; return }
for ($i = 1; $i -lt $rows.Count; $i++) {
  $dw = $rows[$i].Wall - $rows[$i - 1].Wall; $du = $rows[$i].Up - $rows[$i - 1].Up
  if ($du -lt 0 -or $dw -lt 0) { "   (reboot or clock step)"; continue }
  "{0}  wall +{1,3} s  ticks +{2,3} s  lost {3,3} s" -f $rows[$i].Text.Substring(6, 8), $dw, $du, ($dw - $du)
}
$dw = $rows[-1].Wall - $rows[0].Wall; $du = $rows[-1].Up - $rows[0].Up
"total over $($rows.Count - 1) heartbeats: wall $dw s, ticks $du s, lost $($dw - $du) s ($([int](100 * ($dw - $du) / [Math]::Max(1, $dw))) %)"
