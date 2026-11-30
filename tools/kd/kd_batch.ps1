# Break into the phone, run one line of kd commands, resume, print the answer.
#   kd_batch.ps1 '!dd [uc] c900000 L1; !dd [uc] c8c2304 L1'
param([Parameter(Mandatory, Position = 0)][string]$Cmd, [int]$Timeout = 60)
$w = $PSScriptRoot
$r = & "$w\kd_cmd.ps1" -Break $Cmd -Timeout $Timeout
& "$w\kd_cmd.ps1" -NoWait 'g' | Out-Null
$r | Where-Object { $_ -notmatch '^LAVDONE|^\s*$|Break instruction|nt!DbgBreakPoint|^\*+$|brk  ' }
