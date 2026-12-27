/* block_source.inc: a word changed under a block's address is seen within BLOCK_PARTS * BLOCK_REST looks, an unchanged one never is:
   cc -O2 -o t test_blocks.c && ./t (any ARM with NEON) */
#include <arm_neon.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "block_source.inc"
int main(void)
{
    static uint32_t w[4096];
    for (unsigned t = 0; t < 20000; t++) {
        srand(t);
        const uint32_t n = 64 + rand() % (t % 8 ? 400 : 4000), at = 0x100000 + t * 16;
        for (uint32_t i = 0; i < n; i++) w[i] = (uint32_t)rand() * 2654435761u;
        uint32_t full[2], got[2];
        block_hash(w, n, full);
        for (unsigned i = 0; i <= BLOCK_STEADY; i++) block_source_seen(at, n, full);
        if (!vita_block_steady(at, n)) { printf("not steady: %u\n", t); return 1; }
        BlockSource *s = block_source(at, n);
        const unsigned rest = t & 1 ? BLOCK_REST : 1, looks = rand() % 60;   /* a change may come before every part is known */
        for (unsigned i = 0; i < looks; i++) {
            block_source_hash(s, w, n, rest, got);
            if (got[0] != full[0] || got[1] != full[1]) { printf("changed by itself: %u\n", t); return 1; }
        }
        w[rand() % n] ^= 1u << rand() % 32;
        unsigned seen = 0;
        for (unsigned i = 0; i < BLOCK_PARTS * rest; i++) { block_source_hash(s, w, n, rest, got); seen |= got[0] != full[0] || got[1] != full[1]; }
        if (!seen) { printf("a change was missed: %u, %u words, %u looks\n", t, n, looks); return 1; }
        atomic_store(&s->state, 0);
    }
    puts("block_source: every change seen");
    return 0;
}
