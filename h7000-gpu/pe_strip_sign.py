#!/usr/bin/env python3
"""Strip an existing Authenticode signature from a PE file and fix its checksum.

Used before re-signing a patched Qualcomm binary with the H7000 test certificate.
The certificate table is normally at the very end of the file.  This script zeros
the data-directory entry and the certificate bytes, then recomputes the PE
checksum; it never changes code or data sections.

usage: pe_strip_sign.py <file> [<output>]
"""
import os
import struct
import sys


def pe_checksum(data, checksum_off):
    total = 0
    padded = data + (b"\x00" if len(data) % 2 else b"")
    for i in range(0, len(padded), 2):
        if i in (checksum_off, checksum_off + 2):
            continue
        total += padded[i] | (padded[i + 1] << 8)
        total = (total & 0xFFFF) + (total >> 16)
    total = (total & 0xFFFF) + (total >> 16)
    return (total + len(data)) & 0xFFFFFFFF


def main():
    if len(sys.argv) not in (2, 3):
        sys.exit("usage: pe_strip_sign.py <file> [<output>]")
    src = sys.argv[1]
    dst = sys.argv[2] if len(sys.argv) == 3 else src
    b = bytearray(open(src, "rb").read())
    if len(b) < 0x40 or b[:2] != b"MZ":
        sys.exit("not a PE file")
    e_lfanew = struct.unpack_from("<I", b, 0x3C)[0]
    if b[e_lfanew:e_lfanew + 4] != b"PE\x00\x00":
        sys.exit("not a PE file")
    opt = e_lfanew + 24
    magic = struct.unpack_from("<H", b, opt)[0]
    if magic == 0x20B:
        dd_off = opt + 112
    elif magic == 0x10B:
        dd_off = opt + 96
    else:
        sys.exit("unsupported optional header magic 0x%x" % magic)
    checksum_off = opt + 64
    sec_off = dd_off + 8 * 4
    cert_off, cert_sz = struct.unpack_from("<II", b, sec_off)
    if cert_off and cert_sz and cert_off + cert_sz <= len(b):
        b[cert_off:cert_off + cert_sz] = b"\x00" * cert_sz
        # if the table is the last thing in the file, clip the now-useless tail
        if cert_off + cert_sz == len(b):
            del b[cert_off:]
    struct.pack_into("<II", b, sec_off, 0, 0)
    struct.pack_into("<I", b, checksum_off, pe_checksum(bytes(b), checksum_off))
    open(dst, "wb").write(bytes(b))
    print("stripped signature: %s -> %s (%d bytes)" % (src, dst, len(b)))


if __name__ == "__main__":
    main()
