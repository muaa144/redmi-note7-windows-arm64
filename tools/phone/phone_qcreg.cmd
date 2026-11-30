@echo off
rem Qualcomm UMD registry switches (run elevated). Names are case sensitive, type must be REG_DWORD, read per process
rem at OpenAdapter (see ref\gpu_donor\specs2\linear_present.review.md, d3d12_draw.md).
rem   qcreg.cmd lin11 on|off          Dx11UMD V2stMDoOrSc4 = 1 : every D3D11 colour surface linear, no UBWC
rem   qcreg.cmd clean12               remove every value of Dx12UMD (back to the driver defaults)
rem   qcreg.cmd set12 <name> <hex>    Dx12UMD <name> = REG_DWORD 0x<hex>
rem   qcreg.cmd del12 <name>          remove Dx12UMD <name>
rem   qcreg.cmd set11 <name> <hex> / del11 <name>   the same for Dx11UMD
rem Several commands may follow each other on one line.
chcp 437 >nul
set LOG=C:\lav\qcreg.txt
set K=HKLM\SOFTWARE\QCOM\Drivers
echo == %DATE% %TIME% %* > %LOG%
net session >nul 2>&1
if errorlevel 1 ( echo NOT ELEVATED >> %LOG% & exit /b 1 )
:next
if "%1"=="" goto done
if /i "%1"=="lin11" (
  if /i "%2"=="on"  reg add %K%\Dx11UMD /v V2stMDoOrSc4 /t REG_DWORD /d 1 /f >> %LOG% 2>&1
  if /i "%2"=="off" reg delete %K%\Dx11UMD /v V2stMDoOrSc4 /f >> %LOG% 2>&1
  shift & shift & goto next
)
if /i "%1"=="clean12" ( reg delete %K%\Dx12UMD /va /f >> %LOG% 2>&1 & shift & goto next )
if /i "%1"=="set12" ( reg add %K%\Dx12UMD /v %2 /t REG_DWORD /d 0x%3 /f >> %LOG% 2>&1 & shift & shift & shift & goto next )
if /i "%1"=="del12" ( reg delete %K%\Dx12UMD /v %2 /f >> %LOG% 2>&1 & shift & shift & goto next )
if /i "%1"=="set11" ( reg add %K%\Dx11UMD /v %2 /t REG_DWORD /d 0x%3 /f >> %LOG% 2>&1 & shift & shift & shift & goto next )
if /i "%1"=="del11" ( reg delete %K%\Dx11UMD /v %2 /f >> %LOG% 2>&1 & shift & shift & goto next )
echo UNKNOWN COMMAND %1 >> %LOG%
shift
goto next
:done
reg query %K%\Dx11UMD >> %LOG% 2>&1
reg query %K%\Dx12UMD >> %LOG% 2>&1
echo == done >> %LOG%
