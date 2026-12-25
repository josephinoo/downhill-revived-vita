/* Overlay B's passes over an object before its batches, whole pairs in program order like native_skin_468
   (vu1_native_extra.h, whose notes on order, flags and ACC hold here): the light of a pool (1280-12C8, program 0040),
   a pool posed by one bone a vertex and lit (0640-06C0, program 0000) and the setup every program shares
   (1AE0-1CA8: the object's matrix by the view's three). Each returns the pairs it ran, or 0 before writing
   anything. port/vita/test_pass.c compares them with the translated blocks. */
static void native_pass_flags(Vu *u, const NativeFlags *flags, unsigned entry_status)
{
    Upper last = {0}; fmac_flags4(&last, flags->last, flags->mask);
    unsigned mac = last.mac;
    unsigned status = (mac & 15 ? 1 : 0) | (mac & 240 ? 2 : 0) | (mac & 3840 ? 4 : 0) | (mac & 61440 ? 8 : 0);
    unsigned sticky = (_mm_movemask_ps(_mm_castsi128_ps(flags->zero)) ? 1 : 0) |
                      (_mm_movemask_ps(_mm_castsi128_ps(flags->sign)) ? 2 : 0) |
                      (_mm_movemask_ps(_mm_castsi128_ps(flags->overflow)) ? 8 : 0);
    u->status = (entry_status & ~0xfu) | status | (sticky << 6);
    u->mac = mac; u->n_flags = 0; u->flag_head = 0;
    u->cycle += 64; u->flag_cycle = u->cycle;
}
#define cpu (*u->c)
#define NMUL(a,b,d) native_mul_c(&flags,(a),(b),(d))
#define NMADD(a,b,c_,d) native_madd_c(&flags,(a),(b),(c_),(d))
#define LOAD(a) _mm_loadu_ps(memory[(a) & 1023].f)
#define STORE(a,x,d) store_fields(memory[(a) & 1023].f, _mm_castps_si128(x), (d))
#define PASS_BEGIN(count) \
    if ((u->q_ready && u->q_ready > u->cycle) || (u->p_ready && u->p_ready > u->cycle) || (count) > 1024) return 0; \
    ps2_q128 *memory = cpu.vu0_mem; \
    drain_flags(u); update_q(u); \
    const unsigned entry_status = u->status; \
    __m128 v[32], c[32], acc = _mm_loadu_ps(cpu.vacc); \
    NATIVE_LOAD_FILE(); \
    NativeFlags flags = {_mm_setzero_si128(), _mm_setzero_si128(), _mm_setzero_si128(), _mm_setzero_ps(), 0}; \
    flags.sticky_complete = (u->status & 0xc0) == 0xc0; \
    uint16_t *vi = cpu.vi; \
    const __m128 one_w = lane4(v[0], 3), zero_x = lane4(v[0], 0); (void)one_w; (void)zero_x
#define PASS_END(written) do { NATIVE_STORE_FILE(written); _mm_storeu_ps(cpu.vacc, acc); native_pass_flags(u, &flags, entry_status); } while (0)

static unsigned native_light_1280(Vu *u)
{
    PASS_BEGIN((int16_t)cpu.vi[10]);
    unsigned pairs = 0;
    __m128 lit;
    do {
        NATIVE_RAW(23, minmax4(v[24], zero_x, 1));                                        /* 1280 */
        acc = NMUL(c[7], lane4(c[12], 0), 15);                                            /* 1288 */
        acc = NMADD(acc, c[8], lane4(c[12], 1), 15); vi[10]--;                            /* 1290 */
        NATIVE_FULL(24, NMADD(acc, c[11], lane4(c[12], 2), 15)); NATIVE_RAW(12, LOAD(vi[8])); vi[8]++;  /* 1298 */
        NATIVE_SET(23, NMUL(c[23], lane4(c[23], 3), 1), 1); STORE(vi[8] - 4, v[28], 15);  /* 12A0 */
        lit = NMUL(c[5], lane4(c[23], 0), 14);                                            /* 12A8 */
        lit = NMADD(lit, c[17], lane4(c[23], 1), 14);                                     /* 12B0 */
        NATIVE_FULL(12, native_itof(v[12], 1.0f / 4096.0f));                              /* 12B8 */
        NATIVE_SET(28, NMADD(lit, c[27], lane4(c[23], 2), 14), 14);                       /* 12C0 IBGTZ vi10 */
        NATIVE_SET(28, NMUL(c[23], lane4(c[23], 3), 1), 1);                               /* 12C8 (delay slot) */
        pairs += 10;
    } while ((int16_t)vi[10] > 0);
    acc = native_merge(acc, lit, 14);
    PASS_END(1u << 12 | 1u << 23 | 1u << 24 | 1u << 28);
    return pairs;
}

static unsigned native_pose_640(Vu *u)
{
    PASS_BEGIN((int16_t)cpu.vi[10]);
    unsigned pairs = 0;
    __m128 part;
    do {
        NATIVE_FULL(26, NMADD(acc, c[16], lane4(c[26], 2), 15)); vi[1] = vi[5] & vi[1];   /* 0640 */
        NATIVE_FULL(17, native_itof(v[17], 1.0f / 4096.0f));                              /* 0648 */
        acc = NMUL(c[21], lane4(c[5], 0), 15); STORE(vi[8] + 189, v[25], 15);             /* 0650 */
        acc = NMADD(acc, c[22], lane4(c[5], 1), 15); NATIVE_RAW(21, LOAD(vi[1] + 856));   /* 0658 */
        acc = NMADD(acc, c[23], lane4(c[5], 2), 15); NATIVE_RAW(22, LOAD(vi[1] + 857));   /* 0660 */
        NATIVE_FULL(6, NMADD(acc, c[24], one_w, 15)); NATIVE_RAW(23, LOAD(vi[1] + 858));  /* 0668 */
        NATIVE_RAW(25, minmax4(v[26], zero_x, 1)); NATIVE_RAW(24, LOAD(vi[1] + 859));     /* 0670 */
        part = NMUL(c[21], lane4(c[17], 0), 14);                                          /* 0678 */
        part = NMADD(part, c[22], lane4(c[17], 1), 14);                                   /* 0680 */
        NATIVE_SET(26, NMADD(part, c[23], lane4(c[17], 2), 14), 14);                      /* 0688 */
        NATIVE_SET(25, NMUL(c[25], lane4(c[25], 3), 1), 1);                               /* 0690 */
        part = NMUL(c[11], lane4(c[25], 0), 14); vi[10]--;                                /* 0698 */
        part = NMADD(part, c[27], lane4(c[25], 1), 14); vi[1] = (uint16_t)memory[(vi[8] + 1) & 1023].w[0];  /* 06A0 */
        NATIVE_SET(25, NMADD(part, c[28], lane4(c[25], 2), 14), 14); NATIVE_RAW(17, LOAD(vi[8] + 192));  /* 06A8 */
        NATIVE_SET(25, NMUL(c[25], lane4(c[25], 3), 1), 1); NATIVE_RAW(5, LOAD(vi[8])); vi[8]++;  /* 06B0 */
        acc = NMUL(c[14], lane4(c[26], 0), 15);                                           /* 06B8 IBGTZ vi10 */
        acc = NMADD(acc, c[15], lane4(c[26], 1), 15); STORE(vi[8] - 2, v[6], 14);         /* 06C0 (delay slot) */
        pairs += 17;
    } while ((int16_t)vi[10] > 0);
    PASS_END(1u << 5 | 1u << 6 | 1u << 17 | 1u << 21 | 1u << 22 | 1u << 23 | 1u << 24 | 1u << 25 | 1u << 26);
    return pairs;
}

/* Up to the program's end: the caller ends it at 1CB0. Specialized on sticky_complete (eliminates 52 runtime
   branches when both sticky Z and S are already set) and streams stores directly to cpu.vf so live Q registers
   stay within ARMv7's 16-register file without spilling. */
static inline __attribute__((always_inline)) unsigned native_setup_1ae0_impl(Vu *u, int sticky_complete)
{
    if ((u->q_ready && u->q_ready > u->cycle) || (u->p_ready && u->p_ready > u->cycle)) return 0;
    ps2_q128 *memory = cpu.vu0_mem;
    drain_flags(u); update_q(u);
    const unsigned entry_status = u->status;
    NativeFlags flags = {_mm_setzero_si128(), _mm_setzero_si128(), _mm_setzero_si128(), _mm_setzero_ps(), 0};
    flags.sticky_complete = sticky_complete;
    uint16_t *vi = cpu.vi;
    __m128 acc;
#define S_ROW(a0, a1, a2, a3, by, out_r) do { \
        acc = NMUL(a0, lane4(by, 0), 15); acc = NMADD(acc, a1, lane4(by, 1), 15); \
        acc = NMADD(acc, a2, lane4(by, 2), 15); out_r = NMADD(acc, a3, lane4(by, 3), 15); } while (0)
    const __m128 v17 = LOAD(0), v18 = LOAD(1), v19 = LOAD(2), v20 = LOAD(3);
    _mm_storeu_ps(cpu.vf[17].f, v17); _mm_storeu_ps(cpu.vf[18].f, v18);
    _mm_storeu_ps(cpu.vf[19].f, v19); _mm_storeu_ps(cpu.vf[20].f, v20);
    const __m128 c17 = operand4(v17), c18 = operand4(v18), c19 = operand4(v19), c20 = operand4(v20);
    __m128 v1, v2, v3, v4;
    {
        const __m128 a0 = operand4(LOAD(9)), a1 = operand4(LOAD(10)), a2 = operand4(LOAD(11)), a3 = operand4(LOAD(12));
        S_ROW(a0, a1, a2, a3, c17, v1); S_ROW(a0, a1, a2, a3, c18, v2);
        S_ROW(a0, a1, a2, a3, c19, v3); S_ROW(a0, a1, a2, a3, c20, v4);
    }
    {
        const __m128 m0 = LOAD(22), m1 = LOAD(23), m2 = LOAD(24), m3 = LOAD(25);
        _mm_storeu_ps(cpu.vf[9].f, m0); _mm_storeu_ps(cpu.vf[10].f, m1);
        _mm_storeu_ps(cpu.vf[11].f, m2); _mm_storeu_ps(cpu.vf[12].f, m3);
        const __m128 a0 = operand4(m0), a1 = operand4(m1), a2 = operand4(m2), a3 = operand4(m3);
        __m128 t;
        S_ROW(a0, a1, a2, a3, c17, t); STORE(27, t, 15);
        S_ROW(a0, a1, a2, a3, c18, t); STORE(28, t, 15);
        S_ROW(a0, a1, a2, a3, c19, t); STORE(29, t, 15);
        S_ROW(a0, a1, a2, a3, c20, t); STORE(30, t, 15);
    }
    {
        const __m128 p0 = LOAD(13), p1 = LOAD(14), p2 = LOAD(15), p3 = LOAD(16);
        _mm_storeu_ps(cpu.vf[25].f, p0); _mm_storeu_ps(cpu.vf[26].f, p1);
        _mm_storeu_ps(cpu.vf[27].f, p2); _mm_storeu_ps(cpu.vf[28].f, p3);
        const __m128 a0 = operand4(p0), a1 = operand4(p1), a2 = operand4(p2), a3 = operand4(p3);
        __m128 t;
        S_ROW(a0, a1, a2, a3, c17, t); STORE(176, t, 15);
        S_ROW(a0, a1, a2, a3, c18, t); STORE(177, t, 15); _mm_storeu_ps(cpu.vf[14].f, t);
        S_ROW(a0, a1, a2, a3, c19, t); STORE(178, t, 15); _mm_storeu_ps(cpu.vf[15].f, t);
        S_ROW(a0, a1, a2, a3, c20, t); STORE(179, t, 15); _mm_storeu_ps(cpu.vf[16].f, t);
    }
#undef S_ROW
    const __m128 d21 = LOAD(21), d4 = LOAD(4);
    _mm_storeu_ps(cpu.vf[5].f, d21); _mm_storeu_ps(cpu.vf[6].f, d4);
    _mm_storeu_ps(cpu.vf[31].f, LOAD(5)); _mm_storeu_ps(cpu.vf[11].f, LOAD(20));
    _mm_storeu_ps(cpu.vf[18].f, d21); _mm_storeu_ps(cpu.vf[19].f, d4);
    const __m128 s19z = lane4(operand4(d4), 2);
    _mm_storeu_ps(cpu.vf[1].f, native_merge(v1, NMUL(v1, s19z, 2), 2));
    _mm_storeu_ps(cpu.vf[2].f, native_merge(v2, NMUL(v2, s19z, 2), 2));
    _mm_storeu_ps(cpu.vf[3].f, native_merge(v3, NMUL(v3, s19z, 2), 2));
    _mm_storeu_ps(cpu.vf[4].f, native_merge(v4, NMUL(v4, s19z, 2), 2));
    _mm_storeu_ps(cpu.vf[13].f, LOAD(996));
    cpu.i = 0.0078125f;
    vi[4] = 0x7FFF; vi[2] = vi[14] = 0x238;
    _mm_storeu_ps(cpu.vacc, acc);
    native_pass_flags(u, &flags, entry_status);
    return 58;
}
static unsigned native_setup_1ae0(Vu *u)
{
    if ((u->status & 0xc0) == 0xc0) return native_setup_1ae0_impl(u, 1);
    return native_setup_1ae0_impl(u, 0);
}

#if defined(__ARM_NEON) && defined(__clang__)
/* Overlay A's burst of particles (program 29C0) in NEON's own words: groups of four that fly from one point along a
   direction and its turns, each a sprite of five qwords at VI5 (2AE0-2CB8), and the loop of its continuation that lights
   the sprites (2DC0-2E18). A turn of either loop reads little of the turn before, and the translated blocks run the last
   one: they leave the registers and flags, and these need to keep only that little. The sticky status flags of the turns
   before are left out: no program of the game's reads them (its FSANDs ask for 0x23 at most). */
static unsigned native_burst_2ae0(Vu *u)
{
    uint16_t *vi = cpu.vi;
    /* the packet is full from VI5 = 0x3FC on, looked at before each particle: a whole group is left for the blocks */
    if ((int16_t)vi[4] <= 4 || vi[5] >= 0x3FC - 35 || u->q_ready > u->cycle || u->p_ready > u->cycle) return 0;
    drain_flags(u); update_q(u);
    ps2_q128 *memory = cpu.vu0_mem;
#define REG(r) operand4(_mm_loadu_ps(cpu.vf[r].f))
#define ALL(v, lane) vdupq_lane_f32((lane) < 2 ? vget_low_f32(v) : vget_high_f32(v), (lane) & 1)
#define FRACTION(v) vsubq_f32((v), vcvtq_f32_s32(vcvtq_s32_f32(v)))
    const float32x4_t zero = vdupq_n_f32(0.0f), one = vdupq_n_f32(1.0f), half = vdupq_n_f32(0.5f), far = vdupq_n_f32(128.0f);
    const float32x4_t ax = REG(1), ay = REG(2), az = REG(3), grow = REG(20), head = REG(15);
    const float32x4_t rise = vaddq_f32(REG(22), zero), rate = REG(23), size0 = vaddq_f32(one, ALL(grow, 0)), age0 = ALL(grow, 3);
    const float32x4x2_t t02 = vzipq_f32(REG(4), REG(6)), t13 = vzipq_f32(REG(5), REG(7));   /* a corner of the screen each */
    const float32x4x2_t txy = vzipq_f32(t02.val[0], t13.val[0]);
    const float32x4_t tz = vzipq_f32(t02.val[1], t13.val[1]).val[0];
    const uint32x4_t tag = vreinterpretq_u32_s32(vcvtq_s32_f32(head));
    const uint32x2_t tail0 = {cpu.vf[18].w[2], 0}, tail1 = {cpu.vf[19].w[2], 0};   /* Z, and 2B18's zero */
    float32x4_t seed = REG(13), way = REG(21);
    unsigned at = vi[5], sprites = vi[3], left = vi[4], groups = 0;
    do {
        const float32x4_t square = vmulq_f32(way, way);
        float32x2_t length = vpadd_f32(vget_low_f32(square), vget_low_f32(square));
        length = vadd_f32(length, vmul_lane_f32(vget_high_f32(square), vget_low_f32(head), 0));
        const float squared = vget_lane_f32(length, 0);
        if (!(squared >= FLT_MIN && squared <= FLT_MAX)) break;   /* the blocks know what the divider makes of it */
        const float32x4_t age = FRACTION(vaddq_f32(age0, ALL(seed, 3)));
        seed = FRACTION(vaddq_f32(rise, vmulq_f32(seed, rate)));
        seed = vextq_f32(seed, seed, 1);
        const float32x4_t to = vmulq_n_f32(way, 1.0f / __builtin_sqrtf(squared)), from = vsubq_f32(zero, to);
        way = vsubq_f32(seed, half);
        /* the direction, and three times (x, y, z) -> (-y, z, x) */
        const float32x4_t dx = __builtin_shufflevector(to, from, 0, 5, 6, 4), dy = __builtin_shufflevector(to, from, 1, 2, 0, 5),
                          dz = __builtin_shufflevector(to, from, 2, 0, 5, 6);
        const float32x4_t px = vmulq_f32(dx, age), py = vmulq_f32(dy, age), pz = vmulq_f32(dz, age);
#define ALONG(lane, start) vaddq_f32(vaddq_f32(vaddq_f32(vmulq_f32(ALL(ax, lane), px), vmulq_f32(ALL(ay, lane), py)), \
                                               vmulq_f32(ALL(az, lane), pz)), (start))
        const float32x4_t x = ALONG(0, txy.val[0]), y = ALONG(1, txy.val[1]), z = ALONG(2, tz);
        const float32x4_t size = vaddq_f32(size0, vmulq_f32(age, ALL(grow, 1)));
        const float32x4_t light = vmulq_f32(vminq_f32(vsubq_f32(one, age), age), vminq_f32(z, far));
        const int32x4x2_t from_xy = vzipq_s32(vcvtq_n_s32_f32(vsubq_f32(x, size), 4), vcvtq_n_s32_f32(vsubq_f32(y, size), 4));
        const int32x4x2_t to_xy = vzipq_s32(vcvtq_n_s32_f32(vaddq_f32(x, size), 4), vcvtq_n_s32_f32(vaddq_f32(y, size), 4));
        const float32x4x2_t way_xy = vzipq_f32(dx, dy), way_z = vzipq_f32(dz, vdupq_n_f32(cpu.vf[12].f[3]));
        const uint32x4x2_t lit = vzipq_u32(vdupq_lane_u32(vget_high_u32(tag), 0), vreinterpretq_u32_s32(vcvtq_s32_f32(light)));
        int32_t bright[4]; uint32_t pick[4];
        vst1q_s32(bright, vreinterpretq_s32_f32(light)); vst1q_u32(pick, vreinterpretq_u32_f32(seed));
#define HALF(pairs, i) ((i) & 1 ? vget_high_u32(vreinterpretq_u32_f32((pairs).val[(i) >> 1])) : vget_low_u32(vreinterpretq_u32_f32((pairs).val[(i) >> 1])))
#define HALF_S(pairs, i) ((i) & 1 ? vreinterpret_u32_s32(vget_high_s32((pairs).val[(i) >> 1])) : vreinterpret_u32_s32(vget_low_s32((pairs).val[(i) >> 1])))
#define HALF_U(pairs, i) ((i) & 1 ? vget_high_u32((pairs).val[(i) >> 1]) : vget_low_u32((pairs).val[(i) >> 1]))
#define SPRITE(i) do { \
        if (bright[i] <= 0) break;   /* 2C50: behind, or before or after its time */ \
        uint32_t *to_ = memory[at].w; \
        const uint32x4_t look = vld1q_u32(memory[8 + (pick[i] & 15)].w); \
        vst1q_u32(to_, vcombine_u32(vget_low_u32(tag), HALF_U(lit, i))); \
        vst1q_u32(to_ + 4, vcombine_u32(vget_low_u32(look), HALF(way_xy, i))); \
        if (bright[i] < 0x3f800000) break;   /* 2C78: too dark to see, the next one goes over it */ \
        vst1q_u32(to_ + 8, vcombine_u32(HALF_S(from_xy, i), tail0)); \
        vst1q_u32(to_ + 12, vcombine_u32(vget_high_u32(look), HALF(way_z, i))); \
        vst1q_u32(to_ + 16, vcombine_u32(HALF_S(to_xy, i), tail1)); \
        at += 5; sprites++; } while (0)
        SPRITE(0); SPRITE(1); SPRITE(2); SPRITE(3);
        left -= 4; groups++;
    } while (left > 4 && at < 0x3FC - 35);
    if (!groups) return 0;
    _mm_storeu_ps(cpu.vf[13].f, seed); store_fields(cpu.vf[21].f, _mm_castps_si128(way), 14);
    vi[3] = (uint16_t)sprites; vi[4] = (uint16_t)left; vi[5] = (uint16_t)at;
    u->cycle += 64;
    return groups * 158;
#undef HALF
#undef HALF_S
#undef HALF_U
#undef SPRITE
#undef ALONG
#undef FRACTION
}

static unsigned native_burst_light_2dc0(Vu *u)
{
    uint16_t *vi = cpu.vi;
    if (vi[5] > 1024 || vi[6] + 10 > vi[5] || (vi[5] - vi[6]) % 5 || u->q_ready > u->cycle || u->p_ready > u->cycle) return 0;
    drain_flags(u); update_q(u);
    ps2_q128 *memory = cpu.vu0_mem;
    const float32x4_t zero = vdupq_n_f32(0.0f), low = vdupq_n_f32(8388609.0f), high = vdupq_n_f32(8388863.0f);
    const float32x4_t ax = REG(1), ay = REG(2), az = REG(3), r = REG(4), g = REG(5), b = REG(6), w = REG(7), base = REG(8);
    const float fade = vgetq_lane_f32(REG(16), 1);
    /* a sprite's normal lies in the words its texture coordinates leave, its opacity in the colour's */
#define OPACITY(i) vcvtq_f32_s32(vdupq_n_s32((int32_t)memory[(i) & 1023].w[3]))
#define LIGHTS(i) vaddq_f32(vaddq_f32(vmulq_n_f32(ax, memory[((i) + 1) & 1023].f[2]), vmulq_n_f32(ay, memory[((i) + 1) & 1023].f[3])), \
                            vmulq_n_f32(az, memory[((i) + 3) & 1023].f[2]))
#define START(i) vaddq_f32(vsetq_lane_f32(vgetq_lane_f32(vmulq_n_f32(OPACITY(i), fade), 0), base, 3), low)
    unsigned at = vi[6], sprites = 0;
    float32x4_t l = REG(10);   /* the first sprite's comes from registers, not from memory */
    for (; at != vi[5] - 5u; at += 5, sprites++) {
        const float32x2_t xy = vget_low_f32(l), zw = vget_high_f32(l);
        float32x4_t c = vaddq_f32(START(at), vsetq_lane_f32(0.0f, vmulq_lane_f32(r, xy, 0), 3));
        c = vaddq_f32(c, vsetq_lane_f32(0.0f, vmulq_lane_f32(g, xy, 1), 3));
        c = vaddq_f32(c, vsetq_lane_f32(0.0f, vmulq_lane_f32(b, zw, 0), 3));
        vst1q_f32(memory[at].f, vminq_f32(vaddq_f32(c, vmulq_lane_f32(w, zw, 1)), high));
        l = vmaxq_f32(LIGHTS(at + 5), zero);
    }
    _mm_storeu_ps(cpu.vacc, START(at)); _mm_storeu_ps(cpu.vf[10].f, l);
    _mm_storeu_ps(cpu.vf[11].f, LIGHTS(at + 5));
    cpu.vf[15].f[3] = vgetq_lane_f32(OPACITY(at + 5), 0);
    vi[6] = (uint16_t)at;
    u->cycle += 64;
    return sprites * 12;
#undef REG
#undef ALL
#undef OPACITY
#undef LIGHTS
#undef START
}
#endif
#undef cpu
#undef NMUL
#undef NMADD
#undef LOAD
#undef STORE
#undef PASS_BEGIN
#undef PASS_END
