/* The VU's vectors for the game's functions written by hand (finding 299): the arithmetic of ps2asm.c's native
   instructions, bit for bit, in locals and not in the PS2's registers. xyz_* leaves w as the first operand has it. */
#include <string.h>
#include "recomp.h"

typedef float Vec4 __attribute__((vector_size(16)));
typedef int32_t Int4 __attribute__((vector_size(16)));
typedef uint32_t Uint4 __attribute__((vector_size(16)));

/* ps2asm.c's finite4: exponent 255 is the largest finite number */
PS2_INLINE Vec4 fin(Vec4 v)
{
    const Uint4 below = __builtin_elementwise_min((Uint4)v, (Uint4){0xff7fffffu, 0xff7fffffu, 0xff7fffffu, 0xff7fffffu});
    return (Vec4)__builtin_elementwise_min((Int4)below, (Int4){0x7f7fffff, 0x7f7fffff, 0x7f7fffff, 0x7f7fffff});
}
PS2_INLINE float as_float(uint32_t bits) { float x; __builtin_memcpy(&x, &bits, 4); return x; }
PS2_INLINE Vec4 all(float x) { return (Vec4){x, x, x, x}; }
PS2_INLINE Vec4 with_w(Vec4 xyz, Vec4 w)
{
    const Int4 of = {-1, -1, -1, 0};
    return (Vec4)(((Int4)xyz & of) | ((Int4)w & ~of));
}
PS2_INLINE Vec4 xyz_add(Vec4 a, Vec4 b) { return with_w(fin(a) + fin(b), a); }
PS2_INLINE Vec4 xyz_sub(Vec4 a, Vec4 b) { return with_w(fin(a) - fin(b), a); }
PS2_INLINE Vec4 xyz_mul(Vec4 a, Vec4 b) { return with_w(fin(a) * fin(b), a); }
/* a + b * by; the 0 is the VU's own: vaddax with vf0 */
PS2_INLINE Vec4 along(Vec4 a, Vec4 b, float by) { return with_w(fin(fin(a) + all(0)) + fin(b) * fin(all(by)), a); }
PS2_INLINE Vec4 cross(Vec4 a, Vec4 b)
{
    a = fin(a); b = fin(b);
    const Vec4 first = __builtin_shufflevector(a, a, 1, 2, 0, 3) * __builtin_shufflevector(b, b, 2, 0, 1, 3);
    return fin(first) - __builtin_shufflevector(b, b, 1, 2, 0, 3) * __builtin_shufflevector(a, a, 2, 0, 1, 3);
}
/* v by the matrix's columns, as vmulax, vmadday, vmaddz */
PS2_INLINE Vec4 turned(const Vec4 *m, Vec4 v)
{
    const Vec4 f = fin(v);
    Vec4 sum = fin(m[0]) * __builtin_shufflevector(f, f, 0, 0, 0, 0);
    sum = fin(sum) + fin(m[1]) * __builtin_shufflevector(f, f, 1, 1, 1, 1);
    return with_w(fin(sum) + fin(m[2]) * __builtin_shufflevector(f, f, 2, 2, 2, 2), v);
}
/* v by its rows (func_00221888, func_00211888), added in the order they add: x + y + z, y + z + x, z + x + y */
PS2_INLINE Vec4 turned_back(const Vec4 *m, Vec4 v)
{
    const Vec4 f = fin(v), x = fin(fin(m[0]) * f), y = fin(fin(m[1]) * f), z = fin(fin(m[2]) * f);
    const Vec4 xy = __builtin_shufflevector(x, y, 0, 5, -1, -1), one = __builtin_shufflevector(xy, z, 0, 1, 6, -1);
    const Vec4 two = __builtin_shufflevector(__builtin_shufflevector(x, y, 1, 6, -1, -1), z, 0, 1, 4, -1);
    const Vec4 three = __builtin_shufflevector(__builtin_shufflevector(x, y, 2, 4, -1, -1), z, 0, 1, 5, -1);
    return with_w(fin(one + two) + three, v);
}
/* the EE's own FPU: toward zero */
PS2_INLINE float dot3(const float *a, const float *b)
{
    return rc_ee_add(rc_ee_add(rc_float_mul(a[0], b[0]), rc_float_mul(a[1], b[1])), rc_float_mul(a[2], b[2]));
}
PS2_INLINE float max0(float x) { return ps2_float_minmax(0.0f, x, 1); }
/* the VU's max and min: by the bits (ps2_float_minmax) */
PS2_INLINE Vec4 pick(Vec4 a, Vec4 b, int32_t flip)
{
    const Int4 x = (Int4)a, y = (Int4)b, take = (x > y) ^ ((x & y) >> 31) ^ (Int4){flip, flip, flip, flip};
    return (Vec4)((x & take) | (y & ~take));
}
PS2_INLINE Vec4 most(Vec4 a, Vec4 b) { return pick(a, b, 0); }
PS2_INLINE Vec4 least(Vec4 a, Vec4 b) { return pick(a, b, -1); }
