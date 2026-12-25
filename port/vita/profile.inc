/* DHD_VITA_PROF=1, included by host_vita.c: where each named thread is about 50 times a second (its pc and lr) in
   prof.bin as {thread (+ 256 in a race), pc, lr}, which port/vita/profile.py reads. A console may end the game for asking: prof-try is there
   while it is not known, and a start that finds it does not ask again. (The ARM counters of psp2/perf.h did end it.) */
int sceKernelGetThreadContextForVM(SceUID thread, void *cpu, void *vfp);
int sceKernelSuspendThreadForVM(SceUID thread);
int sceKernelResumeThreadForVM(SceUID thread);

enum { PROF_THREADS = 5, PROF_SAMPLES = 1024 };
static struct { SceUID id; char name[8]; } prof[PROF_THREADS];
static int prof_count;

static volatile int prof_spun;
static int prof_spin(SceSize size, void *unused) { (void)size; (void)unused; while (!prof_spun) __asm__ volatile("nop"); return 0; }
/* size, cpsr, r0-r15, 4 more; size, fpscr, s0-s63 (Vita3K's SceKernelThreadCpuRegisterInfo, ...VfpRegisterInfo) */
static uint32_t prof_cpu[22] = {sizeof prof_cpu}, prof_vfp[66] = {sizeof prof_vfp};
enum { PROF_LR = 2 + 14, PROF_PC = 2 + 15 };
/* The thread's pc and lr; 0 if the system does not say. */
static int prof_look(SceUID id, uint32_t at[2])
{
    if (sceKernelSuspendThreadForVM(id) < 0) return 0;
    const int got = sceKernelGetThreadContextForVM(id, prof_cpu, prof_vfp);
    sceKernelResumeThreadForVM(id);
    at[0] = prof_cpu[PROF_PC]; at[1] = prof_cpu[PROF_LR];
    return got >= 0;
}
/* Tried on a thread nobody needs: 1 when its pc is in prof_spin. */
static int prof_works(void)
{
    uint32_t at[2] = {0, 0};
    SceUID id = sceKernelCreateThread("spin", prof_spin, 190, 4096, 0, 0, NULL);
    if (id < 0 || sceKernelStartThread(id, 0, NULL) < 0) { fprintf(stderr, "vita prof: no thread, %x\n", id); return 0; }
    sceKernelDelayThread(20000);
    const int s = sceKernelSuspendThreadForVM(id);
    const int g = sceKernelGetThreadContextForVM(id, prof_cpu, prof_vfp), r = sceKernelResumeThreadForVM(id);
    fprintf(stderr, "vita prof: suspend %x, context %x, resume %x, pc %08x lr %08x, spin at %08x\n", s, g, r, (unsigned)prof_cpu[PROF_PC],
            (unsigned)prof_cpu[PROF_LR], (unsigned)(uintptr_t)prof_spin);
    const int near = prof_look(id, at) && at[0] - ((uint32_t)(uintptr_t)prof_spin & ~1u) < 64;
    prof_spun = 1;   /* else no core would ever idle, nor the log say how busy each is */
    return s >= 0 && g >= 0 && r >= 0 && near;
}
extern int perf_log_riding(void);   /* perf_log.c */
static int prof_run(SceSize size, void *unused)
{
    (void)size; (void)unused;
    /* away from the game's and the VU thread's cores: it wakes 50 times a second */
    if (sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), 0x80000) < 0) sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), 0x40000);
    static uint32_t samples[PROF_SAMPLES][3];
    while (__atomic_load_n(&prof_count, __ATOMIC_ACQUIRE) < PROF_THREADS) sceKernelDelayThread(100000);
    sceKernelDelayThread(12000000);   /* the game's start is not disturbed */
    SceUID mark = sceIoOpen(DATA "/prof-try", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_EXCL, 0666);
    if (mark < 0) { fprintf(stderr, "vita prof: the last try ended the game (delete prof-try to try again)\n"); return 0; }
    sceIoClose(mark);
    const int works = prof_works();
    if (!works) sceIoRemove(DATA "/prof-try");
    fprintf(stderr, "vita prof: %s\n", works ? "sampling" : "the system does not say");
    if (!works) return 0;
    unsigned n = 0, blocks = 0;
    extern uint64_t kernel_vsync_count;
    const uint64_t fields = kernel_vsync_count;
    SceUID file = sceIoOpen(DATA "/prof.bin", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    for (;;) {
        sceKernelDelayThread(20000);   /* a round stops each thread for about 0.5 ms: at 1.5 ms it slowed what it measured */
        const int threads = __atomic_load_n(&prof_count, __ATOMIC_ACQUIRE);
        for (int i = 0; i < threads; i++)
            if (prof_look(prof[i].id, &samples[n][1])) { samples[n][0] = i | (perf_log_riding() ? 256 : 0); if (++n == PROF_SAMPLES) {
                sceIoWrite(file, samples, sizeof samples); n = 0;
                if (++blocks == 3 && kernel_vsync_count > fields + 8) sceIoRemove(DATA "/prof-try");   /* the game goes on under it */
            } }
    }
}
/* On the thread itself. */
static void prof_thread(const char *name)
{
    if (!getenv("DHD_VITA_PROF") || prof_count == PROF_THREADS) return;
    if (!prof_count) {
        SceUID id = sceKernelCreateThread("prof", prof_run, 96, 64 << 10, 0, 0, NULL);
        if (id >= 0) sceKernelStartThread(id, 0, NULL);
        else fprintf(stderr, "vita prof: no thread, %x\n", id);
    }
    prof[prof_count].id = sceKernelGetThreadId();
    strncpy(prof[prof_count].name, name, sizeof prof->name - 1);
    __atomic_store_n(&prof_count, prof_count + 1, __ATOMIC_RELEASE);
}
