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
#undef PUT_XYZ
#undef VF
