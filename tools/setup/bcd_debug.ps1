# Make Windows boot on the phone verbose: boot menu, text mode, driver list, boot log, single CPU
$ErrorActionPreference = 'Continue'
$log = "$PSScriptRoot\bcd_debug.log"
Start-Transcript -Path $log -Force | Out-Null
$esp = (Get-Volume -FileSystemLabel 'ESP').DriveLetter
$d = Get-Partition -DriveLetter $esp | Get-Disk
if ($d.FriendlyName -notmatch 'File-Stor Gadget') { "ESP is not on the phone - abort"; Stop-Transcript; exit 1 }
$bcd = "${esp}:\EFI\Microsoft\Boot\BCD"
"BCD = $bcd"
$set = @(
  @('{bootmgr}', 'displaybootmenu', 'yes'), @('{bootmgr}', 'timeout', '5'),
  @('{default}', 'bootmenupolicy', 'Legacy'), @('{default}', 'sos', 'on'),
  @('{default}', 'bootuxdisabled', 'on'), @('{default}', 'quietboot', 'off'),
  @('{default}', 'bootlog', 'yes'), @('{default}', 'numproc', '1'))
foreach ($s in $set) { bcdedit.exe /store $bcd /set $s[0] $s[1] $s[2] | Out-Null; "set $($s -join ' ') rc=$LASTEXITCODE" }
bcdedit.exe /store $bcd /enum all
Stop-Transcript | Out-Null
