#!/sbin/sh
# TWRP (Linux 4.4, mdss): collect the live display / clock / regulator state of the phone as a reference for the
# Windows display work. Read only: the only writes are the "offset count" selectors of the mdss debugfs dumpers.
#   adb push twrp_collect_display.sh /tmp/c.sh ; adb shell sh /tmp/c.sh > twrp_display_state.txt
D=/sys/kernel/debug
mount -t debugfs none $D 2>/dev/null
M=$D/mdp
dump() {   # dump <off file> <reg file> <offset hex> <count hex> <title>
  echo "## $5 off=0x$3 cnt=0x$4"
  echo "$3 $4" > $M/$1 && cat $M/$2
}
echo "#### cmdline"; cat /proc/cmdline
echo "#### DSI0 controller (0x0c994000)"; dump dsi0_ctrl_off dsi0_ctrl_reg 0 400 dsi0_ctrl
echo "#### DSI0 PHY + PLL (0x0c994400)";  dump dsi0_phy_off dsi0_phy_reg 0 588 dsi0_phy
echo "#### MDP (0x0c900000)"
dump off reg 0 100 mdss_top
dump off reg 1000 400 mdp_top
for o in 2000 2200 2400 2600 2800; do dump off reg $o 100 ctl_$o; done
for o in 5000 7000 15000 17000 19000 1b000 25000 27000 29000 35000 37000; do dump off reg $o 200 sspp_$o; done
for o in 45000 46000 47000 48000 49000 4a000; do dump off reg $o 200 lm_$o; done
for o in 6b000 6b800 6c000 6c800; do dump off reg $o 300 intf_$o; done
for o in 71000 71800 72000 72800; do dump off reg $o 100 pp_$o; done
echo "#### VBIF"; dump vbif_off vbif_reg 0 400 vbif
echo "#### mdss stat"; cat $M/stat 2>/dev/null; cat $M/perf/* 2>/dev/null | head -40
echo "#### panel debugfs"; for f in $D/mdss_panel_fb0/intf0/*; do [ -f $f ] && echo "$f = $(cat $f 2>/dev/null | head -c 300)"; done
echo "#### clocks"
for c in $D/clk/mmss_mdss* $D/clk/mmss_bimc_smmu* $D/clk/mmss_mnoc* $D/clk/mmss_misc* $D/clk/mmss_throttle_mdss* $D/clk/mmssnoc* \
         $D/clk/gcc_mmss* $D/clk/*dsi0* $D/clk/*byte0* $D/clk/*pclk0* $D/clk/*esc0* $D/clk/mdp_clk_src $D/clk/vsync_clk_src $D/clk/ahb_clk_src \
         $D/clk/gfx3d_clk_src $D/clk/gpu* $D/clk/gcc_gpu* $D/clk/gcc_bimc_gfx_clk $D/clk/mmpll* $D/clk/mmss*pll*; do
  [ -d $c ] || continue
  echo "$(basename $c): enable=$(cat $c/enable 2>/dev/null) rate=$(cat $c/rate 2>/dev/null) measure=$(cat $c/measure 2>/dev/null) parent=$(cat $c/parent 2>/dev/null)"
done
echo "#### clk list (names only)"; ls $D/clk | tr '\n' ' '; echo
echo "#### cpr3-regulator gfx"
find $D/cpr3-regulator/gfx -type f 2>/dev/null | while read f; do echo "$f = $(cat $f 2>/dev/null | head -c 400)"; done
echo "#### msm_gfx_ldo"; for f in $D/msm_gfx_ldo/*; do echo "$f = $(cat $f 2>/dev/null | head -c 600)"; done
echo "#### regulators"
for r in $D/regulator/*; do [ -d $r ] || continue
  echo "$(basename $r): enable=$(cat $r/enable 2>/dev/null) uV=$(cat $r/voltage 2>/dev/null) mode=$(cat $r/mode 2>/dev/null) open=$(cat $r/open_count 2>/dev/null) use=$(cat $r/use_count 2>/dev/null)"
done
echo "#### regulator consumers"; cat $D/regulator/regulator_summary 2>/dev/null | head -300
echo "#### rpm"; cat $D/rpm_rail_stats 2>/dev/null; cat $D/rpm_stats 2>/dev/null; cat $D/rpm_master_stats 2>/dev/null | head -40
echo "#### gpio"; cat $D/gpio 2>/dev/null | head -200
echo "#### backlight"; for f in /sys/class/leds/*/brightness /sys/class/leds/*/max_brightness /sys/class/backlight/*/brightness; do [ -f $f ] && echo "$f = $(cat $f)"; done
echo "#### regmap list"; ls $D/regmap 2>/dev/null
echo "#### fb0"; for f in /sys/class/graphics/fb0/*; do [ -f $f ] && echo "$f = $(cat $f 2>/dev/null | head -c 300)"; done
echo "#### iommu"; ls -R $D/iommu 2>/dev/null | head -60
echo "#### kgsl"; ls -R $D/kgsl 2>/dev/null | head -60
echo "#### socinfo"; for f in /sys/devices/soc0/*; do [ -f $f ] && echo "$f = $(cat $f 2>/dev/null)"; done
echo "#### done"
