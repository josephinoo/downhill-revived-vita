/* particles.inc against overlay A's own programs 2E48 and 0E10, from random points round a race's camera: the same triangles in the same
   order, corners within a sixteenth of a pixel, which the VU cuts them to, and a few steps of its 24-bit floats (the camera's
   numbers are near 10,000,000, so a step is 1 / w of a pixel), and a step of fog. Built like test_pass.c:
   test_particles vutext.bin overlay-a.bin */
#include "ps2asm.h"
#include "memory.h"
#include "../gs/gs_mesh.h"
#include <arm_neon.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uintptr_t guest_base;
unsigned host_fp_csr(void) { return 0; }
void host_fp_set_csr(unsigned csr) { (void)csr; }
void host_vu1_file(uint32_t address) { (void)address; }
uint64_t host_cycles(void) { return 0; }

enum { MESH_ON, MESH_SKIP, GS_PATH_MESH = 0x101 };
static ps2_cpu vu1;
static ps2_q128 memory[2][1024];
static struct { int state, mode; } mesh = {MESH_ON, MESH_SKIP};
static void *data_mem(int unit) { (void)unit; return memory[1]; }
static int vu1c_overlay_a(void) { return 1; }
typedef struct { float x, y, z, s, t, fog; uint32_t rgba; float w; } Corner;
static struct { Corner c[2][8192]; unsigned n[2]; } drawn;
static void corner(int which, Corner c) { if (drawn.n[which] < 8192) drawn.c[which][drawn.n[which]++] = c; }

static void graphics_gif_feed(unsigned path, const uint32_t *words, unsigned count)
{
    const GsMeshHeader *h = (const GsMeshHeader *)words;
    const GsMeshVertex *v = (const GsMeshVertex *)(h + 1);
    const uint16_t *index = (const uint16_t *)(v + h->vertices);
    if (path != GS_PATH_MESH || count * 4 < sizeof *h + h->vertices * sizeof *v + h->indices * 2 || h->vertices > GS_MESH_MAX_ITEM_VERTICES) { puts("a bad item"); exit(1); }
    for (unsigned i = 0; i < h->indices; i++) {
        const GsMeshVertex *p = &v[index[i]];
        if (index[i] >= h->vertices) { puts("a bad index"); exit(1); }
        const float fog = h->fog[0] + h->fog[1] / p->w;
        corner(1, (Corner){p->x / p->w, p->y / p->w, p->z / p->w, p->u, p->v, fog > h->fog[2] ? h->fog[2] : fog, p->rgba, p->w});
    }
}
#include "particles.inc"

/* The packet that the program kicks, as triangles: 2E48's strip, whose PRIM another packet sets, or 0E10's sprites. */
static struct { Corner v[3]; unsigned n; } strip;
static int kick(void *opaque, unsigned address)
{
    (void)opaque;
    const ps2_q128 *m = memory[0], *tag = &m[address & 1023];
    const unsigned loops = tag->w[0] & 0x7FFF, regs = tag->w[1] >> 28;
    for (unsigned i = 0; i < loops; i++) {
        const ps2_q128 *r = tag + 1 + i * regs;
        if (regs == 5) {
            Corner c[2];
            if (r[4].w[3] & 0x8000) continue;
            for (unsigned k = 0; k < 2; k++) {
                const ps2_q128 *at = &r[2 + 2 * k];
                c[k] = (Corner){(float)at->w[0] / 16, (float)at->w[1] / 16, (float)r[4].w[2] / 16, (float)r[1 + 2 * k].w[0], (float)r[1 + 2 * k].w[1], (float)(r[4].w[3] >> 4 & 255),
                                (r[0].w[0] & 255) | (r[0].w[1] & 255) << 8 | (r[0].w[2] & 255) << 16 | (r[0].w[3] & 255) << 24};
            }
            static const uint8_t order[6] = {0, 1, 2, 1, 2, 3};
            for (unsigned k = 0; k < 6; k++) {
                Corner o = c[0];
                if (order[k] & 1) { o.x = c[1].x; o.s = c[1].s; }
                if (order[k] & 2) { o.y = c[1].y; o.t = c[1].t; }
                corner(0, o);
            }
        } else for (unsigned k = 0; k < 2; k++) {
            const ps2_q128 *q = r + 3 * k;
            strip.v[0] = strip.v[1]; strip.v[1] = strip.v[2];
            strip.v[2] = (Corner){(float)q[2].w[0] / 16, (float)q[2].w[1] / 16, (float)(int32_t)q[2].w[2] / 16, q[0].f[0] / q[0].f[2], q[0].f[1] / q[0].f[2], (float)(q[2].w[3] >> 4 & 255), 0xFFFFFFFFu};
            if (++strip.n >= 3 && !(q[2].w[3] & 0x8000)) for (unsigned j = 0; j < 3; j++) corner(0, strip.v[j]);
        }
    }
    return 0;
}

static uint32_t seed = 12345;
static uint32_t any(void) { seed ^= seed << 13; seed ^= seed >> 17; return seed ^= seed << 5; }
static float about(float middle, float spread) { return middle + spread * ((float)(any() % 20001) - 10000) / 10000; }
static void *load(const char *path, size_t size)
{
    FILE *f = fopen(path, "rb");
    void *p = calloc(1, size);
    if (!f || !fread(p, 1, size, f)) { fprintf(stderr, "no %s\n", path); exit(2); }
    fclose(f);
    return p;
}

int main(int argc, char **argv)
{
    static const float camera[4][4] = {{659.172f, 420.782f, -276.533f, 0.270035f}, {145.045f, 247.602f, -162.721f, 0.158898f},
                                       {-1944.88f, -1995.51f, 972.5f, -0.949649f}, {1.14543e7f, 1.13096e7f, 1.10856e7f, 5558.9f}};
    static const uint32_t place[4][4] = {{8, 8, 0x1F8, 0x1F8}, {0x208, 8, 0x3F8, 0x1F8}, {8, 0x208, 0x1F8, 0x3F8}, {0x208, 0x208, 0x3F8, 0x3F8}};
    if (argc < 3) return 2;
    guest_base = (uintptr_t)load(argv[1], 1 << 20) - (PS2_RAM_BASE + PS2_IMAGE_START);
    const uint8_t *code = load(argv[2], 16384);
    unsigned bad = 0;
    for (unsigned p = 0; p < 2; p++) {
        double corners = 0; unsigned unlike = 0; float off = 0;
        for (unsigned round = 0; round < 3000; round++) {
            static ps2_cpu cpu;
            ps2_q128 *m = memory[0];
            memset(&cpu, 0, sizeof cpu); memset(m, 0, sizeof memory[0]); memset(&strip, 0, sizeof strip);
            cpu.vf[0].f[3] = 1; cpu.vi[3] = 0x8000;
            for (unsigned i = 0; i < 4; i++) { memcpy(cpu.vf[1 + i].f, camera[i], 16); memcpy(m[i].f, camera[i], 16); }
            cpu.vf[27] = m[5] = (ps2_q128){.f = {104.644f, 80.7912f, 0, 0}}; cpu.vf[27].f[3] = 232367;
            cpu.vf[28] = (ps2_q128){.f = {-2048, -2048, -2049, 2048}};
            cpu.vf[29].f[3] = -13.186f; cpu.vf[31].f[3] = 245;
            const unsigned n = 1 + any() % 255;
            float x = about(-2480, 500), y = about(-1272, 200), z = about(5000, 900);
            for (unsigned i = 0; i < n; i++) {
                m[8 + i] = (ps2_q128){.f = {x, y, z, p ? about(0.5f, 0.5f) : about(0, 0.1f)}};
                x += about(0, p && !(i % 7) ? 60 : 4); y += about(0, 4); z += about(0, 4);
                m[264 + i] = (ps2_q128){.w = {any() % 33 - 16, any() % 33 - 16, any() % 33 - 16, any() % 21}};
            }
            if (p) {
                memcpy(m[520].w, place, sizeof place);
                m[524] = (ps2_q128){.w = {n, 0x50BB4000, 0x43431}}; m[524].f[3] = about(5, 4);
                m[525] = (ps2_q128){.f = {16, 3, 0.25f, 16}}; m[526] = (ps2_q128){.f = {-1.142857f, 0.027451f, 0.00294118f, 0.439216f}};
            } else {
                m[520] = (ps2_q128){.w = {n, 0x60000000, 0x412412}};
                m[521] = (ps2_q128){.f = {-1.0f / 128, -1.0f / 64, -1.0f / 300, -1.0f / 300}}; m[522] = (ps2_q128){.f = {2, 4, 4 / 3.0f, 4 / 3.0f}};
                m[523] = (ps2_q128){.f = {1, 0.234375f, 300000, 0.25f}};
            }
            memcpy(memory[1], memory[0], sizeof memory[0]);
            vu1 = cpu; vu1.vu0_mem = memory[1];
            cpu.vu0_code = code; cpu.vu0_mem = memory[0];
            drawn.n[0] = drawn.n[1] = 0;
            ps2_vu1_native_mode = 0;
            if (ps2_vu1_run(&cpu, p ? 0x0E10 : 0x2E48, 0, 0, kick, NULL)) { puts("the program failed"); return 1; }
            if (!particles_run(p ? 0x0E10 : 0x2E48, 0)) { puts("refused"); return 1; }
            corners += drawn.n[0];
            unlike += drawn.n[0] != drawn.n[1];
            for (unsigned i = 0; drawn.n[0] == drawn.n[1] && i < drawn.n[0]; i++) {
                const Corner *a = &drawn.c[0][i], *b = &drawn.c[1][i];
                const float apart = fmaxf(fabsf(a->x - b->x), fabsf(a->y - b->y));
                off = fmaxf(off, apart);
                if (apart > 0.0625f + 6 / b->w || fabsf(a->z - b->z) > 1 + 4e-5f * a->z || fabsf(a->fog - b->fog) > 1.01f || fabsf(a->s - b->s) > 0.002f || fabsf(a->t - b->t) > 0.002f || a->rgba != b->rgba) {
                    if (unlike++ < 3) printf("  round %u corner %u: %g %g %g st %g %g fog %g %08X for %g %g %g st %g %g fog %g %08X, w %g\n", round, i, b->x, b->y, b->z, b->s, b->t, b->fog, (unsigned)b->rgba, a->x, a->y, a->z, a->s, a->t, a->fog, (unsigned)a->rgba, b->w);
                    break;
                }
            }
            for (unsigned r = 27; !p && r < 32; r++) for (unsigned k = 0; k < 4; k++)   /* what the next program finds */
                if (r != 28 && !(r == 30 && k > 1) && !(r == 31 && k == 2) && fabsf(cpu.vf[r].f[k] - vu1.vf[r].f[k]) > 1e-4f * fabsf(cpu.vf[r].f[k])) { if (unlike++ < 3) printf("  vf%u.%c %g for %g\n", r, "xyzw"[k], vu1.vf[r].f[k], cpu.vf[r].f[k]); }
        }
        printf("%s: %.0f corners a run, %u runs of 3000 unlike, the furthest %.3f of a pixel\n", p ? "sprites 0E10" : "trail 2E48", corners / 3000, unlike, off);
        bad += unlike;
    }
    puts(bad ? "DIFFER" : "all as the VU has them");
    return bad != 0;
}
