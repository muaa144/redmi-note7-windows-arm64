# Phone in TWRP: export the Windows partition (p66, NTFS "WinARM") to the PC as a USB disk, copy files into it,
# verify by hash, flush. The microSD is never touched.
#   twrp_copy_files.ps1 -Src a.exe,b.exe [-Dest lav]
param([Parameter(Mandatory)][string[]]$Src, [string]$Dest = 'lav')
$ErrorActionPreference = 'Stop'
$Src = @($Src | ForEach-Object { $_ -split ',' } | ForEach-Object { (Resolve-Path $_.Trim()).Path })
$P = Split-Path $PSScriptRoot
$adb = "$P\tools\platform-tools\adb.exe"
function Wait-Recovery($sec) { for ($i = 0; $i -lt $sec/2; $i++) { if ((& $adb devices) -match 'recovery') { return $true }; Start-Sleep 2 }; return $false }
if (-not (Wait-Recovery 20)) { "no TWRP"; exit 1 }
& $adb shell 'setprop sys.usb.config adb' | Out-Null
Start-Sleep 8
if (-not (Wait-Recovery 60)) { "adb lost after MTP off"; exit 2 }
Start-Sleep 4
$ok = $false
for ($try = 1; $try -le 3 -and -not $ok; $try++) {
  "export partitions (try $try)"
  & $adb push "$P\windows\usb_msc.sh" /tmp/usb_msc.sh | Out-Null
  & $adb shell 'sed -i "s/\r$//" /tmp/usb_msc.sh; (setsid nohup sh /tmp/usb_msc.sh > /tmp/msc.log 2>&1 &)'
  $w = $null
  for ($i = 0; $i -lt 40 -and -not $w; $i++) { Start-Sleep 2; $w = (Get-Volume -FileSystemLabel WinARM -ErrorAction SilentlyContinue).DriveLetter }
  if (-not $w) { "  WinARM did not appear"; Wait-Recovery 60 | Out-Null; continue }
  if ((Get-Partition -DriveLetter $w | Get-Disk).FriendlyName -notmatch 'File-Stor Gadget') { "WinARM is not on the phone"; exit 3 }
  $v = Get-Volume -DriveLetter $w
  "  WinARM = ${w}:  free $([int]($v.SizeRemaining/1MB)) MB of $([int]($v.Size/1MB)) MB"
  try {
    New-Item -ItemType Directory -Force "${w}:\$Dest" | Out-Null
    $ok = $true
    foreach ($s in $Src) {
      $n = Split-Path $s -Leaf
      Copy-Item $s "${w}:\$Dest\$n" -Force -ErrorAction Stop
      Write-VolumeCache -DriveLetter $w -ErrorAction Stop
      $a = (Get-FileHash $s).Hash; $b = (Get-FileHash "${w}:\$Dest\$n" -ErrorAction Stop).Hash
      "  $n  local=$($a.Substring(0,16)) phone=$($b.Substring(0,16))"
      if ($a -ne $b) { $ok = $false }
    }
    Write-VolumeCache -DriveLetter $w
    "  free after: $([int]((Get-Volume -DriveLetter $w).SizeRemaining/1MB)) MB"
  } catch { "  copy failed: $($_.Exception.Message)"; $ok = $false; Wait-Recovery 60 | Out-Null }
}
if (-not $ok) { "copy failed"; exit 4 }
"DONE"
