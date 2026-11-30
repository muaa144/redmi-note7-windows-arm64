# Patch-Listen für den Qualcomm-Grafiktreiber

Der Qualcomm-Grafiktreiber für MSM8998 (Snapdragon 835) stammt aus einem Windows-on-ARM-Gerät. Er ist **nicht** Teil
dieses Repositorys. Hier liegen nur die Änderungen daran: pro Eintrag Datei, Offset, alte und neue Bytes sowie die
Begründung (`why`, teils mit dekodierten Befehlen `old_asm`/`new_asm`). Jeder Eintrag wurde vor der Verwendung
disassembliert und geprüft: alte Bytes vorhanden, keine Relocations im geänderten Bereich, keine Sprungziele mitten
im geänderten Wort.

## Erwartete Originaldateien

| Datei | Version | SHA-256 (ungepatcht) |
|---|---|---|
| `qcdxkm8998.sys` | 22.18.1078.0 | `11cc32719b7cad5feecc50a22a2149ce2e3213c617a70f285bf44dd2cc0ba119` |
| `qcdx12arm64um8998.dll` | 22.18.1078.0 | `9b911c4856480f4e3b1584b81f613b36af1bca2e281115671f6e5dfa69c38d5e` |
| `qcdx12x86um8998.dll` | 22.18.1078.0 | `005013cc39074dd675359458ff1f6e21eb6277bd4b1e652599542047cbfaa3f1` |
| `qcdx12chpeum8998.dll` | 22.18.1078.0 | `9b2998c92ce89a6ae29046cbd591ac86c92875ea30399b7f7fe25e7549ad65c5` |
| `qcsmmu8998.sys` | 1.0.1078.0 | `a3cec974b3c2301125575459038ebe7dfce18e15bfc147e128ed8223f0958787` |

## Ordner

| Ordner | Inhalt |
|---|---|
| `angewendet/` | **Der Stand, der am Gerät läuft:** `qcdxkm8998.json` (33 Patches: 9 Basis + 21 Render-only + 2 Adapterdaten + 1 D3D12-Allokation), `qcsmmu8998.json` (3), `qcdx12_umd.json` (7: RB_CCU_CNTL ×3, IOCoherent ×4). Das Feld `quelle` nennt die Arbeitsphase. |
| `display-in-arbeit/` | Patches für den laufenden Versuch, den Treiber auch als Anzeigetreiber zu nutzen (nur in Probestarts verwendet, noch kein Ergebnis). |
| `historie/` | Arbeitsstände in der Reihenfolge der Untersuchung, unverändert. Darin auch verworfene Ansätze: `kmdpatch_optional` (Kandidaten, nie verwendet), `work5/linear` (widerlegte Hypothese), `work6/draw/patches_ccu.json` (ersetzt durch `patches_umd.json`). |

## Anwenden

```
python3 -I apply_patches.py <Ordner mit den Originaldateien> angewendet/qcdxkm8998.json angewendet/qcdx12_umd.json --dry-run
python3 -I apply_patches.py <Ordner mit den Originaldateien> angewendet/qcdxkm8998.json angewendet/qcdx12_umd.json
```

Das Skript prüft vor dem Schreiben an jedem Offset die erwarteten alten Bytes und schreibt bei der kleinsten Abweichung
nichts. Die Ausgabe landet in einem eigenen Ordner, die Originale bleiben unverändert. Danach müssen die Dateien neu
(test)signiert werden (siehe `drivers/build/sign.sh`).
