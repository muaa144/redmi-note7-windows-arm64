@echo off
rem Start the Adreno device now (run elevated): optional live replacement of qcdxkm8998.sys in the
rem driver store (C:\lav\qcdxkm_new.sys), service QCDX to demand start, restart the device node.
rem Only meaningful on a boot whose GPU gate is open (LavSDHC powered the GPU, LavPil and qcsmmu started).
chcp 437 >nul
set LOG=C:\lav\gpustart.txt
set DEV="ACPI\VEN_QCOM&DEV_007C&SUBSYS_WOSSTD01&REV_007C\0"
set STORE=C:\Windows\System32\DriverStore\FileRepository\lavqcdx8998.inf_arm64_f0616d34aca15cb0
echo == %DATE% %TIME% > %LOG%
net session >nul 2>&1
if errorlevel 1 ( echo NOT ELEVATED >> %LOG% & exit /b 1 )
if exist C:\lav\qcdxkm_new.sys (
  echo == replacing qcdxkm8998.sys >> %LOG%
  takeown /f %STORE%\qcdxkm8998.sys /a >> %LOG% 2>&1
  icacls %STORE% /grant *S-1-5-32-544:F >> %LOG% 2>&1
  icacls %STORE%\qcdxkm8998.sys /grant *S-1-5-32-544:F >> %LOG% 2>&1
  if exist %STORE%\qcdxkm8998_prev.sys del /f /q %STORE%\qcdxkm8998_prev.sys >> %LOG% 2>&1
  ren %STORE%\qcdxkm8998.sys qcdxkm8998_prev.sys >> %LOG% 2>&1
  copy /y C:\lav\qcdxkm_new.sys %STORE%\qcdxkm8998.sys >> %LOG% 2>&1
  if not exist %STORE%\qcdxkm8998.sys ren %STORE%\qcdxkm8998_prev.sys qcdxkm8998.sys
  del /f /q C:\lav\qcdxkm_new.sys >> %LOG% 2>&1
  dir %STORE%\qcdxkm8998*.sys | findstr /i qcdxkm >> %LOG%
)
reg add HKLM\SYSTEM\CurrentControlSet\Services\QCDX /v Start /t REG_DWORD /d 3 /f >> %LOG% 2>&1
echo == restart-device >> %LOG%
pnputil /restart-device %DEV% >> %LOG% 2>&1
echo == rc %ERRORLEVEL% >> %LOG%
pnputil /enum-devices /instanceid %DEV% >> %LOG% 2>&1
reg query HKLM\SYSTEM\CurrentControlSet\Services\lavpil\Parameters\Diag >> %LOG% 2>&1
echo == done >> %LOG%
