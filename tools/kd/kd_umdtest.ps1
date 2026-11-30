# Put a patched user-mode driver DLL into the phone's driver store and run the D3D12 pixel test.
#   kd_umdtest.ps1 -Tag ccu08 [-Dll qcdx12arm64um8998.dll]     file taken from driver\out\umd_<tag>\<dll>
#   kd_umdtest.ps1 -Restore [-Dll ...]                          put the original back
param([string]$Tag = '', [string]$Dll = 'qcdx12arm64um8998.dll', [switch]$Restore, [switch]$NoTest)
$ErrorActionPreference = 'Stop'
$w = $PSScriptRoot
if (-not $Restore) {
  $src = Join-Path (Split-Path $w) "driver\out\umd_$Tag\$Dll"
  if (-not (Test-Path $src)) { throw "no $src" }
  & "$w\kd_run.ps1" 'if not exist C:\lav\new mkdir C:\lav\new' -Wait 4 | Out-Null
  & "$w\kd_file.ps1" -Push $src -Remote "C:\lav\new\$Dll" | Out-Null
}
& "$w\kd_file.ps1" -Push "$w\phone_storerepl.cmd" -Remote 'C:\lav\storerepl.cmd' | Out-Null
& "$w\kd_input.ps1" -Keys 'win+r' | Out-Null; Start-Sleep 2
& "$w\kd_input.ps1" -Type ("C:\lav\storerepl.cmd $Dll" + $(if ($Restore) { ' restore' } else { '' })) | Out-Null; Start-Sleep 1
& "$w\kd_input.ps1" -Keys 'ctrl+shift+enter' | Out-Null; Start-Sleep 7
& "$w\kd_input.ps1" -Click 1040,686 | Out-Null; Start-Sleep 8
$tmp = Join-Path $env:TEMP 'storerepl.txt'; Remove-Item $tmp -ErrorAction SilentlyContinue
& "$w\kd_file.ps1" -Pull $tmp -Remote 'C:\lav\storerepl.txt' | Out-Null
Get-Content $tmp | Where-Object { $_ -match 'copied|== done|FAILED|ELEVATED|NO |^== \d' } | ForEach-Object { $_.Trim() }
if ($NoTest) { return }
& "$w\kd_input.ps1" -Keys 'win+r' | Out-Null; Start-Sleep 2
& "$w\kd_input.ps1" -Type 'C:\lav\d3d12draw.exe' | Out-Null
& "$w\kd_input.ps1" -Keys 'enter' | Out-Null; Start-Sleep 30
$out = Join-Path $env:TEMP 'd3d12draw.txt'; Remove-Item $out -ErrorAction SilentlyContinue
& "$w\kd_file.ps1" -Pull $out -Remote 'C:\lav\d3d12draw.txt' | Out-Null
if ($Tag) { Copy-Item $out (Join-Path (Split-Path $w) "ref\gpu_donor\work3\d3d12draw_umd_$Tag.txt") -Force }
$t = Get-Content $out
"test lines $($t.Count); cases ok $(($t | Select-String ': ok').Count), BAD $(($t | Select-String 'BAD').Count), failed calls $(($t | Select-String '!!').Count), done=$(($t | Select-String '^done').Count)"
$t | Select-String -Pattern '-- render target|^\s+(clear only|solid|position|half)' | ForEach-Object { ($_.Line -replace 'first\(.*', '' -replace '\(bad px.*', '').TrimEnd() } | Select-Object -First 16
$t | Select-String '!!' | Select-Object -First 5 | ForEach-Object { $_.Line }
