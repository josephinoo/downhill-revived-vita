/* The scene walk by hand (finding 299): func_0021B8A8 and what only it calls, func_0021CC44 (a mesh node's packet) and
   func_0021D194 (a see-through one's place in the far-to-near list), all three written in assembly for the PS2.
   build_arm.py compiles this in place of the recompiled func_0021B8A8, which kept every EE register as 64 bits and
   asked of each access whether it is a hardware register: here a node, a packet and the scratchpad never are.
   The same memory and VU0 registers as the original; its EE registers only where something else reads them. */
#include "recomp.h"
#include "walk_ahead.h"

#define I32(a, off) RC_GETR(M32, a, off)
#define U32(a, off) RC_GETR(MU32, a, off)
#define U8(a, off) RC_GETR(MU8, a, off)
#define S8(a, off) RC_GETR(M8, a, off)
#define S16(a, off) RC_GETR(M16, a, off)
#define F32(a, off) RC_GETR(MF32, a, off)
#define I64(a, off) RC_GETR(M64, a, off)
#define LQ(to, a, off) RC_LOADQR(to, a, off)
#define SQ(a, off, from) RC_STOREQR(a, off, &(from))
#define VF(n) ps2.vf[n]
#define PAD 0x70000000u
extern int host_vu0_run(uint32_t at, uint32_t addr, uint32_t version);
#define ENTER(at) do { if (__builtin_expect(host_vu0_run((uint32_t)(uintptr_t)&ps2, (at), (uint32_t)ps2_vu0_code_version), 0)) ps2_vcallms("vcallms " #at, (at)); } while (0)
#define MATRICES(i) (PAD + 0x400 + (i) * 64)        /* four sets of twenty: 400, 900, E00, 1300 */
#define LOW(x) ((x) & 0xFFFF)
#define ADDRESS 0x0FFFFFFFu

extern void func_00216F58(uint32_t, uint32_t, uint32_t, uint32_t), func_00217038(uint32_t, uint32_t, uint32_t, uint32_t);
extern void func_00217180(uint32_t, uint32_t), func_00217788(uint32_t, uint32_t, uint32_t), func_00217AA0(uint32_t, uint32_t, uint32_t);
extern void func_00217E10(uint32_t, uint32_t, uint32_t), func_002184D0(uint32_t, uint32_t, uint32_t);
extern void func_0021B668(uint32_t, uint32_t, uint32_t, uint32_t), func_0021D250(uint32_t, uint32_t, uint32_t, uint32_t);
extern void func_0021DE28(uint32_t, uint32_t), func_0022F040(uint32_t, uint32_t), func_0025A960(uint32_t);
void rc_func_002173C0(void);

typedef uint32_t Quad __attribute__((vector_size(16)));
PS2_INLINE void put_quad(uint32_t to, int32_t off, uint32_t x, uint32_t y, uint32_t z, uint32_t w)
{
    const Quad q = {x, y, z, w};
    RC_STOREQR(to, off, &q);
}
PS2_INLINE void copy_quad(uint32_t to, int32_t off, uint32_t from, int32_t at)
{
    Quad q;
    RC_LOADQR(q, from, at);
    RC_STOREQR(to, off, &q);
}
PS2_INLINE float as_float(uint32_t bits) { rc_fpr f; f.w = (int32_t)bits; return f.f; }
PS2_INLINE uint32_t as_bits(float x) { rc_fpr f; f.f = x; return (uint32_t)f.w; }

enum { UNPACK_1 = 0x6C010014, UNPACK_LIGHT = 0x6C0103F7, UNPACK_4 = 0x6C040000 };

/* Three quads at p: the VIF code of the two that follow, node n's texture offset and depth scale, its colour. 1: the colour is plain white. */
static uint32_t mesh_colour(uint32_t p, uint32_t n, uint32_t model, float fade)
{
    const uint32_t flags = U32(n, 4), textures = flags >> 16 & 7;
    uint32_t plain = 1;
    float alpha = F32(n, 0x4C);
    copy_quad(p, 0, PAD, 0x1E0);
    VF(11).f[0] = VF(11).f[1] = VF(11).f[2] = 1.0f;
    if (0 < fade) alpha = rc_float_mul(alpha, fade);
    put_quad(p, 0x10, 0, 0, U32(n, 0x2C), 0);
    put_quad(p, 0x20, 0x3F800000, 0x3F800000, 0x3F800000, as_bits(alpha));
    if ((int32_t)flags < 0) {
        const uint32_t moving = n + textures * 16 + 0x50;   /* the places of its numbers among the model's */
        U32(p, 0x1C) = U32(moving, 0x18);
        if (model) {
            const uint32_t values = U32(model, 4);
            const int32_t s = S16(moving, 0), t = S16(moving, 2), r = S16(moving, 4), g = S16(moving, 6), b = S16(moving, 8), a = S16(moving, 10);
            if (flags & 0x800) {
                if (s >= 0) { plain = 0; U32(p, 0x10) = U32(values + s * 4, 0); }
                if (t >= 0) { plain = 0; U32(p, 0x14) = U32(values + t * 4, 0); }
            }
            if (b >= 0) { plain = 0; U32(p, 0x28) = U32(values + b * 4, 0); }
            if (a >= 0) { plain = 0; alpha = rc_float_mul(alpha, F32(values + a * 4, 0)); F32(p, 0x2C) = alpha; }
            if (g >= 0) { plain = 0; U32(p, 0x24) = U32(values + g * 4, 0); }
            if (r >= 0) { plain = 0; U32(p, 0x20) = U32(values + r * 4, 0); }
        }
    }
    const uint32_t rider = U32(PAD, 0x38);
    if (rider) { alpha = rc_float_mul(alpha, F32(rider, 0xB8)); F32(p, 0x2C) = alpha; }
    if (U32(PAD, 0x84)) {
        LQ(VF(11), PAD, 0x160); LQ(VF(12), p, 0x20);
        PS2X(ps2x_e4aec8ba02c11ad4, "vmul.xyz $vf13, $vf11, $vf12");
        plain = 0;
        SQ(p, 0x20, VF(13));
    }
    if (as_bits(alpha) != 0x3F800000) plain = 0;
    return plain;
}

/* Eight quads at p: node n's light. Behind a VIF code each: the lamps' directions in its space (three), the colour round it, the highlight's strength. */
static void mesh_light(uint32_t p, uint32_t n, uint32_t matrix)
{
    const uint32_t flags = U32(n, 4), lamp = U32(PAD, 0x38), rows = MATRICES(LOW(matrix)) + 0xF00;
    copy_quad(p, 0, PAD, 0x190);
    copy_quad(p, 0x10, rows, 0); copy_quad(p, 0x20, rows, 0x10); copy_quad(p, 0x30, rows, 0x20);
    p += 0x40;
    put_quad(p, 0, 0, 0, 0, UNPACK_LIGHT);
    if (lamp && U32(PAD, 0x8C)) {
        copy_quad(p, 0x10, lamp, 0x20);
        FPRW(3) = I32(lamp, 0x2C);
    } else put_quad(p, 0x10, 0, 0, 0, 0x3F800000);   /* and the scale is what $f3 was left with */
    p += 0x20;
    uint32_t scale = 0x3F800000;
    if (flags & 0x2000) {
        scale = U32(n + (flags >> 16 & 7) * 16, 0x60);
        if (U32(PAD, 0x2A8)) scale = U32(PAD, 0x2A8);
    }
    const uint32_t by = as_bits(rc_float_mul(as_float(scale), FPR(3)));
    put_quad(p, 0, 0, 0, 0, UNPACK_1);
    put_quad(p, 0x10, by, by, by, 0);
}

/* func_0021CC44: the packet of node n into list's buffer; what 0x94 of the scratchpad holds. */
static uint32_t mesh_packet(uint32_t list, int fresh, uint32_t n, uint32_t matrix, uint32_t extra, int near_kind, float fade)
{
    const uint32_t head = U32(list, 8), flags = U32(n, 4), turned = flags & 0x2000, textures = flags >> 16 & 7;
    const int32_t code = S16(n, 0x3C);
    uint32_t p = head + 16;
    I64(PAD, 0x80) = (uint64_t)(int64_t)(int32_t)head;
    U32(head, 12) = 0;
    if (turned || fresh) {
        SQ(p, 0, VF(1)); SQ(p, 0x10, VF(2)); SQ(p, 0x20, VF(3)); SQ(p, 0x30, VF(6));
        p += 0x40;
        U32(head, 12) = UNPACK_4;
        if (flags & 0x2100) {
            mesh_light(p, n, matrix);
            p += 0x80;
        }
    }
    const uint32_t model = U32(PAD, 0xB8);
    const int32_t which = (int8_t)code;
    const uint32_t mesh = which < 0 ? (uint32_t)(code >> 8 << 4) + n : U32(U32(model, 0x18) + which * 4, 0);
    U32(head, 8) = 0x10000000;
    U32(head, 4) = mesh & ADDRESS;
    if (!turned) {
        put_quad(p, 0, 0, 0, 0, UNPACK_1); put_quad(p, 0x10, 0, 0, 0, 0);
        p += 0x20;
    }
    if (textures) {
        copy_quad(p, 0, PAD, 0x100);
        U8(p, 14) = flags >> 19 & 15;
        p += 0x10;
        U32(PAD, 0x94) = p;
        for (unsigned k = 0; k < textures; k++, p += 0x30) {
            const uint32_t from = n + 0x50 + k * 16;
            put_quad(p, 0, U32(from, 0), U32(from, 4), 6, 0);
            put_quad(p, 0x10, U32(from, 8), U32(from, 12), 0x14, 0);
            copy_quad(p, 0x20, PAD + k * 16, 0x2C0);
        }
    }
    const uint32_t plain = mesh_colour(p, n, model, fade);
    p += 0x30;
    if (extra) for (int32_t left = RC_GETR(MU16, extra, 12); left >= 0; left--, extra += 16, p += 16) copy_quad(p, 0, extra, 0);
    const uint32_t special = flags & 0xE;
    if (special) {
        U32(PAD, 0x320) = list; U32(list, 8) = p; U32(PAD, 0x328) = flags; U32(PAD, 0x330) = UNPACK_1;
        I64(PAD, 0x340) = GPR(31); U32(PAD, 0x338) = plain;
        func_0022F040(list, n);
        p = U32(list, 8);
    } else {
        copy_quad(p, 0, PAD, 0x1A0); copy_quad(p, 0x10, PAD, 0x1B0); copy_quad(p, 0x20, PAD, 0x1C0);
        p += 0x30;
        U32(PAD, 0x16C) = 0;
    }
    U32(head, 0) = 0x50000000 | (p - head) >> 4;
    /* the VU1 program that draws it: by its kind, whether it is all in view, near, and of one colour */
    const int near = rc_ee_add(F32(n, 0x1C), VF(30).f[0]) < F32(PAD, 0x1D0), inside = near_kind & 1;
    const int fast = plain && near && inside;
    unsigned program;
    if (special) program = fast ? 0x14C : 0x148;
    else if (flags & 0x1000) program = 0x138;
    else if (flags & 0x100) program = fast ? 0x144 : 0x140;
    else if (turned) program = 0x13C;
    else if (!(flags & 0x60)) program = fast ? 0x130 : (inside ? 0x128 : 0x120) + (plain && near ? 4 : 0);
    else if ((flags & 0x60) == 0x20) program = fast ? 0x154 : 0x150;
    else program = fast ? 0x15C : 0x158;
    put_quad(p, 0, U32(PAD + program, 0), 0, 0, 0);
    put_quad(p, 0x10, 0x70000000, 0, 0, 0);
    U32(list, 8) = p + 0x10;
    return U32(PAD, 0x94);
}

/* A node of the scenery drawn without the PS2's drawing hardware (finding 299, "Direct nodes"): no VIF packet, no VU1 program. What
   draw_node.inc needs goes into the queue as it is, at the place where its packet would have been. For the packets around it the node is one
   that was not in view, which the game's code allows at any place. 0: it has to go as a packet. */
extern void host_service_graphics_feed(int unit, uint32_t at, uint32_t words);
/* The list of packets to VIF1, and the other one of the two for what comes next. */
static void list_send(void)
{
    U32(PAD, 0x2BC) = PAD;   /* the original goes on without a new transfer while one runs (BC0F): recompiled, none ever does */
    func_0025A960(0);
    U32(PAD, 0x6C) = 0;
    const uint32_t second = U32(PAD, 0x30C), a = U32(PAD, 0x300), b = U32(PAD, 0x304);
    RC_STORE(32, 0x10009000u, 0x20, 0);
    U32(PAD, 0x308) = second ? a : b;
    U32(PAD, 0x30C) = !second;
    RC_STORE(32, 0x1000E000u, 0x10, 2);
    RC_STORE(32, 0x1000E000u, 0x20, 2);
    RC_STORE(32, 0x10009000u, 0x30, (second ? b : a) & ADDRESS);
    RC_STORE(32, 0x10009000u, 0, 0x145);
}
/* No words: only counted, for the log (draw_node.inc has the names). */
#define AS_PACKET(why) (host_service_graphics_feed(4, (why), 0), 0)
/* sorted: a see-through one. Its record waits in the list behind a CALL tag marked NODE_TAG, by which graphics_feed knows it when the chain
   gets to it (the walk over the list for the textures, func_0021B500, takes it for a packet's). What it calls is a RET behind the record. */
#define NODE_TAG 0x45444F4Eu   /* no VIF code */
static int mesh_direct(uint32_t list, uint32_t n, uint32_t matrix, int near_kind, uint32_t extra, uint32_t model, float fade, uint32_t sorted)
{
    const uint32_t flags = U32(n, 4), textures = flags >> 16 & 7;
    const int lit = (flags & 0x2100) && !(flags & 0x1000);
    static int on = -1;
    if (on < 0) { const char *v = getenv("DHD_VITA_DIRECT"); on = !v || atoi(v); }
    if (!on) return 0;   /* before the list is touched: the state traces' reference */
    if (flags & 0xE) return AS_PACKET(1);
    /* extra: a FLUSH, a DIRECT and its quads, which are GS registers (blend, tests) for this node and those after it */
    const uint32_t registers = extra ? U32(extra, 12) & 0xFFFF : 0;
    if (extra && (U32(extra, 0) | U32(extra, 4) | (U32(extra, 8) ^ 0x11000000) | (U32(extra, 12) >> 24 & 0x7F) >> 1 ^ 0x28 || !registers || registers > 15)) return AS_PACKET(5);
    if (textures > 4 || (flags >> 19 & 15) != textures * 3) return AS_PACKET(6);
    const int32_t code = S16(n, 0x3C), which = (int8_t)code;
    const uint32_t mesh = (which < 0 ? (uint32_t)(code >> 8 << 4) + n : U32(U32(model, 0x18) + which * 4, 0)) & ADDRESS, tag = U32(mesh, 0);
    /* one transfer; or a rider's: for each part of the model a REF to its bones and one to the part */
    const uint32_t boned = (tag >> 28 & 7) != 6;
    uint32_t parts = 1;
    if (boned) {
        for (parts = 0; U32(mesh + parts * 32, 0) >> 28 == 3 && U32(mesh + parts * 32, 16) >> 28 == 3; parts++) {
            const uint32_t bones = U32(mesh + parts * 32, 4), quads = U32(mesh + parts * 32, 0) & 0xFFFF;
            if (parts == 8 || quads < 5 || quads > 0x81 || (quads & 3) != 1 ||
                (U32(bones, 0) | U32(bones, 4) | (U32(bones, 8) ^ 0x15000006) | (U32(bones, 12) ^ ((quads - 1) << 16 | 0x6C000358u)))) return AS_PACKET(8);
        }
        if (!parts || U32(mesh + parts * 32, 0) != 0x60000000) return AS_PACKET(8);
    }
    if (!sorted && (U32(list, 8) ^ (U32(PAD, 0x30C) ? U32(PAD, 0x304) : U32(PAD, 0x300))) & ADDRESS) {   /* a texture's upload waits in the list: it goes first */
        put_quad(U32(list, 8), 0, 0x70000000, 0, 0, 0);
        U32(list, 8) += 0x10;
        list_send();
    }
    uint32_t p = U32(list, 8) + (sorted ? 16 : 0), made = 0;
    if (!sorted) {   /* made where the VU thread reads it: the most that one takes, the eight parts of a rider with their bones */
        U32(p, 0) = 8 * (0x2C0 + 0x800);
        host_service_graphics_feed(4, p, 1);
        made = U32(p, 0);
        if (made) p = made;
    }
    U32(p, 0) = 0;
    U32(p, 4) = mesh + 8; U32(p, 8) = 2 + (tag & 0xFFFF) * 4;
    copy_quad(p, 0x10, PAD, 0x1C0);
    SQ(p, 0x20, VF(1)); SQ(p, 0x30, VF(2)); SQ(p, 0x40, VF(3)); SQ(p, 0x50, VF(6));
    const uint32_t plain = mesh_colour(p + 0x60, n, model, fade);
    const int near = rc_ee_add(F32(n, 0x1C), VF(30).f[0]) < F32(PAD, 0x1D0), inside = near_kind & 1;
    /* mesh_programs' order: 0170 (back faces left out), 1708, 08B0 (all in view), 0798 (and of one colour), 18B0; the lit 1110, 13A0; the highlight's 1510; 12 and 15 the trees' 28E0, 2748; the sprites' 2CE0, 2BC0 */
    U32(p, 12) = (flags & 0x1000 ? 0 : flags & 0x100 ? (plain && near && inside ? 6 : 5) : flags & 0x2000 ? 7 : (flags & 0x60) == 0x20 ? (plain && near && inside ? 15 : 12) : flags & 0x60 ? (plain && near && inside ? 14 : 13) : plain && near ? (inside ? 3 : 4) : inside ? 2 : 1) | textures << 8 | registers << 16;
    uint32_t to = p + 0x90;
    if (boned) U32(p, 12) |= (U32(mesh, 0) & 0xFFFF) >> 2 << 24;
    for (uint32_t k = parts; k--;) {   /* only asks; the first last, whose answer stays */
        if (boned) { U32(p, 4) = U32(mesh + k * 32, 20); U32(p, 8) = (U32(mesh + k * 32, 16) & 0xFFFF) * 4; }
        U32(p, 0) = 0;
        host_service_graphics_feed(4, p, 4);
        if (!U32(p, 0)) return 0;
    }
    if (sorted && textures) U32(PAD, 0x94) = to;
    for (unsigned k = 0; k < textures; k++, to += 0x30) {
        const uint32_t from = n + 0x50 + k * 16;
        put_quad(to, 0, U32(from, 0), U32(from, 4), 6, 0);
        put_quad(to, 0x10, U32(from, 8), U32(from, 12), 0x14, 0);
        copy_quad(to, 0x20, PAD + k * 16, 0x2C0);
    }
    for (unsigned q = 0; q < registers; q++, to += 0x10) copy_quad(to, 0, extra + 0x10 + q * 16, 0);
    if (lit) {
        mesh_light(to, n, matrix);
        if (!(flags & 0x2000)) put_quad(to, 0x70, 0, 0, 0, 0);   /* as mesh_packet's last word on it */
        to += 0x80;
    }
    const uint32_t same = to - p;
    for (uint32_t k = 0; k < parts && boned; k++) {   /* the parts one behind the other, each with all of it */
        const uint32_t bones = U32(mesh + k * 32, 4), quads = (U32(mesh + k * 32, 0) & 0xFFFF) - 1;
        if (k) {
            for (uint32_t q = 0; q < same; q += 16) copy_quad(to, q, p, q);
            U32(to, 4) = U32(mesh + k * 32, 20); U32(to, 8) = (U32(mesh + k * 32, 16) & 0xFFFF) * 4;
            U32(to, 12) = (U32(p, 12) & 0xFFFFFF) | quads >> 2 << 24;
            to += same;
        }
        for (uint32_t q = 0; q < quads; q++, to += 16) copy_quad(to, 0, bones + 16 + q * 16, 0);
    }
    if (sorted) {
        put_quad(to, 0, 0x60000000, 0, 0, 0);
        to += 0x10;
        put_quad(p, -16, 0x50000000 | (to - p) >> 4, (to - 16) & ADDRESS, NODE_TAG, 0);
        U32(list, 8) = to;
        return 1;
    }
    if (made) host_service_graphics_feed(4, (to - p) / 4, 2);
    else host_service_graphics_feed(4, p, (to - p) / 4);
    return 1;
}

/* func_0021D194: the packet at `packet` into the list of its depth. */
static void sort_packet(uint32_t list, uint32_t packet)
{
    const uint32_t end = U32(list, 8);
    float depth = VF(30).f[0];
    int32_t slot = 1;
    if (8.0f < depth) {
        if (1024.0f < depth) depth = 1016.0f;
        slot = ps2_float_to_int(rc_float_mul(0.125f, depth)) + 1;
    }
    FPR(3) = depth;
    const uint32_t first = U32(list, 16) + slot * 16;
    put_quad(end, 0, 0x20000000, U32(first, 4) & ADDRESS, 0, 0);
    U32(first, 4) = packet & ADDRESS;
    U32(list, 8) = end + 16;
}

/* What waits while a node's children are drawn, 48 bytes a level from 0x70001800: the camera from it (vf4), the next
   child's place, its matrix, children left, extra words, fade, model, skeleton. */
#define PUSH(children, left_, model_, fade_) do { frame += 0x30; depth++; SQ(frame, 0, VF(4)); U32(frame, 12) = (children); \
    U32(frame, 16) = matrix; I32(frame, 20) = (left_); U32(frame, 24) = extra; F32(frame, 28) = (fade_); \
    U32(frame, 32) = (model_); U32(frame, 36) = bones; } while (0)

PS2_INLINE void load_matrices(uint32_t m)
{
    LQ(VF(9), m, 0); LQ(VF(10), m, 0x10); LQ(VF(11), m, 0x20);
    LQ(VF(13), m, 0x500); LQ(VF(14), m, 0x510); LQ(VF(15), m, 0x520);
    LQ(VF(17), m, 0xA00); LQ(VF(18), m, 0xA10); LQ(VF(19), m, 0xA20);
    LQ(VF(12), m, 0xF00); LQ(VF(16), m, 0xF10); LQ(VF(20), m, 0xF20);
}
PS2_INLINE void store_matrices(uint32_t m)
{
    SQ(m, 0, VF(21)); SQ(m, 0x10, VF(22)); SQ(m, 0x20, VF(23)); SQ(m, 0x30, VF(0));
    SQ(m, 0x500, VF(25)); SQ(m, 0x510, VF(26)); SQ(m, 0x520, VF(27)); SQ(m, 0x530, VF(0));
    SQ(m, 0xA00, VF(9)); SQ(m, 0xA10, VF(10)); SQ(m, 0xA20, VF(11)); SQ(m, 0xA30, VF(0));
    SQ(m, 0xF00, VF(28)); SQ(m, 0xF10, VF(29)); SQ(m, 0xF20, VF(30)); SQ(m, 0xF30, VF(0));
}

/* A mesh node (kind 0): seen or not, its texture's detail, its packet. */
static void mesh_node(uint32_t n, uint32_t frame, uint32_t depth, uint32_t matrix, uint32_t extra, uint32_t model, float fade)
{
    const uint32_t flags = U32(n, 4), m = PAD + LOW(matrix) * 64;
    LQ(VF(5), n, 16);
    if (U32(PAD, 0x200)) return;
    LQ(VF(15), m, 0x900); LQ(VF(16), m, 0x910); LQ(VF(19), m, 0x920);
    LQ(VF(7), m, 0xE00); LQ(VF(8), m, 0xE10); LQ(VF(9), m, 0xE20);
    if (flags & 0x400) VF(10) = (ps2_q128){.w = {0x497423F0}};
    else LQ(VF(10), PAD, 0x2DA0);
    ENTER(0x0);
    I64(PAD, 0xA8) = S32(frame); I64(PAD, 0xB8) = S32(model); I64(PAD, 0x268) = GPR(28); I64(PAD, 0xB0) = depth;
    uint32_t sorted = 0, list = PAD + 0x300;
    if (flags & 0xC000 && (flags & 0x8000 || 0 < fade)) { sorted = U32(PAD, 0x298); list = PAD + 0x290; }
    const uint32_t view = U32(PAD, 0x58), rider = U32(PAD, 0x38), other = U32(PAD, 0x88), last_extra = U32(PAD, 0x2B0);
    const uint32_t seen = rider ? U8(rider, 5) | 1u << (view & 31) : 0, triangles = U32(PAD, 0x2B8) + (S16(n, 0x3E) & 0x1FFF);
    int near_kind = 2;
    if (!(flags & 1)) {
        if (ps2.vi[2]) return;
        if (!ps2.vi[5]) near_kind = 1;
        else if (U32(PAD, 0x2AC) && !(flags & 0x60)) {
            LQ(VF(11), n, 0x20); LQ(VF(12), n, 0x30); LQ(VF(13), n, 0x40);
            ENTER(0x2E0);
            if (ps2.vi[2]) return;
            if (!ps2.vi[5]) near_kind = 1;
        }
    }
    LQ(VF(1), m, 0x400); LQ(VF(2), m, 0x410); LQ(VF(3), m, 0x420);
    if (rider && !other) {
        LQ(VF(8), PAD, 0x3A0);
        if (U8(rider, 7) & 1) {
            LQ(VF(7), rider, 0x30);
            PS2X(ps2x_0095a63df621405b, "vmulx.xyz $vf4, $vf4, $vf8x");
            PS2X(ps2x_a97824a442b53c28, "vmulx.xyz $vf1, $vf1, $vf7x");
            PS2X(ps2x_3853b19fdac90b14, "vmulx.xyz $vf2, $vf2, $vf7x");
            PS2X(ps2x_4d1076cfb096d58f, "vmulx.xyz $vf3, $vf3, $vf7x");
        }
    }
    ENTER(0x808);
    U32(PAD, 0x2B8) = triangles;
    if (!sorted) {
        if (last_extra == extra) extra = 0;   /* sent already */
        else U32(PAD, 0x2B0) = extra;
    }
    if (rider) U8(rider, 5) = seen;
    U32(PAD, 0xC0) = list;
    if (other) { AS_PACKET(10); func_0021DE28(n, model); return; }
    const uint32_t textures = flags >> 16 & 7;
    if (!rider && !(flags & 0x260)) func_0021D250(n, model, view, 0);
    if (!sorted) {
        for (unsigned k = 0; k < textures && k < 4; k++) func_0021B668(RC_GETR(MU16, n + k * 2, 8), n + 0x50 + k * 16, list, PAD + 0x2C0 + k * 16);
        if (mesh_direct(list, n, matrix, near_kind, extra, model, fade, 0)) {
            U32(PAD, 0x2BC) = PAD; U32(PAD, 0x6C) = 0;
            U32(PAD, 0x2B4)++;
            return;
        }
        const uint32_t place = matrix >> 16;
        const int fresh = U32(PAD, 0x4C) != place;
        if (fresh) U32(PAD, 0x4C) = place;
        U32(PAD, 0x6C)++;
        mesh_packet(list, fresh, n, matrix, extra, near_kind, fade);
        list_send();
    } else {
        uint32_t p = U32(list, 8);
        for (unsigned k = 0; k < textures; k++) {   /* room for its textures' registers, filled when they are known */
            const uint32_t texture = LOW((uint32_t)(I64(n, 8) >> (k * 16))) * 16 + 0x8621310u;
            for (unsigned levels = (U32(texture, 4) >> 25 & 7) + 1; levels; levels--, p += 0x30)
                for (unsigned q = 0; q < 0x30; q += 16) put_quad(p, q, 0x10000000, 0, 0, 0);
            if (!k) { U32(U32(list, 8), 8) = n; U32(PAD, 0x2DB0) = U32(list, 8); }
        }
        U32(PAD, 0x31C) = sorted;
        U32(list, 8) = p;
        const uint32_t registers = mesh_direct(list, n, matrix, near_kind, extra, model, fade, 1) ? U32(PAD, 0x94)
                                   : mesh_packet(list, 1, n, matrix, extra, near_kind, fade);
        U32(PAD, 0x68)++;
        if (U8(n, 6) & 7) U32(U32(PAD, 0x2DB0), 12) = registers;
        sort_packet(list, U32(PAD, 0x31C));
    }
    U32(PAD, 0x2B4)++;
}

/* A bone's node (kind 0x11): its matrix, worked out when its numbers have changed. 0: nothing below it is drawn. */
static int bone_node(uint32_t n, uint32_t model, uint32_t *bones)
{
    const uint32_t values = U32(model, 4), changed = U32(model, 8);
    const int32_t shown = S16(n, 0x10);
    if (shown >= 0 && U8(changed + (shown >> 3), 0) >> (shown & 7) & 1) U32(n, 12) = U32(values + shown * 4, 0);
    if (!U32(n, 12)) return 0;
    const uint32_t kept = U32(model, 12) + (U32(n, 0xC4) << 6);
    const int32_t first = S16(n, 0x1E);
    const uint32_t bits = first < 0 ? 0 : (U32(n, 0xC0) >> 8 & 0xFF);   /* (its sign makes no difference below bit 8) */
    uint32_t moved = 0;
    if (first >= 0) {
        const uint32_t at = changed + (first >> 3);
        moved = (uint32_t)(U8(at, 0) | U8(at, 1) << 8) >> (first & 7) & (uint32_t)(int32_t)(int8_t)bits;
    }
    if (moved) {
        const int32_t x = S16(n, 0x12), y = S16(n, 0x14), z = S16(n, 0x16), u = S16(n, 0x18), v = S16(n, 0x1A), w = S16(n, 0x1C);
        if (x >= 0) U32(n, 0x20) = U32(values + x * 4, 0) ^ 0x80000000u;
        if (z >= 0) U32(n, 0x28) = U32(values + z * 4, 0) ^ 0x80000000u;
        if (y >= 0) U32(n, 0x24) = U32(values + y * 4, 0) ^ 0x80000000u;
        LQ(VF(14), n, 0x20);
        ENTER(0x8D0);
        if (u >= 0) U32(n, 0x30) = U32(values + u * 4, 0);
        if (v >= 0) U32(n, 0x34) = U32(values + v * 4, 0);
        const uint32_t around = U8(n, 0xC2);
        if (w >= 0) U32(n, 0x38) = U32(values + w * 4, 0);
        if (around & 1) {
            LQ(VF(28), n, 0x40); LQ(VF(29), n, 0x50); LQ(VF(30), n, 0x60); LQ(VF(31), n, 0x70);
            ENTER(0xB40);
        }
        if (around & 2) {
            LQ(VF(14), n, 0x80); LQ(VF(15), n, 0x90); LQ(VF(16), n, 0xA0); LQ(VF(17), n, 0xB0);
            ENTER(0xBD0);
        }
        LQ(VF(27), n, 0x30);
        PS2X(ps2x_6f1b43773afe3a53, "vadd.xyz $vf5, $vf5, $vf27");
        SQ(kept, 0, VF(1)); SQ(kept, 0x10, VF(2)); SQ(kept, 0x20, VF(3)); SQ(kept, 0x30, VF(5));
    } else {
        LQ(VF(1), kept, 0); LQ(VF(2), kept, 0x10); LQ(VF(3), kept, 0x20); LQ(VF(5), kept, 0x30);
    }
    const int32_t bone = (int16_t)*bones, parent = (int32_t)*bones >> 16;
    if (bone >= 0) {   /* a skeleton's: its place in the model's space, and the skin's matrix */
        const uint32_t from = PAD + 0x1D00 + parent * 64, to = from + 64;
        LQ(VF(14), from, 0); LQ(VF(15), from, 0x10); LQ(VF(16), from, 0x20); LQ(VF(17), from, 0x30);
        ENTER(0xC50);
        const uint32_t skin = U32(PAD + bone * 4, 0x350);
        const int32_t slot = S16(skin, 8);
        *bones = LOW((uint32_t)(bone - 1)) | (uint32_t)(parent + 1) << 16;
        if (slot >= 0) {
            LQ(VF(20), skin, 0x10); LQ(VF(21), skin, 0x20); LQ(VF(22), skin, 0x30); LQ(VF(23), skin, 0x40);
            ENTER(0xCD0);
            const uint32_t out = U32(U32(model, 0x14) + slot * 4, 0);
            SQ(to, 0, VF(28)); SQ(to, 0x10, VF(29)); SQ(to, 0x20, VF(30)); SQ(to, 0x30, VF(31));
            SQ(out, 0, VF(20)); SQ(out, 0x10, VF(21)); SQ(out, 0x20, VF(22)); SQ(out, 0x30, VF(23));
        } else {
            SQ(to, 0, VF(28)); SQ(to, 0x10, VF(29)); SQ(to, 0x20, VF(30)); SQ(to, 0x30, VF(31));
        }
    }
    if (first >= 0) {   /* seen: its numbers are as they were */
        const uint32_t at = changed + (first >> 3), left = (U8(at, 0) | U8(at, 1) << 8) & ~((uint32_t)(int32_t)(int8_t)bits << (first & 7));
        U8(at, 0) = left; U8(at, 1) = left >> 8;
    }
    return 1;
}

/* A turned node (kind 4): camera and matrices below it, one level on. */
static void turn_node(uint32_t n, uint32_t level)
{
    const uint32_t m = MATRICES(level);
    LQ(VF(5), n, 0x40); LQ(VF(1), n, 0x10); LQ(VF(2), n, 0x20); LQ(VF(3), n, 0x30);
    load_matrices(m);
    ENTER(0x5E8);
    store_matrices(m + 64);
}

static void walk(uint32_t n, uint32_t matrix, uint32_t extra, float fade);
/* The scenery by what walk_ahead.inc finds in view, in the walk's order. 0: that does not run. */
static int walk_found(uint32_t root)
{
    static WalkNode found[WALK_NODES];
    const uint32_t at = (uint32_t)(uintptr_t)found;
    found->node = root;
    if (host_vu0_run(at, WALK_START, 0) != 1) return 0;
    for (uint32_t taken = 0, there = 0;; taken++) {
        if (taken == there || taken % 64 == 0) there = (uint32_t)host_vu0_run(at, WALK_MORE, taken);
        const WalkNode *const r = &found[taken % WALK_NODES];
        const uint32_t kind = r->kind & 0xFF;
        if (r->kind & WALK_SCALE) FPRW(3) = I32(PAD, 0x1DC);
        LQ(VF(4), (uint32_t)(uintptr_t)r, 0);
        if (kind == WALK_END) return 1;
        if (kind == WALK_MESH) mesh_node(r->node, PAD + 0x1800, 0, r->matrix, r->extra, 0, r->fade);
        else if (kind == WALK_TURN) turn_node(r->node, LOW(r->matrix));
        else {
            U32(PAD, 0x50) = r->counted;
            walk(r->node, r->matrix, r->extra, r->fade);
        }
    }
}

void rc_func_0021B8A8(void)
{
    const uint32_t root = UW(4), camera = UW(5), view = UW(6);
    LQ(VF(4), camera, 0);
    const uint32_t n = U32(root, 0);
    if (view) U32(PAD, 0x2BC) = view;
    /* the caller's registers, where the original keeps them: a node's functions may look */
    I32(PAD, 0x3B0) = FPRW(20); I32(PAD, 0x3B8) = FPRW(21); I32(PAD, 0x3C0) = FPRW(22);
    I64(PAD, 0x220) = GPR(16); I64(PAD, 0x228) = GPR(17); I64(PAD, 0x230) = GPR(18); I64(PAD, 0x238) = GPR(19);
    I64(PAD, 0x240) = GPR(20); I64(PAD, 0x248) = GPR(21); I64(PAD, 0x250) = GPR(22); I64(PAD, 0x258) = GPR(23);
    U32(PAD, 0x210) = UW(31);
    U32(PAD, 0x58) = view; U32(PAD, 0x4C) = 0x09990000; U32(PAD, 0x50) = 0;
    U32(PAD, 0x1D4) = U32(0x829DA90u, 0); U32(PAD, 0x200) = U32(0x829DA98u, 0); U32(PAD, 0x204) = U32(0x829DA9Cu, 0);
    U32(PAD, 0x20C) = U32(0x829DAA4u, 0); U32(PAD, 0x1DC) = U32(0x829DAA8u, 0); U32(PAD, 0x2A8) = U32(0x829DA8Cu, 0);
    if (!U32(PAD, 0x38) && !U32(PAD, 0x88) && !U32(PAD, 0x200) && walk_found(n)) return;
    walk(n, 0, U32(PAD, 0xE0), 0);
}

static void walk(uint32_t n, uint32_t matrix, uint32_t extra, float fade)
{
    uint32_t frame = PAD + 0x1800, depth = 0, model = 0, bones = ~0u;
    for (;;) {
        const uint32_t kind = U32(n, 0) & 0x3F, high = U32(n, 4), third = U32(n, 8);
        switch (kind) {
        case 0:
            mesh_node(n, frame, depth, matrix, extra, model, fade);
            break;
        case 1: {   /* children inside a sphere */
            __builtin_prefetch((const void *)(uintptr_t)U32(n, 32));
            const uint32_t m = MATRICES(LOW(matrix)) + 0x500, asks = third >> 16;
            const int32_t left = (int32_t)LOW(third) - 1;
            LQ(VF(5), n, 16);
            LQ(VF(15), m, 0); LQ(VF(16), m, 0x10); LQ(VF(19), m, 0x20); LQ(VF(7), m, 0x500);
            if (left < 0) break;
            LQ(VF(8), m, 0x510);
            if (asks & 0x80) VF(10) = (ps2_q128){.w = {0x497423F0}};
            else LQ(VF(10), PAD, 0x2DA0);
            if (!(asks & 1)) break;
            LQ(VF(9), m, 0x520);
            ENTER(0x0);
            if (!(asks & 4) && U32(PAD, 0x204) && ps2.vi[2]) break;
            if (high) extra = high;
            const uint32_t children = n + 0x24;
            n = U32(n, 0x20);
            if (left > 0) PUSH(children, left, model, fade);
            continue;
        }
        case 2: {   /* one of several by distance, fading into the next */
            LQ(VF(1), n, 16);
            ENTER(0x7B8);
            int32_t k = (int32_t)high - 1;
            if (k < 0) break;
            const uint32_t forced = U32(PAD, 0x20C), scale = U32(PAD, 0x1DC);
            float distance = rc_float_mul(forced ? as_float(forced) : VF(6).f[0], as_float(scale));
            FPRW(3) = (int32_t)scale;
            uint32_t at = n + 0x20 + ((uint32_t)k << 4);
            while (k >= 0 && !(distance < F32(at, 4))) { at -= 16; k--; }
            if (k < 0) break;
            if (third) extra = third;
            const float from = F32(at, 0), to = F32(at, 4);
            n = U32(at, 8);
            if (from <= 0 || distance <= from) continue;
            fade = rc_ee_sub(1.0f, ps2_ee_div(rc_ee_sub(distance, from), rc_ee_sub(to, from)));
            if (k < 1) continue;
            n = U32(at - 8, 0);
            float under;
            if (fade <= 0.5f) { under = rc_ee_add(fade, fade); fade = 1.0f; }
            else { fade = rc_ee_sub(1.0f, fade); under = 1.0f; fade = rc_ee_add(fade, fade); }
            PUSH(at + 8, 1, model, under);
            continue;
        }
        case 0x11: {
            __builtin_prefetch((const void *)(uintptr_t)U32(n, 0xCC));
            if (!model || !bone_node(n, model, &bones)) break;
            const int32_t left = (int32_t)high - 1;
            if (!high) break;
            const uint32_t m = MATRICES(LOW(matrix)), count = U32(PAD, 0x50) + 1;
            load_matrices(m);
            ENTER(0x5E8);
            if (third) extra = third;
            U32(PAD, 0x50) = count;
            matrix = count << 16 | (LOW(matrix) + 1);
            const uint32_t children = n + 0xD0;
            n = U32(n, 0xCC);
            store_matrices(m + 64);
            if (left > 0) PUSH(children, left, model, fade);
            continue;
        }
        case 4: {   /* turned and moved */
            uint32_t children = third, words = high;
            if ((int16_t)bones >= 0) {
                U32(PAD, 0xA0) = bones;
                func_00217038(PAD + 0xA0, PAD + 0xA2, model, n);
                bones = U32(PAD, 0xA0); children = U32(n, 8); words = U32(n, 4);
            }
            if (!children) break;
            const uint32_t count = U32(PAD, 0x50) + 1;
            turn_node(n, LOW(matrix));
            const uint32_t list = n + 0x54;
            n = U32(n, 0x50);
            if (words) extra = words;
            U32(PAD, 0x50) = count;
            matrix = count << 16 | (LOW(matrix) + 1);
            if ((int32_t)children - 1 > 0) PUSH(list, (int32_t)children - 1, model, fade);
            continue;
        }
        case 3: {   /* moved */
            uint32_t children = third, words = high;
            if ((int16_t)bones >= 0) {
                U32(PAD, 0xA0) = bones;
                func_00216F58(PAD + 0xA0, PAD + 0xA2, model, n + 16);
                bones = U32(PAD, 0xA0); children = U32(n, 8); words = U32(n, 4);
            }
            if (!children) break;
            LQ(VF(1), n, 16);
            PS2X(ps2x_c9c8597af78c5a4c, "vadd.xyz $vf4, $vf1, $vf4");
            if (words) extra = words;
            const uint32_t count = U32(PAD, 0x50) + 1, list = n + 0x20;
            n = U32(n, 0x1C);
            matrix = LOW(matrix) | count << 16;
            U32(PAD, 0x50) = count;
            if ((int32_t)children - 1 > 0) PUSH(list, (int32_t)children - 1, model, fade);
            continue;
        }
        case 0x19:   /* a model's instance: its numbers are this node's */
            if (U32(n, 0x28)) PUSH(n + 0x2C, I32(n, 0x28), n, fade);
            break;
        case 0x23: {   /* a skeleton starts */
            const uint32_t next = U32(n, 12);
            const int32_t bone = (int16_t)bones + 1;
            int32_t parent = (int32_t)bones >> 16;
            U32(PAD + bone * 4, 0x350) = n;
            if (S16(n, 10)) {
                const uint32_t to = PAD + 0x1D00 + (uint32_t)++parent * 64;
                VF(11) = (ps2_q128){.w = {0, 0, 0x3F800000, 0}};
                put_quad(to, 0, 0x3F800000, 0, 0, 0); put_quad(to, 0x10, 0, 0x3F800000, 0, 0);
                put_quad(to, 0x20, 0, 0, 0x3F800000, 0); put_quad(to, 0x30, 0, 0, 0, 0x3F800000);
            }
            bones = (uint32_t)bone | (uint32_t)parent << 16;
            if (!high) break;
            n = next;
            continue;
        }
        case 0x28: {   /* the game's own drawing at this place */
            const uint32_t draw = U32(PAD, 0x1D4), rider = U32(PAD, 0x38);
            if (!draw || !rider || U32(PAD, 0x88)) break;
            const uint32_t m = MATRICES(LOW(matrix));
            LQ(VF(15), PAD, 0x2D90); LQ(VF(12), m, 0); LQ(VF(13), m, 0x10); LQ(VF(14), m, 0x20);
            PS2X(ps2x_7dc910ed479e978f, "vmulax.xyz ACC, $vf12, $vf4x");
            PS2X(ps2x_7ee1f83eb4c3b84a, "vmadday.xyz ACC, $vf13, $vf4y");
            PS2X(ps2x_939cb40509de3775, "vmaddaz.xyz ACC, $vf14, $vf4z");
            PS2X(ps2x_fe35c86c4a360a28, "vmaddw.xyz $vf11, $vf15, $vf0w");
            SQ(PAD, 0x320, VF(11));
            GPR(4) = S32(rider); GPR(5) = S32(U32(n, 0) >> 18); GPR(6) = S32(m); GPR(7) = S32(PAD + 0x320);
            if (!ps2_recomp_scalar_call(draw))
                ((uint32_t (*)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t))(uintptr_t)draw)
                    (rider, U32(n, 0) >> 18, m, PAD + 0x320, draw, third, 0, high);
            break;
        }
        case 8:
            func_00217E10(n, PAD + 0x5C, LOW(matrix));
            n = U32(PAD, 0x5C);
            continue;
        case 6:   /* one of several by number */
            if (high) extra = high;
            n = U32(n + (third & 0xFF) * 4, 12);
            continue;
        case 0x27:
            U32(PAD, 0x1D8) = n;
            n = U32(n, 12);
            continue;
        case 5:
            func_00217788(n, U32(PAD, 0x58), LOW(matrix));
            break;
        case 0x1F:
            n = U32(n + U32(U32(PAD, 0x1D8), 4) * 12, 12);
            continue;
        case 0x16:
            func_00217AA0(n, U32(PAD, 0x58), LOW(matrix));
            break;
        case 0x1E: case 0x26: {
            uint32_t list, next;
            int32_t left;
            if (kind == 0x1E) {
                if (!LOW(third)) break;
                func_00217180(n, LOW(matrix));
                left = S16(n, 8) - 1; list = n + 0x30; next = U32(n, 0x2C);
                if (U32(n, 4)) extra = U32(n, 4);
            } else {
                GPR(4) = S32(n); GPR(5) = LOW(matrix); GPR(6) = S32(model);
                rc_func_002173C0();
                if (!GPR(2)) break;
                left = I32(n, 4) - 1; list = n + 0x64; next = U32(n, 0x60);
                if (U32(n, 8)) extra = U32(n, 8);
            }
            const uint32_t count = U32(PAD, 0x50) + 1;
            U32(PAD, 0x50) = count;
            matrix = count << 16 | (LOW(matrix) + 1);
            n = next;
            if (left > 0) PUSH(list, left, model, fade);
            continue;
        }
        case 0x25:
            SQ(PAD, 0x1F0, VF(4));
            func_002184D0(MATRICES(LOW(matrix)), PAD + 0x1F0, U32(PAD, 0x58));
            break;
        case 0x2C:
            n = U32(n, 4);
            continue;
        }
        /* the next one that waits */
        if (!depth) return;
        LQ(VF(4), frame, 0);
        const uint32_t list = U32(frame, 12);
        const int32_t left = I32(frame, 20) - 1;
        n = U32(list, 0);
        __builtin_prefetch((const void *)(uintptr_t)n); __builtin_prefetch((const void *)(uintptr_t)(n + 32));
        matrix = U32(frame, 16); extra = U32(frame, 24); fade = F32(frame, 28); model = U32(frame, 32); bones = U32(frame, 36);
        if (left > 0) { U32(frame, 12) = list + 4; I32(frame, 20) = left; __builtin_prefetch((const void *)(uintptr_t)U32(list, 4)); }
        else { depth--; frame -= 0x30; }
    }
}

void func_0021B8A8(uint32_t p0, uint32_t p1, uint32_t p2)
{
    ps2_recomp_enter_inline();
    GPR(4) = S32(p0); GPR(5) = S32(p1); GPR(6) = S32(p2);
    rc_func_0021B8A8();
}
