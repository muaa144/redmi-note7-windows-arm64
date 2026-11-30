# What did the Windows loader (winload) have to read before the kernel started? (run on the phone)
# Kernel modules in load order (EnumDeviceDrivers): everything up to the first non-boot-start
# driver was loaded by winload. Sizes: logical and on-disk (compressed files are smaller on disk).
Add-Type @"
using System; using System.Text; using System.Runtime.InteropServices;
public static class LavMod {
  [DllImport("psapi.dll")] public static extern bool EnumDeviceDrivers([Out] IntPtr[] b, int cb, out int need);
  [DllImport("psapi.dll", CharSet = CharSet.Unicode)] public static extern int GetDeviceDriverFileNameW(IntPtr b, StringBuilder s, int n);
  [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] public static extern uint GetCompressedFileSizeW(string f, out uint high);
  public static long Disk(string f) { uint h; uint l = GetCompressedFileSizeW(f, out h); if (l == 0xFFFFFFFF && Marshal.GetLastWin32Error() != 0) return -1; return ((long)h << 32) | l; }
}
"@
# PowerShell on Windows 10 ARM is a 32-bit process under x86 emulation: its System32 is really
# SysWOW64. Nat() turns a path into the one that reaches the native directory.
function Nat([string]$p) { if ([Environment]::Is64BitProcess) { $p } else { $p -ireplace '\\System32(\\|$)', '\Sysnative$1' } }
"process: 64-bit=$([Environment]::Is64BitProcess) arch=$env:PROCESSOR_ARCHITECTURE"
$need = 0; $buf = New-Object IntPtr[] 1024
[void][LavMod]::EnumDeviceDrivers($buf, 1024 * [IntPtr]::Size, [ref]$need)
$n = [int]($need / [IntPtr]::Size)
$boot = @{}
Get-ChildItem HKLM:\SYSTEM\CurrentControlSet\Services | ForEach-Object {
  $p = Get-ItemProperty $_.PSPath -ErrorAction SilentlyContinue
  if ($p -and $p.PSObject.Properties['Start'] -and $p.Start -eq 0 -and $p.PSObject.Properties['ImagePath']) { $boot[[IO.Path]::GetFileName("$($p.ImagePath)").ToLower()] = 1 }
}
"modules loaded now: $n; boot-start services in registry: $($boot.Count)"
$rows = @(); $sb = New-Object Text.StringBuilder 520
for ($i = 0; $i -lt $n; $i++) {
  [void]$sb.Clear(); [void][LavMod]::GetDeviceDriverFileNameW($buf[$i], $sb, 520)
  $path = $sb.ToString() -replace '^\\SystemRoot\\', "$env:windir\" -replace '^\\\?\?\\', ''
  if ($path -notmatch '^[A-Za-z]:') { $path = Join-Path "$env:windir\System32\drivers" ([IO.Path]::GetFileName($path)) }
  $path = Nat $path
  if (-not (Test-Path -LiteralPath $path)) { $alt = Nat (Join-Path "$env:windir\System32" ([IO.Path]::GetFileName($path))); if (Test-Path -LiteralPath $alt) { $path = $alt } }
  $fi = Get-Item -LiteralPath $path -ErrorAction SilentlyContinue
  $rows += [pscustomobject]@{ I = $i; Name = [IO.Path]::GetFileName($path); Size = $(if ($fi) { $fi.Length } else { -1 }); Disk = $(if ($fi) { [LavMod]::Disk($path) } else { -1 }); Boot = $boot.ContainsKey([IO.Path]::GetFileName($path).ToLower()) }
}
# winload part = from the start to the last boot-start driver in the load order
$last = ($rows | Where-Object Boot | Select-Object -Last 1).I
$wl = $rows | Where-Object { $_.I -le $last }
"loaded by winload (modules 0..$last): $($wl.Count) files, logical $([int](($wl | Measure-Object Size -Sum).Sum / 1MB)) MB, on disk $([int](($wl | Measure-Object Disk -Sum).Sum / 1MB)) MB"
"  of them boot-start drivers: $(@($wl | Where-Object Boot).Count), logical $([int]((($wl | Where-Object Boot) | Measure-Object Size -Sum).Sum / 1MB)) MB"
"  largest:"; $wl | Sort-Object Size -Descending | Select-Object -First 12 | ForEach-Object { "    {0,-22} {1,9} {2,9} boot={3}" -f $_.Name, $_.Size, $_.Disk, $_.Boot }
"  first modules after winload's: " + (($rows | Where-Object { $_.I -gt $last } | Select-Object -First 6 | ForEach-Object Name) -join ', ')
"== other things winload reads"
$other = "$env:windir\System32\config\SYSTEM", "$env:windir\System32\config\ELAM", "$env:windir\System32\CodeIntegrity\bootcat.cache", "$env:windir\System32\CodeIntegrity\driver.stl",
         "$env:windir\AppPatch\drvmain.sdb", "$env:windir\System32\l_intl.nls", "$env:windir\System32\C_1251.NLS", "$env:windir\System32\C_866.NLS", "$env:windir\System32\C_437.NLS", "$env:windir\System32\C_1252.NLS",
         "$env:windir\System32\apisetschema.dll", "$env:windir\System32\bootres.dll", "$env:windir\System32\winload.efi", "$env:windir\System32\ntoskrnl.exe", "$env:windir\System32\hal.dll"
$tot = 0
foreach ($f0 in $other) { $f = Nat $f0; $fi = Get-Item -LiteralPath $f -Force -ErrorAction SilentlyContinue; if ($fi) { $d = [LavMod]::Disk($f); "    {0,-24} {1,10} on disk {2,10}" -f $fi.Name, $fi.Length, $d; if ($fi.Name -notmatch 'ntoskrnl|hal\.dll') { $tot += $fi.Length } } else { "    $([IO.Path]::GetFileName($f)) (missing)" } }
"  extra (hives, tables, loader itself): $([int]($tot / 1MB)) MB"
"== compression"
(& (Nat "$env:windir\System32\compact.exe") /compactos:query 2>&1 | Out-String).Trim()
"== catalogs the loader may consult"
$cr = Nat "$env:windir\System32\CatRoot"
"CatRoot: $(@(Get-ChildItem $cr -Recurse -File -ErrorAction SilentlyContinue).Count) files, $([int]((Get-ChildItem $cr -Recurse -File -ErrorAction SilentlyContinue | Measure-Object Length -Sum).Sum / 1MB)) MB"
"== done"
