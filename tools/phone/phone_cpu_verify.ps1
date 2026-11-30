# Correctness check after a CPU clock change: every core hashes the same 32 MB block several
# times; any difference between passes or cores means the core computes wrong at this clock/voltage.
param([int]$Passes = 6)
$rnd = New-Object Random 12345
$buf = New-Object byte[] (32MB); $rnd.NextBytes($buf)
$jobs = 0..7 | ForEach-Object {
  $cpu = $_
  $ps = [PowerShell]::Create()
  [void]$ps.AddScript({
    param($buf, $cpu, $passes)
    Add-Type -Namespace L -Name A -MemberDefinition '[DllImport("kernel32.dll")] public static extern IntPtr GetCurrentThread(); [DllImport("kernel32.dll")] public static extern UIntPtr SetThreadAffinityMask(IntPtr h, UIntPtr m);' -ErrorAction SilentlyContinue
    [void][L.A]::SetThreadAffinityMask([L.A]::GetCurrentThread(), [UIntPtr][uint32](1 -shl $cpu))
    $sha = [Security.Cryptography.SHA256]::Create(); $h = @()
    for ($i = 0; $i -lt $passes; $i++) { $h += [BitConverter]::ToString($sha.ComputeHash($buf)).Replace('-', '').Substring(0, 16) }
    "cpu$cpu " + (($h | Select-Object -Unique) -join ',') + " passes=$passes"
  }).AddArgument($buf).AddArgument($cpu).AddArgument($Passes)
  @{ ps = $ps; h = $ps.BeginInvoke() }
}
$sw = [Diagnostics.Stopwatch]::StartNew()
$out = $jobs | ForEach-Object { $_.ps.EndInvoke($_.h) }
$out
$u = @($out | ForEach-Object { ($_ -split ' ')[1] } | Select-Object -Unique)
"RESULT: $(if ($u.Count -eq 1) { 'OK - all cores agree' } else { 'MISMATCH' }) in $([int]$sw.Elapsed.TotalSeconds) s"
