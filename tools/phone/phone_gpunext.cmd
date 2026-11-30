@echo off
rem One elevated step for the next GPU trial: replace qcdxkm8998.sys if C:\lav\qcdxkm_new.sys is there, arm ONE boot
rem of the BCD entry "Windows 10 GPU trial (LAVGPU)" (bootsequence) and restart.   gpunext.cmd [norestart]
chcp 437 >nul
net session >nul 2>&1
if errorlevel 1 ( echo NOT ELEVATED > C:\lav\gpunext.txt & exit /b 1 )
echo == %DATE% %TIME% > C:\lav\gpunext.txt
if exist C:\lav\qcdxkm_new.sys ( call C:\lav\gpureplace.cmd & type C:\lav\gpureplace.txt >> C:\lav\gpunext.txt )
call C:\lav\bcd.cmd /bootsequence {0f506110-e115-11f1-af7c-3cefa5c5bad0}
type C:\lav\bcd.txt >> C:\lav\gpunext.txt
if /i "%1"=="norestart" exit /b 0
shutdown /r /t 3 /f
