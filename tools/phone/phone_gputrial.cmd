@echo off
rem Arm ONE GPU trial boot from the running phone (run elevated) and reboot into it:
rem finds the BCD entry whose load options are LAVGPU=1, puts it into {bootmgr} bootsequence,
rem registers the watchdog (C:\lav\gpuwatch.cmd, HKCU RunOnce: reboots back to a normal boot unless
rem C:\lav\gpu_ok.flag appears within 7 minutes of the logon) and restarts Windows.
rem   gputrial.cmd          arm + reboot          gputrial.cmd arm    arm only (no reboot)
chcp 437 >nul
setlocal enabledelayedexpansion
set LOG=C:\lav\gputrial.txt
echo == %DATE% %TIME% > %LOG%
net session >nul 2>&1
if errorlevel 1 ( echo NOT ELEVATED >> %LOG% & exit /b 1 )
set ID=
set NEXT=0
set TRIAL=
for /f "usebackq tokens=1,2" %%a in (`bcdedit /enum all /v`) do (
  if "!NEXT!"=="1" ( set ID=%%b& set NEXT=0 )
  set L=%%a
  if "!L:~0,5!"=="-----" set NEXT=1
  if "%%b"=="LAVGPU=1" set TRIAL=!ID!
)
echo trial entry: !TRIAL! >> %LOG%
if "!TRIAL!"=="" ( echo NO TRIAL ENTRY >> %LOG% & exit /b 2 )
bcdedit /bootsequence !TRIAL! >> %LOG% 2>&1
if errorlevel 1 ( echo BOOTSEQUENCE FAILED >> %LOG% & exit /b 3 )
reg query HKLM\SYSTEM\CurrentControlSet\Services\lavsdhc\Parameters /v GpuGate >> %LOG% 2>&1
del /f /q C:\lav\gpu_ok.flag >nul 2>&1
reg add HKCU\Software\Microsoft\Windows\CurrentVersion\RunOnce /v LavGpuWatch /t REG_SZ /d "cmd /c C:\lav\gpuwatch.cmd" /f >> %LOG% 2>&1
echo == armed >> %LOG%
if /i "%1"=="arm" exit /b 0
shutdown /r /t 5 /f >> %LOG% 2>&1
