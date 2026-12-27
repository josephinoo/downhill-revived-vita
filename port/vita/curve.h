/* The game's animation curves, for the ones written by hand (curve_smooth.c, curve_even.c). */
#include "vec.h"
typedef struct CurveScale { float time, times, value, values; } CurveScale;   /* before the curve */
typedef struct CurveKey { uint8_t time, value; int16_t slope; } CurveKey;
typedef struct Curve { uint16_t kind[2]; int16_t count; CurveKey key[1]; } Curve;
PS2_INLINE float key_time(const CurveScale *s, uint8_t v) { return rc_ee_add(rc_float_mul((float)v, s->times), s->time); }
PS2_INLINE float key_value(const CurveScale *s, uint8_t v) { return rc_ee_add(rc_float_mul((float)v, s->values), s->value); }
