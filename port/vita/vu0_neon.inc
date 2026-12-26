/* The two VU0 programs the scene walk calls most, by hand in NEON: 0x0 (is a sphere in view) and 0x7B8 (a squared distance).
   They leave the registers that native0_cull and native0_length_squared (../runtime/vu0_native.h) leave: the
   same 2 KB over random registers, simulated (finding 299). Only the object's own numbers are clamped to the largest float, as in those: the matrices and
   the sums are finite whenever the game's coordinates are. */
#define VF(i) vld1q_f32(cpu->vf[i].f)
#define PUT_XYZ(i, v) do { vst1_f32(cpu->vf[i].f, vget_low_f32(v)); vst1q_lane_f32(cpu->vf[i].f + 2, v, 2); } while (0)

static inline __attribute__((always_inline)) float32x4_t neon_finite(float32x4_t v)
{
    const uint32x4_t u = vminq_u32(vreinterpretq_u32_f32(v), vdupq_n_u32(0xFF7FFFFF));
    return vreinterpretq_f32_s32(vminq_s32(vreinterpretq_s32_u32(u), vdupq_n_s32(0x7F7FFFFF)));
}
static inline __attribute__((always_inline)) uint32x4_t neon_negative(float32x4_t v)
{
    return vreinterpretq_u32_s32(vshrq_n_s32(vreinterpretq_s32_f32(v), 31));
}

static void neon0_cull(ps2_cpu *cpu)
{
    const float32x4_t ball = neon_finite(VF(5)), zero = vdupq_n_f32(0);
    const float32x4_t at = vaddq_f32(ball, neon_finite(VF(4)));
    const float32x4_t size = vdupq_lane_f32(vget_high_f32(ball), 1);
    float32x4_t whole = vdupq_n_f32(1.0f);
    __asm__("" : "+w"(whole));   /* or the compiler leaves the product out, and with it the flush of a tiny size to 0 */
    const float32x4_t radius = vaddq_f32(size, zero), scaled = vmulq_f32(size, whole);
    const float32x2_t xy = vget_low_f32(at), z = vget_high_f32(at);
    const float32x4_t v29 = vaddq_f32(vaddq_f32(vmulq_lane_f32(VF(7), xy, 0), vmulq_lane_f32(VF(8), xy, 1)), vmulq_lane_f32(VF(9), z, 0));
    const float32x4_t acc = vaddq_f32(vmulq_lane_f32(VF(15), xy, 0), vmulq_lane_f32(VF(16), xy, 1));
    const float32x4_t v30 = vaddq_f32(acc, vmulq_lane_f32(VF(19), z, 0));
    const float32x4_t v27 = vaddq_f32(v29, radius), v25 = vsubq_f32(v29, scaled);
    const float32x4_t v28 = vaddq_f32(v30, radius), v26 = vsubq_f32(v30, scaled);
    const float32x2_t v10 = vadd_f32(vget_low_f32(neon_finite(VF(10))), vdup_lane_f32(vget_high_f32(v27), 0));

    PUT_XYZ(31, at);
    vst1q_lane_f32(cpu->vf[17].f, radius, 0);
    vst1q_lane_f32(cpu->vf[11].f + 3, scaled, 3);
    vst1q_f32(cpu->vf[29].f, v29);
    vst1q_f32(cpu->vf[30].f, v30);
    vst1q_f32((float *)cpu->vacc, acc);
    PUT_XYZ(27, v27); PUT_XYZ(25, v25); PUT_XYZ(28, v28); PUT_XYZ(26, v26);
    vst1_lane_f32(cpu->vf[10].f, v10, 0);

    /* the signs of all five at once: the sides' x 0x80 and y 0x40, 2 for any of the others' x y z, v10's x 0x8000 */
    const uint32x4_t sides = {0x80, 0x40, 0, 0}, others = {2, 2, 2, 0};
    const uint32x4_t outside = vorrq_u32(vandq_u32(neon_negative(v27), sides), vandq_u32(neon_negative(v28), others));
    const uint32x4_t touching = vorrq_u32(vandq_u32(neon_negative(v25), sides), vandq_u32(neon_negative(v26), others));
    const uint32x2x2_t two = vuzp_u32(vorr_u32(vget_low_u32(outside), vget_high_u32(outside)),
                                      vorr_u32(vget_low_u32(touching), vget_high_u32(touching)));
    const uint32x2_t behind = vand_u32(vreinterpret_u32_s32(vshr_n_s32(vreinterpret_s32_f32(v10), 31)), vcreate_u32(0x8000));
    const uint64_t signs = vget_lane_u64(vreinterpret_u64_u32(vorr_u32(vorr_u32(two.val[0], two.val[1]), behind)), 0);
    const unsigned first = (unsigned)signs, far = first >> 8;
    cpu->vi[2] = (first & 0xFF) | far;
    cpu->vi[3] = far;
    cpu->vi[5] = (unsigned)(signs >> 32);
    cpu->vi[4] = (unsigned)(signs >> 32) & 0xC0;
    cpu->vi[6] = 0xC0; cpu->vi[7] = 0x80;
    cpu->i = 1.0f;
    cpu->vu0_ctrl[10] = 0xC0;
}

static void neon0_length_squared(ps2_cpu *cpu)
{
    const float32x4_t point = vaddq_f32(neon_finite(VF(1)), neon_finite(VF(4))), one = vdupq_n_f32(1.0f);
    const float32x4_t squared = vmulq_f32(point, point);
    const float32x2_t xy = vget_low_f32(squared), sum = vpadd_f32(xy, xy);
    PUT_XYZ(3, point); PUT_XYZ(7, one); PUT_XYZ(5, squared);
    vst1_lane_f32((float *)cpu->vacc, sum, 0);
    vst1_lane_f32(cpu->vf[6].f, vadd_f32(sum, vget_high_f32(squared)), 0);
    cpu->vu0_ctrl[10] = 0x808;
}
/* a row of x, one of y and one of z times the lanes of v */
static inline __attribute__((always_inline)) float32x4_t neon_rows(float32x4_t x, float32x4_t y, float32x4_t z, float32x4_t v, float32x4_t *acc)
{
    *acc = vmlaq_lane_f32(vmulq_lane_f32(x, vget_low_f32(v), 0), y, vget_low_f32(v), 1);
    return vmlaq_lane_f32(*acc, z, vget_high_f32(v), 0);
}

/* native0_transform_basis: the object's three axes by four matrices, its place by its own axes */
static void neon0_transform_basis(ps2_cpu *cpu)
{
    const float32x4_t zero = vdupq_n_f32(0);
    const float32x4_t a = VF(1), b = VF(2), c = VF(3), fa = neon_finite(a), fb = neon_finite(b), fc = neon_finite(c);
    const float32x4_t origin = vaddq_f32(neon_finite(VF(4)), neon_finite(VF(5)));
    float32x4_t acc;
    PUT_XYZ(31, origin);
    vst1q_f32(cpu->vf[6].f, a); vst1q_f32(cpu->vf[7].f, b); vst1q_f32(cpu->vf[8].f, c);

    /* turned over: what was not moved, on the diagonal and in w, stays as it was */
    const uint32x4_t d1 = {0, ~0u, ~0u, 0}, d2 = {~0u, 0, ~0u, 0}, d3 = {~0u, ~0u, 0, 0};
    const float32x4x2_t t = vtrnq_f32(fa, fb);
    const float32x4_t t1 = vaddq_f32(vcombine_f32(vget_low_f32(t.val[0]), vget_low_f32(fc)), zero);
    const float32x4_t t2 = vaddq_f32(vcombine_f32(vget_low_f32(t.val[1]), vdup_lane_f32(vget_low_f32(fc), 1)), zero);
    const float32x4_t t3 = vaddq_f32(vcombine_f32(vget_high_f32(t.val[0]), vget_high_f32(fc)), zero);
    vst1q_f32(cpu->vf[1].f, vbslq_f32(d1, t1, a)); vst1q_f32(cpu->vf[2].f, vbslq_f32(d2, t2, b)); vst1q_f32(cpu->vf[3].f, vbslq_f32(d3, t3, c));
    const float32x4_t place = neon_rows(vbslq_f32(d1, t1, fa), vbslq_f32(d2, t2, fb), vbslq_f32(d3, t3, fc), neon_finite(origin), &acc);
    PUT_XYZ(4, place);

#define BY(r0, r1, r2, to) do { \
        const float32x4_t x = neon_finite(VF(r0)), y = neon_finite(VF(r1)), z = neon_finite(VF(r2)); \
        const float32x4_t p = neon_rows(x, y, z, fa, &acc), q = neon_rows(x, y, z, fb, &acc), r = neon_rows(x, y, z, fc, &acc); \
        vst1q_f32(cpu->vf[to].f, p); vst1q_f32(cpu->vf[to + 1].f, q); vst1q_f32(cpu->vf[to + 2].f, r); \
    } while (0)
    BY(9, 10, 11, 21); BY(13, 14, 15, 25); BY(17, 18, 19, 9); BY(12, 16, 20, 28);
#undef BY
    vst1q_f32((float *)cpu->vacc, acc);
    cpu->vu0_ctrl[10] = 0x760;
}

/* native0_bounds: a box against the view: its middle by two matrices, and how far it reaches along each of their rows */
static void neon0_bounds(ps2_cpu *cpu)
{
    const float32x4_t loaded = vld1q_f32(cpu->vu0_mem[0].f), zero = vdupq_n_f32(0);
    const float32x4_t p7 = neon_finite(VF(7)), p8 = neon_finite(VF(8)), p9 = neon_finite(VF(9));
    const float32x4_t p15 = neon_finite(VF(15)), p16 = neon_finite(VF(16)), p19 = neon_finite(VF(19));
    const float32x4_t middle = neon_finite(VF(4)), other = neon_finite(VF(5));
    const uint32x4_t third = {0, 0, ~0u, 0}, xyz = {0x7FFFFFFF, 0x7FFFFFFF, 0x7FFFFFFF, ~0u};
    float32x4_t acc, e = VF(11), f = VF(12), g = VF(13), far[3], near[3];
    float32x4_t v17 = neon_rows(p7, p8, p9, middle, &acc);
    const float32x4_t v18 = neon_rows(p15, p16, p19, middle, &acc);
    v17 = vbslq_f32(third, vaddq_f32(v17, vdupq_lane_f32(vget_low_f32(neon_finite(loaded)), 0)), v17);
    vst1q_f32(cpu->vf[10].f, loaded);
    for (int axis = 0; axis < 3; axis++) {
        if (axis) {
#define TURN(v) do { v = vextq_f32(v, v, 1); v = vbslq_f32(third, vaddq_f32(vdupq_lane_f32(vget_high_f32(neon_finite(v)), 1), zero), v); } while (0)
            TURN(e); TURN(f); TURN(g);
#undef TURN
        }
        const float32x4_t fe = neon_finite(e), ff = neon_finite(f), fg = neon_finite(g);
        far[axis] = vmlaq_f32(vmlaq_f32(vmulq_f32(fe, p15), ff, p16), fg, p19);
        near[axis] = vmlaq_f32(vmlaq_f32(vmulq_f32(fe, p7), ff, p8), fg, p9);
        far[axis] = vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(far[axis]), xyz));
        near[axis] = vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(near[axis]), xyz));
    }
    vst1q_f32(cpu->vf[11].f, e); vst1q_f32(cpu->vf[12].f, f); vst1q_f32(cpu->vf[13].f, g);
    vst1q_f32(cpu->vf[25].f, near[0]); vst1q_f32(cpu->vf[24].f, near[1]); vst1q_f32(cpu->vf[23].f, near[2]);
    vst1q_f32(cpu->vf[26].f, far[2]);
    const float32x4_t v22 = vaddq_f32(vaddq_f32(far[0], far[1]), far[2]), v21 = vaddq_f32(vaddq_f32(near[0], near[1]), near[2]);
    const float32x4_t v28 = neon_rows(p7, p8, p9, other, &acc), v27 = neon_rows(p15, p16, p19, other, &acc);
    vst1q_f32((float *)cpu->vacc, acc);
    const float32x4_t v20 = vaddq_f32(v28, v17), v19 = vaddq_f32(v27, v18);
    const float32x4_t a = vaddq_f32(v20, v21), b = vaddq_f32(v19, v22), c = vsubq_f32(v20, v21), d = vsubq_f32(v19, v22);
    vst1q_f32(cpu->vf[17].f, v17); vst1q_f32(cpu->vf[18].f, v18); vst1q_f32(cpu->vf[27].f, v27); vst1q_f32(cpu->vf[28].f, v28);   /* their w */
    PUT_XYZ(22, v22); PUT_XYZ(21, v21); PUT_XYZ(20, v20); PUT_XYZ(19, v19);
    PUT_XYZ(18, a); PUT_XYZ(17, b); PUT_XYZ(27, c); PUT_XYZ(28, d);

    const uint32x4_t two = {0x80, 0x40, 0, 0}, three = {0x80, 0x40, 0x20, 0};
    const uint32x4_t sb = vandq_u32(neon_negative(b), three), sd = vandq_u32(neon_negative(d), three);
    const uint64_t out = vget_lane_u64(vreinterpret_u64_u32(vpadd_u32(vget_low_u32(vandq_u32(neon_negative(a), two)), vorr_u32(vget_low_u32(sb), vget_high_u32(sb)))), 0);
    const uint64_t in = vget_lane_u64(vreinterpret_u64_u32(vpadd_u32(vget_low_u32(vandq_u32(neon_negative(c), two)), vorr_u32(vget_low_u32(sd), vget_high_u32(sd)))), 0);
    cpu->vi[3] = (unsigned)out; cpu->vi[4] = (unsigned)(out >> 32); cpu->vi[2] = (unsigned)out | (unsigned)(out >> 32);
    cpu->vi[6] = (unsigned)(in >> 32); cpu->vi[5] = (unsigned)in | (unsigned)(in >> 32);
    cpu->vi[9] = 0xE0; cpu->vi[10] = 0xC0;
    cpu->vu0_ctrl[10] = 0x4F0;
}
#undef PUT_XYZ
#undef VF
