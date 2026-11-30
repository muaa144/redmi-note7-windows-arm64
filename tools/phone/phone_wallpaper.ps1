# Re-apply the desktop wallpaper so Windows renders it again for the current (landscape) resolution.
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class LavWp { [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)] public static extern bool SystemParametersInfoW(int a, int p, string s, int f); }
"@
$img = "$env:windir\Web\Wallpaper\Windows\img0.jpg"
$cur = (Get-ItemProperty 'HKCU:\Control Panel\Desktop').Wallpaper
"was: $cur"
Set-ItemProperty 'HKCU:\Control Panel\Desktop' WallpaperStyle 10        # fill
Set-ItemProperty 'HKCU:\Control Panel\Desktop' TileWallpaper 0
Remove-Item "$env:APPDATA\Microsoft\Windows\Themes\CachedFiles\*" -Force -ErrorAction SilentlyContinue
"set: $([LavWp]::SystemParametersInfoW(20, 0, $img, 3)) -> $img (exists: $(Test-Path $img))"
