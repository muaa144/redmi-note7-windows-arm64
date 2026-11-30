# TWRP -> MTP off -> verify/restore modem -> export p66/p67 -> copy Windows Setup logs + setup
# registry state to windows\setup_logs (elevated, read-only towards the phone). No reboot.
$ErrorActionPreference = 'Continue'
$P   = 'C:\lavender-rn7'
$adb = "$P\tools\platform-tools\adb.exe"
$ModemRef = 'cc23af3cbdcd73775c550eec39ebccbb69f4da670cef96ff00b5f1f35e70a91c'
function Wait-Recovery($sec) { for ($i = 0; $i -lt $sec/2; $i++) { if ((& $adb devices) -match 'recovery') { return $true }; Start-Sleep 2 }; return $false }

"[1] waiting for TWRP..."
if (-not (Wait-Recovery 900)) { "no TWRP"; exit 1 }
& $adb shell 'for p in $(pidof recovery); do kill -STOP $p; done; echo recovery frozen'
Start-Sleep 2

"[2] modem check"
$h = ((& $adb shell 'sha256sum /dev/block/by-name/modem') -split '\s+')[0]
if ($h -ne $ModemRef) {
  "    modem changed -> restoring from backup"
  & $adb push "$P\backup\modem.img" /tmp/modem.img | Out-Null
  & $adb shell "dd if=/tmp/modem.img of=/dev/block/by-name/modem bs=1048576 2>/dev/null; sync; rm /tmp/modem.img"
  $h = ((& $adb shell 'echo 3 > /proc/sys/vm/drop_caches; sha256sum /dev/block/by-name/modem') -split '\s+')[0]
}
"    modem ok=$($h -eq $ModemRef)"

"[3] export partitions"
& $adb push "$P\windows\usb_msc.sh" /tmp/usb_msc.sh | Out-Null
& $adb shell 'sed -i "s/\r$//" /tmp/usb_msc.sh; (setsid nohup sh /tmp/usb_msc.sh > /tmp/msc.log 2>&1 &)'
$w = $null
for ($i = 0; $i -lt 40 -and -not $w; $i++) { Start-Sleep 2; $w = (Get-Volume -FileSystemLabel WinARM -ErrorAction SilentlyContinue).DriveLetter }
if (-not $w) { "WinARM did not appear"; exit 3 }
Start-Sleep 10
"    WinARM = ${w}:"

"[4] collect (UAC)"
$out = "$P\windows\setup_logs"
$inner = "$env:TEMP\lav_collect.ps1"
@"
`$ErrorActionPreference = 'Continue'
`$w = '$w'; `$out = '$out'
Remove-Item `$out -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force `$out | Out-Null
robocopy "`${w}:\Windows\Panther" "`$out\Panther" /E /B /R:0 /W:0 /NP /NFL /NDL | Out-Null
robocopy "`${w}:\Windows\System32\Sysprep\Panther" "`$out\SysprepPanther" /E /B /R:0 /W:0 /NP /NFL /NDL | Out-Null
robocopy "`${w}:\Windows\INF" "`$out\INF" setupapi*.log /B /R:0 /W:0 /NP /NFL /NDL | Out-Null
robocopy "`${w}:\Windows\Minidump" "`$out\Minidump" /E /B /R:0 /W:0 /NP /NFL /NDL | Out-Null
robocopy "`${w}:\Windows\System32\winevt\Logs" "`$out\evtx" System.evtx Application.evtx "Microsoft-Windows-Kernel-PnP%4Configuration.evtx" /B /R:0 /W:0 /NP /NFL /NDL | Out-Null
robocopy "`${w}:\Windows" "`$out" ntbtlog.txt MEMORY.DMP /B /R:0 /W:0 /NP /NFL /NDL | Out-Null
foreach (`$n in 'System','Application') {
  `$f = "`$out\evtx\`$n.evtx"
  if (Test-Path `$f) {
    Get-WinEvent -Path `$f -MaxEvents 400 -ErrorAction SilentlyContinue |
      Select-Object TimeCreated, Id, LevelDisplayName, ProviderName, @{n='Msg';e={(`$_.Message -replace '\s+',' ').Substring(0, [Math]::Min(220, (`$_.Message -replace '\s+',' ').Length))}} |
      Format-Table -AutoSize -Wrap | Out-String -Width 400 | Set-Content "`$out\`$n.txt" -Encoding UTF8
  }
}
reg.exe load HKLM\LAV_SYS "`${w}:\Windows\System32\config\SYSTEM" | Out-Null
reg.exe query HKLM\LAV_SYS\Setup /s > "`$out\reg_setup.txt" 2>&1
reg.exe query HKLM\LAV_SYS\ControlSet001\Services\lavsdhc /s > "`$out\reg_lavsdhc.txt" 2>&1
[gc]::Collect(); Start-Sleep 1
reg.exe unload HKLM\LAV_SYS | Out-Null
Get-ChildItem `$out -Recurse -File | Select-Object FullName, Length | Format-Table -AutoSize | Out-String -Width 300 | Set-Content "`$out\_list.txt"
"done" | Set-Content "`$out\_done.txt"
"@ | Set-Content $inner -Encoding ASCII
Remove-Item "$out\_done.txt" -ErrorAction SilentlyContinue
Start-Process powershell.exe -Verb RunAs -Wait -ArgumentList "-NoProfile -ExecutionPolicy Bypass -File `"$inner`""
if (-not (Test-Path "$out\_done.txt")) { "UAC canceled"; exit 4 }
Get-Content "$out\_list.txt"
"DONE (phone stays in TWRP, partitions exported)"
