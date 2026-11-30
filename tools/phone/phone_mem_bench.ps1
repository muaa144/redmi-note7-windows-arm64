# Memory bandwidth on the phone: big block copies (far larger than the CPU caches), per core type.
$n = 128MB
$a = New-Object byte[] $n; $b = New-Object byte[] $n
for ($i = 0; $i -lt $n; $i += 4096) { $a[$i] = 1; $b[$i] = 2 }
$p = [Diagnostics.Process]::GetCurrentProcess()
foreach ($m in @(@('silver cpu0', 0x01), @('gold cpu4', 0x10))) {
  $p.ProcessorAffinity = [IntPtr]$m[1]
  [Array]::Copy($a, $b, $n)
  $best = 0
  for ($k = 0; $k -lt 5; $k++) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); [Array]::Copy($a, $b, $n); $sw.Stop()
    $mb = 128 / $sw.Elapsed.TotalSeconds; if ($mb -gt $best) { $best = $mb }
  }
  # small in-cache loop = CPU speed reference
  $s = New-Object byte[] 16384; $t = New-Object byte[] 16384
  $sw = [Diagnostics.Stopwatch]::StartNew(); for ($k = 0; $k -lt 200000; $k++) { [Array]::Copy($s, $t, 16384) }; $sw.Stop()
  "{0}: copy 128MB = {1:N0} MB/s; in-cache copy = {2:N0} MB/s" -f $m[0], $best, (200000 * 16384 / 1MB / $sw.Elapsed.TotalSeconds)
}
