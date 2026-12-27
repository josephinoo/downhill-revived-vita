/* func_00213C08 by hand, in place of the recompiled one (build_arm.py, finding 299): a moving ball against a model's
   triangles, the nearest hits. src/unsorted/00213C08.c has the original's C. */
#include "vec.h"

typedef struct Hit { Vec4 at, normal; float depth, pad[3]; } Hit;
typedef struct Found { uint16_t one, pad[2], material; float depth, pad2; Vec4 at, normal; } Found;
typedef struct Node { int16_t low[3], high[3]; uint16_t bits; } Node;   /* leaf: 1, triangles: 4, first or the next node: 9 */
typedef struct Triangle { uint8_t corner[3], material; } Triangle;
typedef struct Mesh { uint32_t corners; uint16_t triangles, nodes; float origin[3], scale; Node node[1]; } Mesh;
extern uint32_t func_00213658(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, float, float);
#define AT(p) ((uint32_t)(uintptr_t)(p))

PS2_INLINE int32_t cell(float x, float origin, float scale, int32_t more)
{
    const int32_t v = (int32_t)((uint32_t)ps2_float_to_int(rc_float_mul(rc_ee_sub(x, origin), scale)) + (uint32_t)more);
    return v > 0x7FFF ? 0x7FFF : v < -0x8000 ? -0x8000 : v;
}
/* A float's order as a whole number: the console's integer side compares without waiting for the FPU's flags. */
PS2_INLINE int32_t order(int32_t bits) { return bits ^ (int32_t)((uint32_t)(bits >> 31) >> 1); }

/* The triangles of the nodes that the box meets. */
static uint8_t *in_nodes(const Mesh *mesh, const float *low, const float *high, uint8_t *to)
{
    int32_t l[3], h[3];
    int16_t waiting[72];
    for (unsigned i = 0; i < 3; i++) {
        l[i] = cell(low[i], mesh->origin[i], mesh->scale, -1);
        h[i] = cell(high[i], mesh->origin[i], mesh->scale, 1);
    }
    unsigned depth = 0;
    for (int32_t at = 0;;) {
        const Node *n = &mesh->node[at];
        if (n->low[0] <= h[0] && l[0] <= n->high[0] && n->low[1] <= h[1] && l[1] <= n->high[1] && n->low[2] <= h[2] && l[2] <= n->high[2]) {
            const uint32_t bits = n->bits, first = bits >> 5 & 511;
            if (!(bits & 1)) { waiting[depth++] = (int16_t)(first + 1); at = (int32_t)first; continue; }
            for (uint32_t i = first, end = first + (bits >> 1 & 15); i < end; i++) *to++ = (uint8_t)i;
        }
        if (!depth) return to;
        at = waiting[--depth];
    }
}

/* Of those, the ones whose own box meets it. */
static uint8_t *in_box(const Triangle *triangles, uint32_t corners, const float *low, const float *high, uint8_t *list, const uint8_t *end)
{
    int32_t l[3], h[3];
    for (unsigned i = 0; i < 3; i++) {   /* -0 is 0 for the FPU: neither side of it is less */
        l[i] = order(((const int32_t *)low)[i]); if (!l[i]) l[i] = -1;
        h[i] = order(((const int32_t *)high)[i]); if (h[i] == -1) h[i] = 0;
    }
    uint8_t *keep = list;
    for (const uint8_t *in = list; in < end; in++) {
        const Triangle *t = &triangles[*in];
        const int32_t *a = (const int32_t *)(uintptr_t)(corners + t->corner[0] * 12u), *b = (const int32_t *)(uintptr_t)(corners + t->corner[1] * 12u),
                      *c = (const int32_t *)(uintptr_t)(corners + t->corner[2] * 12u);
        unsigned i = 0;
        for (; i < 3; i++) {
            const int32_t x = order(a[i]), y = order(b[i]), z = order(c[i]);
            if ((h[i] < x && h[i] < y && h[i] < z) || (x < l[i] && y < l[i] && z < l[i])) break;
        }
        if (i == 3) *keep++ = *in;
    }
    return keep;
}

PS2_INLINE Vec4 corner(uint32_t at) { const float *f = (const float *)(uintptr_t)at; return (Vec4){f[0], f[1], f[2], 0}; }
PS2_INLINE Vec4 scaled(Vec4 v, const float *by)
{
    return (Vec4){rc_float_mul(v[0], by[0]), rc_float_mul(v[1], by[1]), rc_float_mul(v[2], by[2]), v[3]};
}

uint32_t func_00213C08(uint32_t p0, uint32_t p1, float radius, uint32_t p3, uint32_t p4, uint32_t p5, uint32_t p6, uint32_t p7, uint32_t p8, uint32_t p9)
{
    const Vec4 start = *(const Vec4 *)(uintptr_t)p0, *matrix = (const Vec4 *)(uintptr_t)p3;
    const float *scale = (const float *)(uintptr_t)p4, *low = (const float *)(uintptr_t)p5, *high = (const float *)(uintptr_t)p6;
    const Mesh *mesh = (const Mesh *)(uintptr_t)p7;
    const int32_t room = (int32_t)p9;
    uint8_t list[256], *end = list;
    if (mesh->nodes) end = in_nodes(mesh, low, high, list);
    else for (uint32_t i = 0; i < mesh->triangles; i++) *end++ = (uint8_t)i;
    if (end == list) return 0;
    const Triangle *triangles = (const Triangle *)&mesh->node[mesh->nodes];
    end = in_box(triangles, mesh->corners, low, high, list, end);
    if (end == list) return 0;

    Vec4 way = xyz_sub(*(const Vec4 *)(uintptr_t)p1, start), at[3];
    Hit hit;
    int32_t count = 0;
    float best = 1.0f, back[3] = {0};
    if (matrix) for (unsigned i = 0; i < 3; i++) back[i] = ps2_ee_div(1.0f, scale[i]);
    for (const uint8_t *in = list; in < end; in++) {
        const Triangle *t = &triangles[*in];
        for (unsigned i = 0; i < 3; i++) {
            at[i] = corner(mesh->corners + t->corner[i] * 12u);
            if (matrix) at[i] = xyz_add(turned(matrix, xyz_mul(turned_back(matrix, xyz_sub(at[i], start)), *(const Vec4 *)scale)), start);
        }
        hit.depth = 0;
        if (!func_00213658(p0, p1, AT(&way), p5, p6, AT(at), AT(&hit), radius, best)) continue;
        const float when = ((float *)&hit.at)[3];
        if (when <= 0.0f && best <= 0.0f) count++;
        else if (when < best) count = 1;
        else continue;
        if (count > room) return (uint32_t)room;
        Found *f = (Found *)(uintptr_t)p8 + (count - 1);
        f->one = 1; f->material = t->material; f->depth = hit.depth; f->normal = hit.normal; f->at = hit.at;
        if (matrix) {
            const Vec4 n = turned(matrix, scaled(turned_back(matrix, hit.normal), scale));
            const float one = ps2_ee_div(1.0f, ps2_ee_sqrt(dot3((const float *)&n, (const float *)&n)));
            const Vec4 normal = {rc_float_mul(n[0], one), rc_float_mul(n[1], one), rc_float_mul(n[2], one), hit.normal[3]};
            f->normal = normal;
            f->at = xyz_add(turned_back(matrix, scaled(turned(matrix, xyz_sub(hit.at, start)), back)), start);
            const Vec4 deep = turned_back(matrix, scaled(turned(matrix, xyz_mul(normal, all(hit.depth))), back));
            f->depth = ps2_ee_sqrt(dot3((const float *)&deep, (const float *)&deep));
        }
        best = max0(when);
    }
    return (uint32_t)count;
}
