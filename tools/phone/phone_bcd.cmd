@echo off
rem BCD access on the running phone (run elevated). The ESP is not mounted by default (NoAutoMount), so plain
rem bcdedit fails; this mounts it as S:, runs bcdedit against the store file and unmounts it again.
rem   bcd.cmd                 list everything to C:\lav\bcd.txt
rem   bcd.cmd <bcdedit args>  e.g.  bcd.cmd /bootsequence {guid}      bcd.cmd /displayorder {guid} /addlast
chcp 437 >nul
set LOG=C:\lav\bcd.txt
echo == %DATE% %TIME% args: %* > %LOG%
net session >nul 2>&1
if errorlevel 1 ( echo NOT ELEVATED >> %LOG% & exit /b 1 )
mountvol S: /S >> %LOG% 2>&1
if not exist S:\EFI\Microsoft\Boot\BCD ( echo NO BCD ON S: >> %LOG% & mountvol S: /D >nul 2>&1 & exit /b 2 )
if "%~1"=="" ( bcdedit /store S:\EFI\Microsoft\Boot\BCD /enum all /v >> %LOG% 2>&1 ) else ( bcdedit /store S:\EFI\Microsoft\Boot\BCD %* >> %LOG% 2>&1 )
echo == rc %ERRORLEVEL% >> %LOG%
if not "%~1"=="" bcdedit /store S:\EFI\Microsoft\Boot\BCD /enum {bootmgr} /v >> %LOG% 2>&1
mountvol S: /D >> %LOG% 2>&1
echo == done >> %LOG%
