/* The Vita's UNPACKs (finding 299), included by port/hle/vif.c: a whole command of the forms a picture is made of (20,000 a
   picture, half of the VU thread's time on a console), several vectors at a time. port/vita/test_unpack.c compares it with
   the rules written out. */
#include <arm_neon.h>

/* vectors of an UNPACK in mode 0 to mem[addr], mem[addr + stride]... (quadwords), all of them in cycle 0; 0, with nothing
   written, for what the code in vif.c has to do. mask: the masked forms' first row; row/col0: VIF row/col[0] for masked fills. */
/* Six UNPACKs in ten of a race bring one to four vectors: whole ones (0x6C), or a byte each for one column with the others
   masked (0x72). The words used, or 0: another form, or not all of it here. The caller has the addresses in the memory. */
static inline uint32_t unpack_small(uint32_t *to, uint32_t step, uint32_t cmd, uint32_t usn, uint32_t mask,
                                    const uint32_t *words, uint32_t left, uint32_t vectors)
{
    if (cmd == 0x6C && vectors * 4 <= left) {
        for (uint32_t k = 0; k < vectors; k++, to += step) vst1q_u32(to, vld1q_u32(words + k * 4));
        return vectors * 4;
    }
    if (cmd == 0x72 && left) {
        const uint32_t open = ~mask & 0xFF;   /* 3 at the column that is written */
        if (open != 3 && open != 0xC && open != 0x30 && open != 0xC0) return 0;
        to += (uint32_t)__builtin_ctz(open) / 2;
        for (uint32_t k = 0, four = words[0]; k < vectors; k++, to += step, four >>= 8)
            *to = usn ? four & 0xFF : (uint32_t)(int32_t)(int8_t)four;
        return 1;
    }
    return 0;
}

__attribute__((noinline))
static int unpack_neon(uint32_t *mem, uint32_t qwords, uint32_t addr, uint32_t stride, uint32_t cmd, int usn, uint32_t mask,
                       const uint32_t *row, uint32_t col0, const uint32_t *words, uint32_t vectors)
{
    addr &= qwords - 1;
    if (addr + (vectors - 1) * stride >= qwords) return 0;
    uint32_t *d = mem + addr * 4;
    const uint32_t step = stride * 4;
    const uint8_t *b = (const uint8_t *)words;
    uint32_t k = 0;
    if (cmd & 0x10) {
        mask &= 0xFF;
        if ((cmd & 0xF) == 5 && (mask & 0x0F) == 0) {   /* V2-16 into x and y */
            const uint32_t mz = mask >> 4 & 3, mw = mask >> 6 & 3;
            if (mask == 0xF0) {
                for (; k + 4 <= vectors; k += 4, b += 16, d += 4 * step) {
                    const uint32x4_t low = usn ? vmovl_u16(vget_low_u16(vld1q_u16((const uint16_t *)b)))
                                               : vreinterpretq_u32_s32(vmovl_s16(vget_low_s16(vld1q_s16((const int16_t *)b))));
                    const uint32x4_t high = usn ? vmovl_u16(vget_high_u16(vld1q_u16((const uint16_t *)b)))
                                                : vreinterpretq_u32_s32(vmovl_s16(vget_high_s16(vld1q_s16((const int16_t *)b))));
                    __builtin_prefetch(b + 96);
                    vst1_u32(d, vget_low_u32(low)); vst1_u32(d + step, vget_high_u32(low));
                    vst1_u32(d + 2 * step, vget_low_u32(high)); vst1_u32(d + 3 * step, vget_high_u32(high));
                }
                for (; k < vectors; k++, b += 4, d += step) {
                    d[0] = usn ? ((const uint16_t *)b)[0] : (uint32_t)(int32_t)((const int16_t *)b)[0];
                    d[1] = usn ? ((const uint16_t *)b)[1] : (uint32_t)(int32_t)((const int16_t *)b)[1];
                }
                return 1;
            }
            if ((mz == 1 || mz == 2) && (mw == 1 || mw == 2)) {
                const uint32_t zv = mz == 1 ? row[2] : col0, wv = mw == 1 ? row[3] : col0;
                const uint32x2_t zw = {zv, wv};
                for (; k + 4 <= vectors; k += 4, b += 16, d += 4 * step) {
                    const uint32x4_t low = usn ? vmovl_u16(vget_low_u16(vld1q_u16((const uint16_t *)b)))
                                               : vreinterpretq_u32_s32(vmovl_s16(vget_low_s16(vld1q_s16((const int16_t *)b))));
                    const uint32x4_t high = usn ? vmovl_u16(vget_high_u16(vld1q_u16((const uint16_t *)b)))
                                                : vreinterpretq_u32_s32(vmovl_s16(vget_high_s16(vld1q_s16((const int16_t *)b))));
                    __builtin_prefetch(b + 96);
                    vst1q_u32(d, vcombine_u32(vget_low_u32(low), zw));
                    vst1q_u32(d + step, vcombine_u32(vget_high_u32(low), zw));
                    vst1q_u32(d + 2 * step, vcombine_u32(vget_low_u32(high), zw));
                    vst1q_u32(d + 3 * step, vcombine_u32(vget_high_u32(high), zw));
                }
                for (; k < vectors; k++, b += 4, d += step) {
                    d[0] = usn ? ((const uint16_t *)b)[0] : (uint32_t)(int32_t)((const int16_t *)b)[0];
                    d[1] = usn ? ((const uint16_t *)b)[1] : (uint32_t)(int32_t)((const int16_t *)b)[1];
                    d[2] = zv; d[3] = wv;
                }
                return 1;
            }
            return 0;
        }
        if ((cmd & 0xF) == 2) {   /* S-8 into one field */
            const uint32_t lane = mask == 0xFC ? 0 : mask == 0xF3 ? 1 : mask == 0xCF ? 2 : mask == 0x3F ? 3 : 4;
            if (lane == 4) return 0;
            for (d += lane; k < vectors; k++, d += step) *d = usn ? b[k] : (uint32_t)(int32_t)(int8_t)b[k];
            return 1;
        }
        return 0;
    }
    switch (cmd & 0xF) {
    case 0x00:   /* S-32: the word in every field */
        for (; k < vectors; k++, d += step) vst1q_u32(d, vdupq_n_u32(words[k]));
        return 1;
    case 0x05:   /* V2-16: x y x y */
        for (; k + 4 <= vectors; k += 4, b += 16, d += 4 * step) {
            const uint32x4_t low = usn ? vmovl_u16(vget_low_u16(vld1q_u16((const uint16_t *)b)))
                                       : vreinterpretq_u32_s32(vmovl_s16(vget_low_s16(vld1q_s16((const int16_t *)b))));
            const uint32x4_t high = usn ? vmovl_u16(vget_high_u16(vld1q_u16((const uint16_t *)b)))
                                        : vreinterpretq_u32_s32(vmovl_s16(vget_high_s16(vld1q_s16((const int16_t *)b))));
            __builtin_prefetch(b + 96);
            vst1q_u32(d, vcombine_u32(vget_low_u32(low), vget_low_u32(low)));
            vst1q_u32(d + step, vcombine_u32(vget_high_u32(low), vget_high_u32(low)));
            vst1q_u32(d + 2 * step, vcombine_u32(vget_low_u32(high), vget_low_u32(high)));
            vst1q_u32(d + 3 * step, vcombine_u32(vget_high_u32(high), vget_high_u32(high)));
        }
        for (; k < vectors; k++, b += 4, d += step) {
            d[0] = d[2] = usn ? ((const uint16_t *)b)[0] : (uint32_t)(int32_t)((const int16_t *)b)[0];
            d[1] = d[3] = usn ? ((const uint16_t *)b)[1] : (uint32_t)(int32_t)((const int16_t *)b)[1];
        }
        return 1;
    case 0x0D:   /* V4-16 */
        for (; k + 2 <= vectors; k += 2, b += 16, d += 2 * step) {
            __builtin_prefetch(b + 96);
            if (usn) {
                const uint16x8_t t = vld1q_u16((const uint16_t *)b);
                vst1q_u32(d, vmovl_u16(vget_low_u16(t)));
                vst1q_u32(d + step, vmovl_u16(vget_high_u16(t)));
            } else {
                const int16x8_t t = vld1q_s16((const int16_t *)b);
                vst1q_s32((int32_t *)d, vmovl_s16(vget_low_s16(t)));
                vst1q_s32((int32_t *)(d + step), vmovl_s16(vget_high_s16(t)));
            }
        }
        for (; k < vectors; k++, b += 8, d += step)
            for (int i = 0; i < 4; i++) d[i] = usn ? ((const uint16_t *)b)[i] : (uint32_t)(int32_t)((const int16_t *)b)[i];
        return 1;
    case 0x02:   /* S-8: the byte in every field */
        for (; k + 8 <= vectors; k += 8, d += 8 * step) {
            const uint16x8_t t = usn ? vmovl_u8(vld1_u8(b + k)) : vreinterpretq_u16_s16(vmovl_s8(vld1_s8((const int8_t *)b + k)));
            const uint32x4_t low = usn ? vmovl_u16(vget_low_u16(t)) : vreinterpretq_u32_s32(vmovl_s16(vreinterpret_s16_u16(vget_low_u16(t)))),
                             high = usn ? vmovl_u16(vget_high_u16(t)) : vreinterpretq_u32_s32(vmovl_s16(vreinterpret_s16_u16(vget_high_u16(t))));
            vst1q_u32(d, vdupq_lane_u32(vget_low_u32(low), 0)); vst1q_u32(d + step, vdupq_lane_u32(vget_low_u32(low), 1));
            vst1q_u32(d + 2 * step, vdupq_lane_u32(vget_high_u32(low), 0)); vst1q_u32(d + 3 * step, vdupq_lane_u32(vget_high_u32(low), 1));
            vst1q_u32(d + 4 * step, vdupq_lane_u32(vget_low_u32(high), 0)); vst1q_u32(d + 5 * step, vdupq_lane_u32(vget_low_u32(high), 1));
            vst1q_u32(d + 6 * step, vdupq_lane_u32(vget_high_u32(high), 0)); vst1q_u32(d + 7 * step, vdupq_lane_u32(vget_high_u32(high), 1));
        }
        for (; k < vectors; k++, d += step) vst1q_u32(d, vdupq_n_u32(usn ? b[k] : (uint32_t)(int32_t)(int8_t)b[k]));
        return 1;
    case 0x0F: {   /* V4-5: 5:5:5:1 to the top of each byte */
        const int32x4_t by = {3, -2, -7, -8};
        const uint32x4_t of = {0xF8, 0xF8, 0xF8, 0x80};
        for (; k + 4 <= vectors; k += 4, b += 8, d += 4 * step) {
            const uint32x4_t c = vmovl_u16(vld1_u16((const uint16_t *)b));
            const uint32x2_t low = vget_low_u32(c), high = vget_high_u32(c);
            __builtin_prefetch(b + 96);
            vst1q_u32(d, vandq_u32(vshlq_u32(vdupq_lane_u32(low, 0), by), of));
            vst1q_u32(d + step, vandq_u32(vshlq_u32(vdupq_lane_u32(low, 1), by), of));
            vst1q_u32(d + 2 * step, vandq_u32(vshlq_u32(vdupq_lane_u32(high, 0), by), of));
            vst1q_u32(d + 3 * step, vandq_u32(vshlq_u32(vdupq_lane_u32(high, 1), by), of));
        }
        for (; k < vectors; k++, b += 2, d += step) vst1q_u32(d, vandq_u32(vshlq_u32(vdupq_n_u32(*(const uint16_t *)b), by), of));
        return 1;
    }
    case 0x0E:   /* V4-8 */
        if (!usn) return 0;
        for (; k + 4 <= vectors; k += 4, b += 16, d += 4 * step) {
            const uint8x16_t t = vld1q_u8(b);
            const uint16x8_t low = vmovl_u8(vget_low_u8(t)), high = vmovl_u8(vget_high_u8(t));
            __builtin_prefetch(b + 96);
            vst1q_u32(d, vmovl_u16(vget_low_u16(low))); vst1q_u32(d + step, vmovl_u16(vget_high_u16(low)));
            vst1q_u32(d + 2 * step, vmovl_u16(vget_low_u16(high))); vst1q_u32(d + 3 * step, vmovl_u16(vget_high_u16(high)));
        }
        for (; k < vectors; k++, b += 4, d += step) for (int i = 0; i < 4; i++) d[i] = b[i];
        return 1;
    case 0x0C:   /* V4-32 */
        for (; k + 4 <= vectors; k += 4, b += 64, d += 4 * step) {
            __builtin_prefetch(b + 96);
            vst1q_u32(d, vld1q_u32((const uint32_t *)b));
            vst1q_u32(d + step, vld1q_u32((const uint32_t *)(b + 16)));
            vst1q_u32(d + 2 * step, vld1q_u32((const uint32_t *)(b + 32)));
            vst1q_u32(d + 3 * step, vld1q_u32((const uint32_t *)(b + 48)));
        }
        for (; k < vectors; k++, b += 16, d += step)
            vst1q_u32(d, vld1q_u32((const uint32_t *)b));
        return 1;
    case 0x08: {   /* V3-32, w 0 */
        const uint32x4_t of = {~0u, ~0u, ~0u, 0};
        for (; k + 4 < vectors; k += 4, b += 48, d += 4 * step) {
            __builtin_prefetch(b + 96);
            vst1q_u32(d, vandq_u32(vld1q_u32((const uint32_t *)b), of));
            vst1q_u32(d + step, vandq_u32(vld1q_u32((const uint32_t *)(b + 12)), of));
            vst1q_u32(d + 2 * step, vandq_u32(vld1q_u32((const uint32_t *)(b + 24)), of));
            vst1q_u32(d + 3 * step, vandq_u32(vld1q_u32((const uint32_t *)(b + 36)), of));
        }
        for (; k + 1 < vectors; k++, b += 12, d += step)
            vst1q_u32(d, vandq_u32(vld1q_u32((const uint32_t *)b), of));
        for (int i = 0; i < 3; i++) d[i] = ((const uint32_t *)b)[i];
        d[3] = 0;
        return 1;
    }
    case 0x0A:   /* V3-8, w 0 */
        for (; k < vectors; k++, b += 3, d += step) {
            if (usn) for (int i = 0; i < 3; i++) d[i] = b[i];
            else for (int i = 0; i < 3; i++) d[i] = (uint32_t)(int32_t)(int8_t)b[i];
            d[3] = 0;
        }
        return 1;
    }
    return 0;
}
