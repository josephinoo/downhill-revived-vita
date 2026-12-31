/* Which VIF1 blocks the game sends by address, and whether they are still the same: mesh_blocks.inc's, tested by test_blocks.c. */
/* Blocks that came the same from the same place BLOCK_STEADY times: the game's thread sends their address and no copy
   (feed_words). Every one is still looked at, here, in the game's memory: one that changed is left out of
   that picture (its new words may be half written) and is copied from then on. The VU thread writes, the game's reads.
   Hashing all of them was 800 KB a picture, a tenth of the VU thread: each time an eighth is compared, in turn.
   Once every eighth has been seen the same, only one turn in BLOCK_REST compares: a race found one change in all.
   shortcut: a change of a few words shows up to BLOCK_PARTS * BLOCK_REST turns late (a second); DHD_VITA_BLOCKS=2 hashes everything. */
enum { BLOCK_SOURCES = 8192, BLOCK_STEADY = 8, SOURCE_READY = 1000, SOURCE_COPIED = 1001, BLOCK_PARTS = 8, BLOCK_REST = 4, BLOCK_GONE = 600 };
typedef struct {   /* what the game's thread asks for each mesh is in the first line of the cache */
    _Alignas(64) uint32_t at, words; _Atomic uint16_t state; _Atomic uint8_t direct; uint8_t known; uint16_t kept; uint8_t turn, texture; uint32_t hash[2], used, store, part[BLOCK_PARTS];
} BlockSource;   /* state: times the same, or SOURCE_*; kept, store, direct: draw_node.inc's */
enum { NODE_FITS = 1, NODE_NOT = 2, NODE_LIT = 3, NODE_BONES = 4, NODE_TREES = 5, NODE_SPRITES = 6 };
static BlockSource block_sources[BLOCK_SOURCES];
static uint32_t block_now;   /* pictures shown: a place not used for BLOCK_GONE of them is given to another block */
/* Its own of two places, or the one it may have: the first, unless a block that still comes has that. */
static inline BlockSource *block_source(uint32_t at, uint32_t words)
{
    const uint32_t place = (at >> 4 ^ at >> 17 ^ words * 5) % BLOCK_SOURCES;
    BlockSource *const a = &block_sources[place], *const b = &block_sources[place ^ BLOCK_SOURCES / 2];
    if (a->at == at && a->words == words) return a;
    if (b->at == at && b->words == words) return b;
    return atomic_load_explicit(&a->state, memory_order_relaxed) == SOURCE_READY && block_now - a->used < BLOCK_GONE ? b : a;
}
int vita_block_steady(uint32_t at, uint32_t words)
{
    static int on = -1;
    if (on < 0) { const char *v = getenv("DHD_VITA_BY_ADDRESS"); on = !v || atoi(v); }
    if (!on) return 0;
    BlockSource *s = block_source(at, words);
    /* no barrier: the VU thread looks at the block and its record again, a stale answer only costs that look */
    return atomic_load_explicit(&s->state, memory_order_relaxed) == SOURCE_READY && s->at == at && s->words == words;
}
static void block_hash(const uint32_t *words, uint32_t n, uint32_t out[2])
{
    const uint32x4_t by = vdupq_n_u32(0x01000193u);
    uint32x4_t a = {n, 1, 2, 3}, b = {4, 5, 6, 7}, c = {8, 9, 10, 11}, d = {12, 13, 14, 15};
    const uint32_t *p = words, *const end = words + (n & ~15u);
    uint32_t tail = 0;
    /* Cortex-A9 NEON 32-bit multiply is half-rate; mix with 1-cycle add/xor/shift per quadword. */
    for (; p < end; p += 16) {
        __builtin_prefetch(p + 64); __builtin_prefetch(p + 72);   /* the A9 has lines of 32 bytes */
        a = veorq_u32(vaddq_u32(a, vld1q_u32(p)), vshlq_n_u32(a, 5));
        b = veorq_u32(vaddq_u32(b, vld1q_u32(p + 4)), vshlq_n_u32(b, 7));
        c = veorq_u32(vaddq_u32(c, vld1q_u32(p + 8)), vshlq_n_u32(c, 11));
        d = veorq_u32(vaddq_u32(d, vld1q_u32(p + 12)), vshlq_n_u32(d, 13));
    }
    for (const uint32_t *const stop = words + n; p < stop; p++) tail = (tail ^ *p) * 0x01000193u;
    a = vmlaq_u32(b, a, by); a = vmlaq_u32(c, a, by); a = vmlaq_u32(d, a, by);
    a = veorq_u32(a, vshrq_n_u32(a, 15));
    a = vmlaq_u32(vextq_u32(a, a, 1), a, by);
    out[0] = vgetq_lane_u32(a, 0) ^ vgetq_lane_u32(a, 1) * 31 ^ tail;
    out[1] = vgetq_lane_u32(a, 2) ^ vgetq_lane_u32(a, 3) * 31 ^ tail * 7;
    out[0] ^= out[0] >> 16;
}

/* One part of BLOCK_PARTS of the words: every eighth group of 16, and what is left after the groups. */
static uint32_t block_part(const uint32_t *words, uint32_t n, unsigned part)
{
    uint32x4_t a = {n, 1, 2, 3}, b = {4, 5, 6, 7}, c = {8, 9, 10, 11}, d = {12, 13, 14, 15};
    const uint32_t groups = n / 16;
    uint32_t tail = part;
    for (uint32_t g = part; g < groups; g += BLOCK_PARTS) {
        const uint32_t *p = words + g * 16;
        __builtin_prefetch(p + 32 * BLOCK_PARTS); __builtin_prefetch(p + 32 * BLOCK_PARTS + 8);
        a = veorq_u32(vaddq_u32(a, vld1q_u32(p)), vsriq_n_u32(vshlq_n_u32(a, 5), a, 27));
        b = veorq_u32(vaddq_u32(b, vld1q_u32(p + 4)), vsriq_n_u32(vshlq_n_u32(b, 7), b, 25));
        c = veorq_u32(vaddq_u32(c, vld1q_u32(p + 8)), vsriq_n_u32(vshlq_n_u32(c, 11), c, 21));
        d = veorq_u32(vaddq_u32(d, vld1q_u32(p + 12)), vsriq_n_u32(vshlq_n_u32(d, 13), d, 19));
    }
    for (uint32_t i = groups * 16; i < n; i++) tail = (tail ^ words[i]) * 0x01000193u;
    const uint32x4_t by = vdupq_n_u32(0x01000193u);
    a = vmlaq_u32(b, a, by); a = vmlaq_u32(c, a, by); a = vmlaq_u32(d, a, by);
    a = veorq_u32(a, vshrq_n_u32(a, 15));
    return ((vgetq_lane_u32(a, 0) * 31 ^ vgetq_lane_u32(a, 1)) * 31 ^ vgetq_lane_u32(a, 2)) * 31 ^ vgetq_lane_u32(a, 3) ^ tail;
}

/* The hash of a block that came by address: its known one while the part whose turn it is stays the same. */
static void block_source_hash(BlockSource *s, const uint32_t *words, uint32_t n, unsigned rest, uint32_t hash[2])
{
    s->used = block_now;
    unsigned turn = s->turn++;
    if (s->known == (1u << BLOCK_PARTS) - 1) {
        turn += s->at >> 7;   /* not all the blocks in one picture */
        if (turn % rest) { hash[0] = s->hash[0]; hash[1] = s->hash[1]; return; }
        turn /= rest;
    }
    const unsigned part = turn % BLOCK_PARTS;
    const uint32_t now = block_part(words, n, part);
    if (s->known >> part & 1) {
        hash[0] = s->hash[0]; hash[1] = s->hash[1] ^ (now != s->part[part]);
        return;
    }
    block_hash(words, n, hash);   /* after the part: a write between the two is seen here */
    if (hash[0] == s->hash[0] && hash[1] == s->hash[1]) { s->part[part] = now; s->known |= 1u << part; }
}

static void block_source_seen(uint32_t at, uint32_t words, const uint32_t hash[2])
{
    BlockSource *s = block_source(at, words);
    const uint32_t state = atomic_load_explicit(&s->state, memory_order_relaxed);
    const int own = s->at == at && s->words == words;
    if ((state == SOURCE_READY && (own || block_now - s->used < BLOCK_GONE)) || (state == SOURCE_COPIED && own)) return;
    if (own && s->hash[0] == hash[0] && s->hash[1] == hash[1]) {
        atomic_store_explicit(&s->state, state + 1 >= BLOCK_STEADY ? SOURCE_READY : state + 1, memory_order_release);
        return;
    }
    atomic_store_explicit(&s->state, 0, memory_order_release);
    s->at = at; s->words = words; s->hash[0] = hash[0]; s->hash[1] = hash[1]; s->known = 0; s->texture = 0;
    atomic_store_explicit(&s->direct, 0, memory_order_release);
}
