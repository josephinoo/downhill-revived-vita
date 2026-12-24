/* The Vita's mesh jobs (finding 299), included by port/hle/vu1_mesh.inc: a batch's vertices need nothing of
   the batches around it, so the VU thread copies what mesh_build reads and goes on with the stream; the
   workers build the items and the GS thread, which gets the job's number in the item's place, takes them in
   order (and builds one itself rather than wait for it). A batch whose form mesh_build could refuse for the
   emulated VU is not made a job. */
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <stdatomic.h>
#include <stdlib.h>

enum { MESH_JOBS = 128, MESH_WORKERS = 2 };
typedef struct {
    MeshInput in;
    MeshCounts counts;   /* not reported */
    ps2_q128 vf[32], memory[1024];
    uint32_t packet[sizeof mesh.packet / 4], stored[GS_MESH_MAX_VERTICES][4];
    uint8_t join[GS_MESH_MAX_VERTICES];
    _Atomic uint32_t built;   /* 1 + the number of the last job built here */
} MeshJob;
static MeshJob *mesh_jobs;
static _Atomic uint32_t mesh_made, mesh_claimed, mesh_freed, mesh_sleeping;
static SceUID mesh_work;
/* The batches in flight at most; 0: the VU thread builds its own. gl_render.c's timing tries each (DHD_VITA_TRY). */
unsigned vita_mesh_jobs = MESH_JOBS;

void graphics_mesh_publish(void);   /* gs_queue.inc */

static int mesh_job_run(void)
{
    uint32_t at = atomic_load(&mesh_claimed);
    do if (at == atomic_load(&mesh_made)) return 0;
    while (!atomic_compare_exchange_weak(&mesh_claimed, &at, at + 1));
    MeshJob *job = &mesh_jobs[at % MESH_JOBS];
    if (!mesh_build(&job->in)) job->in.words = 0;
    atomic_store(&job->built, at + 1);
    return 1;
}

static int mesh_worker(SceSize size, void *unused)
{
    void vita_thread_place(const char *name);
    (void)size, (void)unused;
    vita_thread_place("mesh");
    __asm__ volatile("vmsr fpscr, %0" :: "r"(3u << 24));   /* as graphics_queue.c's threads: NEON's own mode */
    for (;;) {
        while (mesh_job_run()) {}
        atomic_fetch_add(&mesh_sleeping, 1);
        if (atomic_load(&mesh_claimed) == atomic_load(&mesh_made)) sceKernelWaitSema(mesh_work, 1, NULL);
        atomic_fetch_sub(&mesh_sleeping, 1);
    }
}

/* DHD_VITA_TRY=1, once a loop: the batch at hand built 300 times. The least time is the work alone, the mean
   has the other threads in it; then what a signal and the shortest sleeps cost. */
static void mesh_measure(void)
{
    static int on = -1;
    static uint32_t seen;
    const unsigned base = vu1.vi[2] & 1023, n = vu1.vu0_mem[base].w[0] & 0x7FFF;
    if (on < 0) on = getenv("DHD_VITA_TRY") != NULL;
    if (!on || seen >> mesh.object & 1 || n < 30) return;
    seen |= 1u << mesh.object;
    static ps2_q128 vf[32];
    static MeshCounts counts;
    memcpy(vf, vu1.vf, sizeof vf);
    MeshInput in = {.vf = vf, .memory = vu1.vu0_mem, .base = base, .object = mesh.object, .packet = mesh.packet,
                    .stored = mesh.words_stored, .join = mesh.join, .count = &counts};
    uint64_t least = ~0ull, all = 0;
    int built = 0;
    for (int i = 0; i < 300; i++) {
        const uint64_t t = sceKernelGetProcessTimeWide();
        built = mesh_build(&in);
        const uint64_t took = sceKernelGetProcessTimeWide() - t;
        all += took;
        if (took < least) least = took;
    }
    fprintf(stderr, "vita try: loop %s, %u vertices, built %d, %u words: least %u us, mean %.1f us\n", mesh_programs[mesh.object].name,
            n, built, in.words, (unsigned)least, all / 300.0);
    static int once;
    if (once++) return;
    SceUID sema = sceKernelCreateSema("try", 0, 0, 1000, NULL);
    uint64_t t[4];
    t[0] = sceKernelGetProcessTimeWide();
    for (int i = 0; i < 200; i++) sceKernelSignalSema(sema, 1);
    t[1] = sceKernelGetProcessTimeWide();
    for (int i = 0; i < 50; i++) sceKernelDelayThread(20);
    t[2] = sceKernelGetProcessTimeWide();
    for (int i = 0; i < 200; i++) sceKernelGetProcessTimeWide();
    t[3] = sceKernelGetProcessTimeWide();
    sceKernelDeleteSema(sema);
    fprintf(stderr, "vita try: a signal %.2f us, a sleep of 20 us %.1f us, a clock read %.2f us\n", (t[1] - t[0]) / 200.0,
            (t[2] - t[1]) / 50.0, (t[3] - t[2]) / 200.0);
}

/* The VU thread: the batch as a job; 0 when it has to be built here. */
static int mesh_job_send(void)
{
    static int state;
    if (state < 0) return 0;
    if (!state) {
        mesh_jobs = calloc(MESH_JOBS, sizeof *mesh_jobs);
        mesh_work = sceKernelCreateSema("mesh", 0, 0, 1 << 20, NULL);
        state = mesh_jobs && mesh_work >= 0 ? 1 : -1;
        for (int i = 0; state > 0 && i < MESH_WORKERS; i++) {
            SceUID thread = sceKernelCreateThread("mesh", mesh_worker, 0x10000100, 64 << 10, 0, 0, NULL);
            if (thread >= 0) sceKernelStartThread(thread, 0, NULL);   /* without one the GS thread builds them */
        }
        if (state < 0) return 0;
    }
    const MeshProgram *prog = &mesh_programs[mesh.object];
    const ps2_q128 *m = vu1.vu0_mem;
    const unsigned base = vu1.vi[2] & 1023, n = m[base].w[0] & 0x7FFF, texture = m[base].w[3] & 0x7FFF;
    const uint32_t *head = m[base].w;
    const int lit = prog->colour == MESH_COLOUR_LIT_D5 || prog->colour == MESH_COLOUR_LIT;
    /* mesh_build's own tests of a batch's form; what only the loops without CLIP refuse stays with it */
    if (mesh.mode != MESH_SKIP || !prog->clip || prog->tag_loi || !(head[0] & 0x8000) || n < 1 || n > GS_MESH_MAX_VERTICES ||
        base + 1 + 3 * n > 1024 || (head[1] >> 26 & 3) || head[1] >> 28 != 3 || (head[2] & 0xFFF) != 0x412 ||
        !(head[1] >> 14 & 1) || (head[1] >> 15 & 7) != 4 || (head[1] >> 15 & 0x110) == 0x110 || texture > 1024 - 152)
        return 0;
    const float *scale = vu1.vf[31].f;
    if ((prog->colour == MESH_COLOUR_SCALED || prog->colour == MESH_COLOUR_HIGHLIGHT) &&
        !(scale[0] >= 0 && scale[1] >= 0 && scale[2] >= 0 && scale[3] >= 0)) return 0;
    if (texture && ((m[26].w[0] & 0xFFFF) != 4 || (m[26].w[1] >> 14 & 1) || (m[26].w[1] >> 26 & 3) || m[26].w[1] >> 28 != 1 ||
                    (m[26].w[2] & 15) != 0xE)) return 0;

    const uint32_t at = atomic_load_explicit(&mesh_made, memory_order_relaxed);
    const unsigned most = vita_mesh_jobs;
    if (!(at & 7) || at - atomic_load(&mesh_freed) >= most) graphics_mesh_publish();   /* a job is a small packet: they would stay in the batch */
    while (at - atomic_load(&mesh_freed) >= most)
        if (!mesh_job_run()) sceKernelDelayThread(50);
    MeshJob *job = &mesh_jobs[at % MESH_JOBS];
    ps2_q128 *to = job->memory;
    uint32x4_t colours = vdupq_n_u32(0), joins = colours, places = colours;
    to[base] = m[base];
    for (unsigned k = 0; k < n; k++) {
        const uint32_t *from = m[base + 1 + 3 * k].w;
        uint32_t *o = to[base + 1 + 3 * k].w;
        const uint32x4_t a = vld1q_u32(from), b = vld1q_u32(from + 4), c = vld1q_u32(from + 8);
        vst1q_u32(o, a); vst1q_u32(o + 4, b); vst1q_u32(o + 8, c);
        places = vmaxq_u32(places, vandq_u32(a, vdupq_n_u32(0xFFFF)));
        colours = vorrq_u32(colours, b);
        joins = vorrq_u32(joins, c);
    }
    const uint32x2_t some = vorr_u32(vget_low_u32(colours), vget_high_u32(colours));
    const unsigned pool = vgetq_lane_u32(places, 3) + 1;
    if ((vgetq_lane_u32(joins, 3) & ~0x800000u) || 373 + pool > 1024 ||
        (!lit && (vget_lane_u32(some, 0) | vget_lane_u32(some, 1)) > 255)) return 0;
    memcpy(to, m, 31 * sizeof *m);
    if (texture) memcpy(&to[149 + texture], &m[149 + texture], 3 * sizeof *m);
    to[164] = m[164];
    memcpy(&to[176], &m[176], (5 + pool) * sizeof *m);
    if (lit || prog->colour == MESH_COLOUR_HIGHLIGHT || prog->st == MESH_ST_ENVIRONMENT)
        memcpy(&to[373], &m[373], pool * sizeof *m);
    memcpy(&to[996], &m[996], 4 * sizeof *m);
    memcpy(&to[1013], &m[1013], 3 * sizeof *m);
    memcpy(&job->vf[1], &vu1.vf[1], 4 * sizeof *m);
    job->vf[13] = vu1.vf[13]; job->vf[18] = vu1.vf[18]; job->vf[19] = vu1.vf[19]; job->vf[31] = vu1.vf[31];
    job->in = (MeshInput){.vf = job->vf, .memory = to, .base = base, .object = mesh.object, .packet = job->packet,
                          .stored = job->stored, .join = job->join, .count = &job->counts};
    if (prog->backface) vu1.vf[6].f[0] = !(head[3] & 0x8000) == !(n & 1) ? -1.0f : 1.0f;   /* as mesh_build leaves it */
    atomic_store(&mesh_made, at + 1);
    if (atomic_load(&mesh_sleeping)) sceKernelSignalSema(mesh_work, 1);
    graphics_gif_feed(GS_PATH_MESH, &at, 1);
    return 1;
}

/* The GS thread: job number at's item (its words in *words, 0: dropped), and the job's place given back. */
const uint32_t *mesh_job_take(uint32_t at, unsigned *words)
{
    MeshJob *job = &mesh_jobs[at % MESH_JOBS];
    for (unsigned spins = 0; atomic_load(&job->built) != at + 1; spins++)
        if (!mesh_job_run() && spins > 200) sceKernelDelayThread(20);
    *words = job->in.words;
    return job->packet;
}
void mesh_job_done(void) { atomic_fetch_add(&mesh_freed, 1); }
