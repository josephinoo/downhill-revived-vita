/* The game thread's VU0 programs outside the recompiled core: vu0_interp.c built once more, as the core builds it
   (the native routines and the compiled programs) but for ARM itself, under names of its own beside the VU1
   thread's copy. The core's ps2_vu0_run comes here through host_vu0_run. */
#undef PS2_VU_AOT
#define PS2_VU0_NATIVE 1
#define PS2_VU0_COMPILED 1
#define PS2_VU0_NO_STICKY 1
#define PS2_VU0_NO_FINAL_FLAGS 1
#define VU0C_POINTERS 1
#define PS2_VU0_FINITE_ACC 1
#define ps2_vu1_set_kick_trace vu0n_set_kick_trace
#define ps2_vu1_code_version vu0n_vu1_code_version
#define ps2_vu0_code_version vu0n_code_version
#define ps2_vu1_native_mode vu0n_vu1_native_mode
#define ps2_vu1_aot_mode vu0n_vu1_aot_mode
#define ps2_vu0_aot_mode vu0n_aot_mode
#define ps2_vu0_native_mode vu0n_native_mode
#define ps2_vu0_native_runs vu0n_native_runs
#define ps2_vu1_native_runs vu0n_vu1_native_runs
#define ps2_vu1_regs_sync vu0n_regs_sync
#define ps2_vu1_regs vu0n_vu1_regs
#define ps2_vu0_vu1_file vu0n_vu1_file
#define ps2_vu0_compiled_mode vu0n_compiled_mode
#define ps2_vu0_compiled_runs vu0n_compiled_runs
#define ps2_vu_aot_load vu0n_load
#define ps2_vu0_run vu0n_run
#define ps2_vu1_run vu0n_vu1_run
#include "../runtime/vu0_interp.c"
#undef ps2_vu1_regs_sync
#undef ps2_vu1_regs
/* the VU1 thread's copy's, which vif.c sets */
extern void (*ps2_vu1_regs_sync)(void);
extern ps2_cpu *ps2_vu1_regs;

/* Program 0 is the scene walk's test of a node's sphere against the view (func_0021B8A8 alone starts it; VI2: outside).
   A sphere of a few pixels is called outside too, which spares every thread its geometry. DHD_VITA_TINY: its radius in
   pixels of the 960 x 544 screen, 0 leaves nothing out. From about 16 on far riders go too. */
unsigned vita_nodes[2];   /* in view, left out */
#include "vu0_neon.inc"

static void leave_out_tiny(ps2_cpu *cpu)
{
    static float limit = -1;
    if (limit < 0) { const char *v = getenv("DHD_VITA_TINY"); limit = (v ? (float)atof(v) : 6) / 830; }
    if (cpu->vi[2]) return;
    const float radius = cpu->vf[5].f[3], depth = -cpu->vf[29].f[2];
    vita_nodes[0]++;
    if (radius > 0 && radius < limit * depth) { cpu->vi[2] = 1; vita_nodes[1]++; }
}

/* Program 0x7B8 is the scene walk's alone too: the squared distance (vf6.x) by which an object's detail is chosen, and past
   its last one it is not drawn. Times this it is the game's own scale (D_0029DAA8, 1 in a race): 4 halves every distance.
   gxm_render.c's detail_for_load sets it. The true one stays in vf6.y, and in vf6.z the square of the
   radius (DHD_VITA_BIG pixels of the screen there) from which an object keeps its farthest detail instead of going. */
float vita_detail = 1;
static void nearer_detail(ps2_cpu *cpu)
{
    float by;
    __atomic_load(&vita_detail, &by, __ATOMIC_RELAXED);
    static float big = -1;
    if (big < 0) { const char *v = getenv("DHD_VITA_BIG"); big = (v ? (float)atof(v) : 400) / 830; big *= big; }
    cpu->vf[6].f[1] = cpu->vf[6].f[0]; cpu->vf[6].f[2] = cpu->vf[6].f[0] * big;
    if (by > 1) cpu->vf[6].f[0] *= by;
}

/* The program at addr when ps2_vu0_run would do nothing but call it: its choice, made once for each content of micro
   memory. The steps from the game's instruction to its program took as long as many of the programs. */
typedef void (*Vu0Program)(ps2_cpu *);
static Vu0Program direct[512], alone[512];   /* alone: those that touch registers only */
static Vu0Program direct_program(ps2_cpu *cpu, uint32_t addr)
{
    static int plain = -1;
    if (plain < 0) plain = !getenv("DHD_VU0_CAPTURE") && !getenv("DHD_VU0_CODE_CHECK") && !getenv("DHD_VU0_DIRECT");
    if (!plain || !vu0_cfg_init_done || vu0_cfg_timing || addr & 7 || addr >= 4096 || cpu->vi[0]) return NULL;
    if (vu0_cfg_native) switch (addr) {
#define NATIVE(at, which, words, f) case at: if (vu0_native_code(cpu, which, at, words, sizeof words)) return f; break
        NATIVE(0, 0, vu0_cull_words, neon0_cull);
        NATIVE(0x2e0, 1, vu0_bounds_words, neon0_bounds);
        NATIVE(0x5e8, 2, vu0_basis_words, neon0_transform_basis);
        NATIVE(0x7b8, 3, vu0_length_words, neon0_length_squared);
        NATIVE(0x808, 4, vu0_direction_words, native0_transform_direction);
#undef NATIVE
    }
    const int k = vu0_cfg_compiled ? vu0_compiled_find(cpu, addr) : -1;
    return k < 0 ? NULL : vu0c_code[k];
}

int host_vu0_run(uint32_t at, uint32_t addr, uint32_t version)
{
    static uint32_t seen = ~0u, last_at;
    static int usable = -1;
    static ps2_cpu *cached_cpu;
    static uint8_t *last_code, *cached_code;
    static ps2_q128 *last_mem, *cached_mem;
    if (version == seen && at == last_at && addr < 4096 && alone[addr / 8] && !cached_cpu->vi[0]) {
        alone[addr / 8](cached_cpu);
        if (!addr) leave_out_tiny(cached_cpu);
        else if (addr == 0x7b8) nearer_detail(cached_cpu);
        return 0;
    }
    ps2_cpu *cpu = at == last_at && cached_cpu ? cached_cpu : (last_at = at, cached_cpu = GUEST(at));
    if (usable < 0) {   /* the registers in one piece of the console's memory: a window's edge may cut them */
        const char *off = getenv("DHD_VITA_VU0");   /* 0: in the core, to compare */
        usable = (!off || atoi(off)) && (uint8_t *)GUEST(at + sizeof *cpu - 1) == (uint8_t *)cpu + sizeof *cpu - 1;
        fprintf(stderr, "vita: VU0 programs run %s\n", usable ? "natively" : "in the core");
        if (usable) vu0n_load(GUEST(PS2_RAM_BASE + PS2_IMAGE_START));
    }
    if (!usable) return -2;
    if (version != seen) { seen = version; vu0n_code_version++; memset(direct, 0, sizeof direct); memset(alone, 0, sizeof alone); }
    vu0n_regs_sync = ps2_vu1_regs_sync;
    vu0n_vu1_regs = ps2_vu1_regs;
    uint8_t *const code = cpu->vu0_code;
    ps2_q128 *const memory = cpu->vu0_mem;
    if (code != last_code) { last_code = code; cached_code = GUEST((uint32_t)(uintptr_t)code); }
    if (memory != last_mem) { last_mem = memory; cached_mem = GUEST((uint32_t)(uintptr_t)memory); }
    cpu->vu0_code = cached_code;
    cpu->vu0_mem = cached_mem;
    int failed = 0;
    const Vu0Program program = direct[addr / 8 & 511];
    if (program && !cpu->vi[0]) program(cpu);
    else {
        failed = vu0n_run(cpu, addr);
        const Vu0Program found = direct_program(cpu, addr);
        direct[addr / 8 & 511] = found;
        if (found == neon0_cull || found == neon0_length_squared || found == neon0_transform_basis || found == native0_transform_direction)
            alone[addr / 8 & 511] = found;
    }
    if (!addr && !failed) leave_out_tiny(cpu);
    else if (addr == 0x7b8 && !failed) nearer_detail(cpu);
    cpu->vu0_code = code; cpu->vu0_mem = memory;
    return failed;
}
