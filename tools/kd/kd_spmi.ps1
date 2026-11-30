# Read (and optionally write) PMIC registers of the running phone over SPMI, driving the SDM660
# PMIC arbiter (v3) by hand through the kernel debugger.
#   kd_spmi.ps1 -Read '1:0x1740:2','1:0x1a40:2'        sid:address:length (length 1..8)
#   kd_spmi.ps1 -Write '1:0x1740:0x34'                 one byte (needs -Force; changes hardware state)
# core 0x0800F000 (mapping table at +0x800), write channels 0x08400000, observer 0x09400000,
# 0x8000 per APID; CMD +0, STATUS +8 (1 done, 2 failure, 4 denied, 8 dropped), WDATA0 +0x10, RDATA0 +0x18.
param([string[]]$Read, [string]$Write = '', [switch]$Force)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\kd_lav.ps1"
$mapFile = Join-Path $PSScriptRoot 'kd_logs\spmi_map.txt'
if (-not (Test-Path $mapFile)) {
  $r = Invoke-LavKd '!dd [uc] 0800f800 L200' 90
  $vals = @(); foreach ($l in $r) { if ($l -match '^#\s*800f[89a-f][0-9a-f]{2}\s+(.*)$') { $vals += ($Matches[1].Trim() -split '\s+') } }
  if ($vals.Count -ne 512) { throw "mapping table read failed ($($vals.Count) entries)" }
  $vals | Set-Content $mapFile
}
$vals = Get-Content $mapFile
$map = @{}
for ($i = 0; $i -lt 512; $i++) { $v = [Convert]::ToInt64($vals[$i], 16); if ($v -ne 0) { $map[[int](($v -shr 8) -band 0xFFF)] = $i } }
function Apid([int]$sid, [int]$addr) {
  $ppid = [int](($sid -shl 8) -bor ($addr -shr 8))
  if (-not $map.ContainsKey($ppid)) { throw ('no APID for ppid 0x{0:x3}' -f $ppid) }
  return $map[$ppid]
}
if ($Read) {
  $cmd = ''; $specs = @()
  foreach ($s in $Read) {
    $p = $s -split ':'; $sid = [int]$p[0]; $addr = [Convert]::ToInt32($p[1], 16); $len = if ($p.Count -gt 2) { [int]$p[2] } else { 1 }
    $base = 0x09400000 + 0x8000 * (Apid $sid $addr)
    $c = (1 -shl 27) -bor (($addr -band 0xff) -shl 4) -bor ($len - 1)
    $cmd += ('!ed [uc] {0:x} {1:x}; .echo SPMI{2}; !dd [uc] {3:x} L1; !dd [uc] {4:x} L2; ' -f $base, $c, $specs.Count, ($base + 8), ($base + 0x18))
    $specs += , @($sid, $addr, $len)
  }
  $r = Invoke-LavKd $cmd.TrimEnd(' ', ';') 90
  $cur = -1; $st = @{}; $data = @{}
  foreach ($l in $r) {
    if ($l -match '^SPMI(\d+)') { $cur = [int]$Matches[1]; continue }
    if ($cur -ge 0 -and $l -match '^#\s*[0-9a-f]+\s+([0-9a-f]{8})(\s+([0-9a-f]{8}))?') {
      if (-not $st.ContainsKey($cur)) { $st[$cur] = $Matches[1] } elseif (-not $data.ContainsKey($cur)) { $data[$cur] = @($Matches[1], $Matches[3]) }
    }
  }
  for ($i = 0; $i -lt $specs.Count; $i++) {
    $sid, $addr, $len = $specs[$i]
    $bytes = @()
    if ($data.ContainsKey($i)) {
      $q = [Convert]::ToUInt64($data[$i][1] + $data[$i][0], 16)
      for ($k = 0; $k -lt $len; $k++) { $bytes += '{0:x2}' -f (($q -shr (8 * $k)) -band 0xff) }
    }
    '{0}:0x{1:x4} status={2} data={3}' -f $sid, $addr, $st[$i], ($bytes -join ' ')
  }
}
if ($Write) {
  if (-not $Force) { throw 'writing PMIC registers changes hardware state: pass -Force' }
  $p = $Write -split ':'; $sid = [int]$p[0]; $addr = [Convert]::ToInt32($p[1], 16); $val = [Convert]::ToInt32($p[2], 16)
  $base = 0x08400000 + 0x8000 * (Apid $sid $addr)
  $c = (0 -shl 27) -bor (($addr -band 0xff) -shl 4) -bor 0
  $r = Invoke-LavKd ('!ed [uc] {0:x} {1:x}; !ed [uc] {2:x} {3:x}; .echo SPMIW; !dd [uc] {4:x} L1' -f ($base + 0x10), $val, $base, $c, ($base + 8)) 60
  $m = $r | Select-String '^#\s*[0-9a-f]+\s+([0-9a-f]{8})' | Select-Object -Last 1
  '{0}:0x{1:x4} <- {2:x2} status={3}' -f $sid, $addr, $val, $m.Matches[0].Groups[1].Value
}
