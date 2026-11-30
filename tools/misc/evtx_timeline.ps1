# Merge every .evtx of a phone dump into one timeline per boot.
#   evtx_timeline.ps1 [-Dump <dir>] [-Boots 2]
# The phone has no RTC, so wall-clock times of different boots overlap; inside one log the record
# order is still chronological, so every log is cut into boots at each backward time jump and the
# cuts are matched against the "OS started" events (Kernel-General 12) of the System log.
param([string]$Dump = '', [int]$Boots = 2)
$ErrorActionPreference = 'Continue'
if (-not $Dump) { $Dump = (Get-Content "$PSScriptRoot\phone_dump\current.txt").Trim() }
Add-Type -AssemblyName System.Core
function Read-Log($path) {
  $q = New-Object System.Diagnostics.Eventing.Reader.EventLogQuery($path, [System.Diagnostics.Eventing.Reader.PathType]::FilePath)
  $rd = $null
  try { $rd = New-Object System.Diagnostics.Eventing.Reader.EventLogReader($q) } catch { return @() }
  $l = New-Object System.Collections.Generic.List[object]
  while ($true) {
    $e = $null
    try { $e = $rd.ReadEvent() } catch { break }
    if ($null -eq $e) { break }
    $l.Add($e)
  }
  return $l
}
function Text($e) {
  $m = $null
  try { $m = $e.FormatDescription() } catch {}
  if (-not $m) {
    $v = @(); foreach ($p in $e.Properties) { $s = "$($p.Value)"; if ($s.Length -gt 120) { $s = $s.Substring(0, 120) }; $v += $s }
    $m = '[' + ($v -join ' | ') + ']'
  }
  $m = ($m -replace '\s+', ' ')
  if ($m.Length -gt 420) { $m = $m.Substring(0, 420) }
  return $m
}

# boot starts from the System log
$sys = Read-Log "$Dump\evtx\System.evtx"
$starts = @($sys | Where-Object { $_.Id -eq 12 -and $_.ProviderName -eq 'Microsoft-Windows-Kernel-General' } | ForEach-Object { $_.TimeCreated })
"boots in System log: $($starts.Count); last: $(($starts | Select-Object -Last 6 | ForEach-Object { $_.ToString('HH:mm:ss') }) -join ', ')"
$want = @($starts | Select-Object -Last $Boots)

$all = @{}; for ($b = 0; $b -lt $want.Count; $b++) { $all[$b] = New-Object System.Collections.Generic.List[object] }
$summary = New-Object System.Collections.Generic.List[string]
foreach ($f in (Get-ChildItem "$Dump\evtx" -Filter *.evtx | Where-Object Length -gt 69632 | Sort-Object Name)) {
  $short = ($f.BaseName -replace '^Microsoft-Windows-', '' -replace '%4', '/')
  $ev = if ($f.Name -eq 'System.evtx') { $sys } else { Read-Log $f.FullName }
  if ($ev.Count -eq 0) { continue }
  # the clock is monotonic across boots (each boot continues from the last saved time), so the
  # boot of an event is simply the last "OS started" time before it
  # (the boot clock restarts ~2.5 min after the previous boot's start, so times of consecutive
  #  boots overlap: cut at backward time jumps first, then at the boot start inside the last piece)
  $segs = New-Object System.Collections.Generic.List[object]
  $cur = New-Object System.Collections.Generic.List[object]; $prev = $null
  foreach ($e in $ev) {
    if ($null -eq $e.TimeCreated) { continue }
    if ($prev -and $e.TimeCreated -lt $prev.AddSeconds(-20)) { $segs.Add($cur); $cur = New-Object System.Collections.Generic.List[object] }
    $cur.Add($e); $prev = $e.TimeCreated
  }
  $segs.Add($cur)
  $L = $want.Count - 1; $tl = $want[$L].AddSeconds(-5)
  $tp = if ($L -ge 1) { $want[$L - 1].AddSeconds(-5) } else { [datetime]::MaxValue }
  $cnt = @{}
  $last = $segs[$segs.Count - 1]
  foreach ($e in $last) {
    $b = -1
    if ($e.TimeCreated -ge $tl) { $b = $L } elseif ($e.TimeCreated -ge $tp) { $b = $L - 1 }
    if ($b -ge 0) { $all[$b].Add([pscustomobject]@{ T = $e.TimeCreated; Log = $short; E = $e }); $cnt[$b] = 1 + [int]$cnt[$b] }
  }
  if ($L -ge 1 -and $segs.Count -ge 2 -and $last.Count -gt 0 -and $last[0].TimeCreated -ge $tl) {
    foreach ($e in $segs[$segs.Count - 2]) {
      if ($e.TimeCreated -ge $tp) { $all[$L - 1].Add([pscustomobject]@{ T = $e.TimeCreated; Log = $short; E = $e }); $cnt[$L - 1] = 1 + [int]$cnt[$L - 1] }
    }
  }
  foreach ($k in ($cnt.Keys | Sort-Object)) { $summary.Add(("{0,-52} boot{1} n={2,5} segs={3}" -f $short, $k, $cnt[$k], $segs.Count)) }
}
$summary | Set-Content "$Dump\_timeline_summary.txt" -Encoding UTF8
for ($b = 0; $b -lt $want.Count; $b++) {
  $out = "$Dump\_timeline_boot$b.txt"
  $t0 = $want[$b]
  $rows = $all[$b] | Sort-Object T
  $lines = foreach ($r in $rows) {
    $e = $r.E
    "{0,8:F1} {1:HH:mm:ss.fff} {2,-34} {3,-38} {4,5} L{5} p{6,-5} {7}" -f ($r.T - $t0).TotalSeconds, $r.T, $r.Log, ($e.ProviderName -replace '^Microsoft-Windows-', ''), $e.Id, $e.Level, $e.ProcessId, (Text $e)
  }
  $lines | Set-Content $out -Encoding UTF8
  "boot$b start $($t0.ToString('HH:mm:ss')) events $(@($rows).Count) -> $out"
}
