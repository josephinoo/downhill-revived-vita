/* SPU2 delay network, independently implemented from the register equations
   documented by no$psx and cross-checked against PCSX2 Reverb.cpp. Registers
   are expressed in sample words. One channel executes per 48-kHz sample;
   the delay cursor advances at 24 kHz. No host clocks or floating point. */

/* The ten reverb presets (SetReverbType modes 0-9) are not in this source: they are read once from
   the player's own disc, from Sony's libsd module that the game loads on the IOP (MOD\LIBSD.IRX).
   libsd keeps them as a table of ten work-area sizes (uint32, in units of 4 sample words) followed
   by ten entries {uint32 flags; uint16 reg[32]} in SPU2 effect register order (finding 053).
   The table is found by its shape, not by an offset: mode 0 (OFF) has only mSAME and mDIFF
   (registers 10, 11, 18, 19) set, to 1; modes 1-9 have both input coefficients (registers 30,
   31) at 0x8000; every flags word is 0 and every work area fits SndReverb.ram. Without the table
   (no disc, another module) every mode plays as OFF and the mixer says so once. */
#define REVERB_MODULE "/MOD/LIBSD.IRX;1"
#define REVERB_MAX_SIZE (0x1804u * 8)  /* sample words: the largest preset, the delay RAM */
static struct {
    int state;               /* 0 not read yet, 1 read, -1 not found */
    uint32_t size[10];       /* work area in sample words */
    uint16_t reg[10][32];
} reverb_presets;

static uint32_t reverb_le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t reverb_le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static int reverb_presets_match(const uint8_t *t)
{
    int mode, i;
    for (mode = 0; mode < 10; mode++) {
        const uint8_t *e = t + 40 + mode * 68;
        uint32_t size = reverb_le32(t + mode * 4);
        if (!size || size * 4 > REVERB_MAX_SIZE || reverb_le32(e)) return 0;
        for (i = 0; i < 32; i++) {
            uint16_t reg = reverb_le16(e + 4 + i * 2);
            if (mode == 0 ? reg != (i == 10 || i == 11 || i == 18 || i == 19)
                          : i >= 30 && reg != 0x8000) return 0;
        }
    }
    return 1;
}

/* Finds the table in a module image; 1 if found (and taken). */
static int reverb_presets_parse(const uint8_t *data, uint32_t size)
{
    uint32_t at;
    int mode, i;
    for (at = 0; size >= 40 + 680 && at <= size - (40 + 680); at += 2)
        if (reverb_presets_match(data + at)) {
            for (mode = 0; mode < 10; mode++) {
                const uint8_t *e = data + at + 40 + mode * 68;
                reverb_presets.size[mode] = reverb_le32(data + at + mode * 4) * 4;
                for (i = 0; i < 32; i++) reverb_presets.reg[mode][i] = reverb_le16(e + 4 + i * 2);
            }
            reverb_presets.state = 1;
            return 1;
        }
    return 0;
}

static void reverb_presets_load(void)
{
    uint32_t lsn, size, sectors;
    uint8_t *image = NULL;
    reverb_presets.state = -1;
    if (cdvd_find(REVERB_MODULE, &lsn, &size) && size && size <= (1u << 20)) {
        sectors = (size + 2047) / 2048;
        image = malloc((size_t)sectors * 2048);
        if (image && cdvd_read(lsn, sectors, image)) reverb_presets_parse(image, size);
        free(image);
    }
    if (reverb_presets.state < 0)
        hle_log("sound: no reverb presets found in %s on the disc; reverb is off\n", REVERB_MODULE);
}

typedef struct {
    uint16_t reg[32];
    uint32_t size, pos;
    uint32_t delay_cursor;
    uint32_t address[32], apf_delay[4];
    uint64_t cycles;
    int mode;
    int16_t ram[0x1804 * 8];
    int16_t down[2][128], up[2][128]; /* mirror the ring for contiguous FIR loads */
} SndReverb;
static SndReverb reverbs[2];

/* Documented 39-tap SPU half-band filter (Q15, symmetric, 19 taps zero), evaluated in reverb_fir_even(). */

static int16_t reverb_clip(int32_t sample)
{
    return (int16_t)(sample > 32767 ? 32767 : sample < -32768 ? -32768 : sample);
}

static int reverb_preset(int core, int mode, int delay, int feedback)
{
    SndReverb *r = &reverbs[core];
    int i;
    if (mode < 0 || mode > 9) return 0;
    if (!reverb_presets.state) reverb_presets_load();
    if (reverb_presets.state < 0) {  /* no presets: OFF */
        r->mode = 0; r->size = 0;
        return mode == 0;
    }
    if (r->mode != mode) {
        memset(r->ram, 0, sizeof r->ram);
        memset(r->down, 0, sizeof r->down); memset(r->up, 0, sizeof r->up);
    }
    r->mode = mode; r->size = reverb_presets.size[mode];
    for (i = 0; i < 32; i++) r->reg[i] = reverb_presets.reg[mode][i];
    if (mode == 7 || mode == 8) {
        uint16_t d = (uint16_t)((delay + 1) * 32);
        r->reg[7] = (uint16_t)(feedback * 258);
        r->reg[10] = (uint16_t)(d * 2 - r->reg[0]); r->reg[11] = (uint16_t)(d - r->reg[1]);
        r->reg[16] = (uint16_t)(r->reg[17] + d); r->reg[12] = (uint16_t)(r->reg[13] + d);
        r->reg[27] = (uint16_t)(r->reg[29] + d); r->reg[26] = (uint16_t)(r->reg[28] + d);
    }
    if (trace_on()) {  /* DHD_SND_TRACE: the registers a preset writes */
        hle_log("989snd reverb core %d mode %d size %u:", core, mode, (unsigned)r->size);
        for (i = 0; i < 32; i++) hle_log(" %04X", r->reg[i]);
        hle_log("\n");
    }
    if (r->size) {
        r->delay_cursor = (uint32_t)((r->cycles >> 1) % r->size);
        for (i = 0; i < 32; i++) r->address[i] = (r->reg[i] * 4u) % r->size;
        for (i = 0; i < 4; i++) {
            int32_t offset = ((int32_t)r->reg[26 + i] - r->reg[i / 2]) * 4;
            offset %= (int32_t)r->size;
            r->apf_delay[i] = (uint32_t)(offset < 0 ? offset + r->size : offset);
        }
    }
    return 1;
}

static uint32_t reverb_address(SndReverb *r, int32_t offset)
{
    int32_t at = (int32_t)r->delay_cursor + offset;
    /* Preset offsets are reduced once; the cursor and offset each fit size.
       Only the previous-sample tap may be -1. */
    if (at >= (int32_t)r->size) at -= r->size;
    if (at < 0) at += r->size;
    return (uint32_t)at;
}

#ifndef SND_INLINE
#define SND_INLINE static inline
#endif
#ifndef SND_NO_INIT
#define SND_NO_INIT
#endif

/* Non-zero even taps of snd_reverb_fir (symmetric: h[2i] == h[38-2i], 19 taps are 0).
   Sum of |coeff| is 31142, so every intermediate and the total fit signed 32-bit. */
SND_INLINE int32_t reverb_fir_even(const int16_t *w)
{
    return -((int32_t)w[0] + w[38])
         + 2 * ((int32_t)w[2] + w[36])
         - 10 * ((int32_t)w[4] + w[34])
         + 35 * ((int32_t)w[6] + w[32])
         - 103 * ((int32_t)w[8] + w[30])
         + 266 * ((int32_t)w[10] + w[28])
         - 616 * ((int32_t)w[12] + w[26])
         + 1332 * ((int32_t)w[14] + w[24])
         - 2960 * ((int32_t)w[16] + w[22])
         + 10246 * ((int32_t)w[18] + w[20]);
}

SND_INLINE int32_t reverb_fir(const int16_t *samples, uint32_t pos, int up)
{
    const int16_t *window = samples + ((pos - 39) & 63);
    int32_t sum = reverb_fir_even(window) + ((int32_t)window[19] << 14);
    int64_t wide = up ? (int64_t)sum * 2 - window[19] : sum;
    return reverb_clip((int32_t)(wide >> 15));
}

/* Signed Q15 product for int16_t-range inputs (|a|, |b| <= 32768 -> fits int32_t without smull). */
SND_INLINE int32_t reverb_q15_16(int32_t a, int32_t b)
{
    return (a * b) >> 15;
}

static void reverb_sample(SndReverb *r, const int32_t input[2], int32_t output[2])
{
    int channel = (int)(r->cycles & 1), i;
    int32_t same, diff, value, stage[2], delayed, previous, filtered;
    uint32_t same_dst, diff_dst, apf_dst[2];
    output[0] = output[1] = 0;
    if (!r->mode || !r->size) { r->cycles++; return; }
    r->down[0][r->pos] = reverb_clip(input[0]); r->down[1][r->pos] = reverb_clip(input[1]);
    r->down[0][r->pos + 64] = r->down[0][r->pos];
    r->down[1][r->pos + 64] = r->down[1][r->pos];
    filtered = reverb_q15_16(reverb_fir(r->down[channel], r->pos, 0), (int16_t)r->reg[30 + channel]);
    same_dst = reverb_address(r, r->address[10 + channel]);
    previous = r->ram[reverb_address(r, (int32_t)r->address[10 + channel] - 1)];
    value = r->ram[reverb_address(r, r->address[16 + channel])];
    same = previous + snd_q15(filtered + reverb_q15_16(value, (int16_t)r->reg[7]) - previous, (int16_t)r->reg[2]);
    diff_dst = reverb_address(r, r->address[18 + channel]);
    previous = r->ram[reverb_address(r, (int32_t)r->address[18 + channel] - 1)];
    value = r->ram[reverb_address(r, r->address[24 + !channel])];
    diff = previous + snd_q15(filtered + reverb_q15_16(value, (int16_t)r->reg[7]) - previous, (int16_t)r->reg[2]);
    value = 0;
    for (i = 0; i < 4; i++) {
        int reg = (i < 2 ? 12 : 16) + i * 2 + channel;
        value += reverb_q15_16(r->ram[reverb_address(r, r->address[reg])], (int16_t)r->reg[3 + i]);
    }
    for (i = 0; i < 2; i++) {
        int reg = 26 + i * 2 + channel;
        apf_dst[i] = reverb_address(r, r->address[reg]);
        delayed = r->ram[reverb_address(r, r->apf_delay[i * 2 + channel])];
        stage[i] = value - reverb_q15_16(delayed, (int16_t)r->reg[8 + i]);
        value = delayed + snd_q15(stage[i], (int16_t)r->reg[8 + i]);
    }
    r->ram[same_dst] = reverb_clip(same); r->ram[diff_dst] = reverb_clip(diff);
    for (i = 0; i < 2; i++) r->ram[apf_dst[i]] = reverb_clip(stage[i]);
    r->up[channel][r->pos] = reverb_clip(value); r->up[!channel][r->pos] = 0;
    r->up[0][r->pos + 64] = r->up[0][r->pos];
    r->up[1][r->pos + 64] = r->up[1][r->pos];
    r->pos = (r->pos + 1) & 63;
    output[0] = reverb_fir(r->up[0], r->pos, 1); output[1] = reverb_fir(r->up[1], r->pos, 1);
    if (channel && ++r->delay_cursor == r->size) r->delay_cursor = 0;
    r->cycles++;
}

/* Block variant of reverb_sample: exploits the alternating-zero parity of up[0..1] (one channel's
   even taps are all zero, the other's centre tap is zero) and 10-tap symmetric scalar FIR to avoid
   Cortex-A9 NEON->ARM stalls while staying bit-exact with reverb_sample. */
SND_INLINE void reverb_block(SndReverb *r, const int32_t (*input)[2], int has_input, int32_t (*dry)[2], int n,
                             int32_t dl, int32_t dr, uint64_t *wet_samples)
{
    uint32_t size = r->size, pos = r->pos, cur = r->delay_cursor;
    uint64_t cyc = r->cycles;
    int16_t *ram = r->ram;
    int16_t (*down)[128] = r->down, (*up)[128] = r->up;
    const uint16_t *reg = r->reg;
    const uint32_t *addr = r->address, *apf = r->apf_delay;
    int32_t r2 = (int16_t)reg[2], r3 = (int16_t)reg[3], r4 = (int16_t)reg[4], r5 = (int16_t)reg[5];
    int32_t r6 = (int16_t)reg[6], r7 = (int16_t)reg[7], r8 = (int16_t)reg[8], r9 = (int16_t)reg[9];
    int32_t r30 = (int16_t)reg[30], r31 = (int16_t)reg[31];
    int k;
    if (!r->mode || !size) { r->cycles = cyc + (uint64_t)n; return; }
#define R_AT(off) ((uint32_t)((int32_t)cur + (off) >= (int32_t)size ? (int32_t)cur + (off) - (int32_t)size : \
                              (int32_t)cur + (off) < 0 ? (int32_t)cur + (off) + (int32_t)size : (int32_t)cur + (off)))
    for (k = 0; k < n; k++) {
        int channel = (int)(cyc & 1);
        int32_t same, diff, value, stage0, stage1, delayed, previous, filtered, out_same, out_other, out0, out1;
        uint32_t same_dst, diff_dst, apf_dst0, apf_dst1, base;
        const int16_t *dw;
        int16_t in0 = has_input ? reverb_clip(input[k][0]) : 0;
        int16_t in1 = has_input ? reverb_clip(input[k][1]) : 0;
        down[0][pos] = down[0][pos + 64] = in0;
        down[1][pos] = down[1][pos + 64] = in1;
        dw = down[channel] + ((pos - 39) & 63);
        filtered = reverb_q15_16(reverb_clip((reverb_fir_even(dw) + ((int32_t)dw[19] << 14)) >> 15),
                                 channel ? r31 : r30);
        same_dst = R_AT((int32_t)addr[10 + channel]);
        previous = ram[R_AT((int32_t)addr[10 + channel] - 1)];
        value = ram[R_AT((int32_t)addr[16 + channel])];
        same = previous + snd_q15(filtered + reverb_q15_16(value, r7) - previous, r2);
        diff_dst = R_AT((int32_t)addr[18 + channel]);
        previous = ram[R_AT((int32_t)addr[18 + channel] - 1)];
        value = ram[R_AT((int32_t)addr[24 + !channel])];
        diff = previous + snd_q15(filtered + reverb_q15_16(value, r7) - previous, r2);
        value = reverb_q15_16(ram[R_AT((int32_t)addr[12 + channel])], r3)
              + reverb_q15_16(ram[R_AT((int32_t)addr[14 + channel])], r4)
              + reverb_q15_16(ram[R_AT((int32_t)addr[20 + channel])], r5)
              + reverb_q15_16(ram[R_AT((int32_t)addr[22 + channel])], r6);
        apf_dst0 = R_AT((int32_t)addr[26 + channel]);
        delayed = ram[R_AT((int32_t)apf[channel])];
        stage0 = value - reverb_q15_16(delayed, r8);
        value = delayed + snd_q15(stage0, r8);
        apf_dst1 = R_AT((int32_t)addr[28 + channel]);
        delayed = ram[R_AT((int32_t)apf[2 + channel])];
        stage1 = value - reverb_q15_16(delayed, r9);
        value = delayed + snd_q15(stage1, r9);
        ram[same_dst] = reverb_clip(same); ram[diff_dst] = reverb_clip(diff);
        ram[apf_dst0] = reverb_clip(stage0); ram[apf_dst1] = reverb_clip(stage1);
        up[channel][pos] = up[channel][pos + 64] = reverb_clip(value);
        up[!channel][pos] = up[!channel][pos + 64] = 0;
        pos = (pos + 1) & 63;
        base = (pos - 39) & 63;
        out_same = reverb_clip(reverb_fir_even(up[channel] + base) >> 14);
        out_other = ((int32_t)up[!channel][base + 19] * 32767) >> 15;
        out0 = channel ? out_other : out_same;
        out1 = channel ? out_same : out_other;
        if (channel && ++cur == size) cur = 0;
        cyc++;
        if (out0 || out1) (*wet_samples)++;
        dry[k][0] += reverb_q15_16(out0, dl);
        dry[k][1] += reverb_q15_16(out1, dr);
    }
#undef R_AT
    r->pos = pos; r->delay_cursor = cur; r->cycles = cyc;
}
