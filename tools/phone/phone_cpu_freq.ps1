# Real CPU frequency per core on the phone: cycles counted by the thread cycle counter during a
# 1-second busy loop pinned to one core, plus loop throughput as a cross-check.
Add-Type @"
using System; using System.Runtime.InteropServices; using System.Diagnostics;
public static class LavCpu {
  [DllImport("kernel32.dll")] static extern IntPtr GetCurrentThread();
  [DllImport("kernel32.dll")] static extern bool QueryThreadCycleTime(IntPtr h, out ulong c);
  [DllImport("kernel32.dll")] static extern UIntPtr SetThreadAffinityMask(IntPtr h, UIntPtr m);
  public static string Run(int cpu) {
    SetThreadAffinityMask(GetCurrentThread(), (UIntPtr)(1u << cpu));
    System.Threading.Thread.Sleep(50);
    ulong c0, c1; long n = 0; double x = 1; uint h = 1;
    Stopwatch sw = Stopwatch.StartNew(); QueryThreadCycleTime(GetCurrentThread(), out c0);
    while (sw.ElapsedMilliseconds < 1000) { for (int i = 0; i < 100000; i++) { x = x * 1.0000001 + 0.5; h = h * 1664525u + 1013904223u; } n++; }
    QueryThreadCycleTime(GetCurrentThread(), out c1); double s = sw.Elapsed.TotalSeconds;
    return String.Format("cpu{0}: {1,7:F0} Mcycles/s   {2,6:F1} Mloops/s   ({3})", cpu, (c1 - c0) / s / 1e6, n * 0.1 / s, h + (uint)x);
  }
}
"@
"timer freq: $([Diagnostics.Stopwatch]::Frequency) Hz"
0..7 | ForEach-Object { [LavCpu]::Run($_) }
