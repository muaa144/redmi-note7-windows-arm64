# How long did this boot take? Times relative to the kernel start, from Windows' own records.
$boot = (Get-CimInstance Win32_OperatingSystem).LastBootUpTime
"kernel start (LastBootUpTime): $($boot.ToString('HH:mm:ss.fff'))"
function Rel($t) { if ($t) { '{0,6:F1} s' -f ($t - $boot).TotalSeconds } else { '   n/a' } }
$rows = @()
try { $e = Get-WinEvent -FilterHashtable @{ LogName = 'System'; Id = 6005; StartTime = $boot.AddSeconds(-5) } -MaxEvents 1 -ErrorAction Stop; $rows += [pscustomobject]@{ T = $e.TimeCreated; What = 'event log service started' } } catch {}
try { $e = Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'Microsoft-Windows-Winlogon'; Id = 7001; StartTime = $boot.AddSeconds(-5) } -MaxEvents 1 -ErrorAction Stop; $rows += [pscustomobject]@{ T = $e.TimeCreated; What = 'user logged on (end of "Welcome")' } } catch {}
try {
  $sc = Get-WinEvent -FilterHashtable @{ LogName = 'Microsoft-Windows-Shell-Core/Operational'; StartTime = $boot.AddSeconds(-5) } -ErrorAction Stop | Sort-Object TimeCreated
  $a = $sc | Where-Object { $_.Id -eq 62170 } | Select-Object -First 1; if ($a) { $rows += [pscustomobject]@{ T = $a.TimeCreated; What = 'shell logon tasks started' } }
  $b = $sc | Where-Object { $_.Id -eq 62171 -and $_.Message -match 'AllLogonTasks' } | Select-Object -First 1; if ($b) { $rows += [pscustomobject]@{ T = $b.TimeCreated; What = 'shell logon tasks finished (desktop shown)' } }
  $c = $sc | Where-Object { $_.Id -eq 9706 } | Select-Object -Last 1; if ($c) { $rows += [pscustomobject]@{ T = $c.TimeCreated; What = 'autostart programs launched' } }
} catch { "shell log: $($_.Exception.Message)" }
foreach ($n in 'explorer', 'sihost', 'StartMenuExperienceHost', 'SearchApp') {
  $p = Get-Process $n -ErrorAction SilentlyContinue | Sort-Object StartTime | Select-Object -First 1
  if ($p) { try { $rows += [pscustomobject]@{ T = $p.StartTime; What = "process $n started" } } catch {} }
}
$rows | Sort-Object T | ForEach-Object { "$(Rel $_.T)  $($_.What)" }
