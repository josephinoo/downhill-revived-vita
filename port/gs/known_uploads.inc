/* Textures that come again (finding 299), included by memory.c. A race has more textures than GS memory holds, so the game sends
   the same ones every picture: 500 KB of them, 134 different ones in a stretch of 15,000 uploads. One that comes the second
   time is kept as its pages lie in GS memory; from then on an upload is its hash and a pointer a page. GS memory is written when
   something reads or writes such a page (gs_settle_*): nearly never, for the native renderer knows a texture by its pages' hashes. */
#include <arm_neon.h>
#include <stdlib.h>
enum { KNOWN = 1024, KNOWN_PROBES = 8, KNOWN_PAGES = 16, KNOWN_BYTES = 12 << 20 };
typedef struct { uint32_t hash[2]; uint16_t w, h, pages; uint8_t seen; uint32_t used; GsPage *page; } Known;
static Known known[KNOWN];
static uint32_t known_turn, known_bytes;
GsPage *gs_page_at[512];
unsigned gs_waiting_pages;
unsigned gs_known_counts[4];   /* KB that came again, KB written, pages written after all, textures kept: gxm_render.c's log */
const uint32_t *gs_known_key;
int gs_known_on = -1;          /* DHD_GS_KNOWN=0: off */

void gs_settle_now(Gs *g, unsigned page)
{
    GsPage *p = gs_page_at[page];
    memcpy((uint8_t *)g->vram + page * 8192, p->words, 8192);
    gs_page_at[page] = NULL;
    gs_waiting_pages--;
    gs_known_counts[2]++;
}
void gs_settle_pages(Gs *g, const uint32_t pages[16])
{
    for (unsigned page = 0; page < 512 && gs_waiting_pages; page++)
        if (pages[page / 32] >> (page & 31) & 1) gs_settle_page(g, page);
}
void gs_settle_all(Gs *g)
{
    for (unsigned page = 0; page < 512 && gs_waiting_pages; page++) gs_settle_page(g, page);
}

static void known_hash(const uint32_t *p, uint32_t words, uint32_t size, uint32_t out[2])
{
    const uint32x4_t by = vdupq_n_u32(0x01000193u);
    uint32x4_t a = {size, 1, 2, 3}, b = {4, 5, 6, 7}, c = {8, 9, 10, 11}, d = {12, 13, 14, 15}, sum = {0};
    for (const uint32_t *end = p + words; p < end; p += 16) {   /* whole pages: a multiple of 16 words */
        __builtin_prefetch(p + 64); __builtin_prefetch(p + 72);
        /* The halves swap each time, for a product never brings a word's top bits down, and the steps are summed too: without
           both, two changes in top bits cancel out (test_known.c). */
#define TURNED(v) vreinterpretq_u32_u16(vrev32q_u16(vreinterpretq_u16_u32(v)))
        a = vmlaq_u32(vld1q_u32(p), TURNED(a), by); b = vmlaq_u32(vld1q_u32(p + 4), TURNED(b), by);
        c = vmlaq_u32(vld1q_u32(p + 8), TURNED(c), by); d = vmlaq_u32(vld1q_u32(p + 12), TURNED(d), by);
        sum = vaddq_u32(vaddq_u32(sum, vaddq_u32(a, b)), vaddq_u32(c, d));
#undef TURNED
    }
    uint32_t lane[20], h = 0x811C9DC5u, k = size;
    vst1q_u32(lane, a); vst1q_u32(lane + 4, b); vst1q_u32(lane + 8, c); vst1q_u32(lane + 12, d); vst1q_u32(lane + 16, sum);
    for (unsigned i = 0; i < 20; i++) {
        h = (h ^ lane[i]) * 0x9E3779B1u; h ^= h >> 15;
        k = (k + lane[i]) * 0x85EBCA6Bu; k ^= k >> 13;
    }
    out[0] = h; out[1] = k;
}

static void known_drop(Gs *g, Known *k)
{
    if (k->page) {
        for (unsigned page = 0; page < 512; page++)
            if (gs_page_at[page] >= k->page && gs_page_at[page] < k->page + k->pages) gs_settle_page(g, page);
        free(k->page);
        known_bytes -= k->pages * sizeof(GsPage);
        gs_known_counts[3]--;
    }
    memset(k, 0, sizeof *k);
}

/* A whole CT32 upload: 1 when it is dealt with. The same counters as write_ct32. */
int gs_known_upload(Gs *g, unsigned bp, unsigned bw, unsigned x, unsigned y, unsigned w, unsigned h, const uint8_t *data)
{
    const unsigned across = w / 64, down = h / 32, pages = across * down;
    if (gs_known_on < 0) { const char *s = getenv("DHD_GS_KNOWN"); gs_known_on = !s || atoi(s); }
    if (!gs_known_on || bp % 32 || x % 64 || y % 32 || w % 64 || h % 32 || !pages || pages > KNOWN_PAGES || x + w > 2048 || y + h > 2048 ||
        ((uintptr_t)data & 3) || (down > 1 && across > bw) || down * bw > 512) return 0;
    uint32_t hash[2];
    /* a packet known by its address and hash is not read again */
    static struct { uint32_t key[4], hash[2]; } keyed[1024];
    __typeof__(keyed[0]) *const own = gs_known_key ? &keyed[(gs_known_key[0] >> 5 ^ gs_known_key[2]) % 1024] : NULL;
    if (own && !memcmp(own->key, gs_known_key, sizeof own->key)) { hash[0] = own->hash[0]; hash[1] = own->hash[1]; }
    else {
        known_hash((const uint32_t *)data, w * h, w << 16 | h, hash);
        if (own) { memcpy(own->key, gs_known_key, sizeof own->key); own->hash[0] = hash[0]; own->hash[1] = hash[1]; }
    }
    known_turn++;
    Known *k = NULL, *room = NULL;
    for (unsigned i = 0; i < KNOWN_PROBES; i++) {
        Known *e = &known[(hash[0] + i) % KNOWN];
        if (e->seen && e->hash[0] == hash[0] && e->hash[1] == hash[1] && e->w == w && e->h == h) { k = e; break; }
        if (!room || (room->seen && (!e->seen || (int32_t)(e->used - room->used) < 0))) room = e;
    }
    gs_known_counts[k && k->page ? 0 : 1] += w * h / 256;
    if (!k) {
        known_drop(g, room);
        *room = (Known){{hash[0], hash[1]}, (uint16_t)w, (uint16_t)h, (uint16_t)pages, 1, known_turn, NULL};
        return 0;
    }
    k->used = known_turn;
    const unsigned first = bp / 32 + y / 32 * bw + x / 64;
    if (!k->page) {   /* the second time */
        while (known_bytes + pages * sizeof(GsPage) > KNOWN_BYTES) {
            Known *old = NULL;
            for (unsigned i = 0; i < KNOWN; i++) if (known[i].page && (!old || (int32_t)(known[i].used - old->used) < 0)) old = &known[i];
            known_drop(g, old);
        }
        write_ct32(g, bp, bw, x, y, w, 0, w * h, data);
        if (!(k->page = malloc(pages * sizeof(GsPage)))) return 1;
        known_bytes += pages * sizeof(GsPage);
        gs_known_counts[3]++;
        for (unsigned i = 0; i < pages; i++) {
            k->page[i].hashed = 0;
            memcpy(k->page[i].words, (const uint8_t *)g->vram + ((first + i / across * bw + i % across) & 511) * 8192, 8192);
        }
        return 1;
    }
    for (unsigned i = 0; i < pages; i++) {
        const unsigned page = (first + i / across * bw + i % across) & 511, bit = 1u << (page & 31);
        if (!(g->host_dirty[page / 32] & bit) && g->sync_range) g->sync_range(g, page * 8192, 8192);
        g->host_dirty[page / 32] |= bit;
        g->page_writes[page] += 2048;
        g->pixels_written += 2048;
        gs_waiting_pages += !gs_page_at[page];
        gs_page_at[page] = &k->page[i];
    }
    return 1;
}
