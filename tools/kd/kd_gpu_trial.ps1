# One GPU trial boot driven from the host debugger (nothing is changed on the phone's disk):
#   reboot the phone (-Reboot: Win+R "shutdown /r", needs a working desktop; -Reset: PMIC hard reset through kd,
#   for a hung phone), break into the kernel at the start of the boot, replace the load option BOOTLOG by
#   LAVGPU=1 (opens the GPU gate of LavSDHC / LavPil for this boot only), set the breakpoints and go.
#   kd_gpu_trial.ps1 -Reboot [-NoPostFix] [-Bp 'bu ...; bu ...']
param([switch]$Reboot, [switch]$Reset, [switch]$External, [string]$BpFile = '', [switch]$NoPostFix, [switch]$NoGpu, [string]$Bp = '', [int]$Watch = 240)
$ErrorActionPreference = 'Stop'
$w = $PSScriptRoot
$log = (Get-Content "$w\kd_logs\current.txt").Trim()
$n0 = (Get-Content $log).Count
function Tail { Get-Content $log | Select-Object -Skip $n0 }
if ($Reset) {
  # hung phone: PMIC hard reset through kd, let the normal Windows come up, then go on with a clean reboot
  foreach ($x in '0:0x085b:0x00', '0:0x085a:0x07', '0:0x085b:0x80') { & "$w\kd_spmi.ps1" -Write $x -Force | Out-Null }
  & "$w\kd_send.ps1" -Break; Start-Sleep 3
  & "$w\kd_send.ps1" -Cmd '!ed [uc] 10ac000 0'; Start-Sleep 25
  & "$w\kd_send.ps1" -Cmd '!dd [uc] 10ac000 L1'   # kd notices the restart only when it really talks to the target
  for ($i = 0; $i -lt 80; $i++) { Start-Sleep 3; $t = Tail; if (($t -match 'restarted without notifying|Shutdown occurred') -and (($t -match 'LAVTOUCH: alive').Count -ge 2)) { break } }
  if ($i -ge 80) { throw 'the phone did not come back after the reset' }
  "reset done, Windows is up; waiting for the desktop"
  Start-Sleep 50
  Remove-Item "$w\kd_logs\lavbase.txt" -ErrorAction SilentlyContinue
  $n0 = (Get-Content $log).Count
  $Reboot = $true
}
if ($Reboot) {
  & "$w\kd_input.ps1" -Keys 'win+r' | Out-Null; Start-Sleep 2
  & "$w\kd_input.ps1" -Type 'shutdown /r /t 3' | Out-Null
  & "$w\kd_input.ps1" -Keys 'enter' | Out-Null
} elseif (-not $External) { throw 'pass -Reboot, -Reset or -External (the caller restarts the phone itself, e.g. adb reboot from TWRP)' }
Remove-Item "$w\kd_logs\lavbase.txt" -ErrorAction SilentlyContinue
for ($i = 0; $i -lt 90 -and -not $External; $i++) { Start-Sleep 2; if ((Tail) -match 'Shutdown occurred|restarted without notifying') { break } }
if ($i -ge 90) { throw 'the phone did not restart' }
"restart seen after $($i * 2) s"
& "$w\kd_send.ps1" -Break                  # pending break: taken as soon as the new kernel connects (~3.8 s uptime)
for ($i = 0; $i -lt 90; $i++) { Start-Sleep 2; $t = Tail; if (($t -match 'Kernel base =') -and (($t | Select-Object -Last 3) -match 'brk')) { break } }
if ($i -ge 90) { throw 'no initial break' }
"initial break after $($i * 2) s"
if (-not $NoGpu) {
  $r = & "$w\kd_cmd.ps1" 's -a poi(poi(nt!KeLoaderBlock)+0xd8) L100 "BOOTLOG  "' -Timeout 90
  $m = $r | Select-String '^([0-9a-f]{8})`([0-9a-f]{8})\s+42 4f 4f 54' | Select-Object -First 1
  if (-not $m) { & "$w\kd_cmd.ps1" -NoWait 'g' | Out-Null; throw "BOOTLOG not found in the load options: $(($r | Select-Object -Last 3) -join ' | ')" }
  $a = '0x' + $m.Matches[0].Groups[1].Value + $m.Matches[0].Groups[2].Value
  $r = & "$w\kd_cmd.ps1" "ea $a `"LAVGPU=1 `"; da poi(poi(nt!KeLoaderBlock)+0xd8) L100" -Timeout 90
  $r | Select-Object -Last 4
}
$cmd = ''
if (-not $NoPostFix) { $cmd += 'bu dxgkrnl!DpiFdoDetectPostDevice+0x3a0 ".echo LAVPOSTHIT; .if (wo(poi(poi(poi(@sp+0x18)+8)+0x40)+0x10) == 0x42) { eb @x22 1; .echo LAVPOSTSET }; g"; ' }
if ($Bp) { $cmd += $Bp.TrimEnd(';', ' ') + '; ' }
if ($cmd) { & "$w\kd_cmd.ps1" ($cmd + 'bl') -Timeout 90 | Select-Object -Last 6 }
if ($BpFile) { Get-Content $BpFile | Where-Object { $_ -and $_ -notmatch '^#' } | ForEach-Object { & "$w\kd_cmd.ps1" $_ -Timeout 60 | Out-Null }; "breakpoints set: $((& "$w\kd_cmd.ps1" 'bl' -Timeout 60 | Select-String '^\s*\d+ ').Count)" }
$n0 = (Get-Content $log).Count
& "$w\kd_cmd.ps1" -NoWait 'g' | Out-Null
for ($i = 0; $i -lt ($Watch / 5); $i++) {
  Start-Sleep 5; $t = Tail
  if ($t -match 'Fatal System Error|LAVSTOP') { break }
  if (($t -match 'LAVTOUCH: alive').Count -ge 8) { break }
}
"watched $($i * 5) s, $(@(Tail).Count) lines"
