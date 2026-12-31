/* The log on the Vita, included by host_vita.c: stdout and stderr write into a ring in memory, and a thread of the lowest priority takes it to
   the card. Opening the file again from the drawing thread every 3 s, and each line written from the thread that says it, held pictures up.
   The file is closed after each turn: that gets it onto the card (and out of Vita3K's own buffer). */
#include <pthread.h>
#include <stdatomic.h>
enum { LOG_RING = 128 << 10 };
static char log_ring[LOG_RING], log_path[512];
static _Atomic uint32_t log_put, log_got;   /* bytes since the start */
static _Atomic unsigned log_missed;         /* bytes that found no room */
static pthread_mutex_t log_writers = PTHREAD_MUTEX_INITIALIZER;
static atomic_flag log_out = ATOMIC_FLAG_INIT;

static _READ_WRITE_RETURN_TYPE log_take(struct _reent *r, void *cookie, const char *text, _READ_WRITE_BUFSIZE_TYPE n)
{
    (void)r; (void)cookie;
    pthread_mutex_lock(&log_writers);   /* the thread below never takes it, so no one waits for the card */
    const uint32_t at = atomic_load_explicit(&log_put, memory_order_relaxed);
    if ((uint32_t)n > LOG_RING - (at - atomic_load_explicit(&log_got, memory_order_acquire))) atomic_fetch_add(&log_missed, (unsigned)n);
    else {
        const uint32_t from = at % LOG_RING, first = (uint32_t)n < LOG_RING - from ? (uint32_t)n : LOG_RING - from;
        memcpy(log_ring + from, text, first);
        memcpy(log_ring, text + first, n - first);
        atomic_store_explicit(&log_put, at + n, memory_order_release);
    }
    pthread_mutex_unlock(&log_writers);
    return n;
}
/* What is in the ring to the file. Also the last words of a crash: then it waits half a second at most for the thread. */
void host_log_drain(void)
{
    if (!*log_path) return;
    for (int i = 0; atomic_flag_test_and_set(&log_out); i++) { if (i == 250) return; sceKernelDelayThread(2000); }
    const uint32_t from = atomic_load_explicit(&log_got, memory_order_relaxed), to = atomic_load_explicit(&log_put, memory_order_acquire);
    const SceUID file = from == to ? -1 : sceIoOpen(log_path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
    if (file >= 0) {
        const uint32_t at = from % LOG_RING, n = to - from, first = n < LOG_RING - at ? n : LOG_RING - at;
        sceIoWrite(file, log_ring + at, first);
        if (n > first) sceIoWrite(file, log_ring, n - first);
        char note[64];
        const unsigned missed = atomic_exchange(&log_missed, 0);
        if (missed) sceIoWrite(file, note, snprintf(note, sizeof note, "log: %u bytes found no room\n", missed));
        sceIoClose(file);
        atomic_store_explicit(&log_got, to, memory_order_release);
    }
    atomic_flag_clear(&log_out);
}
static int log_thread(SceSize size, void *data)
{
    (void)size; (void)data;
    for (;;) { sceKernelDelayThread(2000000); host_log_drain(); }
    return 0;
}
void vita_log_start(const char *path, const char *mode)
{
    const SceUID file = sceIoOpen(path, SCE_O_WRONLY | SCE_O_CREAT | (*mode == 'a' ? SCE_O_APPEND : SCE_O_TRUNC), 0666);
    if (file < 0) return;
    sceIoClose(file);
    snprintf(log_path, sizeof log_path, "%s", path);
    FILE *const out[2] = {stdout, stderr};
    for (int i = 0; i < 2; i++) { fflush(out[i]); setvbuf(out[i], NULL, _IONBF, 0); out[i]->_write = log_take; out[i]->_flags |= __SWR; }
    const SceUID thread = sceKernelCreateThread("log", log_thread, 191, 16 * 1024, 0, 0, NULL);
    if (thread >= 0) sceKernelStartThread(thread, 0, NULL);
}
