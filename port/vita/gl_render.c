/* The native renderer's GPU half (dhd_render.h, dhd_render_ext.h) on vitaGL (finding 299): what
   port/render/src/native does with wgpu, which the Vita does not have. One program (shaders/README.md):
   texel times vertex colour, then an alpha test; the rest of the GS's pixel is made from its blending,
   from copies of a texture (region wrap, opaque alpha) and from further passes (alpha channel, fog).
   Only the native render thread calls GL; textures are created anywhere and uploaded when first drawn.
   shortcut: no GS floor() steps, colour conversions, Z reads or alpha uploads (counted in the log);
   they need shaders of our own, for which libshacccg.suprx must compile them once. */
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
#include <psp2/display.h>
#include <psp2/gxm.h>
#include <vitaGL.h>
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

/* A copy of (a part of) a texture as the GPU has it. */
typedef struct View {
    struct View *next;
    GLuint name;
    uint32_t x, y, w, h;
    uint8_t look, wrap_u, wrap_v, linear;   /* wrap_*: 0 repeat, 1 clamp */
    uint8_t mips;                           /* asked for: 1; as made: 1 + its smaller levels (mipmaps.inc) */
} View;
/* A picture of at most 256 colours keeps a byte a pixel after its palette (nearly all of the game's), another its pixels. */
struct DhdrTexture { int references, indexed; uint32_t w, h; View *views; uint32_t pixels[]; };
/* with: a Z surface's frame for each colour surface drawn with it */
typedef struct Surface { GLuint texture, frame, with[SURFACES]; uint32_t w, h, scale, depth; } Surface;
struct DhdrNative { Surface surface[SURFACES]; int display; uint32_t shown[12]; GLuint movie; uint32_t movie_w, movie_h; };
struct DhdrSurface { int unused; };
typedef struct Corner { float x, y, z, w, u, v, f, r, g, b, a; } Corner;

static GLuint program, white, spare_name, spare_frame;
static GLuint smooth;                 /* shaders/smooth_f.cg, the race's picture on the screen; DHD_VITA_SMOOTH=0: none */
static GLint smooth_wvp, smooth_texel;
static uint32_t spare_w, spare_h;
static GLint at_position, at_uv, at_colour, u_wvp, u_texmat, u_cut, u_test, u_env, u_fog_colour;
static float scene_fog_colour[4];
static int scene_fog_valid;
/* The meshes' own programs (shaders/mesh_*.cg; skin_v.cg for a posed or lit object; mesh_opaque_f.cg without
   discard so SGX543 keeps TBDR HSR), drawn with sceGxm itself: vitaGL has the scene, the textures and the memory, and its
   own way took about 25 us of CPU a draw. The uniforms are kept here as their buffer has them, a place in words each (-1: none). */
enum { VERTEX_WORDS = 640, FRAGMENT_WORDS = 16, BLENDS = 24 };
struct MeshShader {
    SceGxmShaderPatcherId fragment_id;
    const SceGxmProgram *vertex_gxp;
    SceGxmVertexProgram *vertex;
    struct { uint32_t key; SceGxmFragmentProgram *made; } blends[BLENDS];
    uint32_t blend_count, vertex_bytes, fragment_bytes, stride;
    int wvp, box, texmat, place, fog, by, add, look, object, tint, shift, light, lamp, base, shine, bones;
    int cut, test, fog_colour;
    float v[VERTEX_WORDS], f[FRAGMENT_WORDS];
    const GsMeshSkin *last_skin;
};
static struct MeshShader mesh, mesh_opaque, skin, skin_opaque, flat;
static int flat_on;            /* what is no mesh goes to the GPU as it is too (flat_v.cg); DHD_VITA_FLAT=0: draw() works it out */
static int emulated = 1;       /* until test_read says otherwise: Vita3K, which shows the CPU nothing of what its GPU drew */
static float projection[16];   /* the target's, as project left it */
static uint32_t projection_gen, program_wvp_gen;
static struct {
    GLuint program, tex, vbo, ebo;
    int depth_test, depth_mask, blend, color_mask, cull;
    GLenum depth_func, blend_op, blend_src, blend_dst;
} gls;
static int gl_timers = -1;
/* vitaGL's own, in none of its headers: its scene for the frame buffer bound, and what it takes for set already */
extern SceGxmContext *gxm_context;
extern SceGxmShaderPatcher *gxm_shader_patcher;
extern GLboolean dirty_vert_unifs, dirty_frag_unifs;
void sceneReset(void);
void vgl_draw_state_cache_reset(void);
void *vglReserveUniformCircularPoolBuffer(uint32_t size);
static unsigned scenes;        /* begun so far: a new one has nothing set */
static struct {                /* what the scene has from draw_mesh */
    const struct MeshShader *shader;
    const void *fragment, *stream;
    SceGxmTexture tex;
    unsigned scene;
} set;
static struct { uint32_t draws, conversions, zreads, alpha, meshes, gpu, bound_self, highlight, no_room; } counts;

static void gl_state_reset(void)
{
    gls.program = gls.tex = gls.vbo = gls.ebo = 0;
    gls.depth_test = gls.depth_mask = gls.blend = gls.color_mask = gls.cull = -1;
    gls.depth_func = gls.blend_op = gls.blend_src = gls.blend_dst = 0;
    scene_fog_valid = 0;
    mesh.last_skin = mesh_opaque.last_skin = skin.last_skin = skin_opaque.last_skin = NULL;
}
static void use_program(GLuint p)
{
    if (gls.program != p) { glUseProgram(p); gls.program = p; }
    if (p == program && program_wvp_gen != projection_gen) {
        glUniform4fv(u_wvp, 4, projection);
        program_wvp_gen = projection_gen;
    }
}
static void bind_tex(GLuint name) { if (gls.tex != name) { glBindTexture(GL_TEXTURE_2D, name); gls.tex = name; } }
static void bind_vbo(GLuint b) { if (gls.vbo != b) { glBindBuffer(GL_ARRAY_BUFFER, b); gls.vbo = b; } }
static void bind_ebo(GLuint b) { if (gls.ebo != b) { glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, b); gls.ebo = b; } }
static void set_depth(int on, GLenum func, int write)
{
    if (gls.depth_test != on) { if (on) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST); gls.depth_test = on; }
    if (on && gls.depth_func != func) { glDepthFunc(func); gls.depth_func = func; }
    if (gls.depth_mask != write) { glDepthMask(write ? GL_TRUE : GL_FALSE); gls.depth_mask = write; }
}
static void set_blend(int on, GLenum op, GLenum src, GLenum dst)
{
    if (gls.blend != on) { if (on) glEnable(GL_BLEND); else glDisable(GL_BLEND); gls.blend = on; }
    if (!on) return;
    if (gls.blend_op != op) { glBlendEquationSeparate(op, GL_FUNC_ADD); gls.blend_op = op; }
    if (gls.blend_src != src || gls.blend_dst != dst) {
        glBlendFuncSeparate(src, dst, GL_ONE, GL_ZERO);
        gls.blend_src = src; gls.blend_dst = dst;
    }
}
static void set_color_mask(unsigned mask)
{
    if (gls.color_mask != (int)mask) {
        glColorMask(mask & 1, mask >> 1 & 1, mask >> 2 & 1, mask >> 3 & 1);
        gls.color_mask = (int)mask;
    }
}
static void set_cull(int on)
{
    if (gls.cull != on) { if (on) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE); gls.cull = on; }
}

static void say(const char *format, ...)
{
    char line[480];
    va_list args;
    va_start(args, format);
    int n = vsnprintf(line, sizeof line, format, args);
    va_end(args);
    if (n > 0) dhd_host_log(line, n < (int)sizeof line ? (size_t)n : sizeof line - 1);
}

/* ---- where a picture's time goes: a line every 3 s, each thread's busy ms a picture ---- */

extern void graphics_wait_seconds(double out[3]);
extern void host_log_drain(void);
extern void vita_clocks(int out[4]);   /* host_vita.c */
static uint64_t spent[6];   /* us drawing, presenting, in the swap; of drawing: gather, vertices, GL */
static uint64_t now_us(void) { return sceKernelGetProcessTimeWide(); }
/* What holds the frame rate back, in the words a reader looks for, and each core's load. t: ms a picture whole, of
   the game, vu, gs and drawing threads, and of waiting for the display. */
static void limit(const double t[6], double sound, const double load[4], unsigned gl_free, unsigned heap)
{
    static const char *const names[] = {"", "game", "vu", "gs", "drawing"};
    const double budget = 1e3 / 30;
    int most = 1;
    for (int i = 2; i < 5; i++) if (t[i] > t[most]) most = i;
    char why[160];
    if (t[0] <= budget * 1.05) snprintf(why, sizeof why, "[not bound: 30 fps reached]");
    else if (gl_free < 2) snprintf(why, sizeof why, "[VMEM-bound: %u MiB of graphics memory left]", gl_free);
    else if (heap > 150) snprintf(why, sizeof why, "[RAM-bound: %u of the heap's 160 MiB used]", heap);
    else if (t[5] > t[0] / 4) snprintf(why, sizeof why, "[GPU-bound: %.1f ms waiting for it]", t[5]);
    else if (t[most] > t[0] * 0.85) snprintf(why, sizeof why, "[CPU-bound: the %s thread takes %.1f ms, 30 fps gives it %.1f]", names[most], t[most], budget);
    else snprintf(why, sizeof why, "[CPU-bound: threads wait for each other, the %s one longest at %.1f ms]", names[most], t[most]);
    char cores[80] = "not known";
    if (load[0] >= 0) snprintf(cores, sizeof cores, "%.0f %.0f %.0f %.0f %%", load[0], load[1], load[2], load[3]);
    say("vita limit: %s; cores busy %s; sound %.1f ms a picture", why, cores, sound);
}

/* vitaGL asks the system for a block for each small piece that its own pools have no room for, the system refuses, and
   that takes long: 1.6 s of a race's first 35 (finding 299). Refused once, it is not asked for a second. */
static uint32_t asked_blocks[4];   /* times, refused, spared, microseconds */
static uint32_t asked_last[2];     /* the last one's bytes and who wanted it */
void *__real_vgl_memalign(size_t alignment, size_t size, vglMemType type);
__attribute__((used)) void *__wrap_vgl_memalign(size_t alignment, size_t size, vglMemType type)
{
    static uint64_t until;
    if (type != VGL_MEM_SLOW) return __real_vgl_memalign(alignment, size, type);
    const uint64_t start = sceKernelGetProcessTimeWide();
    if (start < until) { asked_blocks[2]++; return NULL; }
    void *const got = __real_vgl_memalign(alignment, size, type);
    const uint64_t end = sceKernelGetProcessTimeWide();
    if (!got) until = end + 1000000;
    asked_blocks[0]++; asked_blocks[1] += !got; asked_blocks[3] += (uint32_t)(end - start);
    asked_last[0] = size; asked_last[1] = (uint32_t)(uintptr_t)__builtin_return_address(0);
    return got;
}


static unsigned patched_asked[2], patched_missed[2];   /* the shader patcher's cache, below */
uint32_t vita_handoff_us;   /* us the gs thread waited for this one to take a picture (native_core.inc) */
static float detail_least = 1, detail_most = 1, detail_sum;   /* since the log's last line */
/* 30 fps gives every thread 33.3 ms. When the longest of game, vu and gs comes near, objects take their far detail nearer (vu0_native.c
   vita_detail), and get it back when there is time to spare. Eight pictures a look. Runs on the frame clock stay as they are;
   DHD_VITA_DETAIL=1..16 keeps one value; DHD_VITA_LOAD=N takes the times N-fold, to see it work where the scene is no load. */
static void detail_for_load(void)
{
    enum { LOOK = 8 };
    static const float MOST = 9;
    static int on = -1;
    static float by = 1;
    static unsigned at;
    static uint64_t since;
    static double before[3];
    static uint32_t handoff_before;
    static uint64_t ran;
    static float load = 1;
    extern int vita_thread_cpu(uint64_t us[5], int cpu[5]);
    extern float vita_detail;
    if (on < 0) {
        const char *set = getenv("DHD_VITA_DETAIL"), *clock = getenv("DHD_FRAME_CLOCK");
        on = !set && !(clock && atoi(clock));
        if (getenv("DHD_VITA_LOAD")) load = atof(getenv("DHD_VITA_LOAD"));
        if (set && atof(set) >= 1) { by = atof(set); __atomic_store(&vita_detail, &by, __ATOMIC_RELAXED); }
    }
    if (on && ++at >= LOOK) {
        const uint64_t now = now_us();
        const uint32_t handoff = __atomic_load_n(&vita_handoff_us, __ATOMIC_RELAXED);
        double wait[3], longest = 0;
        graphics_wait_seconds(wait);
        uint64_t run[5];
        int cpu[5];
        vita_thread_cpu(run, cpu);
        longest = (run[0] - ran) / 1e3 / LOOK;   /* the game's own work: what is no wait of its queues has the pause before a picture too */
        ran = run[0];
        for (int i = 1; i < 3; i++) {
            double ms = (now - since) / 1e3 - (wait[i] - before[i]) * 1e3;
            if (i == 2) ms -= (uint32_t)(handoff - handoff_before) / 1e3;
            longest = fmax(longest, ms / LOOK);
            before[i] = wait[i];
        }
        longest *= load;
        handoff_before = handoff;
        if (since && longest < 80) {   /* above: loading or a stall, not the scene */
            if (longest > 30.5) by *= fmin(longest / 29.5 * (longest / 29.5), 1.6);
            else if (longest < 27.5) by *= 0.95f;
            by = fminf(fmaxf(by, 1), MOST);
            __atomic_store(&vita_detail, &by, __ATOMIC_RELAXED);
        }
        since = now; at = 0;
    }
    detail_least = fminf(detail_least, by); detail_most = fmaxf(detail_most, by); detail_sum += by;
}

static void timing(void)
{
    static uint64_t since, before[6];
    static double waited[3];
    static unsigned pictures;
    static int mem_stats = -1;
    detail_for_load();
    uint64_t now = now_us();
    pictures++;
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
    /* mallinfo() and vglMemFree(VGL_MEM_ALL) walk fragmented heap/mspace lists in O(N) (up to 1.5 s each on long sessions). */
    const unsigned gl_total = (unsigned)(vglMemTotal(VGL_MEM_ALL) >> 20);
    const unsigned gl_free = mem_stats ? (unsigned)(vglMemFree(VGL_MEM_ALL) >> 20) : gl_total;
    const unsigned gl_used = mem_stats && gl_total >= gl_free ? gl_total - gl_free : 0;
    const unsigned heap_mb = mem_stats ? (unsigned)(mallinfo().uordblks >> 20) : 0;
    if (since)
        say("vita time: %.1f fps, ms a picture: whole %.1f, game %.1f, vu %.1f, gs %.1f, gl draw %.1f (gather %.1f, vertices %.1f, GL %.1f), present %.1f, swap %.1f; draws %u; MiB in use: heap %u, GL %u of %u; MHz %d %d %d %d",
            pictures * 1e3 / wall, wall / pictures, (wall - (wait[0] - waited[0]) * 1e3) / pictures,
            (wall - (wait[1] - waited[1]) * 1e3) / pictures, (wall - (wait[2] - waited[2]) * 1e3) / pictures,
            (spent[0] - before[0]) / 1e3 / pictures, (spent[3] - before[3]) / 1e3 / pictures,
            (spent[4] - before[4]) / 1e3 / pictures, (spent[5] - before[5]) / 1e3 / pictures, (spent[1] - before[1]) / 1e3 / pictures, (spent[2] - before[2]) / 1e3 / pictures,
            (unsigned)counts.draws, heap_mb, gl_used, gl_total, mhz[0], mhz[1], mhz[2], mhz[3]);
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
        limit(t, (sound - sounded) / 1e3 / pictures, load, gl_free, heap_mb);
        if (cpu_known)
            say("vita cpu: ms a picture: game %.1f (c%d), vu %.1f (c%d), gs %.1f (c%d), native %.1f (c%d), sound %.1f (c%d); the game waited %.1f for the sound, gs %.1f for native",
                (run[0] - ran[0]) / 1e3 / pictures, cpu[0], (run[1] - ran[1]) / 1e3 / pictures, cpu[1],
                (run[2] - ran[2]) / 1e3 / pictures, cpu[2], (run[3] - ran[3]) / 1e3 / pictures, cpu[3],
                (run[4] - ran[4]) / 1e3 / pictures, cpu[4], (sound_wait - sound_waited) / 1e3 / pictures, handoff_ms);
        extern uint32_t vita_reads, vita_reads_ahead, vita_reads_wrong, vita_read_us;   /* host_vita.c */
        static uint32_t read_us;
        const uint32_t us = vita_read_us;
        say("vita songs: %u pieces read, %u of them ready ahead, %u wrong; the game waited %.1f ms for them since the last line",
            (unsigned)vita_reads, (unsigned)vita_reads_ahead, (unsigned)vita_reads_wrong, (us - read_us) / 1e3);
        read_us = us;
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
    static uint32_t asked_before[4];
    if (since && (asked_blocks[0] != asked_before[0] || asked_blocks[2] != asked_before[2]))
        say("vita memory: the pools had no room: the system asked %u times (%u refused, %.1f ms), %u times spared; the last %u bytes for %x (__wrap_vgl_memalign is at %x)", asked_blocks[0] - asked_before[0],
            asked_blocks[1] - asked_before[1], (asked_blocks[3] - asked_before[3]) / 1e3, asked_blocks[2] - asked_before[2], (unsigned)asked_last[0], (unsigned)asked_last[1],
            (unsigned)(uintptr_t)__wrap_vgl_memalign);
    memcpy(asked_before, asked_blocks, sizeof asked_blocks);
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
    if (since) say("vita patcher: %u vertex programs asked for a picture, %u fragment; %u and %u searched for", patched_asked[0] / pictures, patched_asked[1] / pictures,
                   patched_missed[0], patched_missed[1]);
    memset(patched_asked, 0, sizeof patched_asked); memset(patched_missed, 0, sizeof patched_missed);
    extern unsigned vita_nodes[2];
    static unsigned nodes[2];
    if (since) say("vita nodes: %u a picture in view, %u of them left out as tiny; detail by %.2f (%.2f to %.2f)", (vita_nodes[0] - nodes[0]) / pictures,
                   (vita_nodes[1] - nodes[1]) / pictures, detail_sum / pictures, detail_least, detail_most);
    detail_least = 1e9f; detail_most = detail_sum = 0;
    memcpy(nodes, vita_nodes, sizeof nodes);
    memcpy(before, spent, sizeof before);
    memcpy(waited, wait, sizeof waited);
    pictures = 0;
    host_log_drain();
    since = now_us();   /* after drain, so a slow log flush can never self-retrigger on the next frame */
}

/* ---- start ---- */

/* glShaderBinary takes vitaGL's own form: how many matrix uniforms (none: ours are arrays of rows), then the GXP. */
static GLuint shader(GLenum kind, const char *path)
{
    static uint32_t data[1024];
    FILE *f = fopen(path, "rb");
    size_t size = f ? fread(data + 1, 1, sizeof data - 4, f) : 0;
    if (f) fclose(f);
    if (!size) { say("vita gl: no shader %s", path); abort(); }
    GLuint s = glCreateShader(kind);
    glShaderBinary(1, &s, 0, data, 4 + size);
    return s;
}

static void upload(const void *pixels, uint32_t w, uint32_t h)
{
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
}

static void memory(const char *when)
{
    SceKernelFreeMemorySizeInfo m = {.size = sizeof m};
    sceKernelGetFreeMemorySize(&m);
    say("vita gl: %s: free user %d KiB, CDRAM %d KiB, phycont %d KiB; pools %u %u %u %u KiB", when, m.size_user >> 10,
        m.size_cdram >> 10, m.size_phycont >> 10, (unsigned)(vglMemTotal(VGL_MEM_RAM) >> 10), (unsigned)(vglMemTotal(VGL_MEM_VRAM) >> 10),
        (unsigned)(vglMemTotal(VGL_MEM_SLOW) >> 10), (unsigned)(vglMemTotal(VGL_MEM_EXTERNAL) >> 10));
}

/* The GPU keeps Z in its tiles: a target drawn to again (after a rider's shadow) has it only when its scene
   loads what the last one stored, and vitaGL asks for the store alone. */
/* A buffer not stored yet is not loaded: its first scene starts from the surface's background. */
static void *stored_z[SURFACES + 1];
static unsigned stored_count;
volatile unsigned vita_drawing_at;   /* for host_vita.c's stall line: 1 + the command, 0x10000 to the screen, 0x20000 the swap, 0x1000000 in a scene's begin */
static int z_was_stored(void *z)
{
    for (unsigned i = 0; i < stored_count; i++) if (stored_z[i] == z) return 1;
    if (stored_count == SURFACES + 1) stored_count = 0;
    stored_z[stored_count++] = z;
    return 0;
}
static void z_noted(const SceGxmDepthStencilSurface *depth);
int __real_sceGxmBeginScene(SceGxmContext *, unsigned, const SceGxmRenderTarget *, const SceGxmValidRegion *, SceGxmSyncObject *,
                            SceGxmSyncObject *, const SceGxmColorSurface *, const SceGxmDepthStencilSurface *);
__attribute__((used)) int __wrap_sceGxmBeginScene(SceGxmContext *context, unsigned flags, const SceGxmRenderTarget *target, const SceGxmValidRegion *region,
                            SceGxmSyncObject *vertex, SceGxmSyncObject *fragment, const SceGxmColorSurface *colour,
                            const SceGxmDepthStencilSurface *depth)
{
    SceGxmDepthStencilSurface kept;
    if (depth) {
        /* DHD_VITA_ZLOAD: 0 never loads, 2 waits for the GPU before it does (the race's stripes on a console) */
        static int load = -1;
        if (load < 0) { const char *v = getenv("DHD_VITA_ZLOAD"); load = v ? atoi(v) : 1; }
        const int again = z_was_stored(depth->depthData) && load;
        /* tiled as the GPU has it, without vitaGL's mask bit, and far away (0: this game's Z grows towards the
           viewer) where nothing was stored. vitaGL's own surface has the same size: whole 32 x 32 tiles of words */
        sceGxmDepthStencilSurfaceInit(&kept, SCE_GXM_DEPTH_STENCIL_FORMAT_DF32, SCE_GXM_DEPTH_STENCIL_SURFACE_TILED,
                                      sceGxmDepthStencilSurfaceGetStrideInSamples(depth), depth->depthData, NULL);
        sceGxmDepthStencilSurfaceSetBackgroundDepth(&kept, 0.0f);
        z_noted(depth);
        if (again && load == 2) sceGxmFinish(context);
        sceGxmDepthStencilSurfaceSetForceLoadMode(&kept, again ? SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_ENABLED : SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_DISABLED);
        sceGxmDepthStencilSurfaceSetForceStoreMode(&kept, SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED);
    }
    scenes++;
    const unsigned was = vita_drawing_at;
    vita_drawing_at = was | 0x1000000;
    const int said = __real_sceGxmBeginScene(context, flags, target, region, vertex, fragment, colour, depth ? &kept : NULL);
    vita_drawing_at = was;
    if (said < 0) { static unsigned told; if (told++ < 20) say("vita gl: a scene did not begin: %x", (unsigned)said); }
    return said;
}

/* vitaGL asks the shader patcher for the vertex program at every draw, and for the fragment program at every change of
   the blend: a search in the system's library each. The same few come back; vitaGL keeps them all. */
int __real_sceGxmShaderPatcherCreateVertexProgram(SceGxmShaderPatcher *, SceGxmShaderPatcherId, const SceGxmVertexAttribute *, unsigned,
                                                  const SceGxmVertexStream *, unsigned, SceGxmVertexProgram **);
int __real_sceGxmShaderPatcherCreateFragmentProgram(SceGxmShaderPatcher *, SceGxmShaderPatcherId, SceGxmOutputRegisterFormat, SceGxmMultisampleMode,
                                                    const SceGxmBlendInfo *, const SceGxmProgram *, SceGxmFragmentProgram **);
static struct { uint32_t words[2 + 3 * 8], count; void *made; } patched[2][32];
static unsigned patched_next[2];
static void *patched_find(unsigned kind, const uint32_t *words, uint32_t count)
{
    patched_asked[kind]++;
    for (unsigned i = 0; i < 32; i++)
        if (patched[kind][i].count == count && patched[kind][i].words[0] == words[0] && !memcmp(patched[kind][i].words, words, count * 4)) return patched[kind][i].made;
    patched_missed[kind]++;
    return NULL;
}
static void patched_keep(unsigned kind, const uint32_t *words, uint32_t count, void *made)
{
    const unsigned i = patched_next[kind]++ & 31;
    memcpy(patched[kind][i].words, words, count * 4); patched[kind][i].count = count; patched[kind][i].made = made;
}
__attribute__((used)) int __wrap_sceGxmShaderPatcherCreateVertexProgram(SceGxmShaderPatcher *patcher, SceGxmShaderPatcherId id, const SceGxmVertexAttribute *attributes,
                                                  unsigned attribute_count, const SceGxmVertexStream *streams, unsigned stream_count, SceGxmVertexProgram **made)
{
    uint32_t words[2 + 3 * 8], n = 2;
    if (attribute_count > 8 || stream_count > 8)
        return __real_sceGxmShaderPatcherCreateVertexProgram(patcher, id, attributes, attribute_count, streams, stream_count, made);
    words[0] = (uint32_t)(uintptr_t)id; words[1] = attribute_count << 8 | stream_count;
    memcpy(words + n, attributes, attribute_count * 8); n += attribute_count * 2;
    memcpy(words + n, streams, stream_count * 4); n += stream_count;
    void *kept = patched_find(0, words, n);
    if (kept) { *made = kept; return 0; }
    const int said = __real_sceGxmShaderPatcherCreateVertexProgram(patcher, id, attributes, attribute_count, streams, stream_count, made);
    if (!said) patched_keep(0, words, n, *made);
    return said;
}
__attribute__((used)) int __wrap_sceGxmShaderPatcherCreateFragmentProgram(SceGxmShaderPatcher *patcher, SceGxmShaderPatcherId id, SceGxmOutputRegisterFormat format,
                                                  SceGxmMultisampleMode samples, const SceGxmBlendInfo *blend, const SceGxmProgram *vertex, SceGxmFragmentProgram **made)
{
    uint32_t words[5] = {(uint32_t)(uintptr_t)id, (uint32_t)format, (uint32_t)samples, 0, (uint32_t)(uintptr_t)vertex};
    if (blend) memcpy(&words[3], blend, 4); else words[2] |= 1u << 31;
    void *kept = patched_find(1, words, 5);
    if (kept) { *made = kept; return 0; }
    const int said = __real_sceGxmShaderPatcherCreateFragmentProgram(patcher, id, format, samples, blend, vertex, made);
    if (!said) patched_keep(1, words, 5, *made);
    return said;
}

static void matrix(GLint at, const float m[16]) { glUniform4fv(at, 4, m); }

/* DHD_VITA_COMPILE=1: shaders/scene_{v,f}.cg, put in ux0:data/downhill, to the .gxp the package carries, beside
   them. For the builder's Vita3K with a libshacccg.suprx: players' consoles never compile. */
static void compiler_says(const char *text, shark_log_level level, int line)
{
    say("vita gl: shader compiler, line %d (%d): %s", line, (int)level, text);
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
    say("vita gl: %s: %s, %u bytes", name, f ? "compiled" : "did not compile", (unsigned)size);
    shark_clear_output();
}

typedef struct { const char *name; uint8_t format, count, offset; } MeshAttribute;
static const SceGxmProgram *gxp(const char *path, SceGxmShaderPatcherId *id)
{
    FILE *f = fopen(path, "rb");
    long size = f && !fseek(f, 0, SEEK_END) ? ftell(f) : 0;
    void *data = size > 0 ? memalign(16, size) : NULL;   /* the patcher keeps using it */
    const int whole = data && !fseek(f, 0, SEEK_SET) && fread(data, 1, size, f) == (size_t)size;
    if (f) fclose(f);
    const int said = whole ? sceGxmShaderPatcherRegisterProgram(gxm_shader_patcher, data, id) : -1;
    if (said < 0) { say("vita gxm: no shader %s: %x", path, (unsigned)said); abort(); }
    return data;
}
static void make_mesh_program(struct MeshShader *s, const char *vertex, const char *fragment, const MeshAttribute *attributes, uint32_t stride)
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
    const SceGxmVertexStream stream = {stride, SCE_GXM_INDEX_SOURCE_INDEX_32BIT};
    const int said = sceGxmShaderPatcherCreateVertexProgram(gxm_shader_patcher, vertex_id, from, n, &stream, 1, &s->vertex);
    s->vertex_bytes = sceGxmProgramGetDefaultUniformBufferSize(v); s->fragment_bytes = sceGxmProgramGetDefaultUniformBufferSize(f);
    if (said < 0 || s->vertex_bytes > sizeof s->v || s->fragment_bytes > sizeof s->f) {
        say("vita gxm: %s: %x, uniforms of %u and %u bytes", vertex, (unsigned)said, (unsigned)s->vertex_bytes, (unsigned)s->fragment_bytes);
        abort();
    }
    s->stride = stride;
#define AT(of, field, called) do { const SceGxmProgramParameter *p = sceGxmProgramFindParameterByName(of, called); s->field = p ? (int)sceGxmProgramParameterGetResourceIndex(p) : -1; } while (0)
    AT(v, wvp, "wvp"); AT(v, box, "box"); AT(v, texmat, "texmat"); AT(v, place, "place"); AT(v, fog, "fog"); AT(v, by, "by"); AT(v, add, "add"); AT(v, look, "look");
    AT(v, object, "object"); AT(v, tint, "tint"); AT(v, shift, "shift"); AT(v, light, "light"); AT(v, lamp, "lamp"); AT(v, base, "base"); AT(v, shine, "shine"); AT(v, bones, "bones");
    AT(f, cut, "alphaCut"); AT(f, test, "alphaOp"); AT(f, fog_colour, "fogColor");
#undef AT
}

static void make_program(void)
{
#define PART(called, type, n, vertex, field) {called, SCE_GXM_ATTRIBUTE_FORMAT_##type, n, offsetof(vertex, field)}
    static const MeshAttribute plain[] = {PART("position", F32, 4, DhdrVertex, x), PART("texcoord", F32, 3, DhdrVertex, t), PART("color", U8N, 4, DhdrVertex, rgba), {0}},
        posed[] = {PART("position", F32, 3, GsMeshSkinVertex, x), PART("texcoord", F32, 3, GsMeshSkinVertex, u), PART("color", U8N, 4, GsMeshSkinVertex, rgba),
                   PART("bone", U8, 4, GsMeshSkinVertex, bone), PART("weight", F32, 2, GsMeshSkinVertex, weight), PART("normal", S16, 4, GsMeshSkinVertex, normal), {0}};
#undef PART
    make_mesh_program(&mesh, "app0:mesh_v.gxp", "app0:mesh_f.gxp", plain, sizeof(DhdrVertex));
    make_mesh_program(&mesh_opaque, "app0:mesh_v.gxp", "app0:mesh_opaque_f.gxp", plain, sizeof(DhdrVertex));
    make_mesh_program(&skin, "app0:skin_v.gxp", "app0:mesh_f.gxp", posed, sizeof(GsMeshSkinVertex));
    make_mesh_program(&skin_opaque, "app0:skin_v.gxp", "app0:mesh_opaque_f.gxp", posed, sizeof(GsMeshSkinVertex));
    const char *by_cpu = getenv("DHD_VITA_FLAT");
    flat_on = !by_cpu || atoi(by_cpu);
    if (flat_on) make_mesh_program(&flat, "app0:flat_v.gxp", "app0:flat_f.gxp", plain, sizeof(DhdrVertex));
    program = glCreateProgram();
    glAttachShader(program, shader(GL_VERTEX_SHADER, "app0:scene_v.gxp"));
    glAttachShader(program, shader(GL_FRAGMENT_SHADER, "app0:scene_f.gxp"));
    glLinkProgram(program);
    glUseProgram(program);
    at_position = glGetAttribLocation(program, "position");
    at_uv = glGetAttribLocation(program, "texcoord");
    at_colour = glGetAttribLocation(program, "color");
    u_wvp = glGetUniformLocation(program, "wvp"); u_texmat = glGetUniformLocation(program, "texmat");
    u_cut = glGetUniformLocation(program, "alphaCut"); u_test = glGetUniformLocation(program, "alphaOp");
    u_env = glGetUniformLocation(program, "texEnv");
    u_fog_colour = glGetUniformLocation(program, "fogColor");
    static const float zero_fog[4] = {0, 0, 0, 1};
    glUniform4fv(u_fog_colour, 1, zero_fog);
    glUniform1i(glGetUniformLocation(program, "tex"), 0);
    const char *soft = getenv("DHD_VITA_SMOOTH");
    if (!soft || atoi(soft)) {
        smooth = glCreateProgram();
        glAttachShader(smooth, shader(GL_VERTEX_SHADER, "app0:scene_v.gxp"));
        glAttachShader(smooth, shader(GL_FRAGMENT_SHADER, "app0:smooth_f.gxp"));
        glBindAttribLocation(smooth, at_position, "position"); glBindAttribLocation(smooth, at_uv, "texcoord"); glBindAttribLocation(smooth, at_colour, "color");
        glLinkProgram(smooth);
        glUseProgram(smooth);
        static const float same[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        glUniform4fv(glGetUniformLocation(smooth, "texmat"), 4, same);
        smooth_wvp = glGetUniformLocation(smooth, "wvp"); smooth_texel = glGetUniformLocation(smooth, "texel");
        glUniform1i(glGetUniformLocation(smooth, "tex"), 0);
        glUseProgram(program);
    }
    glEnableVertexAttribArray(at_position); glEnableVertexAttribArray(at_uv); glEnableVertexAttribArray(at_colour);
    gl_state_reset();
    gls.program = program;
}

static void project(uint32_t w, uint32_t h, int screen);
static void fill(uint32_t w, uint32_t h, float grey, float alpha);
static GLuint blank(uint32_t w, uint32_t h);
static GLuint frame_of(GLuint texture, uint32_t w, uint32_t h);
static void draw_quad(const Corner q[6]);

/* The left half of a small target in white, at w 2: read a few pictures later, it says whether the GPU draws, and
   in its place. (Vita3K does not show the CPU what its GPU drew, and always fails this.) */
enum { TEST_SIZE = 64 };
static GLuint test_texture, test_frame;
static void test_draw(void)
{
    test_texture = blank(TEST_SIZE, TEST_SIZE); test_frame = frame_of(test_texture, TEST_SIZE, TEST_SIZE);
    const float x = TEST_SIZE / 2 * 2, y = TEST_SIZE * 2;
    const Corner q[6] = {{0, 0, 0, 2, 0, 0, 1, 1, 1, 1, 1}, {x, 0, 0, 2, 0, 0, 1, 1, 1, 1, 1}, {0, y, 0, 2, 0, 0, 1, 1, 1, 1, 1},
                         {x, 0, 0, 2, 0, 0, 1, 1, 1, 1, 1}, {x, y, 0, 2, 0, 0, 1, 1, 1, 1, 1}, {0, y, 0, 2, 0, 0, 1, 1, 1, 1, 1}};
    draw_quad(q);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}
static void test_read(void)
{
    bind_tex(test_texture);
    const volatile uint32_t *pixels = vglGetTexDataPointer(GL_TEXTURE_2D);
    const uint32_t in = pixels ? pixels[TEST_SIZE * 32 + 16] : 0, out = pixels ? pixels[TEST_SIZE * 32 + 48] : 0;
    emulated = !(in == 0xFFFFFFFF && out == 0);
    say("vita gl: self-test: inside %08x (ffffffff wanted), outside %08x (00000000 wanted): %s", (unsigned)in, (unsigned)out,
        emulated ? "an emulator" : "a console");
    glDeleteFramebuffers(1, &test_frame);
    glDeleteTextures(1, &test_texture);
    gls.tex = 0;
}

/* On the render thread, before its first GL call: GXM belongs to the thread that made it. */
static void start(void)
{
    if (program) return;
    if (gl_timers < 0) gl_timers = getenv("DHD_VITA_GL_TIMERS") != NULL;
    __asm__ volatile("vmsr fpscr, %0" :: "r"(3u << 24));   /* NEON's own mode, as the other graphics threads (graphics_queue.c) */
    /* what stays free for the rest of the game (threads, sound) of the memory vitaGL would take */
    memory("before");
    vglSetCircularPoolSize(4 << 20);   /* for vertices handed over from the CPU, 32 MiB unless said: all of ours are in buffers */
    const char *triangles = getenv("DHD_VITA_PARAM");   /* MiB for the GPU's list of triangles, 16 unless said */
    if (triangles && atoi(triangles) >= 16 && atoi(triangles) <= 48) vglSetParamBufferSize((uint32_t)atoi(triangles) << 20);
    /* No multisampling: 2x took 28 MiB more, which filled the memory in a race, and 25 ms more a picture in the menus (finding 299) */
    if (!vglInitExtended(0, SCREEN_W, SCREEN_H, 32 << 20, SCE_GXM_MULTISAMPLE_NONE)) say("vita gl: vglInitExtended said no");
    memory("after");
    if (getenv("DHD_VITA_COMPILE")) { compile("scene_v", SHARK_VERTEX_SHADER); compile("scene_f", SHARK_FRAGMENT_SHADER);
        compile("mesh_v", SHARK_VERTEX_SHADER); compile("mesh_f", SHARK_FRAGMENT_SHADER);
        compile("mesh_opaque_f", SHARK_FRAGMENT_SHADER); compile("skin_v", SHARK_VERTEX_SHADER); compile("flat_v", SHARK_VERTEX_SHADER); compile("flat_f", SHARK_FRAGMENT_SHADER);
        compile("smooth_f", SHARK_FRAGMENT_SHADER); }
    make_program();
    static const uint32_t pixels[64] = {[0 ... 63] = 0xFFFFFFFF};
    glGenTextures(1, &white);
    bind_tex(white);
    upload(pixels, 8, 8);
    glCullFace(GL_FRONT);
    set_cull(0);
    test_draw();
    say("vita gl: %s, error %x, free RAM %u KiB VRAM %u KiB", glGetString(GL_VERSION), glGetError(),
        (unsigned)(vglMemFree(VGL_MEM_RAM) >> 10), (unsigned)(vglMemFree(VGL_MEM_VRAM) >> 10));
}

int dhdr_device_init(const DhdrDeviceDesc *d) { return d->abi == DHDR_ABI_VERSION; }
const char *dhdr_adapter_name(void) { return "PS Vita SGX543MP4+ (vitaGL)"; }
uint32_t dhdr_device_features(void) { return DHDR_FEAT_RENDER_PIPELINES; }
uint32_t dhdr_device_max_texture(void) { return 4096; }
const char *dhdr_version(void) { return "vita gl_render"; }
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
    t->references = 1; t->w = w; t->h = h; t->views = NULL;
    return t;
}
/* Direct indexed texture upload from GS palette + uint32 index array (skips RGBA expand and index_colours). */
DhdrTexture *vita_texture_create_indexed_u32(const uint32_t palette[256], const uint32_t *indices, uint32_t w, uint32_t h)
{
    const size_t count = (size_t)w * h;
    DhdrTexture *t = count && w <= 4096 && h <= 4096 ? malloc(sizeof *t + 1024 + count) : NULL;
    if (!t) { dhdr_memory_report("texture", (uint64_t)count); return NULL; }
    memcpy(t->pixels, palette, 1024);
    uint8_t *dst = (uint8_t *)(t->pixels + 256);
    size_t i = 0;
    for (; i + 8 <= count; i += 8) {
        uint16x4_t lo = vmovn_u32(vld1q_u32(indices + i));
        uint16x4_t hi = vmovn_u32(vld1q_u32(indices + i + 4));
        vst1_u8(dst + i, vmovn_u16(vcombine_u16(lo, hi)));
    }
    for (; i < count; i++) dst[i] = (uint8_t)indices[i];
    t->indexed = 1; t->references = 1; t->w = w; t->h = h; t->views = NULL;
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
static void bury(void)   /* a HUD that waits may still show one (hud_play): they go two pictures later */
{
    static View *old[2];
    pthread_mutex_lock(&dead_lock);
    View *v = old[1];
    old[1] = old[0]; old[0] = dead;
    dead = NULL;
    pthread_mutex_unlock(&dead_lock);
    if (v) gls.tex = 0;
    while (v) { View *next = v->next; glDeleteTextures(1, &v->name); free(v); v = next; }
}

/* DHD_VITA_MIPS: how smaller levels are drawn: 0 not at all (the default: see finding 299), 1 the nearest one, 2 two of them mixed. */
static int mips_wanted(void)
{
    static int wanted = -1;
    if (wanted < 0) { const char *e = getenv("DHD_VITA_MIPS"); wanted = e && *e ? atoi(e) : 0; }
    return wanted;
}
/* DHD_VITA_MIP_BIAS, in eighths of a level: below 0 keeps the ground sharp, which this GPU cannot do by the angle. */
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
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap_u ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap_v ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, !linear ? GL_NEAREST : !mips ? GL_LINEAR :
                    mips_wanted() == 1 ? GL_LINEAR_MIPMAP_NEAREST : GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
}

/* Binds the part of t that look and the wraps ask for, made at its first use. */
static void bind_view(DhdrTexture *t, const View *want)
{
    View *v = t->views;
    while (v && !(v->x == want->x && v->y == want->y && v->w == want->w && v->h == want->h && v->look == want->look &&
                  !v->mips == !want->mips)) v = v->next;
    if (!v && want->mips && mips_now >= MIPS_US) {   /* many new ones at once: the rest get theirs in the next pictures */
        View plain = *want;
        plain.mips = 0;
        bind_view(t, &plain);
        return;
    }
    if (!v) {
        if (!(v = malloc(sizeof *v))) { bind_tex(white); return; }
        *v = *want;
        v->wrap_u = 255;
        glGenTextures(1, &v->name);
        bind_tex(v->name);
        const void *pixels = t->pixels;
        uint32_t *made = NULL;
        const unsigned levels = v->mips && t->indexed ? mip_levels(v->w, v->h) : 0;
        const size_t size = t->indexed ? 1024 + (size_t)v->w * v->h + mip_bytes(v->w, v->h, levels) : (size_t)v->w * v->h * 4;
        if (v->look != LOOK_PLAIN || v->w != t->w || v->h != t->h || levels) {
            if (!(made = malloc(size))) {
                dhdr_memory_report("texture view", size);
                glDeleteTextures(1, &v->name);
                gls.tex = 0;
                free(v);
                bind_tex(white);
                return;
            } else {
                const uint32_t each = t->indexed ? 1 : 4;
                const uint8_t *from = (const uint8_t *)(t->pixels + (t->indexed ? 256 : 0));
                uint8_t *to = (uint8_t *)(made + (t->indexed ? 256 : 0));
                if (t->indexed) memcpy(made, t->pixels, 1024);
                for (uint32_t y = 0; y < v->h; y++)
                    memcpy(to + (size_t)y * v->w * each, from + ((size_t)(y + v->y) * t->w + v->x) * each, (size_t)v->w * each);
                const size_t colours = t->indexed ? 256 : (size_t)v->w * v->h;
                if (v->look == LOOK_OPAQUE) for (size_t i = 0; i < colours; i++) made[i] |= 0xFF000000u;
                else if (v->look == LOOK_ALPHA) for (size_t i = 0; i < colours; i++) made[i] = (made[i] >> 24) * 0x01010101u;
                pixels = made;
            }
        }
        if (levels) {
            const uint64_t began = now_us();
            if (mip_make(made, v->w, v->h, levels)) v->mips = (uint8_t)(1 + levels);
            const unsigned took = (unsigned)(now_us() - began);
            mips_made++; mips_us += took; mips_now += took;
        }
        if (t->indexed)   /* OES_compressed_paletted_texture: level -n is n smaller ones after the picture */
            glCompressedTexImage2D(GL_TEXTURE_2D, 1 - (v->mips > 1 ? v->mips : 1), GL_PALETTE8_RGBA8_OES, v->w, v->h, 0, size, pixels);
        else upload(pixels, v->w, v->h);
        free(made);
        v->next = t->views;
        t->views = v;
    } else bind_tex(v->name);
    if (v->wrap_u != want->wrap_u || v->wrap_v != want->wrap_v || v->linear != want->linear) {
        sampler(want->wrap_u, want->wrap_v, want->linear, v->mips > 1);
        if (v->mips > 1) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS, mips_bias());
        v->wrap_u = want->wrap_u; v->wrap_v = want->wrap_v; v->linear = want->linear;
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

/* The vertices go straight into buffers the GPU reads, one a picture in turn: vitaGL's own copy of a
   plain array loses all but its first vertices when attributes share it. */
enum { RINGS = 3, RING_CORNERS = 64000, RING_INDICES = 192000, RAW_VERTICES = 120000, RAW_INDICES = 480000 };
static GLuint ring[RINGS], ring_index[RINGS];
static Corner *ring_memory[RINGS];
static uint16_t *ring_indices[RINGS];
static uint32_t ring_at, ring_index_at, ring_now;
static GLuint raw[RINGS], raw_index[RINGS];   /* the picture's own vertices and indices, for draw_mesh */
static DhdrVertex *raw_memory[RINGS];
static uint32_t *raw_indices[RINGS];
/* Meshes that come again every picture, as the VU's pool and strip have them (mesh_static.inc writes them) */
DhdrVertex *vita_static_vertices;
static GLuint static_buffer;
static int raw_ready;                         /* this picture's are there */
enum { RAW_COMMANDS = 4096 };
static uint32_t raw_base[RAW_COMMANDS];       /* emulated: where each command's own vertices start */

static void *mapped(GLenum target, GLuint *name, uint32_t size)
{
    glGenBuffers(1, name);
    glBindBuffer(target, *name);
    if (target == GL_ARRAY_BUFFER) gls.vbo = *name;
    else if (target == GL_ELEMENT_ARRAY_BUFFER) gls.ebo = *name;
    glBufferData(target, size, NULL, GL_DYNAMIC_DRAW);
    void *at = glMapBuffer(target, GL_WRITE_ONLY);
    glUnmapBuffer(target);
    say("vita gl: buffer of %u KiB at %p, error %x", (unsigned)(size >> 10), at, glGetError());
    return at;
}
static Corner *room(uint32_t count)
{
    if (!ring[ring_now]) {
        ring_memory[ring_now] = mapped(GL_ARRAY_BUFFER, &ring[ring_now], RING_CORNERS * sizeof(Corner));
        ring_indices[ring_now] = mapped(GL_ELEMENT_ARRAY_BUFFER, &ring_index[ring_now], RING_INDICES * 2);
    }
    if (!ring_memory[ring_now] || !ring_indices[ring_now] || count > RING_CORNERS - ring_at) { counts.no_room++; return NULL; }
    Corner *c = ring_memory[ring_now] + ring_at;
    ring_at += count;
    return c;
}
/* count indices from place first of this picture's, counted from c. */
static void draw_corners(const Corner *c, uint32_t first, uint32_t count)
{
    const uint64_t began = gl_timers ? now_us() : 0;
    const char *at = (const char *)((c - ring_memory[ring_now]) * sizeof *c);
    use_program(program);
    set_cull(0);
    bind_vbo(ring[ring_now]);
    bind_ebo(ring_index[ring_now]);
    glVertexAttribPointer(at_position, 4, GL_FLOAT, GL_FALSE, sizeof *c, at + offsetof(Corner, x));
    glVertexAttribPointer(at_uv, 3, GL_FLOAT, GL_FALSE, sizeof *c, at + offsetof(Corner, u));
    glVertexAttribPointer(at_colour, 4, GL_FLOAT, GL_FALSE, sizeof *c, at + offsetof(Corner, r));
    if (set.shader) {   /* draw_mesh set things vitaGL does not know of */
        vgl_draw_state_cache_reset();
        dirty_vert_unifs = dirty_frag_unifs = GL_TRUE;
        memset(&set, 0, sizeof set);
    }
    glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, (const void *)(uintptr_t)(first * 2));
    if (gl_timers) spent[5] += now_us() - began;
}
static void draw_quad(const Corner q[6])
{
    Corner *c = room(6);
    if (!c) return;
    if (ring_index_at + 6 > RING_INDICES) { counts.no_room++; return; }
    memcpy(c, q, 6 * sizeof *c);
    for (int i = 0; i < 6; i++) ring_indices[ring_now][ring_index_at + i] = i;
    draw_corners(c, ring_index_at, 6);
    ring_index_at += 6;
}

/* This program takes a matrix by rows: pixels (y down) and depth 0..1 to clip space; a frame buffer's row 0 is its texture's. */
static void project(uint32_t w, uint32_t h, int screen)
{
    float sy = screen ? -2.0f / h : 2.0f / h, ty = screen ? 1 : -1;
    const float m[16] = {2.0f / w, 0, 0, -1, 0, sy, 0, ty, 0, 0, 2, -1, 0, 0, 0, 1};
    memcpy(projection, m, sizeof projection);
    projection_gen++;
    if (gls.program == program) { matrix(u_wvp, m); program_wvp_gen = projection_gen; }
    glViewport(0, 0, w, h);
}
static void texture_matrix(float su, float sv, float tu, float tv)
{
    const float m[16] = {su, 0, 0, tu, 0, sv, 0, tv, 0, 0, 1, 0, 0, 0, 0, 1};
    use_program(program);
    matrix(u_texmat, m);
}

/* The bound texture, its part (u0, v0)-(u1, v1) over (x0, y0)-(x1, y1): as it is (env 4), or its green as the alpha (env 8). */
static void copy_as(float env, int mask, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1)
{
    const Corner q[6] = {{x0, y0, 0, 1, u0, v0, 1, 1, 1, 1, 1}, {x1, y0, 0, 1, u1, v0, 1, 1, 1, 1, 1}, {x0, y1, 0, 1, u0, v1, 1, 1, 1, 1, 1},
                         {x1, y0, 0, 1, u1, v0, 1, 1, 1, 1, 1}, {x1, y1, 0, 1, u1, v1, 1, 1, 1, 1, 1}, {x0, y1, 0, 1, u0, v1, 1, 1, 1, 1, 1}};
    texture_matrix(1, 1, 0, 0);
    set_blend(0, 0, 0, 0);
    set_depth(0, 0, 0);
    set_color_mask(mask);
    glUniform1f(u_test, 7); glUniform1f(u_env, env);
    draw_quad(q);
}
static void copy_quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1)
{
    copy_as(4, 15, x0, y0, x1, y1, u0, v0, u1, v1);
}

/* copy_quad with the edges softened: texel is one pixel of the bound picture. */
static void smooth_quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, const float texel[2])
{
    const Corner q[6] = {{x0, y0, 0, 1, u0, v0, 1, 1, 1, 1, 1}, {x1, y0, 0, 1, u1, v0, 1, 1, 1, 1, 1}, {x0, y1, 0, 1, u0, v1, 1, 1, 1, 1, 1},
                         {x1, y0, 0, 1, u1, v0, 1, 1, 1, 1, 1}, {x1, y1, 0, 1, u1, v1, 1, 1, 1, 1, 1}, {x0, y1, 0, 1, u0, v1, 1, 1, 1, 1, 1}};
    const GLuint plain = program;
    set_blend(0, 0, 0, 0);
    set_depth(0, 0, 0);
    set_color_mask(15);
    use_program(smooth);
    glUniform4fv(smooth_wvp, 4, projection);
    glUniform2fv(smooth_texel, 1, texel);
    program = smooth; program_wvp_gen = projection_gen;   /* draw_corners draws with this one; its matrix is set */
    draw_quad(q);
    program = plain; program_wvp_gen = projection_gen - 1;
}

/* The whole target in one colour. glClear and glScissor draw nothing here: vitaGL
   compiles their shaders on the console, which needs libshacccg.suprx. */
static void fill(uint32_t w, uint32_t h, float grey, float alpha)
{
    const Corner q[6] = {{0, 0, 0, 1, 0, 0, 1, grey, grey, grey, alpha}, {w, 0, 0, 1, 0, 0, 1, grey, grey, grey, alpha},
                         {0, h, 0, 1, 0, 0, 1, grey, grey, grey, alpha}, {w, 0, 0, 1, 0, 0, 1, grey, grey, grey, alpha},
                         {w, h, 0, 1, 0, 0, 1, grey, grey, grey, alpha}, {0, h, 0, 1, 0, 0, 1, grey, grey, grey, alpha}};
    texture_matrix(1, 1, 0, 0);
    bind_tex(white);
    set_blend(0, 0, 0, 0);
    set_color_mask(15);
    set_depth(0, 0, 0);
    glUniform1f(u_test, 7); glUniform1f(u_env, 0);
    draw_quad(q);
}

static GLuint frame_of(GLuint texture, uint32_t w, uint32_t h)
{
    GLuint frame;
    stored_count = 0;   /* its Z buffer may be in memory that another one had */
    glGenFramebuffers(1, &frame);
    glBindFramebuffer(GL_FRAMEBUFFER, frame);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    project(w, h, 0);
    fill(w, h, 0, 0);
    return frame;
}
static GLuint blank(uint32_t w, uint32_t h)
{
    GLuint name;
    glGenTextures(1, &name);
    bind_tex(name);
    upload(NULL, w, h);
    sampler(1, 1, 0, 0);
    return name;
}

/* Every surface has at least the screen's size, so any Z surface fits any colour one: vitaGL keeps the
   depth buffer with the frame buffer object, at the colour texture's size. */
int dhdr_native_surface(DhdrNative *n, uint32_t index, uint32_t scale, uint32_t w, uint32_t h, uint32_t depth, uint32_t out[2])
{
    start();
    if (index >= SURFACES) return 0;
    Surface *s = &n->surface[index], old = *s;
    if (w < 640) w = 640;
    if (h < 512) h = 512;
    if (old.texture && old.w >= w && old.h >= h && old.scale == scale) { out[0] = old.w; out[1] = old.h; return 1; }
    if (w < old.w) w = old.w;
    if (h < old.h) h = old.h;
    *s = (Surface){.w = (w + 7) & ~7u, .h = h, .scale = scale, .depth = depth};
    s->texture = blank(s->w, s->h);
    s->frame = depth ? 0 : frame_of(s->texture, s->w, s->h);
    if (old.texture) {
        if (!depth) {
            bind_tex(old.texture);
            project(s->w, s->h, 0);
            copy_quad(0, 0, old.w, old.h, 0, 0, 1, 1);
        }
        if (old.frame) glDeleteFramebuffers(1, &old.frame);
        for (int i = 0; i < SURFACES; i++) {
            GLuint *drawn = &n->surface[i].with[index];
            if (old.with[i]) glDeleteFramebuffers(1, &old.with[i]);
            if (*drawn) glDeleteFramebuffers(1, drawn);
            *drawn = 0;
        }
        glDeleteTextures(1, &old.texture);
        gls.tex = 0;
    }
    say("vita gl: surface %u %s %ux%u, error %x", (unsigned)index, depth ? "Z" : "colour", (unsigned)s->w, (unsigned)s->h, glGetError());
    out[0] = s->w; out[1] = s->h;
    return 1;
}

/* ---- the picture ---- */

static GLenum factor(uint32_t d3d)
{
    switch (d3d) {
    case D3D_ZERO: return GL_ZERO;
    case D3D_SA: return GL_SRC_ALPHA;
    case D3D_ISA: return GL_ONE_MINUS_SRC_ALPHA;
    case D3D_DA: return GL_DST_ALPHA;
    case D3D_IDA: return GL_ONE_MINUS_DST_ALPHA;
    case D3D_DC: return GL_DST_COLOR;
    default: return GL_ONE;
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
static void alpha_test(const DhdrNativeConstants *k, float unit)
{
    float v[2];
    alpha_values(k, unit, v);
    glUniform1f(u_test, v[0]); glUniform1f(u_cut, v[1]);
}

static float clamp1(float x) { return x > 1 ? 1 : x < 0 ? 0 : x; }

static void scene_fog(const float fog[4])
{
    const float colour[4] = {fog[0] / 255, fog[1] / 255, fog[2] / 255, 1};
    if (!scene_fog_valid || memcmp(scene_fog_colour, colour, sizeof colour)) {
        glUniform4fv(u_fog_colour, 1, colour);
        memcpy(scene_fog_colour, colour, sizeof colour);
        scene_fog_valid = 1;
    }
}

/* The GsMeshSkin of a posed or lit object's command, or NULL. */
extern GsMeshSkin *vita_skins;   /* mesh_static.inc */
static const GsMeshSkin *skin_of(const DhdrNativeConstants *k)
{
    uint32_t at = 0;
    if (k->flags & F_STATIC) memcpy(&at, &k->object[22], 4);
    return at ? &vita_skins[at - 1] : NULL;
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
        if (c->kind != DHDR_CMD_DRAW || !(flat_on || c->constants.flags & F_MESH)) continue;
        const DhdrVertex *from = c->constants.flags & F_STATIC ? vita_static_vertices : p->vertices;
        if (skin_of(&c->constants)) {
            uint32_t low = ~0u;
            for (uint32_t k = c->first; k < c->first + c->count; k++) if (indices[k] < low) low = indices[k];
            for (uint32_t k = c->first; k < c->first + c->count; k++) raw_indices[ring_now][k] = indices[k] - low;
            raw_base[i] = low;
            continue;
        }
        raw_base[i] = at;
        uint32_t n = 0;
        for (uint32_t k = c->first; k < c->first + c->count; k++) {
            uint32_t *was = &place[indices[k]];
            if (!*was) {
                if (at + n == RAW_VERTICES) { free(place); place = NULL; return 0; }
                raw_memory[ring_now][at + n] = from[indices[k]];
                *was = ++n;
            }
            raw_indices[ring_now][k] = *was - 1;
        }
        for (uint32_t k = c->first; k < c->first + c->count; k++) place[indices[k]] = 0;
        at += n;
    }
    return 1;
}

/* The picture's vertices as they are, where the GPU reads them: nothing is worked out for a mesh on the CPU. */
static void raw_upload(const DhdrPicture *p, const uint32_t *indices, uint32_t index_count)
{
    raw_ready = 0;
    if (!indices || !index_count || p->vertex_count > RAW_VERTICES || index_count > RAW_INDICES) return;
    if (!raw[ring_now]) {
        raw_memory[ring_now] = mapped(GL_ARRAY_BUFFER, &raw[ring_now], RAW_VERTICES * sizeof(DhdrVertex));
        raw_indices[ring_now] = mapped(GL_ELEMENT_ARRAY_BUFFER, &raw_index[ring_now], RAW_INDICES * 4);
    }
    if (!raw_memory[ring_now] || !raw_indices[ring_now]) return;
    if (!vita_static_vertices) {   /* from here on the VU thread keeps meshes (mesh_static.inc) */
        DhdrVertex *at = mapped(GL_ARRAY_BUFFER, &static_buffer, VITA_STATIC_VERTICES * sizeof(DhdrVertex));
        __atomic_store_n(&vita_static_vertices, at, __ATOMIC_RELEASE);
    }
    if (emulated) { raw_ready = raw_apart(p, indices); return; }
    memcpy(raw_memory[ring_now], p->vertices, p->vertex_count * sizeof(DhdrVertex));
    memcpy(raw_indices[ring_now], indices, index_count * 4);
    raw_ready = 1;
}

static uint32_t blend_factor(GLenum f)
{
    switch (f) {
    case GL_ZERO: return SCE_GXM_BLEND_FACTOR_ZERO;
    case GL_SRC_ALPHA: return SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
    case GL_ONE_MINUS_SRC_ALPHA: return SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case GL_DST_ALPHA: return SCE_GXM_BLEND_FACTOR_DST_ALPHA;
    case GL_ONE_MINUS_DST_ALPHA: return SCE_GXM_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case GL_SRC_COLOR: return SCE_GXM_BLEND_FACTOR_SRC_COLOR;
    case GL_ONE_MINUS_SRC_COLOR: return SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case GL_DST_COLOR: return SCE_GXM_BLEND_FACTOR_DST_COLOR;
    case GL_ONE_MINUS_DST_COLOR: return SCE_GXM_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    default: return SCE_GXM_BLEND_FACTOR_ONE;
    }
}
/* s's fragment program for the blend and the colour mask that set_blend and set_color_mask left. */
static const SceGxmFragmentProgram *blended(struct MeshShader *s)
{
    SceGxmBlendInfo how = {.colorMask = (gls.color_mask & 7) << 1 | (gls.color_mask >> 3 & 1)};   /* A R G B from bit 0; ours R G B A */
    if (gls.blend == 1) {
        how.colorFunc = gls.blend_op == GL_FUNC_SUBTRACT ? SCE_GXM_BLEND_FUNC_SUBTRACT : gls.blend_op == GL_FUNC_REVERSE_SUBTRACT ? SCE_GXM_BLEND_FUNC_REVERSE_SUBTRACT : SCE_GXM_BLEND_FUNC_ADD;
        how.alphaFunc = SCE_GXM_BLEND_FUNC_ADD;
        how.colorSrc = blend_factor(gls.blend_src); how.colorDst = blend_factor(gls.blend_dst);
        how.alphaSrc = SCE_GXM_BLEND_FACTOR_ONE; how.alphaDst = SCE_GXM_BLEND_FACTOR_ZERO;
    }
    uint32_t key;
    memcpy(&key, &how, 4);
    for (uint32_t i = 0; i < s->blend_count; i++) if (s->blends[i].key == key) return s->blends[i].made;
    SceGxmFragmentProgram *made = NULL;
    const int said = sceGxmShaderPatcherCreateFragmentProgram(gxm_shader_patcher, s->fragment_id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE,
                                                              gls.blend == 1 || gls.color_mask != 15 ? &how : NULL, s->vertex_gxp, &made);
    if (said < 0 || s->blend_count == BLENDS) { static unsigned told; if (told++ < 8) say("vita gxm: blend %x: %x, %u kept", (unsigned)key, (unsigned)said, (unsigned)s->blend_count); }
    if (said < 0) return NULL;
    if (s->blend_count < BLENDS) { s->blends[s->blend_count].key = key; s->blends[s->blend_count++].made = made; }
    return made;
}

/* A mesh command drawn by the mesh program: box is what it may touch (left, top, right, bottom), uv is the texture's scale and move, by and add the colour's (over its
   bytes), test the alpha test's. */
static void draw_mesh(const DhdrCommand *c, uint32_t base, const float box[4], const float uv[4], const float by[4], const float add[4], int alpha_colour, const float test[2])
{
    const uint64_t began = gl_timers ? now_us() : 0;
    const DhdrNativeConstants *k = &c->constants;
    const int plain = !(k->flags & F_MESH), fogs = (k->flags & F_FOG) != 0;
    const float place[4] = {0.5f - k->mesh_offset[0] * 0.0625f, 0.5f - k->mesh_offset[1] * 0.0625f, k->mesh_offset[2], k->mesh_offset[3]};
    const float fog[4] = {fogs ? k->mesh_fog[0] / 255 : 1, fogs ? k->mesh_fog[1] / 255 : 0, fogs ? k->mesh_fog[2] / 255 : 1,
                          k->flags & F_STATIC ? -fabsf(k->mesh_clip[3]) - k->mesh_clip[2] : 0};   /* the near bound: mesh_static_seen's */
    const float fog_colour[4] = {k->fog[0] / 255, k->fog[1] / 255, k->fog[2] / 255, 1};
    const float look[2] = {(float)alpha_colour, (float)((k->flags & F_TEXTURED) != 0)};
    float scale[4];
    for (int i = 0; i < 4; i++) scale[i] = by[i] * 255;
    const GsMeshSkin *posed = skin_of(k);
    const int opaque = test[0] >= 6.5f;
    struct MeshShader *s = plain ? &flat : posed ? (opaque ? &skin_opaque : &skin) : (opaque ? &mesh_opaque : &mesh);
#define PUT(field, from, n) do { if (s->field >= 0) memcpy(s->v + s->field, (from), (n) * 4); } while (0)
    PUT(wvp, projection, 16); PUT(box, box, 4); PUT(texmat, uv, 4);
    PUT(place, place, 4); PUT(fog, fog, 4); PUT(by, scale, 4); PUT(add, add, 4);
    const float how[4] = {look[0], look[1], fogs && !alpha_colour};
    PUT(look, how, plain ? 4 : 2);
    if (!plain) {
        static const float as_they_are[22] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 1, 1, 1, 1, 0, 0};
        const float *object = k->flags & F_STATIC ? k->object : as_they_are;
        PUT(object, object, 16); PUT(tint, posed ? posed->tint : object + 16, 4); PUT(shift, object + 20, 2);
    }
    if (posed && s->last_skin != posed) {
        PUT(light, posed->light[0], 12); PUT(lamp, posed->lamp[0], 12); PUT(base, posed->base, 4); PUT(shine, posed->shine, 4);
        PUT(bones, posed->bones[0], posed->rows * 4);
        s->last_skin = posed;
    }
#undef PUT
    float f[FRAGMENT_WORDS] = {0};
    memcpy(f + s->fog_colour, fog_colour, 16);
    if (s->test >= 0) f[s->test] = test[0];
    if (s->cut >= 0) f[s->cut] = test[1];

    set_cull(!plain && !(k->flags & F_TWO_SIDED));
    sceneReset();
    const SceGxmFragmentProgram *fragment = blended(s);
    if (!fragment) return;
    if (set.scene != scenes) memset(&set, 0, sizeof set), set.scene = scenes;
    const int fresh = set.shader != s;
    if (fresh) sceGxmSetVertexProgram(gxm_context, s->vertex);
    if (fresh || set.fragment != fragment) sceGxmSetFragmentProgram(gxm_context, fragment);
    void *to = vglReserveUniformCircularPoolBuffer(s->vertex_bytes);
    memcpy(to, s->v, s->vertex_bytes);
    sceGxmSetVertexDefaultUniformBuffer(gxm_context, to);
    if (fresh || memcmp(s->f, f, s->fragment_bytes)) {
        memcpy(s->f, f, s->fragment_bytes);
        to = vglReserveUniformCircularPoolBuffer(s->fragment_bytes);
        memcpy(to, f, s->fragment_bytes);
        sceGxmSetFragmentDefaultUniformBuffer(gxm_context, to);
    }
    const SceGxmTexture *tex = vglGetGxmTextureById(gls.tex);
    if (fresh || memcmp(&set.tex, tex, sizeof *tex)) { sceGxmSetFragmentTexture(gxm_context, 0, tex); set.tex = *tex; }
    const char *stream = (const char *)(posed || (k->flags & F_STATIC && !emulated) ? vita_static_vertices : raw_memory[ring_now]) + (size_t)base * s->stride;
    if (set.stream != stream) sceGxmSetVertexStream(gxm_context, 0, stream);
    set.shader = s; set.fragment = fragment; set.stream = stream;
    const int said = sceGxmDraw(gxm_context, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U32, raw_indices[ring_now] + c->first, c->count);
    if (said < 0) { static unsigned told; if (told++ < 8) say("vita gxm: a draw of %u: %x", (unsigned)c->count, (unsigned)said); }
    if (gl_timers) spent[5] += now_us() - began;
}

static DhdrNative *drawing;
static int bound_target = -2, bound_depth = -2;

/* The colour surface target with the Z of surface depth (-1: none). */
static void aim(int target, int depth)
{
    Surface *c = &drawing->surface[target], *z = depth >= 0 ? &drawing->surface[depth] : NULL;
    if (target == bound_target && (depth < 0 || depth == bound_depth)) return;
    if (z && z->texture && z->w == c->w && z->h == c->h) {
        GLuint *frame = &z->with[target];
        if (*frame) glBindFramebuffer(GL_FRAMEBUFFER, *frame);
        else {   /* one each: vitaGL drops a frame buffer's Z with its colour, and asked the system for 1.7 MB again, 35 ms a time */
            stored_count = 0;   /* as in frame_of */
            glGenFramebuffers(1, frame);
            glBindFramebuffer(GL_FRAMEBUFFER, *frame);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c->texture, 0);
            say("vita gl: Z surface %d with colour %d, error %x", depth, target, glGetError());
        }
    } else glBindFramebuffer(GL_FRAMEBUFFER, c->frame);
    bound_target = target; bound_depth = depth;
    project(c->w, c->h, 0);
}

/* Where the GPU stores each Z surface, for the lens flare's probe: whether something stands before the sun. The game thread reads
   it as it is, one or two pictures old, and waits for nobody. DHD_VITA_SUN: 0 answers that nothing does, 2 that something does. */
static struct { const float *data; uint32_t stride, page, bw, w, h; } z_memory[SURFACES];
static void z_noted(const SceGxmDepthStencilSurface *depth)
{
    if (!drawing || bound_target < 0 || bound_depth < 0) return;
    const Surface *z = &drawing->surface[bound_depth], *c = &drawing->surface[bound_target];
    if (!z->texture || z->w != c->w || z->h != c->h) return;   /* aim used the colour's own frame */
    z_memory[bound_depth].stride = sceGxmDepthStencilSurfaceGetStrideInSamples(depth);
    z_memory[bound_depth].w = z->w; z_memory[bound_depth].h = z->h;
    __atomic_store_n(&z_memory[bound_depth].data, depth->depthData, __ATOMIC_RELEASE);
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

/* The spare texture as a copy of surface s, for a draw that reads its own target. */
static GLuint spare_copy(const Surface *s)
{
    if (spare_w < s->w || spare_h < s->h) {
        if (spare_name) { glDeleteFramebuffers(1, &spare_frame); glDeleteTextures(1, &spare_name); gls.tex = 0; }
        spare_w = s->w; spare_h = s->h;
        spare_name = blank(spare_w, spare_h);
        spare_frame = frame_of(spare_name, spare_w, spare_h);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, spare_frame);
    bind_tex(s->texture);
    project(spare_w, spare_h, 0);
    copy_quad(0, 0, s->w, s->h, 0, 0, 1, 1);
    bound_target = bound_depth = -2;
    return spare_name;
}

/* A picture with a scene goes to the screen with softened edges, and its HUD is drawn on the screen itself, not in the
   surface: its letters are the screen's own pixels, neither softened nor stretched. The HUD begins at the first draw without a
   depth test after a tested one, on a surface the screen shows (port/render/src/native/hud.rs). Its draws wait here, their
   corners in the ring, for the picture's way to the screen. What cannot wait (a draw that reads a target, fog, a mesh) has
   the waiting ones drawn into the surface first, in order, and the picture is as without all this. No scene of its own: more
   scenes on the surface took 12 ms and the console froze. */
typedef struct {
    const Corner *corners;
    uint32_t first, count;
    GLuint texture;
    GLenum op, src, dst;
    int blend, mask;
    float uv[4], tests[2];
    /* a mesh's (corners NULL): what draw_mesh takes. Its vertices are in the ring's raw buffer */
    DhdrCommand command;
    uint32_t base;
    float box[4], by[4], add[4];
    int as_colour;
} HudDraw;
enum { HUDS = 3, HUD_DRAWS = 160 };
static struct { int surface; uint32_t picture; unsigned ring, count; HudDraw draws[HUD_DRAWS]; } huds[HUDS];   /* surface: its number + 1, 0 none */
static uint32_t picture_now;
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
    ring_now = huds[at].ring;
    set_depth(0, 0, 0);
    for (unsigned i = 0; i < huds[at].count; i++) {
        const HudDraw *d = &huds[at].draws[i];
        bind_tex(d->texture);
        set_blend(d->blend, d->op, d->src, d->dst);
        set_color_mask(d->mask & mask);
        if (!d->corners) { draw_mesh(&d->command, d->base, d->box, d->uv, d->by, d->add, d->as_colour, d->tests); continue; }
        texture_matrix(d->uv[0], d->uv[1], d->uv[2], d->uv[3]);
        glUniform1f(u_test, d->tests[0]); glUniform1f(u_cut, d->tests[1]); glUniform1f(u_env, 0);
        draw_corners(d->corners, d->first, d->count);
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
    if (!smooth) return 0;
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

/* ---- the scissor, on the CPU: the GS interpolates every value linearly on the screen, so a cut is exact ---- */

static DhdrVertex *cut;
static uint32_t cut_capacity;

static DhdrVertex between(const DhdrVertex *a, const DhdrVertex *b, float t)
{
    DhdrVertex v;
    const float *from = &a->x, *to = &b->x;
    float *out = &v.x;
    for (int i = 0; i < 7; i++) out[i] = from[i] + (to[i] - from[i]) * t;
    v.rgba = 0;
    for (int i = 0; i < 32; i += 8) {
        float x = a->rgba >> i & 255, y = b->rgba >> i & 255;
        v.rgba |= (uint32_t)(x + (y - x) * t + 0.5f) << i;
    }
    return v;
}

static int cut_room(uint32_t wanted)
{
    if (wanted <= cut_capacity) return 1;
    wanted += wanted / 2 + 1024;
    DhdrVertex *grown = realloc(cut, wanted * sizeof *cut);
    if (!grown) { dhdr_memory_report("scissor", wanted * sizeof *cut); return 0; }
    cut = grown; cut_capacity = wanted;
    return 1;
}

static inline float32x4_t inverse4(float32x4_t x)
{
    float32x4_t r = vrecpeq_f32(x);
    r = vmulq_f32(r, vrecpsq_f32(x, r));
    return vmulq_f32(r, vrecpsq_f32(x, r));
}

/* Translated VU1 batches' vertices (gs_mesh.h GsMeshVertex) as the GS would get them: native.wgsl
   native_mesh_vertex, without its test for the guard band: a vertex off it lands on a 1/16 pixel too.
   The VU thread clipped at the near bound, so w > 0 in every triangle. */
static void mesh_vertices(DhdrVertex *o, const DhdrVertex *in, uint32_t n, const DhdrNativeConstants *k)
{
    const float32x4_t move = {0.5f - k->mesh_offset[0] * 0.0625f, 0.5f - k->mesh_offset[1] * 0.0625f, 0, 0};
    const float32x4_t scale = {0.0625f, 0.0625f, k->mesh_offset[3] / 16, 0}, zero = vdupq_n_f32(0);
    const float32x4_t most = {1e30f, 1e30f, k->mesh_offset[2], 1e30f}, least = {-1e30f, -1e30f, 0, -1e30f};
    const float32x4_t fog_a = vdupq_n_f32(k->mesh_fog[0]), fog_b = vdupq_n_f32(k->mesh_fog[1]), fog_c = vdupq_n_f32(k->mesh_fog[2]);
    for (uint32_t i = 0; i < n; i++) {
        const float32x4_t clip = vld1q_f32(&in[i].x), uv = vld1q_f32(&in[i].t);   /* u, v, uz, rgba */
        const float32x4_t q = inverse4(vdupq_lane_f32(vget_high_f32(clip), 1));
        float32x4_t at = vminq_f32(vmaxq_f32(vmulq_f32(clip, q), least), most);
        at = vcvtq_f32_s32(vcvtq_n_s32_f32(vsetq_lane_f32(0, at, 3), 4));   /* FTOI4: Z has 24 bits, so 28 */
        at = vmlaq_f32(move, at, scale);
        const float32x4_t stq = vmulq_f32(uv, q);
        const float32x4_t fog = vmaxq_f32(vminq_f32(vmlaq_f32(fog_a, fog_b, q), fog_c), zero);
        const uint32_t rgba = in[i].rgba;
        vst1_f32(&o[i].x, vget_low_f32(at));
        vst1q_lane_f32(&o[i].z, at, 2);
        vst1_f32(&o[i].s, vget_low_f32(stq));
        vst1q_lane_f32(&o[i].q, stq, 2);
        vst1q_lane_f32(&o[i].fog, vmulq_n_f32(fog, 1 / 255.0f), 0);
        o[i].rgba = rgba;
    }
}

/* The command's triangles inside box (left, top, right, bottom): its vertices (in *verts_out, either
   cut or directly p->vertices + low when unclipped non-mesh), and its indices in ring_indices. */
static uint32_t gather(const DhdrPicture *p, const DhdrCommand *c, const uint32_t *indices, const float box[4],
                       uint32_t *index_count, const DhdrVertex **verts_out)
{
    uint32_t low = c->first, high = c->first + c->count - 1;
    if (indices) {
        low = ~0u; high = 0;
        for (uint32_t i = c->first; i < c->first + c->count; i++) {
            uint32_t idx = indices[i];
            if (idx < low) low = idx;
            if (idx > high) high = idx;
        }
    }
    *index_count = 0;
    *verts_out = NULL;
    if (high >= p->vertex_count) return 0;
    uint32_t n = high - low + 1;
    int mesh = (c->constants.flags & F_MESH) != 0, cull = mesh && !(c->constants.flags & F_TWO_SIDED);
    /* A command joins batches from all over the picture: then only the vertices it uses, in the order of use. */
    static uint32_t *place, place_capacity;   /* a picture's vertex: 1 + its place in this command */
    const DhdrVertex *from = p->vertices + low;
    const int packed = indices && n > c->count / 2 + 64;
    if (ring_index_at + c->count > RING_INDICES) { counts.no_room++; return 0; }
    uint16_t *out_index = ring_indices[ring_now] + ring_index_at;
    const uint32_t tri_count = c->count - (c->count % 3);
    if (packed) {
        if (place_capacity < p->vertex_count) {
            free(place);
            place_capacity = p->vertex_count + p->vertex_count / 2;
            if (!(place = calloc(place_capacity, sizeof *place))) { place_capacity = 0; counts.no_room++; return 0; }
        }
        if (!cut_room(c->count)) return 0;
        n = 0;
        const float bx0 = box[0], by0 = box[1], bx1 = box[2], by1 = box[3];
        unsigned any_out = 0;
        for (uint32_t i = 0; i < c->count; i++) {
            const uint32_t idx = indices[c->first + i];
            uint32_t at = place[idx];
            if (!at) {
                const DhdrVertex v = p->vertices[idx];
                cut[n] = v;
                if (!mesh) any_out |= (v.x < bx0) | (v.y < by0) | (v.x > bx1) | (v.y > by1);
                place[idx] = at = ++n;
            }
            if (!mesh && i < tri_count) out_index[i] = (uint16_t)(at - 1);
        }
        if (!mesh && !any_out) {
            for (uint32_t i = c->first; i < c->first + c->count; i++) place[indices[i]] = 0;
            if (n > 65536) { counts.no_room++; return 0; }
            *verts_out = cut;
            *index_count = tri_count;
            return tri_count ? n : 0;
        }
        from = cut;
    } else if (!mesh) {
        const float bx0 = box[0], by0 = box[1], bx1 = box[2], by1 = box[3];
        unsigned any_out = 0;
        for (uint32_t i = 0; i < n; i++) {
            const float vx = from[i].x, vy = from[i].y;
            if (vx < bx0 || vy < by0 || vx > bx1 || vy > by1) { any_out = 1; break; }
        }
        if (!any_out) {
            if (n > 65536) { counts.no_room++; return 0; }
            if (indices) {
                const uint32_t *src = indices + c->first;
                const uint32x4_t base_v = vdupq_n_u32(low);
                uint32_t i = 0;
                for (; i + 4 <= tri_count; i += 4)
                    vst1_u16(out_index + i, vmovn_u32(vsubq_u32(vld1q_u32(src + i), base_v)));
                for (; i < tri_count; i++) out_index[i] = (uint16_t)(src[i] - low);
            } else {
                for (uint32_t i = 0; i < tri_count; i++) out_index[i] = (uint16_t)i;
            }
            *verts_out = from;
            *index_count = tri_count;
            return tri_count ? n : 0;
        }
    }
    if (!cut_room(n)) {
        if (packed) for (uint32_t i = c->first; i < c->first + c->count; i++) place[indices[i]] = 0;
        return 0;
    }
    if (mesh) mesh_vertices(cut, from, n, &c->constants);
    else if (from != cut) memcpy(cut, from, n * sizeof *cut);
    uint32_t made_indices = 0;
    for (uint32_t i = 0; i + 2 < c->count; i += 3) {
        uint32_t at[3];
        unsigned all = 15, any = 0;
        for (int k = 0; k < 3; k++) {
            at[k] = packed ? place[indices[c->first + i + k]] - 1 : (indices ? indices[c->first + i + k] : c->first + i + k) - low;
            const DhdrVertex *v = &cut[at[k]];
            unsigned out = (v->x < box[0]) | (v->y < box[1]) << 1 | (v->x > box[2]) << 2 | (v->y > box[3]) << 3;
            all &= out; any |= out;
        }
        if (all) continue;
        if (cull) {
            const DhdrVertex *v0 = &cut[at[0]], *v1 = &cut[at[1]], *v2 = &cut[at[2]];
            if ((v1->x - v0->x) * (v2->y - v0->y) - (v1->y - v0->y) * (v2->x - v0->x) >= 0) continue;
        }
        if (!any) {
            if (ring_index_at + made_indices + 3 > RING_INDICES) { counts.no_room++; break; }
            for (int k = 0; k < 3; k++) out_index[made_indices++] = at[k];
            continue;
        }
        DhdrVertex shape[2][8];
        int count = 3, side = 0;
        for (int k = 0; k < 3; k++) shape[0][k] = cut[at[k]];
        for (int edge = 0; edge < 4 && count; edge++) {
            if (!(any >> edge & 1)) continue;
            const DhdrVertex *in = shape[side];
            DhdrVertex *out = shape[side ^= 1];
            int made = 0;
            for (int k = 0; k < count; k++) {
                const DhdrVertex *a = &in[k], *b = &in[(k + 1) % count];
                float sign = edge < 2 ? 1 : -1;
                float da = ((edge & 1 ? a->y : a->x) - box[edge]) * sign, db = ((edge & 1 ? b->y : b->x) - box[edge]) * sign;
                if (da >= 0) out[made++] = *a;
                if ((da >= 0) != (db >= 0)) out[made++] = between(a, b, da / (da - db));
            }
            count = made;
        }
        if (count < 3) continue;
        if (!cut_room(n + count)) break;
        if (ring_index_at + made_indices + 3 * (count - 2) > RING_INDICES) { counts.no_room++; break; }
        memcpy(cut + n, shape[side], count * sizeof *cut);
        for (int k = 2; k < count; k++) { out_index[made_indices++] = n; out_index[made_indices++] = n + k - 1; out_index[made_indices++] = n + k; }
        n += count;
    }
    if (packed) for (uint32_t i = c->first; i < c->first + c->count; i++) place[indices[i]] = 0;
    if (n > 65536) { counts.no_room++; return 0; }   /* shortcut: 16-bit indices; split the command if the log ever counts one */
    *verts_out = cut;
    *index_count = made_indices;
    return made_indices ? n : 0;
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
    if (!from->texture || from->depth || w <= 0 || h <= 0) return 0;
    if (v->constants.tex[0] == CT16 && v->constants.slot[0][2] == 0) {
        const DhdrVertex *first = &p->vertices[indices ? indices[c->first] : c->first];
        if (first->x < x + 8) { green_of[c->target] = 0; return 1; }   /* the page as it was: the copy stands for it */
        h /= 2;   /* 16-bit pages are twice as high */
        aim(c->target, -1);
        bind_tex(from->texture);
        sampler(1, 1, 0, 0);
        copy_quad(x, y, x + w, y + h, (float)x / from->w, (float)y / from->h, (float)(x + w) / from->w, (float)(y + h) / from->h);
        green_of[c->target] = (int16_t)(source + 1);
        return 1;
    }
    if (v->constants.tex[0] == CT32 && v->constants.slot[0][2] == WIDE && green_of[source] == c->target + 1) {
        aim(c->target, -1);
        bind_tex(from->texture);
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
    if (!s->texture) return;
    if (flags & F_TEXTURED && c->convert >= 0 && shuffle(p, c, indices)) return;
    int textured = (flags & F_TEXTURED) != 0, tfx = flags >> 2 & 3, tcc = textured && (flags & F_TCC);
    uint32_t mask = c->color_mask, key = c->blend_key, src = key >> 1 & 31, dst = key >> 6 & 31, op = key >> 11 & 7;
    if (key & 1 && src == D3D_ZERO && dst == D3D_ONE) { key = 0; mask &= 8; }   /* pipelines.rs without_kept_colour */
    if (!mask && !(c->depth_key & 4)) return;
    if (key & 1 && flags & F_PREMULTIPLIED && src == D3D_ONE) src = D3D_SA;     /* As stops at 1 here */
    /* vitaGL has no blend colour: FIX goes in as the pixel's alpha (the target's alpha is then left alone) */
    int fixed = key & 1 && (src == D3D_F || src == D3D_IF || dst == D3D_F || dst == D3D_IF);
    if (fixed) {
        src = src == D3D_F ? D3D_SA : src == D3D_IF ? D3D_ISA : src;
        dst = dst == D3D_F ? D3D_SA : dst == D3D_IF ? D3D_ISA : dst;
        mask &= 7;
    }
    int by_alpha = key & 1 && (src == D3D_SA || src == D3D_ISA || dst == D3D_SA || dst == D3D_ISA);
    if (textured && tfx >= 2) counts.highlight++;

    /* the texture */
    GLuint self = 0;
    if (textured && c->texture_surface == c->target) { hud_settle(c->target); self = spare_copy(s); counts.bound_self++; }
    aim(c->target, c->depth);
    int hud = hud_draw(c);
    if (hud && (c->texture_surface >= 0 || skin_of(k) || (flags & (F_FOG | F_MESH)) == F_FOG || (key & 1 && (src == D3D_DA || src == D3D_IDA || dst == D3D_DA || dst == D3D_IDA)))) {
        static unsigned said;
        if (said++ < 8) say("vita hud: into the surface: texture surface %d, flags %x, blend %x", c->texture_surface, (unsigned)flags, (unsigned)key);
        hud_settle(c->target);
        hud = 0;
    }
    float su = 1, sv = 1, tu = 0, tv = 0;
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
        const Surface *from = &drawing->surface[c->texture_surface];
        if (!from->texture || from->depth) { counts.zreads++; return; }
        bind_tex(self ? self : from->texture);
        sampler(1, 1, (flags & F_LINEAR) != 0, 0);
        float w = self ? spare_w : from->w, h = self ? spare_h : from->h;
        su = k->tex_size[0] / w; sv = k->tex_size[1] / h;
        tu = k->tex_offset[0] / w; tv = k->tex_offset[1] / h;
    } else if (textured && t) {
        View v = {.look = look, .linear = (flags & F_LINEAR) != 0,
                  .mips = !hud && flags & F_MESH && flags & F_LINEAR && (c->depth_key & 3) >= 2 && mips_wanted()};
        uint32_t w = k->tex_size[0] < t->w ? k->tex_size[0] : t->w, h = k->tex_size[1] < t->h ? k->tex_size[1] : t->h;
        axis(k->wrap[0], k->region[0], k->region[1], w, &v.x, &v.w, &v.wrap_u);
        axis(k->wrap[1], k->region[2], k->region[3], h, &v.y, &v.h, &v.wrap_v);
        su = (float)k->tex_size[0] / v.w; sv = (float)k->tex_size[1] / v.h;
        const DhdrTexture *sharp = c->replacement;   /* the font's (font_sharp.c), the same picture some times larger */
        const uint32_t larger = sharp ? sharp->w / t->w : 0;
        if (larger && sharp->w == t->w * larger && sharp->h == t->h * larger) {
            const View big = {.x = v.x * larger, .y = v.y * larger, .w = v.w * larger, .h = v.h * larger, .look = v.look,
                              .wrap_u = v.wrap_u, .wrap_v = v.wrap_v, .linear = 1};
            bind_view(c->replacement, &big);
        } else bind_view(t, &v);
        if (v.wrap_u) tu = -(float)v.x / v.w;
        if (v.wrap_v) tv = -(float)v.y / v.h;
    } else {
        if (textured) return;   /* a conversion with no decoded texture under it */
        bind_tex(white);
    }

    float box[4] = {c->scissor[0] > 0 ? c->scissor[0] : 0, c->scissor[1] > 0 ? c->scissor[1] : 0,
                    c->scissor[2] < (int)s->w ? c->scissor[2] : s->w, c->scissor[3] < (int)s->h ? c->scissor[3] : s->h};
    if (box[2] <= box[0] || box[3] <= box[1]) return;
    /* A whole-screen scissor is the target's own edge: the GPU cuts there (the rows under it are nobody's). */
    if (box[0] == 0) box[0] = -1e5f;
    if (box[1] == 0) box[1] = -1e5f;
    if (box[2] >= s->w) box[2] = 1e5f;
    if (box[3] >= (c->scissor[2] >= 640 ? 448 : s->h)) box[3] = 1e5f;
    if (!ring[ring_now]) room(0);
    if (flags & F_STATIC && !raw_ready) { counts.no_room++; return; }
    const int gpu = raw_ready && indices && (flat_on || flags & F_MESH);   /* its vertices and its scissor are the GPU's from here on */
    const uint64_t gathering = gl_timers && !gpu ? now_us() : 0;
    const DhdrVertex *verts = cut;
    uint32_t index_first = ring_index_at, triangles = 0, count = gpu ? 0 : gather(p, c, indices, box, &triangles, &verts);
    const uint64_t gathered = gl_timers && !gpu ? now_us() : 0;
    if (gl_timers && !gpu) spent[3] += gathered - gathering;
    if (!count && !gpu) return;
    if (gpu) counts.gpu++;
    if (flags & F_FOG && c->texture_surface >= 0 && !gpu) {   /* a big dense cloud, now and then: a dark one was seen on the console only */
        static uint32_t said_at;
        const uint16_t *t = &ring_indices[ring_now][index_first];
        const DhdrVertex *a = &verts[t[0]], *b = &verts[t[1]], *d = &verts[t[2]];
        const float wide = fmaxf(a->x, fmaxf(b->x, d->x)) - fminf(a->x, fminf(b->x, d->x));
        if (wide > 60 && a->rgba >> 24 >= 0x30 && counts.draws - said_at > 20000) {
            said_at = counts.draws;
            say("vita cloud: %.0f wide at %.0f %.0f, %u vertices of surface %d, rgba %08x, fog %.2f, blend %x, Z %x at %.0f", wide, a->x, a->y,
                (unsigned)count, c->texture_surface, (unsigned)a->rgba, a->fog, (unsigned)key, (unsigned)c->depth_key, a->z);
        }
    }

    /* the vertices, in GS units over the shader's (dhd_render.h DhdrVertex; native.wgsl combine) */
    float unit = by_alpha || flags & F_PREMULTIPLIED ? 128 : 255;
    int alpha_apart = unit == 128 && mask & 8;   /* a colour blended on As leaves with alpha As / 128; the target keeps As / 255 */
    const int as_colour = (flags & F_AS_COLOUR) != 0;
    const int fogs = (flags & F_FOG) != 0 && !as_colour;
    Corner *corners = count ? room(count + (alpha_apart ? count : 0)) : NULL, *apart = corners ? corners + count : NULL;
    if (count && !corners) return;
    ring_index_at += triangles;
    float rgb = textured ? tfx == 1 ? 0 : 1 / 128.0f : 1 / 255.0f;
    float alpha = !tcc ? 1 / unit : flags & F_TEXA ? k->texa_alpha / 128 / unit : 255 / 128.0f / unit;
    float whole = tcc && tfx == 1 ? (flags & F_TEXA ? k->texa_alpha : 255) / unit : 0;   /* the texel's alpha alone */
    int perspective = textured, all_q1 = 1;
    for (uint32_t i = 0; i < count; i++) {
        const float qv = verts[i].q;
        if (qv != 1.0f) {
            all_q1 = 0;
            if (!(qv > 1e-20f)) { perspective = 0; break; }
        }
    }
    /* a colour is its bytes times by plus add, but for the few forms where all four are its alpha */
    const float set_alpha = fixed ? clamp1(c->blend_fix / 128.0f) : whole;
    const float32x4_t by = {rgb, rgb, rgb, set_alpha ? 0 : alpha}, add = {rgb ? 0 : 1, rgb ? 0 : 1, rgb ? 0 : 1, set_alpha};
    const float32x4_t target_alpha = {1, 1, 1, 128 / 255.0f}, one = vdupq_n_f32(1);
    if (count && !as_colour && !alpha_apart && (!textured || all_q1)) {
        for (uint32_t i = 0; i < count; i++) {
            const DhdrVertex *v = &verts[i];
            Corner *o = &corners[i];
            const float32x4_t place = vsetq_lane_f32(1, vld1q_f32(&v->x), 3);
            const float32x2_t uv = vld1_f32(&v->s);
            const uint8x8_t bytes = vreinterpret_u8_u32(vld1_dup_u32(&v->rgba));
            const float32x4_t colour = vmlaq_f32(add, vcvtq_f32_u32(vmovl_u16(vget_low_u16(vmovl_u8(bytes)))), by);
            vst1q_f32(&o->x, place);
            vst1_f32(&o->u, uv);
            o->f = fogs ? v->fog : 1.0f;
            vst1q_f32(&o->r, colour);
        }
    } else if (count && !as_colour && !alpha_apart && perspective) {
        uint32_t i = 0;
        for (; i + 4 <= count; i += 4) {
            const float qarr[4] = {verts[i].q, verts[i + 1].q, verts[i + 2].q, verts[i + 3].q};
            const float32x4_t inv4 = inverse4(vld1q_f32(qarr));
            float warr[4];
            vst1q_f32(warr, inv4);
            for (uint32_t j = 0; j < 4; j++) {
                const DhdrVertex *v = &verts[i + j];
                Corner *o = &corners[i + j];
                const float32x4_t w = vdupq_n_f32(warr[j]);
                const float32x4_t place = vmulq_f32(vsetq_lane_f32(1, vld1q_f32(&v->x), 3), w);
                const float32x2_t uv = vmul_f32(vld1_f32(&v->s), vget_low_f32(w));
                const uint8x8_t bytes = vreinterpret_u8_u32(vld1_dup_u32(&v->rgba));
                const float32x4_t colour = vmlaq_f32(add, vcvtq_f32_u32(vmovl_u16(vget_low_u16(vmovl_u8(bytes)))), by);
                vst1q_f32(&o->x, place);
                vst1_f32(&o->u, uv);
                o->f = fogs ? v->fog : 1.0f;
                vst1q_f32(&o->r, colour);
            }
        }
        for (; i < count; i++) {
            const DhdrVertex *v = &verts[i];
            Corner *o = &corners[i];
            const float32x4_t w = inverse4(vld1q_dup_f32(&v->q));
            const float32x4_t place = vmulq_f32(vsetq_lane_f32(1, vld1q_f32(&v->x), 3), w);
            const float32x2_t uv = vmul_f32(vld1_f32(&v->s), vget_low_f32(w));
            const uint8x8_t bytes = vreinterpret_u8_u32(vld1_dup_u32(&v->rgba));
            const float32x4_t colour = vmlaq_f32(add, vcvtq_f32_u32(vmovl_u16(vget_low_u16(vmovl_u8(bytes)))), by);
            vst1q_f32(&o->x, place);
            vst1_f32(&o->u, uv);
            o->f = fogs ? v->fog : 1.0f;
            vst1q_f32(&o->r, colour);
        }
    } else for (uint32_t i = 0; i < count; i++) {
        const DhdrVertex *v = &verts[i];
        Corner *o = &corners[i];
        const float32x4_t head = vld1q_f32(&v->x), q = vld1q_dup_f32(&v->q);
        const float32x4_t w = perspective ? inverse4(q) : one;
        const float32x4_t place = vmulq_f32(vsetq_lane_f32(1, head, 3), w);
        float32x2_t uv = vld1_f32(&v->s);
        if (textured) uv = vmul_f32(uv, vget_low_f32(perspective ? w : inverse4(vmaxq_f32(q, vdupq_n_f32(1e-30f)))));
        const uint8x8_t bytes = vreinterpret_u8_u32(vld1_dup_u32(&v->rgba));
        float32x4_t colour = vcvtq_f32_u32(vmovl_u16(vget_low_u16(vmovl_u8(bytes))));
        if (as_colour) {
            const float a = v->rgba >> 24, all = textured ? a * (255 / 16384.0f) : a / 128;
            colour = vsetq_lane_f32(set_alpha ? set_alpha : a * alpha, vdupq_n_f32(all), 3);
        } else colour = vmlaq_f32(add, colour, by);
        vst1q_f32(&o->x, place);
        vst1_f32(&o->u, uv);
        o->f = fogs ? v->fog : 1.0f;
        vst1q_f32(&o->r, colour);
        if (alpha_apart) {
            vst1q_f32(&apart[i].x, place);
            vst1_f32(&apart[i].u, uv);
            apart[i].f = 1.0f;
            vst1q_f32(&apart[i].r, vmulq_f32(colour, target_alpha));
        }
    }
    if (gl_timers && !gpu) spent[4] += now_us() - gathered;

    int test = c->depth_key & 3, writes = (c->depth_key & 4) != 0;
    static const GLenum compare[4] = {GL_NEVER, GL_ALWAYS, GL_GEQUAL, GL_GREATER};
    const float uv[4] = {su, sv, tu, tv};
    float scale[4], move[4], tests[2] = {7, 0};
    if (gpu) {
        vst1q_f32(scale, by); vst1q_f32(move, add);
        if (as_colour) {   /* rgb is the alpha: over 128, and through a texture times its 255 / 128 */
            scale[0] = scale[1] = scale[2] = textured ? 255 / 16384.0f : 1 / 128.0f;
            move[0] = move[1] = move[2] = 0;
        }
        if (!fixed) alpha_values(k, unit, tests);
    } else if (fixed) tests[0] = 7;
    else alpha_values(k, unit, tests);
    const GLenum how = op == 2 ? GL_FUNC_SUBTRACT : op == 3 ? GL_FUNC_REVERSE_SUBTRACT : GL_FUNC_ADD;
    if (hud) {
        HudDraw d = {.corners = corners, .first = index_first, .count = triangles, .texture = gls.tex, .op = how, .src = factor(src), .dst = factor(dst),
                     .blend = (key & 1) != 0, .mask = mask, .uv = {su, sv, tu, tv}, .tests = {tests[0], tests[1]}, .command = *c,
                     .base = emulated && gpu ? raw_base[c - p->commands] : 0, .as_colour = as_colour};
        if (gpu) { memcpy(d.box, box, sizeof box); memcpy(d.by, scale, sizeof scale); memcpy(d.add, move, sizeof move); }
        if (hud_keep(c->target, &d)) { counts.draws++; return; }
        hud_settle(c->target);
        bind_tex(d.texture);
        aim(c->target, c->depth);
    }
    set_depth(c->depth_key != 0, compare[test], writes);
    set_blend((key & 1) != 0, how, factor(src), factor(dst));
    set_color_mask(alpha_apart ? mask & 7 : mask);
    if (gpu) draw_mesh(c, emulated ? raw_base[c - p->commands] : 0, box, uv, scale, move, as_colour, tests);
    else {
        texture_matrix(su, sv, tu, tv);
        glUniform1f(u_test, tests[0]); glUniform1f(u_cut, tests[1]);
        glUniform1f(u_env, 0);
        if (fogs) scene_fog(k->fog);
        draw_corners(corners, index_first, triangles);
    }
    counts.draws++;
    if (!alpha_apart) return;

    /* The further pass touches the pixels the first one wrote: those whose Z it left there. */
    if (c->depth_key && writes) set_depth(1, GL_EQUAL, 0);
    else set_depth(c->depth_key != 0, compare[test], 0);
    set_blend(0, 0, 0, 0);
    set_color_mask(8);
    if (gpu) {
        scale[3] *= 128 / 255.0f; move[3] *= 128 / 255.0f;
        alpha_values(k, 255, tests);
        draw_mesh(c, emulated ? raw_base[c - p->commands] : 0, box, uv, scale, move, as_colour, tests);
        return;
    }
    use_program(program);
    alpha_test(k, 255);
    draw_corners(apart, index_first, triangles);
}

/* A rectangle of a surface into another (or itself), or pixels into one. */
static void copy(const DhdrCommand *c)
{
    if (c->target < 0 || !drawing->surface[c->target].texture || drawing->surface[c->target].depth || c->w <= 0 || c->h <= 0) return;
    float w = c->w, h = c->h;
    GLuint name = 0;
    if (c->kind == DHDR_CMD_IMPORT) {
        glGenTextures(1, &name);
        bind_tex(name);
        upload(c->pixels, c->w, c->h);
        sampler(1, 1, 0, 0);
        aim(c->target, -1);
        copy_quad(c->x, c->y, c->x + w, c->y + h, 0, 0, 1, 1);
        glDeleteTextures(1, &name);
        gls.tex = 0;
        return;
    }
    if (c->source < 0) return;
    const Surface *from = &drawing->surface[c->source];
    if (!from->texture || from->depth) { counts.zreads++; return; }
    float sw = from->w, sh = from->h;
    if (c->source == c->target) { name = spare_copy(from); sw = spare_w; sh = spare_h; }
    aim(c->target, -1);
    bind_tex(name ? name : from->texture);
    sampler(1, 1, 0, 0);
    copy_quad(c->x, c->y, c->x + w, c->y + h, c->sx / sw, c->sy / sh, (c->sx + w) / sw, (c->sy + h) / sh);
}

int dhdr_native_picture_indexed(DhdrNative *n, const DhdrPicture *p, const uint32_t *indices, uint32_t index_count,
                                DhdrPictureResult *out)
{
    static unsigned pictures;
    uint64_t began = now_us();
    start();
    bury();
    memset(out, 0, sizeof *out);
    drawing = n;
    ring_now = (ring_now + 1) % RINGS;
    ring_at = ring_index_at = 0;
    bound_target = bound_depth = -2;
    gl_state_reset();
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
        if (!n->movie) glGenTextures(1, &n->movie);
        bind_tex(n->movie);
        upload(p->movie, p->movie_width, p->movie_height);
        sampler(1, 1, 1, 0);
        n->movie_w = p->movie_width; n->movie_h = p->movie_height;
        n->display = -3;
        out->shown = 1; out->display_width = p->movie_width; out->display_height = p->movie_height;
    } else if (p->display_surface != -1) {
        n->display = p->display_surface;
        if (n->display >= 0) shown_surfaces |= 1ull << n->display;
        memcpy(n->shown, p->display, sizeof n->shown);
        out->shown = 1; out->display_width = p->display[5]; out->display_height = p->display[6];
    }
    out->draws = p->command_count;
    if (++pictures <= 5 || pictures % 60 == 0) {
        say("vita gl: picture %u, %u commands, %u vertices, display %d; so far %u draws; not drawn: %u conversions, %u Z reads, "
            "%u alpha uploads; %u meshes (%u on the GPU), %u read their target, %u highlight, %u without room, HUD %u on the screen %u not; %u textures with smaller levels, %u us each; error %x", pictures, (unsigned)p->command_count,
            (unsigned)p->vertex_count, (int)p->display_surface, (unsigned)counts.draws, (unsigned)counts.conversions,
            (unsigned)counts.zreads, (unsigned)counts.alpha, (unsigned)counts.meshes, (unsigned)counts.gpu, (unsigned)counts.bound_self,
            (unsigned)counts.highlight, (unsigned)counts.no_room, hud_direct, hud_into_surface, mips_made, mips_made ? mips_us / mips_made : 0, glGetError());
    }
    spent[0] += now_us() - began;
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
    vita_drawing_at = 0x20000;
    vglSwapBuffers(GL_FALSE);
    vita_drawing_at = 0;
    static unsigned swaps;
    if (++swaps == 8) test_read();
    look();
    static int hold = -1;   /* DHD_VITA_HOLD=n: the n-th picture stays, for the same scene drawn by two settings */
    if (hold < 0) { const char *v = getenv("DHD_VITA_HOLD"); hold = v ? atoi(v) : 0; }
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
static int guide_load(GLuint texture, int page, int lit)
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
    if (ok) {
        bind_tex(texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, SCREEN_W, SCREEN_H, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    } else say("vita guide: %s not shown: %s", path, image.message);
    png_image_free(&image);
    free(pixels);
    return ok;
}
static void guide_draw(void)
{
    static GLuint picture[2];
    static int shown = -1, good;
    static uint64_t began;
    const int page = guide_asked;
    if (page < 0) {
        if (picture[0]) { glDeleteTextures(2, picture); picture[0] = 0; shown = -1; gls.tex = 0; }
        return;
    }
    if (!picture[0]) glGenTextures(2, picture);
    if (shown != page) {
        good = guide_load(picture[0], page, 0) && guide_load(picture[1], page, 1);
        shown = page;
        began = now_us();
        say("vita guide: page %d", page);
    }
    if (!good) return;
    project(SCREEN_W, SCREEN_H, 1);
    bind_tex(picture[0]);
    copy_quad(0, 0, SCREEN_W, SCREEN_H, 0, 0, 1, 1);
    int whole = 0, i = 0;
    for (int k = 0; k < GUIDE_STEPS; k++) whole += guide_step[page][k].fields;
    int at = (int)((now_us() - began) * 60 / 1000000 % (unsigned)whole);
    while (at >= guide_step[page][i].fields) at -= guide_step[page][i++].fields;
    bind_tex(picture[1]);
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
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    bound_target = bound_depth = -2;
    gl_state_reset();
    project(SCREEN_W, SCREEN_H, 1);
    fill(SCREEN_W, SCREEN_H, getenv("DHD_VITA_PATTERN") ? 0.3f : 0, 1);
    float x = r->rect[0], y = r->rect[1], w = r->rect[2], h = r->rect[3], u0 = 0, v0 = 0, u1 = 1, v1 = 1, texel[2] = {0, 0};
    if (n->display == -3) bind_tex(n->movie);
    else {
        if (n->display < 0 || !n->surface[n->display].texture || n->surface[n->display].depth) { spent[1] += now_us() - began; return 1; }
        const Surface *from = &n->surface[n->display];
        const uint32_t *d = n->shown;   /* native.wgsl native_scanout: origin 3, 4; size 5, 6; row shift 7 */
        u0 = (float)d[3] / from->w; v0 = (float)d[4] / from->h;
        u1 = u0 + (float)d[5] / from->w; v1 = v0 + (float)(d[6] >> d[7]) / from->h;
        bind_tex(from->texture);
        sampler(1, 1, 1, 0);
        if (smooth && scene_begun >> n->display & 1 && !(hud_plain >> n->display & 1)) { texel[0] = 1.0f / from->w; texel[1] = 1.0f / from->h; }
    }
    if (texel[0]) smooth_quad(x, y, x + w, y + h, u0, v0, u1, v1, texel);
    else copy_quad(x, y, x + w, y + h, u0, v0, u1, v1);
    const int hud = n->display >= 0 ? hud_of(n->display) : -1;
    if (hud >= 0) {   /* the surface's pixels to the screen's */
        const Surface *from = &n->surface[n->display];
        const float across = w / ((u1 - u0) * from->w), down = h / ((v1 - v0) * from->h);
        const float m[16] = {2 * across / SCREEN_W, 0, 0, 2 * (x - u0 * from->w * across) / SCREEN_W - 1,
                             0, -2 * down / SCREEN_H, 0, 1 - 2 * (y - v0 * from->h * down) / SCREEN_H, 0, 0, 2, -1, 0, 0, 0, 1};
        memcpy(projection, m, sizeof projection);
        projection_gen++;
        hud_play(hud, 7);
    }
    guide_draw();
    if (getenv("DHD_VITA_PATTERN")) {   /* PATTERN: each surface small along the top, and white, over grey */
        for (int i = 0; i < SURFACES; i++)
            if (n->surface[i].texture && !n->surface[i].depth) {
                bind_tex(n->surface[i].texture);
                copy_quad(10 + i * 110, 10, 110 + i * 110, 90, 0, 0, 1, 1);
            }
        bind_tex(white);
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
