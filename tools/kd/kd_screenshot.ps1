# Screenshot of the phone through the kernel debugger: dump the 1080x2340 BGRA framebuffer that
# LavTouch keeps mapped (gFb) and save it as PNG. The phone is paused ~15 s.
#   kd_screenshot.ps1 [-Out file.png] [-Scale 2] [-GfbRva 0x7078]
#   (-GfbRva: only for a running driver older than the one in driver\package_lavtouch; 0.2.1 = 0x7078)
param([string]$Out = '', [int]$Scale = 2, [long]$GfbRva = 0)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\kd_lav.ps1"
$bin = Join-Path $env:TEMP 'lav_fb.bin'
if (-not $Out) { $Out = Join-Path $PSScriptRoot ("screens\scr_{0:HHmmss}.png" -f (Get-Date)) }
New-Item -ItemType Directory -Force (Split-Path $Out) | Out-Null
Remove-Item $bin -ErrorAction SilentlyContinue
if (-not $GfbRva) { $GfbRva = Get-LavRva 'gFb' }
$base = Get-LavBase
# the driver's copy of the display rotation Windows uses (1 identity, 2 = 90, 3 = 180, 4 = 270):
# the framebuffer is always the portrait panel, the picture is turned here to match the desktop
$rotRva = 0; try { $rotRva = Get-LavRva 'gDispRot' } catch {}
$pre = if ($rotRva) { ".echo LAVROT; dd 0x$base+0x{0:x} L1; " -f $rotRva } else { '' }
$r = Invoke-LavKd ($pre + (".writemem $bin poi(0x$base+0x{0:x}) L?0x9A3F80" -f $GfbRva)) 120
$rot = 1
for ($i = 0; $i -lt $r.Count; $i++) { if ($r[$i] -match '^LAVROT' -and $r[$i + 1] -match '^[0-9a-f`]+\s+([0-9a-f]{8})') { $rot = [Convert]::ToInt32($Matches[1], 16) } }
if (-not (Test-Path $bin) -or (Get-Item $bin).Length -ne 10108800) { throw "dump failed: $(($r | Select-Object -Last 3) -join ' | ')" }
Add-Type -AssemblyName System.Drawing
$bytes = [IO.File]::ReadAllBytes($bin)
$bmp = New-Object System.Drawing.Bitmap(1080, 2340, [System.Drawing.Imaging.PixelFormat]::Format32bppRgb)
$bd = $bmp.LockBits((New-Object System.Drawing.Rectangle(0, 0, 1080, 2340)), 'WriteOnly', $bmp.PixelFormat)
[Runtime.InteropServices.Marshal]::Copy($bytes, 0, $bd.Scan0, $bytes.Length)
$bmp.UnlockBits($bd)
switch ($rot) { 2 { $bmp.RotateFlip('Rotate90FlipNone') } 3 { $bmp.RotateFlip('Rotate180FlipNone') } 4 { $bmp.RotateFlip('Rotate270FlipNone') } }
if ($Scale -gt 1) {
  $small = New-Object System.Drawing.Bitmap([int]($bmp.Width / $Scale), [int]($bmp.Height / $Scale))
  $g = [System.Drawing.Graphics]::FromImage($small); $g.InterpolationMode = 'HighQualityBicubic'
  $g.DrawImage($bmp, 0, 0, $small.Width, $small.Height); $g.Dispose(); $bmp.Dispose(); $bmp = $small
}
$bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
$Out
