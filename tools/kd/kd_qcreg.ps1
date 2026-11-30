# Run C:\lav\qcreg.cmd on the phone elevated (UAC confirmed by a click, landscape desktop) and, optionally, the
# D3D12 pixel test afterwards; prints the registry state and the bad-block summary of the Adreno.
#   kd_qcreg.ps1 'set12 UnCFxYzx0CXL 0 set12 hL6vimamEZY8 40' [-Test] [-Tag c1]
param([Parameter(Mandatory, Position = 0)][string]$Args12, [switch]$Test, [string]$Tag = '')
$ErrorActionPreference = 'Stop'
$w = $PSScriptRoot
& "$w\kd_input.ps1" -Keys 'win+r' | Out-Null; Start-Sleep 2
& "$w\kd_input.ps1" -Type "C:\lav\qcreg.cmd $Args12" | Out-Null; Start-Sleep 1
& "$w\kd_input.ps1" -Keys 'ctrl+shift+enter' | Out-Null; Start-Sleep 7
& "$w\kd_input.ps1" -Click 1040,686 | Out-Null; Start-Sleep 7
$tmp = Join-Path $env:TEMP 'qcreg.txt'; Remove-Item $tmp -ErrorAction SilentlyContinue
& "$w\kd_file.ps1" -Pull $tmp -Remote 'C:\lav\qcreg.txt' | Out-Null
Get-Content $tmp | Where-Object { $_ -match 'REG_DWORD|ELEVATED|UNKNOWN|^== \d' } | ForEach-Object { $_.Trim() }
if ($Test) {
  & "$w\kd_input.ps1" -Keys 'win+r' | Out-Null; Start-Sleep 2
  & "$w\kd_input.ps1" -Type 'C:\lav\d3d12draw.exe' | Out-Null
  & "$w\kd_input.ps1" -Keys 'enter' | Out-Null; Start-Sleep 30
  $out = Join-Path $env:TEMP 'd3d12draw.txt'; Remove-Item $out -ErrorAction SilentlyContinue
  & "$w\kd_file.ps1" -Pull $out -Remote 'C:\lav\d3d12draw.txt' | Out-Null
  if ($Tag) { Copy-Item $out (Join-Path (Split-Path $w) "ref\gpu_donor\work3\d3d12draw_$Tag.txt") -Force }
  $t = Get-Content $out
  "test lines $($t.Count); cases ok $(($t | Select-String ': ok').Count), BAD $(($t | Select-String 'BAD').Count), failed calls $(($t | Select-String '!!').Count), done=$(($t | Select-String '^done').Count)"
  $t | Select-String -Pattern '-- render target|^\s+(clear only|solid|position|half)' | ForEach-Object { ($_.Line -replace 'first\(.*', '' -replace '\(bad px.*', '').TrimEnd() } | Select-Object -First 24
  $t | Select-String '!!' | Select-Object -First 5 | ForEach-Object { $_.Line }
}
