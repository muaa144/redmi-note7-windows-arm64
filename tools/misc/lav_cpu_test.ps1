# LAV CPU TEST - started at logon (HKLM Run "LavCpuTest", installed by prepare_full_windows.ps1).
# Loads every core for 10 s per round and prints how much work each worker did. Purpose: a visible
# benchmark without touch/mouse, and a stability test of the raised CPU clocks (LavSDHC v0.35).
$host.UI.RawUI.WindowTitle = 'LAV CPU TEST'
$n = [Environment]::ProcessorCount
Write-Host "LAV CPU TEST: $n cores, 10 s per round (close the window to stop)" -ForegroundColor Cyan
$round = 0
while ($true) {
  $round++
  $jobs = 1..$n | ForEach-Object {
    Start-Job -ScriptBlock {
      $sw = [Diagnostics.Stopwatch]::StartNew(); $i = 0; $x = 1.0
      while ($sw.ElapsedMilliseconds -lt 10000) { $x = [math]::Sqrt($x + $i); $i++ }
      $i
    }
  }
  $res = @($jobs | Wait-Job | Receive-Job); $jobs | Remove-Job -Force
  $total = ($res | Measure-Object -Sum).Sum
  $per = ($res | Sort-Object -Descending | ForEach-Object { '{0:N0}' -f $_ }) -join '  '
  Write-Host ('{0:HH:mm:ss}  round {1}: total {2:N0}' -f (Get-Date), $round, $total) -ForegroundColor Green
  Write-Host "           per worker: $per"
}
