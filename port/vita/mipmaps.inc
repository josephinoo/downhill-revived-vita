/* Smaller copies of an indexed picture (gxm_render.c view_send), for the GPU to draw from afar without glitter.
   All levels share one palette: the colours in between go into entries no pixel uses, the rest become the nearest. */
#include <arm_neon.h>

/* The levels under a w x h one that the GPU has rows for: both sides a power of two, none under 8 (a row's alignment). */
static unsigned mip_levels(uint32_t w, uint32_t h)
{
    unsigned n = 0;
    if (w & (w - 1) || h & (h - 1)) return 0;
    while (w >= 16 && h >= 16) { w /= 2; h /= 2; n++; }
    return n;
}
static size_t mip_bytes(uint32_t w, uint32_t h, unsigned levels)
{
    size_t n = 0;
    for (unsigned i = 1; i <= levels; i++) n += (size_t)(w >> i) * (h >> i);
    return n;
}

typedef struct MipPalette { uint8_t channel[4][256]; uint16_t known[1024]; uint32_t known_for[1024]; } MipPalette;

/* The entry nearest to c, and how far off (the four channels' differences added). */
static unsigned mip_nearest(const MipPalette *m, uint32_t c, unsigned *off)
{
    const uint8x8_t want[4] = {vdup_n_u8(c), vdup_n_u8(c >> 8), vdup_n_u8(c >> 16), vdup_n_u8(c >> 24)};
    uint16x8_t best = vdupq_n_u16(0xFFFF), where = vdupq_n_u16(0);
    static const uint16_t first[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    uint16x8_t at = vld1q_u16(first);
    for (unsigned i = 0; i < 256; i += 8) {
        uint16x8_t d = vabdl_u8(vld1_u8(m->channel[0] + i), want[0]);
        for (int k = 1; k < 4; k++) d = vabal_u8(d, vld1_u8(m->channel[k] + i), want[k]);
        const uint16x8_t less = vcltq_u16(d, best);
        best = vbslq_u16(less, d, best);
        where = vbslq_u16(less, at, where);
        at = vaddq_u16(at, vdupq_n_u16(8));
    }
    uint16_t b[8], w[8];
    vst1q_u16(b, best); vst1q_u16(w, where);
    unsigned k = 0;
    for (unsigned i = 1; i < 8; i++) if (b[i] < b[k]) k = i;
    *off = b[k];
    return w[k];
}
static void mip_entry(MipPalette *m, uint32_t *palette, unsigned i, uint32_t c)
{
    palette[i] = c;
    for (int k = 0; k < 4; k++) m->channel[k][i] = c >> (8 * k);
}

/* Four pixels as one; a colour counts as much as its alpha, or a leaf's edge takes the unseen colour around it. */
static uint32_t mip_mix(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    if (a == b && a == c && a == d) return a;
    const uint32_t p[4] = {a, b, c, d};
    uint32_t alpha = 0, sum[3] = {0, 0, 0};
    for (int i = 0; i < 4; i++) alpha += p[i] >> 24;
    for (int i = 0; i < 4; i++)
        for (int k = 0; k < 3; k++) sum[k] += (p[i] >> (8 * k) & 255) * (alpha ? p[i] >> 24 : 1);
    const uint32_t by = alpha ? alpha : 4;
    return (sum[0] + by / 2) / by | (sum[1] + by / 2) / by << 8 | (sum[2] + by / 2) / by << 16 | (alpha + 2) / 4 << 24;
}

/* data: 256 colours, w x h bytes, and room for mip_bytes(): the levels under them, made here. 0: no memory. */
static int mip_make(uint32_t *data, uint32_t w, uint32_t h, unsigned levels)
{
    MipPalette *m = malloc(sizeof *m);
    uint32_t *colours = malloc((size_t)w * h / 4 * sizeof *colours);
    if (!m || !colours) { free(m); free(colours); return 0; }
    const uint8_t *from = (const uint8_t *)(data + 256);
    uint8_t *to = (uint8_t *)(data + 256) + (size_t)w * h, used[256] = {0};
    for (size_t i = 0; i < (size_t)w * h; i++) used[from[i]] = 1;
    /* an entry of no use looks like a used one until it gets a colour, so that none is chosen by chance */
    for (unsigned i = 0; i < 256; i++) mip_entry(m, data, i, data[used[i] ? i : from[0]]);
    memset(m->known, 0, sizeof m->known);
    unsigned spare = 0;
    for (unsigned level = 0; level < levels; level++) {
        const uint32_t nw = w / 2, nh = h / 2;
        for (uint32_t y = 0; y < nh; y++)
            for (uint32_t x = 0; x < nw; x++) {
                const size_t at = (size_t)y * 2 * w + x * 2;
                const uint32_t c = level ? mip_mix(colours[at], colours[at + 1], colours[at + w], colours[at + w + 1])
                    : mip_mix(data[from[at]], data[from[at + 1]], data[from[at + w]], data[from[at + w + 1]]);
                const uint32_t near = c & 0xFCFCFCFCu, slot = near * 0x9E3779B1u >> 22;
                if (!m->known[slot] || m->known_for[slot] != near) {
                    unsigned off, best = mip_nearest(m, c, &off);
                    if (off > 12) {
                        while (spare < 256 && used[spare]) spare++;
                        if (spare < 256) { used[best = spare] = 1; mip_entry(m, data, best, c); }
                    }
                    m->known[slot] = (uint16_t)(best + 1); m->known_for[slot] = near;
                }
                colours[(size_t)y * nw + x] = c;   /* read ahead of where it is written */
                *to++ = (uint8_t)(m->known[slot] - 1);
            }
        w = nw; h = nh;
    }
    free(m); free(colours);
    return 1;
}
