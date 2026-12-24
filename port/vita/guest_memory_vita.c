/* Guest memory on the Vita (memory_access_vita.h): guest_memory.c's interface over memory blocks.
   RAM (32 MiB, seen through six views), the module's memory from the scratchpad up (one block, so a
   copy may cross its 4 MiB windows), and 4 MiB for every other window something commits. */
#include <psp2/kernel/sysmem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wasm-rt.h"
#include "core_host.h"
#include "memory_layout.h"
#include "memory_access_vita.h"

enum { WINDOW = 1 << VITA_PAGE_SHIFT, RAM = 0x02000000, MODULE = 0x70000000 };
static uint32_t module_bytes = 0x01800000;
enum { BLOCKS = 48 };
uintptr_t guest_base;   /* only says that the memory exists: addresses go through vita_pages */
uintptr_t vita_pages[VITA_PAGES];
static wasm_rt_memory_t *owner;
static struct { uintptr_t host; uint32_t guest, size; } blocks[BLOCKS];
static unsigned block_count;

static void fail(const char *what)
{
    fprintf(stderr, "vita memory: %s failed\n", what);
    abort();
}

static uintptr_t block(uint32_t guest, uint32_t size)
{
    void *base = NULL;
    if (block_count == BLOCKS) fail("block table");
    SceUID id = sceKernelAllocMemBlock("dhd guest", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, size, NULL);
    if (id < 0 || sceKernelGetMemBlockBase(id, &base) < 0) {
        fprintf(stderr, "vita memory: no %u KiB for guest 0x%08x (0x%08x)\n", (unsigned)(size >> 10), (unsigned)guest, id);
        return 0;
    }
    memset(base, 0, size);
    blocks[block_count].host = (uintptr_t)base;
    blocks[block_count].guest = guest;
    blocks[block_count++].size = size;
    return (uintptr_t)base;
}

static void map(uint32_t guest, uint32_t size, uintptr_t host)
{
    for (uint32_t at = 0; at < size; at += WINDOW)
        vita_pages[(guest + at) >> VITA_PAGE_SHIFT] = host - guest;
}

static int mapped(uint32_t window) { return vita_pages[window] != (uintptr_t)0 - (window << VITA_PAGE_SHIFT); }

/* A RAM address comes back as its canonical view, 0x08000000. */
uint32_t vita_guest_address(uintptr_t host)
{
    for (unsigned i = 0; i < block_count; i++)
        if (host - blocks[i].host < blocks[i].size) return blocks[i].guest + (uint32_t)(host - blocks[i].host);
    return 0;
}

int host64_memory_guest(uintptr_t host, uint64_t *at) { return (*at = vita_guest_address(host)) != 0; }
int host64_memory_owns(uintptr_t host) { return vita_guest_address(host) != 0; }
int host64_memory_reserved(uint64_t at, uint64_t size) { return owner && at + size <= owner->size; }

int host64_memory_commit(uint64_t at, uint64_t size)
{
    if (!owner || at + size > owner->size) return 0;
    for (uint32_t w = (uint32_t)(at >> VITA_PAGE_SHIFT); size && w <= (at + size - 1) >> VITA_PAGE_SHIFT; w++) {
        if (mapped(w)) continue;
        uintptr_t host = block(w << VITA_PAGE_SHIFT, WINDOW);
        if (!host) return 0;
        map(w << VITA_PAGE_SHIFT, WINDOW, host);
    }
    return 1;
}

int host64_memory_commit_stack(uint32_t sp)
{
    if (sp > HOST64_MODULE_BASE) return 1;
    return sp > HOST64_NULL_GUARD && sp <= 0x00400000 && host64_memory_commit(HOST64_NULL_GUARD, sp - HOST64_NULL_GUARD);
}

void wasm_rt_allocate_memory(wasm_rt_memory_t *m, uint64_t initial, uint64_t max, bool is64, uint32_t page_size)
{
    if (getenv("DHD_STATE_TRACE")) module_bytes += 0x02800000;   /* the trace keeps a copy of the RAM */
    if (owner || is64 || page_size != 65536 || initial * 65536 <= HOST64_MODULE_BASE ||
        initial * 65536 > (uint64_t)MODULE + module_bytes)
        fail("module memory layout");
    for (uint32_t w = 0; w < VITA_PAGES; w++) vita_pages[w] = (uintptr_t)0 - (w << VITA_PAGE_SHIFT);
    /* no guest memory from 0x80000000 on, where the console has the program: the constants of the units compiled
       straight to ARM (arm_pass.cpp) are read at their own addresses */
    for (uint32_t w = VITA_PAGES / 2; w < VITA_PAGES; w++) vita_pages[w] = 0;
    uintptr_t ram = block(0x08000000, RAM), module = block(MODULE, module_bytes);
    if (!ram || !module) fail("guest RAM");
    static const uint32_t whole[] = {0x08000000, 0x28000000, 0x38000000}, low[] = {0, 0x20000000, 0x30000000};
    for (int i = 0; i < 3; i++) {
        map(whole[i], RAM, ram);
        map(low[i] + WINDOW, RAM - WINDOW, ram + WINDOW);
    }
    map(MODULE, module_bytes, module);
    guest_base = 1;
    m->data = NULL; m->size = initial * 65536; m->data_end = NULL;
    m->pages = initial; m->max_pages = max; m->is64 = false; m->page_size = page_size;
    owner = m;
    fprintf(stderr, "vita memory: RAM at 0x%08x, module at 0x%08x, initial 0x%08x\n", (unsigned)ram, (unsigned)module,
            (unsigned)m->size);
}

uint64_t wasm_rt_grow_memory(wasm_rt_memory_t *m, uint64_t pages)
{
    uint64_t old = m->pages, end = (old + pages) * 65536;
    if (m != owner || pages > m->max_pages - m->pages || end > (uint64_t)MODULE + module_bytes) {
        fprintf(stderr, "vita memory: growth to 0x%llx refused\n", (unsigned long long)end);
        return UINT32_MAX;
    }
    m->pages += pages; m->size = end;
    return old;
}

void wasm_rt_free_memory(wasm_rt_memory_t *m) { (void)m; owner = NULL; }   /* the process ends next */
