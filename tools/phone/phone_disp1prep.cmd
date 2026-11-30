@echo off
rem Preparation of the display trial (run elevated): registry of the second qcsmmu instance (MMU0), no display
rem power-off timeouts, then the KMD replacement (C:\lav\qcdxkm_new.sys -> driver store, old file kept as _oldN).
chcp 437 >nul
set LOG=C:\lav\disp1prep.txt
echo == %DATE% %TIME% > %LOG%
net session >nul 2>&1
if errorlevel 1 ( echo NOT ELEVATED >> %LOG% & exit /b 1 )
reg import C:\lav\qcsmmu_mmu0_params.reg >> %LOG% 2>&1
reg query HKLM\SYSTEM\CurrentControlSet\Services\qcsmmu\Parameters /s >> %LOG% 2>&1
powercfg /change monitor-timeout-ac 0 >> %LOG% 2>&1
powercfg /change monitor-timeout-dc 0 >> %LOG% 2>&1
powercfg /change standby-timeout-ac 0 >> %LOG% 2>&1
powercfg /change standby-timeout-dc 0 >> %LOG% 2>&1
call C:\lav\gpureplace.cmd
type C:\lav\gpureplace.txt >> %LOG%
echo == prep done >> %LOG%
