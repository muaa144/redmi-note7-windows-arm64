@echo off
rem keep CPU0 from ever going idle (lowest priority busy loop): see LavTouch notes on lost clock ticks
start "" /b powershell -NoProfile -WindowStyle Hidden -Command "$p=[Diagnostics.Process]::GetCurrentProcess();$p.ProcessorAffinity=1;$p.PriorityClass='Idle';while(1){}"
