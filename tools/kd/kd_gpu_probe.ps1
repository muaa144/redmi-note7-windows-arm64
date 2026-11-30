# Live look at the Adreno 512 power/clock state and its SMMU through the kernel debugger.
# Read-only by default, in the safe order of ref\gpu_donor\work2\power\power_kd.txt (a register block
# is read only after the clock/power bits that make it accessible were seen on).
#   kd_gpu_probe.ps1                 read-only snapshot
#   kd_gpu_probe.ps1 -EnableBimc     also switch on gcc_gpu_bimc_gfx (0x00171010 bit0), needed before
#                                    the SMMU can be read and before the zap can be authenticated
#   kd_gpu_probe.ps1 -FixGx          put GX GDSCR CLK_DIS_WAIT back to 2 (LavSDHC sets bit 14 by mistake)
param([switch]$EnableBimc, [switch]$FixGx)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\kd_lav.ps1"

function RdReg([string[]]$Specs) {
  # each spec: 'hexaddr' or 'hexaddr:count'; returns @{ addr(uint32) = uint32[] }
  $cmd = ($Specs | ForEach-Object { $a, $n = $_ -split ':'; if (-not $n) { $n = 1 }; "!dd [uc] $a L$n" }) -join '; '
  $out = @{}
  foreach ($l in (Invoke-LavKd $cmd 60)) {
    if ($l -match '^#\s*([0-9a-f]+)\s+((?:[0-9a-f]{8}\s*)+)$') {
      $out[[Convert]::ToUInt32($Matches[1], 16)] = @($Matches[2].Trim() -split '\s+' | ForEach-Object { [Convert]::ToUInt32($_, 16) })
    }
  }
  $out
}
function V($h, [uint32]$a, $i = 0) { if ($h.ContainsKey($a)) { $h[$a][$i] } else { $null } }
function X($v) { if ($null -eq $v) { '????????' } else { '{0:x8}' -f $v } }
function Bit($v, $n) { ($null -ne $v) -and (($v -shr $n) -band 1) -eq 1 }
function WrReg([uint32]$a, [uint32]$v) { Invoke-LavKd ('!ed [uc] {0:x} {1:x}' -f $a, $v) 30 | Out-Null }

"== GCC (always accessible)"
$g = RdReg '171004', '17106c', '171010', '171028', '15200c'
$ahb = V $g 0x171004; $bimc = V $g 0x17106c; $gbimc = V $g 0x171010
"gcc_gpu_cfg_ahb  0x00171004 = $(X $ahb)   running: $(-not (Bit $ahb 31))"
"gcc_bimc_gfx     0x0017106c = $(X $bimc)   running: $(-not (Bit $bimc 31))"
"gcc_gpu_bimc_gfx 0x00171010 = $(X $gbimc)   running: $(-not (Bit $gbimc 31))"
"gcc_gpu_misc     0x00171028 = $(X (V $g 0x171028));  gpll0 votes 0x0015200c = $(X (V $g 0x15200c))"
if ($null -eq $ahb -or (Bit $ahb 31)) { "STOP: GPU AHB clock is off - GPUCC/GPU/SMMU must not be touched"; return }

if ($EnableBimc -and (Bit $gbimc 31)) {
  WrReg 0x171010 ($gbimc -bor 1)
  $gbimc = V (RdReg '171010') 0x171010
  "-> gcc_gpu_bimc_gfx enabled: $(X $gbimc)   running: $(-not (Bit $gbimc 31))"
}

"== GPUCC"
$c = RdReg '5066020', '5066004', '5066008', '5066094', '5065130', '5066070', '5066074', '5066098', '50660b4', '50660d0', '5066034', '5066054'
$cx = V $c 0x5066004; $cxhw = V $c 0x5066008; $gx = V $c 0x5066094; $gfx = V $c 0x5066098; $cfg = V $c 0x5066074
"cxo_cbcr 0x05066020 = $(X (V $c 0x5066020))"
"CX GDSCR 0x05066004 = $(X $cx)  hw_ctrl 0x05066008 = $(X $cxhw)   on: $((Bit $cx 31) -and -not (Bit $cx 0))"
"GX GDSCR 0x05066094 = $(X $gx)   on: $((Bit $gx 31) -and -not (Bit $gx 0));  CLK_DIS_WAIT = $(if ($null -ne $gx) { ($gx -shr 12) -band 15 })  (should be 2);  GX misc 0x05065130 = $(X (V $c 0x5065130))"
"gfx3d RCG cmd 0x05066070 = $(X (V $c 0x5066070))  cfg 0x05066074 = $(X $cfg)  (src bits 10:8 = $(if ($null -ne $cfg) { ($cfg -shr 8) -band 7 }): 0 XO, 1 PLL0, 3 PLL1, 5 GPLL0)"
"gfx3d CBCR 0x05066098 = $(X $gfx)   running: $(-not (Bit $gfx 31))"
"rbbmtimer cfg 0x050660b4 = $(X (V $c 0x50660b4))  cbcr 0x050660d0 = $(X (V $c 0x50660d0));  rbcpr cfg 0x05066034 = $(X (V $c 0x5066034))  cbcr 0x05066054 = $(X (V $c 0x5066054))"
$p = RdReg '5065000:a', '5065040:a'
"GPU_PLL0 0x05065000: $((($p[[uint32]0x5065000]) | ForEach-Object { X $_ }) -join ' ')"
"GPU_PLL1 0x05065040: $((($p[[uint32]0x5065040]) | ForEach-Object { X $_ }) -join ' ')"
$m = RdReg '506e01c', '506e028', '1fcf004', '7841a0'
$bin = V $m 0x7841a0
"GFX LDO pwrswitch_ctl 0x0506e01c = $(X (V $m 0x506e01c))  status 0x0506e028 = $(X (V $m 0x506e028));  mem-acc 0x01fcf004 = $(X (V $m 0x1fcf004))"
"QFPROM 0x007841a0 = $(X $bin)   GPU speed bin = $(if ($null -ne $bin) { ($bin -shr 21) -band 0xff })"

$cxOn = (Bit $cx 31) -and -not (Bit $cx 0); $gxOn = (Bit $gx 31) -and -not (Bit $gx 0)
if ($FixGx -and $gxOn -and ((($gx -shr 12) -band 15) -ne 2)) {
  WrReg 0x5066094 ((($gx -band (-bnot 0xf006)) -bor 0x2000) -band 0x7fffffff)
  "-> GX GDSCR now $(X (V (RdReg '5066094') 0x5066094))"
}

"== GPU core"
if ($cxOn -and $gxOn -and -not (Bit $gfx 31)) {
  $r = RdReg '5000000:4', '50013d4'
  "0x05000000: $((($r[[uint32]0x5000000]) | ForEach-Object { X $_ }) -join ' ')   (register 2 was 02372482)"
  "RBBM_STATUS 0x050013d4 = $(X (V $r 0x50013d4))"
} else { "skipped: CX on $cxOn, GX on $gxOn, gfx3d running $(-not (Bit $gfx 31))" }

"== GPU SMMU 0x05040000"
if ($cxOn -and -not (Bit $ahb 31) -and -not (Bit $bimc 31) -and -not (Bit $gbimc 31)) {
  $s = RdReg '5040000', '5040020:3', '5048058'
  $idr0 = V $s 0x5040020; $n = if ($null -ne $idr0) { $idr0 -band 0xff } else { 0 }
  "sCR0 = $(X (V $s 0x5040000));  IDR0 = $(X $idr0)  IDR1 = $(X (V $s 0x5040020 1))  IDR2 = $(X (V $s 0x5040020 2));  CB0 FSR = $(X (V $s 0x5048058))"
  "IDR0: NUMSMRG = $n, SMS = $(Bit $idr0 27), NUMIRPT = $(if ($null -ne $idr0) { ($idr0 -shr 16) -band 0xff })"
  if ($n -gt 0 -and $n -le 32) {
    $t = RdReg ('5040800:{0:x}' -f $n), ('5040c00:{0:x}' -f $n)
    "SMR : $((($t[[uint32]0x5040800]) | ForEach-Object { X $_ }) -join ' ')"
    "S2CR: $((($t[[uint32]0x5040c00]) | ForEach-Object { X $_ }) -join ' ')"
  }
} else { "skipped: needs CX on and all three GCC clocks running (use -EnableBimc)" }
