# Power state as Windows sees it (run on the phone).
Add-Type -AssemblyName System.Windows.Forms
$s = [System.Windows.Forms.SystemInformation]::PowerStatus
"line=$($s.PowerLineStatus) charge=$($s.BatteryChargeStatus) percent=$([int]($s.BatteryLifePercent * 100))"
"== power button action (0 nothing 1 sleep 2 hibernate 3 shut down)"
(powercfg /query SCHEME_CURRENT SUB_BUTTONS PBUTTONACTION) -match 'ндекс|ndex'
"== processor idle disable (1 = cores never sleep)"
(powercfg /query SCHEME_CURRENT SUB_PROCESSOR IDLEDISABLE) -match 'ндекс|ndex'
"== HID devices"
Get-CimInstance Win32_PnPEntity | Where-Object { $_.PNPDeviceID -like 'HID\HID_DEVICE_SYSTEM_VHF*' } | ForEach-Object { "$($_.Status) $($_.Name) [$($_.PNPDeviceID)]" }
(Get-Service hidserv).Status
