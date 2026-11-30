#!/usr/bin/env python3
# Build windows/acpi/DsdtLavenderGpu.asl = DsdtLavenderMsm.asl + the stage-1 GPU devices:
#   LPIL (LavPil, zap + service interfaces), MMU1 (GPU SMMU for the patched qcsmmu8998), GPU0 (qcdxkm).
# Sources stay where the engineers left them (ref/gpu_donor/work2/..., driver/src/lavpil/lpil.asl).
# Run in WSL:  python3 "/mnt/c/.../windows/acpi/make_dsdt_gpu.py"   (then iasl checks the result)
import re, subprocess, sys, os
R = '/mnt/c/lavender-rn7/'
# --display (OFF by default; default output is byte-identical to the version before this flag existed):
#   write windows/acpi/DsdtLavenderGpuDisp.asl instead = the display stage-1 TRIAL table for qcdxkm8998_disp1.sys:
#   MMU0 (MMSS SMMU 0x0CD00000 for the MDP), GPU0 with MDP_REGS/VSYNC, DISPLAYS+MMUINFO, PMCL display component,
#   _ROM panel XML (no init commands), KeepUefiBuffer=1, and LAVV (Basic Display) hidden (_STA 0).
#   Design: ref/gpu_donor/specs2/display_stage1.md section 3. Never boot it with the render-only KMD.
#   Trial 2 (specs2/display_trial1.md): + boot framebuffer as GPU0._CRS[4] / RESI owner "UEFI" (POST device for dxgkrnl).
DISPLAY = '--display' in sys.argv[1:]
def rd(p): return open(R + p, encoding='utf-8').read().replace('\r\n', '\n')

def block(text, start_marker):
    """Return the brace-balanced block that starts at the line containing start_marker."""
    i = text.index(start_marker)
    i = text.rfind('\n', 0, i) + 1
    j = text.index('{', i); depth = 0
    while True:
        c = text[j]
        if c == '{': depth += 1
        elif c == '}':
            depth -= 1
            if depth == 0: break
        j += 1
    return text[i:j + 1]

def indent(s, n):
    lines = s.split('\n'); strip = min(len(l) - len(l.lstrip()) for l in lines if l.strip() and not l.lstrip().startswith('#'))
    out = []
    for l in lines:
        if l.lstrip().startswith('#'): out.append(l.lstrip())          # preprocessor lines at column 0
        elif l.strip(): out.append(' ' * n + l[strip:])
        else: out.append('')
    return '\n'.join(out)

base = rd('windows/acpi/DsdtLavenderMsm.asl')
gpu = rd('ref/gpu_donor/work2/acpi/gpu0_stage1.asl')
mmu = rd('ref/gpu_donor/work2/smmu/mmu1_sdm660.asl')
pil = rd('driver/src/lavpil/lpil.asl')

defines = '\n'.join(l for l in gpu.split('\n') if l.startswith('#define LAV_GPU'))
defines = defines.replace('#define LAV_GPU0_HELPER_STUBS   1', '#define LAV_GPU0_HELPER_STUBS   0')
gpu0 = block(gpu, 'Device (GPU0)')
mmu1 = block(mmu, 'Device (MMU1)')
# the SMMU must not start on a boot where LavPil kept its gate closed: hold it behind LPIL as well
mmu1, n = re.subn(r'\n\s*// If the GPU/SMMU power helper is an ACPI device.*\n\s*// Name \(_DEP.*\n',
                  '\n    Name (_DEP, Package () { \\\\_SB.LPIL })     // gate: LavPil fails its start on non-GPU boots\n', mmu1)
assert n == 1, 'MMU1 _DEP anchor not found'
lpil = block(pil, 'Device (LPIL)')
# LAVD: a PnP "display controller" node for the inbox Microsoft Basic Display Adapter.
# acpi.sys turns _CLS {3,0,0} into the compatible id ACPI\CLS_0003&SUBCLS_0000, which the inbox display.inf
# binds to BasicDisplay.sys (takes the UEFI framebuffer through DxgkCbAcquirePostDisplayOwnership).
# Unlike ROOT\BasicDisplay (the "fallback" dxgkrnl switches off as soon as a real WDDM adapter starts),
# this adapter is an ordinary one and keeps the screen alive next to the render-only Adreno.
lavd = ('Device (LAVD)\n{\n'
        '    Name (_HID, "LAVV0001")\n'       # LAVD0001/LAVD0002 are taken by the DBG2 stubs UARD/URS0
        '    Name (_UID, Zero)\n'
        '    Name (_CLS, Package (0x03) { 0x03, 0x00, 0x00 })     // display controller, VGA-compatible\n'
        '    Method (_STA, 0, NotSerialized) { Return (0x0F) }\n'
        '    // dxgkrnl!DpiFdoDetectPostDevice: the adapter is "the POST device" (and BasicDisplay may start on it,\n'
        '    // otherwise AddDevice fails with STATUS_GRAPHICS_NOT_POST_DEVICE_DRIVER / code 31) only when one memory\n'
        '    // resource of the node covers the whole boot framebuffer (0x9D400000, 1080x2340x4). Proven live 2026-11-15.\n'
        '    Name (_CRS, ResourceTemplate ()\n'
        '    {\n'
        '        Memory32Fixed (ReadWrite, 0x9D400000, 0x02400000)     // "Display Reserved" of the UEFI memory map\n'
        '    })\n'
        '}')

def sub1(text, old, new, what):
    assert text.count(old) == 1, 'display variant: anchor for %s found %d times' % (what, text.count(old))
    return text.replace(old, new)

def asl_buffer(name, data, ind):
    rows = []
    for i in range(0, len(data), 16):
        rows.append(ind + '    ' + ', '.join('0x%02X' % b for b in data[i:i + 16]) + ',')
    rows[-1] = rows[-1].rstrip(',')
    return ind + 'Name (%s, Buffer (0x%X)\n%s{\n%s\n%s})' % (name, len(data), ind, '\n'.join(rows), ind)

def display_variant(gpu0, lavd):
    """GPU0 / LAVV / MMU0 for the display stage-1 trial (specs2/display_stage1.md section 3)."""
    # 1. GPU0 also waits for the MMSS SMMU (qcdxkm waits <= 30 s for SMMU 665e0f8e, fn_14027dc98)
    gpu0 = sub1(gpu0, '                \\_SB.MMU1,\n', '                \\_SB.MMU0,\n                \\_SB.MMU1,\n', '_DEP')
    # 2. _CRS: MDP_REGS + VSYNC first (order == RESI order, fn_140256b38), as NovaGo GPU0._CRS entries 0/1
    gpu0 = sub1(gpu0, '                // 0: GFX_REGS.',
        '                // DISPLAY (stage-1 display trial): MDSS 0x0C900000, length 0xBA008 as NovaGo (HAL addresses\n'
        '                // DSI0/PHY/PLL as MDSS+0x94000..+0x94988 and DSI1 up to +0xB8000; sdm660-mdss.dtsi:19 mdp_phys 0xc900000).\n'
        '                Memory32Fixed (ReadWrite, 0x0C900000, 0x000BA008)\n'
        '                // VSYNC_INTERRUPT: MDSS top-level IRQ GIC SPI 83 (sdm660-mdss.dtsi:21) -> GSIV 115 = 0x73, Level as NovaGo.\n'
        '                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 0x73 }\n'
        '                // 0: GFX_REGS.', '_CRS')
    gpu0 = sub1(gpu0, '                    Package () { "RESOURCE", "GFX_REGS", "GRAPHICS" },',
        '                    Package () { "RESOURCE", "MDP_REGS", "DISPLAY" },         // _CRS[0] (fn_14008dd60 looks it up by name)\n'
        '                    Package () { "RESOURCE", "VSYNC_INTERRUPT", "DISPLAY" },  // _CRS[1]\n'
        '                    Package () { "RESOURCE", "GFX_REGS", "GRAPHICS" },', 'RESI')
    # 2b. (display trial 2) boot framebuffer as the LAST _CRS memory descriptor -> dxgkrnl DpiFdoDetectPostDevice
    #     (19041.3758 RVA 0x15a9a4-0x15aa08) finds a CmResourceTypeMemory range covering [FB, FB+H*Stride*4) in the
    #     boot config (IRP_MN_QUERY_RESOURCES) and makes GPU0 the POST device. Without POST, DpiFdoEnumChildDevices
    #     refuses the INTERNAL child (cold 0x1df3dc-0x1df444 -> STATUS_NOT_SUPPORTED, trial 1). Same range as LAVV.
    #     RESI owner "UEFI" -> display block list (fn_140256b38 0x140256bfc); nobody looks this name up.
    gpu0 = sub1(gpu0, '                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 332 }\n            })',
        '                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 332 }\n'
        '                // display trial 2: boot framebuffer (0x9D400000, 1080x2340x4 inside "Display Reserved") -> POST device\n'
        '                // in dxgkrnl (DpiFdoDetectPostDevice); RESI entry 4, owner "UEFI". Same range as LAVV._CRS.\n'
        '                Memory32Fixed (ReadWrite, 0x9D400000, 0x02400000)\n            })', '_CRS FB')
    gpu0 = sub1(gpu0, '                    Package () { "RESOURCE", "GFX_INTERRUPT", "GRAPHICS" }    // name/owner of an interrupt are unused\n',
        '                    Package () { "RESOURCE", "GFX_INTERRUPT", "GRAPHICS" },   // name/owner of an interrupt are unused\n'
        '                    Package () { "RESOURCE", "UEFI_FRAME_BUFFER", "UEFI" }    // _CRS[4]: boot framebuffer (POST detection)\n', 'RESI FB')
    # 3. ENGS: GRAPHICS is PMCL component 1 now (component 0 = display, as NovaGo)
    gpu0 = sub1(gpu0, '                            Zero,                   // PMCL COMPONENT index (E+0x2a8 = ctx+0x7a0)        NovaGo: 1',
                      '                            One,                    // PMCL COMPONENT index (E+0x2a8 = ctx+0x7a0)        = NovaGo 1 (display trial)', 'ENGINE comp')
    old_disp = ('                    Package ()\n                    {\n'
                '                        "DISPLAYS",                 // position 4 is mandatory; 0 displays accepted (0x140257d04)\n'
                '                        "MDP5.x",                   // copied to ctx+0x2a88 (display block type), as NovaGo\n'
                '                        Zero\n                    },')
    new_disp = '''                    Package ()
                    {
                        "DISPLAYS",                 // display trial: NovaGo 76781-76994 reduced to INTERNAL1 (DSI0, panel)
                        "MDP5.x",
                        One,
                        Package ()
                        {
                            "DISPLAY", "INTERNAL1",
                            Zero,                   // PMCL component 0 = PRIMDISPLAY_POWER_STATES (as NovaGo)
                            One,
                            Zero,
                            Package () { "PERF_CONTROLS", Package () { 0x02 }, Package () { 0x03 }, Package () { 0x04 } },
                            Package () { "THERMAL_DOMAINS" }
                        },
                        Package ()
                        {
                            "RESOURCES",
                            Package ()
                            {
                                "MMUINFO", "Miniport", "ArmSmmuV2", 0x02, 0x20, "V7S",   // = NovaGo 76877-76904
                                "SMMUID",
                                ToUUID ("665e0f8e-add3-49d1-91bc-5540c5f57fba"),          // = qcsmmu Parameters\\0 "Guid" (MMU0)
                                "SMMUINTERFACEID",
                                Buffer (0x10) { 0 },
                                // MdpSecurePT (TZ-owned SID 1 / CB1) left out on purpose: its pool is only created when
                                // SecureCarveoutSize or [adapter+0x2f5c] != 0 (fn_1402913d0 0x1402916c4-0x1402916d4)
                                Package () { "PAGETABLEUSAGE", One, "MdpNonSecurePT" }
                            },
                            Package () { "PROPERTIES", One, Package () { "DisableHDMI", One } }   // no HDMI on SDM660
                        },
                        Package () { "PRIMARY_SOURCE_MODES", One, Package () { 0x0438, 0x0924 } }   // 1080 x 2340 native only
                    },'''
    gpu0 = sub1(gpu0, old_disp, new_disp, 'DISPLAYS')
    old_pt = '                        Package () { "GraphicsSecurePT",     Zero, One,  Zero, One,  0x0000008800000000, 0x0000000040000000 }\n'
    gpu0 = sub1(gpu0, '                        0x03,\n                        /* [name, f1', '                        0x04,\n                        /* [name, f1', 'PAGETABLES count')
    gpu0 = sub1(gpu0, old_pt, old_pt.rstrip('\n') + ',\n'
        '                        // MDP IOVA window = NovaGo 77033: 0x00100000 + 0xDFF00000. It must contain the boot frame\n'
        '                        // 0x9D400000..0x9DDA4FFF: fn_14025ed38 reserves it at VA == PA (identity map for continuous splash)\n'
        '                        Package () { "MdpNonSecurePT",       Zero, Zero, Zero, Zero, 0x00100000, 0xDFF00000 }\n', 'PAGETABLES')
    # 4. PMCL: component 0 = display (NovaGo 77150-77400, reduced: ALL_ON only, PEP_OPTIONAL makes P-state requests no-ops)
    gpu0 = sub1(gpu0, '#if LAV_GPU0_ALWAYS_ACTIVE\n                    0x02,\n#else\n                    One,\n#endif',
                      '#if LAV_GPU0_ALWAYS_ACTIVE\n                    0x03,\n#else\n                    0x02,\n#endif', 'PMCL count')
    gpu0 = sub1(gpu0, '                        "COMPONENT",\n                        Zero,\n                        ToUUID ("30bdf1b5',
        '''                        "COMPONENT",
                        Zero,
                        ToUUID ("2c135991-4391-4633-90b1-fa96f2e2cc04"),    // NovaGo PRIMDISPLAY component GUID
                        "PRIMDISPLAY_POWER_STATES",
                        "HW_BLOCK_MDP",
                        Package () { "DISPLAY", "INTERNAL1" },
                        One,                                                // ALL_ON only: PoFx can never power MDSS off
                        0x05,
                        Package () { "FSTATE", Zero, "ALL_ON", Zero, Zero, 0x02 },
                        Package () { "PSTATE_SET", Zero, "INTERNAL1_RESET", "*", "RESET", One, Zero, Zero,
                                     Package () { "PSTATE", Zero, One, 0x02 } },
                        Package () { "PSTATE_SET", One, "INTERNAL1_FOOTSWITCH_OVERRIDE", "*", "FOOTSWITCH_OVERRIDE", 0x02, 0xFFFFFFFF, Zero,
                                     Package () { "PSTATE", Zero, One, 0x02 },
                                     Package () { "PSTATE", One, Zero, 0x02 } },
                        Package () { "PSTATE_SET", 0x02, "INTERNAL1_SCAN_CONTROL", "*", "DISPLAY_SOURCE_SCAN_CTRL", 0x05, Zero, Zero,
                                     Package () { "PSTATE", Zero, 0x04, 0x02 },
                                     Package () { "PSTATE", One, 0x03, 0x02 },
                                     Package () { "PSTATE", 0x02, 0x02, 0x02 },
                                     Package () { "PSTATE", 0x03, One, 0x02 },
                                     Package () { "PSTATE", 0x04, Zero, 0x02 } },
                        // one state each = never requested; value = what the bootloader runs (mdp_clk 171.43 MHz live,
                        // same number as NovaGo state 5 0x0A37CADB)
                        Package () { "PSTATE_SET", 0x03, "INTERNAL1_CORE_CLOCK_CONTROL", "*", "CORE_CLOCK", One, Zero, Zero,
                                     Package () { "PSTATE", Zero, 0x0A37CADB, Zero } },
                        Package () { "PSTATE_SET", 0x04, "INTERNAL1_EBI_BANDWIDTH", "*", "BANDWIDTH", One, Zero, Zero,
                                     Package () { "PSTATE", Zero, 0x000000025A01C500, Zero } }
                    },
                    Package ()
                    {
                        "COMPONENT",
                        One,
                        ToUUID ("30bdf1b5''', 'PMCL display component')
    gpu0 = sub1(gpu0, '                        "COMPONENT",\n                        One,\n                        ToUUID ("8dd40bdf',
                      '                        "COMPONENT",\n                        0x02,\n                        ToUUID ("8dd40bdf', 'PMCL always-active index')
    # 5. REGR: keep the UEFI frame (PS1 supplies it), no MPO (2 VIG / 3 DMA on SDM660)
    gpu0 = sub1(gpu0, '                    Package () { "KeepUefiBuffer", Zero },',
                      '                    Package () { "KeepUefiBuffer", One },               // display trial: as NovaGo (frame from patch PS1)', 'KeepUefiBuffer')
    gpu0 = sub1(gpu0, '                        Package () { "DisableMDPBLT", One },',
                      '                        Package () { "DisableMDPBLT", One },\n                        Package () { "DisableMPO", One },               // display trial', 'DisableMPO')
    # 6. _ROM: panel XML (Tianma NT36672A, no init/term/reset/backlight), same chunk protocol as NovaGo _ROM
    xml = rd('ref/gpu_donor/work7/display/stage1/panel_tianma_nt36672a_noinit.xml').encode('utf-8')
    assert len(xml) < 0x8000 and b'<DSIInitSequence' not in xml and b'<Display1Reset1Info' not in xml
    rom = ('            /* _ROM (Arg0 offset, Arg1 length <= 0x1000, Arg2 panel id - ignored, one panel): XML of\n'
           '             * work7/display/stage1/panel_tianma_nt36672a_noinit.xml; protocol as NovaGo _ROM (offset past end -> {0}). */\n'
           '            Method (_ROM, 3, NotSerialized)\n            {\n'
           + asl_buffer('PCFG', xml, '                ') + '\n'
           '                If ((Arg0 >= SizeOf (PCFG))) { Return (Buffer (One) { 0x00 }) }\n'
           '                Local0 = Arg0\n'
           '                If ((Arg1 > 0x1000)) { Local1 = 0x1000 } Else { Local1 = Arg1 }\n'
           '                If (((Local0 + Local1) > SizeOf (PCFG))) { Local1 = (SizeOf (PCFG) - Local0) }\n'
           '                CreateField (PCFG, (0x08 * Local0), (0x08 * Local1), RBUF)\n'
           '                Return (RBUF)\n            }\n\n')
    gpu0 = sub1(gpu0, '            /* CHDV = [count', rom + '            /* CHDV = [count', '_ROM')
    # 7. Basic Display hidden on the trial table (two adapters on one panel otherwise)
    lavd = sub1(lavd, 'Method (_STA, 0, NotSerialized) { Return (0x0F) }',
                'Method (_STA, 0, NotSerialized) { Return (Zero) }   // display trial: qcdxkm owns the panel', 'LAVV _STA')
    mmu0 = '''Device (MMU0)
{
    // MMSS SMMU (mmss_bimc_smmu, micode msm-arm-smmu-660.dtsi:95-131: reg 0xcd00000/0x40000, 2 global IRQs SPI 229/231,
    // CB0 = SPI 263, CB1 = SPI 266). MDP = SID 0 -> CB0 (live: SMR0 0x80000000, S2CR0 0, CBAR0 0x00010003, CB0 SCTLR 0).
    // qcsmmu8998 (patched, same 3 patches as MMU1) instance _UID 0 -> Services\\qcsmmu\\Parameters\\0 (Guid 665e0f8e,
    // windows/qcsmmu_mmu0_params.reg). Exactly ONE memory descriptor (fn_1400033b0 @1400037fc).
    // Interrupts in qcsmmu order: [0] "global" (ignored by its DPC), [1] CB0, [2] CB1; Edge (ISR never clears the source).
    // [0] uses SPI 231 (GSIV 0x107), not SPI 229: GSIV 0x105 is already claimed Exclusive by MMU1.
    Name (_HID, "QCOM0011")
    Name (_UID, Zero)
    Name (_DEP, Package () { \\_SB.LPIL })     // gate: LavPil fails its start on non-GPU boots
    Method (_STA, 0, NotSerialized) { Return (0x0F) }
    Method (_CRS, 0, NotSerialized)
    {
        Return (ResourceTemplate ()
        {
            Memory32Fixed (ReadWrite, 0x0CD00000, 0x00040000)   // = NovaGo MMU0; CB pages from page 0x20 (IDR1 NUMPAGENDXB 4, live 0x40008011)
            Interrupt (ResourceConsumer, Edge, ActiveHigh, Exclusive, ,, ) { 0x00000107 }  // SPI 231: 2nd global (ignored)
            Interrupt (ResourceConsumer, Edge, ActiveHigh, Exclusive, ,, ) { 0x00000127 }  // SPI 263: context bank 0 (MDP)
            Interrupt (ResourceConsumer, Edge, ActiveHigh, Exclusive, ,, ) { 0x0000012A }  // SPI 266: context bank 1
        })
    }
}'''
    return gpu0, lavd, mmu0

mmu0 = None
if DISPLAY:
    gpu0, lavd, mmu0 = display_variant(gpu0, lavd)

frag = ('\n        //\n        // ---- Adreno 512 stage 1 (render-only qcdxkm trial); generated by make_dsdt_gpu.py ----\n'
        '        // LPIL: LavPil (zap shader through TrustZone + the three service interfaces qcdxkm waits for).\n'
        '        // MMU1: GPU SMMU 0x05040000 for the patched qcsmmu8998.sys.  GPU0: qcdxkm8998.sys (patched).\n'
        '        // On a boot without the GPU gate LavPil fails its start, so MMU1 and GPU0 never start (_DEP).\n        //\n'
        + indent(lpil, 8) + '\n\n' + indent(mmu1, 8) + '\n\n' + indent(gpu0, 8) + '\n\n' + indent(lavd, 8) + '\n')
if DISPLAY:   # display trial table: MMU0 right after MMU1; header line says so (default output unchanged)
    frag = frag.replace(indent(mmu1, 8) + '\n\n', indent(mmu1, 8) + '\n\n' + indent(mmu0, 8) + '\n\n', 1)
    frag = frag.replace('(render-only qcdxkm trial)', '(DISPLAY TRIAL: qcdxkm8998_disp1.sys owns MDSS/DSI, MMU0 = MMSS SMMU, LAVV hidden)', 1)
k = base.rstrip().rfind('}')            # DefinitionBlock closing brace
k = base.rfind('}', 0, k)               # Scope (\_SB) closing brace
out = ('/* GENERATED by windows/acpi/make_dsdt_gpu.py from DsdtLavenderMsm.asl + stage-1 GPU fragments - do not edit */\n'
       + defines + '\n\n' + base[:k].rstrip() + '\n' + frag + '    }\n}\n')
# two devices with the same _HID and _UID = bugcheck 0xA5 (0xD, ..., '_UID', 1) in acpi.sys: refuse to write that
ids = re.findall(r'Name \(_HID, "(\w+)"\)\s*(?://[^\n]*)?\s*(?:Name \(_SUB[^\n]*\s*)?Name \(_UID, (\w+)\)', out)
ids = [(h, {'Zero': '0', 'One': '1'}.get(u, u).lower().replace('0x0', '').replace('0x', '')) for h, u in ids]
dup = sorted({i for i in ids if ids.count(i) > 1})
assert not dup, 'duplicate _HID/_UID in the DSDT: %s' % dup
assert len(ids) >= 14 and ('LAVV0001', '0') in ids, 'HID/UID scan found only %d devices' % len(ids)
if DISPLAY: assert ('QCOM0011', '0') in ids and ('QCOM0011', '3') in ids, 'display variant: MMU0/MMU1 missing'
dst = R + ('windows/acpi/DsdtLavenderGpuDisp.asl' if DISPLAY else 'windows/acpi/DsdtLavenderGpu.asl')
open(dst, 'w', encoding='utf-8', newline='\n').write(out)
print('written', dst, len(out.split('\n')), 'lines')
t = '/tmp/lavdsdtgpu' + ('disp' if DISPLAY else ''); os.makedirs(t, exist_ok=True)
open(t + '/DsdtLavenderMsm.asl', 'w', newline='\n').write(out)
r = subprocess.run(['iasl', '-p', t + '/DSDT_LavMsm', t + '/DsdtLavenderMsm.asl'], capture_output=True, text=True)
tail = [l for l in (r.stdout + r.stderr).split('\n') if re.search(r'Error|Warning|Compilation|AML Output|Remark', l)]
print('\n'.join(tail[-12:]))
sys.exit(r.returncode)
