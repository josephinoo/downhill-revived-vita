/* func_002628A0 by hand, in place of the recompiled one (build_arm.py, finding 299): an animation curve with a slope at
   each key, at a time. */
#include "curve.h"

extern uint32_t func_00206F38(uint32_t, uint32_t, float);   /* the key before a time */

static float slope(int32_t v)   /* the angle's tangent: v / 2^14 up to 45 degrees, and one over what is left past them */
{
    const int32_t part = v >> 14;
    if (part == -2) return ps2_ee_div(16384.0f, rc_ee_sub(-32768.0f, (float)v));
    if (part == 1) return ps2_ee_div(16384.0f, rc_ee_sub(32768.0f, (float)v));
    return rc_float_mul((float)v, 0x1p-14f);
}

float func_002628A0(uint32_t curve, uint32_t hint, float time)
{
    const CurveScale *s = (const CurveScale *)(uintptr_t)curve - 1;
    const Curve *c = (const Curve *)(uintptr_t)curve;
    if (time <= key_time(s, c->key[0].time)) return key_value(s, c->key[0].value);
    const CurveKey *last = &c->key[c->count - 1];
    if (key_time(s, last->time) <= time) return key_value(s, last->value);
    const CurveKey *k = &c->key[(int32_t)func_00206F38(curve, hint, time)];
    const float from = key_time(s, k[0].time), value = key_value(s, k[0].value);
    const float rise = rc_ee_sub(key_value(s, k[1].value), value), run = rc_ee_sub(key_time(s, k[1].time), from);
    const float start = slope(k[0].slope), one = rc_float_mul(start, run), two = rc_float_mul(slope(k[1].slope), run);
    const float over = ps2_ee_div(1.0f, run), over2 = rc_float_mul(over, over), rise2 = rc_ee_add(rise, rise);
    const float cube = rc_float_mul(rc_ee_sub(rc_ee_add(one, two), rise2), rc_float_mul(over2, over));
    const float square = rc_float_mul(rc_ee_sub(rc_ee_add(rise2, rise), rc_ee_add(rc_ee_add(one, one), two)), over2);
    const float at = rc_ee_sub(time, from);
    return rc_ee_add(rc_float_mul(at, rc_ee_add(rc_float_mul(at, rc_ee_add(rc_float_mul(at, cube), square)), start)), value);
}
