# Elevated, read-only: copy the AppX StateRepository databases from the exported phone volume.
param([string]$W, [string]$Out)
$ErrorActionPreference = 'Continue'
New-Item -ItemType Directory -Force $Out | Out-Null
$src = "${W}:\ProgramData\Microsoft\Windows\AppRepository"
& robocopy.exe $src $Out 'StateRepository-*' /B /COPY:DT /R:0 /W:0 /NP /NFL /NDL /NJH /NJS | Out-Null
"rc=$LASTEXITCODE" | Set-Content "$Out\_rc.txt"
Get-ChildItem $src -Force -ErrorAction SilentlyContinue | Select-Object Mode, Length, LastWriteTime, Name |
  Format-Table -AutoSize | Out-String -Width 300 | Set-Content "$Out\_dir.txt" -Encoding UTF8
attrib.exe -r -s -h "$Out\*" 2>&1 | Out-Null
"done" | Set-Content "$Out\_done.txt"
