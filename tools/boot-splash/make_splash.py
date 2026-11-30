"""
Генератор splash.img для Redmi Note 7 (lavender) в стиле LavenderOS/synthwave.

Берёт оригинальный splash.img (формат Xiaomi: заголовок DDPH + 4 BMP
1080x2340x24) и заменяет пиксели, сохраняя все заголовки и смещения.
  #0 логотип   #1 fastboot   #2 "system destroyed"   #3 логотип (unlocked)
"""
import os, random, struct, sys, zlib

W, H = 1080, 2340
HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "..", "backup", "splash.img")
OUT = os.path.join(HERE, "out")
OFFSETS = [0x4000, 0x73efd8, 0xe79fae, 0x15b4f84]
HDR = 54
PIX = W * H * 3

F = {
 'A':[" ### ","#   #","#   #","#####","#   #","#   #","#   #"],
 'B':["#### ","#   #","#   #","#### ","#   #","#   #","#### "],
 'C':[" ####","#    ","#    ","#    ","#    ","#    "," ####"],
 'D':["#### ","#   #","#   #","#   #","#   #","#   #","#### "],
 'E':["#####","#    ","#    ","#### ","#    ","#    ","#####"],
 'F':["#####","#    ","#    ","#### ","#    ","#    ","#    "],
 'G':[" ####","#    ","#    ","# ###","#   #","#   #"," ####"],
 'H':["#   #","#   #","#   #","#####","#   #","#   #","#   #"],
 'I':["#####","  #  ","  #  ","  #  ","  #  ","  #  ","#####"],
 'J':["  ###","   # ","   # ","   # ","   # ","#  # "," ##  "],
 'K':["#   #","#  # ","# #  ","##   ","# #  ","#  # ","#   #"],
 'L':["#    ","#    ","#    ","#    ","#    ","#    ","#####"],
 'M':["#   #","## ##","# # #","# # #","#   #","#   #","#   #"],
 'N':["#   #","##  #","# # #","#  ##","#   #","#   #","#   #"],
 'O':[" ### ","#   #","#   #","#   #","#   #","#   #"," ### "],
 'P':["#### ","#   #","#   #","#### ","#    ","#    ","#    "],
 'Q':[" ### ","#   #","#   #","#   #","# # #","#  # "," ## #"],
 'R':["#### ","#   #","#   #","#### ","# #  ","#  # ","#   #"],
 'S':[" ####","#    ","#    "," ### ","    #","    #","#### "],
 'T':["#####","  #  ","  #  ","  #  ","  #  ","  #  ","  #  "],
 'U':["#   #","#   #","#   #","#   #","#   #","#   #"," ### "],
 'V':["#   #","#   #","#   #","#   #","#   #"," # # ","  #  "],
 'W':["#   #","#   #","#   #","# # #","# # #","## ##","#   #"],
 'X':["#   #","#   #"," # # ","  #  "," # # ","#   #","#   #"],
 'Y':["#   #","#   #"," # # ","  #  ","  #  ","  #  ","  #  "],
 'Z':["#####","    #","   # ","  #  "," #   ","#    ","#####"],
 '0':[" ### ","#   #","#  ##","# # #","##  #","#   #"," ### "],
 '1':["  #  "," ##  ","  #  ","  #  ","  #  ","  #  "," ### "],
 '2':[" ### ","#   #","    #","   # ","  #  "," #   ","#####"],
 '3':["#### ","    #","    #"," ### ","    #","    #","#### "],
 '4':["   # ","  ## "," # # ","#  # ","#####","   # ","   # "],
 '5':["#####","#    ","#### ","    #","    #","#   #"," ### "],
 '6':[" ### ","#    ","#    ","#### ","#   #","#   #"," ### "],
 '7':["#####","    #","   # ","  #  ","  #  ","  #  ","  #  "],
 '8':[" ### ","#   #","#   #"," ### ","#   #","#   #"," ### "],
 '9':[" ### ","#   #","#   #"," ####","    #","    #"," ### "],
 '.':["     ","     ","     ","     ","     "," ##  "," ##  "],
 ':':["     "," ##  "," ##  ","     "," ##  "," ##  ","     "],
 '>':["#    "," #   ","  #  ","   # ","  #  "," #   ","#    "],
 '_':["     ","     ","     ","     ","     ","     ","#####"],
 '-':["     ","     ","     ","#####","     ","     ","     "],
 '!':["  #  ","  #  ","  #  ","  #  ","  #  ","     ","  #  "],
 '+':["     ","  #  ","  #  ","#####","  #  ","  #  ","     "],
 '/':["    #","    #","   # ","  #  "," #   ","#    ","#    "],
 ' ':["     "]*7,
}

SKULL = [
 "...#######...",
 "..#########..",
 ".###########.",
 "#############",
 "###..###..###",
 "##....#....##",
 "##....#....##",
 "###..###..###",
 "######.######",
 ".####...####.",
 "..#########..",
 "..#.#.#.#.#..",
 "..#.#.#.#.#..",
 "...#######...",
]

class Canvas:
    def __init__(s, col=(0, 0, 0)):
        s.b = bytearray(bytes(col) * (W * H))
    def row(s, y, col, x0=0, x1=W):
        x0, x1 = max(0, x0), min(W, x1)
        if 0 <= y < H and x1 > x0:
            o = (y * W + x0) * 3
            s.b[o:o + (x1 - x0) * 3] = bytes(col) * (x1 - x0)
    def rect(s, x, y, w, h, col):
        for yy in range(y, y + h): s.row(yy, col, x, x + w)
    def vgrad(s, y0, y1, c0, c1):
        for y in range(y0, y1):
            t = (y - y0) / max(1, y1 - y0 - 1)
            s.row(y, tuple(int(a + (b - a) * t) for a, b in zip(c0, c1)))
    def bitmap(s, rows, x0, y0, sc, col):
        for gy, line in enumerate(rows):
            for gx, p in enumerate(line):
                if p == '#': s.rect(x0 + gx * sc, y0 + gy * sc, sc, sc, col)
    def text(s, txt, y, sc, col, x=None, shadow=None):
        tw = len(txt) * 6 * sc - sc
        x0 = (W - tw) // 2 if x is None else x
        for i, ch in enumerate(txt):
            if shadow: s.bitmap(F[ch], x0 + i * 6 * sc + sc // 2, y + sc // 2, sc, shadow)
            s.bitmap(F[ch], x0 + i * 6 * sc, y, sc, col)
        return tw

BG, LAV, PINK, CYAN, YEL = (13, 6, 22), (201, 160, 255), (255, 79, 163), (62, 240, 255), (255, 214, 90)

def stars(c, seed, y1):
    r = random.Random(seed)
    for _ in range(260):
        x, y, s = r.randrange(W), r.randrange(0, y1), r.choice((2, 3, 3, 4, 6))
        v = r.randrange(120, 256)
        c.rect(x, y, s, s, (v, v, min(255, v + 30)))

def synthwave(c, horizon, sun_cy, sun_r):
    c.vgrad(0, horizon, (12, 4, 30), (110, 24, 120))
    stars(c, 7, horizon - 500)
    # солнце в полосках
    for y in range(sun_cy - sun_r, min(horizon, sun_cy + sun_r)):
        dy = y - sun_cy
        half = int((sun_r * sun_r - dy * dy) ** 0.5)
        if dy > -sun_r * 0.15:
            k = dy + sun_r * 0.15
            if k % 56 < 6 + k / 18: continue
        t = (y - (sun_cy - sun_r)) / (2 * sun_r)
        col = (255, int(214 - 150 * t), int(90 + 80 * t))
        c.row(y, col, W // 2 - half, W // 2 + half)
    # земля и сетка
    c.vgrad(horizon, H, (24, 4, 40), (8, 2, 14))
    c.rect(0, horizon - 2, W, 6, PINK)
    for k in range(1, 40):
        y = horizon + int(k * k * 2.2)
        if y >= H: break
        c.rect(0, y, W, 2 + k // 6, (200, 60, 170))
    for y in range(horizon, H):
        t = (y - horizon) / (H - horizon)
        for i in range(-14, 15):
            x = int(W / 2 + i * 260 * t * 1.6)
            c.row(y, (200, 60, 170), x - 2, x + 2)

def img_logo():
    c = Canvas(BG)
    synthwave(c, horizon=1560, sun_cy=1300, sun_r=330)
    c.text("LAVENDER", 380, 20, LAV, shadow=PINK)
    c.text("OS", 560, 20, CYAN, shadow=PINK)
    c.text("REDMI NOTE 7 - LAVENDER", 2180, 5, LAV)
    return c

def img_fastboot():
    c = Canvas(BG)
    c.vgrad(0, H, (10, 4, 20), (40, 8, 50))
    for y in range(0, H, 6): c.row(y, (6, 2, 12))       # "развёртка" ЭЛТ
    c.text("FASTBOOT", 640, 18, CYAN, shadow=PINK)
    c.rect(120, 820, W - 240, 8, PINK)
    lines = [
        "> LAVENDER OS BOOTLOADER",
        "> STATE: UNLOCKED",
        "> DEVICE: REDMI NOTE 7",
        "> USB: WAITING FOR HOST...",
        "> FASTBOOT FLASH ANYTHING",
        "> NO WARRANTY. NO FEAR.",
    ]
    for i, l in enumerate(lines):
        c.text(l, 960 + i * 80, 5, LAV if i % 2 == 0 else (170, 140, 220), x=120)
    c.text(">", 960 + len(lines) * 80, 5, PINK, x=120)
    c.rect(120 + 6 * 5 * 2, 960 + len(lines) * 80, 25, 35, PINK)  # курсор
    c.text("VOL- + POWER", 2060, 5, (120, 90, 160))
    return c

def img_destroyed():
    c = Canvas((0, 0, 0))
    for y in range(0, H, 6): c.row(y, (14, 0, 0))
    sc = 34
    c.bitmap(SKULL, (W - 13 * sc) // 2, 520, sc, (230, 30, 50))
    c.text("SYSTEM", 1130, 16, (255, 255, 255), shadow=(160, 0, 20))
    c.text("DESTROYED", 1290, 16, (255, 255, 255), shadow=(160, 0, 20))
    c.text("GG WP", 1560, 12, (230, 30, 50))
    c.text("PRESS POWER TO SHUTDOWN", 2000, 5, (150, 150, 150))
    return c

def to_bmp_pixels(c):
    out = bytearray(PIX)
    rb = W * 3
    for y in range(H):
        src = c.b[y * rb:(y + 1) * rb]
        row = bytearray(src)
        row[0::3], row[2::3] = src[2::3], src[0::3]
        o = (H - 1 - y) * rb
        out[o:o + rb] = row
    return bytes(out)

def png(path, c, step=4):
    rows = []
    for y in range(0, H, step):
        r = c.b[y * W * 3:(y + 1) * W * 3]
        rows.append(b'\0' + b''.join(r[x * 3:x * 3 + 3] for x in range(0, W, step)))
    def ch(t, b): return struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t + b))
    w, h = len(range(0, W, step)), len(rows)
    open(path, 'wb').write(b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
                           + ch(b'IDAT', zlib.compress(b''.join(rows), 6)) + ch(b'IEND', b''))

def main():
    os.makedirs(OUT, exist_ok=True)
    d = bytearray(open(SRC, 'rb').read())
    assert d[:4] == b'DDPH'
    for off in OFFSETS:
        assert d[off:off + 2] == b'BM' and struct.unpack_from('<iiH', d, off + 18) == (W, H, 1)
    logo = img_logo()
    imgs = [logo, img_fastboot(), img_destroyed(), logo]
    for i, (off, c) in enumerate(zip(OFFSETS, imgs)):
        d[off + HDR:off + HDR + PIX] = to_bmp_pixels(c)
        png(os.path.join(OUT, f"preview{i}.png"), c)
    for off in OFFSETS:                      # заголовки следующих BMP не задеты
        assert d[off:off + 2] == b'BM'
    open(os.path.join(OUT, "splash_lavender.img"), 'wb').write(d)
    print("ok", len(d))

if __name__ == '__main__':
    main()
