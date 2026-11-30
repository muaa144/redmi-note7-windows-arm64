@echo off
chcp 437 >nul
echo == services
for %%s in (WinDefend SecurityHealthService wscsvc WdNisSvc Sense mpssvc) do (
  echo -- %%s
  sc query %%s | findstr /i "STATE FAILED 1060"
  sc qc %%s | findstr /i "START_TYPE"
)
echo == files
dir /b "C:\Program Files\Windows Defender\MsMpEng.exe" 2>&1
dir /b "C:\ProgramData\Microsoft\Windows Defender\Platform" 2>&1
echo == policy
reg query "HKLM\SOFTWARE\Policies\Microsoft\Windows Defender" /s 2>&1
echo == status
powershell -NoProfile -Command "try { Get-MpComputerStatus | Select-Object AMServiceEnabled,AntivirusEnabled,RealTimeProtectionEnabled,AntivirusSignatureLastUpdated,AMProductVersion | Format-List } catch { $_.Exception.Message }" 2>&1
echo == done
