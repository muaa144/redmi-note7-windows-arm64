# Wait for TWRP, run the read-only touch reconnaissance script, save the result. No changes, no reboot.
$P   = 'C:\lavender-rn7'
$adb = "$P\tools\platform-tools\adb.exe"
"waiting for TWRP..."
for ($i = 0; $i -lt 900; $i++) { if ((& $adb devices) -match 'recovery') { break }; Start-Sleep 2 }
if (-not ((& $adb devices) -match 'recovery')) { "no TWRP"; exit 1 }
& $adb push "$P\windows\touch_recon.sh" /tmp/touch_recon.sh | Out-Null
& $adb shell 'sed -i "s/\r$//" /tmp/touch_recon.sh; mount -t debugfs none /sys/kernel/debug 2>/dev/null; sh /tmp/touch_recon.sh > /tmp/touch_recon.txt 2>&1'
& $adb pull /tmp/touch_recon.txt "$P\windows\touch_recon_full.txt" | Out-Null
"saved: $P\windows\touch_recon_full.txt ($((Get-Item "$P\windows\touch_recon_full.txt").Length) bytes)"
