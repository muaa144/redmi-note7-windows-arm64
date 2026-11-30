# Windows 10 ARM64 on the Xiaomi Redmi Note 7 (Snapdragon 660)

Full **Windows 10 Pro ARM64** (build 19041) running on a phone it was never made for: Xiaomi Redmi Note 7 ("lavender",
Qualcomm SDM660, Adreno 512, 3 GB RAM, eMMC). The port has its own kernel drivers and ACPI tables, and **GPU 3D
acceleration** comes from **binary-adapting** Qualcomm's Windows GPU driver from a different chip (MSM8998 → SDM660).

> Snapshot as of 2026-11-30. The detailed engineering report is in German:
> [docs/ENTWICKLUNGSBERICHT.md](docs/ENTWICKLUNGSBERICHT.md) · 🇩🇪 [Deutsche Version](README.md)

> 🤖 **Transparency:** I did the reverse engineering, driver code and analysis together with AI coding agents (**Claude Code**:
> a lead session plus delegated sub-agents). I directed the work and did all the physical device work myself: flashing,
> recovery and testing. This is AI-assisted systems engineering, not solo hand-written work.

## What works on the device

- **Boot:** Mu-Silicium UEFI built from source, own ACPI DSDT generator (Python → ASL → iasl), DBG2 table for kernel debugging.
- **CPU:** all 8 cores. CPU idle (WFI) under the Qualcomm hypervisor works on 7 of 8 cores; CPU0 is kept awake as a workaround.
- **Storage:** own eMMC driver **LavSDHC**. Read speed went from 36 to 72, 142 and then **219 MB/s** (HS50 → HS200 → HS400),
  with 0 errors over millions of blocks.
- **Input / battery:** own WDM + VHF driver **LavTouch** (NT36672A over Qualcomm QUP I2C, power key, battery, charging).
- **GPU firmware:** own driver **LavPil** loads the GPU zap shader through TrustZone (SCM/SMC, PAS).
- **Graphics:** Qualcomm's MSM8998 driver running on the Adreno 512 with **43 verified binary patches**. **Direct3D 9, 11 and 12 are
  hardware-accelerated**, and D3D12 also works for emulated 32-bit x86 apps. Results were checked with pixel-exact test suites;
  the D3D9 test window runs at ~80 fps at 800×600.
- **Debugging:** KDNET over USB plus an own PowerShell toolset around WinDbg/kd: framebuffer screenshots, input injection,
  file transfer, PMIC access over SPMI and remote hard reset. No serial console was available.
- **In progress:** making the Qualcomm driver the full display driver. Windows already accepts the Adreno as the primary
  adapter and sets the mode, but output to the panel is still missing.

## Hardest problems

- **Windows hung when CPUs went idle (WFI):** diagnosed with the kernel debugger and fixed on the UEFI side.
- **eMMC errors at high clock:** about 28 % errors at 192 MHz, caused by the clock-data-recovery setting.
- **Half of all 16×4 blocks drawn wrong in D3D12:** a wrong RB_CCU_CNTL value, fixed with one instruction.
- **32-bit D3D12 failing with 0x887A0020:** traced through the runtime's in-memory error journal to the IOCoherent requirement.
- **Black screen when the GPU driver loaded:** reverse-engineered dxgkrnl's POST-device logic.
- **14 nm vs 10 nm DSI PHY:** found a dormant 14 nm code path inside the MSM8998 driver.

## Not included

This repo contains no proprietary binaries: no Qualcomm drivers, firmware, Windows files or MIUI images. The GPU work is
published only as patch lists (offset, old bytes, new bytes and rationale), with the expected input files identified by
SHA-256. There are no signing keys, partition dumps, debugger logs or device identifiers.

**Credits:** Project Silicium / Mu-Silicium (UEFI, platform support, KernelErrataPatcher). LavSDHC is derived from
Microsoft's SDHC sample driver (MS-PL). Other own code: © 2026, all rights reserved; presentation only.
