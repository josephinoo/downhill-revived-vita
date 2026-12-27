/* known_uploads.inc: uploads that come again leave the same GS memory and counters as writing them each time, whatever is
   written or read between. cc -DGS_KNOWN_TEST -Iport/include port/gs/test_known.c port/gs/memory.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gs.h"
static Gs a, b;
static uint32_t textures[40][128 * 128];
extern unsigned gs_known_counts[4];
/* b's writes, without a's pages that wait (there is one table) */
static void plain(unsigned psm, unsigned bp, unsigned bw, unsigned x, unsigned y, unsigned w, unsigned count, const uint8_t *data)
{
    const unsigned waiting = gs_waiting_pages;
    gs_waiting_pages = 0;
    gs_write_pixels(&b, psm, bp, bw, x, y, w, 0, count, data);
    gs_waiting_pages = waiting;
}
int main(void)
{
    static const unsigned sizes[5][2] = {{64, 32}, {128, 64}, {128, 128}, {64, 64}, {256, 64}};
    unsigned random = 0x13579BDu, bad = 0;
#define RND (random = random * 1664525u + 1013904223u, random >> 8)
    for (unsigned t = 0; t < 40; t++) for (unsigned i = 0; i < 128 * 128; i++) { const unsigned low = RND; textures[t][i] = low ^ RND << 16; }
    memcpy(textures[1], textures[0], sizeof textures[0]); textures[1][5000] ^= 1;   /* nearly the same: another texture */
    memcpy(textures[6], textures[1], sizeof textures[1]);   /* two top bits, 16 words apart */
    textures[6][64] ^= 1u << 31; textures[6][80] ^= 1u << 31;
    memcpy(textures[11], textures[1], sizeof textures[1]); textures[11][64] ^= 1u << 15;   /* one bit, or the next step's top one */
    memcpy(textures[16], textures[1], sizeof textures[1]); textures[16][80] ^= 1u << 31;
    for (unsigned n = 0; n < 20000; n++) {
        const unsigned t = RND % 40, w = sizes[t % 5][0], h = sizes[t % 5][1], bw = w / 64 + RND % 3, bp = (RND % 512) * 32;
        const unsigned x = RND % 8 ? 0 : 64, y = RND % 8 ? 0 : 32;
        const uint8_t *data = (const uint8_t *)textures[t];
        const uint32_t key[4] = {0x9000000 + n % 3 * 0x8080, w * h + 26, t * 0x9E3779B1u, t};   /* as a packet sent by its address */
        gs_known_key = RND % 2 ? key : NULL;
        if (!gs_known_upload(&a, bp, bw, x, y, w, h, data)) gs_write_pixels(&a, 0, bp, bw, x, y, w, 0, w * h, data);
        plain(0, bp, bw, x, y, w, w * h, data);
        if (!(RND % 4)) {   /* a small write over whatever is there */
            const unsigned psm = RND % 2 ? 0 : 19, at = RND % 16384;
            gs_write_pixels(&a, psm, at, 1, 3, 5, 16, 0, 256, data); plain(psm, at, 1, 3, 5, 16, 256, data);
        }
        const unsigned at = RND % 16384, px = RND % 64, py = RND % 32;
        bad += !(RND % 8) && gs_read_pixel(&a, 0, at, 1, px, py) != b.vram[gs_pixel_address(0, at, 1, px, py) >> 5];
        bad += memcmp(a.page_writes, b.page_writes, sizeof a.page_writes) || a.pixels_written != b.pixels_written;
        if (n % 500 == 499) { gs_settle_all(&a); bad += memcmp(a.vram, b.vram, sizeof a.vram) != 0 || gs_waiting_pages; }
        else if (n % 50 == 49) for (unsigned page = 0; page < 512; page++)   /* what the hashes are taken from */
            bad += memcmp(gs_page_at[page] ? gs_page_at[page]->words : &a.vram[page * 2048], &b.vram[page * 2048], 8192) != 0;
    }
    printf("known uploads: %u wrong; %u KB known, %u KB written, %u pages after all, %u kept\n", bad, gs_known_counts[0], gs_known_counts[1], gs_known_counts[2], gs_known_counts[3]);
    return bad || !gs_known_counts[0] || !gs_known_counts[2];
}
