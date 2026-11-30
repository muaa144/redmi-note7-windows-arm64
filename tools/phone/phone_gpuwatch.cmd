@echo off
rem Watchdog of a GPU trial boot (started once at logon through HKCU RunOnce by gputrial.cmd):
rem if nobody confirms the boot (C:\lav\gpu_ok.flag) within 7 minutes, restart Windows cleanly.
rem The boot after a trial is always a normal one (bootsequence is one-shot), so the screen comes back.
chcp 437 >nul
echo == %DATE% %TIME% watchdog started > C:\lav\gpuwatch.txt
pnputil /enum-devices /class Display >> C:\lav\gpuwatch.txt 2>&1
ping -n 420 127.0.0.1 >nul
if exist C:\lav\gpu_ok.flag ( echo == %TIME% confirmed, no reboot >> C:\lav\gpuwatch.txt & exit /b 0 )
echo == %TIME% not confirmed, restarting >> C:\lav\gpuwatch.txt
shutdown /r /t 0 /f
