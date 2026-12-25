/* The Vita's repeated VIF1 blocks (finding 299), included by port/hle/vif.c: in a race nine words of ten sent to VIF1
   are blocks that came before, word for word. One whose batches are all kept meshes (mesh_static.inc) and use only
   what the block itself unpacks is recorded; from then on its batches are sent and nothing is unpacked but the few
   constants (matrix, texture registers) that the loops' setups and the batches' headers read. A rider's block has its
   pass too: the pose is kept with it (mesh_static.inc) and its bones come in a transfer of their own. What else it would
   have left in VU1's memory is owed: made from the game's copy of the block when a program that may read it runs.
   DHD_VITA_BLOCKS=0: off; 2: unpacks all the same and compares every batch's key. */
enum { BLOCK_SETS = 2048, BLOCK_WAYS = 8, BLOCK_KEPT = 8192, BLOCK_RUNS = 49152, BLOCK_LOWS = 49152, BLOCK_LEAST = 64, BLOCK_OWED = 16, BLOCK_AGAIN = 64,
       BLOCK_LOW = 181, BLOCK_HIGH = 996 };   /* the pool and the batches: no setup program reads there */
typedef struct { uint32_t written[32]; Vif start, end; uint32_t run, runs; } BlockKept;
typedef struct { uint32_t hash[2], words; uint16_t kept; uint8_t state; } Block;   /* 0 free, 1 seen, 2 kept, 3 not (kept: times seen since) */
typedef struct { uint32_t at; uint16_t base; uint32_t header[4], low, lows; MeshStatic *batch; MeshPose *pose; } BlockRun;   /* no batch: a setup, a pass (pose), or the end */
typedef struct { uint32_t at, w[4]; } BlockLow;
static Block *blocks;
static BlockKept *block_kept;
static BlockRun *block_runs;
static BlockLow *block_lows;
static uint32_t block_kept_count, block_run_count, block_low_count;
static struct { const uint32_t *words; uint32_t n, hash[2], need[32]; Vif start; } owed[BLOCK_OWED];
static unsigned owed_count;
static uint32_t owed_any[32];           /* every owed[].need together */
static struct { int on, ok; const uint32_t *words; uint32_t at, run, low, fresh[32]; uint8_t fields[1024]; MeshPose *pose; } block_record;
static struct { const uint32_t *words; uint32_t at; const Vif *start; Vif after; int broken; } block_play;
uint32_t vif_block_source;              /* graphics_queue.c: the guest address of the words, 0 when not known */
unsigned vita_block_counts[6];          /* blocks sent, their words, owed ones made, geometry words asked, changed since, wrong keys */

static void vif_words(Vif *v, const uint32_t *words, uint32_t n);
static void block_refuse(void) { block_record.ok = 0; }   /* a program or GS data in the block */

static void block_hash(const uint32_t *words, uint32_t n, uint32_t out[2])
{
    const uint32x4_t by = vdupq_n_u32(0x01000193u);
    uint32x4_t a = {n, 1, 2, 3}, b = {4, 5, 6, 7}, c = {8, 9, 10, 11}, d = {12, 13, 14, 15};
    const uint32_t *p = words, *const end = words + (n & ~15u);
    uint32_t tail = 0;
    /* Cortex-A9 NEON 32-bit multiply is half-rate; mix with 1-cycle add/xor/shift per quadword. */
    for (; p < end; p += 16) {
        __builtin_prefetch(p + 64); __builtin_prefetch(p + 72);   /* the A9 has lines of 32 bytes */
        a = veorq_u32(vaddq_u32(a, vld1q_u32(p)), vshlq_n_u32(a, 5));
        b = veorq_u32(vaddq_u32(b, vld1q_u32(p + 4)), vshlq_n_u32(b, 7));
        c = veorq_u32(vaddq_u32(c, vld1q_u32(p + 8)), vshlq_n_u32(c, 11));
        d = veorq_u32(vaddq_u32(d, vld1q_u32(p + 12)), vshlq_n_u32(d, 13));
    }
    for (const uint32_t *const stop = words + n; p < stop; p++) tail = (tail ^ *p) * 0x01000193u;
    a = vmlaq_u32(b, a, by); a = vmlaq_u32(c, a, by); a = vmlaq_u32(d, a, by);
    a = veorq_u32(a, vshrq_n_u32(a, 15));
    a = vmlaq_u32(vextq_u32(a, a, 1), a, by);
    out[0] = vgetq_lane_u32(a, 0) ^ vgetq_lane_u32(a, 1) * 31 ^ tail;
    out[1] = vgetq_lane_u32(a, 2) ^ vgetq_lane_u32(a, 3) * 31 ^ tail * 7;
    out[0] ^= out[0] >> 16;
}

/* The unpacks of words[0..n) again, without running the programs between them. */
static int block_quiet;
static int block_mode = -1;
static void block_unpacks(Vif *v, const uint32_t *words, uint32_t n)
{
    block_quiet = 1;
    vif_words(v, words, n);
    block_quiet = 0;
}

static void blocks_settle(void)
{
    static ps2_q128 now[1024];
    if (!owed_count) return;
    ps2_q128 *m = (ps2_q128 *)data_mem(1);
    memcpy(now, m, sizeof now);
    for (unsigned i = 0; i < owed_count; i++) {
        uint32_t any = 0;
        for (unsigned j = 5; j < 32; j++) any |= owed[i].need[j];
        if (!any) continue;
        if (block_mode == 2) {
            uint32_t hash[2];
            block_hash(owed[i].words, owed[i].n, hash);
            if (hash[0] != owed[i].hash[0]) vita_block_counts[4]++;
        }
        Vif v = owed[i].start;
        block_unpacks(&v, owed[i].words, owed[i].n);
        for (unsigned j = 5; j < 32; j++) {
            uint32_t w = owed[i].need[j];
            while (w) {
                const unsigned q = j * 32u + (unsigned)__builtin_ctz(w);
                w &= w - 1;
                now[q] = m[q];
            }
        }
        vita_block_counts[2]++;
    }
    memcpy(m, now, sizeof now);
    owed_count = 0;
    memset(owed_any, 0, sizeof owed_any);
}

static int block_owes(unsigned q) { return owed_any[(q & 1023) / 32] >> (q & 31) & 1; }
static int block_owes_any(unsigned first, unsigned count)
{
    if (!owed_count) return 0;
    uint32_t q = first & 1023, left = count;
    while (left) {
        const uint32_t off = q & 31;
        const uint32_t take = left < 32 - off ? left : 32 - off;
        const uint32_t mask = (take == 32 ? ~0u : (1u << take) - 1u) << off;
        if (owed_any[q >> 5] & mask) return 1;
        q = (q + take) & 1023;
        left -= take;
    }
    return 0;
}

/* Whether the program is a batch of a prelit loop that reads nothing of what is owed: its strip and pool entries came
   by themselves. mesh_static.inc and mesh_build read no more; run_micro settles before a VU run. */
static int block_apart(uint32_t addr, int mscnt)
{
    if (!mscnt || (addr != 0x1CB0 && addr != 0x1040) || mesh.state != MESH_ON || mesh.mode != MESH_SKIP || !mesh_overlay_b()) return 0;
    unsigned p = 0;
    while (p < 5 && vu1.vi[13] != mesh_programs[p].vi13) p++;
    const ps2_q128 *m = (const ps2_q128 *)data_mem(1);
    const unsigned base = vu1.vi[2] & 1023, n = m[base].w[0] & 0x7FFF;
    if (p == 5 || n > GS_MESH_MAX_VERTICES || base + 1 + 3 * n > 1024) return 0;
    if (block_owes_any(base, 1 + 3 * n)) return 0;
    int owes = 0;
    for (unsigned k = 0; k < n; k++) owes |= block_owes(181 + (m[base + 1 + 3 * k].w[3] & 0xFFFF));
    return !owes;
}

/* An UNPACK that is really done: into the record, and over what is owed. */
static void block_unpack(const Vif *v, uint32_t cmd, uint32_t num)
{
    if (block_quiet || (!block_record.on && !owed_count)) return;
    const int masked = cmd >> 4 & 1;
    const uint32_t wl = v->wl, cl = v->cl;
    if (v->mode || wl > cl || !wl) { block_record.ok = 0; blocks_settle(); return; }
    if (!block_record.on) {
        const uint32_t first = v->addr & 1023;
        if (wl == 1) {
            /* owed_any only holds bits in [BLOCK_LOW, BLOCK_HIGH): skip headers/matrices below BLOCK_LOW in O(1). */
            if (first + (num - 1) * cl < BLOCK_LOW) return;
            unsigned fields = 15;
            if (masked) {
                for (unsigned f = 0; f < 4; f++)
                    if ((v->mask >> (f * 2) & 3) == 3) fields &= ~(1u << f);
            }
            uint32_t q = first;
            for (uint32_t k = 0; k < num; k++) {
                const uint32_t word = q >> 5, bit = 1u << (q & 31);
                if (owed_any[word] & bit) {
                    if (fields != 15) { blocks_settle(); return; }
                    for (unsigned i = 0; i < owed_count; i++) owed[i].need[word] &= ~bit;
                    owed_any[word] &= ~bit;
                }
                q = (q + cl) & 1023;
            }
            return;
        }
        if (wl == cl) {
            if (first + num <= BLOCK_LOW) return;
            if (!masked) {
                uint32_t q = first, left = num;
                while (left) {
                    const uint32_t word = q >> 5, off = q & 31;
                    const uint32_t take = left < 32 - off ? left : 32 - off;
                    const uint32_t mask = (take == 32 ? ~0u : (1u << take) - 1u) << off;
                    if (owed_any[word] & mask) {
                        for (unsigned i = 0; i < owed_count; i++) owed[i].need[word] &= ~mask;
                        owed_any[word] &= ~mask;
                    }
                    q = (q + take) & 1023;
                    left -= take;
                }
                return;
            }
        }
    }
    uint8_t mask_fields[4] = {15, 15, 15, 15};
    if (masked) {
        for (unsigned c = 0; c < 4; c++) {
            unsigned fmask = 15;
            for (unsigned f = 0; f < 4; f++)
                if ((v->mask >> (c * 8 + f * 2) & 3) == 3) fmask &= ~(1u << f);
            mask_fields[c] = (uint8_t)fmask;
        }
    }
    const uint32_t skip = cl - wl;
    uint32_t q = v->addr & 1023, cycle = 0;
    for (uint32_t k = 0; k < num; k++) {
        const uint32_t bit = 1u << (q & 31);
        const unsigned fields = masked ? mask_fields[cycle > 3 ? 3 : cycle] : 15;
        if (block_record.on) {
            block_record.fields[q] |= (uint8_t)fields;
            if (q < BLOCK_LOW || q >= BLOCK_HIGH) block_record.fresh[q >> 5] |= bit;
        }
        if (owed_any[q >> 5] & bit) {
            if (fields != 15) blocks_settle();
            else {
                for (unsigned i = 0; i < owed_count; i++) owed[i].need[q >> 5] &= ~bit;
                owed_any[q >> 5] &= ~bit;
            }
        }
        q = (q + 1) & 1023;
        if (++cycle == wl) { cycle = 0; q = (q + skip) & 1023; }
    }
}

/* The next run of the record, with the constants unpacked since the last one. */
static BlockRun *block_next(uint32_t at)
{
    const ps2_q128 *m = (const ps2_q128 *)data_mem(1);
    if (block_run_count + block_record.run >= BLOCK_RUNS || block_low_count + block_record.low + 256 > BLOCK_LOWS) {
        block_record.ok = 0; return NULL;
    }
    BlockRun *r = &block_runs[block_run_count + block_record.run++];
    *r = (BlockRun){.at = at, .low = block_low_count + block_record.low};
    for (unsigned q = 0; q < 1024; q++) if (block_record.fresh[q / 32] >> q % 32 & 1) {
        if (block_record.fields[q] != 15 || r->lows == 256) { block_record.ok = 0; return NULL; }
        BlockLow *l = &block_lows[r->low + r->lows++];
        l->at = q; memcpy(l->w, m[q].w, 16);
    }
    block_record.low += r->lows;
    memset(block_record.fresh, 0, sizeof block_record.fresh);
    return r;
}

/* Whether the GIF packet at 0x6C (programs 0030/0050) stays below BLOCK_LOW, so block_lows holds it all. */
static int block_packet_low(void)
{
    const uint32_t *m = data_mem(1);
    unsigned q = 0x6C;
    for (;;) {
        const uint32_t *w = m + (q & 1023) * 4;
        const unsigned nloop = w[0] & 0x7FFF, eop = w[0] >> 15 & 1, flg = w[1] >> 26 & 3;
        const unsigned nreg = (w[1] >> 28 & 15) ? (w[1] >> 28 & 15) : 16;
        const unsigned size = flg == 0 ? nloop * nreg : flg == 1 ? (nloop * nreg + 1) / 2 : nloop;
        q += 1 + size;
        if (q > BLOCK_LOW) return 0;
        if (eop) return 1;
    }
}

/* The setups of the five prelit loops, the two lit ones and the highlight: they read below the pool only. */
static int block_setup(uint32_t addr, int mscnt)
{
    return !mscnt && mesh_overlay_b() && (addr == 0x78 || addr == 0x1638 || addr == 0x7F0 || addr == 0x6F0 || addr == 0x17E0 ||
                                          addr == 0x1050 || addr == 0x12F0 || addr == 0x1430);
}

/* Before a program that is not one of a sent block's batches; posed: a pass that the shader does. */
static void blocks_before(uint32_t addr, int mscnt, int posed)
{
    if (block_batch) return;
    const int setup = posed || block_setup(addr, mscnt);
    if (block_record.on && block_record.ok) {
        if (!mscnt && !setup) block_record.ok = 0;
        else block_next(block_record.at);
    }
    const int packet = !mscnt && mesh_overlay_b() && (addr == 0x30 || addr == 0x50) && block_packet_low();
    if (owed_count && !setup && !packet && !block_apart(addr, mscnt)) blocks_settle();
}

/* A sent block's batch has to be built after all: VU1's memory as it would be here. */
static void block_break(void)
{
    blocks_settle();
    block_play.after = *block_play.start;
    block_unpacks(&block_play.after, block_play.words, block_play.at + 1);
    block_play.broken = 1;
}

/* Whether the block being recorded brought the pose's whole pool, and none of its bones: those it cannot keep.
   m[180] may come from a transfer before this block (checked on replay) or not be used at all (1510). */
static int block_pool(const MeshPose *p)
{
    const unsigned need = p->kind ? 15 : 7;
    int own = 1;
    for (unsigned k = 0; k < p->entries; k++)
        own &= (block_record.fields[181 + k] & need) == need && (block_record.fields[373 + k] & 7) == 7;
    for (unsigned i = 0; i < 4u * p->bones; i++) own &= !block_record.fields[856 + 4 * p->from[i / 4] + i % 4];
    return own;
}

/* After a program, while its block is recorded. */
static void block_ran(const Vif *v)
{
    if (!block_record.on || !block_record.ok) return;
    MeshStatic *e = mesh_static_last;
    const ps2_q128 *m = (const ps2_q128 *)data_mem(1);
    const unsigned base = mesh_static_base, n = e ? m[base].w[0] & 0x7FFF : 0;
    const int batch = (v->code >> 24 & 0x7F) == MSCNT;
    MeshPose *pose = !batch || (mesh.object >= 0 && mesh_programs[mesh.object].colour >= MESH_COLOUR_LIT_D5) ? mesh_posed : NULL;
    BlockRun *r = &block_runs[block_run_count + block_record.run - 1];
    if (pose && pose != block_record.pose) {   /* its pass, or a highlight's first batch */
        if (!block_pool(pose)) { block_record.ok = 0; return; }
        block_record.pose = pose;
    }
    r->pose = pose;
    if (!batch) return;   /* a setup or a pass */
    if (!e) { block_record.ok = 0; return; }
    for (unsigned q = base; q < base + 1 + 3 * n; q++) if (block_record.fields[q & 1023] != 15) block_record.ok = 0;
    if (!pose) for (unsigned k = 0; k < n; k++)
        if ((block_record.fields[(181 + (m[base + 1 + 3 * k].w[3] & 0xFFFF)) & 1023] & 7) != 7) block_record.ok = 0;
    if ((m[base].w[3] & 0x7FFF) + 151 >= BLOCK_LOW) block_record.ok = 0;
    r->base = (uint16_t)base; r->batch = e;
    memcpy(r->header, m[base].w, 16);
}

static int block_same(const Vif *a, const Vif *b)
{
    return a->cl == b->cl && a->wl == b->wl && a->mode == b->mode && a->mask == b->mask && a->base == b->base &&
           a->offset == b->offset && a->tops == b->tops && a->dbf == b->dbf && a->itop == b->itop &&
           a->row[0] == b->row[0] && a->row[1] == b->row[1] && a->row[2] == b->row[2] && a->row[3] == b->row[3] &&
           a->col[0] == b->col[0] && a->col[1] == b->col[1] && a->col[2] == b->col[2] && a->col[3] == b->col[3];
}

/* The words of one transfer to VIF1: 1 when they are dealt with. */
static int block_feed(Vif *v, const uint32_t *words, uint32_t n)
{
    static unsigned emptied;
    if (block_mode < 0) { const char *s = getenv("DHD_VITA_BLOCKS"); block_mode = s ? atoi(s) : 1; }
    const int on = block_mode;
    if (!v->need || (v->code >> 24 & 0x60) == 0x60) vita_block_counts[3] += n;   /* not textures and programs */
    if (!on || n < BLOCK_LEAST || v->need || !vif_block_source || mesh.state != MESH_ON || mesh.mode != MESH_SKIP) return 0;
    if (!blocks) {
        blocks = calloc(BLOCK_SETS * BLOCK_WAYS, sizeof *blocks);
        block_kept = malloc(BLOCK_KEPT * sizeof *block_kept);
        block_runs = malloc(BLOCK_RUNS * sizeof *block_runs);
        block_lows = malloc(BLOCK_LOWS * sizeof *block_lows);
        if (!blocks || !block_kept || !block_runs || !block_lows) { block_mode = 0; return 0; }
    }
    /* shortcut: when either store is full all of it goes at once; the oldest, if a race shows it as a hitch */
    if (emptied != vita_static_counts[3] || block_kept_count == BLOCK_KEPT || block_run_count + 256 > BLOCK_RUNS || block_low_count + 1024 > BLOCK_LOWS) {
        memset(blocks, 0, BLOCK_SETS * BLOCK_WAYS * sizeof *blocks);
        block_kept_count = block_run_count = block_low_count = 0;
        emptied = vita_static_counts[3];
    }
    uint32_t hash[2];
    block_hash(words, n, hash);
    hash[1] ^= v->tops << 20 ^ v->dbf << 31 ^ v->base << 10 ^ v->offset ^ v->mask * 31;   /* one record for each half of the double buffer */
    Block *set = &blocks[hash[0] % BLOCK_SETS * BLOCK_WAYS], *b = NULL;
    for (unsigned i = 0; i < BLOCK_WAYS && !b; i++)
        if (set[i].state && set[i].words == n && set[i].hash[0] == hash[0] && set[i].hash[1] == hash[1]) b = &set[i];
    if (!b) {
        static unsigned turn;
        for (unsigned i = 0; i < BLOCK_WAYS && !b; i++) if (!set[i].state) b = &set[i];
        if (!b) b = &set[turn++ % BLOCK_WAYS];
        *b = (Block){{hash[0], hash[1]}, n, 0, 1};
        return 0;
    }
    if (b->state == 3) {   /* another try now and then: the first ones may all have come before its meshes were kept */
        if (++b->kept < BLOCK_AGAIN) return 0;
        b->state = 1; b->kept = 3;
    }
    if (b->state < 2 || !block_same(v, &block_kept[b->kept].start)) {
        /* its batches are kept the second time they come, so a first try may be too early: up to four */
        BlockKept *k = &block_kept[b->state == 2 ? b->kept : block_kept_count];
        const Vif start = *v;
        const unsigned generation = vita_static_counts[3];
        block_record.on = block_record.ok = 1; block_record.words = words; block_record.run = block_record.low = 0;
        block_record.pose = NULL;
        memset(block_record.fresh, 0, sizeof block_record.fresh);
        memset(block_record.fields, 0, sizeof block_record.fields);
        vif_words(v, words, n);
        if (block_record.ok) block_next(n);
        block_record.on = 0;
        if (v->itop != start.itop || v->base != start.base || v->offset != start.offset) block_record.ok = 0;
        if (generation != vita_static_counts[3]) return 1;
        if (!block_record.ok || block_record.run < 2 || v->need) {
            if (b->state == 2 || ++b->kept >= 4) { b->state = 3; b->kept = 0; }
            return 1;
        }
        k->start = start; k->end = *v; k->run = block_run_count; k->runs = block_record.run;
        block_run_count += block_record.run; block_low_count += block_record.low;
        memset(k->written, 0, sizeof k->written);
        for (unsigned q = 0; q < 1024; q++) if (q >= BLOCK_LOW && q < BLOCK_HIGH && block_record.fields[q]) k->written[q / 32] |= 1u << q % 32;
        if (b->state != 2) b->kept = (uint16_t)block_kept_count++;
        b->state = 2;
        return 1;
    }
    const BlockKept *k = &block_kept[b->kept];
    const Vif start = *v;
    ps2_q128 *m = (ps2_q128 *)data_mem(1);
    vita_block_counts[0]++; vita_block_counts[1] += n;
    block_play.words = words; block_play.start = &start; block_play.broken = 0;
    for (uint32_t i = 0; i < k->runs; i++) {
        const BlockRun *r = &block_runs[k->run + i];
        const BlockLow *l = &block_lows[r->low], *const lend = l + r->lows;
        for (; l < lend; l++) vst1q_u32(m[l->at].w, vld1q_u32(l->w));
        if (r->at == n) break;
        block_play.at = r->at;
        v->code = words[r->at];
        if (r->pose && (r->pose->state != 1 || (m[180].w[3] & 0xFFFF) != r->pose->entries)) block_break();
        else block_pose = r->pose;
        if (on == 2 && !block_play.broken && (r->batch || r->pose)) {   /* the comparison: the memory made, the keys taken from it */
            block_break();
            uint32_t key[4]; unsigned entries;
            const int comparable = r->batch && (vu1.vi[2] & 1023) == r->base;
            if (r->pose && mesh_pose_find(m, r->pose->kind) != r->pose) vita_block_counts[5]++;
            if (comparable) mesh_static_key(m, vu1.vi[2] & 1023, m[vu1.vi[2] & 1023].w[0] & 0x7FFF, r->pose, key, &entries);
            if (comparable && memcmp(key, r->batch->key, sizeof key)) vita_block_counts[5]++;
            block_play.broken = 0;
        }
        if (!r->batch) {
            v->tpc = v->code & 0xFFFF;
            graphics_provenance.program = v->tpc * 8u;
        } else if ((vu1.vi[2] & 1023) != r->base) block_break();
        else { memcpy(m[r->base].w, r->header, 16); block_batch = block_play.broken ? NULL : r->batch; }
        run_micro(v, v->tpc * 8u);
        block_batch = NULL; block_pose = NULL;
        if (block_play.broken) {   /* the rest as it comes */
            const uint32_t tpc = v->tpc;
            *v = block_play.after; v->tpc = tpc;
            vif_words(v, words + r->at + 1, n - r->at - 1);
            return 1;
        }
    }
    const uint32_t tpc = v->tpc;
    *v = k->end; v->tpc = tpc;
    if (owed_count) {
        /* words 0..3 cover [0, 128), below BLOCK_LOW (181), so only words 4..31 can overlap */
        uint32x4_t hit = vdupq_n_u32(0);
        for (unsigned j = 4; j < 32; j += 4)
            hit = vorrq_u32(hit, vandq_u32(vld1q_u32(owed_any + j), vld1q_u32(k->written + j)));
        const uint32x2_t hf = vorr_u32(vget_low_u32(hit), vget_high_u32(hit));
        if (vget_lane_u32(hf, 0) | vget_lane_u32(hf, 1)) {
            unsigned left = 0;
            for (unsigned i = 0; i < owed_count; i++) {   /* what this block writes is not owed by the ones before */
                uint32x4_t any = vdupq_n_u32(0);
                uint32_t *need = owed[i].need;
                for (unsigned j = 4; j < 32; j += 4) {
                    const uint32x4_t r = vbicq_u32(vld1q_u32(need + j), vld1q_u32(k->written + j));
                    vst1q_u32(need + j, r);
                    any = vorrq_u32(any, r);
                }
                const uint32x2_t folded = vorr_u32(vget_low_u32(any), vget_high_u32(any));
                if (vget_lane_u32(folded, 0) | vget_lane_u32(folded, 1)) {
                    if (left != i) owed[left] = owed[i];
                    left++;
                }
            }
            owed_count = left;
        }
    }
    if (owed_count == BLOCK_OWED) blocks_settle();
    owed[owed_count].words = (const uint32_t *)GUEST(vif_block_source); owed[owed_count].n = n;
    memcpy(owed[owed_count].hash, hash, sizeof hash);
    memcpy(owed[owed_count].need, k->written, sizeof k->written);
    owed[owed_count++].start = start;
    for (unsigned j = 4; j < 32; j += 4)
        vst1q_u32(owed_any + j, vorrq_u32(vld1q_u32(owed_any + j), vld1q_u32(k->written + j)));
    return 1;
}
