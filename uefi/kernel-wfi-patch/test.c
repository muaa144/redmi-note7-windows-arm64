#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "lav_table.h"
extern void call_blob(void *loader, uint64_t sentinel, uint64_t out[2]);
static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint16_t rd16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }
int main(int argc, char **argv) {
    FILE *f = fopen(argv[1], "rb"); fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *file = malloc(n); if (fread(file, 1, n, f) != (size_t)n) return 2; fclose(f);
    uint32_t pe = rd32(file + 0x3C);
    uint16_t nsec = rd16(file + pe + 6), opt = rd16(file + pe + 20);
    uint32_t size = rd32(file + pe + 24 + 56), hdrs = rd32(file + pe + 24 + 60);
    uint8_t *img = aligned_alloc(4096, (size + 4095) & ~4095u); memset(img, 0, size);
    memcpy(img, file, hdrs);
    const uint8_t *sh = file + pe + 24 + opt;
    for (int i = 0; i < nsec; i++, sh += 40) {
        uint32_t vs = rd32(sh + 8), va = rd32(sh + 12), rs = rd32(sh + 16), rp = rd32(sh + 20);
        uint32_t c = rs < vs ? rs : vs; if (!vs) c = rs;
        memcpy(img + va, file + rp, c);
    }
    int mode = argc > 2 ? atoi(argv[2]) : 0;          // 1 = corrupt one expected word (other build)
    if (mode == 1) img[0x9b4f30] ^= 1;
    uint8_t *orig = malloc(size); memcpy(orig, img, size);
    uint8_t *lb = calloc(1, 0x100), *k1 = calloc(1, 0x100);
    void **head = (void **)(lb + 0x10);
    head[0] = k1; head[1] = k1; ((void **)k1)[0] = head; ((void **)k1)[1] = head;
    *(void **)(k1 + 0x30) = img;  *(uint32_t *)(k1 + 0x40) = size;
    uint64_t out[2] = {0, 0};
    call_blob(lb, 0x1122334455667788ull, out);
    static const uint32_t wfi[] = {0x200248, 0x2039b0, 0x380e10, 0x3814ec, 0x44e890, 0x4df144, 0x4e00b8};
    int changed = 0, bad = 0, ntab = sizeof(lav_table) / sizeof(lav_table[0]);
    for (uint32_t o = 0; o < size; o += 4) {
        uint32_t a = rd32(orig + o), b = rd32(img + o);
        if (a == b) continue;
        changed++;
        int ok = 0;
        for (int k = 0; k < 7; k++) if (wfi[k] == o && a == 0xD503207F && b == 0xD503201F) ok = 1;
        if (mode == 0) for (int k = 0; k < ntab; k++) if (lav_table[k][0] == o && (lav_table[k][1] == a || (a == 0xD503207F && lav_table[k][1] == 0xD503201F)) && lav_table[k][2] == b) ok = 1;
        if (!ok) { bad++; printf("  UNEXPECTED change at 0x%06x: %08x -> %08x\n", o, a, b); }
    }
    int tabchg = 0; for (int k = 0; k < ntab; k++) { int w = 0; for (int q = 0; q < 7; q++) if (wfi[q] == lav_table[k][0]) w = 1; if (lav_table[k][1] != lav_table[k][2] && !w) tabchg++; }
    int expect = 7 + (mode == 0 ? tabchg : 0);
    printf("mode %d: words changed %d (expected %d), unexpected %d, x0 %s, x1 %s\n", mode, changed, expect, bad,
           out[0] == (uint64_t)lb ? "kept" : "LOST", out[1] == 0x1122334455667788ull ? "kept" : "LOST");
    int pass = changed == expect && !bad && out[0] == (uint64_t)lb && out[1] == 0x1122334455667788ull;
    printf("RESULT: %s\n", pass ? "PASS" : "FAIL");
    return !pass;
}
