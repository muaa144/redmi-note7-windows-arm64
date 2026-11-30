@echo off
chcp 437 >nul
echo == battc
dir /b C:\Windows\System32\drivers\battc.sys C:\Windows\System32\drivers\compbatt.sys C:\Windows\System32\drivers\lavtouch*.sys 2>&1
echo == services
for %%s in (hidserv compbatt battc) do (
  echo -- %%s
  sc query %%s | findstr /i "STATE 1060"
  sc qc %%s | findstr /i "START_TYPE"
)
echo == pnputil
pnputil /? | findstr /i "restart-device enable-device"
echo == device
pnputil /enum-devices /instanceid "ACPI\LAVT0001\0" 2>&1
echo == done
