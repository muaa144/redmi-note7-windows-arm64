# What Windows itself sees of the battery (run on the phone).
"== Win32_Battery (WMI, talks to the battery device directly)"
try { Get-CimInstance Win32_Battery | Format-List Name, DeviceID, EstimatedChargeRemaining, BatteryStatus, DesignVoltage, Chemistry | Out-String } catch { $_.Exception.Message }
"== GetSystemPowerStatus (power manager, needs the composite battery)"
Add-Type -AssemblyName System.Windows.Forms
$s = [System.Windows.Forms.SystemInformation]::PowerStatus
"line=$($s.PowerLineStatus) charge=$($s.BatteryChargeStatus) percent=$([int]($s.BatteryLifePercent * 100))"
"== battery / composite devices"
pnputil /enum-devices /class Battery 2>&1 | Out-String
pnputil /enum-devices /class System 2>&1 | Select-String -Context 0,6 'COMPOSITE|Composite' | Out-String
"== files"
Get-ChildItem C:\Windows\System32\drivers\compbatt.sys, C:\Windows\INF\battery.inf -ErrorAction SilentlyContinue | Select-Object Name, Length | Out-String
Get-ChildItem C:\Windows\System32\DriverStore\FileRepository -Filter 'battery.inf*' -Directory -ErrorAction SilentlyContinue | ForEach-Object { $_.FullName; (Get-ChildItem $_.FullName).Name -join ' ' }
"== done"
