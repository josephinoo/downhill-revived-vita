/* The training version (DHD_VITA_PGO=generate, finding 299): every 10 s the counters clang put in the core's ARM code
   and the VU programs go to ux0:data/downhill/pgo.counts. port/vita/pgo_profile.py makes the profile of them. */
#ifdef DHD_PGO_GENERATE
extern char __start___llvm_prf_cnts[], __stop___llvm_prf_cnts[];
/* what compiler-rt's runtime would have: the sections are found by their names instead */
int __llvm_profile_runtime;
void __llvm_profile_register_function(void *data) { (void)data; }
void __llvm_profile_register_names_function(void *names, uint64_t size) { (void)names; (void)size; }

static int pgo_thread(SceSize size, void *unused)
{
    (void)size; (void)unused;
    const int bytes = __stop___llvm_prf_cnts - __start___llvm_prf_cnts;
    for (;;) {
        sceKernelDelayThread(10u * 1000u * 1000u);
        SceUID f = sceIoOpen(DATA "/pgo.tmp", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
        if (f < 0) continue;
        const int written = sceIoWrite(f, __start___llvm_prf_cnts, bytes);
        sceIoClose(f);
        if (written != bytes) continue;
        sceIoRemove(DATA "/pgo.counts");
        sceIoRename(DATA "/pgo.tmp", DATA "/pgo.counts");
        fprintf(stderr, "vita pgo: saved %d bytes\n", bytes);
    }
    return 0;
}

static void pgo_start(void)
{
    static int started;
    if (started) return;
    started = 1;
    SceUID id = sceKernelCreateThread("pgo", pgo_thread, 0x10000100, 32 * 1024, 0, 0, NULL);
    if (id >= 0) sceKernelStartThread(id, 0, NULL);
}
#else
static void pgo_start(void) {}
#endif
