# Start the host kernel debugger for the phone (KDNET over USB-EEM, see prepare_full_windows.ps1).
# kd.exe runs in its own console window; everything it prints goes to windows\kd_logs\kd_<time>.log.
# Commands / break-in are sent with kd_send.ps1.
param([switch]$InitialBreak, [string]$InitCmd = '')
$ErrorActionPreference = 'Stop'
$pkg = (Get-AppxPackage Microsoft.WinDbg).InstallLocation
$kd  = Join-Path $pkg 'amd64\kd.exe'
$dir = Join-Path $PSScriptRoot 'kd_logs'
New-Item -ItemType Directory -Force $dir | Out-Null
$log = Join-Path $dir ("kd_{0:yyyyMMdd_HHmmss}.log" -f (Get-Date))

# firewall: kd listens on UDP 50005 (rule added once, needs UAC)
if (-not (Get-NetFirewallRule -DisplayName 'KDNET lavender' -ErrorAction SilentlyContinue)) {
  # only kd.exe, only UDP 50005, only from the USB-EEM link-local network of the phone
  $c = "New-NetFirewallRule -DisplayName 'KDNET lavender' -Direction Inbound -Program '$kd' -Protocol UDP -LocalPort 50005 " +
       "-RemoteAddress 169.254.0.0/16 -Action Allow -Profile Any"
  Start-Process powershell -Verb RunAs -Wait -ArgumentList '-NoProfile', '-Command', $c
}

Get-Process kd -ErrorAction SilentlyContinue | Stop-Process -Force
$sym = 'srv*C:\symbols*https://msdl.microsoft.com/download/symbols'
$args2 = @('-k', 'net:port=50005,key=your.kdnet.key.here', '-y', $sym, '-logo', "`"$log`"")
if ($InitialBreak) { $args2 = @('-b') + $args2 }    # stop the kernel as soon as it connects (phase 0)
if ($InitCmd) { $args2 += @('-c', "`"$InitCmd`"") } # run at the first prompt (initial break)
$p = Start-Process $kd -PassThru -ArgumentList $args2
$p.Id | Set-Content (Join-Path $dir 'kd.pid')
$log | Set-Content (Join-Path $dir 'current.txt')
"kd started, pid $($p.Id), log $log"
