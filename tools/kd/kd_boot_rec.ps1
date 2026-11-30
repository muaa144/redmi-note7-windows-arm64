# One boot cycle for the LavRec flight recorder:
#   wait for fastboot -> fresh kd (initial break + bp after t_hsnp mapped the recorder) -> RAM-boot c2
#   -> at the bp dump the recorder of the PREVIOUS boot through x0 (= its VA) -> continue.
param([string]$Img = 'Mu-lav-wfi-c2.img')
$P   = 'C:\lavender-rn7'
$fb  = "$P\tools\platform-tools\fastboot.exe"
for ($i = 0; $i -lt 450; $i++) { if ((& $fb devices) -match 'fastboot') { break }; Start-Sleep 2 }
# t_hsnp+0x48 = "cbz x0" right after the 2nd MmMapIoSpaceEx: x0 = VA of phys 0x9F700000, header untouched
& "$P\windows\kd_start.ps1" -InitialBreak -InitCmd '.reload; bp nt+0x552df8; g'
$log = (Get-Content "$P\windows\kd_logs\current.txt").Trim()
Start-Sleep 8
& $fb boot "$P\windows\$Img" 2>&1 | ForEach-Object { "$_" }
for ($i = 0; $i -lt 150; $i++) { if ((Get-Content $log -Raw) -match 'Breakpoint 0 hit') { break }; Start-Sleep 2 }
if ((Get-Content $log -Raw) -notmatch 'Breakpoint 0 hit') { "recorder bp NOT hit"; exit 1 }
Start-Sleep 2
$out = "$P\windows\kd_logs\rec_{0:yyyyMMdd_HHmmss}.txt" -f (Get-Date)
& "$P\windows\kd_cmd.ps1" 'r x0; dd @x0 L8; dq @x0+0x100 L200; dq @x0+0x1100 L200; bc *; .echo PHYSRUNS; dq poi(nt!MmPhysicalMemoryBlock) L40' -Timeout 240 | Set-Content $out
& "$P\windows\kd_cmd.ps1" -NoWait 'g'
"recorder dump: $out"
