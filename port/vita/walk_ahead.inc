/* The scenery's walk on the VU thread's core (finding 299): of some 1,650 nodes a picture it draws some 290. This thread
   goes through them ahead of the game's, by the same tests (vu0_neon.inc), and hands over what is in view; the game's
   thread (scene_walk.c) sends that, tests it once more and does by itself what is no plain node. It only reads the
   game's memory, and is done before the game's thread leaves the walk. */
#include <stdatomic.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include "walk_ahead.h"

static struct {
    SceUID asked;
    WalkNode *out;
    uint32_t pad, unsent, counted, fpscr;
    ps2_cpu *cpu;
    _Atomic uint32_t written, taken;
    unsigned tiny;
} ahead = {.asked = -1};
unsigned vita_walk_us[2];   /* the walk ahead, the game's thread waiting for it */

#define A32(a) (*(const uint32_t *)vita_host(a))
#define AF(a) (*(const float *)vita_host(a))
#define AV(n, a) vst1q_f32(cpu->vf[n].f, vld1q_f32((const float *)vita_host((a) & ~15u)))

static ps2_cpu ahead_cpu;
static struct Level { float m[4][3][4]; float at[4]; uint32_t node, count; int sent; } ahead_level[20];

static void ahead_put(uint32_t kind, uint32_t n, unsigned level, uint32_t count, uint32_t extra, float fade, const float *at)
{
    const uint32_t w = atomic_load_explicit(&ahead.written, memory_order_relaxed);
    while (w - atomic_load_explicit(&ahead.taken, memory_order_acquire) >= WALK_NODES) sceKernelDelayThread(50);
    WalkNode *r = &ahead.out[w % WALK_NODES];
    memcpy(r->at, at, 16);
    r->kind = kind | ahead.unsent; r->node = n; r->matrix = count << 16 | level; r->extra = extra; r->fade = fade; r->counted = ahead.counted;
    ahead.unsent = 0;
    atomic_store_explicit(&ahead.written, w + 1, memory_order_release);
}
/* a node for the game's thread, and before it the turned ones above it that it has not had */
static void ahead_node(uint32_t kind, uint32_t n, unsigned level, uint32_t count, uint32_t extra, float fade)
{
    for (unsigned l = 1; l <= level; l++) {
        struct Level *t = &ahead_level[l];
        if (t->sent) continue;
        t->sent = 1;
        ahead_put(WALK_TURN, t->node, l - 1, t->count, 0, 0, t->at);
    }
    ahead_put(kind, n, level, count, extra, fade, ahead_cpu.vf[4].f);
}

/* the VU0 registers that func_0021B8A8 loads for its test of a sphere */
static int ahead_outside(ps2_cpu *cpu, uint32_t n, const struct Level *l, int endless)
{
    AV(5, n + 16);
    for (int k = 0; k < 3; k++) memcpy(cpu->vf[k == 2 ? 19 : 15 + k].f, l->m[1][k], 16);
    for (int k = 0; k < 3; k++) memcpy(cpu->vf[7 + k].f, l->m[2][k], 16);
    if (endless) cpu->vf[10] = (ps2_q128){.w = {0x497423F0}};
    else AV(10, ahead.pad + 0x2DA0);
    neon0_cull(cpu);
    if (!cpu->vi[2] && tiny_ball(cpu)) { ahead.tiny++; return 1; }
    return cpu->vi[2] != 0;
}

/* Its cases are func_0021B8A8's (scene_walk.c); one left out there does nothing. */
static void ahead_walk(uint32_t n)
{
    static struct { float at[4]; uint32_t list, extra; int32_t left; float fade; uint32_t level, count; } wait[64];
    ps2_cpu *const cpu = &ahead_cpu;
    const uint32_t pad = ahead.pad, hides = A32(pad + 0x204), forced = A32(pad + 0x20C), scale = A32(pad + 0x1DC);
    uint32_t extra = A32(pad + 0xE0), level = 0, count = 0;
    int depth = 0;
    float fade = 0;
#define WAIT(children, left_, fade_) do { memcpy(wait[depth].at, cpu->vf[4].f, 16); wait[depth].list = (children); wait[depth].extra = extra; \
        wait[depth].left = (left_); wait[depth].fade = (fade_); wait[depth].level = level; wait[depth].count = count; depth++; } while (0)
    for (;;) {
        const uint32_t kind = A32(n) & 0x3F, high = A32(n + 4), third = A32(n + 8);
        if (depth == 64 || level == 19) goto whole;
        switch (kind) {
        case 0:
            if (!(high & 1) && ahead_outside(cpu, n, &ahead_level[level], high & 0x400)) break;
            ahead_node(WALK_MESH, n, level, count, extra, fade);
            break;
        case 1: {
            const uint32_t asks = third >> 16;
            const int32_t left = (int32_t)(third & 0xFFFF) - 1;
            __builtin_prefetch(vita_host(A32(n + 32)));
            if (left < 0 || !(asks & 1)) break;
            if (!(asks & 4) && hides && ahead_outside(cpu, n, &ahead_level[level], asks & 0x80)) break;
            if (high) extra = high;
            const uint32_t children = n + 0x24;
            n = A32(n + 0x20);
            if (left > 0) WAIT(children, left, fade);
            continue;
        }
        case 2: {
            AV(1, n + 16);
            neon0_length_squared(cpu);
            int32_t k = (int32_t)high - 1;
            if (k < 0) break;
            float distance, by;
            memcpy(&distance, &forced, 4); memcpy(&by, &scale, 4);
            distance = (forced ? distance : cpu->vf[6].f[0]) * by;
            ahead.unsent = WALK_SCALE;
            uint32_t at = n + 0x20 + ((uint32_t)k << 4);
            while (k >= 0 && !(distance < AF(at + 4))) { at -= 16; k--; }
            if (k < 0) break;
            if (third) extra = third;
            const float from = AF(at), to = AF(at + 4);
            n = A32(at + 8);
            if (from <= 0 || distance <= from) continue;
            fade = 1.0f - ps2_float_div(distance - from, to - from);
            if (k < 1) continue;
            n = A32(at - 8);
            float under;
            if (fade <= 0.5f) { under = fade + fade; fade = 1.0f; }
            else { fade = 1.0f - fade; under = 1.0f; fade = fade + fade; }
            WAIT(at + 8, 1, under);
            continue;
        }
        case 3: {
            if (!third) break;
            AV(1, n + 16);
            const float32x4_t sum = vaddq_f32(neon_finite(vld1q_f32(cpu->vf[1].f)), neon_finite(vld1q_f32(cpu->vf[4].f)));
            vst1q_f32(cpu->vf[4].f, vsetq_lane_f32(cpu->vf[4].f[3], sum, 3));
            if (high) extra = high;
            const uint32_t children = n + 0x20;
            n = A32(n + 0x1C);
            count = ++ahead.counted;
            if ((int32_t)third - 1 > 0) WAIT(children, (int32_t)third - 1, fade);
            continue;
        }
        case 4: {
            static const uint8_t in[4] = {9, 13, 17, 12}, step[4] = {1, 1, 1, 4}, out[4] = {21, 25, 9, 28};
            if (!third) break;
            struct Level *const l = &ahead_level[level + 1];
            memcpy(l->at, cpu->vf[4].f, 16);
            l->node = n; l->count = count; l->sent = 0;
            AV(5, n + 0x40); AV(1, n + 0x10); AV(2, n + 0x20); AV(3, n + 0x30);
            for (int m = 0; m < 4; m++) for (int k = 0; k < 3; k++) memcpy(cpu->vf[in[m] + k * step[m]].f, l[-1].m[m][k], 16);
            neon0_transform_basis(cpu);
            for (int m = 0; m < 4; m++) for (int k = 0; k < 3; k++) memcpy(l->m[m][k], cpu->vf[out[m] + k].f, 16);
            if (high) extra = high;
            const uint32_t children = n + 0x54;
            n = A32(n + 0x50);
            count = ++ahead.counted; level++;
            if ((int32_t)third - 1 > 0) WAIT(children, (int32_t)third - 1, fade);
            continue;
        }
        case 6:
            if (high) extra = high;
            n = A32(n + 12 + (third & 0xFF) * 4);
            continue;
        case 0x2C:
            n = high;
            continue;
        case 5: case 8: case 0x16: case 0x19: case 0x1E: case 0x1F: case 0x23: case 0x25: case 0x26: case 0x27:
        whole:   /* and all below it: the game's thread counts on from here */
            ahead_node(WALK_WHOLE, n, level, count, extra, fade);
            ahead.counted += 1024;
            break;
        }
        if (!depth) return;
        const int32_t left = wait[depth - 1].left - 1;
        const uint32_t list = wait[depth - 1].list;
        memcpy(cpu->vf[4].f, wait[depth - 1].at, 16);
        extra = wait[depth - 1].extra; fade = wait[depth - 1].fade; level = wait[depth - 1].level; count = wait[depth - 1].count;
        n = A32(list);
        __builtin_prefetch(vita_host(n)); __builtin_prefetch(vita_host(n + 32));
        if (left > 0) { wait[depth - 1].list = list + 4; wait[depth - 1].left = left; __builtin_prefetch(vita_host(A32(list + 4))); }
        else depth--;
    }
#undef WAIT
}

static int ahead_thread(SceSize size, void *unused)
{
    (void)size; (void)unused;
    for (;;) {
        sceKernelWaitSema(ahead.asked, 1, NULL);
        const uint64_t from = sceKernelGetProcessTimeWide();
        __asm__ volatile("vmsr fpscr, %0" :: "r"(ahead.fpscr));
        static const uint16_t sets[4] = {0x400, 0x900, 0xE00, 0x1300};
        for (int m = 0; m < 4; m++) for (int k = 0; k < 3; k++) memcpy(ahead_level[0].m[m][k], vita_host(ahead.pad + sets[m] + k * 16), 16);
        memcpy(ahead_cpu.vf, ahead.cpu->vf, sizeof ahead_cpu.vf);
        ahead_walk(ahead.out->node);
        vita_walk_us[0] += (unsigned)(sceKernelGetProcessTimeWide() - from);
        ahead_put(WALK_END, 0, 0, 0, 0, 0, ahead_cpu.vf[4].f);
    }
    return 0;
}

/* The two calls of the game's thread. 0: no walk ahead, it goes by itself. */
static int ahead_start(uint32_t out, ps2_cpu *cpu)
{
    static int on = -1;
    if (on < 0) {
        const char *v = getenv("DHD_VITA_AHEAD");
        on = !v || atoi(v);
        ahead.out = (WalkNode *)vita_host(out);
        if (on && vita_host(out + sizeof(WalkNode) * WALK_NODES - 1) != (uint8_t *)ahead.out + sizeof(WalkNode) * WALK_NODES - 1) on = 0;   /* a window's edge cuts it */
        if (on) {
            ahead.asked = sceKernelCreateSema("walk", 0, 0, 1, NULL);
            const SceUID thread = sceKernelCreateThread("walk", ahead_thread, 96, 16 * 1024, 0, 0x20000, NULL);
            on = ahead.asked >= 0 && thread >= 0 && sceKernelStartThread(thread, 0, NULL) >= 0;
        }
        fprintf(stderr, "vita: the scenery's walk %s\n", on ? "runs ahead on the VU thread's core" : "stays on the game's thread");
    }
    if (!on) return 0;
    vita_nodes[0] += ahead.tiny; vita_nodes[1] += ahead.tiny; ahead.tiny = 0;
    ahead.pad = 0x70000000u; ahead.cpu = cpu; ahead.unsent = ahead.counted = 0;
    __asm__ volatile("vmrs %0, fpscr" : "=r"(ahead.fpscr));
    atomic_store(&ahead.written, 0); atomic_store(&ahead.taken, 0);
    sceKernelSignalSema(ahead.asked, 1);
    return 1;
}
static int ahead_more(uint32_t taken)
{
    atomic_store_explicit(&ahead.taken, taken, memory_order_release);
    uint32_t w = atomic_load_explicit(&ahead.written, memory_order_acquire);
    if (w != taken) return (int)w;
    const uint64_t from = sceKernelGetProcessTimeWide();
    for (unsigned turns = 1; (w = atomic_load_explicit(&ahead.written, memory_order_acquire)) == taken; turns++)
        if (turns % 4096) __asm__ volatile("yield"); else sceKernelDelayThread(50);   /* else a core it cannot have would hold both */
    vita_walk_us[1] += (unsigned)(sceKernelGetProcessTimeWide() - from);
    return (int)w;
}
#undef A32
#undef AF
#undef AV
