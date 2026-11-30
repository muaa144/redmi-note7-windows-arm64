# prepare_gpu_fragment.ps1 - GPU stage 1 (render-only Adreno 512) part of the TWRP visit.
# Design: ref\gpu_donor\specs2\install.md. DRAFT: not run yet.
#
# Call it from windows\prepare_full_windows.ps1 AFTER its BCD block (the trial entry is a copy of the
# configured main entry) and BEFORE "Write-VolumeCache", e.g.:
#     & "$PSScriptRoot\prepare_gpu_fragment.ps1" -W $w -E $e
#
# Flag files (in windows\, next to prepare_full_windows.ps1), strongest first:
#   gpu_purge.flag   = gpu_off + remove the three driver packages, the WOW64 files and the QCOM registry values
#   gpu_off.flag     = kill switch: GpuGate 0, Start 4 for QCDX / qcsmmu / lavpil, trial BCD entry removed
#   (none)           = stage / refresh the packages, GpuGate 1 (GPU only on LAVGPU=1 boots), trial entry present
#   gpu_trial.flag   = additionally arm ONE trial boot (bcdedit /bootsequence -> next boot only has LAVGPU=1)
#   gpu_always.flag  = GpuGate 2: GPU on every boot (steady state; fallback only through gpu_off.flag)
#   gpu_menu.flag    = show the boot menu (volume keys = up/down, power = enter: Qualcomm ButtonsDxe in Mu)
#   gpu_notdr.flag   = TdrLevel 0 (no GPU timeout detection: a hang stays a hang, for kd sessions)
#   gpu_dryrun.flag  = like (none) but GpuGate 0: a trial boot (with gpu_trial.flag) then only proves that
#                      bootmgr consumed the bootsequence and that LAVGPU=1 reached SystemStartOptions
#                      (lavsdhc Parameters\GpuGateLast: bit0 = option seen, bit1 = 0 GPU not enabled,
#                      bits 4-7 = GpuGate, 0x1000/0x2000 = QCDX/qcsmmu Start written; see gate\lavgpugate.h)
param(
  [Parameter(Mandatory = $true)][string]$W,                     # WinARM drive letter (phone Windows)
  [Parameter(Mandatory = $true)][string]$E,                     # ESP drive letter
  [string]$Root = (Split-Path -Parent $MyInvocation.MyCommand.Path),
  [string]$Pkg = 'C:\lavender-rn7\driver\package_gpu',
  [int]$LavpilStart = 3                                         # Start restored after gpu_off (install.md 7.2: 3 recommended; 0 if the PIL INF stays boot start)
)
$ErrorActionPreference = 'Continue'
"== GPU stage 1 (render-only Adreno 512)"
$main = '{f9ddffcd-d5f2-11f1-af78-3cefa5c5bad0}'        # installed Windows entry (prepare_full_windows.ps1:264)
$bcd = "${E}:\EFI\Microsoft\Boot\BCD"
$trialDesc = 'Windows 10 GPU trial (LAVGPU)'
$flag = @{}
foreach ($n in 'purge', 'off', 'trial', 'always', 'menu', 'notdr', 'dryrun') { $flag[$n] = Test-Path "$Root\gpu_$n.flag" }
$mode = if ($flag.purge) { 'purge' } elseif ($flag.off) { 'off' } else { 'on' }
"GPU mode: $mode  (flags: $(($flag.GetEnumerator() | Where-Object Value | ForEach-Object Key) -join ','))"
# package INF name -> files that we refresh in the bound DriverStore copy (the UMDs are never modified)
$pkgs = [ordered]@{
  'lavqcdx8998.inf'   = @{ Dir = "$Pkg\lavqcdx";   Bins = @('qcdxkm8998.sys') }
  'lavqcsmmu8998.inf' = @{ Dir = "$Pkg\lavqcsmmu"; Bins = @('qcsmmu8998.sys') }
  'lavpil.inf'        = @{ Dir = "$Pkg\lavpil";    Bins = @('lavpil.sys') }
}
# files the WOW64 part of lavqcdx8998.inf puts outside the DriverStore (donor layout, install.md 1.2)
$wowFiles = @('SysWOW64\qcdx11x86um8998.dll', 'SysWOW64\qcdx12x86um8998.dll', 'SysWOW64\qcdxx86compiler8998.DLL',
              'SyChpe32\qcdx11x86um8998.dll', 'SyChpe32\qcdx12x86um8998.dll', 'SyChpe32\qcdxx86compiler8998.DLL')

function Get-OemFor([string]$infName) {
  # same parsing as the lavsdhc block of prepare_full_windows.ps1: "Published name : oemN.inf" followed by
  # the original file name line (labels are localized, the values are not)
  $r = @()
  dism.exe /Image:"${W}:\" /Get-Drivers | Select-String -Pattern 'oem\d+\.inf' -Context 0,1 | ForEach-Object {
    if ($_.Context.PostContext -match [regex]::Escape($infName)) { $r += ($_.Line -split ':')[-1].Trim() }
  }
  return $r
}
function Set-Owned([string]$path) {
  takeown.exe /F $path /A | Out-Null
  icacls.exe $path /grant '*S-1-5-32-544:F' | Out-Null
}

# ---------------------------------------------------------------------------------------------- packages
if ($mode -eq 'purge') {
  foreach ($inf in $pkgs.Keys) {
    foreach ($oem in (Get-OemFor $inf)) { "removing $oem ($inf)"; dism.exe /Image:"${W}:\" /Remove-Driver /Driver:$oem | Select-Object -Last 1 }
  }
  foreach ($f in $wowFiles) {
    $p = "${W}:\Windows\$f"
    if (Test-Path $p) { Set-Owned $p; Remove-Item $p -Force -ErrorAction SilentlyContinue; "deleted $f : $(-not (Test-Path $p))" }
  }
} elseif ($mode -eq 'on') {
  foreach ($inf in $pkgs.Keys) {
    $src = Join-Path $pkgs[$inf].Dir $inf
    if (-not (Test-Path $src)) { "package missing: $src (skipped)"; continue }
    # stage (a byte-identical package is recognised by the driver store and not duplicated)
    dism.exe /Image:"${W}:\" /Add-Driver /Driver:"$src" /ForceUnsigned | Select-Object -Last 2
    # the device stays bound to the package it was first installed from: refresh the binaries of EVERY
    # stored copy (same pattern as lavtouch in prepare_full_windows.ps1:90-97)
    $stem = [IO.Path]::GetFileNameWithoutExtension($inf)
    Get-ChildItem "${W}:\Windows\System32\DriverStore\FileRepository" -Directory -Filter "$stem.inf_*" -ErrorAction SilentlyContinue | ForEach-Object {
      foreach ($b in $pkgs[$inf].Bins) {
        $new = Join-Path $pkgs[$inf].Dir $b; $old = Join-Path $_.FullName $b
        if ((Test-Path $new) -and (Test-Path $old) -and ((Get-FileHash $old).Hash -ne (Get-FileHash $new).Hash)) {
          Set-Owned $old; Copy-Item $new $old -Force
        }
        if ((Test-Path $old) -and (Test-Path $new)) { "store $($_.Name)\$b matches package: $(((Get-FileHash $old).Hash) -eq ((Get-FileHash $new).Hash))" }
      }
    }
  }
  # lavpil is boot start in the PIL engineer's INF: winload loads System32\drivers\lavpil.sys (DIRID 12)
  $lp = "$Pkg\lavpil\lavpil.sys"; $ls = "${W}:\Windows\System32\drivers\lavpil.sys"
  if ((Test-Path $lp) -and (Test-Path $ls) -and ((Get-FileHash $lp).Hash -ne (Get-FileHash $ls).Hash)) { Set-Owned $ls; Copy-Item $lp $ls -Force; "drivers\lavpil.sys refreshed" }
}
dism.exe /Image:"${W}:\" /Get-Drivers | Select-String -Pattern 'lavqcdx8998|lavqcsmmu8998|lavpil' -Context 1,3

# ---------------------------------------------------------------------------------------------- SYSTEM hive
reg.exe load HKLM\LAV_GPU "${W}:\Windows\System32\config\SYSTEM" | Out-Null
if ($LASTEXITCODE -eq 0) {
  $cs = 'HKLM\LAV_GPU\ControlSet001'
  $gate = 0
  if ($mode -eq 'on' -and -not $flag.dryrun) { $gate = if ($flag.always) { 2 } else { 1 } }
  reg.exe add "$cs\Services\lavsdhc\Parameters" /v GpuGate /t REG_DWORD /d $gate /f | Out-Null
  "lavsdhc\Parameters\GpuGate = $gate (0 off, 1 only LAVGPU=1 boots, 2 always)"
  # offline default is always 'disabled'; the boot gate enables QCDX/qcsmmu in memory on GPU boots only
  $svcs = @('QCDX', 'qcsmmu'); if ($mode -ne 'on') { $svcs += 'lavpil' }
  foreach ($s in $svcs) {
    reg.exe query "$cs\Services\$s" /v Start 2>$null | Out-Null
    if ($LASTEXITCODE -eq 0) { reg.exe add "$cs\Services\$s" /v Start /t REG_DWORD /d 4 /f | Out-Null; "service $s Start=4 (offline default)" }
  }
  if ($mode -eq 'on') {
    # lavpil only if it was disabled by an earlier gpu_off
    reg.exe query "$cs\Services\lavpil" /v Start 2>$null | Select-String -Pattern '0x4' | ForEach-Object {
      reg.exe add "$cs\Services\lavpil" /v Start /t REG_DWORD /d $LavpilStart /f | Out-Null; "lavpil re-enabled (Start=$LavpilStart)" }
    # GPU timeout detection: the stage-1 GPU may run at 19.2-266 MHz; default TdrDelay 2 s is too short
    $gd = "$cs\Control\GraphicsDrivers"
    reg.exe add $gd /v TdrDelay /t REG_DWORD /d 10 /f | Out-Null
    reg.exe add $gd /v TdrDdiDelay /t REG_DWORD /d 20 /f | Out-Null
    if ($flag.notdr) { reg.exe add $gd /v TdrLevel /t REG_DWORD /d 0 /f | Out-Null } else { reg.exe delete $gd /v TdrLevel /f 2>$null | Out-Null }
    "GraphicsDrivers: TdrDelay=10 TdrDdiDelay=20 TdrLevel=$(if ($flag.notdr) { '0 (off)' } else { 'default' })"
  }
  # state report for the lead (read-only queries; Enum is readable, not writable, for Administrators)
  foreach ($k in 'Enum\ACPI\QCOM007C', 'Enum\ACPI\QCOM0011', 'Enum\ACPI\LAVP0001', 'Services\QCDX', 'Services\qcsmmu', 'Services\lavpil', 'Services\lavsdhc\Parameters') {
    "--- $k"; reg.exe query "$cs\$k" /s 2>&1 | Select-String -Pattern 'HKEY|ConfigFlags|Driver |Service |Start|ImagePath|GpuGate|Problem|Diag|Smc' | ForEach-Object { $_.Line.Trim() }
  }
  $drv = (reg.exe query "$cs\Enum\ACPI\QCOM007C\0" /v Driver 2>$null | Select-String 'REG_SZ') -replace '.*REG_SZ\s+', ''
  if ($drv) { "--- GPU software key Class\$drv"; reg.exe query "$cs\Control\Class\$drv" 2>&1 | Select-String -Pattern 'UserModeDriverName|InstalledDisplayDrivers|DriverVersion|InfPath|ProviderName' | ForEach-Object { $_.Line.Trim() } }
  [gc]::Collect(); Start-Sleep 1
  reg.exe unload HKLM\LAV_GPU | Out-Null
} else { "SYSTEM hive could not be loaded - GPU registry NOT changed" }

# ---------------------------------------------------------------------------------------------- SOFTWARE hive
reg.exe load HKLM\LAV_SW "${W}:\Windows\System32\config\SOFTWARE" | Out-Null
if ($LASTEXITCODE -eq 0) {
  if ($mode -eq 'purge') {
    reg.exe delete 'HKLM\LAV_SW\QCOM\Drivers\DxKMD\GRAPHICS' /f 2>$null | Out-Null; "QCOM\Drivers\DxKMD\GRAPHICS removed"
  } elseif ((Test-Path "$Pkg\gpu_software.reg")) {
    reg.exe import "$Pkg\gpu_software.reg" 2>&1 | Out-Null; "kmdpatch registry imported: rc=$LASTEXITCODE"
    reg.exe query 'HKLM\LAV_SW\QCOM\Drivers\DxKMD' /s 2>&1 | Select-String 'HKEY|REG_' | ForEach-Object { $_.Line.Trim() }
  }
  [gc]::Collect(); Start-Sleep 1
  reg.exe unload HKLM\LAV_SW | Out-Null
}

# ---------------------------------------------------------------------------------------------- BCD
# a crash in GPU code must never be able to show an interactive recovery screen (no keyboard)
foreach ($o in @($main)) {
  bcdedit.exe /store $bcd /set $o bootstatuspolicy IgnoreAllFailures | Out-Null
  bcdedit.exe /store $bcd /set $o recoveryenabled No | Out-Null
}
# drop every old trial entry (recognised by its load option, language independent)
$enum = (bcdedit.exe /store $bcd /enum osloader /v) -join "`n"
foreach ($blk in ($enum -split "`n\s*`n")) {
  if ($blk -match 'LAVGPU=1' -and $blk -match '(\{[0-9a-fA-F-]{36}\})') {
    $g = $Matches[1]
    if ($g -ne $main) { bcdedit.exe /store $bcd /delete $g | Out-Null; "old trial entry $g deleted" }
  }
}
bcdedit.exe /store $bcd /deletevalue '{bootmgr}' bootsequence 2>$null | Out-Null
if ($mode -eq 'on') {
  $out = bcdedit.exe /store $bcd /copy $main /d $trialDesc
  if (($out -join ' ') -match '(\{[0-9a-fA-F-]{36}\})') {
    $trial = $Matches[1]
    bcdedit.exe /store $bcd /set $trial loadoptions 'LAVGPU=1' | Out-Null
    bcdedit.exe /store $bcd /set $trial bootstatuspolicy IgnoreAllFailures | Out-Null
    bcdedit.exe /store $bcd /set $trial recoveryenabled No | Out-Null
    # not in the display order (two visible entries would make bootmgr show a 30 s menu on a phone without keys);
    # /bootsequence works for an entry that is not displayed. With gpu_menu.flag it is listed.
    if ($flag.menu) { bcdedit.exe /store $bcd /displayorder $trial /addlast | Out-Null }
    "trial entry $trial created (loadoptions LAVGPU=1)"
    if ($flag.trial) { bcdedit.exe /store $bcd /bootsequence $trial | Out-Null; "ONE trial boot armed (bootsequence; the boot after it is a normal one)" }
  } else { "trial entry NOT created: $out" }
}
bcdedit.exe /store $bcd /default $main | Out-Null      # the default entry never carries LAVGPU=1
if ($flag.menu -and $mode -eq 'on') {
  bcdedit.exe /store $bcd /set '{bootmgr}' displaybootmenu yes | Out-Null
  bcdedit.exe /store $bcd /timeout 10 | Out-Null
  "boot menu on (10 s, default = normal Windows)"
}
bcdedit.exe /store $bcd /enum '{bootmgr}' | Select-String -Pattern 'default|displayorder|bootsequence|timeout|displaybootmenu|\{' | ForEach-Object { $_.Line.Trim() }
"== GPU stage 1 done ($mode)"
