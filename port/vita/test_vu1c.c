/* The compiled VU1 programs (port/tools/vu1c.py) against the interpreter, on a PC: programs captured in a race
   (DHD_VU_CAPTURE), as they are and with their batches' numbers changed.
     cc -O2 -DSIMDE_ENABLE_NATIVE_ALIASES -Iport/include -Iport/runtime -Ibuild/wasm -ISIMDE port/vita/test_vu1c.c -o t
     t RUNS CAPTURE.bin...   (AS=1F50 t ...: that program from the captures' states; captures are game data: they stay under build/) */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../runtime/vu0_interp.c"
#include "vu1c.h"
/* what only VU0 calls */
unsigned host_fp_csr(void) { return 0; }
void host_fp_set_csr(unsigned v) { (void)v; }
uint64_t host_cycles(void) { return 0; }
typedef struct { ps2_q128 *m; uint32_t hash, n; } Seen;
static int seen_kick(void *opaque, unsigned at)
{
    Seen *s = opaque;
    s->n++;
    for (unsigned q = at & 1023, left = 1023; left--; q = (q + 1) & 1023)   /* all of memory as it is at the kick */
        for (unsigned k = 0; k < 4; k++) s->hash = (s->hash ^ s->m[q].w[k]) * 16777619u;
    return 0;
}
static uint32_t seed = 0x2468ACE1u;
static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; return seed ^= seed << 5; }
int main(int argc, char **argv)
{
    static uint8_t file[0x9000], code[0x4000];
    static ps2_q128 from[1024], m[2][1024];
    static ps2_cpu start, c[2];
    const unsigned runs = (unsigned)atoi(argv[1]);
    unsigned wrong = 0;
#ifdef __aarch64__
    __asm__ volatile ("msr fpcr, %0" :: "r"((uint64_t)1 << 24));   /* denormals are 0, as NEON has them on the Vita */
#endif
    for (int a = 2; a < argc; a++) {
        FILE *f = fopen(argv[a], "rb");
        const size_t got = f ? fread(file, 1, sizeof file, f) : 0;
        if (f) fclose(f);
        uint32_t h[4]; memcpy(h, file, 16);
        if (got != 16 + h[3] + 0x8000) { printf("%s: not a capture\n", argv[a]); return 1; }
        const int b = strstr(argv[a], "549024FA") != NULL;
        const size_t before = offsetof(ps2_cpu, vu0_code), after = offsetof(ps2_cpu, cop0);   /* the console's pointers are 4 bytes */
        memset(&start, 0, sizeof start);
        memcpy(&start, file + 16, before); memcpy(&start.cop0, file + 16 + before + 8, sizeof start - after < h[3] - before - 8 ? sizeof start - after : h[3] - before - 8);
        if (getenv("AS")) h[0] = (uint32_t)strtoul(getenv("AS"), NULL, 16);   /* another program of the overlay, from this state */
        memcpy(code, file + 16 + h[3], 0x4000); memcpy(from, file + 16 + h[3] + 0x4000, 0x4000);
        unsigned bad = 0, none = 0, kicks = 0, cut = 0;
        for (unsigned n = 0; n < runs; n++) {
            memcpy(m[0], from, sizeof from); c[0] = start;
            if (n) {   /* the matrices (0..31) and the batch's floats, by a little or a lot: all sides of the view's edges */
                const float scale[4] = {0.01f, 0.3f, 3.0f, 100.0f};
                const float by = scale[rnd() & 3];
                const unsigned base = start.vi[2] & 1023;
                for (unsigned k = 0; k < 1 + rnd() % 6; k++) {
                    const unsigned q = n % 3 ? rnd() % 24 : (base + 1 + rnd() % 200) & 1023;
                    uint32_t *w = &m[0][q].w[rnd() & 3];
                    const unsigned e = *w >> 23 & 255;
                    if (e > 90 && e < 160) { float x; memcpy(&x, w, 4); x = (float)(x * (1 + by * ((int)(rnd() % 2001) - 1000) / 1000)); memcpy(w, &x, 4); }
                }
            }
            if (n % 4 >= 2)   /* a loop has its matrix in registers: moved so that the view's edges cut the batch */
                for (unsigned k = 0; k < 1 + rnd() % 3; k++) {
                    float *x = &c[0].vf[1 + rnd() % (n % 8 >= 4 ? 4 : 24)].f[rnd() & 3];
                    const float to[4] = {-1.0f, 0.0f, 0.5f, 1.0f};
                    if (*x == *x && fabsf(*x) < 1e12f) *x = *x * to[rnd() & 3] * (float)(rnd() % 1000) / 500.0f;
                }
            memcpy(m[1], m[0], sizeof from); c[1] = c[0];
            static ps2_q128 input[1024]; memcpy(input, m[0], sizeof input);
            Seen s[2] = {{m[0], 1, 0}, {m[1], 1, 0}};
            for (int k = 0; k < 2; k++) { c[k].vu0_code = code; c[k].vu0_mem = m[k]; }
            const int ran = vita_vu1c_run(b, h[0], &c[1], h[1], h[2], seen_kick, &s[1]);
            if (!ran) { none++; break; }
            ps2_vu1_run(&c[0], h[0], h[1], h[2], seen_kick, &s[0]);
            kicks += s[0].n; cut += s[0].n > 1;
            if (memcmp(m[0], m[1], sizeof from) || s[0].n != s[1].n || s[0].hash != s[1].hash || memcmp(c[0].vi, c[1].vi, 32) || memcmp(c[0].vf, c[1].vf, 512) || c[0].vu0_ctrl[10] != c[1].vu0_ctrl[10]) {
                if (bad++ < 2) {
                    printf("  %s run %u: ran %d, kicks %u/%u %d, end %X/%X\n", argv[a], n, ran, s[1].n, s[0].n, s[0].hash == s[1].hash, c[1].vu0_ctrl[10], c[0].vu0_ctrl[10]);
                    for (unsigned q = 0, l = 0; q < 1024 && l < 6; q++) if (memcmp(&m[0][q], &m[1][q], 16)) { l++;
                        printf("    memory %u: %08X %08X %08X %08X, wanted %08X %08X %08X %08X\n", q, m[1][q].w[0], m[1][q].w[1], m[1][q].w[2], m[1][q].w[3], m[0][q].w[0], m[0][q].w[1], m[0][q].w[2], m[0][q].w[3]); }
                    for (unsigned r = 1; r < 32; r++) if (memcmp(&c[0].vf[r], &c[1].vf[r], 16))
                        printf("    vf%u: %08X %08X %08X %08X, wanted %08X %08X %08X %08X\n", r, c[1].vf[r].w[0], c[1].vf[r].w[1], c[1].vf[r].w[2], c[1].vf[r].w[3], c[0].vf[r].w[0], c[0].vf[r].w[1], c[0].vf[r].w[2], c[0].vf[r].w[3]);
                    for (unsigned r = 1; r < 16; r++) if (c[0].vi[r] != c[1].vi[r]) printf("    vi%u: %X, wanted %X\n", r, c[1].vi[r], c[0].vi[r]);
                }
            }
        }
        wrong += bad;
        printf("%s vi13 %X: %s%u of %u wrong, %u kicks, %u with more than one\n", strrchr(argv[a], '/') ? strrchr(argv[a], '/') + 1 : argv[a], start.vi[13], none ? "NOT COMPILED, " : "", bad, runs, kicks, cut);
    }
    return wrong != 0;
}
