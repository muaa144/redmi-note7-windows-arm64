# Keep the target running through the "idle CPU0" debug breaks of nt (brk #0xF000 inside KiInterruptException):
# while watching, send "g" whenever the log ends in a break that is not one of our LAVSTOP breakpoints.
#   kd_autogo.ps1 [-Seconds 150]      stops early on LAVSTOP or "Fatal System Error"
param([int]$Seconds = 150)
$w = $PSScriptRoot
$log = (Get-Content "$w\kd_logs\current.txt").Trim()
$n0 = (Get-Content $log).Count; $go = 0
& "$w\kd_cmd.ps1" -NoWait 'g' | Out-Null; $go++
$t0 = Get-Date
while (((Get-Date) - $t0).TotalSeconds -lt $Seconds) {
  Start-Sleep 3
  $l = Get-Content $log; $new = $l | Select-Object -Skip $n0
  if ($new -match 'LAVSTOP|Fatal System Error') { "stopped: $(($new -match 'LAVSTOP|Fatal System Error')[0])"; break }
  $last = ($l | Where-Object { $_.Trim() } | Select-Object -Last 1)
  if ($last -match 'brk\s+#0xF000') { $n0 = $l.Count; & "$w\kd_cmd.ps1" -NoWait 'g' | Out-Null; $go++ }
}
"auto-go sent $go time(s), watched $([int]((Get-Date) - $t0).TotalSeconds) s"
