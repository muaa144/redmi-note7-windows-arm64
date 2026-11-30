# Build DBG2 for the Redmi Note 7 (SDM660) from Mu-Silicium's Qualcomm SDM845 (Napali) DBG2:
#   entry 0: serial  (Qualcomm UARTDM, subtype 0x11)  0x00A84000 -> 0x0C170000 (blsp1 uart, earlycon)
#   entry 1: KDNET USB-EEM (type 0x8003 / subtype 0x5143, Synopsys DWC3)  0x0A600000 -> 0x0A800000
#   entry 2 (second USB controller on SDM845) dropped.
# usage: make_dbg2.py <napali DBG2.aml> <out.aml>
import struct, sys
d = bytearray(open(sys.argv[1], "rb").read())
assert d[0:4] == b"DBG2"
info_off, info_cnt = struct.unpack_from("<II", d, 0x24)
assert info_cnt == 3

def entries():
    off = info_off
    for _ in range(struct.unpack_from("<I", d, 0x28)[0]):
        ln = struct.unpack_from("<H", d, off + 1)[0]
        yield off, ln
        off += ln

def regs(off):
    n = d[off + 3]
    base_off = struct.unpack_from("<H", d, off + 18)[0]   # BaseAddressRegisterOffset
    return [off + base_off + 12 * i + 4 for i in range(n)]   # GAS.Address offsets

ents = list(entries())
(e0, l0), (e1, l1), (e2, l2) = ents
assert struct.unpack_from("<HH", d, e0 + 12) == (0x8000, 0x11)
assert struct.unpack_from("<HH", d, e1 + 12) == (0x8003, 0x5143)
for a in regs(e0):
    assert struct.unpack_from("<Q", d, a)[0] == 0xA84000
    struct.pack_into("<Q", d, a, 0x0C170000)
for a in regs(e1):
    assert struct.unpack_from("<Q", d, a)[0] == 0xA600000
    struct.pack_into("<Q", d, a, 0x0A800000)
out = d[:e2]                                   # drop entry 2
struct.pack_into("<I", out, 0x28, 2)           # Info Count
struct.pack_into("<I", out, 0x04, len(out))    # Table Length
struct.pack_into("<I", out, 0x18, 0x660)       # OEM revision
out[9] = 0
out[9] = (-sum(out)) & 0xFF                    # checksum
assert sum(out) & 0xFF == 0
open(sys.argv[2], "wb").write(out)
print(f"DBG2 for lavender: {len(out)} bytes, 2 entries (UART 0x0C170000, USB-EEM 0x0A800000)")
