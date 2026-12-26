/* unpack_neon.inc against the VIF's rules, vector by vector: cc -O2 -o t test_unpack.c && ./t (any ARM with NEON) */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "unpack_neon.inc"
int main(void)
{
    static uint32_t a[4096], b[4096];
    unsigned done = 0, of[32] = {0}, small[32] = {0};
    for (unsigned t = 0; t < 400000; t++) {
        srand(t);
        static const uint8_t masks[] = {0xF0, 0x50, 0xA0, 0x60, 0x90, 0xFC, 0xF3, 0xCF, 0x3F, 0x00, 0x55};
        const uint32_t cmd = rand() & 31, usn = rand() & 1, mask = masks[rand() % 11], vectors = 1 + rand() % 60, addr = rand() % 1100,
                       stride = 1 + rand() % 6, bits = (cmd & 3) == 3 ? 16 : 32 >> (cmd & 3), count = (cmd & 3) == 3 ? 1 : (cmd >> 2 & 3) + 1;
        const uint32_t row[4] = {(uint32_t)rand(), (uint32_t)rand(), (uint32_t)rand(), (uint32_t)rand()}, col0 = (uint32_t)rand();
        const size_t size = (vectors * bits * count + 31) / 32 * 4;   /* on the heap: a sanitizer sees a read past it */
        uint32_t *words = malloc(size);
        for (size_t i = 0; i < size / 4; i++) words[i] = (uint32_t)rand() * 2654435761u ^ (uint32_t)rand();
        for (unsigned i = 0; i < 4096; i++) a[i] = b[i] = i * 77u + t;
        if (unpack_neon(a, 1024, addr, stride, cmd, usn, mask, row, col0, words, vectors)) {
            done++; of[cmd]++;
            for (uint32_t k = 0; k < vectors; k++) {
                uint32_t in[4] = {0}, *d = b + (addr + k * stride) % 1024 * 4;
                if ((cmd & 15) == 15) {
                    const uint32_t c = ((uint16_t *)words)[k];
                    in[0] = (c & 31) << 3; in[1] = (c >> 5 & 31) << 3; in[2] = (c >> 10 & 31) << 3; in[3] = c >> 15 << 7;
                } else for (uint32_t i = 0; i < count; i++) {
                    const uint32_t at = (k * count + i) * bits, w = words[at / 32] >> at % 32 << (32 - bits);
                    in[i] = usn ? w >> (32 - bits) : (uint32_t)((int32_t)w >> (32 - bits));
                }
                if (count == 1 && (cmd & 15) != 15) in[1] = in[2] = in[3] = in[0];
                if (count == 2) in[2] = in[0], in[3] = in[1];
                for (int i = 0; i < 4; i++) {
                    const uint32_t m = (cmd & 16) ? (mask >> 2 * i & 3) : 0;
                    if (m == 0) d[i] = in[i];
                    else if (m == 1) d[i] = row[i];
                    else if (m == 2) d[i] = col0;
                }
            }
        }
        if (vectors <= 4 && addr + (vectors - 1) * stride < 1024) {   /* the short way: the same memory, and all the words */
            static uint32_t c[4096];
            for (unsigned i = 0; i < 4096; i++) c[i] = i * 77u + t;
            const uint32_t used = unpack_small(c + addr * 4, stride * 4, cmd | 0x60, usn, mask, words, (uint32_t)(size / 4), vectors);
            if (used && (used != size / 4 || memcmp(c, b, sizeof c))) { printf("FAIL short, trial %u: command %02X\n", t, cmd); return 1; }
            if (used) small[cmd]++;
            if (used && size > 4 && unpack_small(c + addr * 4, stride * 4, cmd | 0x60, usn, mask, words, (uint32_t)(size / 4 - 1), vectors)) { puts("FAIL short: words missing"); return 1; }
        }
        if (memcmp(a, b, sizeof a)) { printf("FAIL trial %u: command %02X usn %u mask %02X, %u vectors at %u by %u\n", t, cmd, usn, mask, vectors, addr, stride); return 1; }
        free(words);
    }
    printf("unpack_neon: %u commands as the rules say; forms", done);
    for (int i = 0; i < 32; i++) if (of[i]) printf(" %02X:%u", i, of[i]);
    printf("; short 0C:%u 12:%u\n", small[0x0C], small[0x12]);
    return 0;
}
