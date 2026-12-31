/* GS pages contain 32 256-byte blocks. These bit permutations implement the
   layouts in PCSX2 GSLocalMemory / GSTables (GPL-3.0+, PCSX2 Dev Team).
   Pixel addresses are in bits, including the high-byte indexed formats. */
#include <string.h>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif
#include "gs.h"

/* Conservative physical 8 KB page coverage, including unaligned base pointers
   and VRAM wrap. Z's block XOR changes only bits within a physical page. */
void gs_mark_pages(uint32_t pages[16], unsigned psm, unsigned bp, unsigned bw,
                   unsigned x0, unsigned y0, unsigned x1, unsigned y1)
{
    unsigned pw = psm == 19 || psm == 20 ? 128 : 64;
    unsigned ph = psm == 19 ? 64 : psm == 20 ? 128 : (psm & 7) == 2 ? 64 : 32;
    for (unsigned y = y0 / ph; y <= y1 / ph; y++)
        for (unsigned x = x0 / pw; x <= x1 / pw; x++) {
            unsigned block = bp + (y * (bw * 64 / pw) + x) * 32;
            unsigned first = (block / 32) & 511, last = ((block + 31) / 32) & 511;
            pages[first / 32] |= 1u << (first & 31);
            pages[last / 32] |= 1u << (last & 31);
        }
}

unsigned gs_bits_per_pixel(unsigned psm)
{
    switch (psm) {
    case GS_PSMCT24: case GS_PSMZ24: return 24;
    case GS_PSMCT16: case GS_PSMCT16S: case GS_PSMZ16: case GS_PSMZ16S: return 16;
    case GS_PSMT8: case GS_PSMT8H: return 8;
    case GS_PSMT4: case GS_PSMT4HL: case GS_PSMT4HH: return 4;
    default: return 32;
    }
}

/* Inlined with a constant psm by gs_write_pixels, so its page sizes become shifts. */
static inline __attribute__((always_inline)) uint32_t pixel_address(unsigned psm, unsigned bp, unsigned bw,
                                                                    unsigned x, unsigned y)
{
    unsigned page_w = 64, page_h = 32, block, column, bits = 32, high = 0;
    unsigned bx, by, px, py;
    static const unsigned block16s[8][4] = {
        {0,2,16,18}, {1,3,17,19}, {8,10,24,26}, {9,11,25,27},
        {4,6,20,22}, {5,7,21,23}, {12,14,28,30}, {13,15,29,31}
    };
    if (psm == GS_PSMT8 || psm == GS_PSMT4) {
        page_w = 128;
        page_h = psm == GS_PSMT8 ? 64 : 128;
    } else if ((psm & 7) == 2)
        page_h = 64;
    px = x % page_w;
    py = y % page_h;
    if (psm == GS_PSMT8) {
        bits = 8;
        bx = px / 16; by = py / 16;
        block = (bx & 1) | (by & 1) << 1 | (bx & 2) << 1 | (by & 2) << 2 | (bx & 4) << 2;
        column = (px & 1) << 2 | (px & 2) << 3 | (px & 4) << 3 | (px & 8) >> 2 |
                 (py & 1) << 3 | (py & 2) >> 1 | (py & 4) << 4 | (py & 8) << 4;
        column ^= ((py >> 1 ^ py >> 2) & 1) << 5;
    } else if (psm == GS_PSMT4) {
        bits = 4;
        bx = px / 32; by = py / 16;
        block = (by & 1) | (bx & 1) << 1 | (by & 2) << 1 | (bx & 2) << 2 | (by & 4) << 2;
        column = (px & 1) << 3 | (px & 2) << 4 | (px & 4) << 4 | (px & 8) >> 2 |
                 (px & 16) >> 2 | (py & 1) << 4 | (py & 2) >> 1 | (py & 4) << 5 | (py & 8) << 5;
        column ^= ((py >> 1 ^ py >> 2) & 1) << 6;
    } else if ((psm & 7) == 2) {
        bits = 16;
        bx = px / 16; by = py / 8;
        block = psm & 8 ? block16s[by][bx] :
            (by & 1) | (bx & 1) << 1 | (by & 2) << 1 | (bx & 2) << 2 | (by & 4) << 2;
        column = (px & 1) << 1 | (px & 2) << 2 | (px & 4) << 2 | (px & 8) >> 3 |
                 (py & 1) << 2 | (py & 6) << 4;
    } else {
        bx = px / 8; by = py / 8;
        block = (bx & 1) | (by & 1) << 1 | (bx & 2) << 1 | (by & 2) << 2 | (bx & 4) << 2;
        column = (px & 1) | (px & 6) << 1 | (py & 1) << 1 | (py & 6) << 3;
        if (psm == GS_PSMT8H || psm == GS_PSMT4HL) high = 24;
        if (psm == GS_PSMT4HH) high = 28;
    }
    block += bp + ((y / page_h) * (bw * 64 / page_w) + x / page_w) * 32;
    if ((psm & 0x30) == 0x30)
        block ^= 0x18;  /* Z's XOR applies after adding the base pointer. */
    return (block * 2048 + column * bits + high) & (GS_VRAM_SIZE * 8 - 1);
}

uint32_t gs_pixel_address(unsigned psm, unsigned bp, unsigned bw, unsigned x, unsigned y)
{
    return pixel_address(psm, bp, bw, x, y);
}

uint32_t gs_image_pixel(const uint32_t *vram, unsigned psm, unsigned bp, unsigned bw, unsigned x, unsigned y)
{
    unsigned a = gs_pixel_address(psm, bp, bw, x, y), bits = gs_bits_per_pixel(psm);
    return (vram[a >> 5] >> (a & 31)) & (bits == 32 ? UINT32_MAX : (1u << bits) - 1);
}

void gs_image_rect(const uint32_t *vram, unsigned psm, unsigned bp, unsigned bw, unsigned w, unsigned h, uint32_t *out)
{
    if ((psm & 0x30) == 0x30) {  /* Z's XOR comes after the base: not a column's part and a row's */
        for (unsigned y = 0; y < h; y++)
            for (unsigned x = 0; x < w; x++) *out++ = gs_image_pixel(vram, psm, bp, bw, x, y);
        return;
    }
    /* Inside a page a pixel's address is its column's bits ^ its row's (pixel_address): one page's
       columns and each row's start are all there is to work out. */
    const unsigned page_w = psm == GS_PSMT8 || psm == GS_PSMT4 ? 128 : 64, bits = gs_bits_per_pixel(psm);
    const uint32_t mask = bits == 32 ? UINT32_MAX : (1u << bits) - 1, wrap = GS_VRAM_SIZE * 8 - 1;
    const unsigned page_h = psm == GS_PSMT8 ? 64 : psm == GS_PSMT4 ? 128 : (psm & 7) == 2 ? 64 : 32;
    uint32_t column[128];
    for (unsigned x = 0; x < page_w; x++) column[x] = pixel_address(psm, 0, bw, x, 0);
    for (unsigned y = 0; y < h; y++) {
        const uint32_t row = pixel_address(psm, 0, bw, 0, y % page_h) ^ column[0];
        uint32_t page = (bp + y / page_h * (bw * 64 / page_w) * 32) * 2048;
        for (unsigned x = 0; x < w; x += page_w, page += 32 * 2048)
            for (unsigned i = 0, n = w - x < page_w ? w - x : page_w; i < n; i++) {
                const uint32_t a = (page + (column[i] ^ row)) & wrap;
                *out++ = (vram[a >> 5] >> (a & 31)) & mask;
            }
    }
}

#ifdef __ARM_NEON
/* gs_image_rect for PSMT8 and PSMT4, a byte a pixel: a block (16 x 16, or 32 x 16 of 4 bits) at a time. Four rows
   lie in 64 bytes, each of them in the first or last halves of its four quads: pixel_address's bits, as a table. 0: another format. */
int gs_image_bytes(const uint32_t *vram, unsigned psm, unsigned bp, unsigned bw, unsigned w, unsigned h, uint8_t *out)
{
    if (psm != GS_PSMT8 && psm != GS_PSMT4) return 0;
    const int four = psm == GS_PSMT4;
    const unsigned bw_px = four ? 32 : 16;
    uint8x8_t table[2][2][4];   /* turned, the other bytes (PSMT8), eight pixels each */
    for (unsigned turned = 0; turned < 2; turned++)
        for (unsigned odd = 0; odd < 2; odd++)
            for (unsigned part = 0; part < 4; part++) {
                uint8_t at[8];
                for (unsigned i = 0; i < 8; i++)
                    at[i] = (uint8_t)(((i >> 1 & 1) | ((i >> 2) ^ turned) << 1) << 3 | (i & 1) << 2 | (four ? part : (part & 1) << 1 | odd));
                table[turned][odd][part] = vld1_u8(at);
            }
    for (unsigned y0 = 0; y0 < h; y0 += 16)
        for (unsigned x0 = 0; x0 < w; x0 += bw_px) {
            const uint8_t *const block = (const uint8_t *)vram + (pixel_address(psm, bp, bw, x0, y0) >> 3);
            const unsigned rows = h - y0 < 16 ? h - y0 : 16, across = w - x0 < bw_px ? w - x0 : bw_px;
            uint8_t edge[32];
#ifdef __arm__
            for (unsigned i = 0; i < 256; i += 32) __builtin_prefetch(block + 256 + i);
#endif
            for (unsigned y = 0; y < rows; y++) {
                const uint8_t *const from = block + (y >> 2) * 64 + (y & 1) * 8;
                const uint8x8x4_t half = {{vld1_u8(from), vld1_u8(from + 16), vld1_u8(from + 32), vld1_u8(from + 48)}};
                const unsigned odd = y >> 1 & 1;
                const uint8x8_t *const t = table[(y >> 1 ^ y >> 2) & 1][four ? 0 : odd];
                uint8_t *const line = out + (size_t)(y0 + y) * w + x0, *const to = across == bw_px ? line : edge;
                uint8x16_t a = vcombine_u8(vtbl4_u8(half, t[0]), vtbl4_u8(half, t[1]));
                if (four) {
                    uint8x16_t b = vcombine_u8(vtbl4_u8(half, t[2]), vtbl4_u8(half, t[3]));
                    a = odd ? vshrq_n_u8(a, 4) : vandq_u8(a, vdupq_n_u8(15));
                    b = odd ? vshrq_n_u8(b, 4) : vandq_u8(b, vdupq_n_u8(15));
                    vst1q_u8(to + 16, b);
                }
                vst1q_u8(to, a);
                if (to == edge) memcpy(line, edge, across);
            }
        }
    return 1;
}
#endif

uint32_t gs_read_pixel(const Gs *g, unsigned psm, unsigned bp, unsigned bw, unsigned x, unsigned y)
{
#ifdef GS_KNOWN_UPLOADS
    if (gs_waiting_pages) gs_settle_page((Gs *)g, gs_pixel_address(psm, bp, bw, x, y) / (8192 * 8));
#endif
    return gs_image_pixel(g->vram, psm, bp, bw, x, y);
}

static inline __attribute__((always_inline)) void write_pixel(Gs *g, unsigned psm, unsigned bp, unsigned bw,
                                                              unsigned x, unsigned y, uint32_t value)
{
    unsigned a = pixel_address(psm, bp, bw, x, y), bits = gs_bits_per_pixel(psm);
    uint32_t mask = bits == 32 ? UINT32_MAX : (1u << bits) - 1;
    unsigned page = a / (8192 * 8), bit = 1u << (page & 31);
    if (!(g->host_dirty[page / 32] & bit) && g->sync_range)
        g->sync_range(g, page * 8192, 8192);
    if ((psm == GS_PSMT8H || psm == GS_PSMT4HL || psm == GS_PSMT4HH) && g->write_high)
        g->write_high(g, a, value, mask);
    g->host_dirty[page / 32] |= bit;
    g->page_writes[page & 511]++;
    gs_settle_page(g, page);
    uint32_t *word = &g->vram[a >> 5];
    *word = (*word & ~(mask << (a & 31))) | ((value & mask) << (a & 31));
    g->pixels_written++;
}

void gs_write_pixel(Gs *g, unsigned psm, unsigned bp, unsigned bw, unsigned x, unsigned y, uint32_t value)
{
    write_pixel(g, psm, bp, bw, x, y, value);
}

/* Host-to-local transfer of whole pixels, packed as the GIF carries them (4-bit low nibble first,
   24-bit in three bytes): pixel k of the transfer goes to (x0 + k % width, y0 + k / width), wrapped
   at 2048, starting at k = first. The same writes, in the same order, as gs_write_pixel per pixel;
   the format is a constant in each loop so the address arithmetic specializes. */
#define WRITE_PIXELS(PSM, BITS)                                                                          \
    for (unsigned i = 0; i < count; i++) {                                                             \
        uint32_t v = BITS == 32 ? (uint32_t)data[0] | (uint32_t)data[1] << 8 | (uint32_t)data[2] << 16 | \
                                  (uint32_t)data[3] << 24                                              \
                   : BITS == 24 ? (uint32_t)data[0] | (uint32_t)data[1] << 8 | (uint32_t)data[2] << 16 \
                   : BITS == 16 ? (uint32_t)data[0] | (uint32_t)data[1] << 8                           \
                   : BITS == 8 ? data[0] : (i & 1 ? data[0] >> 4 : data[0] & 15u);                     \
        data += BITS == 4 ? (i & 1) : BITS / 8;                                                        \
        write_pixel(g, PSM, bp, bw, x & 2047, y & 2047, v);                                            \
        if (++x == x_end) x = x0, y++;                                                                 \
    }
/* PSMCT32 from a page-aligned base pointer (the game's texture uploads): the pixels of a row
   inside one 64-pixel page column all land in one physical page, so a run of them is synced,
   marked and counted once, then stored at pixel_address's word offsets (block and column bits
   of x and y, separately). The same words, counters and sync_range calls, in the same order, as
   write_pixel per pixel. */
static void write_ct32(Gs *g, unsigned bp, unsigned bw, unsigned x0, unsigned y0, unsigned width, unsigned first,
                       unsigned count, const uint8_t *data)
{
    unsigned x = x0 + first % width, y = y0 + first / width, x_end = x0 + width;
    while (count) {
        unsigned px = x & 2047, py = y & 2047, n = 64 - px % 64;
        if (n > x_end - x) n = x_end - x;
        if (n > count) n = count;
        unsigned page = (bp / 32 + (py / 32) * bw + px / 64) & 511, bit = 1u << (page & 31);
        if (!(g->host_dirty[page / 32] & bit) && g->sync_range)
            g->sync_range(g, page * 8192, 8192);
        gs_settle_page(g, page);
        g->host_dirty[page / 32] |= bit;
        g->page_writes[page] += n;
        g->pixels_written += n;
        unsigned r = py % 32;
        uint32_t *row = &g->vram[page * 2048 + ((r & 8) << 4 | (r & 16) << 5 | (r & 1) << 1 | (r & 6) << 3)];
        static const uint16_t ct32_block[8] = {0, 64, 256, 320, 1024, 1088, 1280, 1344};
        static const uint16_t ct32_col[64] = {
            0, 1, 4, 5, 8, 9, 12, 13,  64, 65, 68, 69, 72, 73, 76, 77,
            256, 257, 260, 261, 264, 265, 268, 269,  320, 321, 324, 325, 328, 329, 332, 333,
            1024, 1025, 1028, 1029, 1032, 1033, 1036, 1037,  1088, 1089, 1092, 1093, 1096, 1097, 1100, 1101,
            1280, 1281, 1284, 1285, 1288, 1289, 1292, 1293,  1344, 1345, 1348, 1349, 1352, 1353, 1356, 1357
        };
        unsigned c = px & 63, rem = n;
#ifdef __arm__
        /* two rows share their lines: the first asks for the next two's, which are in no cache (GS memory is twice the Vita's) */
        const uint32_t *const after = !(r & 1) && r < 30 && n >= 16
            ? &g->vram[page * 2048 + (((r + 2) & 8) << 4 | ((r + 2) & 16) << 5 | ((r + 2) & 6) << 3)] : NULL;
#endif
        while (rem && (c & 7)) {
            uint32_t v; memcpy(&v, data, 4);
            row[ct32_col[c++]] = v; data += 4; rem--;
        }
        while (rem >= 8) {
            uint32_t *dst = row + ct32_block[c >> 3];
#ifdef __arm__
            __builtin_prefetch(data + 192);
            if (after) { __builtin_prefetch(after + ct32_block[c >> 3], 1); __builtin_prefetch(after + ct32_block[c >> 3] + 8, 1); }
#endif
#ifdef __ARM_NEON
            uint8x16_t p0 = vld1q_u8(data), p1 = vld1q_u8(data + 16);
            vst1_u8((uint8_t *)(dst + 0), vget_low_u8(p0));
            vst1_u8((uint8_t *)(dst + 4), vget_high_u8(p0));
            vst1_u8((uint8_t *)(dst + 8), vget_low_u8(p1));
            vst1_u8((uint8_t *)(dst + 12), vget_high_u8(p1));
#else
            memcpy(dst + 0, data + 0, 8);
            memcpy(dst + 4, data + 8, 8);
            memcpy(dst + 8, data + 16, 8);
            memcpy(dst + 12, data + 24, 8);
#endif
            data += 32; c += 8; rem -= 8;
        }
        while (rem) {
            uint32_t v; memcpy(&v, data, 4);
            row[ct32_col[c++]] = v; data += 4; rem--;
        }
        count -= n;
        if ((x += n) == x_end) x = x0, y++;
    }
}

#ifdef GS_KNOWN_UPLOADS
#include "known_uploads.inc"
#endif

void gs_write_pixels(Gs *g, unsigned psm, unsigned bp, unsigned bw, unsigned x0, unsigned y0, unsigned width,
                     unsigned first, unsigned count, const uint8_t *data)
{
    unsigned x = x0 + first % width, y = y0 + first / width, x_end = x0 + width;
    switch (psm) {
    case GS_PSMCT32:
        if (!(bp % 32)) { write_ct32(g, bp, bw, x0, y0, width, first, count, data); break; }
        WRITE_PIXELS(GS_PSMCT32, 32) break;
    case GS_PSMCT24: WRITE_PIXELS(GS_PSMCT24, 24) break;
    case GS_PSMCT16: WRITE_PIXELS(GS_PSMCT16, 16) break;
    case GS_PSMCT16S: WRITE_PIXELS(GS_PSMCT16S, 16) break;
    case GS_PSMT8: WRITE_PIXELS(GS_PSMT8, 8) break;
    case GS_PSMT4: WRITE_PIXELS(GS_PSMT4, 4) break;
    case GS_PSMT8H: WRITE_PIXELS(GS_PSMT8H, 8) break;
    case GS_PSMT4HL: WRITE_PIXELS(GS_PSMT4HL, 4) break;
    case GS_PSMT4HH: WRITE_PIXELS(GS_PSMT4HH, 4) break;
    case GS_PSMZ32: WRITE_PIXELS(GS_PSMZ32, 32) break;
    case GS_PSMZ24: WRITE_PIXELS(GS_PSMZ24, 24) break;
    case GS_PSMZ16: WRITE_PIXELS(GS_PSMZ16, 16) break;
    case GS_PSMZ16S: WRITE_PIXELS(GS_PSMZ16S, 16) break;
    default: {
        unsigned bits = gs_bits_per_pixel(psm);
        if (bits == 32) { WRITE_PIXELS(psm, 32) }
        else if (bits == 24) { WRITE_PIXELS(psm, 24) }
        else if (bits == 16) { WRITE_PIXELS(psm, 16) }
        else if (bits == 8) { WRITE_PIXELS(psm, 8) }
        else { WRITE_PIXELS(psm, 4) }
    }
    }
}
#undef WRITE_PIXELS

uint32_t gs_color(uint32_t value, unsigned psm, uint64_t texa)
{
    if ((psm & 7) == 2) {
        unsigned alpha = value & 0x8000 ? (unsigned)(texa >> 32) & 255 : (unsigned)texa & 255;
        if ((texa & 0x8000) && value == 0) alpha = 0;
        return (value & 31) << 3 | (value & 0x3E0) << 6 | (value & 0x7C00) << 9 | alpha << 24;
    }
    if ((psm & 7) == 1)
        return value | ((texa & 0x8000) && !value ? 0 : (uint32_t)(texa & 255) << 24);
    return value;
}
