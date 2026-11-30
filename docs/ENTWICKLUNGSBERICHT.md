# Entwicklungsbericht: Windows 10 ARM64 auf dem Redmi Note 7 (SDM660)

Stand: 30.11.2026 (Momentaufnahme, wird nicht laufend aktualisiert).

Dieser Bericht beschreibt die technischen Probleme des Projekts, wie ihre Ursachen gefunden wurden und wie sie gelöst sind. Er fasst rund 30 interne Analyseberichte zusammen. Grundsätze der Arbeit:

- **Jede Änderung an fremden Binärdateien ist einzeln belegt:** alte und neue Bytes, dekodierte Befehle, keine Relocations im geänderten Bereich. Die Patch-Listen liegen in [`gpu-patches/`](../gpu-patches).
- **Ergebnisse werden unterschieden** in „bewiesen“ (aus Code oder Messung), „gefolgert“ und „offen“. Wo etwas nur analysiert und nicht am Gerät gemessen ist, steht das dabei.
- **Rahmenbedingungen:** Secure Boot ist per eFuse festgelegt (Bootloader und TrustZone sind unveränderbar, ein Fehler dort macht das Gerät unbrauchbar), es gibt keine serielle Konsole, und die einzige Verbindung zum PC ist USB 2.0.
- **Arbeitsweise:** Das Projekt wurde mit KI-Coding-Agenten (Claude Code) unter meiner Leitung umgesetzt; alle Arbeiten am Gerät (Flashen, Wiederherstellung, Tests) habe ich selbst durchgeführt.

**Inhalt**
1. Grundlagen: Speicher, Eingabe, CPU-Leerlauf und Debugging
2. GPU-Stufe 1: ACPI, Treiberinstallation, Kernelmodustreiber und Render-only-Betrieb
3. GPU-Anbindung: Zap-Shader über TrustZone, GPU-SMMU, Power/Clock und Spannungsanalyse
4. Direct3D-User-Mode-Treiber: D3D9, D3D11 und D3D12
5. Display: Qualcomm-Treiber als vollständiger Anzeigetreiber (laufende Arbeit)


---

## Grundlagen: Speicher, Eingabe, CPU-Leerlauf und Debugging

### LavSDHC – eigener eMMC-Treiber

**Problem.** Windows bringt keinen Treiber für den SDHCI-MSM-v5-Controller (SDCC1) des Snapdragon 660 mit. Der Controller hält sich nur teilweise an den SDHCI-Standard: Der Kartentakt kommt nicht aus dem internen SDHCI-Teiler, sondern aus dem GCC-Taktgenerator (SDCC1_APPS RCG), Spannungs- und Busumschaltungen verlangen einen herstellerspezifischen Handshake, und für HS200/HS400 gibt es kein Hardware-Tuning, sondern eine programmierbare Verzögerungsleitung (CM DLL). Ohne schnellen Speicherzugriff ist das System kaum benutzbar: Allein der Windows-Loader brauchte über den Firmware-Blocktreiber rund 90 s für etwa 40 MB.

**Vorgehen.** Basis ist das SDHC-Miniport-Beispiel von Microsoft für `sdport.sys` (MS-PL). Die Qualcomm-Besonderheiten wurden anhand der öffentlichen Linux-Quellen (`sdhci-msm.c`, `gcc-sdm660.c`, Device Tree) und des Xiaomi-Kernels unabhängig nachimplementiert. Die Bring-up-Strategie war, schrittweise zu erhöhen und jede Stufe einzeln zu messen. Für die Messungen schreibt der Treiber Zähler in globale Variablen (Kommandos, Blöcke, QPC-Zeiten, Fehler nach Typ, Tuning-Phasenmaske, Ringpuffer der letzten Kommandos), die über den Kernel-Debugger ausgelesen werden (`kd_sdhc_report.ps1`).

**Lösung.** Die wichtigsten Bausteine:

- **Power-Control-Handshake:** Nach Reset, Busspannungs- oder 1,8-V-Umschaltung meldet der Controller eine Anforderung in `PWRCTL_STATUS` (0x240) und wartet, bis Software sie in `PWRCTL_CLEAR` löscht und in `PWRCTL_CTL` mit `BUS_SUCCESS`/`IO_SUCCESS` quittiert. In `CORE_VENDOR_SPEC` (0x20C) werden die Pads fest auf 1,8 V gestellt, weil VCCQ auf diesem Board nur 1,8 V kennt.
- **Takt:** Eigene Frequenztabelle für den GCC-RCG – 400 kHz aus XO, 25/50/100 MHz aus GPLL0_EARLY_DIV, 192 MHz und 384 MHz aus GPLL4 (1536 MHz / 8 bzw. / 4).
- **Datenpfad:** Der PIO-Pfad des MSM-Controllers erwies sich als unzuverlässig (z. B. blieb `BUFFER_READ_READY` aus). Deshalb laufen alle Transfers, auch die Tuning-Reads, über ADMA2. Bleibt `TRANSFER_COMPLETE` nach einem Datenkommando aus, pollt der Treiber das Transferende kurzzeitig selbst.
- **HS200-Tuning:** Initialisierung der CM DLL (`DLL_CONFIG` 0x200, `DLL_CONFIG_2` 0x254, Lock über `DLL_STATUS`), dann ein Durchlauf über alle 16 Ausgangsphasen (Gray-codiert in `DLL_CONFIG[23:20]`). Pro Phase wird mit CMD21 der 128-Byte-Tuningblock gelesen und mit dem JEDEC-Muster verglichen; gewählt wird eine Phase aus dem Fenster der fehlerfreien Phasen.
- **Clock Data Recovery:** Bei 192 MHz traten zunächst rund 28 % I/O-Fehler auf. Ursache war, dass CDR dauerhaft aktiv blieb. CDR lässt die DLL den Daten *von der Karte* folgen und darf daher nur bei Lesezugriffen aktiv sein. Bei Schreibzugriffen und beim Tuning-Kommando muss sie abgeschaltet sein, sonst driftet die Abtastphase. Der Treiber schaltet nun pro Request zwischen `DLL_CDR_EN` und `DLL_CDR_EXT_EN` um, wie es der Xiaomi-Kernel macht.
- **HS400:** `sdport` kennt intern nur HS200. Der Treiber meldet deshalb kein HS400, sondern stellt nach erfolgreichem HS200-Tuning Karte und Host selbst um: Host auf 50 MHz, per CMD6 EXT_CSD-Byte 185 (HS_TIMING) auf HS und Byte 183 (BUS_WIDTH) auf 8 Bit DDR, danach HS_TIMING auf HS400. Hostseitig gehen MCLK/2 in die DLL (`MCLK_SEL`, `HC_SELECT_IN`), der Kerntakt steigt auf 384 MHz, die getunte Phase wird wiederhergestellt und die Strobe-Kalibrierung (`DDR_CAL_EN`) läuft, bis `DDR_DLL_LOCK` meldet. Ein späteres Problem lag beim Port-Treiber: Er sendet CMD16, das die Karte in HS400 nicht beantwortet, was zu `INACCESSIBLE_BOOT_DEVICE` führte. Der Treiber beantwortet CMD16 in diesem Modus deshalb mit CMD13.
- **Absicherung:** Jede Geschwindigkeitsstufe wird vor der Freigabe geprüft. Nach dem Tuning laufen 256 Einzelblock-Lesezugriffe als Selbsttest, deren Prüfsummen verglichen werden. HS400 wird gegen die in HS200 gelesenen Prüfsummen verifiziert. Bei jeder Abweichung, oder nach drei fehlgeschlagenen Datenrequests im Betrieb, fällt der Treiber geordnet auf die nächstsichere Stufe zurück (HS400 → HS200 → 100 MHz). Die betroffenen Requests wiederholt der Storage-Stack bei der sicheren Geschwindigkeit.

**Ergebnis.** Die gemessene Lesegeschwindigkeit stieg über die Stufen HS50 → HS200 @ 100 MHz → HS200 @ 192 MHz → HS400 von 36 über 72 und 142 auf 219 MB/s. Nach der CDR-Korrektur traten über Millionen gelesener Blöcke 0 Fehler auf. Der Treiber startet als Boot-Treiber und trägt das gesamte System.

### LavTouch – Touchscreen und Akku

**Problem.** Der Touch-Controller (Novatek NT36672A, TDDI) hängt an einem I2C-Bus (BLSP1 QUP1), für den es unter Windows keinen Qualcomm-Bustreiber gibt. Akku, Ladegerät und Power-Taste liegen im PMIC PM660, der nur über SPMI erreichbar ist. Zusätzlich hatte die Boot-Kette das Laden deaktiviert, sodass der Akku unter Windows nur entladen wurde.

**Vorgehen.** Jeder Hardwarezugriff wurde zuerst von Hand über den Kernel-Debugger erprobt (Register lesen und schreiben, Wirkung messen) und erst danach in den Treiber übernommen. Registerlayouts und Skalierungen stammen aus den öffentlichen Linux-Treibern (`i2c-qup.c`, `spmi-pmic-arb.c`) und dem Xiaomi-Kernel (`qpnp-fg-gen3.c`, `smb-reg.h`).

**Lösung.**

- **I2C ohne Bustreiber:** Der Treiber aktiviert die GCC-Takte (BLSP1-AHB-Vote, QUP1-I2C-RCG mit 19,2 MHz XO) selbst, stellt im TLMM GPIO2/3 auf die I2C-Funktion um und betreibt den QUP-Controller im FIFO-Modus mit V2-Tags (`START`, `DATAWR`, `DATARD_STOP`). Der Touch-Controller wird alle 10 ms gepollt.
- **HID über VHF:** Die Eingaben gehen über das mitgelieferte Virtual HID Framework (`vhf.sys`) an Windows. Der Report-Deskriptor enthält einen absoluten Zeiger (X/Y 0…32767), eine Tastatur (für die Fernsteuerung, siehe unten) und eine System-Control-Collection für die Power-Taste. Diese wird aus dem PON-Peripheral des PM660 (`INT_RT_STS`, Bit `KPDPWR`) gelesen. Die Display-Rotation liest der Treiber aus der Windows-Registry und rechnet die Panel-Koordinaten entsprechend um.
- **SPMI:** Polling-Zugriff auf den PMIC-Arbiter v3. Die APID wird aus der Mapping-Tabelle des Cores ermittelt, das Kommando im Observer-Kanal abgesetzt (Opcode „extended register read long“) und `STATUS` auf done/failure/denied/dropped ausgewertet.
- **Akku:** Ladezustand, Spannung, Strom und Temperatur aus dem Fuel Gauge werden im Polling-Thread gelesen und zwischengespeichert. Die `battc.sys`-Callbacks geben nur diesen Cache zurück.
- **Laden:** Das Laden wird wie im Xiaomi-Kernel unter Softwarekontrolle aktiviert (`CHGR_CFG2`, `CHARGING_ENABLE_CMD`). Ladeschlussspannung, Ströme und Temperaturgrenzen bleiben unverändert. Nach etwa zwei Minuten schaltete der Lade-Watchdog der Boot-Kette das Laden wieder ab. Der Treiber setzt ihn deshalb alle ~10 s zurück (`BARK_BITE_WDOG_PET`). Die Schutzfunktion bleibt dabei erhalten: Hängt Windows, bleibt das Zurücksetzen aus und die Hardware beendet den Ladevorgang selbst.
- **Toolchain:** Der Treiber wird mit clang/lld gebaut. Die erste Version lud nicht (`STATUS_CONFLICTING_ADDRESSES`), weil lld-link standardmäßig das Flag `TERMINAL_SERVER_AWARE` setzt und der Kernel ein natives Image mit diesem Flag als Session-Treiber behandelt. Behoben wurde das mit `/TSAWARE:NO`. Außerdem waren die ARM64-GS-Hilfsfunktionen der WDK-Bibliotheken mit korrektem Stack-Effekt nachzubilden.

**Ergebnis.** Touch-Bedienung, Power-Taste, Akkuanzeige und Laden funktionieren unter Windows. Beim Test von Hand wechselte der Ladestatus von „aus“ auf „Laden“, und der Akkustrom drehte von Entladen auf Laden. Für die Analyse nach einem Absturz schreibt der Treiber zusätzlich ein „Blackbox“-Log auf die Festplatte, wichtige Zeilen sofort und vor der Ausgabe an den Debugger.

### CPU-Leerlauf (WFI) unter dem Qualcomm-Hypervisor

**Problem.** Auf dem SoC läuft ein Qualcomm-Hypervisor (EL2) mit TrustZone darunter. Beides ist durch Secure Boot geschützt und nicht veränderbar. Windows fror ein, sobald die CPUs im Leerlauf `WFI` ausführten: Ein schlafender Kern wurde nicht mehr zuverlässig geweckt, und wenn das ganze System idle wurde, stand es. Als Notlösung ersetzte die Firmware anfangs jedes `WFI` im Kernel durch `NOP`. Damit lief das System, aber die Kerne pollten im Leerlauf und der Akku entlud sich auch am PC-USB-Port (rund 330 mA).

**Vorgehen.** Die Analyse erfolgte ausschließlich mit dem Kernel-Debugger und selbstgebauter Instrumentierung:

- Ein Diagnose-Thread verglich die Interrupt-Zeit des Kernels mit dem Hardware-Zähler. Lief der Zähler weiter, während die Kernel-Zeit stand, war der Timer-Interrupt tot.
- Ein „Flugschreiber“ im Interrupt-Einsprung des Kernels (`KiInterruptException`, statt `mrs ICC_IAR1_EL1`) protokollierte pro CPU jeden Interrupt (unterbrochene Adresse, IAR, `CNTVCT`) in einem Ringpuffer. Dieser liegt in ungenutztem, reserviertem Display-Speicher, übersteht einen Warmreset und lässt sich beim nächsten Boot auslesen.
- Farbbalken im Framebuffer zeigten den Fortschritt beim Start der Sekundärkerne (PSCI `CPU_ON`, Rückgabewerte, Start-Flag).
- Über eigene MADT-Varianten mit 1, 2, 4 oder 8 aktiven Kernen ließ sich das Problem schrittweise eingrenzen.

**Lösung.** Alle Korrekturen sitzen auf der UEFI-Seite; weder Bootloader noch Windows-Dateien auf der Platte werden verändert. Die UEFI-Firmware selbst, die Plattformunterstützung für das Gerät, die Memory-Map-Bibliothek und der Mechanismus zum Patchen des Kernels im Speicher (KernelErrataPatcher) stammen aus dem Open-Source-Projekt **Project Silicium (Mu-Silicium)**. Eigene Beiträge dieses Projekts sind:

- **ACPI-Tabellen:** MADT-Varianten mit 1, 2, 4 und 8 Kernen für die Eingrenzung sowie eine angepasste GTDT (Always-On-Flag für die Generic Timer, speicherabgebildeter Timer-Block entfernt).
- **Kernel-Erratum-Blob (`uefi/kernel-wfi-patch`):** ein Assembler-Blob, den der KernelErrataPatcher unmittelbar vor der Übergabe an den Kernel ausführt. Er patcht `ntoskrnl` im Speicher an festen RVAs einer bestimmten Build-Version, prüft vorher jedes Originalwort und ändert bei einer Abweichung gar nichts. Der Blob wurde vorab in `qemu-aarch64` gegen das echte Kernel-Image getestet. Die erste Fassung ersetzte jedes `WFI` im Kernel durch `NOP` (die oben genannte Notlösung). Mit den weiteren Korrekturen wurde der Blob später so reduziert, dass das „Idle“-Image diesen Ersatz nicht mehr enthält und der Kernel wieder echtes `WFI` ausführt.

**Ergebnis.** Der CPU-Leerlauf funktioniert auf 7 von 8 Kernen. CPU0 wird als Workaround von einem Thread niedrigster Priorität im Speichertreiber wach gehalten (Mehrverbrauch laut Messung rund 40 mA). Am PC-USB-Port wechselte das Telefon von rund 330 mA Entladestrom zu einem positiven Ladestrom.

### Kernel-Debugging ohne serielle Konsole

**Problem.** Das Gerät hat keine zugängliche serielle Konsole. Secure Boot ist per eFuse festgelegt, ein Fehler im Bootloader oder in TrustZone hätte das Gerät unbrauchbar gemacht. Als Verbindung zum PC gibt es nur USB 2.0. Gerade in der frühen Phase gab es weder Display-Treiber noch Eingabegeräte.

**Vorgehen.** Die UEFI-Images wurden per `fastboot boot` nur in den RAM geladen und nie geflasht. Ohne Konsole diente der Framebuffer als Ausgabe: `LavMarkerDxe` malt Farbquadrate an Schlüsselstellen (`ExitBootServices`, `SetVirtualAddressMap`), und `LavExceptionLib` zeigt bei einer Firmware-Exception `ESR_EL1`, `ELR_EL1` und `FAR_EL1` als Binärbalken. Für den Windows-Kernel wurde KDNET über USB (USB-EEM am DWC3-Controller) eingerichtet. Die dafür nötige DBG2-Tabelle erzeugt `make_dbg2.py` aus der SDM845-Tabelle: Basisadressen angepasst, zweiter Controller entfernt, Prüfsumme neu berechnet.

**Lösung.** Rund um WinDbg/`kd.exe` entstand ein PowerShell-Werkzeugsatz, der das Telefon vollständig vom PC aus steuert:

- `kd_start`/`kd_send`/`kd_cmd`: Startet `kd.exe` mit einer eng begrenzten Firewall-Regel, sendet Befehle und Break-ins über `AttachConsole`/`WriteConsoleInput` in einem versteckten Prozess und wartet auf eine Echo-Marke im Log.
- `kd_screenshot`: Liest den 1080×2340-BGRA-Framebuffer mit `.writemem` aus, dreht ihn entsprechend der Windows-Rotation und speichert ihn als PNG.
- `kd_input`/`kd_run`/`kd_file`: Eine Mailbox in LavTouch (Magic, Sequenznummer zuletzt geschrieben) nimmt Klicks, Gesten und Tastenfolgen entgegen, die der Treiber als HID-Eingabe abspielt. Darauf bauen eine Remote-Shell (Win+R, Ausgabe in eine Datei) und der Dateitransfer über einen 4-MB-Puffer mit `.readmem`/`.writemem` auf.
- `kd_spmi`: Liest und schreibt PMIC-Register, indem der SPMI-Arbiter direkt über physische Speicherzugriffe des Debuggers angesteuert wird. Darüber läuft auch der Remote-Hard-Reset eines hängenden Telefons über den PMIC.
- `kd_boot_timing`, `kd_boot_rec`, `kd_sdhc_report`: Lesen Boot-Zeiten aus den Loader-Leistungsdaten, den Interrupt-Flugschreiber des vorherigen Boots und die Treiberstatistik.

**Ergebnis.** Ohne UART und ohne Flash-Risiko ließ sich das Gerät vollständig aus der Ferne beobachten, bedienen und zurücksetzen. Damit konnten auch die KI-Coding-Agenten Hypothesen direkt am laufenden System prüfen, etwa Register von Hand setzen und die Wirkung messen, bevor eine Änderung in einen Treiber übernommen wurde.

---

## GPU-Stufe 1: ACPI, Treiberinstallation, Kernelmodustreiber und Render-only-Betrieb

Ziel der Stufe 1 war, die Adreno-512-GPU des SDM660 unter Windows 10 ARM64 (Build 19041) als reinen Render-Adapter zu betreiben. Das Bild sollte dabei weiterhin vom Microsoft Basic Display Driver kommen. Als Grundlage diente der Qualcomm-Grafiktreiber für MSM8998 (Snapdragon 835) aus einem Windows-on-ARM-Gerät, Version 22.18.1078. Sein Kernelmodusteil `qcdxkm8998.sys` wurde ausschließlich statisch analysiert: Disassembly des ARM64-Codes, Nachbau einzelner Funktionen in Python, Abgleich mit dem Linux-Treiber (KGSL/msm) und mit der Microsoft-Dokumentation. Jeder Bericht wurde von einer unabhängigen zweiten Analyse gegengeprüft. Die Abschnitte geben den Stand dieser Analyse vor dem ersten Gerätetest wieder; Aussagen wie „nicht getestet“ beziehen sich auf diesen Zeitpunkt. Der daraus entstandene Build mit insgesamt 33 Patches am Kernelmodustreiber (9 aus Abschnitt 3, 21 aus Abschnitt 4, dazu drei aus der Direct3D-Arbeit) läuft inzwischen auf dem Gerät.

### 1. ACPI-Beschreibung des GPU-Knotens (`\_SB.GPU0`)

**Ausgangslage.** Der Qualcomm-Treiber bezieht seine gesamte Konfiguration aus ACPI-Methoden des GPU-Geräts: Ressourcen, Engines, Energiezustände und Registry-Vorgaben. Die DSDT des Spendergeräts beschreibt einen vollständigen MSM8998-Grafikblock mit Display (MDP), Videodecoder, Rotator und elf Energiekomponenten. Davon existiert auf dem SDM660-System nur der GPU-Kern.

**Untersuchung.** In `StartDevice` (`fn_14028a2e0`) wurde die Reihenfolge der ACPI-Auswertungen samt Fehlerbehandlung rekonstruiert. Die Methodennamen baut der Treiber byteweise auf dem Stack zusammen und wertet sie über `DxgkCbEvalAcpiMethod` aus. Zwingend erforderlich sind `RESI`, `PMCL` und `ENGS`; fehlen `REGR`, `TMDT` oder `CHDV`, greifen Standardwerte. Die Parser wurden als Python-Validator nachgebaut, wobei jede Regel auf eine konkrete Codeadresse verweist. Der Validator wertet die kompilierte Tabelle mit `acpiexec` aus. Ein Selbsttest gegen die unveränderte Tabelle des Spendergeräts ergab keine falschen Ablehnungen. Wesentliche Befunde:

- Ein `DISPLAYS`-Paket mit 0 Einträgen wird akzeptiert (0x140257d04). Das Paket selbst muss aber an Position 4 stehen.
- Die GPU-Speicherressource muss `GFX_REGS` heißen, sonst liefert der Parser 0xC0000001. Die Anzahl der `RESOURCE`-Einträge muss mit der Zahl der `_CRS`-Deskriptoren übereinstimmen.
- Interrupts werden vom Parser ignoriert. Der GPU-Interrupt (GSIV 332 = SPI 300 + 32) blieb trotzdem in `_CRS`, weil dxgkrnl ohne ihn keine Interruptroutine anbindet; als wahrscheinliche Folge wäre ein TDR beim ersten Command Submit zu erwarten.
- Mit `KeepUefiBuffer=1`, wie beim Spender, scheitert `StartDevice` mit 0xC0000001 (`fn_140294770`), weil ein Zweitadapter keinen POST-Framebuffer erhält. Der Wert wurde daher auf 0 gesetzt.
- `ForceActive=1` allein reicht nicht, weil der Treiber standardmäßig `DeferForceActive=1` annimmt. Erst mit `DeferForceActive=0` hält er die GRAPHICS-Komponente schon beim Start im Zustand Active.
- `GmemSize` muss 0x44000 betragen (A512: 256 KB + 16 KB). Der Standardwert 0x80000 würde `UCHE_GMEM_RANGE_MAX` über den tatsächlichen GMEM hinaus programmieren.
- In `PMCL` muss F0 vom Typ `ALL_ON` sein, sonst überspringt die ISR die GPU-Interrupts. Die P-State-Werte müssen absteigend sortiert sein. Eine Komponente ohne P-State-Sätze führt beim ersten Engine-Reset zu einer NULL-Dereferenzierung.

**Lösung.** Die Tabelle wurde auf das Minimum reduziert: `_CRS` enthält nur `GFX_REGS` (0x05000000, Länge 0x3F000) und den GPU-Interrupt. `ENGINES` enthält nur GRAPHICS mit dem Backend `"Adreno5X"`, `DISPLAYS` lautet `"MDP5.x", 0`. In `PMCL` stehen GRAPHICS mit einem F-State und P-State-Sätzen mit je einem Zustand sowie eine Komponente `ALWAYS_ACTIVE_WP`. `CHDV` ist `{0}`, sodass kein zusätzliches AVStream-Kindgerät entsteht. `_DEP` verweist nur auf die tatsächlich vorhandenen Geräte (SMMU und den eigenen PIL-Treiber). `_CLS` fehlt absichtlich.

**Ergebnis.** `iasl` kompiliert alle 16 Kombinationen der Präprozessorschalter ohne Fehler und Warnungen, der Validator meldet PASS. Auch eine Kopie der Projekt-DSDT mit eingefügtem Fragment kompiliert. Offen bleibt, ob dxgkrnl eine Engine-Komponente mit nur einem F-State akzeptiert; als Ausweichlösung gibt es einen Schalter für zwei F-States. Die Frequenzwerte im P-State (266 MHz) sind rein beschreibend. Allein reicht die Tabelle nicht aus, weil `StartDevice` den Display-HAL weiterhin unbedingt aufruft (siehe Abschnitt 4).

### 2. Paketierung und Offline-Installation des Treiberpakets

**Ausgangslage.** Das Gerät hat keine Tastatur, und Windows wird offline vom PC aus vorbereitet. Ein Absturz des GPU-Treibers darf das System nicht dauerhaft unbootbar machen.

**Untersuchung.** Die Analyse des Spender-INF ergab eine einzige Hardware-ID (`ACPI\VEN_QCOM&DEV_007C&SUBSYS_WOSSTD01`), den Dienst `QCDX` (Demand-Start, Ausführung aus dem DriverStore) und die Ablage der Usermode-Treiber (UMD): ARM64, ARM32 und x86. Die CHPE-Varianten liegen unter x86-Namen in `SyChpe32`, weil der UMD den Shader-Compiler über diesen Namen nachlädt. Konkurrenz durch `display.inf` (Microsoft Basic Display) besteht nur bei PCI-Klasse oder ACPI-`_CLS`. Ohne `_CLS` ist das eigene Paket daher der einzige Kandidat.

Als Absicherung lag ein Startzähler in der Registry nahe. Die Analyse von `ntoskrnl` (19041) zeigte jedoch, dass dieser Weg nicht funktioniert: `CmpNoWrite` wird nur in `CmpFinishSystemHivesLoad` zurückgesetzt, und diese Funktion erreicht der Kernel nur über `NtInitializeRegistry` aus SMSS. Was Boot- und PnP-Treiber vorher in den SYSTEM-Hive schreiben, existiert nur im Speicher. Nach `ntbtlog.txt` laden PnP-Treiber dieses Typs vor den SCM-Autostart-Treibern, also wahrscheinlich vor SMSS. Daraus folgt außerdem, dass der SOFTWARE-Hive beim Start des GPU-Treibers vermutlich noch nicht geladen ist.

**Lösung.**
- Ein reduziertes Paket: Kerneltreiber, ARM64-UMD und optional x86/CHPE-UMD (für x86-Spiele erforderlich). Videocodecs, HDCP und MSM8998-Firmware wurden entfernt. Die zentrale Änderung ist `StartType = 4`, sodass die Installation die GPU nie startet.
- Signatur: Die Patches werden mit Prüfung der Originalbytes angewendet, die Qualcomm-Signatur entfernt, die Datei mit einem Testzertifikat neu signiert (TESTSIGNING ist aktiv) und die PE-Prüfsumme korrigiert. Die UMDs bleiben unverändert.
- Installation mit `DISM /Add-Driver /ForceUnsigned` ohne Katalog. Ein Katalog brächte keinen Vorteil, weil der PC der Test-Stammzertifizierungsstelle ohnehin nicht vertraut. `Inf2Cat` dient nur als Syntaxprüfung des INF.
- Statt eines Zählers gibt es eine zustandslose Sperre im eigenen Boot-Start-Speichertreiber. Sie liest `SystemStartOptions` und setzt nur bei der Ladeoption `LAVGPU=1` im Speicher `Start=3` für die GPU-Dienste. Ein Testboot wird mit `bcdedit /bootsequence` auf eine Kopie des Starteintrags ausgelöst. Der Boot-Manager verwirft diese Einmal-Sequenz selbst, sodass nach jedem Fehlschlag automatisch wieder ohne GPU gestartet wird. Die Treibereinstellungen werden zusätzlich in ACPI `REGR` dupliziert.

**Ergebnis.** Das Paketierungsskript lief in WSL für beide Varianten erfolgreich: 9 KMD- und 3 SMMU-Patches angewendet, Prüfsumme korrekt. `Inf2Cat` meldete „Errors: None“, und der Sperrcode kompiliert. Das PowerShell-Installationsfragment wurde nur syntaktisch geprüft und nicht ausgeführt. Ob der Boot-Manager auf diesem UEFI die Einmal-Sequenz tatsächlich löscht, war zum Berichtszeitpunkt ungeprüft.

### 3. Binärpatches am Kernelmodustreiber `qcdxkm8998.sys`

**Ausgangslage.** Der MSM8998-Treiber erkennt SoC und GPU-Modell selbst und bricht auf dem SDM660 die Initialisierung ab.

**Untersuchung.** Die SoC-Erkennung `fn_140076f08` wurde mit den aus der Binärdatei gelesenen Tabellen in Python wörtlich emuliert. Eingangswerte waren die am Gerät gemessenen Register 0x03998010 = 0 und 0x01FC8000 = 0x30060100. Die Teilenummer 0 steht in keiner Tabelle, daher wählt der Code den Standard-Chip 0x141 (SDM845, Familie 0x4f). Die A5x-Initialisierung lässt aber nur die Familien 0x38, 0x43 und 0x44 zu. Ein naheliegender Patch des Standard-Chips allein genügt nicht, weil die Familie über eine fest codierte Konstante gesucht wird. Das GPU-Modellregister (GFX-Basis + 8) liefert 0x02372482; das Byte 0x37 fällt in der Sprungtabelle auf den Fehlerzweig. Für die Energieverwaltung wurde der Ablauf in `ntoskrnl` verfolgt: Ohne Power Engine Plugin (PEP) und ohne das Flag `PO_FX_FLAG_PERF_PEP_OPTIONAL` liefert `PoFxRegisterComponentPerfStates` 0xC0000002. Der anschließende Fehlerpfad im Treiber gibt einen Mutex nicht frei.

**Lösung.** Der Basissatz umfasst neun Patches mit je einer Anweisung oder einem Tabelleneintrag, darunter:

```
P2b           0x1400770e8  mov w13,#0x141   ->  mov w13,#0x124   (Chip MSM8998)
P2d           0x140077100  cmp w9,#0x141    ->  cmp w9,#0x124    (Familie 0x43)
P1alt         0x1402a90a4  Sprungtabelle[20]: 6 -> 2             (Profil A506)
PEP_OPTIONAL  0x14027d744  mov x2,#6        ->  mov x2,#7        (Flags PoFx)
```

P1alt ändert nur den Tabelleneintrag für 0x37. Jeder andere Wert, etwa bei nicht eingeschalteter GPU, führt also weiterhin in den Fehlerzweig. P3a–c melden das Modell als „Adreno 512“. P7a/P7b fangen einen gefundenen Fehler ab: Ohne PIL-Schnittstelle meldet die Initialisierung „Erfolg“, ohne Ringpuffer und Microcode einzurichten. Die Patches machen daraus einen sauberen Abbruch. Ein Vergleich von 31 Registerschritten des A506-Profils mit dem Linux-Code für A512 ergab, dass die Clock-Gating-Tabelle nicht passt. Sie wird über `DisableICG=1` in der Registry übersprungen und nicht gepatcht. Außerdem bleibt `EnableFallbackToDisableSecureMode=0`, um Schreibzugriffe auf `RBBM_SECVID_TRUST_CNTL` zu vermeiden.

**Ergebnis.** Alle Originalbytes wurden per Skript geprüft, die Patches auf eine private Kopie angewendet und erneut disassembliert. Die unabhängige Prüfung bestätigte alle neun Patches als mechanisch korrekt, ohne Überschneidung mit `.reloc`-Einträgen. P7a/P7b stufte sie als „riskant“ ein, weil die Fehlerbehandlung oberhalb der Engine nicht nachverfolgt wurde. Die Emulation zeigt mit P2b+P2d die Werte Chip 0x124, Familie 0x43 und Name „MSM8998“.

### 4. Render-only-Betrieb neben Microsoft Basic Display

**Ausgangslage.** Der Spendertreiber ist ein vollständiger Display-Treiber. Das Display des SDM660 (MDSS, DSI) sollte in Stufe 1 aber unberührt bleiben.

**Untersuchung.** Laut Microsoft-Dokumentation ist `DxgkCbAcquirePostDisplayOwnership` für einen Kernelmodustreiber optional, und WDDM 1.2 sieht „Render only“ als eigenen Treibertyp vor. Die Ablaufanalyse von `StartDevice` zeigte, dass ein Render-only-Betrieb ohne Patches mit keiner ACPI-Konfiguration möglich ist. Der Treiber verlangt ein Display-MMU-Objekt (`fn_14029fbf8`, sonst 0xC0000001), die Seitentabelle `MdpNonSecurePT`, mindestens ein Ziel und eine Quelle (eine Allokation der Größe 0 liefert NULL, daraus wird 0xC000009A) sowie einen Display-Kontext in `DRIVERCAPS` und den privaten UMD-Daten. Ein Python-Skript baute aus allen 55 DDI-Einstiegspunkten den Graphen der direkten Aufrufe. Ohne Patches sind aus `StartDevice` 48 Funktionen erreichbar, die globale Variablen des Display-HAL (MDSS-Basis) verwenden.

**Lösung.** 21 Patches mit je einer Anweisung. Der Display-Kontext wird gar nicht erst angelegt (`adapter+0x2a60 = NULL`), weil fast alle Verbraucher diesen Zeiger auf NULL prüfen. Ein leerer Kontext wäre schlechter, da einige Stellen danach Unterobjekte dereferenzieren. Weitere Patches entfernen den POST-Framebuffer-Zugriff, den HAL-Aufruf, Ziele und Quellen, die Display-MMU, die MDP-Tabellen, den Display-Teil der ISR und zwei ungeprüfte Zugriffe bei der Helligkeitsabfrage in `QueryInterface`. Multiplane Overlay wird abgeschaltet.

**Ergebnis.** `StartDevice` meldet nun `NumberOfVideoPresentSources = 0` und `NumberOfChildren = 0`. Im Aufrufgraphen sind 0 HAL-Funktionen erreichbar. Die Gegenprüfung kontrollierte alle 100 Lesezugriffe auf `+0x2a60` und fand keine ungeschützte Dereferenzierung; alle 21 Patches wurden als korrekt bewertet. Dabei kamen drei zusätzliche Pflichtvorgaben hinzu: `DisableTzMDSSRestore=1`, `SecureCarveoutSize=0` und genau drei Seitentabellen für GRAPHICS. Gefunden wurde außerdem ein Blocker außerhalb des Displays: `StartDevice` wartet je 30 s auf drei Geräteschnittstellen von Qualcomm-Secure-Treibern (u. a. `41c66d2a-…` aus `qcscm8998.sys`). Fehlt eine davon, endet der Start mit Code 10. Indirekte Aufrufe (`blr`) wurden nicht vollständig nachverfolgt.

**Am Gerät.** Der Blocker mit den drei Schnittstellen wurde gelöst, indem der eigene PIL-Treiber sie bereitstellt (siehe nächstes Kapitel, Abschnitt 3). Beim ersten Laden des Grafiktreibers blieb der Bildschirm zunächst schwarz. Die Ursache lag in der POST-Geräte-Logik von dxgkrnl (`DpiFdoDetectPostDevice`), die per Reverse Engineering nachvollzogen wurde; behoben wurde das mit einer ACPI-Ressource und einer Registry-Einstellung. Seitdem läuft der Adreno als Render-Adapter neben Microsoft Basic Display.

### 5. Wahl der Standard-GPU

**Ausgangslage.** Ein Adapter ohne Ausgänge wird nur von Anwendungen genutzt, die ihn ausdrücklich auswählen. Gesucht war ein Weg, Adreno für Anwendungen zum Standard zu machen.

**Untersuchung.** `dxgkrnl.sys`, `dxgi.dll`, `d3d9.dll` und `dwmcore.dll` aus dem 19041-Image wurden mit den öffentlichen PDB-Symbolen disassembliert. Im Kernel ordnet `DxgkpGetPairingAdapters` einem reinen Display-Adapter wie Basic Display den Render-Adapter aus `DXGGLOBAL+0x348` zu. Das ist WARP (Basic Render). Ersetzt werden kann er nur durch einen paravirtualisierten Hyper-V-Adapter; über Registry oder Caps ist das nicht möglich. DXGI sortiert Adapter nach Klassen (Besitzer des Hauptausgangs, Hardware mit/ohne Ausgang, Software). `CAdjustEnumForHybrid::AdjustEnumForHybrid` verschiebt die Ausgänge auf einen anderen Adapter, wenn der Display-Adapter `SupportCrossAdapterResource` meldet und eine Präferenz für den Prozess vorliegt. Basic Display erbt dieses Bit von WARP, das es immer setzt. `qcdxkm` setzt `CrossAdapterResource` ebenfalls (0x14028d400). D3D9 verwendet mit `CEnum::AdjustEnumForReparenting` dieselbe Logik.

**Lösung.** Ein Kernel- oder KMD-Patch ist nicht nötig. Es genügt ein Registry-Eintrag pro Anwendung unter `HKCU\Software\Microsoft\DirectX\UserGpuPreferences` mit dem Wert `GpuPreference=2;`, also dieselbe Einstellung wie „Hohe Leistung“ in den Grafikeinstellungen. Verworfen wurden eine globale Lösung über eine IHV-DList-DLL (setzt einen Test-Hook `SoftGPUAdapter` voraus) und ein Patch von dxgkrnl.

**Ergebnis.** Die auf dem Gerät gemessene Adapterreihenfolge ohne Eintrag (Basic Render mit Ausgang, Adreno ohne Ausgang, Basic Render Software) stimmt mit dem aus dem Code abgeleiteten Modell überein. Dass der Eintrag Adreno auf Position 0 bringt, ist aus dem Code abgeleitet. Ob die Darstellung über die Adaptergrenze hinweg (Cross-Adapter-Present von Adreno zu Basic Display) im Qualcomm-Treiber funktioniert, war zum Berichtszeitpunkt nicht getestet. Ebenso offen ist, ob D3D9 ohne eigenen D3D9-UMD über D3D9On12 auf Adreno läuft.

---

## GPU-Anbindung: Zap-Shader über TrustZone, GPU-SMMU, Power/Clock und Spannungsanalyse

Dieser Teil beschreibt die Vorarbeiten, mit denen die Adreno-512-GPU des SDM660 unter Windows 10 ARM64 nutzbar werden soll. Als Grafiktreiber dient der Qualcomm-Grafiktreiber für MSM8998 (Snapdragon 835) aus einem Windows-on-ARM-Gerät. Dieser Treiber setzt eine Reihe von Systemkomponenten voraus, die es auf dem Telefon nicht gibt: PIL, SCM, TrEE und PEP. Die Abschnitte beschreiben den Entwurf, wie er aus statischer Analyse am PC entstand (Disassembly mit llvm-objdump, Abgleich mit den Linux-Quellen); jede Analyse wurde von einer unabhängigen Review-Runde gegengeprüft. Die Kette aus PIL, SMMU und Interfaces wurde danach auf dem Gerät in Betrieb genommen: LavPil lädt den Zap-Shader bei jedem GPU-Start über TrustZone, `AUTH_AND_RESET` gelingt, und der SMMU-Treiber läuft mit seinen drei Patches. Die Frequenz- und Spannungsplanung in Abschnitt 5 ist dagegen reine Analyse.

### 1. Zap-Shader über TrustZone laden: eigener PIL-Treiber „LavPil“

**Ausgangslage.** Der Adreno 5xx startet seinen Command Processor nur dann im gesicherten Modus, wenn vorher ein signierter „Zap-Shader“ über TrustZone (PAS, Peripheral Authentication Service) geladen wurde. Der Spendertreiber bezieht dieses Firmware-Image über einen eigenen PIL-Treiber, der auf dem Telefon fehlt. Das Image des Spendergeräts würde ohnehin nicht passen: Sein Zertifikat trägt die HW_ID 0x3002…, das Telefon verlangt 0x3006….

**Untersuchung.** Im Disassembly des Grafiktreibers wurde nachvollzogen, wie er seinen PIL-Anbieter anspricht:
- Er sucht das Device-Interface `{E2EB84C1-…}` mit `IoGetDeviceInterfaces` und nimmt den ersten Eintrag. Auf das Erscheinen des Interfaces wartet er nicht.
- Er öffnet es zweimal: einmal mit `IoGetDeviceObjectPointer`, einmal mit `WdfIoTargetOpen`.
- Danach sendet er drei METHOD_BUFFERED-IOCTLs mit 15 s Timeout: LOAD (0x9C41241C), AUTH_AND_RESET (0x9C412410) und UNLOAD (0x9C412408).

Dabei zeigte sich eine Falle. Schlägt LOAD fehl, löscht der Treiber Bit 9 eines internen Flag-Worts. Beim nächsten Power-up startet er den Command Processor dann **ohne** Zap-Shader. Schlägt dagegen AUTH fehl, bleibt Bit 9 gesetzt. Fehlt das Interface beim Init, meldet der Treiber trotzdem „Erfolg“ (Rückgabe 1), überspringt aber die Hardware-Initialisierung.

Das Zap-Image `a512_zap` aus der MIUI-Firmware des Telefons wurde mit eigenen Skripten zerlegt:
- ELF32 mit drei Program-Headern. Nur ph2 wird geladen: 0x1334 Byte, relokierbar.
- Das Hash-Segment hat Version 5. Die SHA-256-Werte von b00 und b02 stimmen mit der signierten Tabelle überein.
- Das Zertifikat nennt HW_ID 0x3006…. Am Gerät wurde SOC_HW_VERSION = 0x3006_0100 gemessen, das passt.

Die SMC-Aufrufkonvention wurde aus dem Xiaomi-Kernel (MiCode, lavender) und aus Mainline `qcom_scm` abgeleitet.

**Lösung.** Ein eigener WDM-Treiber, LavPil:
- Er registriert das PIL-Interface und enthält das Zap-Image direkt im Binary. Ein Generator prüft beim Build Format und Hashes.
- Er bildet die Vendor-Sequenz nach, mit SMC64 STD-Aufrufen und PAS-ID 13: `INIT_IMAGE` (0x42000201, Metadaten = gesamte .mdt in nicht cachebarem, zusammenhängendem Speicher unter 4 GB), danach `MEM_SETUP` (0x42000202, Region 0xFED00000, Größe 0x2000), danach das Kopieren des Segments über ein Device-Mapping, zuletzt `AUTH_AND_RESET` (0x42000205).
- Die Antworten INTERRUPTED und V2_EBUSY werden wie im Vendor-Kernel wiederholt.
- Der `smc`-Aufruf steckt als Inline-Assembler in einer einzigen Funktion. Im Disassembly wurde geprüft, dass x18 (KPCR unter Windows) nie verwendet wird.
- Standardmäßig gilt eine „Retain“-Policy wie beim A512 unter Android (CPZ_RETENTION): Das Image wird einmal pro Boot geladen.
- Wegen der Bit-9-Falle meldet LavPil einen fehlgeschlagenen LOAD als Erfolg und gibt den Fehler erst beim folgenden AUTH zurück.
- Für die Diagnose schreibt LavPil Statuscodes der Form `0xE0A5SSDD` und SMC-Register in die Registry.

**Ergebnis.** Der Treiber baut reproduzierbar: 34 304 Byte, 0 Warnungen bei /W4, genau eine `smc`-Instruktion. Am Gerät gelingen LOAD und `AUTH_AND_RESET` bei jedem GPU-Start (Debugger-Log: „AUTH_AND_RESET ok – zap shader is running“); der Hypervisor lässt die SMC-Aufrufe aus Windows also durch. Das Review vor dem ersten Gerätetest hatte vier Punkte genannt:
1. Der Schutz gegen Absturzschleifen greift nicht, weil der erste SMC vor SMSS läuft und Registry-Flushes dann noch nicht auf die Platte geschrieben werden.
2. Unter der „Full“-Policy könnte nach einem fehlgeschlagenen SHUTDOWN in die von TrustZone gesperrte Region geschrieben werden.
3. Die Power-Prüfung berücksichtigt die BIMC-Takte nicht.
4. Die Integration des Boot-Gates fehlt.

Punkt 4 ist umgesetzt: Die GPU wird nur hochgefahren, wenn die Startoption es verlangt. Punkt 2 tritt im Betrieb nicht auf, weil LavPil mit der Retain-Policy läuft (der Zustand bleibt in TrustZone, es gibt kein SHUTDOWN). Die Punkte 1 und 3 sind nicht als behoben dokumentiert. Die Reservierung bei 0xFED00000 in der UEFI-Speicherkarte ist eine eigene Ergänzung des Projekts; unabhängig belegt ist der Bereich nur durch Mainline `sdm630.dtsi`.

### 2. GPU-SMMU: qcsmmu8998.sys auf SDM660 anpassen

**Ausgangslage.** Der SMMU-Treiber des Spendergeräts bricht schon in PrepareHardware ab.

**Untersuchung.** Im Disassembly zeigte sich, dass der Treiber über MMIO einen Chip-Identifikator liest. Auf dem Telefon liefert diese Stelle 0 (0x03998010 = 0). Der Treiber fällt deshalb auf eine SDM845-Kennung zurück und wählt „Modus 0“, der zum Fehler 0xE0460200 führt. Mit einer Aufrufgraph-Analyse wurde belegt, dass die Chip-Getter nur von einer einzigen Funktion aufgerufen werden. Zusätzlich wurde mit einem Scan nach Zeigern ausgeschlossen, dass sie indirekt erreichbar sind.

Die Hardware-Init wurde Register für Register gegen Mainline `arm-smmu` und den MiCode-Treiber verglichen:
- Der Treiber verhält sich nahezu wie „skip-init“: Fremde SMR werden nicht angetastet, und es gibt keinen globalen Reset.
- Er programmiert CBAR jedoch für alle fünf Context Banks. Auf dem 660 gehören CB2 bis CB4 der TrustZone.
- Er schreibt außerdem MSM8998-spezifische Implementation-Defined-Werte nach 0x05046000.

**Lösung.** Drei Patches mit jeweils einer Instruktion:
- Der Aufruf des Chip-Getters wird durch einen direkten Sprung in den bestehenden MSM8998-Zweig (Modus 3) ersetzt.
- Die CBAR-Schleife wird auf zwei Context Banks begrenzt.
- Die Implementation-Defined-Schreibzugriffe werden durch ein NOP ersetzt.

```
14001ce48:  bl  0x140030280    ; vorher: Chip-ID per MMIO lesen
14001ce48:  b   0x14001ceb4    ; nachher: direkt mov w9,#3 (MSM8998-Modus)
```

Ein ACPI-Knoten wurde passend zur Interrupt-Verteilung des Treibers erstellt: das globale Interrupt zuerst, dann CB0 und CB1, alle als Edge, weil die ISR die Quelle nicht quittiert. Dazu kommt ein Registry-Layout, das aus dem Code dekodiert wurde (CTXI, S2CB nur SID0→CB0, CLCK=0). Weil der Code belegt, dass der Secure-Pfad nur bei `SecureCarveoutSize ≠ 0` aktiv wird, wird dieser Wert auf 0 gesetzt.

**Ergebnis.** Das Review prüfte alle Patch-Bytes, die betroffenen Relocations und die Hashes der gepatchten Kopie unabhängig nach und bestätigte sie. Es fand zwei Fehler an Schnittstellen zu anderen Komponenten: Ein ACPI-Stub verwendete Level-Interrupts, was zu einem Interrupt-Sturm geführt hätte, und eine .reg-Datei enthielt einen falschen ImagePath. Dazu kommt ein neues Risiko: Beim Re-Init können doppelte SMR-Einträge entstehen. Patch 1 gilt als bewiesen. Ob die Patches 2 und 3 auf echter Hardware zwingend nötig sind, wurde nicht einzeln gemessen. Am Gerät läuft der SMMU-Treiber mit allen drei Patches; inzwischen startet auch eine zweite Instanz für die Display-SMMU (siehe Kapitel Display).

### 3. Treiber-Schnittstellen: drei Pflicht-Interfaces

**Ausgangslage.** In `DxgkDdiStartDevice` wartet der Grafiktreiber jeweils 30 s auf drei weitere Interfaces: OsService `41C66D2A`, SCM `AE865C08` und SecSvc `16A1AB50`. Auf dem Gerät veröffentlicht sie niemand, und der Start endet mit Code 10.

**Untersuchung.** Alle Aufrufer der gemeinsamen Warte-Routine wurden vollständig aufgelistet, ebenso alle Aufrufstellen von `IoRegisterPlugPlayNotification` und `IoGetDeviceInterfaces`. In den Spendertreibern wurde per Byte-Scan nach den GUIDs gesucht, um festzustellen, wer sie veröffentlicht. Ergebnis:
- Beim Start schickt der Grafiktreiber nur an OsService eine Anfrage, nämlich den Internal-IOCTL 0xC35140D4. Er wertet dabei auch die Antwort `0xC0000010` als Erfolg.
- SCM und SecSvc werden nur geöffnet. Ihr einziger Start-Verbraucher (MDSS-Restore über SCM) ist durch `DisableTzMDSSRestore` abgeschaltet.
- Die Registrierung erfolgt mit `INCLUDE_EXISTING_INTERFACES`. Ein bereits aktiviertes Interface beendet das Warten deshalb sofort.

**Lösung.** LavPil veröffentlicht die drei Interfaces zusätzlich auf demselben ACPI-Gerät und beantwortet die Anfragen so:
- 0xC35140D4 mit `0xC0000010`, wie der Spendertreiber;
- den Teardown-IOCTL 0xC35140D8 mit SUCCESS;
- SCM-Syscalls (0x00568004) mit NOT_SUPPORTED. Das ist ein sauberer Fehler und kein Bugcheck.

Zwei Alternativen wurden verworfen. Binärpatches, die das Warten überspringen, hätten an mehreren Verbrauchern ohne NULL-Prüfung zu Bugchecks geführt. Die Installation des echten SCM-Stacks hätte den gesamten TrustZone-Stack mitgezogen.

**Ergebnis.** Das Review bestätigte den Mechanismus Byte für Byte und ergänzte zwei fehlende, aber nicht blockierende Aufrufstellen. Die Polarität von `DisableTzMDSSRestore` stufte es zum Blocker hoch, weil die Annahme aus einer anderen Analyse übernommen war. Am Gerät startet der Grafiktreiber inzwischen mit diesen Interfaces.

### 4. Power- und Clock-Sequenz für Adreno 512 und GPU-SMMU

**Ausgangslage.** Unter Windows gibt es keinen PEP und keinen RPM-Client. Der Spendertreiber programmiert GPUCC selbst nicht, das wurde per Suche im Binary bestätigt. Ein früherer Helfer im SD-Karten-Treiber des Projekts schaltete die GPU bereits auf XO mit 19,2 MHz ein. Ihm fehlten jedoch mehrere Schritte.

**Untersuchung.** Die Einschaltreihenfolge wurde aus dem Xiaomi-Kernel (gdsc-regulator, clk-branch, clk-rcg2, gfx_ldo, kgsl_pwrctrl) und aus Mainline `gpucc-sdm660` / `gdsc` rekonstruiert. Für jeden Schritt wurde markiert, ob eine falsche Reihenfolge den Bus aufhängen würde. Dabei fielen Abweichungen auf:
- Es fehlten der Takt `gcc_gpu_bimc_gfx` (0x00171010), ohne den kein DMA zum DDR möglich ist, sowie `gpucc_cxo` und `ROOT_EN` des gfx3d-RCG vor dem Einschalten von GX.
- Das bisher gesetzte „Bit 14“ im GDSCR ist nicht RETAIN_MEM, sondern Teil des Felds CLK_DIS_WAIT.
- Bei RETAIN_MEM und RETAIN_PERIPH unterscheiden sich Mainline und MiCode.

**Lösung.** Ein eigenständiges Modul `LavGpuPowerOn()` mit nur vier Kernel-Importen. Es arbeitet in dieser Reihenfolge:
1. GCC-AHB und BIMC einschalten;
2. `gpucc_cxo` und CX-GDSC einschalten;
3. ROOT_EN setzen;
4. BHS-Zustand des GFX-LDO prüfen;
5. GX-GDSC einschalten (BCR, AON-Reset, Clamp lösen);
6. rbbmtimer und rbcpr einschalten;
7. `gpu_bimc_gfx` einschalten;
8. gfx3d-CBCR mit beiden RETAIN-Bits setzen, wie im Xiaomi-Kernel.

Die Funktion ist idempotent und soll vor jedem LOAD aufgerufen werden. Dazu gibt es `LavGpuSetFixedClock()` mit dem „Ping-Pong“-Verfahren aus `clk_gfx3d_src`: Neu programmiert wird immer nur die gerade nicht verwendete GPU-PLL, und der RCG wird erst umgeschaltet, wenn beide Quellen laufen.

**Ergebnis.** Das Modul kompiliert und linkt ohne Warnungen. Am Gerät bestätigt sind der XO-Betrieb (GPU-ID-Register 0x02372482 lesbar) und, laut Frequenzzähler im Debug-Mux von GCC, 266,0 MHz aus GPU_PLL0 mit 532 MHz. Der Zustand des GFX-LDO wurde ausgelesen (PWR_SRC_SEL = BHS). Die übrigen Ziele, 370 MHz und der Dauerbetrieb unter Last, sind ungetestet.

### 5. Taktfrequenz und Spannung ohne RPM: Corner- und CPR-Analyse

**Ausgangslage.** Die Frage war, wie hoch die GPU ohne RPM-Client getaktet werden darf. Eine frühere Schätzung von „≤ 370 MHz“ hatte keine Quelle.

**Untersuchung.**
- Gemessene Werte: Speed-Bin 135 aus QFPROM (Feld [28:21] = 0x87), damit maximal 647 MHz.
- Die Regulator-Topologie aus den Device Trees zeigt: Einen eigenen GFX-Regler gibt es nicht. GX hängt über den BHS-Schalter direkt an VDD_CX (PM660L S3+S4), und CX wird vom RPM verwaltet.
- Gemessen über SPMI (nur gelesen): CX 792 mV, MX 872 mV.
- Aus dem CPR4-Treiber wurden die Open-Loop-Referenzen je Corner (585/645/725/790/870/925 mV), die Fuse-Formel (5 Bit, Vorzeichen-Betrag, 10-mV-Schritte) und die Fuse-Adressen abgeleitet.
- Die PLL-Werte wurden mit derselben Arithmetik wie `alpha_pll_round_rate` berechnet und dreifach abgeglichen. 266 MHz stimmt mit der eigenen Messung überein, 370 MHz mit Mainline, und 588 MHz Bit für Bit mit dem, was der Bootloader in GPU_PLL0 hinterlassen hat.

**Lösung bzw. Bewertung.**
- 370 MHz (Corner SVS, Obergrenze 725 mV) ist mit 67 mV Reserve für jeden Chip zulässig.
- 465 MHz hat im ungünstigsten Fall nur 2 mV Reserve und hängt deshalb von den CPR-Fuses dieses Exemplars ab.
- 647 MHz ist ohne RPM-Stimme rechnerisch ausgeschlossen.
- Direktes Schreiben in den PMIC wurde bewusst ausgeschlossen: Die Peripherie gehört dem RPM, und CX versorgt den ganzen SoC.

**Ergebnis.** Die Analyse ersetzt die bisherige Schätzung durch eine begründete Grenze. Ein Hinweis aus Mainline stützt sie: Dort sind alle OPPs über 266 MHz auskommentiert, weil die Plattform ohne Regelung des GPU-Reglers unter Last hängen blieb. Die Fuse-Werte und das Verhalten von CX unter Last sind noch nicht ausgelesen.

### 6. Abgleich mit Linux (msm/freedreno und KGSL) für Adreno 512

**Untersuchung.** Für den A512 wurden Mainline `a5xx_gpu.c` und der Katalog systematisch mit dem Xiaomi-KGSL (`adreno_a5xx.c`, `adreno-gpulist.h`) verglichen. Dabei wurde jede chipabhängige Bedingung aufgelistet, ebenso alle Register, die beim Start geschrieben werden. Die HWCG-Tabelle mit 56 Einträgen wurde per Skript zwischen beiden Treibern verglichen. Sie ist identisch und hat nur zwei statt vier SP/TP/RB/CCU-Sätze.

**Ergebnis.** Für den A512 gilt:
- kein GPMU und manuelle RBBM-Taktsteuerung;
- `PC_DBG_ECO_CNTL = 0x200<<11 | 0x200<<22`;
- CP-Schwellwerte `0x40/0x400/0x80000060/0x40201B16`;
- `highest-bank-bit = 14`;
- die Quirks LMLOADKILL und DP2-Clock-Gating.

Beim Zap-Resume unterscheiden sich die Treiber. Mainline ruft für den A512 beim Wiedereinschalten `SET_REMOTE_STATE` auf. KGSL überspringt den Aufruf wegen `CPZ_RETENTION`. Diese Abweichung ist der Grund, warum LavPil zwischen den Policies „Retain“ und „Resume“ umschaltbar ist. Im Betrieb wird „Retain“ verwendet.

---

## Direct3D-User-Mode-Treiber: D3D9, D3D11 und D3D12 auf dem Adreno 512

Als Grafiktreiber dient der Qualcomm-Grafiktreiber für MSM8998 (Snapdragon 835) aus einem Windows-on-ARM-Gerät. Er besteht aus einem Kernel-Treiber (KMD) und sechs User-Mode-Treibern (UMD): D3D11 und D3D12, jeweils als ARM64-, x86- und CHPE-Variante (eine x86-PE-Datei mit ARM64-Code für 32-Bit-Prozesse). Einen eigenen D3D9-UMD gibt es nicht. D3D9 läuft über Microsofts D3D9On12-Schicht auf dem D3D12-UMD. Der Adreno 512 (SDM660, Chip-ID 0x00400200) wird als reiner Render-Adapter ohne eigene Anzeige betrieben. Dieser Abschnitt beschreibt, wie die UMDs zum Laufen gebracht wurden. Die Analyse erfolgte statisch am PC, die Gerätetests führte der Projektleiter selbst durch. Jede Aussage wurde in den Berichten als *bewiesen* (aus Bytes oder Befehlen gelesen), *gefolgert* oder *offen* eingestuft. Unabhängige Reviews haben die Kernaussagen nachgerechnet.

### 1. Testmethodik: pixelgenauer Vergleich mit Kontrolladapter

**Ausgangslage.** Ein Treiber, der „etwas zeichnet“, ist noch kein korrekter Treiber. Für die Fehlersuche wurden reproduzierbare, maschinenlesbare Prüfungen gebraucht, die auch ohne Display am Gerät funktionieren.

**Vorgehen.** Für jede API entstand ein eigenes Testprogramm: D3D11, D3D12 und ein D3D9-Fenstertest. Die Programme kommen ohne C-Laufzeitbibliothek und ohne SDK-Header aus. Strukturlayouts und vtable-Slots wurden aus den offiziellen Headern übernommen, und jedes Programm gibt es als ARM64- und als x86-Build. Jeder Testfall rendert in ein Render Target und kopiert es in eine Staging- bzw. READBACK-Ressource. Danach wird **jedes Pixel** gegen ein analytisch berechnetes Sollbild verglichen, mit einer Toleranz von ±1 pro Kanal. Die Testmatrix umfasst die Formate R8G8B8A8, B8G8R8A8 und B8G8R8X8, Größen von 64×64 bis 800×800 und die Fälle „nur Clear“, „Volltonfarbe“, „Positionsgradient“ und „halber Scissor“. Als Kontrolle läuft dieselbe Matrix auf dem **Microsoft Basic Render Driver** (Software-Rasterizer WARP). Besteht WARP, ist das Testprogramm selbst korrekt, und jede Abweichung auf dem Adreno geht auf den Treiber zurück. Ausgegeben werden fehlerhafte Pixel, fehlerhafte **16×4-Blöcke** (256 Byte bei 32 bpp) und eine Blockkarte.

Ergänzend kamen statische Werkzeuge zum Einsatz: Disassemblierung mit llvm-objdump, Prüfung neuer Befehlskodierungen mit llvm-mc und öffentliche Microsoft-Symbole für die Windows-Laufzeit. Dazu kamen Kernel-Debugger-Traces der DDI-Aufrufe (nur lesend) und ein Emulator-Harness. Dieses Harness lädt den unveränderten ARM64-UMD unter `qemu-aarch64` in einen Linux-Prozess, ersetzt alle Importe und Laufzeit-Callbacks durch protokollierende Stubs und ruft die Treiber-Einsprungpunkte mit dem am Gerät mitgeschnittenen 0x730-Byte-Adapterdatenblock auf.

Für jeden Byte-Patch wurden geprüft: die alten Bytes in der Paketdatei, die neue Kodierung mit llvm-mc, keine Relokationseinträge im geänderten Bereich und keine Sprungziele in das geänderte Wort. Geänderte Binärdateien verlieren ihre Authenticode-Signatur und müssen neu signiert werden.

### 2. Adapter öffnen: DXGI_ERROR_UNSUPPORTED (D3D11) und E_INVALIDARG (D3D12)

**Problem.** `D3D11CreateDevice` lieferte auf dem Adreno **0x887A0004 (DXGI_ERROR_UNSUPPORTED)**. Der Kernel-Trace zeigte, dass der UMD die 0x730 Byte großen treiberprivaten Adapterdaten abfragte (`QueryAdapterInfo`, Typ UMDRIVERPRIVATE, Status SUCCESS) und danach ohne weiteren Aufruf aufgab.

**Untersuchung.** Der Öffnungspfad `OpenAdapter10_2` wurde Befehl für Befehl verfolgt. Die erste fehlschlagende Prüfung liest das Dword **private+0x9c**, den Knotentyp der Video-Engine (Venus), und erwartet den Wert 1. Ist er nicht 1, legt der UMD das Video-Schnittstellenobjekt nicht an, ein Pflichtzeiger bleibt NULL, und die Funktion gibt intern **0x8007000E (E_OUTOFMEMORY)** zurück. Die D3D11-Laufzeit meldet das an die Anwendung als 0x887A0004. Die Ursache lag im KMD: Er schreibt +0x9c nur, wenn der vierte Engine-Slot (VIDEO) vorhanden ist. Auf dieser Portierung wird die Video-Engine nicht initialisiert, daher bleibt der zuvor mit `memset` genullte Wert 0. Keiner der bestehenden KMD-Patches betraf diese Stelle.

**Lösung.** Zwei KMD-Befehle wurden umgestellt. Ein redundanter Null-Store (der Puffer war bereits genullt) wurde durch das vorgezogene `mov w22,#1` ersetzt, und an dessen ursprünglicher Stelle steht jetzt `str w22,[x21,#0x9c]`. Damit meldet der KMD private+0x9c = 1, wie ein echtes MSM8998 mit Video-Engine. Der Patch wirkt auf alle sechs UMDs, da sie dasselbe Feld lesen.

**Folgeproblem D3D12.** Danach lieferte `D3D12CreateDevice` **0x80070057 (E_INVALIDARG)**. Im Trace folgte auf `D3DKMTCreateDevice` kein weiterer Aufruf. Im Emulator lief `pfnCreateDevice` erfolgreich durch, solange alle Kernel-Callbacks Erfolg meldeten. Ließ man nur den `Allocate`-Callback scheitern, entstand genau das Bild aus dem Trace. Die Ursache: `DxgkDdiCreateAllocation` im KMD wollte für die erste interne Pufferallokation eine **Display-Adresse** aus dem Pool des MMU-Kontexts `MdpNonSecurePT` vergeben. Diesen Pool gibt es auf dem Render-only-Port nicht (Zeiger NULL), also kam **0xC000000D (STATUS_INVALID_PARAMETER)** zurück, das die Laufzeit auf 0x80070057 abbildet. D3D11 war nicht betroffen, weil der D3D11-UMD in den Allokationsdaten das Bit „keine Display-Abbildung“ (+0xd0 Bit 0) setzt. Der D3D12-UMD tut das nie.

**Lösung und Ergebnis.** Ein einziger KMD-Befehl, die bedingte Verzweigung `tbz w9,#0,…`, wurde durch `nop` ersetzt. Seither nehmen solche Allokationen denselben Pfad wie unter D3D11. Am Gerät liefern seitdem `D3D11CreateDevice` (Feature Level 11_0) und `D3D12CreateDevice` (FL 11_0) S_OK, und die D3D11-Pixeltests laufen fehlerfrei durch, auch in lineare Render Targets.

### 3. D3D12-Bildfehler: die Hälfte aller 16×4-Blöcke falsch, RB_CCU_CNTL

**Problem.** Jeder Draw über den D3D12-UMD verlor **genau die Hälfte** der überdeckten 16×4-Blöcke: 512/1024 bei 256×256, 4992/10000 bei 800×800 und 2440/10000 mit halbem Scissor. Ein fehlerhafter Block war in allen 64 Pixeln falsch, und sein Inhalt hing nicht vom Shader ab. Reine Clears waren exakt. Alle drei Farbformate waren gleich betroffen, ob gekachelt oder linear. Der D3D11-UMD renderte dieselben Szenen pixelgenau. Damit schieden Speicherlayout, Kachelung und Present-Pfad als Ursache aus. Der Fehler lag darin, wie der D3D12-UMD den Grafikprozessor für Draws programmiert.

**Untersuchung.** Die Registerprogrammierung beider UMDs wurde statisch verglichen. Die Registernamen stammen aus der Linux-Registerbeschreibung für A5xx. Die Linux-Treibertabellen zeigen, dass der A512 **zwei RB/CCU-Paare** hat (Render-Backend und Color Cache Unit), der A506 dagegen eines. Der deutlichste Unterschied zwischen den beiden UMDs betraf das Register **RB_CCU_CNTL (0xcc7)**:

```
RB_CCU_CNTL = (S[0x6d4]&3)<<19 | (S[0x6d8]&3)<<6 | (S[0x6dc]&0x7ff)<<8 | S[0x6e0]<<21   ; D3D12, Default 0x00000100
```

D3D12 schreibt aus vier Einstellungsfeldern einen chipunabhängigen Wert **0x00000100**, und zwar nur im Context-Restore-Block. Der D3D11-UMD schreibt beim Kontext-Init für die Chip-ID 0x00400200 den chipspezifischen Wert **0x08000000**. Bemerkenswert: Der D3D12-UMD berechnet sogar eine A512-spezifische CCU-Reservierung (32 KB pro CCU), gibt das Ergebnis aber nie aus. Kein Code liest diese Felder. Als weitere Kandidaten wurden PC_MODE_CNTL und RB_DBG_ECO_CNTL dokumentiert. Das Review der Blockkarten ergab ein Zählgesetz, das 34 von 36 Messfällen exakt reproduziert:

bad = 128·⌊N/256⌋ + max(0, (N mod 256) − 128), wobei N die Zahl der Blöcke im gezeichneten Bereich ist.

Die ersten 128 Cache-Zeilen (32 KB) eines Passes sind also immer korrekt. Das spricht für einen Fehler im Color-Cache-Pfad und gegen ein Adress- oder Bildschirmschema (gefolgert). Die naheliegenden Registry-Varianten wurden am Gerät getestet: CCU-Wert 0x08000000 über die Registry, zusätzlich PC_MODE_CNTL sowie die Workaround-Flags. Sie änderten die Fehlerzahlen **nicht**. Der Grund dafür ist nicht abschließend geklärt.

**Lösung.** Ein **einzelner Befehl** im ARM64-D3D12-UMD: Die letzte Verknüpfung der Formel, `orr w10,w9,w10,lsl #21`, wurde durch `mov w10,#0x8000000` ersetzt. RB_CCU_CNTL erhält damit den A512-Wert des D3D11-UMD. Nach der abgeleiteten Feldbedeutung liegt der Color Cache dann bei GMEM-Offset 64 KB (gefolgert). In der CHPE-Variante ist der Code identisch und der Patch gleich. In der x86-Variante wurden zwei benachbarte Befehle (`shl eax,0x15; or eax,ecx`, 5 Byte) durch ein 5-Byte-`mov eax,0x8000000` ersetzt. Es gibt jeweils nur eine Stelle, an der der Wert zusammengesetzt wird.

**Ergebnis.** Am Gerät: **0 fehlerhafte Blöcke** in allen Größen (64 bis 800) und allen drei Formaten, ARM64 wie x86. Auch der D3D9-Fenstertest zeigt danach ein sauberes Bild. Warum gerade dieser Wert den Fehler behebt, ist nur gefolgert und nicht auf Hardwareebene bewiesen.

### 4. Gestörtes D3D9-Fenster: Fehlerstatistik statt Vermutung

**Problem.** Das D3D9-Testfenster (ein Dreieck mit Farbverlauf) erschien im Desktop von Rauschblöcken durchsetzt. Die erste Hypothese lautete: Eine gekachelte Oberfläche wird beim Present als linear gelesen.

**Untersuchung.** Zuerst wurde der Present-Pfad verfolgt, mit öffentlichen Symbolen von `d3d9.dll`, `dxgi.dll` und `dxgkrnl.sys`. Weil der Adreno keine Anzeige hat, legt D3D9 die Zieloberfläche auf dem Anzeigegerät (WARP) an und öffnet sie auf dem Adreno. Der Adreno kopiert das Bild hinein (`CrossAdapterCopyToChildDevice`). Der Kernel lässt den Adreno-KMD diese Oberfläche als Cross-Adapter-Ressource beschreiben, also linear mit auf 128 Byte ausgerichtetem Pitch. Dieser Zweig im KMD war korrekt implementiert. Eine Spektralanalyse des Screenshots ergab Perioden von exakt **16×4 Back-Buffer-Pixeln**, mit allen Inhalten an der richtigen Stelle. Eine falsch interpretierte Kachelung hätte dagegen Streifen von 64×1 Pixeln erzeugt. Die wörtliche Hypothese war damit widerlegt. Die nächste Vermutung, ein UBWC-Kompressionsfehler, verwarf das Review: Der D3D12-UMD kachelt BGRA-Formate nie, der Back Buffer ist also linear.

Den Ausschlag gab eine **statistische Auswertung** eines rohen 800×600-Back-Buffer-Dumps. Er wurde in 7500 Blöcke zu 16×4 Pixeln zerlegt und gegen das baryzentrisch berechnete Sollbild klassifiziert:

- Im Inneren des Dreiecks waren 1333 von 2698 Blöcken falsch (**49,41 %**), außerhalb des Dreiecks 0.
- Fehlerhafte Blöcke waren vollständig falsch: 1331 Blöcke mit 64 falschen Pixeln, 2 mit 63, kein einziges korrektes Pixel.
- Es gab keine Abhängigkeit von der Lage im 64×16-Makrotile (χ²-Tests, p ≈ 0,70 / 0,75 / 0,97).
- Keine von 224 getesteten Transformationen des Sollinhalts erklärte das Rauschen: Kanalvertauschung, XOR, Zeilenreihenfolge, Verschiebung, Spiegelung. Die beste Übereinstimmung lag bei 0,01 %.
- Der Inhalt ist kein Zufallsrauschen. Die Entropie liegt bei 4,76 Bit pro 256-Byte-Block (Zufall: 7,17), das X-Byte ist immer 0x00, und jede 16-Pixel-Zeile besteht aus zwei fast identischen 8-Pixel-Hälften (im Mittel 2,64 von 256 Bit verschieden).

Folgerung: kein Layout- oder Kachelungsfehler. Ganze Blöcke enthalten Nicht-Bilddaten, mit rund 50 % genau die Signatur des D3D12-Draw-Fehlers aus Abschnitt 3. Das passt dazu, dass D3D9 über D3D9On12 auf dem D3D12-UMD läuft.

**Lösung und Ergebnis.** Ein eigener Present-Fix war nicht nötig. Der RB_CCU_CNTL-Patch aus Abschnitt 3 beseitigte auch das Rauschen im D3D9-Fenster. Die zunächst vorbereiteten Registry-Einstellungen für lineare Oberflächen ohne UBWC wurden damit für D3D9 hinfällig. Ob sie gegen das Rauschen in XAML-Text (D3D11-Pfad) helfen, ist in den Berichten nicht belegt.

### 5. 32-Bit-D3D12: 0x887A0020 und das Fehlerjournal der Laufzeit

**Problem.** In x86-Prozessen lieferte `D3D12CreateDevice` auf dem Adreno **0x887A0020 (DXGI_ERROR_DRIVER_INTERNAL_ERROR)**, während ARM64-Prozesse funktionierten. Der Microsoft-Adapter funktionierte im selben Prozess.

**Untersuchung.** Die x86- und CHPE-UMDs enthalten weder die Konstante 0x887A0020 noch Fehlercodes, die darauf abgebildet werden. Der Code entsteht also in der 32-Bit-D3D12-Laufzeit selbst (`D3D12Core.dll` aus SysWOW64, analysiert mit öffentlichen Symbolen). Ein Fehlschlag beim Laden des UMD oder in `OpenAdapter12` hätte 0x887A0004 ergeben. Damit blieben zwei Herkünfte übrig: rund 59 Fähigkeitsprüfungen in `CDevice::LLOCompleteLayerConstruction` sowie die Übersetzung von Kernel-Statuscodes. Die Hypothese, der Kernel lehne 32-Bit-Strukturen mit STATUS_INVALID_PARAMETER ab, ließ sich ausschließen, denn dieser Status hätte 0x80070057 ergeben.

Entscheidend war ein Detail der Laufzeit. Vor jedem Abbruch schreibt sie einen Klartext in ein **internes Ringpuffer-Journal** (64 Einträge zu 0x60 Byte: HRESULT, Thread-ID, Tick-Zähler, drei Rücksprungadressen, 64 Zeichen Text). An `OutputDebugString` geht dieser Text nur bei gesetztem Flag, und auf diesem Pfad ist es nicht gesetzt. Ein Debug-Viewer zeigt daher nichts, die Meldung steht **nur im Prozessspeicher**. Deshalb wurde das Testprogramm erweitert: Nach dem fehlgeschlagenen Aufruf liest es das Journal direkt aus dem Speicher von `D3D12Core.dll` (Modulbasis plus RVA). Vorher prüft es über TimeDateStamp und SizeOfImage, ob die geladene Datei der analysierten entspricht.

**Befund.** Das Journal enthielt einen Eintrag: *„Driver set D3D12DDICAPS_MEMORY_ARCHITECTURE::IOCoherent FALSE on an x86 or amd64 system …“*. Über die Rücksprungadressen ließ er sich `CDevice::CacheHeapCaps` zuordnen:

```
call VersionedGetMemoryArchitectureCaps   ; +0 UMA, +4 IOCoherent, +8 CacheCoherentUMA
cmp  dword [ebp-0x34], 0                  ; IOCoherent
jne  ok
push <"...IOCoherent FALSE on an x86 or amd64 system...">
push 0x887a0020
call ReportDriverError                    ; anschließend ThrowFailure
```

Diese Prüfung gibt es nur in x86/amd64-Builds der Laufzeit: Die ARM64-Laufzeit enthält den Meldungstext nicht. Der UMD meldet IOCoherent aus einem Adapterfeld, das nirgends beschrieben wird und daher 0 ist.

**Lösung.** In der x86-Variante wurde an beiden Stellen, an denen das Feld gelesen wird, `mov eax,[eax+0x948]` durch `mov eax,1; nop` ersetzt (entsprechend für `ecx`). In der CHPE-Variante wurde zweimal `ldr w10,[…,#0x948]` durch `mov w10,#1` ersetzt. Beide Dateien wurden gepatcht, weil nicht festgestellt werden konnte, welche ein x86-Prozess tatsächlich lädt. Die CHPE-Datei wird unter dem x86-Namen installiert.

**Ergebnis.** Am Gerät liefert `D3D12CreateDevice` im x86-Prozess S_OK. Die komplette Pixelmatrix läuft mit 0 fehlerhaften Blöcken durch, zusammen mit dem RB_CCU_CNTL-Patch. Ein Restrisiko bleibt dokumentiert: Mit IOCoherent = TRUE leert die Laufzeit den CPU-Cache nicht mehr selbst. Sollte die GPU nicht cache-kohärent auf READBACK-Speicher schreiben, könnte die CPU veraltete Daten lesen. Im Pixeltest, der über einen READBACK-Puffer liest, trat das nicht auf. Eine gezielte Kohärenzprüfung steht aber aus.

---

## Display: Qualcomm-Treiber als vollständiger Anzeigetreiber (laufende Arbeit)

Bisher läuft die Adreno 512 im Modus „render-only“: Direct3D-Anwendungen rechnen auf der GPU, die Bildausgabe übernimmt aber der generische Basic-Display-Treiber auf dem UEFI-Framebuffer. Der Desktop-Compositor (DWM) läuft dadurch auf WARP (Software), und die CPU kopiert jedes Bild. Ziel dieses Arbeitspakets ist, dass der Qualcomm-Grafiktreiber für MSM8998 (Snapdragon 835) aus einem Windows-on-ARM-Gerät auch das Display des SDM660 ansteuert (MDSS/MDP, DSI, Display-SMMU). Stand 30.11.2026: **laufende Arbeit, das Display wird noch nicht vom Qualcomm-Treiber betrieben.** Alle Aussagen unten stammen aus statischer Analyse (Disassemblierung, Abgleich mit den Linux- und Xiaomi-Kernelquellen) und aus Probestarts mit Kernel-Debugger. Die Berichte trennen dabei konsequent zwischen „bewiesen“, „gefolgert“ und „nicht geprüft“. Die zentralen Befunde wurden von einem zweiten, unabhängigen Analysedurchlauf nachgeprüft.

### MDSS- und DSI-Kompatibilität: ein ruhender 14-nm-Pfad im MSM8998-Treiber

**Ziel.** Klären, ob die Display-Hardware des SDM660 für den MSM8998-Treiber überhaupt ansprechbar ist und welche Unterschiede gepatcht werden müssen.

**Untersuchung.** Der MDSS-Block liegt bei beiden SoCs an derselben Basisadresse, und CTL, Layer Mixer und Pingpong haben dieselben Offsets. Unterschiede gibt es bei der MDP-Revision (SDM660: 3.2, am Gerät ausgelesen; MSM8998: 3.0) und bei der Zahl der Source-Pipes (2 VIG statt 4, 3 DMA statt 4, kein HDMI). Der Treiber akzeptiert nur Revision 3.0. Die unabhängige Nachprüfung fand genau zwei Stellen, an denen die Version dekodiert wird, und beide werden gepatcht. Gegen fehlende Pipes werden MPO und Multiplane-Overlays abgeschaltet.

Der wichtigste Fund betrifft den DSI-PHY. Der SDM660 verwendet einen 14-nm-PHY, der MSM8998 einen 10-nm-PHY. Eine frühere Analyse ging davon aus, dass der Treiber keinen 14-nm-Code enthält. Die Disassemblierung zeigt jedoch: Die PHY/PLL-Operationen werden zur Laufzeit anhand des DSI-Versionsregisters aus zwei Tabellen gewählt (vereinfachte Rekonstruktion):

```
ver = DSI0_HW_VERSION;                       // Register an Offset 0
if ((ver >> 28) == 1 && (ver & 0x0FFF0000) == 0x00040000)
    phy_ops = table_A;   // DSI 6G v1.4 (MSM8996) -> 14-nm-PHY/PLL
else if ((ver >> 28) == 2)
    phy_ops = table_B;   // DSI 6G v2.x (MSM8998) -> 10-nm-PHY/PLL
// SDM660 meldet v2.1 (0x20010000) und landet in table_B
```

Dass Tabelle A eine vollständige 14-nm-Implementierung aus dem MSM8996-Zweig ist, wurde Register für Register mit dem 14-nm-PHY-Treiber des Linux-Kernels (msm DRM) abgeglichen. Lane-Initialisierung und PLL-Programmierung (DEC_START, DIV_FRAC_START, PLLLOCK_CMP, SSC usw.) stimmen in Reihenfolge und Werten überein. Allein reicht das Umschalten aber nicht: Die Adresskarte der PHY-Blöcke ist für das 10-nm-Layout fest kodiert. Auf dem SDM660 würden die Lane-Register um 0x100 verschoben beschrieben, und die Clock-Lane-Schreibzugriffe würden im PLL-Block landen. Die Korrektur besteht aus sechs geänderten Immediate-Offsets in der Adresskarte und zwei NOPs in der Tabellenwahl. Diese acht Patches sind nur gemeinsam gültig.

**Stand / nächste Schritte.** Die Patches sind erzeugt und byteweise geprüft. Alte Bytes wurden gegen Datei und Disassembly geprüft, neue Bytes mit llvm-mc assembliert und rückdekodiert. In den geänderten Bereichen gibt es keine Relocations und keine Sprünge von außen. Die Nachprüfung ergab außerdem eine Korrektur: Es gibt keinen belegten Startpfad, der die vom Bootloader konfigurierte DSI-Strecke unangetastet lässt. Deshalb sind die 14-nm-Patches schon ab dem ersten Probestart nötig. Zusätzlich wurde das Öffnen des DSI-Controllers per Patch auf „ohne Hardwarezugriff“ gestellt, und die PHY/PLL-Operationen melden ohne Registerzugriff Erfolg. So bleibt die Bootloader-Konfiguration (Continuous Splash) erhalten. Der Preis: Das Display kann vorerst nicht aus- und wieder eingeschaltet werden. Ob der 14-nm-Pfad mit dem DSI-Host v2 tatsächlich funktioniert, ist nicht geprüft.

### Display-SMMU und Übernahme des Bootloader-Bildes

**Ziel.** Der MDP liest den Bildspeicher über eine eigene SMMU (MMSS-SMMU), nicht über die bereits laufende GPU-SMMU. Diese SMMU muss für den Treiber verfügbar sein, ohne dass das sichtbare Bild beim Einschalten der Adressübersetzung verloren geht.

**Untersuchung.** Die Analyse des Treibers zeigte, dass Display-Allokationen aus einem eigenen Adresspool (`MdpNonSecurePT`) kommen. Der MDP bekommt also IO-virtuelle Adressen, keine physischen. Außerdem ist eine Continuous-Splash-Unterstützung eingebaut: Noch bevor der Treiber die Übersetzung im Kontext der Display-SMMU einschaltet, mappt er den Framebuffer des Bootloaders identisch (VA = PA). Der MDP liest danach dieselbe Adresse weiter, jetzt aber über die Seitentabelle. Das Verfahren entspricht dem des Linux-MDSS-Treibers. Drei Varianten wurden verglichen:

- (a) eine zweite Instanz des vorhandenen Qualcomm-SMMU-Treibers für die MMSS-SMMU;
- (b) Übersetzung aus und physische Adressen, was sehr viele Patches und physisch zusammenhängende Primärflächen erfordert hätte;
- (c) „virtuelles Scanout“ per GPU-Kopie in den UEFI-Framebuffer.

Gewählt wurde (a). Die bereits für die GPU-SMMU erstellten Binärpatches des SMMU-Treibers wirken global, für die zweite Instanz genügen Registry-Parameter. Der ACPI-Knoten erhielt Speicherbereich und Interrupts gemäß Device Tree. Die Folgen der Initialisierung wurden Schritt für Schritt gegen die live ausgelesenen SMMU-Register vorhergesagt: Der Stream-Eintrag des MDP wird wiederverwendet, und SCTLR bleibt bis zur Anforderung durch den Grafiktreiber unverändert.

**Stand / nächste Schritte.** Im zweiten Probestart wurde der Pool angelegt, und die Übersetzung im Kontext 0 wurde ohne Fault eingeschaltet (das Fault-Status-Register zeigte nur das Format-Feld). Nicht geprüft ist, ob das Mapping der eigentlichen Primärfläche funktioniert, sobald der Treiber eigene Bilder ausgibt. Variante (c) bleibt als Ausweichpfad.

### Probestart 1: Windows lehnt die interne Anzeige ab

**Ziel.** Erste Probe mit dem gepatchten Treiber (34 Patches, testsigniert), einer ACPI-Variante mit Display-Ressourcen und einem separaten, nur in den RAM geladenen UEFI-Image, in dem Basic Display deaktiviert ist.

**Untersuchung.** Die ACPI-Variante wird von einem Generator nur hinter einem Flag erzeugt; ohne Flag ist die Ausgabe nachweislich byteidentisch mit der bisherigen (Hash-Vergleich). Die Panel-Beschreibung (XML im ACPI-Objekt `_ROM`) enthält Timings des Tianma NT36672A aus den Xiaomi-Kernelquellen. Diese Werte wurden gegen die Live-Register geprüft: Die Zeilenperiode von 1292 Takten und die Bildperiode von 2361 × 1292 stimmen überein. Bewusst fehlt jede Initialisierungssequenz für das Panel, weil das verbaute Panelmodell nicht sicher bestimmt ist.

Der Adapter startete nicht. `dxgkrnl` brach mit `STATUS_NOT_SUPPORTED` (0xC00000BB) ab. Die Analyse von `dxgkrnl` mit den öffentlichen Symbolen zeigte die Regel: Ein Kind-Gerät vom Typ „internes Panel“ wird nur akzeptiert, wenn der Adapter das POST-Gerät ist (alternativ: Basic Display, SoftGPU oder WDDM-Version unter 1.3). POST-Gerät wird ein ACPI-Adapter, wenn seine Boot-Ressourcen den Framebuffer enthalten oder die automatische ACPI-Erkennung aktiv ist. Genau diese Erkennung war zuvor für den render-only-Betrieb per Registry abgeschaltet worden (`DisableAutoAcpiPostDeivce`, Schreibweise wie im System). Der schwarze Bildschirm nach der Probe wurde zunächst auf DCS-Befehle des Treibers an das Panel zurückgeführt. Diese Vermutung wurde im zweiten Probestart widerlegt.

**Stand / nächste Schritte.** Für den nächsten Start setzt ein Debugger-Breakpoint das POST-Flag, ohne den Treiber neu zu bauen. Für Starts ohne Debugger wurde der Framebuffer-Bereich zusätzlich in die Ressourcen des GPU-Knotens aufgenommen. Die globale Registry-Einstellung blieb unverändert, damit normale Starts nicht beeinflusst werden.

### Probestart 2: Adreno als primärer Anzeigeadapter, Mode-Set in Arbeit

**Ziel.** Den Adapter über die POST-Hürde bringen und den ersten Mode-Set erreichen.

**Untersuchung.** Windows akzeptierte den Adreno-Adapter als primären Anzeigeadapter und das Panel als internen Monitor. Der aus dem XML erzeugte EDID-Block wurde geparst und übernommen. Ein gemeldeter Fehler stammt nur aus einer optionalen Prüfung des Monitor-Verwendungszwecks und ist nicht fatal. Danach scheiterte die DMM-Initialisierung: `DxgkDdiRecommendFunctionalVidPn` des Qualcomm-Treibers liefert `STATUS_UNSUCCESSFUL` (0xC0000001). Die Funktion baut das VidPN in 15 Schritten über Callbacks von `dxgkrnl` auf, und jeder Schritt hat einen eigenen Fehlercode im internen Log des Treibers. Ausgeschlossen sind:

- „keine Modi“, denn das ergäbe einen anderen Status (0xC01E0323);
- die beiden Fehlerstellen in `dxgkrnl`, die diesen Status selbst erzeugen, denn sie hätten einen Fehler-Logeintrag hinterlassen.

Offen bleiben ein Callback-Fehler, den `dxgkrnl` nur als Warnung protokolliert, oder eine erneute Abfrage der Panel-Informationen in der Hardware-Abstraktion. Zwei weitere Befunde: Die DSI-Register waren nach beiden Proben identisch, stammen also vom Bootloader, und der Treiber hat keine Befehle an das Panel gesendet. Der schwarze Bildschirm erklärt sich dadurch, dass der MDP nur noch die Randfarbe ausgibt: Der Treiber hat die Bootloader-Ebene entfernt und wartet auf den Mode-Set. Panel und Hintergrundbeleuchtung bleiben aktiv.

**Stand / nächste Schritte.** Probestart 3 ist vorbereitet. Treiber und UEFI-Image bleiben unverändert, neu ist nur ein Satz von 28 Debugger-Breakpoints. Er soll den fehlschlagenden Schritt benennen und den Fehler testweise durch 0xC01E0323 ersetzen, den `dxgkrnl` toleriert. So werden die folgenden Aufrufe (`CommitVidPn`, `SetVidPnSourceAddress`) erstmals beobachtbar. Bekannte Risiken danach:

- das SMMU-Mapping der Primärfläche;
- deren Speicherformat (Tiling/UBWC, mögliche Mosaikbildung);
- die Rotation, weil der MDP-Rotator abgeschaltet ist;
- die Pipe-Auswahl der für MDP 3.0 ausgelegten Logik.

Ohne Power-Engine-Plugin ist zudem kein echtes Abschalten des Displays möglich.

### Aktueller Stand (30.11.2026)

Inzwischen ist der Mode-Set erreicht: Der Qualcomm-Treiber startet als primärer Anzeigeadapter, Windows übernimmt das Panel, setzt den Modus und sendet bei jedem VSYNC einen Page-Flip. Diese Flips werden aber noch nicht in die Display-Pipeline programmiert, der Bildschirm bleibt daher schwarz. Die Fehlersuche läuft.
