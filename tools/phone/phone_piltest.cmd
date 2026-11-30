@echo off
rem Live TrustZone trial of the zap shader on the running phone (run elevated): loads a copy of
rem C:\lav\lavpil.sys as a plain kernel service "lavpilt<level>" with Parameters\SelfTest = %1
rem   1 = SMC probe only, 2 = + INIT_IMAGE / MEM_SETUP / copy, 3 = + AUTH_AND_RESET.
rem The driver traces every step to the kernel debugger (LAVPIL: ...) and to ...\Parameters\Diag.
rem A driver with an AddDevice routine cannot be stopped by "sc stop", so every level uses its own
rem service name and file copy; once per boot per level (a second run needs a reboot or a new suffix %2).
chcp 437 >nul
set LOG=C:\lav\piltest.txt
set SVC=lavpilt%1%2
set KEY=HKLM\SYSTEM\CurrentControlSet\Services\%SVC%
echo == %DATE% %TIME% level %1 service %SVC% > %LOG%
net session >nul 2>&1
if errorlevel 1 ( echo NOT ELEVATED >> %LOG% & exit /b 1 )
if "%1"=="" ( echo no level >> %LOG% & exit /b 2 )
copy /y C:\lav\lavpil.sys C:\lav\%SVC%.sys >> %LOG% 2>&1
sc query %SVC% >nul 2>&1
if errorlevel 1 sc create %SVC% type= kernel start= demand error= ignore binPath= C:\lav\%SVC%.sys >> %LOG% 2>&1
reg add %KEY%\Parameters /v SelfTest /t REG_DWORD /d %1 /f >> %LOG% 2>&1
if not "%3"=="" reg add %KEY%\Parameters /v LoadOrder /t REG_DWORD /d %3 /f >> %LOG% 2>&1
reg add %KEY%\Parameters\Diag /v SmcGuard /t REG_DWORD /d 0 /f >> %LOG% 2>&1
echo == start >> %LOG%
sc start %SVC% >> %LOG% 2>&1
echo == rc %ERRORLEVEL% >> %LOG%
reg query %KEY%\Parameters\Diag >> %LOG% 2>&1
echo == done >> %LOG%
