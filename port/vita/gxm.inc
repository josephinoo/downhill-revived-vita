/* The GPU through sceGxm itself, for gxm_render.c: its start, memory, scenes, the wait for what it has drawn, draws and the
   screen. Everything here belongs to the render thread. A draw is asked for with the state in want; what the scene has already is not
   set again, and a draw that goes on where the last one stopped, with nothing changed, becomes a part of it. */
#include "gpu_memory.inc"

enum { SCREENS = 3, TARGETS = 16, FENCES = 64 };
enum { IN_CDRAM, IN_RAM, IN_PHYCONT };   /* the pools */
/* The programs' uniforms are kept here as their buffer has them, a place in words each (-1: none). */
enum { VERTEX_WORDS = 640, FRAGMENT_WORDS = 16, BLENDS = 24 };
struct Shader {
    SceGxmShaderPatcherId fragment_id;
    const SceGxmProgram *vertex_gxp;
    SceGxmVertexProgram *vertex;
    struct { uint32_t key; SceGxmFragmentProgram *made; } blends[BLENDS];   /* one a blend and colour mask, made at its first use */
    uint32_t blend_count, vertex_bytes, fragment_bytes, stride;
    int wide;                         /* 32-bit indices */
    int v_new, f_new;                 /* v or f is not what the scene has */
    int wvp, box, texmat, place, fog, by, add, look, object, tint, shift, light, lamp, base, shine, bones;
    int cut, test, fog_colour, env, texel, size;
    float v[VERTEX_WORDS], f[FRAGMENT_WORDS];
    const GsMeshSkin *last_skin;
};
typedef struct Surface {
    Block *memory;
    SceGxmColorSurface colour;
    SceGxmTexture tex;
    uint32_t w, h, scale, depth, stride;
    int stored;                       /* a Z surface that a scene has written */
} Surface;

static SceGxmContext *gxm;
static SceGxmShaderPatcher *patcher;
static struct { Surface surface; SceGxmSyncObject *sync; } screens[SCREENS];
static unsigned screen_front, screen_back = 1;
static int screen_drawn;
static struct { uint32_t w, h; SceGxmRenderTarget *made; } targets[TARGETS];
static struct { const Surface *colour; Surface *z; SceGxmSyncObject *sync; int open; } scene;
static uint32_t scene_now = 1;        /* the number of the open scene, or of the next one */
static uint32_t scene_drawn;          /* all up to this one are drawn */
static uint64_t gpu_waited;           /* us */
static struct Draw {
    struct Shader *shader;
    const SceGxmFragmentProgram *fragment;
    const void *stream;
    SceGxmTexture tex;
    uint32_t depth, writes, cull;
} want, have;                         /* have.shader NULL: the scene is new */
static SceGxmBlendInfo want_blend;
static struct { const char *first; uint32_t count; } pending;
static struct { uint32_t scenes, draws, joined, evicted, waits, refused; } gxm_counts;
volatile unsigned vita_drawing_at;    /* for host_vita.c's stall line: 1 + the command, 0x10000 to the screen, 0x20000 the swap, 0x1000000 in a scene's begin */

static void z_noted(const Surface *z);              /* gxm_render.c */
static int textures_evict(uint32_t bytes);          /* gxm_render.c */

static int gxm_said(const char *what, int said)
{
    static unsigned told;
    if (said < 0) gxm_counts.refused++;
    if (said < 0 && told++ < 30) say("vita gxm: %s: %x", what, (unsigned)said);
    return said;
}

/* ---- scenes, and what the GPU has done ---- */

static void draw_flush(void)
{
    if (!pending.count) return;
    gxm_said("draw", sceGxmDraw(gxm, SCE_GXM_PRIMITIVE_TRIANGLES, have.shader->wide ? SCE_GXM_INDEX_FORMAT_U32 : SCE_GXM_INDEX_FORMAT_U16, pending.first, pending.count));
    gxm_counts.draws++;
    pending.count = 0;
}
static void scene_end(void)
{
    if (!scene.open) return;
    draw_flush();
    /* a word a scene, in turn: sceGxmNotificationWait waits for the very value, which a later scene would replace in a single word */
    const SceGxmNotification drawn = {sceGxmGetNotificationRegion() + scene_now % FENCES, scene_now};
    gxm_said("scene's end", sceGxmEndScene(gxm, NULL, &drawn));
    scene.open = 0;
    scene_now++;
}
static uint32_t gpu_drawn(void)
{
    const volatile unsigned *const said = sceGxmGetNotificationRegion();
    while (scene_drawn + 1 != scene_now && (int32_t)(said[(scene_drawn + 1) % FENCES] - (scene_drawn + 1)) >= 0) scene_drawn++;
    return scene_drawn;
}
/* Until the GPU has drawn scene number. */
static void gpu_wait(uint32_t number)
{
    if ((int32_t)(gpu_drawn() - number) >= 0) return;
    if (number == scene_now) scene_end();
    if ((int32_t)(number - scene_now) >= 0) number = scene_now - 1;
    const uint64_t began = now_us();
    while ((int32_t)(gpu_drawn() - number) < 0) {
        const uint32_t next = scene_drawn + 1;
        const SceGxmNotification drawn = {sceGxmGetNotificationRegion() + next % FENCES, next};
        if (gxm_said("wait", sceGxmNotificationWait(&drawn)) < 0) sceKernelDelayThread(500);
    }
    gpu_waited += now_us() - began;
    gxm_counts.waits++;
}
static SceGxmRenderTarget *target_of(uint32_t w, uint32_t h)
{
    unsigned i = 0;
    while (i < TARGETS && targets[i].made && (targets[i].w != w || targets[i].h != h)) i++;
    if (i == TARGETS) {   /* a surface only grows: the sizes are few */
        gpu_wait(scene_now - 1);
        sceGxmDestroyRenderTarget(targets[i = 0].made);
        targets[0].made = NULL;
    }
    if (!targets[i].made) {
        const SceGxmRenderTargetParams how = {.width = w, .height = h, .scenesPerFrame = 4, .multisampleMode = SCE_GXM_MULTISAMPLE_NONE, .driverMemBlock = -1};
        unsigned bytes = 0;
        sceGxmGetRenderTargetMemSize(&how, &bytes);
        const int said = sceGxmCreateRenderTarget(&how, &targets[i].made);
        say("vita gxm: target of %ux%u: %x, %u KiB", (unsigned)w, (unsigned)h, (unsigned)said, bytes >> 10);
        if (said < 0) { targets[i].made = NULL; return NULL; }
        targets[i].w = w; targets[i].h = h;
    }
    return targets[i].made;
}
/* What is drawn from here on goes to colour, with z's depth (NULL: none is kept). The scene begins with the first draw. */
static void scene_aim(const Surface *colour, Surface *z, SceGxmSyncObject *sync)
{
    if (scene.colour == colour && scene.z == z) return;
    scene_end();
    scene.colour = colour; scene.z = z; scene.sync = sync;
}
static Block *gpu_take(int written_by_cpu, uint32_t size);
static int z_init(SceGxmDepthStencilSurface *out, const Surface *z)
{
    /* tiled as the GPU has it, and far away (0: this game's Z grows towards the viewer) where nothing was stored */
    const int said = sceGxmDepthStencilSurfaceInit(out, SCE_GXM_DEPTH_STENCIL_FORMAT_DF32, SCE_GXM_DEPTH_STENCIL_SURFACE_TILED, z->stride, z->memory->at, NULL);
    sceGxmDepthStencilSurfaceSetBackgroundDepth(out, 0.0f);
    return said;
}
static int scene_open(void)
{
    static Surface no_z;   /* for scenes without: the GPU puts it there when a scene has more triangles than it can keep */
    if (scene.open) return 1;
    const Surface *const c = scene.colour;
    Surface *const z = scene.z ? scene.z : &no_z;
    if (!c) return 0;
    if (z == &no_z && (no_z.w < c->w || no_z.h < c->h)) {
        block_later(no_z.memory, scene_now);
        no_z.w = no_z.w > c->w ? no_z.w : c->w; no_z.h = no_z.h > c->h ? no_z.h : c->h;
        no_z.stride = (no_z.w + 31) & ~31u;
        if (!(no_z.memory = gpu_take(0, no_z.stride * ((no_z.h + 31) & ~31u) * 4))) { no_z.w = no_z.h = 0; return 0; }
    }
    /* The GPU keeps Z in its tiles: a target drawn to again (after a rider's shadow) has it only when its scene loads what the last one
       stored. DHD_VITA_ZLOAD: 0 never loads, 2 waits for the GPU before it does */
    static int load = -1;
    if (load < 0) { const char *v = getenv("DHD_VITA_ZLOAD"); load = v ? atoi(v) : 1; }
    const int again = z != &no_z && z->stored && load;
    SceGxmDepthStencilSurface depth;
    gxm_said("Z surface", z_init(&depth, z));
    sceGxmDepthStencilSurfaceSetForceLoadMode(&depth, again ? SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_ENABLED : SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_DISABLED);
    sceGxmDepthStencilSurfaceSetForceStoreMode(&depth, z != &no_z ? SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED : SCE_GXM_DEPTH_STENCIL_FORCE_STORE_DISABLED);
    if (again && load == 2) sceGxmFinish(gxm);
    SceGxmRenderTarget *const target = target_of(c->w, c->h);
    if (!target) return 0;
    const unsigned was = vita_drawing_at;
    vita_drawing_at = was | 0x1000000;
    const int said = gxm_said("scene", sceGxmBeginScene(gxm, 0, target, NULL, NULL, scene.sync, &c->colour, &depth));
    vita_drawing_at = was;
    if (said < 0) return 0;
    if (z != &no_z) { z->stored = 1; z_noted(z); }
    scene.open = 1;
    gxm_counts.scenes++;
    memset(&have, 0, sizeof have);
    /* a target's row 0 is its texture's, and the picture's upper one on the screen: gxm_render.c's project() */
    const float x = c->w * 0.5f, y = c->h * 0.5f;
    sceGxmSetViewport(gxm, x, x, y, y, 0.5f, 0.5f);
    return 1;
}

/* ---- memory ---- */

/* size bytes the GPU reads or draws to, in its own memory while there is some; what the CPU writes every picture in the main one.
   When all is full: what the GPU is done with, then the textures not used for longest, then what it is drawing now. */
static Block *gpu_take(int written_by_cpu, uint32_t size)
{
    static const uint8_t order[2][POOLS] = {{IN_CDRAM, IN_PHYCONT, IN_RAM}, {IN_RAM, IN_PHYCONT, IN_CDRAM}};
    for (int turn = 0; turn < 4; turn++) {
        for (int i = 0; i < POOLS; i++) {
            Block *const b = block_take(order[written_by_cpu][i], size);
            if (b) return b;
        }
        if (turn == 1) textures_evict(size);
        if (turn == 2) gpu_wait(scene_now);
        blocks_due(gpu_drawn());
    }
    dhdr_memory_report("the GPU's memory", size);
    return NULL;
}
static unsigned gpu_mib(int used)
{
    uint32_t bytes = 0;
    for (int i = 0; i < POOLS; i++) bytes += used ? pools[i].used : pools[i].size;
    return bytes >> 20;
}
/* A memory block of the system's, as the GPU sees it. usse: 1 for vertex programs' code, 2 for fragment programs'; its offset in *at. */
static void *system_block(const char *name, unsigned type, uint32_t size, int usse, unsigned *at)
{
    void *base = NULL;
    const SceUID id = sceKernelAllocMemBlock(name, type, size, NULL);
    if (id < 0 || sceKernelGetMemBlockBase(id, &base) < 0) { say("vita gxm: %s: no %u KiB: %x", name, (unsigned)(size >> 10), (unsigned)id); return NULL; }
    const int said = usse == 1 ? sceGxmMapVertexUsseMemory(base, size, at) : usse == 2 ? sceGxmMapFragmentUsseMemory(base, size, at)
        : sceGxmMapMemory(base, size, SCE_GXM_MEMORY_ATTRIB_RW);
    if (said < 0) { say("vita gxm: %s not mapped: %x", name, (unsigned)said); sceKernelFreeMemBlock(id); return NULL; }
    return base;
}
static void memory_say(const char *when)
{
    extern char vita_page_costs[];
    if (*vita_page_costs) { say("vita memory%s", vita_page_costs); *vita_page_costs = 0; }
    SceKernelFreeMemorySizeInfo m = {.size = sizeof m};
    sceKernelGetFreeMemorySize(&m);
    say("vita gxm: %s: free user %d KiB, CDRAM %d KiB, phycont %d KiB; pools %u %u %u KiB", when, m.size_user >> 10, m.size_cdram >> 10, m.size_phycont >> 10,
        (unsigned)(pools[IN_RAM].size >> 10), (unsigned)(pools[IN_CDRAM].size >> 10), (unsigned)(pools[IN_PHYCONT].size >> 10));
}

/* ---- the screen ---- */

/* With DHD_FPS=30 a picture stays for two of the screen's 60 refreshes a second. One that comes sooner waits for that here, so a slow one is not
   followed by one that flashes past; unless the next is there already: then the wait would only make the pad's answer later. */
static unsigned screens_waiting;    /* given to the queue and not on the screen yet */
static unsigned screen_kept[4];     /* pictures that stayed for 1, 2, 3 and more refreshes; for the log */
static void screen_show(const void *data)   /* on sceGxm's own thread, when the GPU has drawn it */
{
    static int since;   /* the refresh the last one came with */
    static int thirty = -1;
    if (thirty < 0) { const char *v = getenv("DHD_FPS"); thirty = v && atoi(v) == 30; }
    const int even = thirty && sceDisplayGetVcount() - since < 1 && __atomic_load_n(&screens_waiting, __ATOMIC_RELAXED) < 2;
    if (even) sceDisplayWaitVblankStart();
    const SceDisplayFrameBuf f = {.size = sizeof f, .base = *(void *const *)data, .pitch = SCREEN_W, .pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8,
                                  .width = SCREEN_W, .height = SCREEN_H};
    sceDisplaySetFrameBuf(&f, SCE_DISPLAY_SETBUF_NEXTFRAME);
    sceDisplayWaitVblankStart();
    const int now = sceDisplayGetVcount(), kept = now - since;
    since = now;
    __atomic_add_fetch(&screen_kept[kept < 1 ? 0 : kept > 4 ? 3 : kept - 1], 1, __ATOMIC_RELAXED);
    __atomic_sub_fetch(&screens_waiting, 1, __ATOMIC_RELAXED);
}
static void screen_aim(void)
{
    scene_aim(&screens[screen_back].surface, NULL, screens[screen_back].sync);
    screen_drawn = 1;
}
static int screen_quiet;   /* drawn but not shown: the pictures on the way to DHD_VITA_HOLD's (the emulator's window waits for the Mac's) */
static void screen_swap(void)
{
    if (!screen_drawn) return;
    scene_end();
    scene.colour = NULL;
    sceGxmPadHeartbeat(&screens[screen_back].surface.colour, screens[screen_back].sync);
    void *const base = screens[screen_back].surface.memory->at;
    if (!screen_quiet) __atomic_add_fetch(&screens_waiting, 1, __ATOMIC_RELAXED);
    if (!screen_quiet) gxm_said("swap", sceGxmDisplayQueueAddEntry(screens[screen_front].sync, screens[screen_back].sync, &base));
    screen_front = screen_back;
    screen_back = (screen_back + 1) % SCREENS;
    screen_drawn = 0;
}

/* A surface's memory and what the GPU knows it by. A colour one has rows of a multiple of 8 pixels, so that it is a texture too. */
static int surface_make(Surface *s, uint32_t w, uint32_t h, uint32_t scale, uint32_t depth)
{
    if (scene.colour == s || scene.z == s) { scene_end(); scene.colour = NULL; }
    *s = (Surface){.w = (w + 7) & ~7u, .h = h, .scale = scale, .depth = depth};
    s->stride = depth ? (s->w + 31) & ~31u : s->w;
    if (!(s->memory = gpu_take(0, s->stride * (depth ? (h + 31) & ~31u : h) * 4))) return 0;
    if (depth) return 1;
    gxm_said("surface", sceGxmColorSurfaceInit(&s->colour, SCE_GXM_COLOR_FORMAT_A8B8G8R8, SCE_GXM_COLOR_SURFACE_LINEAR, SCE_GXM_COLOR_SURFACE_SCALE_NONE,
                                               SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, s->w, h, s->stride, s->memory->at));
    gxm_said("surface's texture", sceGxmTextureInitLinear(&s->tex, s->memory->at, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR, s->w, h, 1));
    return 1;
}

/* ---- start ---- */

static void *patcher_take(void *unused, unsigned size) { (void)unused; return malloc(size); }
static void patcher_give(void *unused, void *memory) { (void)unused; free(memory); }

/* spare: bytes of the main memory left for the rest of the game (threads, sound, the render targets). */
static void gxm_start(uint32_t parameter_bytes, uint32_t spare)
{
    enum { VERTEX_USSE = 128 << 10, FRAGMENT_USSE = 256 << 10, PATCHER = 256 << 10, MAIN = SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE };
    const SceGxmInitializeParams first = {.displayQueueMaxPendingCount = SCREENS - 1, .displayQueueCallback = screen_show,
                                          .displayQueueCallbackDataSize = sizeof(void *), .parameterBufferSize = parameter_bytes};
    memory_say("before");
    if (gxm_said("sceGxmInitialize", sceGxmInitialize(&first)) < 0) abort();
    unsigned usse = 0, vertex_usse = 0, fragment_usse = 0;
    static uint8_t host[SCE_GXM_MINIMUM_CONTEXT_HOST_MEM_SIZE] __attribute__((aligned(16)));
    SceGxmContextParams c = {.hostMem = host, .hostMemSize = sizeof host, .vdmRingBufferMemSize = SCE_GXM_DEFAULT_VDM_RING_BUFFER_SIZE,
                             .vertexRingBufferMemSize = SCE_GXM_DEFAULT_VERTEX_RING_BUFFER_SIZE, .fragmentRingBufferMemSize = SCE_GXM_DEFAULT_FRAGMENT_RING_BUFFER_SIZE,
                             .fragmentUsseRingBufferMemSize = SCE_GXM_DEFAULT_FRAGMENT_USSE_RING_BUFFER_SIZE};
    c.vdmRingBufferMem = system_block("vdm", MAIN, c.vdmRingBufferMemSize, 0, NULL);
    c.vertexRingBufferMem = system_block("vertex", MAIN, c.vertexRingBufferMemSize, 0, NULL);
    c.fragmentRingBufferMem = system_block("fragment", MAIN, c.fragmentRingBufferMemSize, 0, NULL);
    c.fragmentUsseRingBufferMem = system_block("fragment usse", MAIN, c.fragmentUsseRingBufferMemSize, 2, &usse);
    c.fragmentUsseRingBufferOffset = usse;
    if (gxm_said("sceGxmCreateContext", sceGxmCreateContext(&c, &gxm)) < 0) abort();
    SceGxmShaderPatcherParams p = {.hostAllocCallback = patcher_take, .hostFreeCallback = patcher_give, .bufferMemSize = PATCHER,
                                   .vertexUsseMemSize = VERTEX_USSE, .fragmentUsseMemSize = FRAGMENT_USSE};
    p.bufferMem = system_block("patcher", MAIN, PATCHER, 0, NULL);
    p.vertexUsseMem = system_block("patcher vertex", MAIN, VERTEX_USSE, 1, &vertex_usse);
    p.fragmentUsseMem = system_block("patcher fragment", MAIN, FRAGMENT_USSE, 2, &fragment_usse);
    p.vertexUsseOffset = vertex_usse; p.fragmentUsseOffset = fragment_usse;
    if (gxm_said("sceGxmShaderPatcherCreate", sceGxmShaderPatcherCreate(&p, &patcher)) < 0) abort();

    /* all of the GPU's memory at once; less of it when the system has it in pieces */
    SceKernelFreeMemorySizeInfo m = {.size = sizeof m};
    sceKernelGetFreeMemorySize(&m);
    const struct { const char *name; unsigned type; int bytes, step; } from[POOLS] = {
        [IN_CDRAM] = {"cdram", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, m.size_cdram, 256 << 10},
        [IN_RAM] = {"ram", MAIN, m.size_user - (int)spare, 4 << 10},
        [IN_PHYCONT] = {"phycont", SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW, m.size_phycont, 1 << 20}};
    for (unsigned i = 0; i < POOLS; i++)
        for (int bytes = from[i].bytes / from[i].step * from[i].step; bytes >= 1 << 20; bytes = bytes / 4 * 3 / from[i].step * from[i].step) {
            void *const base = system_block(from[i].name, from[i].type, bytes, 0, NULL);
            if (base && pool_add(i, base, bytes)) break;
        }
    memory_say("after");
    for (unsigned i = 0; i < SCREENS; i++) {
        if (!surface_make(&screens[i].surface, SCREEN_W, SCREEN_H, 1, 0) || gxm_said("sync", sceGxmSyncObjectCreate(&screens[i].sync)) < 0) abort();
        memset(screens[i].surface.memory->at, 0, SCREEN_W * SCREEN_H * 4);
    }
}

/* ---- programs ---- */

typedef struct { const char *name; uint8_t format, count, offset; } Attribute;
static const SceGxmProgram *gxp(const char *path, SceGxmShaderPatcherId *id)
{
    FILE *f = fopen(path, "rb");
    long size = f && !fseek(f, 0, SEEK_END) ? ftell(f) : 0;
    void *data = size > 0 ? memalign(16, size) : NULL;   /* the patcher keeps using it */
    const int whole = data && !fseek(f, 0, SEEK_SET) && fread(data, 1, size, f) == (size_t)size;
    if (f) fclose(f);
    const int said = whole ? sceGxmShaderPatcherRegisterProgram(patcher, data, id) : -1;
    if (said < 0) { say("vita gxm: no shader %s: %x", path, (unsigned)said); abort(); }
    return data;
}
static void shader_make(struct Shader *s, const char *vertex, const char *fragment, const Attribute *attributes, uint32_t stride, int wide)
{
    SceGxmShaderPatcherId vertex_id;
    const SceGxmProgram *v = gxp(vertex, &vertex_id), *f = gxp(fragment, &s->fragment_id);
    s->vertex_gxp = v;
    SceGxmVertexAttribute from[6];
    unsigned n = 0;
    for (; attributes[n].name; n++) {
        const SceGxmProgramParameter *p = sceGxmProgramFindParameterByName(v, attributes[n].name);
        if (!p) { say("vita gxm: %s has no %s", vertex, attributes[n].name); abort(); }
        from[n] = (SceGxmVertexAttribute){0, attributes[n].offset, attributes[n].format, attributes[n].count, sceGxmProgramParameterGetResourceIndex(p)};
    }
    const SceGxmVertexStream stream = {stride, wide ? SCE_GXM_INDEX_SOURCE_INDEX_32BIT : SCE_GXM_INDEX_SOURCE_INDEX_16BIT};
    const int said = sceGxmShaderPatcherCreateVertexProgram(patcher, vertex_id, from, n, &stream, 1, &s->vertex);
    s->vertex_bytes = sceGxmProgramGetDefaultUniformBufferSize(v); s->fragment_bytes = sceGxmProgramGetDefaultUniformBufferSize(f);
    if (said < 0 || s->vertex_bytes > sizeof s->v || s->fragment_bytes > sizeof s->f) {
        say("vita gxm: %s: %x, uniforms of %u and %u bytes", vertex, (unsigned)said, (unsigned)s->vertex_bytes, (unsigned)s->fragment_bytes);
        abort();
    }
    s->stride = stride; s->wide = wide;
#define AT(of, field, called) do { const SceGxmProgramParameter *p = sceGxmProgramFindParameterByName(of, called); s->field = p ? (int)sceGxmProgramParameterGetResourceIndex(p) : -1; } while (0)
    AT(v, wvp, "wvp"); AT(v, box, "box"); AT(v, texmat, "texmat"); AT(v, place, "place"); AT(v, fog, "fog"); AT(v, by, "by"); AT(v, add, "add"); AT(v, look, "look");
    AT(v, object, "object"); AT(v, tint, "tint"); AT(v, shift, "shift"); AT(v, light, "light"); AT(v, lamp, "lamp"); AT(v, base, "base"); AT(v, shine, "shine"); AT(v, bones, "bones");
    AT(f, cut, "alphaCut"); AT(f, test, "alphaOp"); AT(f, fog_colour, "fogColor"); AT(f, env, "texEnv"); AT(f, texel, "texel"); AT(f, size, "size");
#undef AT
}
/* n words of a uniform, at -1 for one the program does not have. */
static void put_words(float *in, int *changed, int at, const float *from, unsigned n)
{
    if (at < 0) return;
    const uint32_t *a = (const uint32_t *)(in + at), *b = (const uint32_t *)from;
    uint32_t other = 0;
    for (unsigned i = 0; i < n; i++) other |= a[i] ^ b[i];
    if (other) { memcpy(in + at, from, n * 4); *changed = 1; }
}
#define PUT_V(s, field, from, n) put_words((s)->v, &(s)->v_new, (s)->field, (from), (n))
#define PUT_F(s, field, from, n) put_words((s)->f, &(s)->f_new, (s)->field, (from), (n))

/* ---- draws ---- */

static void set_depth(int on, SceGxmDepthFunc func, int write)
{
    want.depth = on ? func : SCE_GXM_DEPTH_FUNC_ALWAYS;
    want.writes = on && write ? SCE_GXM_DEPTH_WRITE_ENABLED : SCE_GXM_DEPTH_WRITE_DISABLED;
}
/* mask: red, green, blue, alpha from bit 0. */
static void set_blend(int on, SceGxmBlendFunc op, SceGxmBlendFactor src, SceGxmBlendFactor dst, unsigned mask)
{
    want_blend = (SceGxmBlendInfo){.colorMask = (mask & 7) << 1 | (mask >> 3 & 1)};   /* A R G B from bit 0 */
    if (!on) return;
    want_blend.colorFunc = op; want_blend.alphaFunc = SCE_GXM_BLEND_FUNC_ADD;
    want_blend.colorSrc = src; want_blend.colorDst = dst;
    want_blend.alphaSrc = SCE_GXM_BLEND_FACTOR_ONE; want_blend.alphaDst = SCE_GXM_BLEND_FACTOR_ZERO;
}
/* s's fragment program for the blend and the colour mask that set_blend left. */
static const SceGxmFragmentProgram *blended(struct Shader *s)
{
    uint32_t key;
    memcpy(&key, &want_blend, 4);
    for (uint32_t i = 0; i < s->blend_count; i++) if (s->blends[i].key == key) return s->blends[i].made;
    SceGxmFragmentProgram *made = NULL;
    const int plain = want_blend.colorFunc == SCE_GXM_BLEND_FUNC_NONE && want_blend.colorMask == 15;
    const int said = sceGxmShaderPatcherCreateFragmentProgram(patcher, s->fragment_id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE,
                                                              plain ? NULL : &want_blend, s->vertex_gxp, &made);
    if (said < 0 || s->blend_count == BLENDS) { static unsigned told; if (told++ < 8) say("vita gxm: blend %x: %x, %u kept", (unsigned)key, (unsigned)said, (unsigned)s->blend_count); }
    if (said < 0) return NULL;
    if (s->blend_count < BLENDS) { s->blends[s->blend_count].key = key; s->blends[s->blend_count++].made = made; }
    return made;
}
/* The uniforms' own memory, in turn: a part is written again when the GPU has drawn what it was used for. sceGxm's own
   (sceGxmReserveVertexDefaultUniformBuffer) is lost between draws: the console refused them (805b0011) and objects were missing, which
   Vita3K does not show. An address set by hand stays. */
enum { UNIFORM_PARTS = 8, UNIFORM_PART = 512 << 10 };
static void *uniforms(const float *from, uint32_t bytes)
{
    static Block *memory;
    static uint32_t at, part, used[UNIFORM_PARTS];
    if (!memory && !(memory = gpu_take(1, UNIFORM_PARTS * UNIFORM_PART))) return NULL;
    if (at + bytes > UNIFORM_PART) {
        const uint32_t next = (part + 1) % UNIFORM_PARTS;
        if (used[next] == scene_now) { gxm_said("uniforms: a scene of too many", -1); return NULL; }
        gpu_wait(used[next]);
        part = next; at = 0;
    }
    char *const to = (char *)memory->at + part * UNIFORM_PART + at;
    at += (bytes + 63) & ~63u;
    used[part] = scene_now;
    return memcpy(to, from, bytes);
}
/* count indices from first on, counted from stream, with want's texture, depth and culling. */
static void gxm_draw(struct Shader *s, const void *stream, const void *first, uint32_t count)
{
    want.shader = s; want.stream = stream; want.fragment = blended(s);
    if (!want.fragment || !count || !scene_open()) return;
    const uint32_t each = s->wide ? 4 : 2;
    if (pending.count && !s->v_new && !s->f_new && pending.first + pending.count * each == first && !memcmp(&want, &have, sizeof want)) {
        pending.count += count;
        gxm_counts.joined++;
        return;
    }
    draw_flush();
    const int all = !have.shader, fresh = have.shader != s;
    if (fresh) sceGxmSetVertexProgram(gxm, s->vertex);
    if (have.fragment != want.fragment) sceGxmSetFragmentProgram(gxm, want.fragment);
    if (all || have.depth != want.depth) sceGxmSetFrontDepthFunc(gxm, want.depth);
    if (all || have.writes != want.writes) sceGxmSetFrontDepthWriteEnable(gxm, want.writes);
    if (all || have.cull != want.cull) sceGxmSetCullMode(gxm, want.cull);
    if (fresh || memcmp(&have.tex, &want.tex, sizeof want.tex)) gxm_said("texture", sceGxmSetFragmentTexture(gxm, 0, &want.tex));
    if (fresh || have.stream != stream) sceGxmSetVertexStream(gxm, 0, stream);
    static void *vertex, *fragment;
    if (fresh || s->v_new) {
        if (!(vertex = uniforms(s->v, s->vertex_bytes))) { have.shader = NULL; return; }
        s->v_new = 0;
    }
    if (s->fragment_bytes && (fresh || s->f_new)) {
        if (!(fragment = uniforms(s->f, s->fragment_bytes))) { have.shader = NULL; return; }
        s->f_new = 0;
    }
    /* before every draw: another program of the same shader (its blend) must have them too */
    gxm_said("vertex uniforms", sceGxmSetVertexDefaultUniformBuffer(gxm, vertex));
    if (s->fragment_bytes) gxm_said("fragment uniforms", sceGxmSetFragmentDefaultUniformBuffer(gxm, fragment));
    have = want;
    pending.first = first; pending.count = count;
}
