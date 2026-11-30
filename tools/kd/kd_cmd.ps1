# Run kd commands on the phone and print what kd answered (waits for a marker in the log).
#   kd_cmd.ps1 'k; r'            kd_cmd.ps1 -Break 'k'      kd_cmd.ps1 -NoWait 'g'
param([Parameter(Position=0)][string]$Cmd = '', [switch]$Break, [switch]$NoWait, [int]$Timeout = 120)
$dir = Join-Path $PSScriptRoot 'kd_logs'
$log = (Get-Content (Join-Path $dir 'current.txt')).Trim()
$start = (Get-Content $log).Count
$tag = "LAVDONE$(Get-Random -Maximum 99999)"
$full = if ($NoWait) { $Cmd } else { "$Cmd; .echo $tag" }
if ($Break) { & (Join-Path $PSScriptRoot 'kd_send.ps1') -Break }
& (Join-Path $PSScriptRoot 'kd_send.ps1') -Cmd $full
if ($NoWait) { Start-Sleep 2 } else {
  $t0 = Get-Date
  while (((Get-Date) - $t0).TotalSeconds -lt $Timeout) {
    $l = Get-Content $log; if (($l | Select-Object -Skip $start) -match "^$tag") { break }; Start-Sleep -Milliseconds 700 }
}
Get-Content $log | Select-Object -Skip $start | Where-Object { $_ -notmatch "^$tag|NatVis" }
