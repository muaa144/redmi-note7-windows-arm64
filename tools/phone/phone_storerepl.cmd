@echo off
rem Replace one file of the lavqcdx8998 driver-store folder by C:\lav\new\<name> (run elevated).
rem The first replacement keeps the original as <name>.orig; "storerepl.cmd <name> restore" puts it back.
rem User-mode driver DLLs are picked up by the next process that opens the adapter (no reboot).
chcp 437 >nul
set LOG=C:\lav\storerepl.txt
set STORE=C:\Windows\System32\DriverStore\FileRepository\lavqcdx8998.inf_arm64_f0616d34aca15cb0
echo == %DATE% %TIME% %* > %LOG%
net session >nul 2>&1
if errorlevel 1 ( echo NOT ELEVATED >> %LOG% & exit /b 1 )
if "%1"=="" ( echo NO NAME >> %LOG% & exit /b 2 )
if not exist %STORE%\%1 ( echo NO SUCH FILE IN STORE >> %LOG% & exit /b 3 )
takeown /f %STORE%\%1 /a >nul 2>&1
icacls %STORE% /grant *S-1-5-32-544:F >nul 2>&1
icacls %STORE%\%1 /grant *S-1-5-32-544:F >nul 2>&1
if /i "%2"=="restore" (
  if not exist %STORE%\%1.orig ( echo NO .orig >> %LOG% & exit /b 4 )
  set SRC=%STORE%\%1.orig
) else (
  if not exist C:\lav\new\%1 ( echo NO NEW FILE >> %LOG% & exit /b 5 )
  if not exist %STORE%\%1.orig copy /y %STORE%\%1 %STORE%\%1.orig >> %LOG% 2>&1
  set SRC=C:\lav\new\%1
)
set N=0
:next
set /a N+=1
if exist %STORE%\%1.old%N% del /f /q %STORE%\%1.old%N% >nul 2>&1
if exist %STORE%\%1.old%N% goto next
ren %STORE%\%1 %1.old%N% >> %LOG% 2>&1
copy /y %SRC% %STORE%\%1 >> %LOG% 2>&1
if not exist %STORE%\%1 ( ren %STORE%\%1.old%N% %1 & echo COPY FAILED, RESTORED >> %LOG% & exit /b 6 )
dir %STORE%\%1* | findstr /i "%1" >> %LOG%
echo == done >> %LOG%
