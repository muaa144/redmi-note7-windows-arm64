# Drive the kd.exe window started by kd_start.ps1:
#   kd_send.ps1 -Break                 Ctrl+C = break into the phone's kernel
#   kd_send.ps1 -Cmd '!running -it'    type a command + Enter (several: separate with ';' as kd does)
# Runs the console attach in a separate hidden PowerShell so this host's console is not touched.
param([switch]$Break, [string]$Cmd, [switch]$Inner, [switch]$FromFile)
$dir = Join-Path $PSScriptRoot 'kd_logs'
$kdpid = [int](Get-Content (Join-Path $dir 'kd.pid'))
if (-not $Inner) {
  $a = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"", '-Inner')
  if ($Break) { $a += '-Break' }
  # the command goes through a file: kd quoting (\" inside "...") must arrive byte-exact
  $cf = Join-Path $dir 'cmd.txt'; Remove-Item $cf -ErrorAction SilentlyContinue
  if ($Cmd)   { [IO.File]::WriteAllText($cf, $Cmd); $a += '-FromFile' }
  Start-Process powershell -WindowStyle Hidden -Wait -ArgumentList $a
  exit
}
if ($FromFile) { $Cmd = [IO.File]::ReadAllText((Join-Path $dir 'cmd.txt')) }
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class KdCon {
  [DllImport("kernel32.dll")] public static extern bool FreeConsole();
  [DllImport("kernel32.dll")] public static extern bool AttachConsole(int pid);
  [DllImport("kernel32.dll")] public static extern bool SetConsoleCtrlHandler(IntPtr h, bool add);
  [DllImport("kernel32.dll")] public static extern bool GenerateConsoleCtrlEvent(int ev, int grp);
  [DllImport("kernel32.dll", SetLastError=true)] public static extern IntPtr CreateFile(string n, uint a, uint s, IntPtr sa, uint c, uint f, IntPtr t);
  [StructLayout(LayoutKind.Explicit, CharSet=CharSet.Unicode)] public struct KEY {
    [FieldOffset(0)] public ushort Type; [FieldOffset(4)] public int Down; [FieldOffset(8)] public ushort Rep;
    [FieldOffset(10)] public ushort Vk; [FieldOffset(12)] public ushort Scan; [FieldOffset(14)] public char Ch; [FieldOffset(16)] public uint Ctl; }
  [DllImport("kernel32.dll", CharSet=CharSet.Unicode)] public static extern bool WriteConsoleInput(IntPtr h, KEY[] r, int n, out int w);
  public static void Type(string s) {
    IntPtr h = CreateFile("CONIN$", 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero);
    var r = new KEY[s.Length * 2]; int i = 0;
    foreach (char c in s) { foreach (int d in new[]{1,0}) { r[i].Type = 1; r[i].Down = d; r[i].Rep = 1; r[i].Ch = c; r[i].Vk = (ushort)(c == '\r' ? 13 : 0); i++; } }
    int w; WriteConsoleInput(h, r, r.Length, out w);
  }
}
'@
$r1 = [KdCon]::FreeConsole(); $r2 = [KdCon]::AttachConsole($kdpid); $e = [Runtime.InteropServices.Marshal]::GetLastWin32Error()
"free=$r1 attach=$r2 err=$e pid=$kdpid" | Set-Content (Join-Path $dir 'send_dbg.txt')
if ($Break) {
  [KdCon]::SetConsoleCtrlHandler([IntPtr]::Zero, $true) | Out-Null   # ignore it ourselves
  [KdCon]::GenerateConsoleCtrlEvent(0, 0) | Out-Null; Start-Sleep -Milliseconds 500; [KdCon]::GenerateConsoleCtrlEvent(1, 0) | Out-Null
  Start-Sleep -Milliseconds 300
}
if ($Cmd) { [KdCon]::Type($Cmd + "`r") }
[KdCon]::FreeConsole() | Out-Null
