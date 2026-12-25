/* vu1_native_pass.h against the translated blocks: the same registers and memory after both, from random ones.
   On the builder's computer, with the words of the player's own game, which stay under build/:
     cc ... port/vita/test_pass.c port/runtime/vu0_interp.c; test_pass vutext.bin overlay-b.bin overlay-a.bin
   (the 16 KB of micro memory with package 0x269C50 and with 0x265C00, from vu1_aot.program) */
#include "ps2asm.h"
#include "memory.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

uintptr_t guest_base;
unsigned host_fp_csr(void) { return 0; }
void host_fp_set_csr(unsigned csr) { (void)csr; }   /* to nearest, as the Vita's NEON */
void host_vu1_file(uint32_t address) { (void)address; }
uint64_t host_cycles(void) { return 0; }
static int kick(void *opaque, unsigned address) { (void)opaque; (void)address; return 0; }

static uint32_t seed = 12345;
static uint32_t any(void) { seed ^= seed << 13; seed ^= seed >> 17; return seed ^= seed << 5; }
static float number(void) { return (float)((int)(any() % 20001) - 10000) / (float)(1 << any() % 14); }
static void *load(const char *path, size_t size)
{
    FILE *f = fopen(path, "rb");
    void *p = calloc(1, size);
    if (!f || !fread(p, 1, size, f)) { fprintf(stderr, "no %s\n", path); exit(2); }
    fclose(f);
    return p;
}
/* What the burst of particles (29C0) finds in memory, and its continuation (2CE8): numbers of a size that puts about
   half the particles on the screen. */
static float about(float middle, float spread) { return middle + spread * ((float)(any() % 2001) - 1000) / 1000; }
static void burst(ps2_cpu *cpu, ps2_q128 *memory, unsigned count)
{
    memory[28].w[0] = count; memory[26].f[3] = about(200, 200);
    memory[29] = (ps2_q128){.f = {about(3, 4), about(5, 6), about(2, 2), about(2, 2)}};
    memory[30] = (ps2_q128){.f = {about(64, 64), about(1, 1), about(1, 1), about(40, 80)}};
    for (unsigned r = 1; r < 5; r++) for (unsigned k = 0; k < 4; k++) cpu->vf[r].f[k] = about(0, 90);
    for (unsigned k = 0; k < 4; k++) { cpu->vf[13].f[k] = about(0.5f, 0.5f); cpu->vf[27].f[k] = about(1, 0.5f); cpu->vf[28].f[k] = about(1, 0.5f); }
    for (unsigned i = 8; i < 16; i++) for (unsigned k = 0; k < 4; k++) memory[i].f[k] = about(0, 60);
}
static void burst_light(ps2_cpu *cpu, ps2_q128 *memory, unsigned count)
{
    cpu->vi[5] = 0x1D + 5 * count; cpu->vi[6] = 0x1D;
    for (unsigned i = 8; i < 16; i++) for (unsigned k = 0; k < 4; k++) memory[i].f[k] = about(0, 1.5f);
    for (unsigned k = 0; k < 4; k++) { memory[15].f[k] = about(60, 90); cpu->vf[16].f[k] = about(1, 1); }
    for (unsigned i = 0; i < 199; i++) {
        memory[0x1D + 5 * i].w[3] = any() % 129;
        for (unsigned k = 0; k < 4; k++) memory[(0x1E + 5 * i) & 1023].f[k] = memory[(0x20 + 5 * i) & 1023].f[k] = about(0, 1);
    }
}
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

int main(int argc, char **argv)
{
    static ps2_q128 memory[3][1024];
    static ps2_cpu cpu[3];
    static const struct { const char *name; unsigned entry; } program[] = {{"light 0040", 0x11E8}, {"pose 0000", 0x5A0}, {"setup 1AE0", 0x1AE0},
                                                                        {"burst 29C0", 0x29C0}, {"burst's light 2CE8", 0x2CE8}};
    if (argc < 4) return 2;
    setvbuf(stdout, NULL, _IOLBF, 0);
    guest_base = (uintptr_t)load(argv[1], 1 << 20) - (PS2_RAM_BASE + PS2_IMAGE_START);   /* the image, as ps2_vu1_run reads it */
    uint8_t *overlay[2] = {load(argv[2], 16384), load(argv[3], 16384)};
    unsigned bad = 0;
    for (unsigned p = 0; p < 5; p++) {
        const uint8_t *code = overlay[p > 2];
        double took[2] = {0, 0}, sprites = 0;
        for (unsigned round = 0; round < 3000; round++) {
            memset(&cpu[0], 0, sizeof cpu[0]);
            for (unsigned i = 0; i < 1024; i++) for (unsigned k = 0; k < 4; k++) memory[0][i].f[k] = number();
            for (unsigned i = 1; i < 32; i++) for (unsigned k = 0; k < 4; k++) cpu[0].vf[i].f[k] = number();
            for (unsigned i = 1; i < 16; i++) cpu[0].vi[i] = any() & 1023;
            cpu[0].vi[13] = any() & 1 ? 0x260 : 0x20C;
            const unsigned count = 1 + any() % 180;
            memory[0][180].w[3] = count;
            for (unsigned i = 0; i < 192; i++) {
                memory[0][181 + i].w[0] = (any() % 32) * 4;
                for (unsigned k = 0; k < 3; k++) memory[0][373 + i].w[k] = (any() % 8193) - 4096;
            }
            cpu[0].vu0_ctrl[0] = round & 1 ? 0xFFF : 0;
            if (p == 3) burst(&cpu[0], memory[0], 1 + any() % 400);
            if (p == 4) burst_light(&cpu[0], memory[0], 1 + any() % 199);
            for (int native = 0; native < 2; native++) {
                cpu[1 + native] = cpu[0]; memcpy(memory[1 + native], memory[0], sizeof memory[0]);
                cpu[1 + native].vu0_code = code; cpu[1 + native].vu0_mem = memory[1 + native];
                ps2_vu1_native_mode = native;
                const double began = now();
                if (ps2_vu1_run(&cpu[1 + native], program[p].entry, 0, 0, kick, NULL)) { printf("%s: failed\n", program[p].name); return 1; }
                took[native] += now() - began;
            }
            cpu[1].vu0_mem = cpu[2].vu0_mem;
            if (p > 2) cpu[1].vu0_ctrl[0] = (cpu[1].vu0_ctrl[0] & 0x3F) | (cpu[2].vu0_ctrl[0] & 0xFC0);   /* not kept */
            sprites += (uint16_t)(cpu[2].vi[3] - cpu[0].vi[3]);
            if (memcmp(&cpu[1], &cpu[2], sizeof cpu[1]) || memcmp(memory[1], memory[2], sizeof memory[1])) {
                if (!bad++) {
                    printf("%s, round %u, %u entries:\n", program[p].name, round, count);
                    for (unsigned i = 0; i < 32; i++) if (memcmp(&cpu[1].vf[i], &cpu[2].vf[i], 16)) printf("  vf%u %g %g %g %g for %g %g %g %g\n", i, cpu[2].vf[i].f[0], cpu[2].vf[i].f[1], cpu[2].vf[i].f[2], cpu[2].vf[i].f[3], cpu[1].vf[i].f[0], cpu[1].vf[i].f[1], cpu[1].vf[i].f[2], cpu[1].vf[i].f[3]);
                    for (unsigned i = 0; i < 16; i++) if (cpu[1].vi[i] != cpu[2].vi[i]) printf("  vi%u %x for %x\n", i, cpu[2].vi[i], cpu[1].vi[i]);
                    for (unsigned i = 0; i < 16; i++) if (cpu[1].vu0_ctrl[i] != cpu[2].vu0_ctrl[i]) printf("  control %u %x for %x\n", i, cpu[2].vu0_ctrl[i], cpu[1].vu0_ctrl[i]);
                    if (memcmp(cpu[1].vacc, cpu[2].vacc, 16)) printf("  ACC\n");
                    for (unsigned i = 0, n = 0; i < 1024 && n < 4; i++) if (memcmp(&memory[1][i], &memory[2][i], 16)) { printf("  data %u\n", i); n++; }
                }
            }
        }
        printf("%s: %.2f us, the blocks %.2f", program[p].name, took[1] / 3000 * 1e6, took[0] / 3000 * 1e6);
        printf(p == 3 ? ", %.0f sprites of 200\n" : "\n", sprites / 3000);
    }
    printf(bad ? "%u DIFFER\n" : "all the same\n", bad);
    return bad != 0;
}
