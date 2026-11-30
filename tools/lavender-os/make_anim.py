"""
Рисует 48 кадров synthwave-анимации (бесшовный цикл) и прячет их в хвост
раздела splash: splash-work/out/splash_lavender.img -> out/splash_anim.img
"""
import math, os, random, struct, sys, zlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from anim_layout import *

SRC = os.path.join(HERE, "..", "splash-work", "out", "splash_lavender.img")
OUT = os.path.join(HERE, "out")

FONT = {
 'A':[" ### ","#   #","#   #","#####","#   #","#   #","#   #"],
 'D':["#### ","#   #","#   #","#   #","#   #","#   #","#### "],
 'E':["#####","#    ","#    ","#### ","#    ","#    ","#####"],
 'L':["#    ","#    ","#    ","#    ","#    ","#    ","#####"],
 'N':["#   #","##  #","# # #","#  ##","#   #","#   #","#   #"],
 'O':[" ### ","#   #","#   #","#   #","#   #","#   #"," ### "],
 'R':["#### ","#   #","#   #","#### ","# #  ","#  # ","#   #"],
 'S':[" ####","#    ","#    "," ### ","    #","    #","#### "],
 'V':["#   #","#   #","#   #","#   #","#   #"," # # ","  #  "],
}

HORIZON, SUN_CY, SUN_R = 395, 318, 88
rnd = random.Random(42)
STARS = [(rnd.randrange(AW), rnd.randrange(0, 260), rnd.random() * 2 * math.pi, rnd.choice((1, 1, 2))) for _ in range(90)]

def lerp(a, b, t): return tuple(int(x + (y - x) * t) for x, y in zip(a, b))

def frame(f):
    t = f / NFRAMES                                   # фаза цикла 0..1
    px = bytearray(FRAME_BYTES)
    def row(y, c, x0=0, x1=AW):
        x0, x1 = max(0, x0), min(AW, x1)
        if 0 <= y < AH and x1 > x0:
            px[(y * AW + x0) * 4:(y * AW + x1) * 4] = bytes((*c, 255)) * (x1 - x0)
    def rect(x, y, w, h, c):
        for yy in range(y, y + h): row(yy, c, x, x + w)

    for y in range(HORIZON):                          # небо
        row(y, lerp((12, 4, 30), (110, 24, 120), y / HORIZON))
    for x, y, ph, s in STARS:                         # мерцание
        v = 0.5 + 0.5 * math.sin(ph + 2 * math.pi * t * 2)
        c = int(60 + 195 * v)
        rect(x, y, s, s, (c, c, min(255, c + 30)))
    for y in range(SUN_CY - SUN_R, HORIZON):          # солнце, полосы ползут вниз
        dy = y - SUN_CY
        if dy > SUN_R: break
        half = int(math.sqrt(max(0, SUN_R * SUN_R - dy * dy)))
        k = dy + 15 + t * 16
        if dy > -15 and (k % 16) < 2 + max(0, dy) / 14: continue
        u = (y - (SUN_CY - SUN_R)) / (2 * SUN_R)
        row(y, (255, int(214 - 150 * u), int(90 + 80 * u)), AW // 2 - half, AW // 2 + half)
    for y in range(HORIZON, AH):                      # земля
        row(y, lerp((24, 4, 40), (8, 2, 14), (y - HORIZON) / (AH - HORIZON)))
    rect(0, HORIZON - 1, AW, 2, (255, 79, 163))
    GRID = (210, 60, 175)
    for k in range(40):                               # поперечные линии едут на нас
        z = (k + 1 - t) * 0.35
        y = HORIZON + int(62 / z) if z > 0 else AH
        if HORIZON < y < AH: rect(0, y, AW, 1 if y < 470 else 2, GRID)
    for y in range(HORIZON, AH):                      # продольные линии
        p = (y - HORIZON) / (AH - HORIZON)
        for i in range(-10, 11):
            x = int(AW / 2 + i * 70 * p * 1.6)
            row(y, GRID, x, x + 1)
    pulse = 0.5 + 0.5 * math.sin(2 * math.pi * t)     # переливание надписи
    def text(s, y, sc, col, sh):
        x0 = (AW - (len(s) * 6 * sc - sc)) // 2
        for i, ch in enumerate(s):
            for gy, ln in enumerate(FONT[ch]):
                for gx, p in enumerate(ln):
                    if p == '#':
                        rect(x0 + (i * 6 + gx) * sc + 1, y + gy * sc + 1, sc, sc, sh)
                        rect(x0 + (i * 6 + gx) * sc, y + gy * sc, sc, sc, col)
    text("LAVENDER", 70, 5, (201, 160, 255), (255, 79, 163))
    text("OS", 120, 5, lerp((62, 240, 255), (255, 79, 163), pulse), (90, 20, 110))
    return bytes(px)

def png(path, data):
    rows = b''.join(b'\0' + bytes(b for i in range(y * AW, (y + 1) * AW) for b in data[i * 4:i * 4 + 3]) for y in range(AH))
    def ch(t, b): return struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t + b))
    open(path, 'wb').write(b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', struct.pack('>IIBBBBB', AW, AH, 8, 2, 0, 0, 0))
                           + ch(b'IDAT', zlib.compress(rows, 6)) + ch(b'IEND', b''))

def main():
    os.makedirs(OUT, exist_ok=True)
    img = bytearray(open(SRC, 'rb').read())
    assert len(img) == PART_BYTES and img[:4] == b'DDPH'
    assert not img[TAIL_OFF:].strip(b'\0'), "хвост splash не пустой!"
    hdr = MAGIC + struct.pack('<IIIIII', AW, AH, SCALE, NFRAMES, FRAME_BYTES, DELAY_NS) + b'LavenderOS boot animation hidden in splash tail'
    img[TAIL_OFF:TAIL_OFF + len(hdr)] = hdr
    for f in range(NFRAMES):
        data = frame(f)
        o = TAIL_OFF + HDR_BYTES + f * FRAME_BYTES
        img[o:o + FRAME_BYTES] = data
        if f in (0, 12): png(os.path.join(OUT, f"anim_frame{f:02d}.png"), data)
    open(os.path.join(OUT, "splash_anim.img"), 'wb').write(img)
    end = TAIL_OFF + HDR_BYTES + NFRAMES * FRAME_BYTES
    print(f"кадров: {NFRAMES}, занято хвоста: {(end - TAIL_OFF) / 2**20:.1f} МБ, свободно после: {(PART_BYTES - end) / 2**20:.1f} МБ")

if __name__ == '__main__':
    main()
