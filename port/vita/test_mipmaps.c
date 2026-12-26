/* mipmaps.inc: cc -O2 -fsanitize=address -o t test_mipmaps.c && ./t (any ARM with NEON) */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "mipmaps.inc"

#define CHECK(x) do { if (!(x)) { printf("test_mipmaps: line %d: %s\n", __LINE__, #x); return 1; } } while (0)
static uint32_t *picture(uint32_t w, uint32_t h) { return calloc(1, 1024 + w * h + mip_bytes(w, h, mip_levels(w, h))); }

int main(void)
{
    CHECK(mip_levels(8, 64) == 0 && mip_levels(16, 64) == 1 && mip_levels(128, 128) == 4 && mip_levels(48, 64) == 0);
    CHECK(mip_bytes(64, 32, 2) == 32 * 16 + 16 * 8);
    /* two colours in turn become the one between them, and the picture itself stays */
    uint32_t *d = picture(32, 32); uint8_t *p = (uint8_t *)(d + 256);
    d[0] = 0xFF000000u; d[1] = 0xFFC8C8C8u;
    for (int i = 0; i < 1024; i++) p[i] = i & 1;
    CHECK(mip_make(d, 32, 32, mip_levels(32, 32)));
    for (int i = 0; i < 1024; i++) CHECK(p[i] == (i & 1));
    CHECK(d[0] == 0xFF000000u && d[1] == 0xFFC8C8C8u);
    for (int i = 1024; i < 1024 + 256 + 64; i++) CHECK(d[p[i]] == 0xFF646464u);
    free(d);
    /* an unseen colour does not come in */
    d = picture(16, 16); p = (uint8_t *)(d + 256);
    d[0] = 0x00FFFFFFu; d[1] = 0x80102030u;
    for (int i = 0; i < 256; i++) p[i] = i & 1;
    CHECK(mip_make(d, 16, 16, 1));
    for (int i = 256; i < 320; i++) CHECK(d[p[i]] == 0x40102030u);
    free(d);
    /* a full palette: each pixel near what it should be, none of those in use changed */
    d = picture(128, 128); p = (uint8_t *)(d + 256);
    uint32_t before[256];
    for (int i = 0; i < 256; i++) before[i] = d[i] = 0x80000000u | i | i << 8 | (255 - i) << 16;
    for (int y = 0; y < 128; y++) for (int x = 0; x < 128; x++) p[y * 128 + x] = (uint8_t)(x + y);
    const clock_t began = clock();
    CHECK(mip_make(d, 128, 128, 4));
    const double ms = (clock() - began) * 1000.0 / CLOCKS_PER_SEC;
    CHECK(!memcmp(before, d, 255 * 4));   /* x + y never reaches 255: that entry is spare */
    for (int y = 0; y < 64; y++) for (int x = 0; x < 64; x++) {
        const int sum = 2 * x + 2 * y;
        if ((sum & 255) < 254) CHECK(abs((int)(d[p[16384 + y * 64 + x]] & 255) - ((sum & 255) + 1)) <= 4);
    }
    free(d);
    printf("test_mipmaps: ok (128 x 128 in %.2f ms)\n", ms);
    return 0;
}
