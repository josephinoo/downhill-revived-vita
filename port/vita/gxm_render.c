/* The native renderer's GPU half (dhd_render.h, dhd_render_ext.h) on sceGxm (finding 299; the GPU itself: gxm.inc): what
   port/render/src/native does with wgpu, which the Vita does not have. The programs (shaders/README.md) do texel
   times vertex colour, then an alpha test; the rest of the GS's pixel is made from its blending, from copies of a
   texture (region wrap, opaque alpha) and from further passes (alpha channel).
   Only the native render thread draws; textures are created anywhere and go to the GPU's memory when first drawn.
   shortcut: no GS floor() steps, colour conversions, Z reads or alpha uploads (counted in the log); they need shaders of their own. */
#include <png.h>
#include <arm_neon.h>
#include <malloc.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/display.h>
#include <psp2/gxm.h>
#include <vitashark.h>
#include "dhd_render.h"
#include "dhd_render_ext.h"
#include "../gs/gs_mesh.h"
#include "../include/guest.h"
#include "mipmaps.inc"

enum { SCREEN_W = 960, SCREEN_H = 544, SURFACES = 48 };
enum { F_TEXTURED = 1, F_TCC = 2, F_FOG = 16, F_LINEAR = 32, F_ATEST = 64, F_FAILING = 128, F_TEXA = 256,
       F_PREMULTIPLIED = 512, F_MESH = 4096, F_TWO_SIDED = 8192, F_AS_COLOUR = 16384, F_STATIC = 32768 };
enum { D3D_ZERO = 1, D3D_ONE = 2, D3D_SA = 5, D3D_ISA = 6, D3D_DA = 7, D3D_IDA = 8, D3D_DC = 9, D3D_F = 14, D3D_IF = 15 };
enum { LOOK_PLAIN, LOOK_OPAQUE, LOOK_ALPHA };   /* a copy's alpha: as it is, 255, or alpha as the colour too */

/* ---- the log ---- */

static void say(const char *format, ...)
{
    char line[480];
    va_list args;
    va_start(args, format);
    int n = vsnprintf(line, sizeof line, format, args);
    va_end(args);
    if (n > 0) dhd_host_log(line, n < (int)sizeof line ? (size_t)n : sizeof line - 1);
}

static uint64_t now_us(void) { return sceKernelGetProcessTimeWide(); }

#include "gxm.inc"

/* A copy of (a part of) a texture as the GPU has it. Its memory goes to others when it is not drawn for long and there is none left
   (textures_evict); it is made again from the texture's pixels at the next draw. */
typedef struct View {
    struct View *next;                      /* the texture's next one, or the next released one */
    struct View *older, *newer;             /* by when they were drawn, the render thread's */
    Block *memory;                          /* NULL: not there now */
    SceGxmTexture tex;
    uint32_t x, y, w, h, picture;           /* picture: the last that drew it */
    uint8_t look, wrap_u, wrap_v, linear;   /* wrap_*: 0 repeat, 1 clamp */
    uint8_t mips;                           /* asked for: 1; as made: 1 + its smaller levels (mipmaps.inc) */
} View;
/* A picture of at most 256 colours keeps a byte a pixel after its palette (nearly all of the game's), another its pixels. */
struct DhdrTexture { int references, indexed; unsigned levels;   /* its smaller ones that follow (make_textures.py's) */ uint32_t w, h; View *views; uint32_t pixels[]; };
typedef struct Picture { Block *memory; SceGxmTexture tex; } Picture;   /* pixels as they come, drawn as they are */
struct DhdrNative { Surface surface[SURFACES]; int display; uint32_t shown[12]; Picture movie; };
struct DhdrSurface { int unused; };
typedef struct Corner { float x, y, z, w, u, v, f, r, g, b, a; } Corner;

/* What the GPU works out (shaders/mesh_*.cg; skin_v.cg for a posed or lit object; mesh_opaque_f.cg without discard so SGX543 keeps
   TBDR HSR; flat_*.cg for what is no mesh), and rectangles of a picture (scene_*.cg; smooth_f.cg: the race's on the screen,
   DHD_VITA_SMOOTH=0: not). */
static struct Shader mesh, mesh_opaque, mesh_hd, skin, skin_opaque, skin_hd, flat, plain, smooth;
/* The scene's textures sharper from near (mesh_hd_f.cg): the GPU's time alone, none of the CPU's. DHD_VITA_HD: 0 (unless said) never, each try
   made the console's GPU late; 1 always; 2 while there is time (hd_for_load). */
static int hd_on, hd_asked;
static float hd_size[3];       /* the texture's of the draw at hand, and its grain; 0: not for this one */
static int smooth_on;
static Picture white;
static Surface spare;
static int emulated = 1;       /* until test_read says otherwise: Vita3K, which shows the CPU nothing of what its GPU drew */
static float projection[16];   /* the target's, as project left it */
static uint32_t picture_now;
static struct { uint32_t draws, conversions, zreads, alpha, meshes, bound_self, highlight, no_room, sent, sent_kb; } counts;

static void forget_skins(void) { skin.last_skin = skin_opaque.last_skin = skin_hd.last_skin = NULL; }

/* ---- where a picture's time goes: a line every 3 s, each thread's busy ms a picture ---- */

extern void graphics_wait_seconds(double out[3]);
extern void vita_clocks(int out[4]);   /* host_vita.c */
static uint64_t spent[3];   /* us drawing, presenting, waiting for the GPU or the screen */
/* What holds the frame rate back, in the words a reader looks for, and each core's load. t: ms a picture whole, of
   the game, vu, gs and drawing threads, and of waiting for the display. */
static void limit(const double t[6], double sound, const double load[4], unsigned gpu_free, unsigned heap)
{
    static const char *const names[] = {"", "game", "vu", "gs", "drawing"};
    const char *asked = getenv("DHD_FPS");
    const int fps = asked && atoi(asked) >= 30 ? atoi(asked) : 60;
    const double budget = 1e3 / fps;
    int most = 1;
    for (int i = 2; i < 5; i++) if (t[i] > t[most]) most = i;
    char why[160];
    if (t[0] <= budget * 1.05) snprintf(why, sizeof why, "[not bound: %d fps reached]", fps);
    else if (gpu_free < 2) snprintf(why, sizeof why, "[VMEM-bound: %u MiB of graphics memory left]", gpu_free);
    else if (heap > 150) snprintf(why, sizeof why, "[RAM-bound: %u of the heap's 160 MiB used]", heap);
    else if (t[5] > t[0] / 4) snprintf(why, sizeof why, "[GPU-bound: %.1f ms waiting for it]", t[5]);
    else if (t[most] > t[0] * 0.85) snprintf(why, sizeof why, "[CPU-bound: the %s thread takes %.1f ms, %d fps gives it %.1f]", names[most], t[most], fps, budget);
    else snprintf(why, sizeof why, "[CPU-bound: threads wait for each other, the %s one longest at %.1f ms]", names[most], t[most]);
    char cores[80] = "not known";
    if (load[0] >= 0) snprintf(cores, sizeof cores, "%.0f %.0f %.0f %.0f %%", load[0], load[1], load[2], load[3]);
    say("vita limit: %s; cores busy %s; sound %.1f ms a picture", why, cores, sound);
}

uint32_t vita_handoff_us;   /* us the gs thread waited for this one to take a picture (native_core.inc) */
/* Eight pictures a look: over 30 fps' time, and at most of them the GPU still at the picture before (gpu_late), means the GPU is what is
   late; a late CPU gains nothing here. Then the textures are as they were for ten seconds, and twice as long each time it happens again. */
static unsigned hd_taken;      /* times */
static unsigned gpu_late;      /* pictures given to the screen before the one before them was drawn */
static void hd_for_load(void)
{
    enum { LOOK = 8 };
    static unsigned at, rest, next = 300, late;
    static uint64_t since;
    if (hd_asked != 2) { hd_on = hd_asked; return; }
    if (++at < LOOK) return;
    const uint64_t now = now_us();
    const double whole = (now - since) / 1e3 / LOOK;
    if (rest) rest = rest > LOOK ? rest - LOOK : 0;
    late = hd_on && since && whole > 35 && whole < 200 && gpu_late > LOOK / 2 ? late + 1 : 0;
    if (late == 2) {   /* once is a screen that comes or goes */ rest = next; next = next < 2400 ? next * 2 : next; hd_taken++; late = 0; }
    hd_on = !rest;
    since = now; gpu_late = 0; at = 0;
}

static void timing(void)
{
    static uint64_t since, before[3], last;
    static unsigned slowest, slowest_at, long_ones, rings_before;   /* of these pictures, us; which; those over 50 ms; draws that read their target */
    static double waited[3];
    static unsigned pictures;
    static int mem_stats = -1;
    hd_for_load();
    uint64_t now = now_us();
    pictures++;
    if (last && now - last > slowest) { slowest = (unsigned)(now - last); slowest_at = pictures; }
    if (last && now - last > 50000) long_ones++;
    last = now;
    extern unsigned vita_pictures_shown;
    __atomic_add_fetch(&vita_pictures_shown, 1, __ATOMIC_RELAXED);
    if (since && now - since < 3000000) return;
    if (mem_stats < 0) mem_stats = getenv("DHD_VITA_MEM_STATS") != NULL;
    double wait[3], wall = (now - since) / 1e3;
    graphics_wait_seconds(wait);
    static uint32_t handoff_before;
    const uint32_t handoff = __atomic_load_n(&vita_handoff_us, __ATOMIC_RELAXED);
    static double handed;
    handed += (uint32_t)(handoff - handoff_before) / 1e6;
    wait[2] += handed;   /* its time without that wait */
    const double handoff_ms = (uint32_t)(handoff - handoff_before) / 1e3 / pictures;
    handoff_before = handoff;
    int mhz[4];
    vita_clocks(mhz);
    /* mallinfo() walks fragmented heap lists (up to 1.5 s on long sessions). */
    const unsigned gpu_total = gpu_mib(0), gpu_used = gpu_mib(1), gpu_free = gpu_total - gpu_used;
    const unsigned heap_mb = mem_stats ? (unsigned)(mallinfo().uordblks >> 20) : 0;
    if (since)
        say("vita time: %.1f fps, ms a picture: whole %.1f (slowest %.1f, %u speed rings, the slowest the picture %u, %u over 50 ms), game %.1f, vu %.1f, gs %.1f, gxm draw %.1f, present %.1f, swap %.1f; draws %u; MiB in use: heap %u, GPU %u of %u; MHz %d %d %d %d",
            pictures * 1e3 / wall, wall / pictures, slowest / 1e3, counts.bound_self - rings_before, slowest_at, long_ones, (wall - (wait[0] - waited[0]) * 1e3) / pictures,
            (wall - (wait[1] - waited[1]) * 1e3) / pictures, (wall - (wait[2] - waited[2]) * 1e3) / pictures,
            (spent[0] - before[0]) / 1e3 / pictures, (spent[1] - before[1]) / 1e3 / pictures, (spent[2] - before[2]) / 1e3 / pictures,
            (unsigned)counts.draws, heap_mb, gpu_used, gpu_total, mhz[0], mhz[1], mhz[2], mhz[3]);
    slowest = 0; long_ones = 0;
    rings_before = counts.bound_self;
    extern uint32_t vita_sound_us, vita_sound_waited_us;
    extern int vita_idle(uint64_t us[4]);
    extern int vita_thread_cpu(uint64_t us[5], int cpu[5]);
    static uint32_t sounded, sound_waited;
    static uint64_t idled[4], ran[5];
    const uint32_t sound = __atomic_load_n(&vita_sound_us, __ATOMIC_RELAXED);
    const uint32_t sound_wait = __atomic_load_n(&vita_sound_waited_us, __ATOMIC_RELAXED);
    uint64_t idle[4] = {0}, run[5] = {0};
    int cpu[5] = {-1, -1, -1, -1, -1};
    const int known = vita_idle(idle) && memcmp(idle, idled, sizeof idle);   /* Vita3K's never move */
    const int cpu_known = vita_thread_cpu(run, cpu) && memcmp(run, ran, sizeof run);
    if (since) {
        double load[4], t[6] = {wall / pictures};
        for (int i = 0; i < 4; i++) load[i] = known ? fmax(0, 100 - (idle[i] - idled[i]) / 10.0 / wall) : -1;
        for (int i = 0; i < 3; i++) t[1 + i] = (wall - (wait[i] - waited[i]) * 1e3) / pictures;
        t[5] = (spent[2] - before[2]) / 1e3 / pictures;
        t[4] = (spent[0] - before[0]) / 1e3 / pictures;
        limit(t, (sound - sounded) / 1e3 / pictures, load, gpu_free, heap_mb);
        if (cpu_known)
            say("vita cpu: ms a picture: game %.1f (c%d), vu %.1f (c%d), gs %.1f (c%d), native %.1f (c%d), sound %.1f (c%d); the game waited %.1f for the sound, gs %.1f for native",
                (run[0] - ran[0]) / 1e3 / pictures, cpu[0], (run[1] - ran[1]) / 1e3 / pictures, cpu[1],
                (run[2] - ran[2]) / 1e3 / pictures, cpu[2], (run[3] - ran[3]) / 1e3 / pictures, cpu[3],
                (run[4] - ran[4]) / 1e3 / pictures, cpu[4], (sound_wait - sound_waited) / 1e3 / pictures, handoff_ms);
        extern uint32_t vita_reads, vita_reads_ahead, vita_reads_wrong, vita_read_us;   /* host_vita.c */
        static uint32_t read_us;
        const uint32_t us = vita_read_us;
        say("vita pieces: %u pieces read, %u of them ready ahead, %u wrong; the game waited %.1f ms for them since the last line",
            (unsigned)vita_reads, (unsigned)vita_reads_ahead, (unsigned)vita_reads_wrong, (us - read_us) / 1e3);
        read_us = us;
        extern uint32_t vita_disc_reads, vita_disc_kb, vita_disc_us, vita_disc_longest_us;
        static uint32_t disc[3];
        say("vita disc: %u reads, %u KB, %.1f ms a picture, the longest %.1f ms", (unsigned)(vita_disc_reads - disc[0]),
            (unsigned)(vita_disc_kb - disc[1]), (vita_disc_us - disc[2]) / 1e3 / pictures, vita_disc_longest_us / 1e3);
        disc[0] = vita_disc_reads; disc[1] = vita_disc_kb; disc[2] = vita_disc_us; vita_disc_longest_us = 0;
    }
    sounded = sound; sound_waited = sound_wait;
    memcpy(idled, idle, sizeof idled);
    memcpy(ran, run, sizeof ran);
    extern unsigned vita_static_counts[7];
    static unsigned sent[7];
    if (since) say("vita static: %u batches a picture sent, %u of them unseen; %u kept, emptied %u times; %u riders' passes a picture, %u pools kept, %u given up",
                   (vita_static_counts[0] - sent[0]) / pictures, (vita_static_counts[2] - sent[2]) / pictures, vita_static_counts[1], vita_static_counts[3],
                   (vita_static_counts[4] - sent[4]) / pictures, vita_static_counts[5], vita_static_counts[6]);
    memcpy(sent, vita_static_counts, sizeof sent);
    extern unsigned vita_node_counts[4];
    static unsigned node[3];
    if (since) say("vita direct: %u nodes a picture without a packet, %u batches; %u as packets after all; %u meshes that cannot",
                   (vita_node_counts[0] - node[0]) / pictures, (vita_node_counts[1] - node[1]) / pictures, (vita_node_counts[2] - node[2]) / pictures, vita_node_counts[3]);
    memcpy(node, vita_node_counts, sizeof node);
    extern unsigned vita_node_packets[12];
    static unsigned packet[12];
    unsigned went[12];
    for (int i = 0; i < 12; i++) { went[i] = (vita_node_packets[i] - packet[i]) / pictures; packet[i] = vita_node_packets[i]; }
    if (since) say("vita packets: nodes a picture that went as one: %u not kept, %u special, %u extra, %u textures, %u long, %u by 0021DE28",
                   went[0], went[1], went[5], went[6], went[8], went[10]);
    extern unsigned vita_block_counts[10];
    static unsigned blocks[10];
    if (since) say("vita blocks: %u a picture sent whole, %u of %u words; %u made after all; %u changed, %u wrong; %u words by address, %u changed there; %u words looked at in vain, %u not looked at",
                   (vita_block_counts[0] - blocks[0]) / pictures, (vita_block_counts[1] - blocks[1]) / pictures,
                   (vita_block_counts[3] - blocks[3]) / pictures, (vita_block_counts[2] - blocks[2]) / pictures, vita_block_counts[4], vita_block_counts[5],
                   (vita_block_counts[6] - blocks[6]) / pictures, vita_block_counts[7],
                   (vita_block_counts[8] - blocks[8]) / pictures, (vita_block_counts[9] - blocks[9]) / pictures);
    memcpy(blocks, vita_block_counts, sizeof blocks);
    extern unsigned vita_built[3], vita_direct_words, vita_texture_words;
    static unsigned built[5];
    static uint32_t gpu_before[5], sent_before[2];
    const uint32_t gpu[5] = {gxm_counts.scenes, gxm_counts.draws, gxm_counts.joined, gxm_counts.evicted, gxm_counts.waits};
    if (since) say("vita gxm: %u scenes a picture, %u draws, %u more joined to the one before; textures: %u sent, %u KB, since the last line, %u put out; %u waits for the GPU; HD %s, taken away %u times; %u calls refused",
                   (unsigned)((gpu[0] - gpu_before[0]) / pictures), (unsigned)((gpu[1] - gpu_before[1]) / pictures), (unsigned)((gpu[2] - gpu_before[2]) / pictures),
                   (unsigned)(counts.sent - sent_before[0]), (unsigned)(counts.sent_kb - sent_before[1]), (unsigned)(gpu[3] - gpu_before[3]), (unsigned)(gpu[4] - gpu_before[4]), hd_on ? "on" : "off", hd_taken, (unsigned)gxm_counts.refused);
    unsigned kept[4];
    for (int i = 0; i < 4; i++) kept[i] = __atomic_exchange_n(&screen_kept[i], 0, __ATOMIC_RELAXED);
    if (since) say("vita screen: pictures there for 1, 2, 3 and more refreshes: %u %u %u %u", kept[0], kept[1], kept[2], kept[3]);
    memcpy(gpu_before, gpu, sizeof gpu_before); sent_before[0] = counts.sent; sent_before[1] = counts.sent_kb;
    if (since) say("vita built: %u batches a picture by the CPU, %u vertices, %u of them lit; %u KB of textures sent again, %u KB by address", (vita_built[0] - built[0]) / pictures,
                   (vita_built[1] - built[1]) / pictures, (vita_built[2] - built[2]) / pictures, (vita_direct_words - built[3]) / pictures / 256,
                   (vita_texture_words - built[4]) / pictures / 256);
    memcpy(built, vita_built, sizeof vita_built); built[3] = vita_direct_words; built[4] = vita_texture_words;
    extern unsigned gs_known_counts[4];
    static unsigned tex_known[3];
    if (since) say("vita textures: %u KB a picture known, %u KB written, %u pages written after all; %u textures kept", (gs_known_counts[0] - tex_known[0]) / pictures,
                   (gs_known_counts[1] - tex_known[1]) / pictures, (gs_known_counts[2] - tex_known[2]) / pictures, gs_known_counts[3]);
    memcpy(tex_known, gs_known_counts, sizeof tex_known);
    extern struct { uint32_t key, runs, us; } vita_vu_programs[64];
    static uint32_t runs[64], us[64];
    char line[400];
    int n = 0;
    for (unsigned turn = 0; turn < 6; turn++) {   /* the six that cost most since the last line */
        unsigned most = 0;
        for (unsigned i = 1; i < 64; i++) if (vita_vu_programs[i].us - us[i] > vita_vu_programs[most].us - us[most]) most = i;
        const uint32_t took = vita_vu_programs[most].us - us[most], key = vita_vu_programs[most].key;
        if (!took) break;
        n += snprintf(line + n, sizeof line - n, " %s%04x%s%03x %.2f ms in %u;", key >> 17 & 1 ? "B:" : "A:", (unsigned)(key & 0xFFFF), key >> 16 & 1 ? "+" : ":", (unsigned)(key >> 18 & 0x7FF),
                      took / 1e3 / pictures, (vita_vu_programs[most].runs - runs[most]) / pictures);
        us[most] = vita_vu_programs[most].us; runs[most] = vita_vu_programs[most].runs;
    }
    for (unsigned i = 0; i < 64; i++) { us[i] = vita_vu_programs[i].us; runs[i] = vita_vu_programs[i].runs; }
    if (since && n) say("vita vu programs:%s", line);
    extern unsigned vita_nodes[2];
    static unsigned nodes[2];
    if (since) say("vita nodes: %u a picture in view, %u of them left out as tiny", (vita_nodes[0] - nodes[0]) / pictures, (vita_nodes[1] - nodes[1]) / pictures);
    memcpy(nodes, vita_nodes, sizeof nodes);
    extern unsigned vita_walk_us[2];
    static unsigned walked[2];
    if (since) say("vita walk: the scenery's ahead %.2f ms a picture, the game waited %.2f for it", (vita_walk_us[0] - walked[0]) / 1e3 / pictures, (vita_walk_us[1] - walked[1]) / 1e3 / pictures);
    memcpy(walked, vita_walk_us, sizeof walked);
    memcpy(before, spent, sizeof before);
    memcpy(waited, wait, sizeof waited);
    pictures = 0;
    since = now;
}

/* ---- start ---- */

/* DHD_VITA_COMPILE=1: shaders/scene_{v,f}.cg, put in ux0:data/downhill, to the .gxp the package carries, beside
   them. For the builder's Vita3K with a libshacccg.suprx: players' consoles never compile. */
static void compiler_says(const char *text, shark_log_level level, int line)
{
    say("vita gxm: shader compiler, line %d (%d): %s", line, (int)level, text);
}
static void compile(const char *name, shark_type kind)
{
    static char source[8192];
    char path[64];
    snprintf(path, sizeof path, "ux0:data/downhill/%s.cg", name);
    FILE *f = fopen(path, "rb");
    uint32_t size = f ? fread(source, 1, sizeof source - 1, f) : 0;
    if (f) fclose(f);
    source[size] = 0;
    shark_install_log_cb(compiler_says);
    const SceGxmProgram *made = size && shark_init(NULL) >= 0 ? shark_compile_shader_extended(source, &size, kind, SHARK_OPT_FAST, 1, 0, 1) : NULL;
    snprintf(path, sizeof path, "ux0:data/downhill/%s.gxp", name);
    f = made ? fopen(path, "wb") : NULL;
    if (f) { fwrite(made, size, 1, f); fclose(f); }
    say("vita gxm: %s: %s, %u bytes", name, f ? "compiled" : "did not compile", (unsigned)size);
    shark_clear_output();
}

static void shaders_make(void)
{
#define PART(called, type, n, vertex, field) {called, SCE_GXM_ATTRIBUTE_FORMAT_##type, n, offsetof(vertex, field)}
    static const Attribute as_is[] = {PART("position", F32, 4, DhdrVertex, x), PART("texcoord", F32, 3, DhdrVertex, t), PART("color", U8N, 4, DhdrVertex, rgba), {0}},
        posed[] = {PART("position", F32, 3, GsMeshSkinVertex, x), PART("texcoord", F32, 3, GsMeshSkinVertex, u), PART("color", U8N, 4, GsMeshSkinVertex, rgba),
                   PART("bone", U8, 4, GsMeshSkinVertex, bone), PART("weight", F32, 2, GsMeshSkinVertex, weight), PART("normal", S16, 4, GsMeshSkinVertex, normal), {0}},
        corner[] = {PART("position", F32, 4, Corner, x), PART("texcoord", F32, 3, Corner, u), PART("color", F32, 4, Corner, r), {0}};
#undef PART
    shader_make(&mesh, "app0:mesh_v.gxp", "app0:mesh_f.gxp", as_is, sizeof(DhdrVertex), 1);
    shader_make(&mesh_opaque, "app0:mesh_v.gxp", "app0:mesh_opaque_f.gxp", as_is, sizeof(DhdrVertex), 1);
    shader_make(&skin, "app0:skin_v.gxp", "app0:mesh_f.gxp", posed, sizeof(GsMeshSkinVertex), 1);
    shader_make(&skin_opaque, "app0:skin_v.gxp", "app0:mesh_opaque_f.gxp", posed, sizeof(GsMeshSkinVertex), 1);
    shader_make(&mesh_hd, "app0:mesh_v.gxp", "app0:mesh_hd_f.gxp", as_is, sizeof(DhdrVertex), 1);
    shader_make(&skin_hd, "app0:skin_v.gxp", "app0:mesh_hd_f.gxp", posed, sizeof(GsMeshSkinVertex), 1);
    const char *hd = getenv("DHD_VITA_HD");
    if (hd) hd_asked = atoi(hd);
    hd_on = hd_asked != 0;
    shader_make(&flat, "app0:flat_v.gxp", "app0:flat_f.gxp", as_is, sizeof(DhdrVertex), 1);
    static const float same[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, all = 7, black[4] = {0, 0, 0, 1};
    shader_make(&plain, "app0:scene_v.gxp", "app0:scene_f.gxp", corner, sizeof(Corner), 0);
    PUT_V(&plain, texmat, same, 16); PUT_F(&plain, test, &all, 1); PUT_F(&plain, fog_colour, black, 4);
    const char *soft = getenv("DHD_VITA_SMOOTH");
    if ((smooth_on = !soft || atoi(soft))) {
        shader_make(&smooth, "app0:scene_v.gxp", "app0:smooth_f.gxp", corner, sizeof(Corner), 0);
        PUT_V(&smooth, texmat, same, 16);
    }
}

static void project(uint32_t w, uint32_t h);
static void fill(uint32_t w, uint32_t h, float grey, float alpha);
static void surface_clear(Surface *s);
static void draw_quad(struct Shader *s, const Corner q[4]);
static int picture_put(Picture *p, const void *pixels, uint32_t w, uint32_t h);

/* The left half of a small target in white, at w 2: read a few pictures later, it says whether the GPU draws, and
   in its place. (Vita3K does not show the CPU what its GPU drew, and always fails this.) */
enum { TEST_SIZE = 64 };
static Surface test_surface;
static void test_draw(void)
{
    if (!surface_make(&test_surface, TEST_SIZE, TEST_SIZE, 1, 0)) return;
    surface_clear(&test_surface);
    const float x = TEST_SIZE / 2 * 2, y = TEST_SIZE * 2;
    const Corner q[4] = {{0, 0, 0, 2, 0, 0, 1, 1, 1, 1, 1}, {x, 0, 0, 2, 0, 0, 1, 1, 1, 1, 1}, {0, y, 0, 2, 0, 0, 1, 1, 1, 1, 1}, {x, y, 0, 2, 0, 0, 1, 1, 1, 1, 1}};
    draw_quad(&plain, q);
    scene_end();
}
static void test_read(void)
{
    if (!test_surface.memory) return;
    const volatile uint32_t *pixels = (const volatile uint32_t *)test_surface.memory->at;
    const uint32_t in = pixels[TEST_SIZE * 32 + 16], out = pixels[TEST_SIZE * 32 + 48];
    emulated = !(in == 0xFFFFFFFF && out == 0);
    say("vita gxm: self-test: inside %08x (ffffffff wanted), outside %08x (00000000 wanted): %s", (unsigned)in, (unsigned)out,
        emulated ? "an emulator" : "a console");
    block_later(test_surface.memory, scene_now);
    test_surface.memory = NULL;
}

/* On the render thread, before anything it draws. */
static void start(void)
{
    if (gxm) return;
    __asm__ volatile("vmsr fpscr, %0" :: "r"(3u << 24));   /* NEON's own mode, as the other graphics threads (graphics_queue.c) */
    const char *triangles = getenv("DHD_VITA_PARAM");   /* MiB for the GPU's list of triangles, 16 unless said */
    const int mib = triangles ? atoi(triangles) : 16;
    /* No multisampling: 2x took 28 MiB more, which filled the memory in a race, and 25 ms more a picture in the menus (finding 299) */
    gxm_start((uint32_t)(mib >= 16 && mib <= 48 ? mib : 16) << 20, 32 << 20);
    if (getenv("DHD_VITA_COMPILE")) {
        static const char *const vertex[] = {"scene_v", "mesh_v", "skin_v", "flat_v"}, *const fragment[] = {"scene_f", "mesh_f", "mesh_opaque_f", "mesh_hd_f", "flat_f", "smooth_f"};
        for (unsigned i = 0; i < sizeof vertex / sizeof *vertex; i++) compile(vertex[i], SHARK_VERTEX_SHADER);
        for (unsigned i = 0; i < sizeof fragment / sizeof *fragment; i++) compile(fragment[i], SHARK_FRAGMENT_SHADER);
    }
    shaders_make();
    static const uint32_t pixels[64] = {[0 ... 63] = 0xFFFFFFFF};
    if (!picture_put(&white, pixels, 8, 8)) abort();
    test_draw();
}

int dhdr_device_init(const DhdrDeviceDesc *d) { return d->abi == DHDR_ABI_VERSION; }
const char *dhdr_adapter_name(void) { return "PS Vita SGX543MP4+ (sceGxm)"; }
uint32_t dhdr_device_features(void) { return DHDR_FEAT_RENDER_PIPELINES; }
uint32_t dhdr_device_max_texture(void) { return 4096; }
const char *dhdr_version(void) { return "vita gxm_render"; }
int dhdr_device_lost(void) { return 0; }
uint32_t dhdr_perf_read(uint64_t *out, uint32_t count) { memset(out, 0, count * sizeof *out); return count; }
void dhdr_memory_report(const char *what, uint64_t asked) { say("out of memory: %s, %u KiB asked", what, (unsigned)(asked >> 10)); }
int dhdr_native_meshes(void) { return 1; }
void dhdr_native_pipeline_list(const char *path) { (void)path; }
const char *dhdr_native_pipeline_crash(uint64_t *key) { *key = 0; return NULL; }
void dhdr_picture(float b, float c, float s, float g) { (void)b; (void)c; (void)s; (void)g; }

/* ---- textures ---- */

static pthread_mutex_t dead_lock = PTHREAD_MUTEX_INITIALIZER;
static View *dead;   /* released textures' views, for the render thread to delete */

/* rgba as at most 256 colours and a byte a pixel in out (its palette first); 0 when it has more. */
static int index_colours(const uint32_t *rgba, size_t count, uint32_t *out)
{
    uint8_t *const at = (uint8_t *)(out + 256);
    uint16_t slots[1024] = {0};   /* a colour's number + 1, by its hash */
    unsigned colours = 0, number = 0;
    for (size_t i = 0; i < count; i++) {
        const uint32_t p = rgba[i];
        if (!i || p != rgba[i - 1]) {
            unsigned s = p * 0x9E3779B1u >> 22;
            while (slots[s] && out[slots[s] - 1] != p) s = (s + 1) & 1023;
            if (!slots[s]) {
                if (colours == 256) return 0;
                out[colours] = p;
                slots[s] = (uint16_t)++colours;
            }
            number = slots[s] - 1u;
        }
        at[i] = (uint8_t)number;
    }
    while (colours < 256) out[colours++] = 0;
    return 1;
}

DhdrTexture *dhdr_texture_create(const uint32_t *rgba, uint32_t w, uint32_t h)
{
    const size_t count = (size_t)w * h;
    DhdrTexture *t = count && w <= 4096 && h <= 4096 ? malloc(sizeof *t + 1024 + count) : NULL;
    if (t && !(t->indexed = index_colours(rgba, count, t->pixels))) {
        free(t);
        if ((t = malloc(sizeof *t + count * 4))) { t->indexed = 0; memcpy(t->pixels, rgba, count * 4); }
    }
    if (!t) { dhdr_memory_report("texture", (uint64_t)count * 4); return NULL; }
    t->references = 1; t->w = w; t->h = h; t->views = NULL; t->levels = 0;
    return t;
}
/* An indexed one, its w x h indices for the caller to write. */
DhdrTexture *vita_texture_indexed(const uint32_t palette[256], uint32_t w, uint32_t h, uint8_t **indices)
{
    const size_t count = (size_t)w * h;
    DhdrTexture *t = count && w <= 4096 && h <= 4096 ? malloc(sizeof *t + 1024 + count) : NULL;
    if (!t) { dhdr_memory_report("texture", (uint64_t)count); return NULL; }
    memcpy(t->pixels, palette, 1024);
    *indices = (uint8_t *)(t->pixels + 256);
    t->indexed = 1; t->references = 1; t->w = w; t->h = h; t->views = NULL; t->levels = 0;
    return t;
}
/* A file of make_textures.py: "DHP8", width, height, levels, 256 colours, each level's bytes. Any thread; NULL for another one. */
void *vita_texture_create_made(const uint8_t *file, size_t size)
{
    uint32_t head[4];
    if (size < sizeof head + 1024) return NULL;
    memcpy(head, file, sizeof head);
    const uint32_t w = head[1], h = head[2], levels = head[3];
    if (memcmp(file, "DHP8", 4) || w < 8 || h < 8 || w > 1024 || h > 1024 || w & (w - 1) || h & (h - 1) || levels != mip_levels(w, h) + 1 ||
        size != sizeof head + 1024 + w * h + mip_bytes(w, h, levels - 1)) { say("vita textures: a made one of %u x %u, %u levels, is not right", (unsigned)w, (unsigned)h, (unsigned)levels); return NULL; }
    DhdrTexture *t = malloc(sizeof *t + size - sizeof head);
    if (!t) { dhdr_memory_report("texture", size); return NULL; }
    memcpy(t->pixels, file + sizeof head, size - sizeof head);
    t->indexed = 1; t->references = 1; t->w = w; t->h = h; t->views = NULL; t->levels = levels - 1;
    return t;
}
DhdrTexture *dhdr_replace_create(const uint8_t *rgba, uint32_t w, uint32_t h, uint32_t levels)
{
    (void)levels;
    return dhdr_texture_create((const uint32_t *)rgba, w, h);
}
void dhdr_texture_retain(DhdrTexture *t) { __atomic_fetch_add(&t->references, 1, __ATOMIC_RELAXED); }
void dhdr_texture_release(DhdrTexture *t)
{
    if (!t || __atomic_fetch_sub(&t->references, 1, __ATOMIC_ACQ_REL) != 1) return;
    pthread_mutex_lock(&dead_lock);
    while (t->views) { View *v = t->views; t->views = v->next; v->next = dead; dead = v; }
    pthread_mutex_unlock(&dead_lock);
    free(t);
}
static View drawn_views = {.older = &drawn_views, .newer = &drawn_views};   /* a ring: its newer is the oldest one */
static void view_unlink(View *v)
{
    if (!v->newer) return;
    v->newer->older = v->older; v->older->newer = v->newer;
    v->newer = v->older = NULL;
}
static void view_drawn(View *v)
{
    if (v->newer && v->picture == picture_now) return;
    view_unlink(v);
    v->older = drawn_views.older; v->newer = &drawn_views;
    v->older->newer = v; drawn_views.older = v;
    v->picture = picture_now;
}
static void bury(void)   /* a HUD that waits may still show one (hud_play): they go two pictures later */
{
    static View *old[2];
    pthread_mutex_lock(&dead_lock);
    View *v = old[1];
    old[1] = old[0]; old[0] = dead;
    dead = NULL;
    pthread_mutex_unlock(&dead_lock);
    while (v) { View *next = v->next; view_unlink(v); block_later(v->memory, scene_now); free(v); v = next; }
}
/* The textures not drawn for longest leave the GPU's memory, at least bytes of them; none that a HUD that waits may still show. */
static int textures_evict(uint32_t bytes)
{
    uint32_t freed = 0;
    while (freed < bytes) {
        View *const v = drawn_views.newer;
        if (v == &drawn_views || picture_now - v->picture < 4) break;
        view_unlink(v);
        freed += v->memory->size;
        block_later(v->memory, v->memory->scene);   /* scene: the last that drew it (bind_view) */
        v->memory = NULL;
        gxm_counts.evicted++;
    }
    return freed != 0;
}

/* DHD_VITA_MIPS: how smaller levels are drawn: 0 not at all (the default: see finding 299), 1 the nearest one, 2 two of them mixed. */
static int mips_wanted(void)
{
    static int wanted = -1;
    if (wanted < 0) { const char *e = getenv("DHD_VITA_MIPS"); wanted = e && *e ? atoi(e) : 0; }
    return wanted;
}
/* DHD_VITA_MIP_BIAS, in eighths of a level: below 0 keeps the ground sharp (by the angle: DHD_VITA_ANISO). */
static int mips_bias(void)
{
    static int bias = 99;
    if (bias == 99) { const char *e = getenv("DHD_VITA_MIP_BIAS"); bias = e && *e ? atoi(e) : -12; }
    return bias;
}
static unsigned mips_made, mips_us, mips_now;   /* mips_now: this picture's us, at most about MIPS_US */
enum { MIPS_US = 3000 };
static void sampler(int wrap_u, int wrap_v, int linear, int mips)
{
    SceGxmTexture *const t = &want.tex;
    sceGxmTextureSetUAddrMode(t, wrap_u ? SCE_GXM_TEXTURE_ADDR_CLAMP : SCE_GXM_TEXTURE_ADDR_REPEAT);
    sceGxmTextureSetVAddrMode(t, wrap_v ? SCE_GXM_TEXTURE_ADDR_CLAMP : SCE_GXM_TEXTURE_ADDR_REPEAT);
    const SceGxmTextureFilter how = linear ? SCE_GXM_TEXTURE_FILTER_LINEAR : SCE_GXM_TEXTURE_FILTER_POINT;
    /* 2 or 3 with smaller levels on: the chip's anisotropic filter, which vitasdk calls MIPMAP_* (Melee HD, GPL-3.0, uses it on
       the console). Off until measured there. */
    static int aniso = -1;
    if (aniso < 0) { const char *v = getenv("DHD_VITA_ANISO"); aniso = v && (atoi(v) == 2 || atoi(v) == 3) ? atoi(v) : 0; }
    sceGxmTextureSetMinFilter(t, aniso && linear && mips && mips_wanted() != 1 ? (SceGxmTextureFilter)aniso : how);
    sceGxmTextureSetMagFilter(t, how);
    sceGxmTextureSetMipFilter(t, linear && mips && mips_wanted() != 1 ? SCE_GXM_TEXTURE_MIP_FILTER_ENABLED : SCE_GXM_TEXTURE_MIP_FILTER_DISABLED);
}

/* rgba, w x h, as p, whose last one goes when the GPU is done with it. The GPU's rows are a multiple of 8 pixels. */
static int picture_put(Picture *p, const void *pixels, uint32_t w, uint32_t h)
{
    const uint32_t row = (w + 7) & ~7u;
    block_later(p->memory, scene_now);
    if (!(p->memory = gpu_take(1, row * h * 4))) return 0;
    if (row == w) memcpy(p->memory->at, pixels, (size_t)w * h * 4);
    else for (uint32_t y = 0; y < h; y++) memcpy(p->memory->at + (size_t)y * row * 4, (const uint8_t *)pixels + (size_t)y * w * 4, (size_t)w * 4);
    return gxm_said("picture", sceGxmTextureInitLinear(&p->tex, p->memory->at, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR, w, h, 1)) >= 0;
}

static uint32_t looked(uint32_t rgba, int look)
{
    return look == LOOK_OPAQUE ? rgba | 0xFF000000u : look == LOOK_ALPHA ? (rgba >> 24) * 0x01010101u : rgba;
}
/* v's pixels into the GPU's memory: 256 colours and a byte a pixel, or the pixels; rows of a multiple of 8. */
static int view_send(const DhdrTexture *t, View *v)
{
    const int ready = v->mips && t->levels;
    const unsigned levels = v->mips && t->indexed ? mip_levels(v->w, v->h) : 0;
    const uint32_t row = (v->w + 7) & ~7u, size = t->indexed ? 1024 + row * v->h + mip_bytes(v->w, v->h, levels) : row * v->h * 4;
    if (!(v->memory = gpu_take(0, size))) return 0;
    uint32_t *made = levels && !ready ? malloc(size) : NULL;   /* the smaller levels are read back while they are made */
    uint32_t *const to = made ? made : (uint32_t *)v->memory->at;
    if (t->indexed) {
        const uint8_t *const from = (const uint8_t *)(t->pixels + 256) + (size_t)v->y * t->w + v->x;
        if (v->look == LOOK_PLAIN) memcpy(to, t->pixels, 1024);
        else {
            uint32_t pal[256];   /* build in cached RAM, burst-copy to uncached CDRAM */
            for (int i = 0; i < 256; i++) pal[i] = looked(t->pixels[i], v->look);
            memcpy(to, pal, 1024);
        }
        if (ready) memcpy(to + 256, from, size - 1024);
        else if (row == t->w) memcpy(to + 256, from, (size_t)row * v->h);
        else for (uint32_t y = 0; y < v->h; y++) memcpy((uint8_t *)(to + 256) + (size_t)y * row, from + (size_t)y * t->w, v->w);
    } else if (v->look == LOOK_PLAIN && row == t->w && v->x == 0) {
        memcpy(to, t->pixels + (size_t)v->y * t->w, (size_t)v->h * row * 4);
    } else {
        uint32_t line[1024];
        for (uint32_t y = 0; y < v->h; y++) {
            const uint32_t *const from = t->pixels + (size_t)(y + v->y) * t->w + v->x;
            uint32_t *const out = to + (size_t)y * row;
            if (v->look == LOOK_PLAIN) memcpy(out, from, (size_t)v->w * 4);
            else if (v->w <= 1024) {
                for (uint32_t x = 0; x < v->w; x++) line[x] = looked(from[x], v->look);
                memcpy(out, line, (size_t)v->w * 4);
            } else for (uint32_t x = 0; x < v->w; x++) out[x] = looked(from[x], v->look);
        }
    }
    v->mips = ready ? (uint8_t)(1 + levels) : v->mips != 0;
    if (made) {
        const uint64_t began = now_us();
        if (mip_make(made, v->w, v->h, levels)) v->mips = (uint8_t)(1 + levels);
        memcpy(v->memory->at, made, size);
        free(made);
        const unsigned took = (unsigned)(now_us() - began);
        mips_made++; mips_us += took; mips_now += took;
    }
    counts.sent++; counts.sent_kb += size >> 10;
    if (t->indexed) {
        gxm_said("texture", sceGxmTextureInitLinear(&v->tex, v->memory->at + 1024, SCE_GXM_TEXTURE_FORMAT_P8_ABGR, v->w, v->h, v->mips > 1 ? v->mips : 1));
        sceGxmTextureSetPalette(&v->tex, v->memory->at);
        if (v->mips > 1) sceGxmTextureSetLodBias(&v->tex, 31 + mips_bias());
    } else gxm_said("texture", sceGxmTextureInitLinear(&v->tex, v->memory->at, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR, v->w, v->h, 1));
    v->wrap_u = 255;
    return 1;
}

/* Binds the part of t that look and the wraps ask for, made at its first use. */
static void bind_view(DhdrTexture *t, const View *wanted)
{
    View *v = t->views;
    while (v && !(v->x == wanted->x && v->y == wanted->y && v->w == wanted->w && v->h == wanted->h && v->look == wanted->look &&
                  !v->mips == !wanted->mips)) v = v->next;
    if ((!v || !v->memory) && wanted->mips && !t->levels && mips_now >= MIPS_US) {   /* many new ones at once: the rest get theirs in the next pictures */
        View one = *wanted;
        one.mips = 0;
        bind_view(t, &one);
        return;
    }
    if (!v) {
        if (!(v = malloc(sizeof *v))) { want.tex = white.tex; return; }
        *v = *wanted;
        v->memory = NULL; v->older = v->newer = NULL;
        v->next = t->views;
        t->views = v;
    }
    if (!v->memory && !view_send(t, v)) { want.tex = white.tex; return; }
    view_drawn(v);
    v->memory->scene = scene_now;
    want.tex = v->tex;
    if (v->wrap_u != wanted->wrap_u || v->wrap_v != wanted->wrap_v || v->linear != wanted->linear) {
        sampler(wanted->wrap_u, wanted->wrap_v, wanted->linear, v->mips > 1);
        v->tex = want.tex;
        v->wrap_u = wanted->wrap_u; v->wrap_v = wanted->wrap_v; v->linear = wanted->linear;
    }
}

/* One axis of a CLAMP mode (native.wgsl wrap_coordinate): the texels it reaches and how they go on. */
static void axis(uint32_t mode, uint32_t low, uint32_t high, uint32_t size, uint32_t *at, uint32_t *length, uint8_t *clamp)
{
    *at = 0; *length = size; *clamp = mode == 1 || mode == 2;
    if (mode == 2 && low < size && high >= low) { *at = low; *length = (high < size ? high : size - 1) - low + 1; }
    if (mode == 3 && high < size && low + 1 + high <= size) { *at = high; *length = low + 1; }
}

/* ---- surfaces ---- */

DhdrNative *dhdr_native_create(uint32_t flags)
{
    (void)flags;
    DhdrNative *n = calloc(1, sizeof *n);
    if (n) n->display = -1;
    return n;
}
void dhdr_native_destroy(DhdrNative *n) { free(n); }
void dhdr_native_options(DhdrNative *n, uint32_t flags) { (void)n; (void)flags; }

/* The vertices go straight into buffers the GPU reads, one a picture in turn; ring_used: the last scene that draws from it. */
enum { RINGS = 3, QUADS = 512, RAW_VERTICES = 120000, RAW_INDICES = 480000 };
static struct { Block *quads, *vertices, *indices; uint32_t used; } ring[RINGS];
static uint32_t ring_now, quads_now;
static const uint16_t *quad_indices;          /* of all the quads there can be: those side by side are one draw */
#define raw_memory(i) ((DhdrVertex *)ring[i].vertices->at)
#define raw_indices(i) ((uint32_t *)ring[i].indices->at)
/* Meshes that come again every picture, as the VU's pool and strip have them (mesh_static.inc writes them) */
DhdrVertex *vita_static_vertices;
static int raw_ready;                         /* this picture's are there */
enum { RAW_COMMANDS = 4096 };
static uint32_t raw_base[RAW_COMMANDS];       /* emulated: where each command's own vertices start */

/* q: upper left, upper right, lower left, lower right. */
static void draw_quad(struct Shader *s, const Corner q[4])
{
    if (!quad_indices) {
        Block *const b = gpu_take(1, QUADS * 6 * 2);
        if (!b) return;
        uint16_t *to = (uint16_t *)b->at;
        for (unsigned i = 0; i < QUADS * 6; i++) to[i] = (uint16_t)(i / 6 * 4 + (0x312210 >> (20 - i % 6 * 4) & 15));
        quad_indices = to;
    }
    if (!ring[ring_now].quads && !(ring[ring_now].quads = gpu_take(1, QUADS * 4 * sizeof *q))) return;
    if (quads_now == QUADS) { counts.no_room++; return; }
    Corner *const all = (Corner *)ring[ring_now].quads->at;
    memcpy(all + quads_now * 4, q, 4 * sizeof *q);
    PUT_V(s, wvp, projection, 16);
    want.cull = SCE_GXM_CULL_NONE;
    gxm_draw(s, all, quad_indices + quads_now * 6, 6);
    ring[ring_now].used = scene_now;
    quads_now++;
}

/* The programs take a matrix by rows: pixels (y down) and depth 0..1 to clip space, whose y -1 is a target's first row. */
static void project(uint32_t w, uint32_t h)
{
    const float m[16] = {2.0f / w, 0, 0, -1, 0, 2.0f / h, 0, -1, 0, 0, 2, -1, 0, 0, 0, 1};
    memcpy(projection, m, sizeof projection);
}

/* want's texture, its part (u0, v0)-(u1, v1) over (x0, y0)-(x1, y1): as it is (env 4), or its green as the alpha (env 8). */
static void copy_as(float env, int mask, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1)
{
    const Corner q[4] = {{x0, y0, 0, 1, u0, v0, 1, 1, 1, 1, 1}, {x1, y0, 0, 1, u1, v0, 1, 1, 1, 1, 1}, {x0, y1, 0, 1, u0, v1, 1, 1, 1, 1, 1}, {x1, y1, 0, 1, u1, v1, 1, 1, 1, 1, 1}};
    set_blend(0, 0, 0, 0, mask);
    set_depth(0, 0, 0);
    PUT_F(&plain, env, &env, 1);
    draw_quad(&plain, q);
}
static void copy_quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1)
{
    copy_as(4, 15, x0, y0, x1, y1, u0, v0, u1, v1);
}

/* copy_quad with the edges softened: texel is one pixel of want's texture. */
static void smooth_quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, const float texel[2])
{
    const Corner q[4] = {{x0, y0, 0, 1, u0, v0, 1, 1, 1, 1, 1}, {x1, y0, 0, 1, u1, v0, 1, 1, 1, 1, 1}, {x0, y1, 0, 1, u0, v1, 1, 1, 1, 1, 1}, {x1, y1, 0, 1, u1, v1, 1, 1, 1, 1, 1}};
    set_blend(0, 0, 0, 0, 15);
    set_depth(0, 0, 0);
    PUT_F(&smooth, texel, texel, 2);
    draw_quad(&smooth, q);
}

/* The whole target in one colour. */
static void fill(uint32_t w, uint32_t h, float grey, float alpha)
{
    const Corner q[4] = {{0, 0, 0, 1, 0, 0, 1, grey, grey, grey, alpha}, {w, 0, 0, 1, 0, 0, 1, grey, grey, grey, alpha},
                         {0, h, 0, 1, 0, 0, 1, grey, grey, grey, alpha}, {w, h, 0, 1, 0, 0, 1, grey, grey, grey, alpha}};
    const float env = 0;
    want.tex = white.tex;
    set_blend(0, 0, 0, 0, 15);
    set_depth(0, 0, 0);
    PUT_F(&plain, env, &env, 1);
    draw_quad(&plain, q);
}

static void surface_clear(Surface *s)
{
    scene_aim(s, NULL, NULL);
    project(s->w, s->h);
    fill(s->w, s->h, 0, 0);
}

static DhdrNative *drawing;
static int bound_target = -2, bound_depth = -2;

/* Every surface has at least the screen's size, so that any Z surface fits any colour one. */
int dhdr_native_surface(DhdrNative *n, uint32_t index, uint32_t scale, uint32_t w, uint32_t h, uint32_t depth, uint32_t out[2])
{
    start();
    if (index >= SURFACES) return 0;
    Surface *s = &n->surface[index];
    const Surface old = *s;
    if (w < 640) w = 640;
    if (h < 512) h = 512;
    if (old.memory && old.w >= w && old.h >= h && old.scale == scale) { out[0] = old.w; out[1] = old.h; return 1; }
    if (w < old.w) w = old.w;
    if (h < old.h) h = old.h;
    const int made = surface_make(s, w, h, scale, depth);
    say("vita gxm: surface %u %s %ux%u%s", (unsigned)index, depth ? "Z" : "colour", (unsigned)s->w, (unsigned)s->h, made ? "" : ": no memory");
    bound_target = bound_depth = -2;
    if (made && !depth) {
        surface_clear(s);
        if (old.memory && !old.depth) {
            want.tex = old.tex;
            sampler(1, 1, 0, 0);
            copy_quad(0, 0, old.w, old.h, 0, 0, 1, 1);
        }
    }
    block_later(old.memory, scene_now);
    if (!made) return 0;
    out[0] = s->w; out[1] = s->h;
    return 1;
}

/* ---- the picture ---- */

static SceGxmBlendFactor factor(uint32_t d3d)
{
    switch (d3d) {
    case D3D_ZERO: return SCE_GXM_BLEND_FACTOR_ZERO;
    case D3D_SA: return SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
    case D3D_ISA: return SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case D3D_DA: return SCE_GXM_BLEND_FACTOR_DST_ALPHA;
    case D3D_IDA: return SCE_GXM_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case D3D_DC: return SCE_GXM_BLEND_FACTOR_DST_COLOR;
    default: return SCE_GXM_BLEND_FACTOR_ONE;
    }
}

/* The alpha test as the shader's discard (alphaOp: 0 a < cut, 2 a == cut, 3 a != cut, 5 a >= cut, 6 all, 7 none). */
static void alpha_values(const DhdrNativeConstants *k, float unit, float out[2])
{
    float op = 7, cut = 0;
    if (k->flags & F_ATEST) {
        uint32_t test = k->atst;
        static const uint8_t inverse[8] = {1, 0, 5, 6, 7, 2, 3, 4};
        if (k->flags & F_FAILING) test = inverse[test & 7];
        cut = k->aref + (test == 3 || test == 6);   /* <= r is < r + 1, > r is >= r + 1 */
        op = test == 0 ? 6 : test == 1 ? 7 : test == 2 || test == 3 ? 5 : test == 4 ? 3 : test == 7 ? 2 : 0;
        cut = (cut - 0.05f) / unit;
    }
    out[0] = op; out[1] = cut;
}

static float clamp1(float x) { return x > 1 ? 1 : x < 0 ? 0 : x; }

/* The GsMeshSkin of a posed or lit object's command, or NULL. */
extern GsMeshSkin *vita_skins;   /* mesh_static.inc */
static const GsMeshSkin *skin_of(const DhdrNativeConstants *k)
{
    uint32_t at = 0;
    if (k->flags & F_STATIC) memcpy(&at, &k->object[22], 4);
    return at && at != GS_MESH_LEAN ? &vita_skins[at - 1] : NULL;
}

/* Vita3K copies a draw's vertices, from the first to the last it names, into a ring that a picture's meshes
   (each from all over the picture) overrun: garbage. There each command gets vertices of its own; a posed object's
   lie side by side already. */
static int raw_apart(const DhdrPicture *p, const uint32_t *indices)
{
    static uint32_t *place;   /* a picture's or a static vertex: 1 + its place in this command */
    if (!place && !(place = calloc(RAW_VERTICES > VITA_STATIC_VERTICES ? RAW_VERTICES : VITA_STATIC_VERTICES, 4))) return 0;
    uint32_t at = 0;
    if (p->command_count > RAW_COMMANDS) return 0;
    for (uint32_t i = 0; i < p->command_count; i++) {
        const DhdrCommand *c = &p->commands[i];
        if (c->kind != DHDR_CMD_DRAW) continue;
        const DhdrVertex *from = c->constants.flags & F_STATIC ? vita_static_vertices : p->vertices;
        if (skin_of(&c->constants)) {
            uint32_t low = ~0u;
            for (uint32_t k = c->first; k < c->first + c->count; k++) if (indices[k] < low) low = indices[k];
            for (uint32_t k = c->first; k < c->first + c->count; k++) raw_indices(ring_now)[k] = indices[k] - low;
            raw_base[i] = low;
            continue;
        }
        raw_base[i] = at;
        uint32_t n = 0;
        for (uint32_t k = c->first; k < c->first + c->count; k++) {
            uint32_t *was = &place[indices[k]];
            if (!*was) {
                if (at + n == RAW_VERTICES) { free(place); place = NULL; return 0; }
                raw_memory(ring_now)[at + n] = from[indices[k]];
                *was = ++n;
            }
            raw_indices(ring_now)[k] = *was - 1;
        }
        for (uint32_t k = c->first; k < c->first + c->count; k++) place[indices[k]] = 0;
        at += n;
    }
    return 1;
}

/* The picture's vertices as they are, where the GPU reads them: nothing is worked out on the CPU. indices NULL: the vertices in turn. */
static void raw_upload(const DhdrPicture *p, const uint32_t *indices, uint32_t index_count)
{
    raw_ready = 0;
    if (!indices) index_count = p->vertex_count;
    if (!index_count) return;
    if (p->vertex_count > RAW_VERTICES || index_count > RAW_INDICES) { counts.no_room++; return; }
    if (!ring[ring_now].vertices) ring[ring_now].vertices = gpu_take(1, RAW_VERTICES * sizeof(DhdrVertex));
    if (!ring[ring_now].indices) ring[ring_now].indices = gpu_take(1, RAW_INDICES * 4);
    if (!ring[ring_now].vertices || !ring[ring_now].indices) return;
    if (!vita_static_vertices) {   /* from here on the VU thread keeps meshes (mesh_static.inc) */
        Block *const b = gpu_take(1, VITA_STATIC_VERTICES * sizeof(DhdrVertex));
        if (b) __atomic_store_n(&vita_static_vertices, (DhdrVertex *)b->at, __ATOMIC_RELEASE);
    }
    if (emulated && indices) { if (!(raw_ready = raw_apart(p, indices))) counts.no_room++; return; }
    if (emulated) memset(raw_base, 0, sizeof raw_base);
    memcpy(raw_memory(ring_now), p->vertices, p->vertex_count * sizeof(DhdrVertex));
    if (indices) memcpy(raw_indices(ring_now), indices, index_count * 4);
    else for (uint32_t i = 0; i < index_count; i++) raw_indices(ring_now)[i] = i;
    raw_ready = 1;
}

/* A mesh command drawn by the mesh program: box is what it may touch (left, top, right, bottom), uv is the texture's scale and move, by and add the colour's (over its
   bytes), test the alpha test's. */
static void draw_mesh(const DhdrCommand *c, uint32_t base, const float box[4], const float uv[4], const float by[4], const float add[4], int alpha_colour, const float test[2])
{
    const DhdrNativeConstants *k = &c->constants;
    const int as_is = !(k->flags & F_MESH), fogs = (k->flags & F_FOG) != 0;
    const float place[4] = {0.5f - k->mesh_offset[0] * 0.0625f, 0.5f - k->mesh_offset[1] * 0.0625f, k->mesh_offset[2], k->mesh_offset[3]};
    const float fog[4] = {fogs ? k->mesh_fog[0] / 255 : 1, fogs ? k->mesh_fog[1] / 255 : 0, fogs ? k->mesh_fog[2] / 255 : 1,
                          k->flags & F_STATIC ? -fabsf(k->mesh_clip[3]) - k->mesh_clip[2] : 0};   /* the near bound: mesh_static_seen's */
    const float fog_colour[4] = {k->fog[0] / 255, k->fog[1] / 255, k->fog[2] / 255, 1};
    const float look[2] = {(float)alpha_colour, (float)((k->flags & F_TEXTURED) != 0)};
    float scale[4];
    for (int i = 0; i < 4; i++) scale[i] = by[i] * 255;
    const GsMeshSkin *posed = skin_of(k);
    const int opaque = test[0] >= 6.5f;
    const int hd = opaque && hd_size[0] > 0;
    struct Shader *s = as_is ? &flat : posed ? (hd ? &skin_hd : opaque ? &skin_opaque : &skin) : (hd ? &mesh_hd : opaque ? &mesh_opaque : &mesh);
    if (hd) PUT_F(s, size, hd_size, 3);
#define PUT(field, from, n) PUT_V(s, field, from, n)
    PUT(wvp, projection, 16); PUT(box, box, 4); PUT(texmat, uv, 4);
    PUT(place, place, 4); PUT(fog, fog, 4); PUT(by, scale, 4); PUT(add, add, 4);
    const float how[4] = {look[0], look[1], fogs && !alpha_colour};
    PUT(look, how, as_is ? 4 : 2);
    if (!as_is) {
        static const float as_they_are[23] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 1, 1, 1, 1, 0, 0};
        const float *object = k->flags & F_STATIC ? k->object : as_they_are;
        PUT(object, object, 16); PUT(tint, posed ? posed->tint : object + 16, 4); 
        uint32_t lean;
        memcpy(&lean, &object[22], 4);
        const float shift[3] = {object[20], object[21], k->flags & F_STATIC && lean == GS_MESH_LEAN};
        PUT(shift, shift, posed ? 2 : 3);
    }
    if (posed && s->last_skin != posed) {
        PUT(light, posed->light[0], 12); PUT(lamp, posed->lamp[0], 12); PUT(base, posed->base, 4); PUT(shine, posed->shine, 4);
        PUT(bones, posed->bones[0], posed->rows * 4);
        s->last_skin = posed;
    }
#undef PUT
    PUT_F(s, fog_colour, fog_colour, 4); PUT_F(s, test, &test[0], 1); PUT_F(s, cut, &test[1], 1);

    want.cull = !as_is && !(k->flags & F_TWO_SIDED) ? SCE_GXM_CULL_CW : SCE_GXM_CULL_NONE;
    gxm_draw(s, (const char *)(posed || (k->flags & F_STATIC && !emulated) ? vita_static_vertices : raw_memory(ring_now)) + (size_t)base * s->stride,
             raw_indices(ring_now) + c->first, c->count);
    ring[ring_now].used = scene_now;
}

/* The colour surface target with the Z of surface depth (-1: whichever is there). */
static void aim(int target, int depth)
{
    Surface *c = &drawing->surface[target], *z = depth >= 0 ? &drawing->surface[depth] : NULL;
    if (target == bound_target && (depth < 0 || depth == bound_depth)) return;
    if (z && (!z->memory || z->w < c->w || z->h < c->h)) {
        static unsigned told;
        if (told++ < 8) say("vita gxm: Z surface %d of %ux%u is too small for colour %d of %ux%u", depth, (unsigned)z->w, (unsigned)z->h, target, (unsigned)c->w, (unsigned)c->h);
        z = NULL;
    }
    scene_aim(c, z, NULL);
    bound_target = target; bound_depth = depth;
    project(c->w, c->h);
}

/* Where the GPU stores each Z surface, for the lens flare's probe: whether something stands before the sun. The game thread reads
   it as it is, one or two pictures old, and waits for nobody. DHD_VITA_SUN: 0 answers that nothing does, 2 that something does. */
static struct { const float *data; uint32_t stride, page, bw, w, h; } z_memory[SURFACES];
static void z_noted(const Surface *z)
{
    if (!drawing || z < drawing->surface || z >= drawing->surface + SURFACES) return;
    const unsigned i = z - drawing->surface;
    z_memory[i].stride = z->stride; z_memory[i].w = z->w; z_memory[i].h = z->h;
    __atomic_store_n(&z_memory[i].data, (const float *)z->memory->at, __ATOMIC_RELEASE);
}
static void z_pages(const DhdrPicture *p)
{
    for (uint32_t i = 0; i < p->surface_count && i < SURFACES; i++) {
        z_memory[i].page = p->surfaces[i].depth ? p->surfaces[i].page : ~0u;
        z_memory[i].bw = p->surfaces[i].bw;
    }
}
/* packet: sceGsExecStoreImage's (a VIF qword, a GIF tag, then a register a qword); to holds zeros: nothing before the sun. */
void vita_depth_answer(const uint32_t *packet, uint32_t *to, uint32_t bytes)
{
    static int how = -1;
    static unsigned asked;
    if (how < 0) { const char *v = getenv("DHD_VITA_SUN"); how = v ? atoi(v) : 1; }
    uint32_t source = 0, bw = 1, x0 = 0, y0 = 0, w = 0, h = 0;
    for (uint32_t k = 0; k < (packet[4] & 0x7FFF) && k < 5; k++) {
        const uint32_t *q = packet + 8 + 4 * k;
        if ((q[2] & 0xFF) == 0x50) { source = q[0] & 0x3FFF; bw = q[0] >> 16 & 63; }       /* BITBLTBUF */
        else if ((q[2] & 0xFF) == 0x51) { x0 = q[0] & 2047; y0 = q[0] >> 16 & 2047; }      /* TRXPOS */
        else if ((q[2] & 0xFF) == 0x52) { w = q[0] & 4095; h = q[1] & 4095; }              /* TRXREG */
    }
    if (!how || !bw || w * h * 4 != bytes) return;   /* 32 bits a pixel, or not this probe */
    if (how == 2) { memset(to, 0xFF, bytes); return; }
    unsigned i = SURFACES;   /* the widest there: a Z buffer of 64 x 64 starts at the scene's page too */
    for (unsigned k = 0; k < SURFACES; k++)
        if (z_memory[k].page == source / 32 && z_memory[k].data && z_memory[k].bw > (i < SURFACES ? z_memory[i].bw : 0)) i = k;
    float first = -1;
    if (i < SURFACES) {
        const float *from = __atomic_load_n(&z_memory[i].data, __ATOMIC_ACQUIRE);
        const uint32_t across = z_memory[i].bw, tiles = z_memory[i].stride / 32;
        for (uint32_t k = 0; k < w * h; k++) {
            const uint32_t x = x0 + k % w, y = y0 + k / w, at = y / 32 * bw + x / 64;   /* the same GS page in the surface's own width */
            const uint32_t wide = across * 64, px = (at % across * 64 + x % 64) * z_memory[i].w / wide, py = (at / across * 32 + y % 32) * z_memory[i].w / wide;
            if (px >= z_memory[i].w || py >= z_memory[i].h) continue;
            const float d = from[(py / 32 * tiles + px / 32) * 1024 + py % 32 * 32 + px % 32];   /* tiles of 32 x 32 words */
            if (!k) first = d;
            if (!emulated && d > 0) to[k] = d >= 1 ? 0xFFFFFF : (uint32_t)(d * 16777216.0f);
        }
    }
    if (asked++ % 300 == 0) say("vita sun: Z page %u bw %u, %u x %u at %u %u; surface %u of %u x %u, bw %u: %.8f, answered %x", (unsigned)(source / 32), (unsigned)bw,
                                (unsigned)w, (unsigned)h, (unsigned)x0, (unsigned)y0, i, i < SURFACES ? (unsigned)z_memory[i].w : 0, i < SURFACES ? (unsigned)z_memory[i].h : 0,
                                i < SURFACES ? (unsigned)z_memory[i].bw : 0, first, (unsigned)to[0]);
}

/* The spare surface as a copy of surface s, for a draw that reads its own target. */
static int spare_copy(const Surface *s)
{
    if (spare.w < s->w || spare.h < s->h) {
        block_later(spare.memory, scene_now);
        if (!surface_make(&spare, s->w, s->h, 1, 0)) { spare = (Surface){0}; return 0; }
        surface_clear(&spare);
    }
    scene_aim(&spare, NULL, NULL);
    want.tex = s->tex;
    sampler(1, 1, 0, 0);
    project(spare.w, spare.h);
    copy_quad(0, 0, s->w, s->h, 0, 0, 1, 1);
    bound_target = bound_depth = -2;
    return 1;
}

/* A picture with a scene goes to the screen with softened edges, and its HUD is drawn on the screen itself, not in the
   surface: its letters are the screen's own pixels, neither softened nor stretched. The HUD begins at the first draw without a
   depth test after a tested one, on a surface the screen shows (port/render/src/native/hud.rs). Its draws wait here, their
   vertices in the ring, for the picture's way to the screen. What cannot wait (a draw that reads a target, fog, a mesh) has
   the waiting ones drawn into the surface first, in order, and the picture is as without all this. No scene of its own: more
   scenes on the surface took 12 ms and the console froze (with vitaGL; not tried again). */
typedef struct {
    DhdrCommand command;   /* what draw_mesh takes; its vertices are in the ring */
    uint32_t base;
    SceGxmTexture tex;
    SceGxmBlendFunc op;
    SceGxmBlendFactor src, dst;
    int blend, mask, as_colour;
    float box[4], uv[4], by[4], add[4], tests[2];
} HudDraw;
enum { HUDS = 3, HUD_DRAWS = 160 };
static struct { int surface; uint32_t picture; unsigned ring, count; HudDraw draws[HUD_DRAWS]; } huds[HUDS];   /* surface: its number + 1, 0 none */
static uint64_t shown_surfaces, scene_surfaces, drawn_surfaces, scene_begun, hud_plain;   /* a bit a surface */
static unsigned hud_direct, hud_into_surface;

static int hud_of(int surface)
{
    for (int i = 0; i < HUDS; i++) if (huds[i].surface == surface + 1) return i;
    return -1;
}
/* The waiting draws with the projection that is set. */
static void hud_play(int at, int mask)
{
    const unsigned ring_was = ring_now;
    hd_size[0] = 0;
    ring_now = huds[at].ring;
    set_depth(0, 0, 0);
    for (unsigned i = 0; i < huds[at].count; i++) {
        const HudDraw *d = &huds[at].draws[i];
        want.tex = d->tex;
        set_blend(d->blend, d->op, d->src, d->dst, d->mask & mask);
        draw_mesh(&d->command, d->base, d->box, d->uv, d->by, d->add, d->as_colour, d->tests);
    }
    ring_now = ring_was;
}
/* The waiting draws into their surface after all. */
static void hud_settle(int surface)
{
    const int at = hud_of(surface);
    hud_plain |= 1ull << surface;
    if (at < 0) return;
    if (huds[at].count) { aim(surface, -1); hud_play(at, 15); hud_into_surface++; }
    huds[at].surface = 0;
}
/* A picture begins: a HUD whose surface gets a new scene is over; one from two pictures ago leaves the ring. */
static void hud_begin(const DhdrPicture *p)
{
    picture_now++;
    mips_now = 0;
    drawn_surfaces = scene_surfaces = 0;
    for (uint32_t i = 0; i < p->command_count; i++) {
        const DhdrCommand *c = &p->commands[i];
        if (c->kind == DHDR_CMD_DRAW && c->target >= 0 && (c->depth_key & 3) >= 2) scene_surfaces |= 1ull << c->target;
    }
    for (int i = 0; i < HUDS; i++) {
        if (!huds[i].surface) continue;
        const int surface = huds[i].surface - 1;
        if (scene_surfaces >> surface & 1) huds[i].surface = 0;
        else if (picture_now - huds[i].picture >= RINGS - 1) hud_settle(surface);
    }
}
/* Before anything is drawn on a surface: 1 if it is the HUD of its scene. */
static int hud_draw(const DhdrCommand *c)
{
    const uint64_t bit = 1ull << c->target;
    if (!smooth_on) return 0;
    if (!(drawn_surfaces & bit)) {
        drawn_surfaces |= bit;
        if (hud_of(c->target) >= 0) hud_settle(c->target);   /* more on a picture that was done */
        if (scene_surfaces & bit) { scene_begun &= ~bit; hud_plain &= ~bit; }
    }
    if ((c->depth_key & 3) >= 2) { scene_begun |= bit; return 0; }
    return scene_begun & bit && scene_surfaces & bit && shown_surfaces & bit && !(hud_plain & bit);
}
/* The draw waits; 0: no room for it. */
static int hud_keep(int surface, const HudDraw *d)
{
    int at = hud_of(surface);
    for (int i = 0; at < 0 && i < HUDS; i++) if (!huds[i].surface) at = i;
    if (at < 0) return 0;
    if (!huds[at].surface) { huds[at].surface = surface + 1; huds[at].picture = picture_now; huds[at].ring = ring_now; huds[at].count = 0; }
    if (huds[at].picture != picture_now || huds[at].count == HUD_DRAWS) return 0;
    huds[at].draws[huds[at].count++] = *d;
    hud_direct++;
    return 1;
}

/* The 64x64 buffers of the dust and the rider's shadow (finding 096): the game draws a 32-bit buffer through a 16-bit
   view of its own memory, 8 pixels to the right, which puts every pixel's green in its alpha: the cloud's shape. Here
   the view's surface takes a copy of the buffer, and the page coming back from it gives its green to the alpha (the
   colours are drawn again after it). 1 when c was a part of that.
   shortcut: that one shuffle only, whose 16-bit view nothing else reads; native.wgsl's native_convert if a game needs more. */
static int shuffle(const DhdrPicture *p, const DhdrCommand *c, const uint32_t *indices)
{
    enum { CT32 = 0, CT16 = 2, WIDE = 2 };
    static int16_t green_of[SURFACES];   /* a view's surface: 1 + the buffer it has a copy of */
    const DhdrConvert *v = &p->converts[c->convert];
    const int source = v->surface[0];
    if (source < 0 || source >= SURFACES || source == c->target || v->surface[1] >= 0) return 0;
    const Surface *from = &drawing->surface[source];
    const int x = c->scissor[0], y = c->scissor[1], w = c->scissor[2] - x;
    int h = c->scissor[3] - y;
    if (!from->memory || from->depth || w <= 0 || h <= 0) return 0;
    if (v->constants.tex[0] == CT16 && v->constants.slot[0][2] == 0) {
        const DhdrVertex *first = &p->vertices[indices ? indices[c->first] : c->first];
        if (first->x < x + 8) { green_of[c->target] = 0; return 1; }   /* the page as it was: the copy stands for it */
        h /= 2;   /* 16-bit pages are twice as high */
        aim(c->target, -1);
        want.tex = from->tex;
        sampler(1, 1, 0, 0);
        copy_quad(x, y, x + w, y + h, (float)x / from->w, (float)y / from->h, (float)(x + w) / from->w, (float)(y + h) / from->h);
        green_of[c->target] = (int16_t)(source + 1);
        return 1;
    }
    if (v->constants.tex[0] == CT32 && v->constants.slot[0][2] == WIDE && green_of[source] == c->target + 1) {
        aim(c->target, -1);
        want.tex = from->tex;
        sampler(1, 1, 0, 0);
        copy_as(8, 8, x, y, x + w, y + h, (float)x / from->w, (float)y / from->h, (float)(x + w) / from->w, (float)(y + h) / from->h);
        return 1;
    }
    return 0;
}

static void draw(const DhdrPicture *p, const DhdrCommand *c, const uint32_t *indices, uint32_t index_count)
{
    const DhdrNativeConstants *k = &c->constants;
    uint32_t flags = k->flags, total = indices ? index_count : p->vertex_count;
    if (c->target < 0 || !c->count || c->first > total || c->count > total - c->first) return;
    if (flags & F_MESH) counts.meshes++;
    Surface *s = &drawing->surface[c->target];
    if (!s->memory) return;
    if (flags & F_TEXTURED && c->convert >= 0 && shuffle(p, c, indices)) return;
    int textured = (flags & F_TEXTURED) != 0, tfx = flags >> 2 & 3, tcc = textured && (flags & F_TCC);
    uint32_t mask = c->color_mask, key = c->blend_key, src = key >> 1 & 31, dst = key >> 6 & 31, op = key >> 11 & 7;
    if (key & 1 && src == D3D_ZERO && dst == D3D_ONE) { key = 0; mask &= 8; }   /* pipelines.rs without_kept_colour */
    if (!mask && !(c->depth_key & 4)) return;
    if (key & 1 && flags & F_PREMULTIPLIED && src == D3D_ONE) src = D3D_SA;     /* As stops at 1 here */
    /* The GPU has no blend colour: FIX goes in as the pixel's alpha (the target's alpha is then left alone) */
    int fixed = key & 1 && (src == D3D_F || src == D3D_IF || dst == D3D_F || dst == D3D_IF);
    if (fixed) {
        src = src == D3D_F ? D3D_SA : src == D3D_IF ? D3D_ISA : src;
        dst = dst == D3D_F ? D3D_SA : dst == D3D_IF ? D3D_ISA : dst;
        mask &= 7;
    }
    int by_alpha = key & 1 && (src == D3D_SA || src == D3D_ISA || dst == D3D_SA || dst == D3D_ISA);
    if (textured && tfx >= 2) counts.highlight++;

    /* the texture */
    int self = 0;
    const Surface *before = NULL;
    if (textured && c->texture_surface == c->target) {   /* the ring of the speed power-up; the HUD comes after it */
        if (hud_of(c->target) >= 0) hud_settle(c->target);
        /* It bends what is behind it. The picture on the screen, one older, does for that: a copy of this one would end its
           scene halfway, and the GPU was late in every ring. */
        const int shown = drawing->display;
        if (shown >= 0 && shown != c->target && scene_begun >> shown & 1 && !(scene_surfaces >> shown & 1)) before = &drawing->surface[shown];
        if (before && (!before->memory || before->depth || before->w != s->w || before->h != s->h)) before = NULL;
        if (!before) self = spare_copy(s);
        counts.bound_self++;
    }
    aim(c->target, c->depth);
    int hud = hud_draw(c);
    if (hud && (c->texture_surface >= 0 || skin_of(k) || (flags & (F_FOG | F_MESH)) == F_FOG || (key & 1 && (src == D3D_DA || src == D3D_IDA || dst == D3D_DA || dst == D3D_IDA)))) {
        static unsigned said;
        if (said++ < 8) say("vita hud: into the surface: texture surface %d, flags %x, blend %x", c->texture_surface, (unsigned)flags, (unsigned)key);
        hud_settle(c->target);
        hud = 0;
    }
    float su = 1, sv = 1, tu = 0, tv = 0;
    hd_size[0] = 0;
    int look = flags & F_AS_COLOUR ? LOOK_ALPHA : !tcc || fixed || flags & F_TEXA ? LOOK_OPAQUE : LOOK_PLAIN;
    DhdrTexture *t = c->texture;
    if (textured && c->convert >= 0) {
        const DhdrConvert *v = &p->converts[c->convert];
        counts.conversions++;
        t = v->base;
        static uint32_t seen[64], seen_count;
        uint32_t id = v->constants.tex[0] * 31 + v->constants.tex[1] * 1009 + v->constants.tex[2] * 65599 + v->surface[0] * 7 + c->target * 131 + flags * 65537, i = 0;
        while (i < seen_count && seen[i] != id) i++;
        if (i == seen_count && i < 64) {
            seen[seen_count++] = id;
            say("conversion: tex %x %x %x %x size %u %u %u %u from %d %d %d %d (page %u bw %u z %u) base %ux%u; to %d, %u corners at %.0f %.0f - %.0f %.0f, flags %x blend %x/%x mask %x z %x",
                v->constants.tex[0], v->constants.tex[1], v->constants.tex[2], v->constants.tex[3], v->constants.size[0], v->constants.size[1],
                v->constants.size[2], v->constants.size[3], v->surface[0], v->surface[1], v->surface[2], v->surface[3], v->constants.slot[0][0],
                v->constants.slot[0][1], v->constants.slot[0][2], t ? t->w : 0, t ? t->h : 0, c->target, c->count,
                p->vertices[indices ? indices[c->first] : c->first].x, p->vertices[indices ? indices[c->first] : c->first].y,
                p->vertices[indices ? indices[c->first + 2] : c->first + 2].x, p->vertices[indices ? indices[c->first + 2] : c->first + 2].y,
                flags, c->blend_key, c->blend_fix, c->color_mask, c->depth_key);
        }
        static int skip = -1;
        if (skip < 0) skip = getenv("DHD_VITA_NO_CONVERT") != NULL;
        if (skip) return;
    }
    if (textured && c->texture_surface >= 0) {
        const Surface *from = before ? before : &drawing->surface[c->texture_surface];
        if (!from->memory || from->depth) { counts.zreads++; return; }
        want.tex = self ? spare.tex : from->tex;
        sampler(1, 1, (flags & F_LINEAR) != 0, 0);
        float w = self ? spare.w : from->w, h = self ? spare.h : from->h;
        su = k->tex_size[0] / w; sv = k->tex_size[1] / h;
        tu = k->tex_offset[0] / w; tv = k->tex_offset[1] / h;
    } else if (textured && t) {
        View v = {.look = look, .linear = (flags & F_LINEAR) != 0,
                  .mips = !hud && flags & F_MESH && flags & F_LINEAR && (c->depth_key & 3) >= 2 && mips_wanted()};
        uint32_t w = k->tex_size[0] < t->w ? k->tex_size[0] : t->w, h = k->tex_size[1] < t->h ? k->tex_size[1] : t->h;
        axis(k->wrap[0], k->region[0], k->region[1], w, &v.x, &v.w, &v.wrap_u);
        axis(k->wrap[1], k->region[2], k->region[3], h, &v.y, &v.h, &v.wrap_v);
        su = (float)k->tex_size[0] / v.w; sv = (float)k->tex_size[1] / v.h;
        const DhdrTexture *sharp = c->replacement;   /* the font's (font_sharp.c) or a pack's (texpack.c), the same picture some times larger */
        uint32_t finer = 1;
        const uint32_t larger = sharp ? sharp->w / t->w : 0;
        if (larger && sharp->w == t->w * larger && sharp->h == t->h * larger) {
            const View big = {.x = v.x * larger, .y = v.y * larger, .w = v.w * larger, .h = v.h * larger, .look = v.look,
                              .wrap_u = v.wrap_u, .wrap_v = v.wrap_v, .linear = 1,
                              .mips = sharp->levels && v.w * larger == sharp->w && v.h * larger == sharp->h};
            bind_view(c->replacement, &big);
            finer = larger;
        } else bind_view(t, &v);
        if (hd_on && !hud && flags & F_MESH && flags & F_LINEAR && (c->depth_key & 3) >= 2) {
            hd_size[0] = v.w * finer; hd_size[1] = v.h * finer;
            hd_size[2] = !v.wrap_u && !v.wrap_v && !skin_of(k);
        }
        if (v.wrap_u) tu = -(float)v.x / v.w;
        if (v.wrap_v) tv = -(float)v.y / v.h;
    } else {
        if (textured) return;   /* a conversion with no decoded texture under it */
        want.tex = white.tex;
    }

    float box[4] = {c->scissor[0] > 0 ? c->scissor[0] : 0, c->scissor[1] > 0 ? c->scissor[1] : 0,
                    c->scissor[2] < (int)s->w ? c->scissor[2] : s->w, c->scissor[3] < (int)s->h ? c->scissor[3] : s->h};
    if (box[2] <= box[0] || box[3] <= box[1]) return;
    /* A whole-screen scissor is the target's own edge: the GPU cuts there (the rows under it are nobody's). */
    if (box[0] == 0) box[0] = -1e5f;
    if (box[1] == 0) box[1] = -1e5f;
    if (box[2] >= s->w) box[2] = 1e5f;
    if (box[3] >= (c->scissor[2] >= 640 ? 448 : s->h)) box[3] = 1e5f;
    if (!raw_ready) { counts.no_room++; return; }

    /* the vertices, in GS units over the shader's (dhd_render.h DhdrVertex; native.wgsl combine) */
    float unit = by_alpha || flags & F_PREMULTIPLIED ? 128 : 255;
    int alpha_apart = unit == 128 && mask & 8;   /* a colour blended on As leaves with alpha As / 128; the target keeps As / 255 */
    const int as_colour = (flags & F_AS_COLOUR) != 0;
    float rgb = textured ? tfx == 1 ? 0 : 1 / 128.0f : 1 / 255.0f;
    float alpha = !tcc ? 1 / unit : flags & F_TEXA ? k->texa_alpha / 128 / unit : 255 / 128.0f / unit;
    float whole = tcc && tfx == 1 ? (flags & F_TEXA ? k->texa_alpha : 255) / unit : 0;   /* the texel's alpha alone */
    /* a colour is its bytes times by plus add, but for the few forms where all four are its alpha */
    const float set_alpha = fixed ? clamp1(c->blend_fix / 128.0f) : whole;
    float by[4] = {rgb, rgb, rgb, set_alpha ? 0 : alpha}, add[4] = {rgb ? 0 : 1, rgb ? 0 : 1, rgb ? 0 : 1, set_alpha};
    if (as_colour) {   /* rgb is the alpha: over 128, and through a texture times its 255 / 128 */
        by[0] = by[1] = by[2] = textured ? 255 / 16384.0f : 1 / 128.0f;
        add[0] = add[1] = add[2] = 0;
    }

    int test = c->depth_key & 3, writes = (c->depth_key & 4) != 0;
    static const SceGxmDepthFunc compare[4] = {SCE_GXM_DEPTH_FUNC_NEVER, SCE_GXM_DEPTH_FUNC_ALWAYS, SCE_GXM_DEPTH_FUNC_GREATER_EQUAL, SCE_GXM_DEPTH_FUNC_GREATER};
    const float uv[4] = {su, sv, tu, tv};
    const uint32_t base = emulated ? raw_base[c - p->commands] : 0;
    float tests[2] = {7, 0};
    if (!fixed) alpha_values(k, unit, tests);
    const SceGxmBlendFunc how = op == 2 ? SCE_GXM_BLEND_FUNC_SUBTRACT : op == 3 ? SCE_GXM_BLEND_FUNC_REVERSE_SUBTRACT : SCE_GXM_BLEND_FUNC_ADD;
    if (hud) {
        HudDraw d = {.command = *c, .base = base, .tex = want.tex, .op = how, .src = factor(src), .dst = factor(dst), .blend = (key & 1) != 0, .mask = mask,
                     .as_colour = as_colour, .uv = {su, sv, tu, tv}, .tests = {tests[0], tests[1]}};
        memcpy(d.box, box, sizeof box); memcpy(d.by, by, sizeof by); memcpy(d.add, add, sizeof add);
        if (hud_keep(c->target, &d)) { counts.draws++; return; }
        hud_settle(c->target);
        want.tex = d.tex;
        aim(c->target, c->depth);
    }
    set_depth(c->depth_key != 0, compare[test], writes);
    set_blend((key & 1) != 0, how, factor(src), factor(dst), alpha_apart ? mask & 7 : mask);
    draw_mesh(c, base, box, uv, by, add, as_colour, tests);
    counts.draws++;
    if (!alpha_apart) return;

    /* The further pass touches the pixels the first one wrote: those whose Z it left there. */
    if (c->depth_key && writes) set_depth(1, SCE_GXM_DEPTH_FUNC_EQUAL, 0);
    else set_depth(c->depth_key != 0, compare[test], 0);
    set_blend(0, 0, 0, 0, 8);
    by[3] *= 128 / 255.0f; add[3] *= 128 / 255.0f;
    alpha_values(k, 255, tests);
    draw_mesh(c, base, box, uv, by, add, as_colour, tests);
}

/* A rectangle of a surface into another (or itself), or pixels into one. */
static void copy(const DhdrCommand *c)
{
    if (c->target < 0 || !drawing->surface[c->target].memory || drawing->surface[c->target].depth || c->w <= 0 || c->h <= 0) return;
    const float w = c->w, h = c->h;
    if (c->kind == DHDR_CMD_IMPORT) {
        Picture pixels = {0};
        if (picture_put(&pixels, c->pixels, c->w, c->h)) {
            aim(c->target, -1);
            want.tex = pixels.tex;
            sampler(1, 1, 0, 0);
            copy_quad(c->x, c->y, c->x + w, c->y + h, 0, 0, 1, 1);
        }
        block_later(pixels.memory, scene_now);
        return;
    }
    if (c->source < 0) return;
    const Surface *from = &drawing->surface[c->source];
    if (!from->memory || from->depth) { counts.zreads++; return; }
    if (c->source == c->target) { if (!spare_copy(from)) return; from = &spare; }
    aim(c->target, -1);
    want.tex = from->tex;
    sampler(1, 1, 0, 0);
    copy_quad(c->x, c->y, c->x + w, c->y + h, c->sx / (float)from->w, c->sy / (float)from->h, (c->sx + w) / from->w, (c->sy + h) / from->h);
}

int dhdr_native_picture_indexed(DhdrNative *n, const DhdrPicture *p, const uint32_t *indices, uint32_t index_count,
                                DhdrPictureResult *out)
{
    static unsigned pictures;
    start();
    const uint64_t began = now_us(), waited = gpu_waited;
    blocks_due(gpu_drawn());
    bury();
    memset(out, 0, sizeof *out);
    drawing = n;
    ring_now = (ring_now + 1) % RINGS;
    gpu_wait(ring[ring_now].used);
    quads_now = 0;
    bound_target = bound_depth = -2;
    forget_skins();
    z_pages(p);
    hud_begin(p);
    raw_upload(p, indices, index_count);
    const char *pattern = getenv("DHD_VITA_PATTERN");
    for (uint32_t i = 0; i < p->command_count && !(pattern && *pattern == '2'); i++) {
        const DhdrCommand *c = &p->commands[i];
        vita_drawing_at = 1 + i;
        if (c->kind == DHDR_CMD_DRAW) draw(p, c, indices, index_count);
        else if (c->kind == DHDR_CMD_ALPHA_UPLOAD) counts.alpha++;
        else copy(c);
    }
    if (p->movie_on) {
        n->display = picture_put(&n->movie, p->movie, p->movie_width, p->movie_height) ? -3 : -1;
        out->shown = 1; out->display_width = p->movie_width; out->display_height = p->movie_height;
    } else if (p->display_surface != -1) {
        n->display = p->display_surface;
        if (n->display >= 0) shown_surfaces |= 1ull << n->display;
        memcpy(n->shown, p->display, sizeof n->shown);
        out->shown = 1; out->display_width = p->display[5]; out->display_height = p->display[6];
    }
    out->draws = p->command_count;
    if (++pictures <= 5 || pictures % 60 == 0) {
        say("vita gxm: picture %u, %u commands, %u vertices, display %d; so far %u draws; not drawn: %u conversions, %u Z reads, "
            "%u alpha uploads; %u meshes, %u read their target, %u highlight, %u without room, HUD %u on the screen %u not; %u textures with smaller levels, %u us each", pictures, (unsigned)p->command_count,
            (unsigned)p->vertex_count, (int)p->display_surface, (unsigned)counts.draws, (unsigned)counts.conversions,
            (unsigned)counts.zreads, (unsigned)counts.alpha, (unsigned)counts.meshes, (unsigned)counts.bound_self,
            (unsigned)counts.highlight, (unsigned)counts.no_room, hud_direct, hud_into_surface, mips_made, mips_made ? mips_us / mips_made : 0);
    }
    spent[2] += gpu_waited - waited;
    spent[0] += now_us() - began - (gpu_waited - waited);
    return 1;
}
int dhdr_native_picture(DhdrNative *n, const DhdrPicture *p, DhdrPictureResult *out)
{
    return dhdr_native_picture_indexed(n, p, NULL, 0, out);
}

/* ---- on the screen ---- */

DhdrSurface *dhdr_surface_create(const DhdrWindow *w, uint32_t flags) { (void)w; (void)flags; return calloc(1, sizeof(DhdrSurface)); }
void dhdr_surface_destroy(DhdrSurface *s) { free(s); }
uint32_t dhdr_surface_usage(const DhdrSurface *s) { (void)s; return 0; }
void dhdr_surface_counter(DhdrSurface *s, int on, int server, int race, int riders, double seconds)
{
    (void)s; (void)on; (void)server; (void)race; (void)riders; (void)seconds;
}
void dhdr_surface_touch(DhdrSurface *s, const float *items, uint32_t count, float w, float h) { (void)s; (void)items; (void)count; (void)w; (void)h; }
/* DHD_VITA_LOOK=n: every n pictures what the screen shows, a quarter of its pixels, in screen-<k>.raw (480 x 272
   RGBA; the last four), so that a console can be looked at over FTP. */
static void look(void)
{
    static int every = -1;
    static unsigned pictures, shots;
    if (every < 0) { const char *v = getenv("DHD_VITA_LOOK"); every = v ? atoi(v) : 0; }
    if (!every || ++pictures % every) return;
    SceDisplayFrameBuf shown = {.size = sizeof shown};
    static uint32_t line[SCREEN_W / 2];
    char path[64];
    if (sceDisplayGetFrameBuf(&shown, SCE_DISPLAY_SETBUF_NEXTFRAME) < 0 || !shown.base) return;
    snprintf(path, sizeof path, "ux0:data/downhill/screen-%u.raw", shots++ % 4);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    for (unsigned y = 0; y < shown.height; y += 2) {
        for (unsigned x = 0; x < SCREEN_W / 2; x++) line[x] = ((const uint32_t *)shown.base)[y * shown.pitch + x * 2];
        fwrite(line, sizeof line, 1, f);
    }
    fclose(f);
}
void dhdr_surface_present(DhdrSurface *s)
{
    (void)s;
    uint64_t t = now_us();
    static uint32_t last;   /* the scene the picture before ended with */
    gpu_late += (int32_t)(gpu_drawn() - last) < 0;
    static unsigned swaps;
    static int hold = -1;   /* DHD_VITA_HOLD=n: the n-th picture stays, for the same scene drawn by two settings */
    if (hold < 0) { const char *v = getenv("DHD_VITA_HOLD"); hold = v ? atoi(v) : 0; }
    screen_quiet = (int)swaps + 4 < hold && swaps % 64;
    vita_drawing_at = 0x20000;
    screen_swap();
    last = scene_now - 1;
    vita_drawing_at = 0;
    if (++swaps == 8) test_read();
    look();
    if (hold && swaps == (unsigned)hold) { say("vita hold: picture %d stays", hold); for (;;) sceKernelDelayThread(1000000); }
    spent[2] += now_us() - t;
    timing();
}

/* ---- How to Play (pc_settings.c): drawn pages (guide/draw.py) over the whole screen, each as two pictures, plain
   and with every control lit; a step shows its parts of the lit one. ---- */
#include "guide_pages.h"
static _Atomic int guide_asked = -2;   /* set by the game's thread */
int host_service_guide_page(int page)
{
    if (page > -2) page = (page + GUIDE_PAGES) % GUIDE_PAGES;
    guide_asked = page;
    return page;
}
static int guide_load(Picture *to, int page, int lit)
{
    char path[40];
    snprintf(path, sizeof path, "app0:guide/%d%c.png", page, "ab"[lit]);
    png_image image = {.version = PNG_IMAGE_VERSION};
    void *pixels = NULL;
    int ok = png_image_begin_read_from_file(&image, path);
    if (ok) {
        image.format = PNG_FORMAT_RGBA;
        ok = image.width == SCREEN_W && image.height == SCREEN_H && (pixels = malloc(PNG_IMAGE_SIZE(image))) &&
             png_image_finish_read(&image, NULL, pixels, 0, NULL);
    }
    if (ok) ok = picture_put(to, pixels, SCREEN_W, SCREEN_H);
    else say("vita guide: %s not shown: %s", path, image.message);
    png_image_free(&image);
    free(pixels);
    return ok;
}
static void guide_drop(Picture picture[GUIDE_PAGES][2], int keep)
{
    for (int p = 0; p < GUIDE_PAGES; p++) {
        if (p == keep) continue;
        for (int i = 0; i < 2; i++) {
            if (!picture[p][i].memory) continue;
            block_later(picture[p][i].memory, scene_now);
            picture[p][i].memory = NULL;
        }
    }
}
static void guide_draw(void)
{
    static Picture picture[GUIDE_PAGES][2];
    static int shown = -1, good;
    static uint64_t began;
    const int page = guide_asked;
    if (page < 0) {
        if (shown >= 0) guide_drop(picture, -1);
        shown = -1;
        return;
    }
    if (shown != page) {
        good = picture[page][0].memory && picture[page][1].memory;
        if (!good) {
            good = guide_load(&picture[page][0], page, 0) && guide_load(&picture[page][1], page, 1);
            if (!good) {   /* low GPU memory mid-race: free other cached pages and retry once */
                guide_drop(picture, -1);
                good = guide_load(&picture[page][0], page, 0) && guide_load(&picture[page][1], page, 1);
            }
        }
        shown = page;
        began = now_us();
        say("vita guide: page %d", page);
    }
    if (!good) return;
    project(SCREEN_W, SCREEN_H);
    want.tex = picture[page][0].tex;
    sampler(1, 1, 0, 0);
    copy_quad(0, 0, SCREEN_W, SCREEN_H, 0, 0, 1, 1);
    int whole = 0, i = 0;
    for (int k = 0; k < GUIDE_STEPS; k++) whole += guide_step[page][k].fields;
    int at = (int)((now_us() - began) * 60 / 1000000 % (unsigned)whole);
    while (at >= guide_step[page][i].fields) at -= guide_step[page][i++].fields;
    want.tex = picture[page][1].tex;
    sampler(1, 1, 0, 0);
    for (int k = 0; k < GUIDE_AREAS; k++) {
        const short *a = guide_step[page][i].area[k];
        if (a[2]) copy_quad(a[0], a[1], a[0] + a[2], a[1] + a[3], (float)a[0] / SCREEN_W, (float)a[1] / SCREEN_H,
                            (float)(a[0] + a[2]) / SCREEN_W, (float)(a[1] + a[3]) / SCREEN_H);
    }
}

int dhdr_native_present(DhdrNative *n, DhdrSurface *s, const DhdrPresentRect *r)
{
    (void)s;
    uint64_t began = now_us();
    start();
    if (n->display == -1) return 0;
    vita_drawing_at = 0x10000;
    screen_aim();
    bound_target = bound_depth = -2;
    forget_skins();
    project(SCREEN_W, SCREEN_H);
    fill(SCREEN_W, SCREEN_H, getenv("DHD_VITA_PATTERN") ? 0.3f : 0, 1);
    float x = r->rect[0], y = r->rect[1], w = r->rect[2], h = r->rect[3], u0 = 0, v0 = 0, u1 = 1, v1 = 1, texel[2] = {0, 0};
    if (n->display == -3) want.tex = n->movie.tex;
    else {
        if (n->display < 0 || !n->surface[n->display].memory || n->surface[n->display].depth) { spent[1] += now_us() - began; return 1; }
        const Surface *from = &n->surface[n->display];
        const uint32_t *d = n->shown;   /* native.wgsl native_scanout: origin 3, 4; size 5, 6; row shift 7 */
        u0 = (float)d[3] / from->w; v0 = (float)d[4] / from->h;
        u1 = u0 + (float)d[5] / from->w; v1 = v0 + (float)(d[6] >> d[7]) / from->h;
        want.tex = from->tex;
        if (smooth_on && scene_begun >> n->display & 1 && !(hud_plain >> n->display & 1)) { texel[0] = 1.0f / from->w; texel[1] = 1.0f / from->h; }
    }
    sampler(1, 1, 1, 0);
    if (texel[0]) smooth_quad(x, y, x + w, y + h, u0, v0, u1, v1, texel);
    else copy_quad(x, y, x + w, y + h, u0, v0, u1, v1);
    const int hud = n->display >= 0 ? hud_of(n->display) : -1;
    if (hud >= 0) {   /* the surface's pixels to the screen's */
        const Surface *from = &n->surface[n->display];
        const float across = w / ((u1 - u0) * from->w), down = h / ((v1 - v0) * from->h);
        const float m[16] = {2 * across / SCREEN_W, 0, 0, 2 * (x - u0 * from->w * across) / SCREEN_W - 1,
                             0, 2 * down / SCREEN_H, 0, 2 * (y - v0 * from->h * down) / SCREEN_H - 1, 0, 0, 2, -1, 0, 0, 0, 1};
        memcpy(projection, m, sizeof projection);
        hud_play(hud, 7);
    }
    guide_draw();
    if (getenv("DHD_VITA_PATTERN")) {   /* PATTERN: each surface small along the top, and white, over grey */
        for (int i = 0; i < SURFACES; i++)
            if (n->surface[i].memory && !n->surface[i].depth) {
                want.tex = n->surface[i].tex;
                sampler(1, 1, 0, 0);
                copy_quad(10 + i * 110, 10, 110 + i * 110, 90, 0, 0, 1, 1);
            }
        want.tex = white.tex;
        copy_quad(10, 500, 110, 540, 0, 0, 1, 1);
    }
    spent[1] += now_us() - began;
    return 1;
}

int dhdr_native_read_begin(DhdrNative *n, uint32_t *w, uint32_t *h) { (void)n; *w = *h = 0; return 0; }
int dhdr_native_read_finish(DhdrNative *n, uint32_t *pixels) { (void)n; (void)pixels; return 0; }
int dhdr_native_surface_read_begin(DhdrNative *n, uint32_t i, const uint32_t rect[4], uint32_t size[2])
{
    (void)n; (void)i; (void)rect; size[0] = size[1] = 0;
    return 0;
}
int dhdr_native_surface_read_finish(DhdrNative *n, uint32_t *pixels) { (void)n; (void)pixels; return 0; }
int dhdr_native_zread_start(DhdrNative *n, uint32_t i, const uint32_t rect[4], uint64_t tag) { (void)n; (void)i; (void)rect; (void)tag; return 0; }
int dhdr_native_zread_take(DhdrNative *n, uint32_t *out, uint32_t cap, uint32_t rect[4], uint64_t *tag)
{
    (void)n; (void)out; (void)cap; (void)rect; (void)tag;
    return 0;
}

/* ---- the Exact renderer: compute shaders, which the GPU does not have. DHD_RENDER is always native, but
   gpu_rust.c makes one under it all the same: an object that takes everything and answers nothing. ---- */
struct DhdrExact { int unused; };

DhdrExact *dhdr_exact_create(uint32_t flags) { (void)flags; return calloc(1, sizeof(DhdrExact)); }
void dhdr_exact_destroy(DhdrExact *x) { (void)x; }
void dhdr_exact_write(DhdrExact *x, uint32_t b, uint32_t at, const void *data, uint32_t n) { (void)x; (void)b; (void)at; (void)data; (void)n; }
void dhdr_exact_copy(DhdrExact *x, uint32_t a, uint32_t at, uint32_t b, uint32_t to, uint32_t n) { (void)x; (void)a; (void)at; (void)b; (void)to; (void)n; }
void dhdr_exact_batch(DhdrExact *x, uint32_t at, uint32_t gx, uint32_t gy) { (void)x; (void)at; (void)gx; (void)gy; }
void dhdr_exact_record(DhdrExact *x, uint32_t p, uint32_t w, uint32_t h) { (void)x; (void)p; (void)w; (void)h; }
void dhdr_exact_submit(DhdrExact *x) { (void)x; }
int dhdr_exact_read_begin(DhdrExact *x, uint32_t b, const uint32_t want[16]) { (void)x; (void)b; (void)want; return 0; }
int dhdr_exact_read_finish(DhdrExact *x, uint32_t b, const uint32_t want[16], void *image) { (void)x; (void)b; (void)want; (void)image; return 0; }
int dhdr_exact_capture_begin(DhdrExact *x, uint32_t *w, uint32_t *h) { (void)x; *w = *h = 0; return 0; }
int dhdr_exact_capture_finish(DhdrExact *x, uint32_t *pixels) { (void)x; (void)pixels; return 0; }
void dhdr_exact_stats(const DhdrExact *x, DhdrExactStats *out) { (void)x; memset(out, 0, sizeof *out); }
int dhdr_present_exact(DhdrSurface *s, DhdrExact *x, const uint32_t *pixels, uint32_t w, uint32_t h, uint32_t ww, uint32_t wh)
{
    (void)s; (void)x; (void)pixels; (void)w; (void)h; (void)ww; (void)wh;
    return 0;
}
