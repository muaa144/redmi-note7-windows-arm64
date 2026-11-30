#!/usr/bin/env python3
"""
apply_patches.py - wendet die Patch-Listen (patches*.json) auf eine lokale Kopie des
Qualcomm-Grafiktreibers an. Die Originaldateien sind NICHT Teil dieses Repositorys.

  python3 -I apply_patches.py <Treiberordner> <patches.json> [<patches.json> ...] [--out <Zielordner>] [--dry-run]

Jeder Eintrag hat die Form
  {"id": ..., "file": "qcdxkm8998.sys", "offset": "0x...", "old": "<hex>", "new": "<hex>", "why": ...}

Vorgehen:
  * Jede Datei wird einmal gelesen; vor dem Schreiben wird an JEDEM Offset geprueft, dass dort
    genau die erwarteten "old"-Bytes stehen. Passt auch nur ein Eintrag nicht (andere Treiberversion,
    bereits gepatcht), wird nichts geschrieben.
  * Ein Eintrag, dessen "new"-Bytes schon an der Stelle stehen, wird als "bereits angewendet" gemeldet.
  * Die Ausgabe geht in einen separaten Ordner (Standard: <Treiberordner>/patched); die Originale
    bleiben unveraendert. Nach dem Patchen muss der Treiber neu signiert werden (Testsignatur).
"""
import argparse
import hashlib
import json
import os
import sys

# Ungepatchte Originale, gegen die alle Offsets gelten (Treiberversion 22.18.1078.0, SMMU 1.0.1078.0).
EXPECTED_SHA256 = {
    "qcdxkm8998.sys": "11cc32719b7cad5feecc50a22a2149ce2e3213c617a70f285bf44dd2cc0ba119",
    "qcdx12arm64um8998.dll": "9b911c4856480f4e3b1584b81f613b36af1bca2e281115671f6e5dfa69c38d5e",
    "qcdx12x86um8998.dll": "005013cc39074dd675359458ff1f6e21eb6277bd4b1e652599542047cbfaa3f1",
    "qcdx12chpeum8998.dll": "9b2998c92ce89a6ae29046cbd591ac86c92875ea30399b7f7fe25e7549ad65c5",
    "qcsmmu8998.sys": "a3cec974b3c2301125575459038ebe7dfce18e15bfc147e128ed8223f0958787",
}


def load_entries(paths):
    entries = []
    for p in paths:
        with open(p, encoding="utf-8") as f:
            data = json.load(f)
        if isinstance(data, dict):  # einige Listen sind als {"patches": [...]} abgelegt
            data = data.get("patches", [])
        for e in data:
            e = dict(e)
            e["_src"] = os.path.basename(p)
            entries.append(e)
    return entries


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("driver_dir")
    ap.add_argument("patch_files", nargs="+")
    ap.add_argument("--out")
    ap.add_argument("--dry-run", action="store_true")
    a = ap.parse_args()
    out_dir = a.out or os.path.join(a.driver_dir, "patched")

    by_file = {}
    for e in load_entries(a.patch_files):
        by_file.setdefault(e["file"], []).append(e)

    errors, results = 0, {}
    for name, entries in sorted(by_file.items()):
        src = os.path.join(a.driver_dir, name)
        if not os.path.isfile(src):
            print(f"FEHLT   {name}")
            errors += 1
            continue
        buf = bytearray(open(src, "rb").read())
        want = EXPECTED_SHA256.get(name)
        got = hashlib.sha256(buf).hexdigest()
        if want and got != want:
            print(f"HINWEIS {name}: SHA-256 {got[:16]}... weicht vom Original ab "
                  f"(andere Version oder schon gepatcht) - die Byte-Pruefung unten entscheidet")
        for e in sorted(entries, key=lambda x: int(x["offset"], 16)):
            off = int(e["offset"], 16)
            old, new = bytes.fromhex(e["old"]), bytes.fromhex(e["new"])
            if len(old) != len(new):
                print(f"FEHLER  {name} {e['id']}: old/new unterschiedlich lang")
                errors += 1
                continue
            cur = bytes(buf[off:off + len(old)])
            if cur == old:
                buf[off:off + len(new)] = new
                print(f"OK      {name} {e['offset']:>10} {e['id']}")
            elif cur == new:
                print(f"SCHON   {name} {e['offset']:>10} {e['id']} (bereits angewendet)")
            else:
                print(f"FEHLER  {name} {e['offset']:>10} {e['id']}: erwartet {old.hex()}, gefunden {cur.hex()}")
                errors += 1
        results[name] = buf

    if errors:
        print(f"\n{errors} Fehler - nichts geschrieben.")
        return 1
    if a.dry_run:
        print("\nTrockenlauf: alle Eintraege passen, nichts geschrieben.")
        return 0
    os.makedirs(out_dir, exist_ok=True)
    for name, buf in results.items():
        with open(os.path.join(out_dir, name), "wb") as f:
            f.write(buf)
    print(f"\n{len(results)} Datei(en) nach {out_dir} geschrieben. Danach neu signieren (siehe drivers/build/sign.sh).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
