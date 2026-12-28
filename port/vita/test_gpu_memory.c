/* gpu_memory.inc: cc -g -O2 -fsanitize=address,undefined -o t test_gpu_memory.c && ./t (any machine) */
#include <stdio.h>
#include <string.h>
#include "gpu_memory.inc"

#define CHECK(x) do { if (!(x)) { printf("test_gpu_memory: line %d: %s\n", __LINE__, #x); return 1; } } while (0)
enum { SIZE = 16 << 20, KEPT = 400 };

int main(void)
{
    unsigned last = 0;
    for (uint32_t n = 1; n < 400000; n++) {   /* a larger size is never in a lower list, and all lists are there */
        const unsigned bin = bin_of(n * GRAIN);
        CHECK(bin >= last && bin <= last + 1 && bin < BINS);
        last = bin;
    }
    uint8_t *const memory = aligned_alloc(GRAIN, SIZE);
    CHECK(memory && pool_add(0, memory, SIZE));
    CHECK(!block_take(0, 0) && !block_take(0, SIZE + 1) && !block_take(1, 64));
    Block *kept[KEPT] = {0};
    uint32_t seed = 1, refused = 0, used = 0;
    for (int turn = 0; turn < 200000; turn++) {
        seed = seed * 1664525 + 1013904223;
        const unsigned i = (seed >> 8) % KEPT;
        if (kept[i]) {
            for (uint32_t k = 0; k < kept[i]->size; k += kept[i]->size / 3 + 1) CHECK(kept[i]->at[k] == (uint8_t)i);   /* nobody else's */
            CHECK(kept[i]->at[kept[i]->size - 1] == (uint8_t)i);
            used -= kept[i]->size;
            block_give(kept[i]);
            kept[i] = NULL;
        } else {
            const uint32_t size = 1 + (seed >> 12) % (turn & 1 ? 400000 : 3000);
            if (!(kept[i] = block_take(0, size))) { refused++; continue; }
            CHECK(kept[i]->size >= size && !((uintptr_t)kept[i]->at % GRAIN) && kept[i]->at + kept[i]->size <= memory + SIZE);
            memset(kept[i]->at, (int)i, kept[i]->size);
            used += kept[i]->size;
        }
        CHECK(pools[0].used == used);
    }
    CHECK(refused);   /* it was full at times */
    for (int i = 0; i < KEPT; i++) if (kept[i]) block_give(kept[i]);
    Block *all = block_take(0, SIZE);   /* the pieces are one again */
    CHECK(all && all->at == memory && !all->before && !all->after);
    block_later(all, 0xFFFFFFFFu);      /* the scenes' numbers may go round */
    blocks_due(0xFFFFFFFEu); CHECK(!block_take(0, 1));
    blocks_due(1); CHECK(pools[0].used == 0 && !waiting_first && !waiting_last);
    Block *a = block_take(0, 1000), *b = block_take(0, 1000);
    block_later(a, 5); block_later(b, 6);
    blocks_due(5); CHECK(pools[0].used == 1024 && waiting_first == b);
    blocks_due(6); CHECK(pools[0].used == 0 && block_take(0, SIZE));
    printf("test_gpu_memory: ok (%u refused when full)\n", (unsigned)refused);
    return 0;
}
