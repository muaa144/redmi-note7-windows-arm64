"""
LavenderOS v0.2 — супербазовая "система" для Redmi Note 7 (lavender).

Ни libc, ни busybox: /init — несколько сотен байт ARM64, собранных вручную
этим же скриптом. Ядро берётся из бэкапа recovery.img (оно умеет экран).

Что делает /init (PID 1):
  1. монтирует sysfs, включает панель и подсветку, коротко вибрирует
  2. mmap видеопамяти, выводит статичную картинку /splash.raw
  3. открывает весь eMMC (/dev/mmcblk0) и ищет сигнатуру LAVANIM1 в хвосте
     раздела splash (раздел логотипа загрузчика!)
  4. если нашёл — бесконечно проигрывает оттуда кадры, растягивая 270x585 -> 1080x2340
     если нет — просто спит, раз в секунду обновляя экран

Выход: удерживать Power ~10 с (аппаратный сброс PMIC).
"""
import gzip, hashlib, os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from anim_layout import (AW, AH, SCALE, NFRAMES, FRAME_BYTES, TAIL_OFF, HDR_BYTES,
                         MAGIC, DELAY_NS, splash_start_bytes)

HERE = os.path.dirname(os.path.abspath(__file__))
SRC_IMG = os.path.join(HERE, "..", "backup", "recovery.img")
OUT = os.path.join(HERE, "out")

# ---------------------------------------------------------------- экран
W, H, STRIDE_PX = 1080, 2340, 1088          # line_length 4352 байт = 1088 px
STRIDE = STRIDE_PX * 4
assert AW * SCALE == W and AH * SCALE == H and SCALE == 4

FONT = {
 'A': [" ### ","#   #","#   #","#####","#   #","#   #","#   #"],
 'B': ["#### ","#   #","#   #","#### ","#   #","#   #","#### "],
 'C': [" ####","#    ","#    ","#    ","#    ","#    "," ####"],
 'D': ["#### ","#   #","#   #","#   #","#   #","#   #","#### "],
 'E': ["#####","#    ","#    ","#### ","#    ","#    ","#####"],
 'H': ["#   #","#   #","#   #","#####","#   #","#   #","#   #"],
 'I': ["#####","  #  ","  #  ","  #  ","  #  ","  #  ","#####"],
 'L': ["#    ","#    ","#    ","#    ","#    ","#    ","#####"],
 'N': ["#   #","##  #","# # #","#  ##","#   #","#   #","#   #"],
 'O': [" ### ","#   #","#   #","#   #","#   #","#   #"," ### "],
 'P': ["#### ","#   #","#   #","#### ","#    ","#    ","#    "],
 'R': ["#### ","#   #","#   #","#### ","# #  ","#  # ","#   #"],
 'S': [" ####","#    ","#    "," ### ","    #","    #","#### "],
 'T': ["#####","  #  ","  #  ","  #  ","  #  ","  #  ","  #  "],
 'U': ["#   #","#   #","#   #","#   #","#   #","#   #"," ### "],
 'V': ["#   #","#   #","#   #","#   #","#   #"," # # ","  #  "],
 'W': ["#   #","#   #","#   #","# # #","# # #","## ##","#   #"],
 'X': ["#   #","#   #"," # # ","  #  "," # # ","#   #","#   #"],
 'Y': ["#   #","#   #"," # # ","  #  ","  #  ","  #  ","  #  "],
 '0': [" ### ","#   #","#  ##","# # #","##  #","#   #"," ### "],
 '1': ["  #  "," ##  ","  #  ","  #  ","  #  ","  #  "," ### "],
 '2': [" ### ","#   #","    #","   # ","  #  "," #   ","#####"],
 '.': ["     ","     ","     ","     ","     "," ##  "," ##  "],
 ' ': ["     "]*7,
}

def make_splash():
    buf = bytearray(STRIDE_PX * H * 4)
    for y in range(H):
        t = y / H
        c = int(10 + 70 * t)
        row = bytes((c, int(c * 0.35), c, 255)) * STRIDE_PX
        o = y * STRIDE_PX * 4
        buf[o:o + len(row)] = row

    def rect(x, y, w, h, col):
        px = bytes(col) * w
        for yy in range(max(0, y), min(H, y + h)):
            o = (yy * STRIDE_PX + x) * 4
            buf[o:o + w * 4] = px

    def text(s, y, scale, col):
        tw = len(s) * 6 * scale - scale
        x0 = (W - tw) // 2
        for i, ch in enumerate(s):
            for gy, line in enumerate(FONT[ch]):
                for gx, p in enumerate(line):
                    if p == '#':
                        rect(x0 + (i * 6 + gx) * scale, y + gy * scale, scale, scale, col)

    WHITE, LAV, GREY = (255, 255, 255, 255), (220, 170, 220, 255), (170, 150, 170, 255)
    text("LAVENDER OS", 700, 14, LAV)
    text("V0.2", 830, 8, WHITE)
    rect(140, 940, 800, 6, LAV)
    text("PID 1 IS ALIVE", 1040, 9, WHITE)
    text("NO LIBC NO BUSYBOX", 1160, 8, GREY)
    text("HOLD POWER 10S", 1900, 7, GREY)
    text("TO REBOOT", 1980, 7, GREY)
    return bytes(buf)

# ---------------------------------------------------------------- ARM64
BASE = 0x400000
DATA_OFF = 0x800                 # строки
VAR = BASE + 0x1000              # fb_var_screeninfo
TS = VAR + 0x100                 # timespec 1 c
TS2 = VAR + 0x120                # timespec кадра
BUF = BASE + 0x2000              # буфер запасного пути write()
BUFSZ = 0x10000
SRCF = BASE + 0x20000            # буфер кадра анимации
MEMSZ = 0x20000 + ((FRAME_BYTES + 0xfff) & ~0xfff)

class Asm:
    def __init__(s):
        s.code, s.labels, s.fix = [], {}, []
    def e(s, w): s.code.append(w & 0xffffffff)
    def label(s, n): s.labels[n] = len(s.code)
    def li(s, rd, v):
        if v < 0:                                  # MOVN для небольших отрицательных
            s.e(0x92800000 | ((~v) & 0xffff) << 5 | rd); return
        s.e(0xD2800000 | (v & 0xffff) << 5 | rd)   # MOVZ
        for sh in (1, 2, 3):
            ch = (v >> (16 * sh)) & 0xffff
            if ch: s.e(0xF2800000 | sh << 21 | ch << 5 | rd)   # MOVK
    def mov(s, rd, rm): s.e(0xAA0003E0 | rm << 16 | rd)
    def svc(s): s.e(0xD4000001)
    def cmpi(s, rn, imm=0): s.e(0xF100001F | imm << 10 | rn << 5)          # cmp xN, #imm
    def cmpr(s, rn, rm): s.e(0xEB00001F | rm << 16 | rn << 5)              # cmp xN, xM
    def add(s, rd, rn, rm): s.e(0x8B000000 | rm << 16 | rn << 5 | rd)
    def addi(s, rd, rn, imm): s.e(0x91000000 | imm << 10 | rn << 5 | rd)
    def subs1(s, rd): s.e(0xF1000400 | rd << 5 | rd)                      # subs xd, xd, #1
    def mul(s, rd, rn, rm): s.e(0x9B007C00 | rm << 16 | rn << 5 | rd)
    def str_w(s, rt, rn, off): s.e(0xB9000000 | (off // 4) << 10 | rn << 5 | rt)
    def str_x(s, rt, rn, off): s.e(0xF9000000 | (off // 8) << 10 | rn << 5 | rt)
    def ldr_x(s, rt, rn, off=0): s.e(0xF9400000 | (off // 8) << 10 | rn << 5 | rt)
    def ldr_w_post(s, rt, rn, imm): s.e(0xB8400400 | (imm & 0x1ff) << 12 | rn << 5 | rt)
    def str_x_post(s, rt, rn, imm): s.e(0xF8000400 | (imm & 0x1ff) << 12 | rn << 5 | rt)
    def ldp_post(s, t1, t2, rn, imm): s.e(0xA8C00000 | ((imm // 8) & 0x7f) << 15 | t2 << 10 | rn << 5 | t1)
    def stp_post(s, t1, t2, rn, imm): s.e(0xA8800000 | ((imm // 8) & 0x7f) << 15 | t2 << 10 | rn << 5 | t1)
    def orr_lsl(s, rd, rn, rm, sh): s.e(0xAA000000 | rm << 16 | sh << 10 | rn << 5 | rd)
    def b(s, lab): s.fix.append((len(s.code), lab, 'b')); s.e(0x14000000)
    def bc(s, cond, lab): s.fix.append((len(s.code), lab, 'c')); s.e(0x54000000 | cond)
    EQ, NE, LT, LE = 0x0, 0x1, 0xB, 0xD
    def sc(s, nr, *args):
        for i, a in enumerate(args):
            if isinstance(a, tuple): s.mov(i, a[1])
            else: s.li(i, a)
        s.li(8, nr); s.svc()
    def resolve(s):
        for at, lab, kind in s.fix:
            d = s.labels[lab] - at
            if kind == 'b': s.code[at] |= d & 0x3ffffff
            else: s.code[at] |= (d & 0x7ffff) << 5
        return b''.join(struct.pack('<I', w) for w in s.code)

# syscalls (arm64 generic)
MOUNT, IOCTL, OPENAT, CLOSE, READ, WRITE, PREAD64, NANOSLEEP, MMAP = 40, 29, 56, 57, 63, 64, 67, 101, 222
SCREEN_BYTES = (STRIDE * H + 0xfff) & ~0xfff
AT_FDCWD = -100
FBIOGET_VSCREENINFO, FBIOPUT_VSCREENINFO, FBIOPAN_DISPLAY, FBIOBLANK = 0x4600, 0x4601, 0x4606, 0x4611

def build_init():
    anim_abs = splash_start_bytes() + TAIL_OFF        # абсолютное смещение на eMMC
    strs, data = {}, bytearray()
    def S(s):
        if s not in strs:
            strs[s] = BASE + DATA_OFF + len(data)
            data.extend(s.encode() + b'\0')
        return strs[s]

    a = Asm()
    def write_file(path, val):
        a.sc(OPENAT, AT_FDCWD, S(path), 1)          # O_WRONLY
        a.mov(9, 0)
        a.sc(WRITE, ('r', 9), S(val), len(val))
        a.sc(CLOSE, ('r', 9))

    # --- железо
    a.sc(MOUNT, S("sysfs"), S("/sys"), S("sysfs"), 0, 0)
    a.sc(OPENAT, AT_FDCWD, S("/dev/fb0"), 2)        # O_RDWR
    a.mov(19, 0)                                    # x19 = fb
    a.sc(IOCTL, ('r', 19), FBIOBLANK, 0)            # FB_BLANK_UNBLANK
    write_file("/sys/class/leds/lcd-backlight/brightness", "3000")
    write_file("/sys/class/timed_output/vibrator/enable", "250")

    # --- статичная картинка
    a.sc(OPENAT, AT_FDCWD, S("/splash.raw"), 0)
    a.mov(20, 0)                                    # x20 = картинка
    a.li(24, 0)                                     # x24 = база видеопамяти (0 = нет)
    a.sc(MMAP, 0, SCREEN_BYTES, 3, 1, ('r', 19), 0) # PROT_RW, MAP_SHARED
    a.cmpi(0); a.bc(a.LT, 'copy')                   # mmap не вышел -> write()
    a.mov(24, 0); a.mov(23, 0)
    a.label('rd')
    a.sc(READ, ('r', 20), ('r', 23), 0x100000)
    a.cmpi(0); a.bc(a.LE, 'shown')
    a.add(23, 23, 0)
    a.b('rd')
    a.label('copy')                                 # запасной путь: read() + write()
    a.sc(READ, ('r', 20), BUF, BUFSZ)
    a.cmpi(0); a.bc(a.LE, 'shown')
    a.mov(2, 0)
    a.mov(0, 19); a.li(1, BUF); a.li(8, WRITE); a.svc()
    a.b('copy')
    a.label('shown')
    a.sc(IOCTL, ('r', 19), FBIOGET_VSCREENINFO, VAR)
    a.li(21, VAR)
    a.str_w(31, 21, 16)                             # xoffset = 0
    a.str_w(31, 21, 20)                             # yoffset = 0
    a.sc(IOCTL, ('r', 19), FBIOPUT_VSCREENINFO, VAR)
    a.li(22, TS); a.li(9, 1); a.str_x(9, 22, 0)     # TS  = 1 c
    a.li(9, DELAY_NS); a.str_x(9, 22, 0x28)         # TS2 = 50 мс (TS2 = TS + 0x20)

    # --- ищем анимацию в хвосте раздела splash
    a.cmpi(24); a.bc(a.EQ, 'idle')
    a.sc(OPENAT, AT_FDCWD, S("/dev/mmcblk0"), 0)    # O_RDONLY, весь eMMC
    a.cmpi(0); a.bc(a.LT, 'idle')
    a.mov(25, 0)                                    # x25 = диск
    a.sc(PREAD64, ('r', 25), SRCF, 8, anim_abs)
    a.cmpi(0, 8); a.bc(a.NE, 'idle')
    a.li(1, SRCF); a.ldr_x(9, 1)
    a.li(10, struct.unpack('<Q', MAGIC)[0])
    a.cmpr(9, 10); a.bc(a.NE, 'idle')

    a.label('anim')
    a.li(26, 0)                                     # x26 = номер кадра
    a.label('frame')
    a.li(9, FRAME_BYTES); a.mul(3, 26, 9)
    a.li(10, anim_abs + HDR_BYTES); a.add(3, 3, 10)
    a.sc(PREAD64, ('r', 25), SRCF, FRAME_BYTES, ('r', 3))
    # растяжение x4: 270x585 RGBA -> видеопамять (stride 4352)
    a.li(1, SRCF); a.mov(2, 24); a.li(11, AH); a.li(12, STRIDE); a.li(14, STRIDE * 4)
    a.label('row')
    a.mov(3, 2); a.mov(4, 2); a.li(13, AW)
    a.label('px')
    a.ldr_w_post(5, 1, 4)                           # w5 = пиксель
    a.orr_lsl(5, 5, 5, 32)                          # x5 = пиксель x2
    a.str_x_post(5, 4, 8); a.str_x_post(5, 4, 8)    # 4 пикселя в ряд
    a.subs1(13); a.bc(a.NE, 'px')
    a.mov(8, 3); a.add(9, 3, 12); a.li(13, STRIDE * 3 // 16)
    a.label('cp')                                   # перекрывающееся копирование:
    a.ldp_post(6, 7, 8, 16)                         # строка размножается ещё 3 раза
    a.stp_post(6, 7, 9, 16)
    a.subs1(13); a.bc(a.NE, 'cp')
    a.add(2, 2, 14)
    a.subs1(11); a.bc(a.NE, 'row')
    a.sc(IOCTL, ('r', 19), FBIOPAN_DISPLAY, VAR)
    a.sc(NANOSLEEP, TS2, 0)
    a.addi(26, 26, 1); a.li(9, NFRAMES); a.cmpr(26, 9); a.bc(a.NE, 'frame')
    a.b('anim')

    a.label('idle')
    a.sc(NANOSLEEP, TS, 0)
    a.sc(IOCTL, ('r', 19), FBIOPAN_DISPLAY, VAR)
    a.b('idle')

    assert TS2 == TS + 0x20
    code = a.resolve()
    assert 0x78 + len(code) <= DATA_OFF and DATA_OFF + len(data) <= 0x1000
    img = bytearray(DATA_OFF + len(data))
    img[0x78:0x78 + len(code)] = code
    img[DATA_OFF:] = data
    ehdr = struct.pack('<4sBBBBB7sHHIQQQIHHHHHH', b'\x7fELF', 2, 1, 1, 0, 0, b'\0' * 7,
                       2, 183, 1, BASE + 0x78, 64, 0, 0, 64, 56, 1, 0, 0, 0)
    phdr = struct.pack('<IIQQQQQQ', 1, 7, 0, BASE, BASE, len(img), MEMSZ, 0x1000)
    img[0:64 + 56] = ehdr + phdr
    return bytes(img), len(code) // 4, anim_abs

# ---------------------------------------------------------------- cpio / boot.img
def cpio(entries):
    out, ino = bytearray(), 1
    for name, mode, data, rdev in entries + [("TRAILER!!!", 0, b'', (0, 0))]:
        nb = name.encode() + b'\0'
        hdr = "070701" + "".join("%08X" % v for v in (
            ino, mode, 0, 0, 2 if mode & 0o040000 == 0o040000 else 1, 0, len(data), 0, 0,
            rdev[0], rdev[1], len(nb), 0))
        out += hdr.encode() + nb
        out += b'\0' * (-len(out) % 4) + data
        out += b'\0' * (-len(out) % 4)
        ino += 1
    return bytes(out)

def boot_img(kernel_src, ramdisk):
    src = open(kernel_src, 'rb').read()
    ks, ka, rs, ra, ss, sa, ta, page, hv, osv = struct.unpack_from('<10I', src, 8)
    assert src[:8] == b'ANDROID!' and hv == 0
    kernel = src[page:page + ks]
    hdr = bytearray(src[:page])
    struct.pack_into('<I', hdr, 16, len(ramdisk))
    sha = hashlib.sha1()
    for blob in (kernel, ramdisk, b''):
        sha.update(blob); sha.update(struct.pack('<I', len(blob)))
    hdr[576:608] = sha.digest().ljust(32, b'\0')
    pad = lambda b: b + b'\0' * (-len(b) % page)
    return bytes(hdr) + pad(kernel) + pad(ramdisk)

def main():
    os.makedirs(OUT, exist_ok=True)
    init, ninsn, anim_abs = build_init()
    splash = make_splash()
    rd = cpio([
        ("dev", 0o040755, b'', (0, 0)),
        ("dev/console", 0o020600, b'', (5, 1)),
        ("dev/fb0", 0o020600, b'', (29, 0)),
        ("dev/mmcblk0", 0o060400, b'', (179, 0)),   # весь eMMC, только чтение
        ("sys", 0o040755, b'', (0, 0)),
        ("proc", 0o040755, b'', (0, 0)),
        ("init", 0o100755, init, (0, 0)),
        ("splash.raw", 0o100644, splash, (0, 0)),
    ])
    rdz = gzip.compress(rd, 9, mtime=0)
    img = boot_img(SRC_IMG, rdz)
    open(os.path.join(OUT, "init.elf"), 'wb').write(init)
    open(os.path.join(OUT, "lavos.img"), 'wb').write(img)
    print(f"init: {len(init)} bytes, {ninsn} insns; anim @ eMMC {anim_abs:#x}")
    print(f"ramdisk: {len(rd)} -> {len(rdz)} gzip; lavos.img: {len(img)}")

if __name__ == '__main__':
    main()
