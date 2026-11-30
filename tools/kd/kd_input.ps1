# Remote mouse / keyboard for the phone: writes a command into the LavTouch (>= 0.3.0) mailbox
# gRemote through the kernel debugger; the driver replays it as HID input.
#   kd_input.ps1 -Click 540,1200        -DoubleClick x,y      -RightClick x,y     -Move x,y
#   kd_input.ps1 -Drag 540,1800,540,600
#   kd_input.ps1 -Type 'powershell'     (US layout must be active on the phone)
#   kd_input.ps1 -Keys 'win+r'          -Keys 'enter','alt+f4','ctrl+shift+esc','win'
# Coordinates are real screen pixels (1080x2340); -Scale 2 takes them from a half-size screenshot.
param([int[]]$Click, [int[]]$DoubleClick, [int[]]$RightClick, [int[]]$Move, [int[]]$Drag,
      [string]$Type = '', [string[]]$Keys, [int]$Scale = 1)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\kd_lav.ps1"
$named = @{ enter = 40; esc = 41; backspace = 42; tab = 43; space = 44; delete = 76; right = 79; left = 80; down = 81; up = 82
            home = 74; pgup = 75; end = 77; pgdn = 78; insert = 73; printscreen = 70; menu = 101
            f1 = 58; f2 = 59; f3 = 60; f4 = 61; f5 = 62; f6 = 63; f7 = 64; f8 = 65; f9 = 66; f10 = 67; f11 = 68; f12 = 69 }
$modbit = @{ ctrl = 1; shift = 2; alt = 4; win = 8 }
$plain = "-=[]\`0;'``,./"; $plainU = 45, 46, 47, 48, 49, 0, 51, 52, 53, 54, 55, 56
$shift = '!@#$%^&*()'; $shift2 = "_+{}|`0:`"~<>?"
function CharKey([char]$c) {
  if ($c -cge 'a' -and $c -cle 'z') { return 0, (4 + [int]$c - [int][char]'a') }
  if ($c -cge 'A' -and $c -cle 'Z') { return 2, (4 + [int]$c - [int][char]'A') }
  if ($c -ge '1' -and $c -le '9') { return 0, (30 + [int]$c - [int][char]'1') }
  if ($c -eq '0') { return 0, 39 }
  if ($c -eq ' ') { return 0, 44 }
  if ($c -eq "`n") { return 0, 40 }
  if ($c -eq "`t") { return 0, 43 }
  $i = $shift.IndexOf($c); if ($i -ge 0) { return 2, (30 + $i) }
  $i = $plain.IndexOf($c); if ($i -ge 0 -and $plainU[$i]) { return 0, $plainU[$i] }
  $i = $shift2.IndexOf($c); if ($i -ge 0 -and $plainU[$i]) { return 2, $plainU[$i] }
  throw "no key for character '$c'"
}
$op = 0; $a = 0, 0, 0, 0; $pairs = New-Object System.Collections.Generic.List[int]
if ($Click)       { $op = 1; $a[0] = $Click[0] * $Scale; $a[1] = $Click[1] * $Scale }
elseif ($DoubleClick) { $op = 2; $a[0] = $DoubleClick[0] * $Scale; $a[1] = $DoubleClick[1] * $Scale }
elseif ($RightClick)  { $op = 3; $a[0] = $RightClick[0] * $Scale; $a[1] = $RightClick[1] * $Scale }
elseif ($Move)        { $op = 4; $a[0] = $Move[0] * $Scale; $a[1] = $Move[1] * $Scale }
elseif ($Drag)        { $op = 5; for ($i = 0; $i -lt 4; $i++) { $a[$i] = $Drag[$i] * $Scale } }
elseif ($Type)        { $op = 6; foreach ($c in $Type.ToCharArray()) { $k = CharKey $c; $pairs.Add($k[0]); $pairs.Add($k[1]) } }
elseif ($Keys) {
  $op = 6
  foreach ($combo in $Keys) {
    $mods = 0; $usage = 0
    foreach ($p in ($combo.ToLower() -split '\+')) {
      if ($modbit.ContainsKey($p)) { $mods = $mods -bor $modbit[$p] }
      elseif ($named.ContainsKey($p)) { $usage = $named[$p] }
      elseif ($p.Length -eq 1) { $usage = (CharKey ([char]$p))[1] }
      else { throw "unknown key '$p'" }
    }
    $pairs.Add($mods); $pairs.Add($usage)
  }
} else { throw 'nothing to do' }
if ($pairs.Count -gt 400) { throw 'too many keys for one call (max 200)' }

$base = Get-LavBase
$rem = Get-LavRva 'gRemote'
$seq = [int]((Get-Date).Ticks / 100000 % 0x7fffff00) + 1
$cmd = ("ed 0x$base+0x{0:x} {1:x} {2:x} {3:x} {4:x} {5:x} {6:x}" -f ($rem + 0xC), $op, $a[0], $a[1], $a[2], $a[3], ($pairs.Count / 2))
if ($pairs.Count) { $cmd += ("; eb 0x$base+0x{0:x} " -f ($rem + 0x24)) + (($pairs | ForEach-Object { '{0:x2}' -f $_ }) -join ' ') }
$cmd += ("; ed 0x$base+0x{0:x} {1:x}; dd 0x$base+0x{2:x} L3" -f ($rem + 4), $seq, $rem)
$r = Invoke-LavKd $cmd 40
$ok = $r | Select-String '5256414c' | Select-Object -Last 1
if (-not $ok) { throw "mailbox not found (old driver in the phone?): $(($r | Select-Object -Last 3) -join ' | ')" }
Start-Sleep -Milliseconds (300 + 80 * ($pairs.Count / 2) + $(if ($op -eq 5) { 700 } else { 0 }))
"sent op=$op seq=$seq keys=$($pairs.Count / 2)"
