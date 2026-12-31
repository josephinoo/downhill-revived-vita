/* The Vita's half of host_api.h: what host_posix.c is on the other POSIX hosts (finding 299). No page
   protection and no access-fault guard: both report that they are not there. */
#include <arm_neon.h>
#include <errno.h>
#include <psp2/power.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdio_ext.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "host_api.h"
#include "host_os.h"

#define DATA "ux0:data/downhill"
int _newlib_heap_size_user = 160 * 1024 * 1024;   /* the renderer takes what is left of the memory (gxm.inc gxm_start) */
unsigned int sceUserMainThreadStackSize = 1024 * 1024;

/* newlib's descriptor (its vitadescriptor.h): the system's file comes first. */
typedef struct { SceUID file; } Descriptor;
Descriptor *__vita_fd_grab(int fd);
int __vita_fd_drop(Descriptor *);

/* A line with what may be return addresses on this thread's stack, for addr2line on game.elf. */
static void callers(const char *what, int value)
{
    uint32_t *sp = __builtin_frame_address(0);
    char line[256];
    int n = snprintf(line, sizeof line, "vita: %s (%d); callers:", what, value);
    for (int i = 0, found = 0; i < 400 && found < 16; i++)
        if (sp[i] > 0x81000000 && sp[i] < 0x824b0000 && sp[i] & 1) { n += snprintf(line + n, sizeof line - n, " %08x", (unsigned)sp[i] & ~1u); found++; }
    line[n++] = '\n';
    SceUID f = sceIoOpen(DATA "/exit.log", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
    if (f >= 0) { sceIoWrite(f, line, n); sceIoClose(f); }
}

/* Fast NEON memcmp replacing newlib's 4B/10-insn Thumb loop (4.6% of Core 2 + 1.2% of Core 1). */
__attribute__((used)) int __wrap_memcmp(const void *a, const void *b, size_t n)
{
    const uint8_t *pa = (const uint8_t *)a, *pb = (const uint8_t *)b;
    while (n >= 32) {
        uint8x16_t d0 = veorq_u8(vld1q_u8(pa), vld1q_u8(pb));
        uint8x16_t d1 = veorq_u8(vld1q_u8(pa + 16), vld1q_u8(pb + 16));
        uint64x2_t d = vreinterpretq_u64_u8(vorrq_u8(d0, d1));
        if (vget_lane_u64(vorr_u64(vget_low_u64(d), vget_high_u64(d)), 0)) break;
        pa += 32; pb += 32; n -= 32;
    }
    while (n >= 16) {
        uint64x2_t d = vreinterpretq_u64_u8(veorq_u8(vld1q_u8(pa), vld1q_u8(pb)));
        if (vget_lane_u64(vorr_u64(vget_low_u64(d), vget_high_u64(d)), 0)) break;
        pa += 16; pb += 16; n -= 16;
    }
    while (n >= 4) {
        uint32_t wa, wb;
        memcpy(&wa, pa, 4); memcpy(&wb, pb, 4);
        if (wa != wb) break;
        pa += 4; pb += 4; n -= 4;
    }
    while (n--) {
        int diff = (int)*pa++ - (int)*pb++;
        if (diff) return diff;
    }
    return 0;
}

/* newlib's gives the heap back while the other threads still run on it. */
/* newlib's getenv compares the name with every variable, and a picture asks for dozens: 1 % of the game thread. The
   answers are kept until a variable changes; an entry is never written again, so any thread may read it. */
typedef struct { const char *value; char name[]; } Asked;
static Asked *asked[1024];
char *__real_getenv(const char *name);
int __real_setenv(const char *name, const char *value, int over);
int __real_unsetenv(const char *name);
__attribute__((used)) char *__wrap_getenv(const char *name)
{
    uint32_t h = 2166136261u;
    size_t n = 0;
    for (; name[n]; n++) h = (h ^ (uint8_t)name[n]) * 16777619u;
    Asked **at = &asked[(h ^ h >> 16) % 1024], *a = __atomic_load_n(at, __ATOMIC_ACQUIRE);
    if (a) return strcmp(a->name, name) ? __real_getenv(name) : (char *)a->value;   /* two names in one place: the first has it */
    char *value = __real_getenv(name);
    if ((a = malloc(sizeof *a + n + 1))) {
        a->value = value; memcpy(a->name, name, n + 1);
        Asked *none = NULL;
        if (!__atomic_compare_exchange_n(at, &none, a, 0, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) free(a);
    }
    return value;
}
/* The old entries stay allocated: another thread may be reading one. */
static void forget_asked(void) { for (unsigned i = 0; i < 1024; i++) __atomic_store_n(&asked[i], NULL, __ATOMIC_RELEASE); }
__attribute__((used)) int __wrap_setenv(const char *name, const char *value, int over)
{ const int r = __real_setenv(name, value, over); forget_asked(); return r; }
__attribute__((used)) int __wrap_unsetenv(const char *name) { const int r = __real_unsetenv(name); forget_asked(); return r; }

__attribute__((used)) void __wrap__exit(int code)
{
    callers("exit", code);
    sceKernelExitProcess(code);
    for (;;) {}
}

/* newlib's lseek reads through a null descriptor when the file is not open: an error here. */
struct _reent;
off_t __real__lseek_r(struct _reent *, int, off_t, int);
__attribute__((used)) off_t __wrap__lseek_r(struct _reent *r, int fd, off_t offset, int whence)
{
    Descriptor *d = fd < 0 ? NULL : __vita_fd_grab(fd);
    if (!d) {
        callers("seek in a file that is not open", fd);
        errno = EBADF;
        return -1;
    }
    __vita_fd_drop(d);
    return __real__lseek_r(r, fd, offset, whence);
}

static long long seek64(FILE *f, long long offset, int whence)
{
    Descriptor *d = __vita_fd_grab(fileno(f));
    if (!d) return -1;
    long long at = sceIoLseek(d->file, offset, whence);
    __vita_fd_drop(d);
    return at;
}

/* Where the program is in the file: what stdio read ahead does not count, what it has yet to write does. */
long long host_ftell(FILE *f)
{
    if (__fwriting(f) && fflush(f)) return -1;
    long long at = seek64(f, 0, SCE_SEEK_CUR);
    return at < 0 ? -1 : at - (__fwriting(f) ? 0 : f->_r);
}

/* stdio's buffer is dropped, so its own (32-bit) idea of the position is never used. */
int host_fseek(FILE *f, long long offset, int whence)
{
    if (__fwriting(f) && fflush(f)) return -1;
    if (whence == SEEK_CUR && !__fwriting(f)) offset -= f->_r;
    __fpurge(f);
    clearerr(f);
    return seek64(f, offset, whence) < 0 ? -1 : 0;
}

#include "log_vita.inc"

unsigned long host_last_error(void) { return (unsigned long)errno; }

/* The data folder stands for the executable's: dhd.ini, saves and dhd.log go there. */
unsigned host_exe_path(char *out, unsigned size)
{
    int n = snprintf(out, size, "%s", DATA "/dhd64");
    return n > 0 && (unsigned)n < size ? (unsigned)n : 0;
}

void host_exit(int code)
{
    host_log_drain();
    fflush(NULL);
    sceKernelExitProcess(code);
    for (;;) {}
}

/* The callers speak MXCSR (host_posix.c): RC in bits 13-14 is FPSCR's RMode (22-23), FTZ/DAZ its FZ. */
static const unsigned rc_to_rmode[4] = {0, 2, 1, 3}, rmode_to_rc[4] = {0, 2, 1, 3};
unsigned host_fp_csr(void)
{
    uint32_t v;
    __asm__ volatile("vmrs %0, fpscr" : "=r"(v));
    return 0x1F80u | rmode_to_rc[v >> 22 & 3] << 13 | (v >> 24 & 1 ? 0x8040u : 0);
}
void host_fp_set_csr(unsigned csr)
{
    uint32_t v = rc_to_rmode[csr >> 13 & 3] << 22 | (csr & 0x8040u ? 1u << 24 : 0);
    __asm__ volatile("vmsr fpscr, %0" :: "r"(v) : "memory");
}

uint64_t host_cycles(void) { return sceKernelGetProcessTimeWide() * 1000u; }

void host_putenv_s(const char *name, const char *value)
{
    if (!value || !*value) unsetenv(name);
    else setenv(name, value, 1);
}
void host_putenv(const char *text)
{
    const char *eq = strchr(text, '=');
    char name[256];
    if (!eq || eq == text || (size_t)(eq - text) >= sizeof name) return;
    memcpy(name, text, (size_t)(eq - text));
    name[eq - text] = 0;
    host_putenv_s(name, eq + 1);
}

int host_mem_protect(uint32_t at, uint32_t size, int protection) { (void)at; (void)size; (void)protection; return 0; }
int host_fault_guard(int (*on_fault)(uint32_t address)) { (void)on_fault; return 0; }
int host_fault_guard_here(void) { return 0; }
void host_code_range(uintptr_t *lo, uintptr_t *hi) { *lo = *hi = 0; }
uintptr_t host_heartbeat_eip(void) { return 0; }

static void (*heartbeat_beat)(void);
static void *heartbeat_run(void *unused)
{
    for (;;) { sleep(30); heartbeat_beat(); }
    return unused;
}
void host_heartbeat_start(void (*beat)(void))
{
    pthread_t t;
    heartbeat_beat = beat;
    if (pthread_create(&t, NULL, heartbeat_run, NULL) == 0) pthread_detach(t);
}

void host_os_system(char *out, unsigned size) { snprintf(out, size, "PS Vita, Cortex-A9 (armv7)"); }
FILE *host_os_fopen(const char *path, const char *mode) { return fopen(path, mode); }

#include "profile.inc"

/* The game and the VU thread, the two longest, have a core each to themselves; the GS thread and the sound share the
   other two with the renderer. Without the CapUnlocker plugin there is no fourth core (the call fails) and the GS
   thread goes wherever there is room. */
enum { CORE_ANY = 0x70000, CORE_THIRD = 0x40000, CORE_FOURTH = 0x80000 };
#include "pgo.inc"
static SceUID watched_threads[5] = {-1, -1, -1, -1, -1};   /* game, vu, gs, native, sound */
void vita_thread_place(const char *name)
{
    const int id = sceKernelGetThreadId();
    const int slot = !strcmp(name, "game") ? 0 : !strcmp(name, "vu") ? 1 : !strcmp(name, "gs") ? 2 : !strcmp(name, "native") ? 3 : -1;
    if (slot >= 0) __atomic_store_n(&watched_threads[slot], id, __ATOMIC_RELAXED);
    if (slot == 0) pgo_start();
    const int core = slot == 0 ? 0x10000 : slot == 1 ? 0x20000 : slot == 3 ? 0x40000 : 0;
    int fourth = 0;
    if (core) sceKernelChangeThreadCpuAffinityMask(id, core);
    else if (slot == 2) {
        fourth = sceKernelChangeThreadCpuAffinityMask(id, CORE_THIRD | CORE_FOURTH) >= 0;
        if (!fourth) sceKernelChangeThreadCpuAffinityMask(id, CORE_ANY);
    } else return;
    fprintf(stderr, "vita: thread %s on cores %x\n", name, (core ? core : fourth ? CORE_THIRD | CORE_FOURTH : CORE_ANY) >> 16);
    prof_thread(name);
}

/* Real CPU time (us, excluding scheduler waits) and last core of each watched thread. */
int vita_thread_cpu(uint64_t us[5], int cpu[5])
{
    int any = 0;
    for (int i = 0; i < 5; i++) {
        us[i] = 0; cpu[i] = -1;
        SceUID id = __atomic_load_n(&watched_threads[i], __ATOMIC_RELAXED);
        SceKernelThreadInfo info = {.size = sizeof info};
        if (id >= 0 && sceKernelGetThreadInfo(id, &info) >= 0) {
            us[i] = info.runClocks;
            cpu[i] = info.lastExecutedCpuId;
            if (us[i]) any = 1;
        }
    }
    return any;
}

/* us each core has idled, ever; 0 when the system does not say. */
int vita_idle(uint64_t us[4])
{
    SceKernelSystemInfo now = {.size = sizeof now};
    if (sceKernelGetSystemInfo(&now) < 0) return 0;
    for (int i = 0; i < 4; i++) us[i] = now.cpuInfo[i].idleClock;
    return 1;
}

/* The sound's ticks (port/hle/sound.c), on the core the renderer mostly waits on, or the fourth; before the GS and the
   renderer there (0xF0), whom the game does not wait for in the middle of a picture. */
static SceUID sound_asked = -1, sound_done = -1;
static void (*sound_run)(void);
static int sound_pending;   /* the game thread's alone: asked for and not waited for */
uint32_t vita_sound_us, vita_sound_waited_us;   /* us the sound's ticks took, and the game waited for them, ever; for gxm_render.c's timing */
static int sound_thread(SceSize size, void *unused)
{
    const int id = sceKernelGetThreadId();
    __atomic_store_n(&watched_threads[4], id, __ATOMIC_RELAXED);
    if (sceKernelChangeThreadCpuAffinityMask(id, CORE_THIRD | CORE_FOURTH) < 0) sceKernelChangeThreadCpuAffinityMask(id, CORE_THIRD);
    host_fp_mode(HOST_FP_EE);   /* as the game's thread has it */
    prof_thread("sound");
    for (;;) {
        sceKernelWaitSema(sound_asked, 1, NULL);
        const uint64_t from = sceKernelGetProcessTimeWide();
        sound_run();
        __atomic_add_fetch(&vita_sound_us, (uint32_t)(sceKernelGetProcessTimeWide() - from), __ATOMIC_RELAXED);
        sceKernelSignalSema(sound_done, 1);
    }
    return 0;
}
int vita_sound_start(void (*run)(void))
{
    if (sound_asked < 0) {
        sound_run = run;
        sound_asked = sceKernelCreateSema("sound asked", 0, 0, 1 << 20, NULL);
        sound_done = sceKernelCreateSema("sound done", 0, 0, 1 << 20, NULL);
        SceUID thread = sceKernelCreateThread("sound", sound_thread, 0x100000F0, 256 * 1024, 0, 0, NULL);
        fprintf(stderr, "vita: thread sound %s\n", thread >= 0 && sceKernelStartThread(thread, 0, NULL) >= 0 ? "started" : "did not start");
    }
    sound_pending++;
    sceKernelSignalSema(sound_asked, 1);
    return 1;
}
void host_sound_wait(void)
{
    if (!sound_pending) return;
    const uint64_t from = sceKernelGetProcessTimeWide();
    sceKernelWaitSema(sound_done, sound_pending, NULL);
    __atomic_add_fetch(&vita_sound_waited_us, (uint32_t)(sceKernelGetProcessTimeWide() - from), __ATOMIC_RELAXED);
    sound_pending = 0;
}

/* ---- files read by position; the next piece ahead ----
   A song comes 32 KB at a time while it plays (sound.c STREAM_CHUNK), a course in up to 58 pieces of 128 KB, each
   unpacked before the next is asked for; each piece stopped the game's thread for the card. After one, a thread of its
   own reads the piece that follows it. The game sees the same bytes at the same calls. */
enum { SONG_BYTES = 32 << 10, AHEAD_BYTES = 128 << 10, AHEAD_SLOTS = 6, SECTOR_BYTES = 2048 };
enum { AHEAD_FREE, AHEAD_WANTED, AHEAD_READING, AHEAD_READY };
static struct { _Atomic int state; SceUID file; uint64_t at; size_t size; int64_t got; uint8_t *bytes; uint64_t asked; /* when last, by vita_file_ahead */ } ahead[AHEAD_SLOTS];
static SceUID ahead_asked = -1;
uint32_t vita_reads, vita_reads_ahead, vita_reads_wrong, vita_read_us;   /* pieces asked for, ready, not the file's (DHD_VITA_READ_CHECK=1), the wait */

static int64_t read_at(SceUID file, uint64_t at, uint8_t *to, size_t size)
{
    size_t done = 0;
    while (done < size) {
        const int n = sceIoPread(file, to + done, size - done, (SceOff)(at + done));
        if (n < 0) return -1;
        if (!n) break;
        done += (size_t)n;
    }
    return (int64_t)done;
}
static int ahead_thread(SceSize size, void *unused)
{
    (void)size; (void)unused;
    const int id = sceKernelGetThreadId();
    if (sceKernelChangeThreadCpuAffinityMask(id, CORE_THIRD | CORE_FOURTH) < 0) sceKernelChangeThreadCpuAffinityMask(id, CORE_THIRD);
    for (;;) {
        SceUInt wait = 100 * 1000;   /* a lost signal only delays */
        sceKernelWaitSema(ahead_asked, 1, &wait);
        for (int i = 0; i < AHEAD_SLOTS; i++) {
            int wanted = AHEAD_WANTED;
            if (!atomic_compare_exchange_strong(&ahead[i].state, &wanted, AHEAD_READING)) continue;
            ahead[i].got = read_at(ahead[i].file, ahead[i].at, ahead[i].bytes, ahead[i].size);
            atomic_store(&ahead[i].state, AHEAD_READY);
        }
    }
    return 0;
}
static void ahead_start(void)
{
    ahead_asked = sceKernelCreateSema("ahead", 0, 0, 1 << 20, NULL);
    for (int i = 0; i < AHEAD_SLOTS; i++) if (!(ahead[i].bytes = malloc(AHEAD_BYTES))) return;
    SceUID thread = sceKernelCreateThread("ahead", ahead_thread, 0x10000100, 16 * 1024, 0, 0, NULL);
    if (thread < 0 || sceKernelStartThread(thread, 0, NULL) < 0) ahead[0].bytes = NULL;
}
/* A free slot, else one read in vain: what was asked for is that after a second without asking. -1: none. */
static int ahead_slot(void)
{
    const uint64_t now = sceKernelGetProcessTimeWide();
    int oldest = -1;
    for (int i = 0; i < AHEAD_SLOTS; i++) {
        const int state = atomic_load(&ahead[i].state);
        if (state == AHEAD_FREE) return i;
        if (state == AHEAD_READY && now - ahead[i].asked > 1000 * 1000 && (oldest < 0 || ahead[i].asked < ahead[oldest].asked)) oldest = i;
    }
    return oldest;
}
static void ahead_ask(int slot, SceUID file, uint64_t at, size_t size, uint64_t asked)
{
    ahead[slot].asked = asked;
    ahead[slot].file = file; ahead[slot].at = at; ahead[slot].size = size;
    atomic_store(&ahead[slot].state, AHEAD_WANTED);
    sceKernelSignalSema(ahead_asked, 1);
}
static atomic_flag ahead_busy = ATOMIC_FLAG_INIT;
/* host_file_ahead */
int vita_file_ahead(FILE *f, uint64_t at, size_t size)
{
    Descriptor *d = size <= AHEAD_BYTES ? __vita_fd_grab(fileno(f)) : NULL;
    if (!d) return 1;
    const SceUID file = d->file;
    __vita_fd_drop(d);
    if (atomic_flag_test_and_set(&ahead_busy)) return 1;
    if (ahead_asked < 0) ahead_start();
    int ready = !ahead[0].bytes, i = 0;
    if (!ready) {
        for (; i < AHEAD_SLOTS; i++)
            if (atomic_load(&ahead[i].state) != AHEAD_FREE && ahead[i].file == file && ahead[i].at == at && ahead[i].size == size) break;
        const uint64_t now = sceKernelGetProcessTimeWide();
        if (i < AHEAD_SLOTS) { ready = atomic_load(&ahead[i].state) == AHEAD_READY; ahead[i].asked = now; }
        else if ((i = ahead_slot()) >= 0) ahead_ask(i, file, at, size, now);
    }
    atomic_flag_clear(&ahead_busy);
    return ready;
}
/* The disc's reads are the game thread's alone; a second reader at the same time goes to the card itself. */
static int64_t file_read(FILE *f, uint64_t at, void *dst, size_t size)
{
    Descriptor *d = __vita_fd_grab(fileno(f));
    if (!d) return -1;
    const SceUID file = d->file;
    __vita_fd_drop(d);
    if (atomic_flag_test_and_set(&ahead_busy)) return read_at(file, at, dst, size);
    static uint64_t end;   /* of the last read */
    const int follows = at == end;
    end = at + size;
    if (size == SECTOR_BYTES && at % SECTOR_BYTES == 0) {   /* folders and small files come a sector at a time */
        static uint8_t window[SONG_BYTES];
        static SceUID of = -1;
        static uint64_t start;
        if (of != file || at < start || at + size > start + sizeof window) {
            of = read_at(file, at, window, sizeof window) == sizeof window ? file : -1;
            start = at;
        }
        const int64_t got = of == file ? (memcpy(dst, window + (at - start), size), (int64_t)size) : read_at(file, at, dst, size);
        atomic_flag_clear(&ahead_busy);
        return got;
    }
    int asked = 0;
    for (int i = 0; i < AHEAD_SLOTS; i++)
        asked |= atomic_load(&ahead[i].state) != AHEAD_FREE && ahead[i].file == file && ahead[i].at == at && ahead[i].size == size;
    if (!asked && size != SONG_BYTES && (!follows || size > AHEAD_BYTES)) {
        const int64_t got = read_at(file, at, dst, size);
        atomic_flag_clear(&ahead_busy);
        return got;
    }
    if (ahead_asked < 0) ahead_start();
    const uint64_t from = sceKernelGetProcessTimeWide();
    int64_t got = -2;
    int use = -1, next = -1, alone = 0;   /* alone: the next one is asked for by itself too */
    for (int i = 0; i < AHEAD_SLOTS; i++) {
        if (atomic_load(&ahead[i].state) == AHEAD_FREE || ahead[i].file != file) continue;
        if (ahead[i].at == at && ahead[i].size == size) use = i;
        if (ahead[i].at == at + size && ahead[i].size == size) next = i;
    }
    if (use >= 0) {
        alone = ahead[use].asked != 0;
        int wanted = AHEAD_WANTED;
        if (!atomic_compare_exchange_strong(&ahead[use].state, &wanted, AHEAD_FREE)) {   /* else its thread had not begun */
            if (atomic_load(&ahead[use].state) == AHEAD_READY) vita_reads_ahead++;
            while (atomic_load(&ahead[use].state) != AHEAD_READY) sceKernelDelayThread(300);
            if ((got = ahead[use].got) >= 0) memcpy(dst, ahead[use].bytes, (size_t)got);
            atomic_store(&ahead[use].state, AHEAD_FREE);
            static uint8_t *check;
            static int checks = -1;
            if (checks < 0) checks = getenv("DHD_VITA_READ_CHECK") && (check = malloc(AHEAD_BYTES));
            if (checks && got >= 0 && (read_at(file, at, check, size) != got || memcmp(check, dst, (size_t)got))) vita_reads_wrong++;
        }
    }
    if (got < 0) got = read_at(file, at, dst, size);
    vita_reads++;
    vita_read_us += (uint32_t)(sceKernelGetProcessTimeWide() - from);
    if (got == (int64_t)size && next < 0 && !alone && ahead[0].bytes) {
        if ((next = ahead_slot()) >= 0) ahead_ask(next, file, at + size, size, 0);
    }
    atomic_flag_clear(&ahead_busy);
    return got;
}
uint32_t vita_disc_reads, vita_disc_kb, vita_disc_us, vita_disc_longest_us;   /* all of the reads, the songs' too */
int64_t vita_file_read(FILE *f, uint64_t at, void *dst, size_t size)
{
    const uint64_t from = sceKernelGetProcessTimeWide();
    const int64_t got = file_read(f, at, dst, size);
    const uint32_t us = (uint32_t)(sceKernelGetProcessTimeWide() - from);
    vita_disc_reads++; vita_disc_kb += (uint32_t)(size >> 10); vita_disc_us += us;
    if (us > vita_disc_longest_us) vita_disc_longest_us = us;
    return got;
}

/* When no picture comes for six seconds, what each thread does goes to exit.log, straight to the card: running (its
   CPU time moves) or waiting, and for what. A console that has stopped altogether writes nothing. */
unsigned vita_pictures_shown;   /* gxm_render.c */
extern volatile unsigned vita_drawing_at;
static int stall_thread(SceSize size, void *unused)
{
    (void)size; (void)unused;
    static const char *const names[5] = {"game", "vu", "gs", "native", "sound"};
    unsigned last = 0, still = 0;
    uint64_t ran[5] = {0};
    for (;;) {
        sceKernelDelayThread(1000 * 1000);
        const unsigned now = __atomic_load_n(&vita_pictures_shown, __ATOMIC_RELAXED);
        still = now && now == last ? still + 1 : 0;
        last = now;
        if (still < 5 || still > 7) continue;
        char line[640];
        int n = snprintf(line, sizeof line, "vita stall: %u s without a picture after %u, drawing at %x:", still, now, vita_drawing_at);
        for (int i = 0; i < 5; i++) {
            const SceUID id = __atomic_load_n(&watched_threads[i], __ATOMIC_RELAXED);
            SceKernelThreadInfo t = {.size = sizeof t};
            if (id < 0 || sceKernelGetThreadInfo(id, &t) < 0) continue;
            n += snprintf(line + n, sizeof line - n, " %s ran %u ms, status %x wait %x on %x;", names[i], (unsigned)((t.runClocks - ran[i]) / 1000),
                          (unsigned)t.status, (unsigned)t.waitType, (unsigned)t.waitId);
            ran[i] = t.runClocks;
        }
        SceKernelSemaInfo asked = {.size = sizeof asked}, done = {.size = sizeof done};
        if (sound_asked >= 0 && sceKernelGetSemaInfo(sound_asked, &asked) >= 0 && sceKernelGetSemaInfo(sound_done, &done) >= 0)
            n += snprintf(line + n, sizeof line - n, " sound: asked %x %d, done %x %d, pending %d", (unsigned)sound_asked, asked.currentCount,
                          (unsigned)sound_done, done.currentCount, sound_pending);
        line[n++] = '\n';
        SceUID f = sceIoOpen(DATA "/exit.log", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
        if (f >= 0) { sceIoWrite(f, line, n); sceIoClose(f); }
    }
    return 0;
}
__attribute__((constructor)) static void stall_watch(void)
{
    SceUID thread = sceKernelCreateThread("stall", stall_thread, 64, 16 * 1024, 0, 0, NULL);
    if (thread >= 0) sceKernelStartThread(thread, 0, NULL);
}

/* The most a retail console gives a game; an overclock plugin's own setting wins over it. */
__attribute__((constructor)) static void clocks(void)
{
    scePowerSetArmClockFrequency(444);
    scePowerSetBusClockFrequency(222);
    scePowerSetGpuClockFrequency(222);
    scePowerSetGpuXbarClockFrequency(166);
}
void vita_clocks(int out[4])
{
    out[0] = scePowerGetArmClockFrequency(); out[1] = scePowerGetBusClockFrequency();
    out[2] = scePowerGetGpuClockFrequency(); out[3] = scePowerGetGpuXbarClockFrequency();
}

uint32_t vita_now(void) { return sceKernelGetProcessTimeLow(); }   /* us */
