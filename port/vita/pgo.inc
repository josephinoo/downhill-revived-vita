/* Vita GCC PGO training (DHD_VITA_PGO=generate, finding 299; design reference: vita-nfshp2's pgo.cpp):
   writes the embedded gcov counters to ux0:data/downhill/pgo.stream every 20 s as one gcov merge-stream.
   Split with port/vita/gcov_stream_split.py and rebuild with DHD_VITA_PGO=use. */
#ifdef DHD_PGO_GENERATE
#include <gcov.h>

extern const struct gcov_info *const __start_dhd_gcov_info[];
extern const struct gcov_info *const __stop_dhd_gcov_info[];

typedef struct { uint8_t *data; size_t len, cap; } PgoBuf;

static void pgo_write_bytes(const void *src, unsigned size, void *arg)
{
    PgoBuf *b = (PgoBuf *)arg;
    if (b->len + size > b->cap) {
        size_t next = b->cap ? b->cap * 2 : 65536;
        while (next < b->len + size) next *= 2;
        uint8_t *grown = (uint8_t *)realloc(b->data, next);
        if (!grown) return;
        b->data = grown; b->cap = next;
    }
    memcpy(b->data + b->len, src, size);
    b->len += size;
}

static void pgo_write_name(const char *name, void *arg) { __gcov_filename_to_gcfn(name, pgo_write_bytes, arg); }
static void *pgo_alloc(unsigned size, void *arg) { (void)arg; return malloc(size); }

static int pgo_thread(SceSize size, void *unused)
{
    (void)size; (void)unused;
    if (sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), CORE_FOURTH) < 0)
        sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), CORE_THIRD);
    PgoBuf b = {0};
    fprintf(stderr, "vita pgo: started (%d units)\n", (int)(__stop_dhd_gcov_info - __start_dhd_gcov_info));
    for (;;) {
        sceKernelDelayThread(20u * 1000u * 1000u);
        b.len = 0;
        for (const struct gcov_info *const *it = __start_dhd_gcov_info; it != __stop_dhd_gcov_info; ++it)
            __gcov_info_to_gcda(*it, pgo_write_name, pgo_write_bytes, pgo_alloc, &b);
        if (!b.len) continue;
        SceUID f = sceIoOpen(DATA "/pgo.stream.tmp", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
        if (f < 0) continue;
        int written = sceIoWrite(f, b.data, b.len);
        sceIoClose(f);
        if (written == (int)b.len) {
            sceIoRemove(DATA "/pgo.stream");
            sceIoRename(DATA "/pgo.stream.tmp", DATA "/pgo.stream");
            fprintf(stderr, "vita pgo: saved %u bytes\n", (unsigned)b.len);
        }
    }
    return 0;
}

static void pgo_start(void)
{
    static int started;
    if (started) return;
    started = 1;
    SceUID id = sceKernelCreateThread("pgo", pgo_thread, 0x10000100, 128 * 1024, 0, 0, NULL);
    if (id >= 0) sceKernelStartThread(id, 0, NULL);
}
#else
static void pgo_start(void) {}
#endif
