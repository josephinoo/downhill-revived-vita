/* func_002627A0 by hand, in place of the recompiled one (build_arm.py, finding 299): an animation curve whose keys are
   at even times, straight between them. */
#include "curve.h"

float func_002627A0(uint32_t curve, uint32_t hint, float time)
{
    (void)hint;
    const CurveScale *s = (const CurveScale *)(uintptr_t)curve - 1;
    const Curve *c = (const Curve *)(uintptr_t)curve;
    const uint8_t *value = &c->key[0].time;   /* a byte a key, no time and no slope */
    if (time <= s->time) return key_value(s, value[0]);
    const int32_t last = c->count - 1;
    if (rc_ee_add(rc_float_mul((float)last, s->times), s->time) <= time) return key_value(s, value[last]);
    const float place = ps2_ee_div(rc_ee_sub(time, s->time), s->times);
    const int32_t key = ps2_float_to_int(place);
    const float from = key_value(s, value[key]);
    return rc_ee_add(from, rc_float_mul(rc_ee_sub(key_value(s, value[key + 1]), from), rc_ee_sub(place, (float)key)));
}
