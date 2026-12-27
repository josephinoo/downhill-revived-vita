/* The game's VU1 programs compiled to C (port/tools/vu1c.py makes vu1c.inc): what their operations are, those of
   vu0_interp.c's VU1 path. Included by vu1_native.c. */
#define VU1C_VF0 _mm_setr_ps(0.0f, 0.0f, 0.0f, 1.0f)
#define VU1C_ARG(x) operand4(x)
#define VU1C_LOAD(at) _mm_loadu_ps(m[(at) & 1023].f)
#define VU1C_STORE(at, v, d) store_fields(m[(at) & 1023].w, _mm_castps_si128(v), d)
#define VU1C static inline __attribute__((always_inline))

VU1C __m128 vu1c_blend(__m128 old, __m128 v, int d)
{
    const __m128i keep = _mm_setr_epi32(d & 8 ? 0 : -1, d & 4 ? 0 : -1, d & 2 ? 0 : -1, d & 1 ? 0 : -1);
#ifdef __ARM_NEON
    return vbslq_f32(vreinterpretq_u32_s64(keep), old, v);
#else
    return _mm_castsi128_ps(_mm_or_si128(_mm_and_si128(keep, _mm_castps_si128(old)), _mm_andnot_si128(keep, _mm_castps_si128(v))));
#endif
}
VU1C float vu1c_lane(__m128 v, int lane) { float f[4]; _mm_storeu_ps(f, v); return f[lane]; }
VU1C uint32_t vu1c_bits(__m128 v, int lane) { uint32_t w[4]; _mm_storeu_ps((float *)w, v); return w[lane]; }
VU1C __m128 vu1c_itof(__m128 v, int bc)
{
    static const float scale[4] = {1.0f, 1.0f / 16.0f, 1.0f / 4096.0f, 1.0f / 32768.0f};
    return _mm_mul_ps(_mm_cvtepi32_ps(_mm_castps_si128(v)), _mm_set1_ps(scale[bc]));
}
/* fs.yzx * ft.zxy, w 0 */
VU1C __m128 vu1c_cross(__m128 a, __m128 b)
{
    return _mm_mul_ps(_mm_shuffle_ps(a, a, _MM_SHUFFLE(3, 0, 2, 1)), _mm_shuffle_ps(b, b, _MM_SHUFFLE(3, 1, 0, 2)));
}
VU1C unsigned vu1c_status(unsigned mac) { return (mac & 0xF ? 1u : 0) | (mac & 0xF0 ? 2u : 0); }
/* CLIP fs.xyz, ft.w: the signs and sizes compared as integers (upper_proven, 0x1F) */
VU1C unsigned vu1c_clip(__m128 fs, __m128 ft)
{
    uint32_t v[4], w = vu1c_bits(ft, 3);
    const int32_t bound = (int32_t)(w & 0x7f800000 ? w & 0x7fffffff : 0x007fffff);
    unsigned bits = 0;
    _mm_storeu_ps((float *)v, fs);
    for (unsigned k = 0; k < 3; k++)
        bits |= (unsigned)((int32_t)v[k] > bound) << (k * 2) | (unsigned)((int32_t)(v[k] ^ 0x80000000u) > bound) << (k * 2 + 1);
    return bits;
}
VU1C float vu1c_finite(float f) { return arithmetic(NULL, f); }
VU1C float vu1c_div(float s, float t)
{
    s = vu1c_finite(s); t = vu1c_finite(t);
    return vu1c_finite(t == 0.0f ? vu_max(signbit(s) != signbit(t)) : s / t);
}
/* The status bits of s / t: I, 0 by 0; D, by 0. */
VU1C unsigned vu1c_divided(float s, float t) { return vu1c_finite(t) == 0.0f ? vu1c_finite(s) == 0.0f ? 0x10 : 0x20 : 0; }
VU1C float vu1c_sqrt(float t) { return vu1c_finite(sqrtf(fabsf(vu1c_finite(t)))); }
VU1C float vu1c_rsqrt(float s, float t)
{
    const int negative = signbit(s) != signbit(t);
    s = vu1c_finite(s); t = vu1c_finite(t);
    if (t == 0.0f) return s == 0.0f ? (negative ? -0.0f : 0.0f) : vu_max(negative);
    return vu1c_finite(s / sqrtf(fabsf(t)));
}
VU1C float vu1c_esum(__m128 v) { float f[4]; _mm_storeu_ps(f, v); return f[0] + f[1] + f[2] + f[3]; }
VU1C float vu1c_erleng(__m128 v)
{
    float f[4]; _mm_storeu_ps(f, v);
    const float p = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    return p != 0 ? 1.0f / p : p;
}
VU1C float vu1c_ersqrt(float p) { if (p >= 0) p = sqrtf(p); return p != 0 ? 1.0f / p : p; }
VU1C float vu1c_ercpr(float p) { return p != 0 ? 1.0f / p : p; }

#include "vu1c.inc"

/* The program at addr of overlay A, or B: 1 run, 0 not one of these (nothing touched), -1 a kick refused. */
int vita_vu1c_run(int b, unsigned addr, ps2_cpu *c, unsigned top, unsigned itop, ps2_vu_kick_fn kick, void *opaque)
{
    return vu1c_dispatch(b, addr, c, top, itop, kick, opaque);
}
