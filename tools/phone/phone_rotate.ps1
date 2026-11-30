# Screen orientation on the phone.   phone_rotate.ps1 [-Set 0|1|2|3] [-Test]
#   0 = portrait (panel native), 1 = landscape, 2 = portrait flipped, 3 = landscape flipped
# Without -Set it only reports. -Test asks the display driver whether it would accept the mode.
# Also writes HKLM\SYSTEM\CurrentControlSet\Services\lavtouch\Parameters\Rotation, which LavTouch
# reads to turn the touch coordinates the same way (needs admin; reported if it fails).
param([int]$Set = -1, [switch]$Test)
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class LavDisp {
  [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
  public struct DEVMODE {
    [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dmDeviceName;
    public short dmSpecVersion, dmDriverVersion, dmSize, dmDriverExtra; public int dmFields;
    public int dmPositionX, dmPositionY, dmDisplayOrientation, dmDisplayFixedOutput;
    public short dmColor, dmDuplex, dmYResolution, dmTTOption, dmCollate;
    [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dmFormName;
    public short dmLogPixels; public int dmBitsPerPel, dmPelsWidth, dmPelsHeight, dmDisplayFlags, dmDisplayFrequency;
    public int dmICMMethod, dmICMIntent, dmMediaType, dmDitherType, dmReserved1, dmReserved2, dmPanningWidth, dmPanningHeight;
  }
  [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern bool EnumDisplaySettingsW(string dev, int mode, ref DEVMODE dm);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int ChangeDisplaySettingsW(ref DEVMODE dm, int flags);
  static DEVMODE Cur(out bool ok) { DEVMODE d = new DEVMODE(); d.dmSize = (short)Marshal.SizeOf(typeof(DEVMODE)); ok = EnumDisplaySettingsW(null, -1, ref d); return d; }
  public static string Report() { bool ok; DEVMODE d = Cur(out ok); return String.Format("ok={0} size={1} {2}x{3} orientation={4} bpp={5} hz={6}", ok, Marshal.SizeOf(typeof(DEVMODE)), d.dmPelsWidth, d.dmPelsHeight, d.dmDisplayOrientation, d.dmBitsPerPel, d.dmDisplayFrequency); }
  // returns the ChangeDisplaySettings result: 0 ok, -1 failed, -2 bad mode, 1 restart needed
  public static int Rotate(int want, bool testOnly) {
    bool ok; DEVMODE d = Cur(out ok); if (!ok) return -100;
    if (((d.dmDisplayOrientation + want) % 2) == 1) { int t = d.dmPelsWidth; d.dmPelsWidth = d.dmPelsHeight; d.dmPelsHeight = t; }
    d.dmDisplayOrientation = want;
    d.dmFields = 0x80 | 0x80000 | 0x100000;      // DM_DISPLAYORIENTATION | DM_PELSWIDTH | DM_PELSHEIGHT
    int rc = ChangeDisplaySettingsW(ref d, 2);    // CDS_TEST
    if (rc != 0 || testOnly) return rc;
    return ChangeDisplaySettingsW(ref d, 1);      // CDS_UPDATEREGISTRY: kept for the next logon
  }
}
"@
"current: $([LavDisp]::Report())"
if ($Set -ge 0) {
  $rc = [LavDisp]::Rotate($Set, [bool]$Test)
  "$(if ($Test) { 'test' } else { 'apply' }) orientation ${Set}: rc=$rc (0 = accepted)"
  if ($rc -eq 0 -and -not $Test) {
    try {
      New-Item 'HKLM:\SYSTEM\CurrentControlSet\Services\lavtouch\Parameters' -Force -ErrorAction Stop | Out-Null
      Set-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Services\lavtouch\Parameters' Rotation $Set -Type DWord -ErrorAction Stop
      "touch rotation value written: $Set"
    } catch { "touch rotation value NOT written (needs admin): $($_.Exception.Message)" }
  }
  "now: $([LavDisp]::Report())"
}
