/* func_00213658 by hand, in place of the recompiled one (build_arm.py, finding 299): a moving ball against one triangle.
   src/unsorted/00213658.c has the original's C. */
#include "vec.h"

typedef struct Hit { Vec4 at, normal; float depth, pad[3]; } Hit;   /* at.w: when, 0 to 1 of the way */
extern uint32_t func_00213250(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, float, float);
#define LEAST_TIME (*(const float *)(uintptr_t)0x829DA70)   /* D_0029DA70 */
#define AT(p) ((uint32_t)(uintptr_t)(p))

PS2_INLINE int inside(Vec4 at, const Vec4 *corner)
{
    const Vec4 a = xyz_sub(at, corner[0]), b = xyz_sub(at, corner[1]), c = xyz_sub(at, corner[2]);
    const Vec4 ab = cross(a, b), bc = cross(b, c), ca = cross(c, a);
    return 0.0f < dot3((const float *)&ab, (const float *)&bc) && 0.0f < dot3((const float *)&ab, (const float *)&ca);
}

uint32_t func_00213658(uint32_t p0, uint32_t p1, uint32_t p2, uint32_t boxMin, uint32_t boxMax, uint32_t p5, uint32_t p6, float radius, float limit)
{
    const Vec4 *start = (const Vec4 *)(uintptr_t)p0, *delta = (const Vec4 *)(uintptr_t)p2, *corner = (const Vec4 *)(uintptr_t)p5;
    const float *end = (const float *)(uintptr_t)p1;
    Hit *out = (Hit *)(uintptr_t)p6;
    const Vec4 side = cross(xyz_sub(corner[2], corner[1]), xyz_sub(corner[0], corner[1]));
    const float by = ps2_float_div(1.0f, ps2_float_sqrt(dot3((const float *)&side, (const float *)&side)));
    float plane[4] = {rc_float_mul(side[0], by), rc_float_mul(side[1], by), rc_float_mul(side[2], by)};
    plane[3] = dot3(plane, (const float *)&corner[1]);
    const float distance = rc_ee_sub(dot3((const float *)start, plane), plane[3]);
    if (distance < 0.0f) return 0;
    const Vec4 normal = {plane[0], plane[1], plane[2], plane[3]};
    const float before = rc_ee_sub(distance, radius);
    if (before <= 0.0f) {
        out->depth = rc_ee_sub(0.01f, before);
        out->at = along(*start, normal, rc_ee_sub(out->depth, radius));
        if (inside(out->at, corner)) {
            out->normal = normal;
            ((float *)&out->at)[3] = LEAST_TIME;
            return 1;
        }
    } else {
        const float after = rc_ee_sub(rc_ee_sub(dot3(end, plane), plane[3]), radius);
        if (0.0f < after) return 0;
        const float way = rc_ee_sub(before, after), t = ps2_ee_div(before, way), margin = ps2_ee_div(0.01f, way);
        if (t < 0.0f || 1.0f < t) return 0;
        const float time = rc_ee_sub(t, margin);
        if (limit < time) return 0;
        const Vec4 touching = along(*start, normal, -radius);
        out->at = along(touching, *delta, t);
        if (inside(out->at, corner)) {
            out->normal = normal;
            out->depth = rc_ee_sub(0.01f, after);
            const float when = max0(time);
            out->at = along(touching, *delta, when);
            ((float *)&out->at)[3] = when;
            return 1;
        }
    }
    if (radius == 0.0f) return 0;
    Hit edges[3], *best = 0;
    for (int i = 0; i < 3; i++) {
        Hit *edge = &edges[i];
        if (!func_00213250(p0, p2, boxMin, boxMax, AT(&corner[i]), AT(&corner[i == 2 ? 0 : i + 1]), AT(edge), radius, limit)) continue;
        if (best && !(((float *)&edge->at)[3] < ((float *)&best->at)[3])) continue;
        best = edge;
        limit = ps2_float_minmax(((float *)&best->at)[3], 0.0f, 1);
    }
    if (!best) return 0;
    const float when = ((float *)&best->at)[3];
    if (0.0f <= when) {
        out->normal = xyz_mul(xyz_sub(along(*start, *delta, when), best->at), all(ps2_ee_div(1.0f, radius)));
        out->at = best->at;
    } else *out = *best;
    return 1;
}
