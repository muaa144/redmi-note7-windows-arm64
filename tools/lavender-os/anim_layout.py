"""Общая раскладка анимации в хвосте раздела splash (используют build.py и make_anim.py)."""
import os, struct

HERE = os.path.dirname(os.path.abspath(__file__))
GPT = os.path.join(HERE, "..", "backup", "gpt_primary.bin")

AW, AH, SCALE = 270, 585, 4            # кадр 270x585, растягивается в 4 раза = 1080x2340
NFRAMES = 48
FRAME_BYTES = AW * AH * 4              # RGBA
TAIL_OFF = 0x1D00000                   # смещение внутри splash (после 4 BMP, там нули)
HDR_BYTES = 4096
MAGIC = b"LAVANIM1"
DELAY_NS = 50_000_000                  # 20 fps
PART_BYTES = 64 * 1024 * 1024

def splash_start_bytes():
    d = open(GPT, 'rb').read()
    assert d[512:520] == b'EFI PART'
    n, sz = struct.unpack_from('<II', d, 512 + 80)
    for i in range(n):
        e = d[1024 + i * sz:1024 + (i + 1) * sz]
        if e[56:128].decode('utf-16le').rstrip('\0') == 'splash':
            return struct.unpack_from('<Q', e, 32)[0] * 512
    raise SystemExit("splash не найден в GPT")

assert TAIL_OFF + HDR_BYTES + NFRAMES * FRAME_BYTES <= PART_BYTES
