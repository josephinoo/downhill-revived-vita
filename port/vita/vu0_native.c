/* The game thread's VU0 programs outside the recompiled core: vu0_interp.c built once more, as the core builds it
   (the native routines and the compiled programs) but for ARM itself, under names of its own beside the VU1
   thread's copy. The core's ps2_vu0_run comes here through host_vu0_run. */
#undef PS2_VU_AOT
#define PS2_VU0_NATIVE 1
#define PS2_VU0_COMPILED 1
#define PS2_VU0_NO_STICKY 1
#define PS2_VU0_NO_FINAL_FLAGS 1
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
static void leave_out_tiny(ps2_cpu *cpu)
{
    static float limit = -1;
    if (limit < 0) { const char *v = getenv("DHD_VITA_TINY"); limit = (v ? (float)atof(v) : 6) / 830; }
    if (cpu->vi[2]) return;
    const float radius = cpu->vf[5].f[3], depth = -cpu->vf[29].f[2];
    vita_nodes[0]++;
    if (radius > 0 && radius < limit * depth) { cpu->vi[2] = 1; vita_nodes[1]++; }
}

int host_vu0_run(uint32_t at, uint32_t addr, uint32_t version)
{
    static uint32_t seen = ~0u, last_at;
    static int usable = -1;
    static ps2_cpu *cached_cpu;
    static uint8_t *last_code, *cached_code;
    static ps2_q128 *last_mem, *cached_mem;
    ps2_cpu *cpu = at == last_at && cached_cpu ? cached_cpu : (last_at = at, cached_cpu = GUEST(at));
    if (usable < 0) {   /* the registers in one piece of the console's memory: a window's edge may cut them */
        const char *off = getenv("DHD_VITA_VU0");   /* 0: in the core, to compare */
        usable = (!off || atoi(off)) && (uint8_t *)GUEST(at + sizeof *cpu - 1) == (uint8_t *)cpu + sizeof *cpu - 1;
        fprintf(stderr, "vita: VU0 programs run %s\n", usable ? "natively" : "in the core");
        if (usable) vu0n_load(GUEST(PS2_RAM_BASE + PS2_IMAGE_START));
    }
    if (!usable) return -2;
    if (version != seen) { seen = version; vu0n_code_version++; }
    vu0n_regs_sync = ps2_vu1_regs_sync;
    vu0n_vu1_regs = ps2_vu1_regs;
    uint8_t *const code = cpu->vu0_code;
    ps2_q128 *const memory = cpu->vu0_mem;
    if (code != last_code) { last_code = code; cached_code = GUEST((uint32_t)(uintptr_t)code); }
    if (memory != last_mem) { last_mem = memory; cached_mem = GUEST((uint32_t)(uintptr_t)memory); }
    cpu->vu0_code = cached_code;
    cpu->vu0_mem = cached_mem;
    const int failed = vu0n_run(cpu, addr);
    if (!addr && !failed) leave_out_tiny(cpu);
    cpu->vu0_code = code; cpu->vu0_mem = memory;
    return failed;
}
