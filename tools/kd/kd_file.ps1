# File transfer with the running phone through the kernel debugger and the LavTouch (>= 0.3.0)
# mailbox: the host loads / saves the driver's 4 MB buffer with .readmem / .writemem, the driver
# writes / reads the file on the phone.
#   kd_file.ps1 -Push local.bin  -Remote 'C:\lav\in\local.bin'
#   kd_file.ps1 -Pull out.txt    -Remote 'C:\lav\out.txt'
param([string]$Push = '', [string]$Pull = '', [Parameter(Mandatory)][string]$Remote)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\kd_lav.ps1"
$base = Get-LavBase
$rem = Get-LavRva 'gRemote'
function Adr([long]$off) { '0x{0}+0x{1:x}' -f $base, ($rem + $off) }
$nt = '\??\' + $Remote
if ($nt.Length -gt 290) { throw 'remote path too long' }
$nameBytes = (([Text.Encoding]::ASCII.GetBytes($nt) + 0) | ForEach-Object { '{0:x2}' -f $_ }) -join ' '
$script:seq = [int]((Get-Date).Ticks / 100000 % 0x7fffff00) + 1
# one command: set it up (phone paused), let the driver run, read the result back
function Run-Op([int]$op, [long]$len, [long]$off, [string]$pre, [string]$post) {
  $script:seq++
  $cmd = "$pre ed $(Adr 0xC) {0:x} {1:x} {2:x}; eb $(Adr 0x24) $nameBytes; ed $(Adr 4) {3:x}" -f $op, $len, $off, $script:seq
  [void](Invoke-LavKd $cmd 150)
  for ($try = 0; $try -lt 20; $try++) {
    Start-Sleep -Milliseconds 700
    $chk = "dd $(Adr 4) L2; dd $(Adr 0x224) L2; dq $(Adr 0x240) L1"
    if ($post) { $chk += "; .if (dwo($(Adr 8)) == 0x" + $script:seq.ToString('x') + ") { $post }" }
    $r = Invoke-LavKd $chk 150
    $v = @($r | Select-String '^[0-9a-f]{8}`[0-9a-f]{8}\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s*$' | ForEach-Object { , @($_.Matches[0].Groups[1].Value, $_.Matches[0].Groups[2].Value) })
    $q = $r | Select-String '^[0-9a-f]{8}`[0-9a-f]{8}\s+([0-9a-f]{8})`([0-9a-f]{8})\s*$' | Select-Object -Last 1
    if ($v.Count -ge 2 -and [Convert]::ToInt64($v[0][1], 16) -eq $script:seq) {
      return [pscustomobject]@{ Status = $v[1][0]; Len = [Convert]::ToInt64($v[1][1], 16)
                                Size = $(if ($q) { [Convert]::ToInt64($q.Matches[0].Groups[1].Value + $q.Matches[0].Groups[2].Value, 16) } else { 0 }) }
    }
  }
  throw 'the driver did not answer (no LavTouch 0.3.0 in the phone, or it is busy)'
}
$chunk = 0x300000
$tmp = Join-Path $env:TEMP 'lav_xfer.bin'
if ($Push) {
  $data = [IO.File]::ReadAllBytes((Resolve-Path $Push))
  $off = 0
  do {
    $n = [Math]::Min($chunk, $data.Length - $off)
    $part = New-Object byte[] $n; [Array]::Copy($data, $off, $part, 0, $n)
    [IO.File]::WriteAllBytes($tmp, $part)
    $pre = if ($n -gt 0) { ".readmem $tmp poi($(Adr 0x230)) L?0x{0:x};" -f $n } else { '' }
    $res = Run-Op 7 $n $off $pre ''
    if ($res.Status -ne '00000000' -or $res.Len -ne $n) { throw "write failed at offset ${off}: status $($res.Status), wrote $($res.Len) of $n" }
    $off += $n
  } while ($off -lt $data.Length)
  "pushed $($data.Length) bytes -> $Remote"
} elseif ($Pull) {
  $out = New-Object System.IO.MemoryStream
  $off = 0
  do {
    Remove-Item $tmp -ErrorAction SilentlyContinue
    $res = Run-Op 8 $chunk $off '' (".if (dwo($(Adr 0x228)) != 0) { .writemem $tmp poi($(Adr 0x230)) L?dwo($(Adr 0x228)) }")
    if ($res.Status -ne '00000000') { throw "read failed: status $($res.Status)" }
    if ($res.Len -gt 0) { $b = [IO.File]::ReadAllBytes($tmp); $out.Write($b, 0, $b.Length) }
    $off += $res.Len
  } while ($res.Len -gt 0 -and $off -lt $res.Size)
  [IO.File]::WriteAllBytes($Pull, $out.ToArray())
  "pulled $($out.Length) bytes <- $Remote"
} else { throw 'use -Push or -Pull' }
