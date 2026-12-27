/* func_00220DA0 by hand, in place of the recompiled one (build_arm.py, finding 299): the light of the track's nearest
   sample. They are in order of z, the largest first, so the search goes out from where z is and stops when z alone is
   farther than the best. */
#include "vec.h"

typedef struct Sample { int16_t at[3]; uint16_t light; } Sample;   /* light: 5 bits a colour, from bit 1 */
typedef struct Samples { uint32_t kind; int32_t count; float origin[3], scale; Sample sample[1]; } Samples;
extern void func_00222C38(uint32_t, float);
#define SAMPLES (*(const uint32_t *)(uintptr_t)0x829DAE8)   /* D_0029DAE8 */
#define OFF (*(const uint32_t *)(uintptr_t)0x829DAEC)
#define SHOWN (*(const uint32_t *)(uintptr_t)0x829DAF0)     /* draws the sample it found */

PS2_INLINE int32_t square(int32_t d) { return (int16_t)d * (int16_t)d; }
PS2_INLINE int32_t far_from(const Sample *s, const int32_t *at)
{
    return (int32_t)((uint32_t)square(at[0] - s->at[0]) + (uint32_t)square(at[1] - s->at[1]) + (uint32_t)square(at[2] - s->at[2]));
}

uint32_t func_00220DA0(uint32_t position, uint32_t light)
{
    if (!SAMPLES || OFF) return 0;
    const Samples *all_of = (const Samples *)(uintptr_t)SAMPLES;
    const Sample *s = all_of->sample;
    const Vec4 from = {all_of->origin[0], all_of->origin[1], all_of->origin[2], 0};
    const Vec4 cell = xyz_mul(xyz_sub(*(const Vec4 *)(uintptr_t)position, from), all(all_of->scale));
    int32_t at[3];
    for (unsigned i = 0; i < 3; i++) at[i] = (int16_t)ps2_float_to_int(cell[i]);
    const int32_t last = all_of->count - 1;
    int32_t found = 0;
    if (s[0].at[2] < at[2]) found = 0;
    else if (at[2] < s[last].at[2]) found = last;
    else for (int32_t end = last; end - found >= 2;) {
        const int32_t middle = (found + end) >> 1;
        if (s[middle].at[2] < at[2]) end = middle; else found = middle;
    }
    if (found > 0 && found < last) {
        int32_t down = found, up = found, best = far_from(&s[found], at);
        int32_t below = square(at[2] - s[found].at[2]), above = below;
        while (below < best || above < best) {
            const int lower = below < above;
            const int32_t next = lower ? --down : ++up;
            const int32_t distance = far_from(&s[next], at), z = square(at[2] - s[next].at[2]);
            if (distance < best) { best = distance; found = next; }
            if (lower) below = next > 0 ? z : INT32_MAX;
            else above = next < last ? z : INT32_MAX;
        }
    }
    const uint32_t bits = s[found].light;
    float *out = (float *)(uintptr_t)light;
    out[0] = (float)(bits >> 1 & 31) * 0.0625f;
    out[1] = (float)(bits >> 6 & 31) * 0.0625f;
    out[2] = (float)(bits >> 11) * 0.0625f;
    if (SHOWN) { Vec4 mark; func_00222C38((uint32_t)(uintptr_t)&mark, 1.0f); }
    return 1;
}
