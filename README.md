# Windows 10 ARM64 auf dem Xiaomi Redmi Note 7 (Snapdragon 660)

Ein vollständiges **Windows 10 Pro ARM64** (Build 19041) auf einem Smartphone, für das es nie gedacht war:
Xiaomi Redmi Note 7 („lavender“, Qualcomm SDM660, Adreno 512, 3 GB RAM, eMMC). Dazu gehören eigene
Kerneltreiber und ACPI-Tabellen sowie **3D-Beschleunigung auf der GPU**. Sie entstand, indem der
Windows-Grafiktreiber von Qualcomm für einen anderen Chip (MSM8998 → SDM660) **auf Binärebene angepasst** wurde.

> Stand: 30.11.2026, Momentaufnahme eines laufenden Hobbyprojekts. Ausführlicher technischer Bericht:
> **[docs/ENTWICKLUNGSBERICHT.md](docs/ENTWICKLUNGSBERICHT.md)** · 🇬🇧 [English summary](README.en.md)

> 🤖 **Transparenz:** Reverse Engineering, Treibercode und Analysen entstanden mit KI-Coding-Agenten
> (**Claude Code**: eine leitende Sitzung plus delegierte Teilagenten) unter meiner Leitung. Ziele,
> Entscheidungen und alle Arbeiten am Gerät (Flashen, Wiederherstellung, Tests) lagen bei mir.
> Es ist KI-gestützte Systementwicklung, keine allein von Hand geschriebene Arbeit.

## Was am Gerät funktioniert

| Bereich | Ergebnis |
|---|---|
| **Boot** | UEFI aus dem Projekt Mu-Silicium, aus dem Quellcode gebaut; eigene ACPI-DSDT (Python-Generator → ASL → iasl), DBG2-Tabelle für Kernel-Debugging; Windows per DISM aus dem offiziellen Microsoft-ESD installiert |
| **CPU** | alle 8 Kerne aktiv; CPU-Leerlauf (WFI) unter dem Qualcomm-Hypervisor funktioniert auf 7 von 8 Kernen (CPU0 bleibt als Workaround wach) |
| **Speicher** | **LavSDHC**, eigener eMMC-Treiber: 36 → 72 → 142 → **219 MB/s** Lesen (HS50 → HS200 → HS400), 0 Fehler über Millionen Blöcke |
| **Eingabe / Akku** | **LavTouch**, eigener WDM-Treiber mit VHF: Multitouch (NT36672A über Qualcomm-QUP-I2C), Power-Taste, Akkuanzeige, Laden |
| **GPU-Firmware** | **LavPil**, eigener Treiber: lädt den Zap-Shader der GPU über TrustZone (SCM/SMC, PAS) |
| **Grafik** | Qualcomm-Treiber für MSM8998 mit **43 geprüften Binärpatches** auf Adreno 512: **Direct3D 9, 11 und 12 hardwarebeschleunigt**, D3D12 auch für emulierte 32-Bit-x86-Programme; pixelgenaue Testreihen, D3D9-Testfenster ca. 80 fps bei 800×600 |
| **Debugging** | KDNET über USB, eigener PowerShell-Werkzeugsatz rund um WinDbg/kd: Screenshots des Framebuffers, Eingaben, Dateitransfer, PMIC-Register über SPMI, Remote-Hard-Reset — ohne serielle Konsole |
| **In Arbeit** | Qualcomm-Treiber als vollständiger Anzeigetreiber: Windows akzeptiert Adreno als primären Adapter und setzt den Modus, die Ausgabe auf das Panel fehlt noch |

## Schwierigste Probleme (Kurzfassung)

- **Windows hing im CPU-Leerlauf** unter dem Qualcomm-Hypervisor → mit dem Kernel-Debugger diagnostiziert (GIC-Zustand, Timer, eigener Interrupt-Flugschreiber), auf UEFI-Seite behoben.
- **eMMC instabil bei hohem Takt** (rund 28 % Fehler bei 192 MHz) → Ursache war die Clock-Data-Recovery-Einstellung; danach Tuning und HS400.
- **D3D12 zeichnete genau die Hälfte aller 16×4-Blöcke falsch** → falscher RB_CCU_CNTL-Wert im D3D12-Usermode-Treiber, mit einem einzigen Befehl behoben.
- **32-Bit-D3D12 scheiterte mit 0x887A0020** → im internen Fehlerjournal der Laufzeit gefunden: die x86-Laufzeit verlangt das IOCoherent-Flag, die ARM64-Laufzeit nicht.
- **Schwarzer Bildschirm beim Laden des GPU-Treibers** → POST-Geräte-Logik von dxgkrnl nachvollzogen, mit ACPI-Ressource und Registry-Einstellung behoben.
- **14-nm- statt 10-nm-DSI-PHY** → ein ruhender 14-nm-Codepfad (aus dem MSM8996-Zweig) im MSM8998-Treiber gefunden und umgelenkt.

## Aufbau des Repositorys

| Ordner | Inhalt |
|---|---|
| [`drivers/`](drivers) | eigene Treiber: `lavsdhc` (eMMC), `lavtouch` (Touch, Akku, SPMI), `lavpil` (GPU-Firmware über TrustZone), `d3dtest` (Testprogramme für D3D9/11/12), `build/` (Build- und Signaturskripte, clang/lld in WSL) |
| [`uefi/`](uefi) | ACPI-Generatoren und ASL-Quellen, Kernel-Erratum-Blob für den CPU-Leerlauf, kleine UEFI-Module für Diagnose (`LavMarkerDxe`, `LavExceptionLib`), Build-Skripte für Mu-Silicium |
| [`gpu-patches/`](gpu-patches) | Patch-Listen für den Qualcomm-Treiber (Offset, alte/neue Bytes, Begründung) und ein Skript, das sie auf eine lokale Kopie anwendet |
| [`tools/`](tools) | PowerShell-/Shell-Werkzeuge: `kd` (Debugger-Steuerung), `phone` (Abfragen und Aktionen am Telefon), `setup` (Installation, BCD, WinPE), `misc`, `boot-splash`, `lavender-os` (minimales Linux-Init) |
| [`docs/`](docs) | [Entwicklungsbericht](docs/ENTWICKLUNGSBERICHT.md) |

Die Skripte spiegeln die ursprüngliche Arbeitsumgebung wider (Projektordner `C:\lavender-rn7` bzw. `/mnt/c/lavender-rn7`
in WSL, dort mit den Unterordnern `driver/`, `windows/`, `ref/`). Für dieses Repository wurden die Dateien thematisch neu
gruppiert. Pfade in den Skripten sind deshalb Beispiele und kein sofort lauffähiger Build.

## Was bewusst nicht enthalten ist

- **Keine fremden Binärdateien:** weder Qualcomm-Treiber noch Firmware, Windows-Dateien oder MIUI-Images. Für den
  Grafiktreiber gibt es nur Patch-Listen; die erwarteten Originaldateien sind mit Name, Version und SHA-256 beschrieben
  (siehe [`gpu-patches/README.md`](gpu-patches/README.md)).
- `drivers/lavpil/zap_a512.h` enthält im Original die signierte Zap-Shader-Firmware und fehlt deshalb. Sie wird mit
  `drivers/lavpil/mkzap.py` aus der Firmware des eigenen Geräts erzeugt.
- Keine Signaturschlüssel (das Build-Skript erzeugt ein eigenes Testzertifikat), keine Partitionsabbilder, Debugger-Logs,
  Gerätekennungen oder Fotos.

## Danksagung und Lizenzen

- **[Project Silicium / Mu-Silicium](https://github.com/Project-Silicium):** UEFI-Firmware, Plattformunterstützung für das
  Gerät, Memory-Map-Bibliothek und der Mechanismus zum Patchen des Kernels (KernelErrataPatcher).
- **LavSDHC** basiert auf dem SDHC-Beispieltreiber von Microsoft (Microsoft Public License, siehe
  [`drivers/lavsdhc/LICENSE-MS-PL.txt`](drivers/lavsdhc/LICENSE-MS-PL.txt)); dieser Teil steht weiter unter MS-PL.
- Registerbeschreibungen und Abläufe wurden mit den öffentlichen Linux-Quellen (msm/freedreno, sdhci-msm, qcom_scm,
  Device Trees) und dem Xiaomi-Kernel abgeglichen.

Für den übrigen eigenen Code gilt: © 2026 — Alle Rechte vorbehalten. Das Repository dient der Präsentation; Nutzung
auf eigenes Risiko (falsche Firmware- oder Bootloader-Eingriffe können ein Telefon unbrauchbar machen).
