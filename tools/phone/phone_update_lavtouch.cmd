@echo off
rem Live update of lavtouch.sys on the running phone (run elevated): keep the old file as
rem lavtouch_prev.sys, drop the new one in, set "power button = shut down", restart the device.
chcp 437 >nul
set LOG=C:\lav\upd.txt
echo == %DATE% %TIME% > %LOG%
net session >nul 2>&1
if errorlevel 1 ( echo NOT ELEVATED >> %LOG% & exit /b 1 )
cd /d C:\Windows\System32\drivers
if not exist C:\lav\lavtouch_new.sys ( echo no new file >> %LOG% & exit /b 2 )
rem the file was placed offline (TWRP): administrators only have read access to it
takeown /f lavtouch.sys /a >> %LOG% 2>&1
icacls lavtouch.sys /grant *S-1-5-32-544:F >> %LOG% 2>&1
if exist lavtouch_prev.sys ( takeown /f lavtouch_prev.sys /a >nul 2>&1 & icacls lavtouch_prev.sys /grant *S-1-5-32-544:F >nul 2>&1 & del /f /q lavtouch_prev.sys >> %LOG% 2>&1 )
ren lavtouch.sys lavtouch_prev.sys >> %LOG% 2>&1
if exist lavtouch.sys ( echo RENAME FAILED - nothing changed >> %LOG% & exit /b 3 )
copy /y C:\lav\lavtouch_new.sys lavtouch.sys >> %LOG% 2>&1
if not exist lavtouch.sys ( ren lavtouch_prev.sys lavtouch.sys & echo COPY FAILED - old file restored >> %LOG% & exit /b 4 )
dir lavtouch*.sys | findstr /i lavtouch >> %LOG%
powercfg /setacvalueindex SCHEME_CURRENT SUB_BUTTONS PBUTTONACTION 3 >> %LOG% 2>&1
powercfg /setdcvalueindex SCHEME_CURRENT SUB_BUTTONS PBUTTONACTION 3 >> %LOG% 2>&1
powercfg /setactive SCHEME_CURRENT >> %LOG% 2>&1
echo == restart-device >> %LOG%
pnputil /restart-device "ACPI\LAVT0001\0" >> %LOG% 2>&1
echo == rc %ERRORLEVEL% >> %LOG%
