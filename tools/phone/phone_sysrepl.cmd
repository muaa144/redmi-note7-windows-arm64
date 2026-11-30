@echo off
rem Replace a file in a Windows system folder (run elevated):
rem   sysrepl.cmd <file in C:\lav\new> <destination folder> <destination name>      install the new file
rem   sysrepl.cmd restore <destination folder> <destination name>                   put <name>.orig back
rem The first replacement keeps the original as <name>.orig next to it. Used for the x86 / CHPE user-mode GPU
rem drivers (C:\Windows\SysWOW64 and C:\Windows\SyChpe32, both under the name qcdx12x86um8998.dll).
chcp 437 >nul
set LOG=C:\lav\sysrepl.txt
echo == %DATE% %TIME% %* >> %LOG%
net session >nul 2>&1
if errorlevel 1 ( echo NOT ELEVATED >> %LOG% & exit /b 1 )
set D=%2
set N=%3
if "%N%"=="" ( echo BAD ARGS >> %LOG% & exit /b 2 )
if not exist %D%\%N% ( echo NO %D%\%N% >> %LOG% & exit /b 3 )
takeown /f %D%\%N% /a >nul 2>&1
icacls %D%\%N% /grant *S-1-5-32-544:F >nul 2>&1
if /i "%1"=="restore" (
  if not exist %D%\%N%.orig ( echo NO .orig >> %LOG% & exit /b 4 )
  set SRC=%D%\%N%.orig
) else (
  if not exist C:\lav\new\%1 ( echo NO NEW FILE %1 >> %LOG% & exit /b 5 )
  if not exist %D%\%N%.orig copy /y %D%\%N% %D%\%N%.orig >> %LOG% 2>&1
  set SRC=C:\lav\new\%1
)
set K=0
:next
set /a K+=1
if exist %D%\%N%.old%K% del /f /q %D%\%N%.old%K% >nul 2>&1
if exist %D%\%N%.old%K% goto next
ren %D%\%N% %N%.old%K% >> %LOG% 2>&1
copy /y %SRC% %D%\%N% >> %LOG% 2>&1
if not exist %D%\%N% ( ren %D%\%N%.old%K% %N% & echo COPY FAILED, RESTORED >> %LOG% & exit /b 6 )
dir %D%\%N%* | findstr /i "%N%" >> %LOG%
echo == done %D%\%N% >> %LOG%
