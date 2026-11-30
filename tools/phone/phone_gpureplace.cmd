@echo off
rem Replace qcdxkm8998.sys in the driver store by C:\lav\qcdxkm_new.sys (run elevated). The running image keeps
rem working (the old file is renamed, not deleted); the new one is loaded on the next boot with the GPU gate open.
chcp 437 >nul
set LOG=C:\lav\gpureplace.txt
set STORE=C:\Windows\System32\DriverStore\FileRepository\lavqcdx8998.inf_arm64_f0616d34aca15cb0
echo == %DATE% %TIME% > %LOG%
net session >nul 2>&1
if errorlevel 1 ( echo NOT ELEVATED >> %LOG% & exit /b 1 )
if not exist C:\lav\qcdxkm_new.sys ( echo NO NEW FILE >> %LOG% & exit /b 2 )
takeown /f %STORE%\qcdxkm8998.sys /a >> %LOG% 2>&1
icacls %STORE% /grant *S-1-5-32-544:F >> %LOG% 2>&1
icacls %STORE%\qcdxkm8998.sys /grant *S-1-5-32-544:F >> %LOG% 2>&1
set N=0
:next
set /a N+=1
if exist %STORE%\qcdxkm8998_old%N%.sys goto next
ren %STORE%\qcdxkm8998.sys qcdxkm8998_old%N%.sys >> %LOG% 2>&1
copy /y C:\lav\qcdxkm_new.sys %STORE%\qcdxkm8998.sys >> %LOG% 2>&1
if not exist %STORE%\qcdxkm8998.sys ( ren %STORE%\qcdxkm8998_old%N%.sys qcdxkm8998.sys & echo COPY FAILED, RESTORED >> %LOG% & exit /b 3 )
del /f /q C:\lav\qcdxkm_new.sys >> %LOG% 2>&1
dir %STORE%\qcdxkm8998*.sys | findstr /i qcdxkm >> %LOG%
echo == done >> %LOG%
