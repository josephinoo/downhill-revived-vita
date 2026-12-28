/* The GPU's memory (gxm.inc): a few big pools taken once at the start, and blocks of them. Taking and giving back look at
   a handful of lists, never at all blocks, and never ask the system. What is known of a block is in the CPU's own memory: the pools
   are uncached, and reading them is slow. One thread only. A block the GPU may still read waits for its scene (block_later). */
#include <stdint.h>
#include <stdlib.h>

enum { GRAIN = 256, POOLS = 3, BINS = 96 };   /* GRAIN: more than any palette, surface or buffer asks its address to be a multiple of */
typedef struct Block {
    struct Block *before, *after;    /* its neighbours in the pool */
    struct Block *older, *newer;     /* in its list: of spare ones of a size, or of those that wait */
    uint8_t *at;
    uint32_t size, scene;
    uint8_t pool, spare;
} Block;
static struct { Block *bins[BINS]; uint32_t filled[BINS / 32], size, used; } pools[POOLS];
static Block *waiting_first, *waiting_last;

/* Sizes by their highest bit and the two after it. */
static unsigned bin_of(uint32_t size)
{
    const uint32_t n = size / GRAIN;
    if (n < 4) return n;
    const unsigned top = 31 - __builtin_clz(n);
    return top * 4 - 4 + (n >> (top - 2) & 3);
}
static void spare_add(Block *b)
{
    const unsigned bin = bin_of(b->size);
    Block **first = &pools[b->pool].bins[bin];
    b->spare = 1; b->older = NULL; b->newer = *first;
    if (*first) (*first)->older = b;
    *first = b;
    pools[b->pool].filled[bin / 32] |= 1u << bin % 32;
}
static void spare_remove(Block *b)
{
    const unsigned bin = bin_of(b->size);
    if (b->newer) b->newer->older = b->older;
    if (b->older) b->older->newer = b->newer;
    else if (!(pools[b->pool].bins[bin] = b->newer)) pools[b->pool].filled[bin / 32] &= ~(1u << bin % 32);
    b->spare = 0; b->older = b->newer = NULL;
}
/* base: a multiple of GRAIN. */
static int pool_add(unsigned pool, void *base, uint32_t size)
{
    Block *b = calloc(1, sizeof *b);
    if (!b) return 0;
    b->at = base; b->size = size / GRAIN * GRAIN; b->pool = (uint8_t)pool;
    pools[pool].size = b->size;
    spare_add(b);
    return 1;
}
static Block *block_take(unsigned pool, uint32_t size)
{
    if (!size || size > pools[pool].size) return NULL;
    size = (size + GRAIN - 1) / GRAIN * GRAIN;
    const unsigned own = bin_of(size);
    /* any block of a higher list is large enough; one of its own list may be */
    Block *b = pools[pool].bins[own];
    for (int looked = 0; b && b->size < size; b = b->newer) if (++looked == 8) { b = NULL; break; }
    for (unsigned word = (own + 1) / 32; !b && word < BINS / 32; word++) {
        uint32_t filled = pools[pool].filled[word];
        if (word == (own + 1) / 32) filled &= ~0u << (own + 1) % 32;
        if (filled) b = pools[pool].bins[word * 32 + __builtin_ctz(filled)];
    }
    if (!b) for (b = pools[pool].bins[own]; b && b->size < size; b = b->newer) {}   /* nearly full: all of its own list */
    if (!b) return NULL;
    Block *rest = NULL;
    if (b->size > size && !(rest = calloc(1, sizeof *rest))) return NULL;
    spare_remove(b);
    if (rest) {
        rest->at = b->at + size; rest->size = b->size - size; rest->pool = b->pool;
        rest->before = b; rest->after = b->after;
        if (b->after) b->after->before = rest;
        b->after = rest; b->size = size;
        spare_add(rest);
    }
    pools[pool].used += size;
    return b;
}
static void block_give(Block *b)
{
    pools[b->pool].used -= b->size;
    Block *const after = b->after, *const before = b->before;
    if (after && after->spare) {
        spare_remove(after);
        b->size += after->size; b->after = after->after;
        if (b->after) b->after->before = b;
        free(after);
    }
    if (before && before->spare) {
        spare_remove(before);
        before->size += b->size; before->after = b->after;
        if (b->after) b->after->before = before;
        free(b);
        b = before;
    }
    spare_add(b);
}
/* Given back once the GPU has drawn scene; the scenes only grow. */
static void block_later(Block *b, uint32_t scene)
{
    if (!b) return;
    b->scene = scene; b->newer = NULL; b->older = waiting_last;
    if (waiting_last) waiting_last->newer = b; else waiting_first = b;
    waiting_last = b;
}
static void blocks_due(uint32_t drawn)
{
    while (waiting_first && (int32_t)(drawn - waiting_first->scene) >= 0) {
        Block *const b = waiting_first;
        if ((waiting_first = b->newer)) waiting_first->older = NULL; else waiting_last = NULL;
        b->newer = b->older = NULL;
        block_give(b);
    }
}
