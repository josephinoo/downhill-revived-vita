/* Program 2E48's projected particle quads, 2F90..30B8, up to 41 quads.
   The AOT setup, alternating packet buffers, outer group loop and kicks stay.
   Preserve raw MR32 moves, upper/lower issue order, both DIV results and the
   four-slot MAC/CLIP reads. Clipped quads mark both output corner W fields.
   Unsupported counts or pending Q decline before any direct writes. */
static inline __attribute__((always_inline)) unsigned native_particles_2e48_impl(Vu *u, int sticky_complete)
{
  unsigned remaining = u->c->vi[8];
  if (!remaining || remaining > 41 || (u->q_ready && u->q_ready > u->cycle))
    return 0;
  ps2_q128 *memory = u->c->vu0_mem;
#define cpu (*u->c)
  drain_flags(u);
  update_q(u);
  unsigned entry_status = u->status;
  __m128 v[32], c[32], acc = _mm_loadu_ps(cpu.vacc);
  NATIVE_LOAD_FILE();
  NativeFlags flags = {_mm_setzero_si128(), _mm_setzero_si128(),
                       _mm_setzero_si128(), _mm_setzero_ps(), 0};
  flags.sticky_complete = sticky_complete;
  unsigned clip = u->clip, pairs = 0;
  uint16_t *vi = cpu.vi;
  float q = cpu.q;
  unsigned q_flags = u->status & 0x30;
#define NADD(a, b, d) native_add_c(&flags, (a), (b), (d))
#define NSUB(a, b, d) native_sub_c(&flags, (a), (b), (d))
#define NMUL(a, b, d) native_mul_c(&flags, (a), (b), (d))
#define NMADD(a, b, c_, d) native_madd_c(&flags, (a), (b), (c_), (d))
#define NMSUB(a, b, c_, d)                                                     \
  native_result(&flags,                                                        \
                VU_SUB4(proven_operand4((a), 1),                               \
                        VU_PRODUCT4(proven_operand4((b), 1),                   \
                                    proven_operand4((c_), 1))),                \
                (d))
#define FULL(r, x) NATIVE_FULL(r, x)
#define SET(r, x, d) NATIVE_SET(r, x, d)
#define RAW(r, x) NATIVE_RAW(r, x)
#define SETRAW(r, x, d) NATIVE_SETRAW(r, x, d)
#define SETMR32(r, s, d) do {                                                  \
    __m128 _sv = _mm_shuffle_ps(v[s], v[s], 0x39);                             \
    __m128 _sc = _mm_shuffle_ps(c[s], c[s], 0x39);                             \
    v[r] = native_merge(v[r], _sv, (d));                                       \
    c[r] = native_merge(c[r], _sc, (d));                                       \
  } while (0)
#define LOAD(a) _mm_loadu_ps(memory[(a) & 1023].f)
#define STORE(a, x, d)                                                         \
  store_fields(memory[(a) & 1023].f, _mm_castps_si128(x), (d))
#define DIVIDE(cw)                                                             \
  do {                                                                         \
    float den = _mm_cvtss_f32(lane4((cw), 3));                                 \
    q_flags = den == 0 ? 0x20 : 0;                                             \
    q = den == 0 ? vu_max(signbit(den)) : native_arithmetic(VU_DIVF(1.0f, den)); \
  } while (0)
  do {
    FULL(8, NMADD(acc, c[9], lane4(c[25], 1), 15));
    SET(10, NMUL(c[10], c[25], 12), 12);
    SET(25, NSUB(c[25], c[26], 12), 12);
    SET(17, NADD(c[28], lane4(c[7], 3), 2), 2);
    DIVIDE(c[7]);
    float q1 = q;
    SET(18, NADD(c[28], lane4(c[8], 3), 2), 2);
    RAW(6, LOAD(256 + vi[5]));
    acc = native_merge(acc, NMUL(c[16], c[10], 12), 12);
    RAW(5, LOAD(vi[5]));
    vi[5]++;
    SET(9, NMSUB(acc, c[14], c[10], 12), 12);
    v[7] = native_merge(v[7], lane4(v[27], 3), 1);
    c[7] = native_merge(c[7], lane4(c[27], 3), 1);
    SET(10, NMADD(acc, c[14], c[10], 12), 12);
    SETMR32(9, 0, 3);
    acc = NMUL(c[0], lane4(c[27], 2), 15);
    FULL(6, native_itof(v[6], 1.0f / 16));
    SETMR32(16, 5, 2);
    /* 2FE0 consumes the first Q while replacing it with 1/vf8.w. */
    FULL(7, NMADD(acc, c[7], _mm_set1_ps(q1), 15));
    DIVIDE(c[8]);
    FULL(9, NMUL(c[9], _mm_set1_ps(q1), 15));
    vi[7] =
        (uint16_t)_mm_cvtsi128_si32(_mm_srli_si128(_mm_castps_si128(v[5]), 12));
    acc = NMUL(c[1], lane4(c[5], 0), 15);
    acc = NMADD(acc, c[2], lane4(c[5], 1), 15);
    SETMR32(16, 16, 4);
    SETRAW(7, minmax4(v[7], lane4(v[27], 0), 0), 1);
    SETMR32(10, 0, 3);
    SET(17, NADD(c[28], c[7], 12), 12);
    SETMR32(14, 6, 2);
    acc = NMADD(acc, c[3], lane4(c[5], 2), 15);
    vi[7] &= vi[14];
    FULL(8, NMUL(c[8], _mm_set1_ps(q), 15));
    SETMR32(16, 16, 8);
    FULL(10, NMUL(c[10], _mm_set1_ps(q), 15));
    vi[6] = (uint16_t)(vi[6] + 6);
    RAW(19, native_ftoi(v[7], 16));
    STORE(vi[6] + 1, v[15], 15);
    clip = ((clip << 6) | native_clip(v[17], lane4(v[28], 3))) & 0xffffff;
    STORE(vi[6] + 4, v[15], 15);
    SET(18, NADD(c[28], c[8], 12), 12);
    STORE(vi[6], v[9], 15);
    SETRAW(8, native_ftoi(v[8], 16), 14);
    STORE(vi[6] + 3, v[10], 15);
    FULL(7, NMADD(acc, c[4], lane4(c[0], 3), 15));
    v[8] = native_merge(v[8], lane4(v[19], 3), 1);
    c[8] = native_merge(c[8], lane4(c[19], 3), 1);
    acc = NMUL(c[11], lane4(c[6], 0), 15);
    vi[13] = (uint16_t)_mm_cvtsi128_si32(
        _mm_srli_si128(_mm_castps_si128(v[19]), 12));
    clip = ((clip << 6) | native_clip(v[18], lane4(v[28], 3))) & 0xffffff;
    SETMR32(14, 14, 4);
    acc = NMADD(acc, c[12], lane4(c[6], 1), 15);
    STORE(vi[6] + 2, v[19], 15);
    /* 3068 SQ reads the old VF8, before its upper MADD commits. */
    STORE(vi[6] + 5, v[8], 15);
    FULL(8, NMADD(acc, c[13], lane4(c[6], 2), 15));
    acc = native_merge(acc, NADD(c[30], c[0], 12), 12);
    vi[13] |= vi[3];
    SET(10, NMADD(acc, c[31], lane4(c[7], 3), 12), 12);
    vi[1] = (clip & 0xbefbef) != 0;
    /* FMAND at 3098 sees this 3078 result, four pairs earlier. */
    __m128 flag_value = v[10];
    SETRAW(25, minmax4(v[25], lane4(v[0], 3), 0), 12);
    vi[1] |= vi[9];
    FULL(9, NMUL(c[8], lane4(c[6], 3), 15));
    remaining--;
    vi[8] = (uint16_t)remaining;
    SET(16, NMUL(c[27], lane4(c[8], 3), 4), 4);
    unsigned clipped = vi[1];
    SETRAW(10, minmax4(v[10], v[29], 0), 12);
    Upper branch = {0};
    fmac_flags4(&branch, flag_value, 12);
    vi[9] = (uint16_t)(branch.mac & vi[15]);
    if (clipped) {
      memory[(vi[6] + 2) & 1023].w[3] = vi[13];
      memory[(vi[6] + 5) & 1023].w[3] = vi[13];
      native_clipped_vertices += 2;
      pairs += 2;
    }
    acc = NADD(c[7], lane4(c[0], 0), 15);
    FULL(7, NMSUB(acc, c[9], lane4(c[25], 1), 15));
    vi[9] |= vi[7];
    pairs += 36;
    native_vertices += 2;
  } while (remaining);
  NATIVE_STORE_FILE(1u << 5 | 1u << 6 | 1u << 7 | 1u << 8 | 1u << 9 | 1u << 10 |
                    1u << 14 | 1u << 16 | 1u << 17 | 1u << 18 | 1u << 19 |
                    1u << 25);
  _mm_storeu_ps(cpu.vacc, acc);
  cpu.q = q;
  Upper last = {0};
  fmac_flags4(&last, flags.last, flags.mask);
  unsigned mac = last.mac;
  unsigned status = (mac & 15 ? 1 : 0) | (mac & 240 ? 2 : 0) |
                    (mac & 3840 ? 4 : 0) | (mac & 61440 ? 8 : 0);
  unsigned sticky = (_mm_movemask_ps(_mm_castsi128_ps(flags.zero)) ? 1 : 0) |
                    (_mm_movemask_ps(_mm_castsi128_ps(flags.sign)) ? 2 : 0) |
                    (_mm_movemask_ps(_mm_castsi128_ps(flags.overflow)) ? 8 : 0);
  u->status = (entry_status & ~0x3fu) | status | q_flags | (sticky << 6);
  u->mac = mac;
  u->clip = u->clip_next = clip;
  u->n_flags = 0;
  u->flag_head = 0;
  u->q_ready = 0;
  u->cycle += 64;
  u->flag_cycle = u->cycle;
  return pairs;
#undef cpu
#undef NADD
#undef NSUB
#undef NMUL
#undef NMADD
#undef NMSUB
#undef FULL
#undef SET
#undef RAW
#undef SETRAW
#undef SETMR32
#undef LOAD
#undef STORE
#undef DIVIDE
}
static unsigned native_particles_2e48(Vu *u) {
    if ((u->status & 0xc0) == 0xc0) return native_particles_2e48_impl(u, 1);
    return native_particles_2e48_impl(u, 0);
}
