# Shared helpers for remote control of the phone through the kernel debugger (dot-source this).
# RVAs of the LavTouch globals come from the link map that is stored next to the signed driver.
$script:LavW = $PSScriptRoot
function Get-LavRva([string]$Sym, [string]$Map = '') {
  if (-not $Map) { $Map = Join-Path (Split-Path $script:LavW) 'driver\package_lavtouch\lavtouch.map' }
  $m = Select-String -Path $Map -Pattern ("^\s*[0-9a-f]{4}:[0-9a-f]{8}\s+" + [regex]::Escape($Sym) + "\s+([0-9a-f]{16})") | Select-Object -First 1
  if (-not $m) { throw "symbol $Sym not in $Map" }
  return [Convert]::ToInt64($m.Matches[0].Groups[1].Value, 16) - 0x140000000
}
# base of lavtouch.sys in the running phone (cached until the debugger session changes)
function Get-LavBase {
  $dir = Join-Path $script:LavW 'kd_logs'
  $cache = Join-Path $dir 'lavbase.txt'
  $log = (Get-Content (Join-Path $dir 'current.txt')).Trim()
  if (Test-Path $cache) { $c = Get-Content $cache; if ($c[0] -eq $log -and $c[1]) { return $c[1] } }
  $r = & "$script:LavW\kd_cmd.ps1" -Break '.reload; lm m lavtouch' -Timeout 240
  & "$script:LavW\kd_cmd.ps1" -NoWait 'g' | Out-Null
  $m = $r | Select-String '^([0-9a-f]{8})`([0-9a-f]{8})\s+[0-9a-f]{8}`[0-9a-f]{8}\s+lavtouch' | Select-Object -Last 1
  if (-not $m) { throw "lavtouch.sys not found in the phone: $(($r | Select-Object -Last 4) -join ' | ')" }
  $base = $m.Matches[0].Groups[1].Value + $m.Matches[0].Groups[2].Value
  $log, $base | Set-Content $cache
  return $base
}
# run kd commands with the phone paused, then let it go
function Invoke-LavKd([string]$Cmd, [int]$Timeout = 60) {
  $r = & "$script:LavW\kd_cmd.ps1" -Break $Cmd -Timeout $Timeout
  & "$script:LavW\kd_cmd.ps1" -NoWait 'g' | Out-Null
  return $r
}
