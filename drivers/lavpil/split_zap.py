#!/usr/bin/env python3
"""Split a single-file Qualcomm MDT ELF (.mbn) into .mdt + .bNN files.

mkzap.py expects the split form (a512_zap.mdt, a512_zap.b00, a512_zap.b02, ...)
used by Android firmware directories.  Some devices (including the H7000
postmarketOS extract) only have one combined a512_zap.rootfs.mbn.  This script
rebuilds the split layout from that single ELF without changing any byte.

usage: split_zap.py <input.mbn> <output-dir>
"""
import os
import struct
import sys

PT_LOAD = 1
QCOM_MDT_TYPE_MASK = 7 << 24
QCOM_MDT_TYPE_HASH = 2 << 24


def die(msg):
    sys.stderr.write("split_zap: " + msg + "\n")
    sys.exit(1)


def main():
    if len(sys.argv) != 3:
        die("usage: split_zap.py <input.mbn> <output-dir>")
    src, outdir = sys.argv[1], sys.argv[2]
    data = open(src, "rb").read()
    if len(data) < 52 or data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
        die("not a little-endian ELF32 image")
    e_phoff = struct.unpack_from("<I", data, 0x1c)[0]
    e_phentsize = struct.unpack_from("<H", data, 0x2a)[0]
    e_phnum = struct.unpack_from("<H", data, 0x2c)[0]
    if e_phentsize != 32 or e_phnum < 2 or e_phnum > 32 or e_phoff + 32 * e_phnum > len(data):
        die("bad program header table")
    phs = [struct.unpack_from("<8I", data, e_phoff + 32 * i) for i in range(e_phnum)]
    if phs[0][0] == PT_LOAD:
        die("phdr[0] is PT_LOAD")
    ehdr_size = phs[0][4]
    hseg = next((i for i in range(1, e_phnum)
                 if (phs[i][6] & QCOM_MDT_TYPE_MASK) == QCOM_MDT_TYPE_HASH), None)
    if hseg is None:
        die("no hash segment")
    h_off, h_size = phs[hseg][1], phs[hseg][4]
    if h_off + h_size > len(data):
        die("hash segment outside file")
    if ehdr_size + h_size > len(data):
        die("ehdr+hash outside file")
    os.makedirs(outdir, exist_ok=True)
    base = os.path.basename(src)
    for suffix in (".rootfs.mbn", ".mbn"):
        if base.endswith(suffix):
            base = base[:-len(suffix)]
            break
    mdt = data[:ehdr_size] + data[h_off:h_off + h_size]
    open(os.path.join(outdir, base + ".mdt"), "wb").write(mdt)
    open(os.path.join(outdir, base + ".b00"), "wb").write(data[:ehdr_size])
    for i, (p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, p_align) in enumerate(phs):
        loadable = p_type == PT_LOAD and (p_flags & QCOM_MDT_TYPE_MASK) != QCOM_MDT_TYPE_HASH and p_memsz != 0
        if not loadable or p_filesz == 0:
            continue
        if p_offset + p_filesz > len(data):
            die("segment %d outside file" % i)
        name = "%s.b%02d" % (base, i)
        open(os.path.join(outdir, name), "wb").write(data[p_offset:p_offset + p_filesz])
        print("split_zap: wrote %s (%d bytes)" % (name, p_filesz))
    print("split_zap: wrote %s.mdt (%d bytes) and .b00 (%d bytes)" % (base, len(mdt), ehdr_size))


if __name__ == "__main__":
    main()
