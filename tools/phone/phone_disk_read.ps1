# Sequential read speed of the phone's disk without admin rights: unbuffered 1 MB reads of the
# largest files in the system directory (so the file cache cannot help).
Add-Type @"
using System; using System.IO; using System.Runtime.InteropServices; using Microsoft.Win32.SafeHandles;
public static class LavRd {
  [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
  static extern SafeFileHandle CreateFileW(string n, uint access, uint share, IntPtr sa, uint disp, uint flags, IntPtr t);
  [DllImport("kernel32.dll", SetLastError = true)] static extern bool ReadFile(SafeFileHandle h, IntPtr buf, uint n, out uint got, IntPtr ov);
  [DllImport("kernel32.dll")] static extern IntPtr VirtualAlloc(IntPtr a, UIntPtr size, uint type, uint prot);
  public static long Read(string path, out double seconds) {
    seconds = 0;
    SafeFileHandle h = CreateFileW(path, 0x80000000, 7, IntPtr.Zero, 3, 0x20000000 | 0x08000000, IntPtr.Zero);  // NO_BUFFERING | SEQUENTIAL_SCAN
    if (h.IsInvalid) return -1;
    IntPtr buf = VirtualAlloc(IntPtr.Zero, (UIntPtr)(1 << 20), 0x3000, 4);
    long total = 0; uint got; var sw = System.Diagnostics.Stopwatch.StartNew();
    while (ReadFile(h, buf, 1 << 20, out got, IntPtr.Zero) && got > 0) total += got;
    sw.Stop(); seconds = sw.Elapsed.TotalSeconds; h.Close(); return total;
  }
}
"@
$sys = if ([Environment]::Is64BitProcess) { "$env:windir\System32" } else { "$env:windir\Sysnative" }
$files = Get-ChildItem $sys -File -ErrorAction SilentlyContinue | Sort-Object Length -Descending | Select-Object -First 12
$bytes = 0; $secs = 0.0
foreach ($f in $files) {
  $s = 0.0; $n = [LavRd]::Read($f.FullName, [ref]$s)
  if ($n -gt 0) { $bytes += $n; $secs += $s; "{0,-28} {1,6:F1} MB  {2,6:F1} MB/s" -f $f.Name, ($n / 1MB), ($n / 1MB / $s) }
}
"TOTAL {0:F0} MB in {1:F2} s = {2:F1} MB/s" -f ($bytes / 1MB), $secs, ($bytes / 1MB / [Math]::Max($secs, 0.001))
