/* func_0022B028 by hand, in place of the recompiled one (build_arm.py, finding 299): particles that live until their w
   is 1 move on; the living ones close up, in place. Their box stays in VF30 and VF31 for func_00223628. As in the
   original, every fourth one is not in the box, and it leaves nothing behind when it dies. */
#include "vec.h"

void func_0022B028(uint32_t p0, uint32_t p1, uint32_t p2, uint32_t p3, uint32_t p4, uint32_t p5, float keep)
{
    Vec4 *places = (Vec4 *)(uintptr_t)p0, *speeds = (Vec4 *)(uintptr_t)p1;
    uint32_t *extra = (uint32_t *)(uintptr_t)p2, *count = (uint32_t *)(uintptr_t)p3;
    const Vec4 push = fin(*(const Vec4 *)(uintptr_t)p4), far = fin(*(const Vec4 *)(uintptr_t)p5);
    Vec4 low = places[0], high = low;
    const uint32_t all_of = *count;
    uint32_t left = 0;
    for (uint32_t i = 0; i < all_of; i++) {
        __builtin_prefetch(&places[i + 4]); __builtin_prefetch(&speeds[i + 4]);
        const Vec4 speed = speeds[i], place = fin(push + fin(places[i])) + fin(speed) * far;
        const int alive = ((Int4)(all(1) - fin(place)))[3] > 0, fourth = (i & 3) == 3;
        if (!fourth) { low = least(low, place); high = most(high, place); }
        if (!fourth || alive) places[left] = place;
        if (!alive) continue;
        speeds[left] = xyz_mul(speed, all(keep));
        extra[left++] = extra[i];
    }
    memcpy(&ps2.vf[30], &low, 16); memcpy(&ps2.vf[31], &high, 16);
    *count = left;
}
