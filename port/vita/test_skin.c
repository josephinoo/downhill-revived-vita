/* The riders' shader (shaders/skin_v.cg) against overlay B's own programs: the place, the light and the colour that the
   passes 0000, 0010, 0020 and 0040 and the loops 1110, 13A0 and 1510 make of random pools, bones and lights, beside
   what the shader's lines, in C, make of the vertices and numbers mesh_static.inc hands it. Built like test_pass.c:
   test_skin vutext.bin overlay-b.bin. The passes run as the VU's; the loops' colour is their sum before MINI and FTOI. */
#include "ps2asm.h"
#include "memory.h"
#include "../gs/gs_mesh.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uintptr_t guest_base;
unsigned host_fp_csr(void) { return 0; }
void host_fp_set_csr(unsigned csr) { (void)csr; }
void host_vu1_file(uint32_t address) { (void)address; }
uint64_t host_cycles(void) { return 0; }
static int kick(void *opaque, unsigned address) { (void)opaque; (void)address; return 0; }

/* what mesh_static.inc asks of the port around it, as far as a pose goes */
#include <arm_neon.h>
static ps2_cpu vu1;
static unsigned vita_static_counts[7];
#include "mesh_pose.inc"

static uint32_t seed = 4321;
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
static float dot3(const float a[4], const float b[4], const float c[4], unsigned i, const float n[3]) { return a[i] * n[0] + b[i] * n[1] + c[i] * n[2]; }

/* skin_v.cg down to the colour, line by line */
static void shaded(const GsMeshSkinVertex *v, const GsMeshSkin *s, float place[3], float colour[4])
{
    const float (*x)[4] = &s->bones[v->bone[0]], (*y)[4] = &s->bones[v->bone[1]], (*z)[4] = &s->bones[v->bone[2]];
    const float third = 1 - (v->weight[0] + v->weight[1]), p[4] = {v->x, v->y, v->z, 1};
    float n[3], l[4], lit[3];
    for (unsigned i = 0; i < 3; i++) {
        const float normal[3] = {v->normal[0], v->normal[1], v->normal[2]};
        n[i] = dot3(s->bones[v->bone[3]], s->bones[v->bone[3] + 1], s->bones[v->bone[3] + 2], i, normal);
        place[i] = 0;
        for (unsigned j = 0; j < 4; j++) place[i] += (x[j][i] * v->weight[0] + y[j][i] * v->weight[1] + z[j][i] * third) * p[j];
    }
    for (unsigned i = 0; i < 4; i++) { l[i] = dot3(s->light[0], s->light[1], s->light[2], i, n); if (l[i] < 0) l[i] = 0; }
    float gleam = l[3] * l[3];
    gleam *= gleam; gleam *= gleam;
    gleam *= s->lamp[0][3] > 0.5f ? gleam : 1;
    for (unsigned i = 0; i < 3; i++) lit[i] = dot3(s->lamp[0], s->lamp[1], s->lamp[2], i, l) + s->lamp[1][3];
    for (unsigned i = 0; i < 4; i++) {
        const float c = (v->rgba >> 8 * i & 255) / 255.0f;
        colour[i] = fminf(fmaxf(c * (i < 3 ? lit[i] : 1) * s->tint[i] + s->shine[i] * gleam + s->base[i], 0), 1) * 255;
    }
}

int main(int argc, char **argv)
{
    static ps2_q128 raw[1024], memory[1024];
    static const struct { const char *name; unsigned entry, kind, loop; } program[] = {
        {"0020, 1110", 0x20, POSE_THREE, 0x20C}, {"0010, 13A0", 0x10, POSE_THREE, 0x260}, {"0000, 1110", 0, POSE_ONE, 0x20C},
        {"0040, 13A0", 0x40, POSE_NONE, 0x260}, {"0040, 1110", 0x40, POSE_NONE, 0x20C}, {"1510", 0, POSE_NONE, 0x288}};
    if (argc < 3) return 2;
    guest_base = (uintptr_t)load(argv[1], 1 << 20) - (PS2_RAM_BASE + PS2_IMAGE_START);
    const uint8_t *overlay = load(argv[2], 16384);
    unsigned bad = 0;
    for (unsigned p = 0; p < sizeof program / sizeof *program; p++) {
        double worst[2] = {0, 0};
        for (unsigned round = 0; round < 2000; round++) {
            const unsigned count = 1 + any() % 189, bones = 1 + any() % 27;
            for (unsigned i = 0; i < 1024; i++) for (unsigned k = 0; k < 4; k++) raw[i].f[k] = about(0, 1);
            for (unsigned i = 0; i < 4 * bones; i++) { raw[856 + i].f[3] = i % 4 == 3; if (i % 4 == 3) for (unsigned k = 0; k < 3; k++) raw[856 + i].f[k] = about(0, 50); }
            for (unsigned k = 0; k < 4; k++) { raw[5].f[k] = about(1, 1); raw[20].f[k] = about(64, 64); raw[1015].f[k] = k < 3 ? about(30, 30) : about(1, 1); }
            raw[180].w[3] = count;
            for (unsigned i = 0; i < count; i++) {
                const float first = (any() % 2049) / 2048.0f, second = (1 - first) * (any() % 2048) / 2048.0f;
                for (unsigned k = 0; k < 3; k++) {
                    raw[181 + i].f[k] = about(0, 20);
                    raw[373 + i].sw[k] = (int)(any() % 8193) - 4096;
                    if (program[p].kind) raw[181 + i].w[k] = (raw[181 + i].w[k] & ~0x7Fu) | (any() % bones) * 4;
                }
                raw[181 + i].f[3] = first + second / 2048;   /* two weights in one float */
            }
            memset(&vu1, 0, sizeof vu1);
            memcpy(memory, raw, sizeof memory);
            vu1.vu0_mem = memory; vu1.vu0_code = overlay; vu1.vi[13] = program[p].loop;
            vu1.vf[0].f[3] = 1; memcpy(vu1.vf[31].f, raw[5].f, 16);
            if (mesh_poses) memset(mesh_poses, 0, POSES * sizeof *mesh_poses);   /* a game has fewer pools than this */
            MeshPose *pose = mesh_pose_find(memory, program[p].kind);
            if (!pose || pose->state != 1) { printf("%s: no pose\n", program[p].name); return 1; }
            mesh_pose_take(pose, memory);
            const GsMeshSkin *skin = &vita_skins[mesh_posed_skin];
            if (program[p].loop != 0x288) {   /* the pass, then the batch's delay slot, which stores its last entry */
                if (ps2_vu1_run(&vu1, program[p].entry, 0, 0, kick, NULL)) return 1;
                if (program[p].kind == POSE_THREE) memcpy(memory[(vu1.vi[8] - 2) & 1023].f, vu1.vf[20].f, 16);
                if (program[p].kind == POSE_ONE) memcpy(memory[(vu1.vi[8] + 190) & 1023].f, vu1.vf[25].f, 16);
            }
            for (unsigned i = 0; i < count; i++) {
                if (program[p].kind == POSE_ONE && i + 2 == count) continue;   /* the VU leaves whole numbers there */
                const uint32_t rgba = any();
                GsMeshSkinVertex v;
                float place[3], colour[4], want[4];
                mesh_pose_vertex(&v, pose, raw, i);
                v.rgba = rgba;
                shaded(&v, skin, place, colour);
                const float *L = memory[373 + i].f;
                for (unsigned k = 0; k < 4; k++) {
                    const float c = (float)(rgba >> 8 * k & 255), *d5 = raw[5].f;
                    if (program[p].loop == 0x288) {
                        float d = 0;
                        for (unsigned j = 0; j < 3; j++) d += raw[6 + j].f[3] * (raw[373 + i].sw[j] / 4096.0f);
                        want[k] = raw[20].f[k] * powf(d > 0 ? d : 0, 16) + c * d5[k];
                    } else want[k] = raw[20].f[k] * L[3] * L[3] + (k < 3 ? raw[1015].f[k] : 0) + c * (program[p].loop == 0x20C ? d5[k] : 1) * (k < 3 ? L[k] : 1);
                    want[k] = fminf(fmaxf(want[k], 0), 255);
                    worst[1] = fmax(worst[1], fabs(want[k] - colour[k]));
                    if (k < 3) worst[0] = fmax(worst[0], fabs(place[k] - memory[181 + i].f[k]));
                }
            }
        }
        const int off = worst[0] > 0.01 || worst[1] > 0.25;   /* units of a pool some 100 across; steps of 255 */
        bad += off;
        printf("%s: at most %.5f off in place, %.4f in colour%s\n", program[p].name, worst[0], worst[1], off ? "  WRONG" : "");
    }
    printf(bad ? "%u WRONG\n" : "all as the VU has it\n", bad);
    return bad != 0;
}
