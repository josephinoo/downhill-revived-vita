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

/* Up to the program's end: the caller ends it at 1CB0. */
static unsigned native_setup_1ae0(Vu *u)
{
    PASS_BEGIN(0);
#define ROW(to, a, by) do { \
        acc = NMUL(c[a], lane4(c[by], 0), 15); acc = NMADD(acc, c[(a) + 1], lane4(c[by], 1), 15); \
        acc = NMADD(acc, c[(a) + 2], lane4(c[by], 2), 15); NATIVE_FULL(to, NMADD(acc, c[(a) + 3], lane4(c[by], 3), 15)); } while (0)
    for (unsigned i = 0; i < 4; i++) {
        NATIVE_RAW(17 + i, LOAD(i)); NATIVE_RAW(9 + i, LOAD(9 + i)); NATIVE_RAW(25 + i, LOAD(13 + i));
    }
    ROW(1, 9, 17); ROW(2, 9, 18); ROW(3, 9, 19); ROW(4, 9, 20);                           /* 1B08-1B80 */
    for (unsigned i = 0; i < 4; i++) NATIVE_RAW(9 + i, LOAD(22 + i));
    ROW(13, 9, 17); ROW(14, 9, 18); ROW(15, 9, 19); ROW(16, 9, 20);                       /* 1B90-1C08 */
    for (unsigned i = 0; i < 4; i++) STORE(27 + i, v[13 + i], 15);
    ROW(13, 25, 17); ROW(14, 25, 18); ROW(15, 25, 19); ROW(16, 25, 20);                   /* 1C10-1C88 */
    for (unsigned i = 0; i < 4; i++) STORE(176 + i, v[13 + i], 15);
#undef ROW
    v[5] = LOAD(21); v[6] = LOAD(4); v[31] = LOAD(5); v[11] = LOAD(20); v[18] = LOAD(21); NATIVE_RAW(19, LOAD(4));
    for (unsigned i = 1; i < 5; i++) NATIVE_SET(i, NMUL(c[i], lane4(c[19], 2), 2), 2);    /* 1C90-1CA8 */
    v[13] = LOAD(996);
    cpu.i = 0.0078125f;
    vi[4] = 0x7FFF; vi[2] = vi[14] = 0x238;
    PASS_END(0x7Eu | 0xFFFu << 9 | 0xFu << 25 | 1u << 31);
    return 58;
}
#undef cpu
#undef NMUL
#undef NMADD
#undef LOAD
#undef STORE
#undef PASS_BEGIN
#undef PASS_END
