# Storage driver report from the running phone (LavSDHC >= 0.40, through the kernel debugger):
# bus speed actually in use, HS200 tuning and self-test results, I/O error counters, keep-awake
# thread, and the state the firmware left the controller in (for the slow Windows loader).
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\kd_lav.ps1"
$map = Join-Path (Split-Path $PSScriptRoot) 'driver\package\lavsdhc.map'
function Rva($s) { Get-LavRva $s $map }
$syms = 'gHsMaxKhz', 'gHsErrs', 'gHsFallback', 'gHsVerify', 'gIoKhz', 'gTunePass', 'gTunePhase', 'gTuneRuns', 'gIoErrs', 'gIoCmds', 'gIoBlocks', 'gHandoff', 'gKeepAwake', 'gCpuL', 'gHs400'
$syms += 'gHs400Cmd16', 'gCmdTrace'
$len = @{ gHsVerify = 5; gHandoff = 13; gCpuL = 4; gHs400 = 10; gCmdTrace = 129 }
$cmd = ($syms | ForEach-Object { ".echo SYM_$_; dd lavsdhc+0x{0:x} L{1}" -f (Rva $_), $(if ($len[$_]) { $len[$_] } else { 1 }) }) -join '; '
$r = Invoke-LavKd ".reload; $cmd" 90
$v = @{}; $cur = $null
foreach ($l in $r) {
  if ($l -match '^SYM_(\w+)') { $cur = $Matches[1]; $v[$cur] = @(); continue }
  if ($cur -and $l -match '^[0-9a-f`]+\s+((?:[0-9a-f]{8}\s*)+)$') { $v[$cur] += ($Matches[1].Trim() -split '\s+' | ForEach-Object { [Convert]::ToUInt32($_, 16) }) }
}
function One($n) { if ($v.ContainsKey($n) -and @($v[$n]).Count -gt 0) { @($v[$n])[0] } else { '?' } }   # @(0) is falsy: test the count
"core clock in use     : $(One gIoKhz) kHz   (HS200 cap $(One gHsMaxKhz) kHz; in HS400 the core clock is 2 x the 192 MHz card clock)"
$h4 = $v['gHs400']
if ($h4 -and $h4.Count -ge 10) {
  $st = @('not tried', 'RUNNING IN HS400', 'walked back to HS200', 'walk back failed -> 100 MHz', 'left: port driver changed mode')[[Math]::Min(4, [int]$h4[0])]
  "HS400                 : $st; last step $($h4[1]); status/response 0x{0:x8}; self-test ok $($h4[3]) failed $($h4[4]) different $($h4[5]); DLL status 0x{1:x}; RCA {2}; errors in HS400 $($h4[8]); walk-back reason $($h4[9])" -f $h4[2], $h4[6], $h4[7]
}
"CMD16 replaced by CMD13 while in HS400: $(One gHs400Cmd16)"
$tr = $v['gCmdTrace']
if ($tr -and $tr.Count -ge 129) {
  $n = [int]$tr[0]; $last = @()
  for ($k = [Math]::Max(0, $n - 14); $k -lt $n; $k++) { $e = $tr[1 + ($k % 64) * 2]; $a = $tr[2 + ($k % 64) * 2]; $last += ('CMD{0}({1:x})' -f ($e -shr 24), $a) }
  "last commands ($n total): $($last -join ' ')"
}
"tuning                : runs $(One gTuneRuns), good phases mask 0x{0:x4}, chosen phase {1}" -f (One gTunePass), ([int](One gTunePhase))
$hv = $v['gHsVerify']
if ($hv) { "self-test reads       : ok $($hv[0]), failed $($hv[1]), different $($hv[2]); last error status 0x{0:x8}; reason {1} (0 none, 1 no phase, 2 self-test)" -f $hv[3], $hv[4] }
"fallback to 100 MHz   : $(One gHsFallback)   (0 no, 2 after I/O errors, 3 after tuning/self-test); errors at high speed: $(One gHsErrs)"
"I/O since boot        : $(One gIoCmds) data requests, $(One gIoBlocks) blocks, $(One gIoErrs) errors"
"keep-awake loop count : $(One gKeepAwake)"
$c = $v['gCpuL']; if ($c) { "CPU PLL L values      : silver 0x{0:x} gold 0x{1:x} (x 19.2 MHz)" -f $c[0], $c[1] }
$h = $v['gHandoff']
if ($h -and $h.Count -ge 13 -and $h[12] -eq 0x4C415648) {
  "--- controller as the firmware left it"
  $hc1 = $h[1] -band 0xFF; $clk = $h[2] -band 0xFFFF; $hc2 = ($h[3] -shr 16) -band 0xFFFF
  $width = if ($hc1 -band 0x20) { 8 } elseif ($hc1 -band 0x02) { 4 } else { 1 }
  "host control 1 = 0x{0:x2}: bus width {1} bit, high-speed bit {2}" -f $hc1, $width, [int](($hc1 -band 0x04) -ne 0)
  "clock control  = 0x{0:x4}: card clock enabled {1}" -f $clk, [int](($clk -band 4) -ne 0)
  "host control 2 = 0x{0:x4}: UHS mode {1} (0 SDR12, 1 SDR25, 2 SDR50, 3 SDR104/HS200, 4 DDR50, 5 HS400)" -f $hc2, ($hc2 -band 7)
  $cfg = $h[7]; $src = ($cfg -shr 8) -band 7; $div = (($cfg -band 0x1F) + 1) / 2.0; $mode = ($cfg -shr 12) -band 3
  "GCC SDCC1 RCG  : CMD 0x{0:x} CFG 0x{1:x} (source {2}, divider {3}, MND mode {4}) M 0x{5:x} N 0x{6:x} D 0x{7:x}" -f $h[6], $cfg, $src, $div, $mode, $h[8], $h[9], $h[10]
  "vendor spec    = 0x{0:x8}, DLL config = 0x{1:x8}, present state = 0x{2:x8}" -f $h[4], $h[5], $h[0]
} else { "--- no firmware hand-off snapshot (driver older than 0.39?)" }
