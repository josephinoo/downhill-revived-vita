/* func_0022B708 by hand, in place of the recompiled one (build_arm.py, finding 299): a cloud of particles moves on by
   some fields. The dead ones go and the others close up, in place. port/patches_fps.py's changes for the game's clock
   are in here too. */
#include "vec.h"
#include "fps.h"

#define I32(off) (*(int32_t *)(uintptr_t)(cloud + (off)))
#define S16(off) (*(int16_t *)(uintptr_t)(cloud + (off)))
#define F32(off) (*(float *)(uintptr_t)(cloud + (off)))
#define AT(p) ((uint32_t)(uintptr_t)(p))
#define PULL (*(const Vec4 *)(uintptr_t)0x827A4A0)     /* D_0027A4A0 */
#define SEED (*(uint64_t *)(uintptr_t)0x829DB60)       /* D_0029DB60 */

extern void func_00223628(uint32_t, uint32_t);
extern uint32_t func_0022A168(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
extern void func_0022B1F0(uint32_t, uint32_t, float, float, float);
extern void func_0022B548(uint32_t, uint32_t, uint32_t, float);
void rc_func_0022B258(void), rc_func_0023E288(void);

/* a + (b - a) * by, as the VU adds it: a + b * by - a * by */
PS2_INLINE Vec4 between(Vec4 a, Vec4 b, Vec4 by) { by = fin(by); return fin(fin(a) + fin(b) * by) - fin(a) * by; }

uint32_t func_0022B708(uint32_t cloud, uint32_t p1, uint32_t p2, uint32_t p3, uint32_t p4, uint32_t p5, uint32_t p6, uint32_t p7)
{
    ps2_recomp_enter_inline();
    const int32_t fields = (int32_t)p1;
    const float step = port_delta_clock() ? port_step() : (float)fields;
    float by[4] __attribute__((aligned(16))) = {0};
    if (I32(0x2770) & 0x400) {
        *(Vec4 *)by = xyz_mul(along(*(const Vec4 *)(uintptr_t)(cloud + 0x2780), PULL, F32(0x278C)), all(step));
        by[3] = 0;
    }
    const uint32_t kind = (uint32_t)I32(0x2810) & 0xFFFFFF8Fu;
    if (kind == 0x8003) {
        GPR(4) = S32(cloud); GPR(5) = S32(AT(by)); GPR(6) = S32(p1);
        rc_func_0023E288();
        return 0;
    }
    /* what a particle keeps of its speed and how far it goes: at first (from), at last (to) */
    float from[4] __attribute__((aligned(16))), to[4] __attribute__((aligned(16)));
    from[0] = from[1] = rc_ee_sub(1.0f, F32(0x2774));
    to[0] = to[1] = rc_ee_sub(1.0f, F32(0x2778));
    from[2] = F32(0x27BC); from[3] = F32(0x27D0);
    to[2] = ps2_ee_div(1.0f, (float)S16(0x27D8)); to[3] = F32(0x27D4);
    if (port_delta_clock()) {
        from[1] = port_particle_sum(from[1]); to[1] = port_particle_sum(to[1]);
        from[0] = port_decay(from[0]); to[0] = port_decay(to[0]);
        from[3] *= port_step(); to[3] *= port_step();
    } else if (fields > 1) {
        float a = from[0], b = to[0], c = from[3], d = to[3];
        for (int32_t left = fields - 1; left; left--) {
            a = rc_float_mul(a, a); b = rc_float_mul(b, b); c = rc_float_mul(c, c); d = rc_float_mul(d, d);
            from[1] = rc_ee_add(from[1], a); to[1] = rc_ee_add(to[1], b);
            from[3] = rc_ee_add(from[3], c); to[3] = rc_ee_add(to[3], d);
        }
        from[0] = a; to[0] = b;
    }
    if (kind == 0xB) { func_0022B1F0(cloud, AT(by), to[0], to[1], step); return 0; }
    if (kind == 0x8006) { func_0022B548(cloud, AT(by), 1, step); return 0; }
    if (kind == 4) { GPR(4) = S32(cloud); GPR(5) = S32(p1); rc_func_0022B258(); return 0; }
    if (kind == 0x800C) return 0;
    S16(0x285A) = 0;
    if (I32(0x2770) & 0x1000) return 0;
    if (S16(0x2724) >= 2) { S16(0x2724) = (int16_t)(S16(0x2724) - (port_delta_clock() ? port_whole_step() : 1)); return 0; }
    F32(0x2760) = rc_ee_add(F32(0x2760), rc_float_mul(F32(0x2764), step));
    if (I32(0x2720) & 0x2000) func_0022A168(cloud, p1, p2, p3, p4, p5, p6, p7);

    const int32_t count = I32(0x2850), oldest = S16(0x27DA);
    const int turning = !(F32(0x27D0) == 0.0f && F32(0x27D4) == 0.0f), chance = I32(0x27C0) >> 4 & 1, by_age = kind == 1, tagged = kind == 0x8002;
    const int falling = *(const uint16_t *)(uintptr_t)(cloud + 0x276C) == 3, tied = I32(0x2770) >> 13 & 1;
    const Vec4 fall = {F32(0x2804), 16.5333328f, F32(0x2688), F32(0x27B0)};
    by[3] = rc_float_mul(F32(0x2790), step);
    const Vec4 push = *(const Vec4 *)by, first = *(const Vec4 *)from, last = *(const Vec4 *)to;
    Vec4 tie = {0, 0, 0, 0};
    if (tied) {
        const float square = rc_float_mul(F32(0x27A4), F32(0x27A4)), most_of = rc_float_mul(F32(0x27A8), step);
        tie = (Vec4){ps2_ee_div(most_of, rc_float_mul(F32(0x27AC), square)), most_of, rc_float_mul(-F32(0x27A8), step), square};
    }
    Vec4 *const places = (Vec4 *)(uintptr_t)I32(0x2830), *const speeds = (Vec4 *)(uintptr_t)I32(0x2834);
    int16_t *const ages = (int16_t *)(uintptr_t)I32(0x2838);
    uint8_t *const links = (uint8_t *)(uintptr_t)(cloud + 0x2500);
    Vec4 low = {0, 0, 0, 0}, high = low;
    int32_t gone = 0;
    for (int32_t i = 0; i < count; i++) {
        __builtin_prefetch(&places[i + 4]); __builtin_prefetch(&speeds[i + 4]);
        Vec4 place = places[i], speed = speeds[i], life;
        const int32_t to_i = i - gone;
        int dead = 0;
        if (falling) {
            if (fall[2] < place[2]) {
                life = all(0);
                if (speed[3] < 2976.0f) speed[3] = (fin(speed) + fin(all(fall[1])))[3];
            } else life = fin(fin(all(fall[0])) * fin(all(fall[2]))) - fin(all(fall[0])) * fin(all(place[2]));
            life = most(life, all(speed[3]));
            const float left = life[0];
            if (left < 0.0f) ages[to_i] = 0;
            else if ((float)oldest < left) dead = 1;
            else ages[to_i] = (int16_t)ps2_float_to_int(left);
        } else if (ages[i] + fields >= oldest) dead = 1;
        else {
            const int16_t age = (int16_t)(ages[i] + fields);
            ages[to_i] = age;
            life = all((float)age);
            if (by_age) speed[3] = (fin(all(1)) * fin(life))[3];
        }
        if (dead) {
            const int32_t flags = I32(0x2720);
            I32(0x2850)--; gone++;
            if (flags & 0x20000000) I32(0x2720) = (flags & ~0x20000000) | 0x1000000;
            continue;
        }
        const int32_t age = ages[to_i];
        Vec4 rate = last;
        if (age < I32(0x277C)) rate = between(first, last, fin(life) * fin(all(first[2])));
        place = with_w(fin(fin(push) + fin(place)) + fin(speed) * fin(all(rate[1])), place);
        speed = xyz_mul(speed, all(rate[0]));
        if (tied) {
            const uint32_t both = links[i];
            for (int k = 0; k < 2; k++) {
                int32_t next = (int32_t)(k ? both >> 4 : both & 15) - 8;
                if (next < 0) next -= gone;
                if (!next || i + next >= count || i + next < 0) continue;
                const Vec4 way = fin(places[i + next]) - fin(place), sq = fin(fin(way) * fin(way));
                const Vec4 far_x = fin(fin(sq + __builtin_shufflevector(sq, sq, 1, 1, 1, 1)) + __builtin_shufflevector(sq, sq, 2, 2, 2, 2));
                const Vec4 rate_x = fin(all(tie[0]));
                Vec4 pull = fin(far_x * rate_x) - rate_x * fin(all(tie[3]));
                pull = most(least(pull, all(tie[1])), all(tie[2]));
                const float near = ps2_vu_rsqrt(1.0f, far_x[0]);
                speed = xyz_add(speed, fin(fin(way) * fin(all(pull[0]))) * fin(all(near)));
            }
            tie = xyz_mul(tie, all(fall[3]));
        }
        speed[2] = (fin(speed) + fin(all(push[3])))[2];
        if (turning) {
            if (age < S16(0x27D8)) {
                const Vec4 r = fin(fin(life) * fin(all(last[2])));
                place[3] = (fin(fin(fin(first) + fin(place)) + fin(last) * r) - fin(first) * r)[3];
            } else place[3] = (fin(place) + fin(last))[3];
        } else if (chance) {
            const uint64_t seed = SEED * 0x41C64E6Du + 0x3039;
            SEED = seed;
            const float some = rc_ee_sub(as_float(((uint32_t)(seed >> 9) & 0x7FFFFF) | 0x3F800000u), 1.0f);
            place[3] = (fin(all(1)) * fin(all(rc_ee_add(rc_float_mul(rc_ee_sub(F32(0x27CC), F32(0x27C8)), some), F32(0x27C8)))))[3];
        }
        if (to_i == 0) low = high = fin(place) + all(0);
        else { low = least(low, place); high = most(high, place); }
        links[to_i] = links[i];
        if (tagged) ((Int4 *)&place)[0][3] = (((Int4)place)[3] & ~7) | links[to_i];
        places[to_i] = place;
        speeds[to_i] = speed;
    }
    if (count > gone) { memcpy(&ps2.vf[30], &low, 16); memcpy(&ps2.vf[31], &high, 16); }
    func_00223628(cloud + 0x2610, cloud + 0x2620);
    return 0;
}
