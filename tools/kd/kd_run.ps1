# Run a command on the phone (Win+R -> cmd /c ... > C:\lav\o.txt) and print its output.
#   kd_run.ps1 'pnputil /enum-devices /problem' [-Wait 15]
# Text remote shell on top of kd_input.ps1 (keyboard) and kd_file.ps1 (file pull). US layout on the phone.
param([Parameter(Mandatory, Position = 0)][string]$Cmd, [int]$Wait = 10, [int]$CodePage = 866)
$ErrorActionPreference = 'Stop'
$line = "cmd /c ($Cmd) > C:\lav\o.txt 2>&1"
if ($line.Length -gt 195) { throw "command too long for one call ($($line.Length) chars): push a .cmd file with kd_file.ps1 and run that" }
& "$PSScriptRoot\kd_input.ps1" -Keys 'win+r' | Out-Null
Start-Sleep 2
& "$PSScriptRoot\kd_input.ps1" -Type $line | Out-Null
& "$PSScriptRoot\kd_input.ps1" -Keys 'enter' | Out-Null
Start-Sleep $Wait
$tmp = Join-Path $env:TEMP 'lav_run_out.txt'
Remove-Item $tmp -ErrorAction SilentlyContinue
& "$PSScriptRoot\kd_file.ps1" -Pull $tmp -Remote 'C:\lav\o.txt' | Out-Null
[Text.Encoding]::GetEncoding($CodePage).GetString([IO.File]::ReadAllBytes($tmp))
