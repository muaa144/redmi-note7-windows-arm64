@echo off
rem Make the Adreno the preferred GPU of 3DMark03 / 3DMark05 (per-user setting, no elevation).
set K=HKCU\Software\Microsoft\DirectX\UserGpuPreferences
reg add "%K%" /v "C:\Program Files (x86)\Futuremark\3DMark03\3DMark03.exe" /t REG_SZ /d "GpuPreference=2;" /f > C:\lav\gpupref.txt 2>&1
reg add "%K%" /v "C:\Program Files (x86)\Futuremark\3DMark05\3DMark05.exe" /t REG_SZ /d "GpuPreference=2;" /f >> C:\lav\gpupref.txt 2>&1
reg query "%K%" >> C:\lav\gpupref.txt 2>&1
