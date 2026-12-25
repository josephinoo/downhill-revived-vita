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
typedef struct { uint32_t hash[2], words; uint16_t kept; uint8_t state, why; } Block;   /* 0 free, 1 seen, 2 kept, 3 not (kept: times seen since) */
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

static uint8_t block_why;
unsigned vita_block_why[32];
static struct { uint32_t words, count, prog; } why_prog[32][8];
#define WHY(n) (block_record.ok ? (void)(block_why = (n)) : (void)0, block_record.ok = 0)
static void block_refuse(void) { WHY(1); }   /* a program or GS data in the block */

static void block_hash(const uint32_t *words, uint32_t n, uint32_t out[2])
{
    const uint32x4_t by = vdupq_n_u32(0x01000193u);
    uint32x4_t a = {n, 1, 2, 3}, b = {4, 5, 6, 7}, c = {8, 9, 10, 11}, d = {12, 13, 14, 15};
    uint32_t i = 0, tail = 0;
    for (; i + 16 <= n; i += 16) {
        __builtin_prefetch(words + i + 64); __builtin_prefetch(words + i + 72);   /* the A9 has lines of 32 bytes */
        a = vmlaq_u32(vld1q_u32(words + i), a, by); b = vmlaq_u32(vld1q_u32(words + i + 4), b, by);
        c = vmlaq_u32(vld1q_u32(words + i + 8), c, by); d = vmlaq_u32(vld1q_u32(words + i + 12), d, by);
    }
    for (; i < n; i++) tail = (tail ^ words[i]) * 0x01000193u;
    a = vmlaq_u32(b, a, by); a = vmlaq_u32(c, a, by); a = vmlaq_u32(d, a, by);
    a = veorq_u32(a, vshrq_n_u32(a, 15));
    a = vmlaq_u32(vextq_u32(a, a, 1), a, by);
    out[0] = vgetq_lane_u32(a, 0) ^ vgetq_lane_u32(a, 1) * 31 ^ tail;
    out[1] = vgetq_lane_u32(a, 2) ^ vgetq_lane_u32(a, 3) * 31 ^ tail * 7;
    out[0] ^= out[0] >> 16;
}

/* The unpacks of words[0..n) again, without running the programs between them. */
static int block_quiet;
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
        uint32_t hash[2], any = 0;
        for (unsigned j = 0; j < 32; j++) any |= owed[i].need[j];
        if (!any) continue;
        block_hash(owed[i].words, owed[i].n, hash);
        if (hash[0] != owed[i].hash[0]) vita_block_counts[4]++;
        Vif v = owed[i].start;
        block_unpacks(&v, owed[i].words, owed[i].n);
        for (unsigned q = 0; q < 1024; q++) if (owed[i].need[q / 32] >> q % 32 & 1) now[q] = m[q];
        vita_block_counts[2]++;
    }
    memcpy(m, now, sizeof now);
    owed_count = 0;
    memset(owed_any, 0, sizeof owed_any);
}

static int block_owes(unsigned q) { return owed_any[(q & 1023) / 32] >> (q & 31) & 1; }
static int block_owes_any(unsigned first, unsigned count)
{
    int owes = 0;
    if (owed_count) for (unsigned q = first; q < first + count; q++) owes |= block_owes(q);
    return owes;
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
    int owes = 0;
    for (unsigned q = base; q < base + 1 + 3 * n; q++) owes |= block_owes(q);
    if (owes) return 0;
    for (unsigned k = 0; k < n; k++) owes |= block_owes(181 + (m[base + 1 + 3 * k].w[3] & 0xFFFF));
    return !owes;
}

/* An UNPACK that is really done: into the record, and over what is owed. */
static void block_unpack(const Vif *v, uint32_t cmd, uint32_t num)
{
    if (block_quiet || (!block_record.on && !owed_count)) return;
    const int masked = cmd >> 4 & 1;
    if (v->mode || v->wl > v->cl || !v->wl) { WHY(2); blocks_settle(); return; }
    for (uint32_t k = 0; k < num; k++) {
        const uint32_t cycle = k % v->wl, q = (v->addr + k / v->wl * v->cl + cycle) & 1023, bit = 1u << q % 32;
        unsigned fields = 15;
        if (masked) for (unsigned f = 0; f < 4; f++)
            if ((v->mask >> ((cycle > 3 ? 3 : cycle) * 8 + f * 2) & 3) == 3) fields &= ~(1u << f);
        if (block_record.on) {
            block_record.fields[q] |= (uint8_t)fields;
            if (q < BLOCK_LOW || q >= BLOCK_HIGH) block_record.fresh[q / 32] |= bit;
        }
        if (!(owed_any[q / 32] & bit)) continue;
        if (fields != 15) { blocks_settle(); continue; }
        for (unsigned i = 0; i < owed_count; i++) owed[i].need[q / 32] &= ~bit;
        owed_any[q / 32] &= ~bit;
    }
}

/* The next run of the record, with the constants unpacked since the last one. */
static BlockRun *block_next(uint32_t at)
{
    const ps2_q128 *m = (const ps2_q128 *)data_mem(1);
    if (block_run_count + block_record.run >= BLOCK_RUNS || block_low_count + block_record.low + 256 > BLOCK_LOWS) {
        WHY(3); return NULL;
    }
    BlockRun *r = &block_runs[block_run_count + block_record.run++];
    *r = (BlockRun){.at = at, .low = block_low_count + block_record.low};
    for (unsigned q = 0; q < 1024; q++) if (block_record.fresh[q / 32] >> q % 32 & 1) {
        if (block_record.fields[q] != 15 || r->lows == 256) { WHY(4); return NULL; }
        BlockLow *l = &block_lows[r->low + r->lows++];
        l->at = q; memcpy(l->w, m[q].w, 16);
    }
    block_record.low += r->lows;
    memset(block_record.fresh, 0, sizeof block_record.fresh);
    return r;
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
        if (!mscnt && !setup) WHY(5);
        else block_next(block_record.at);
    }
    if (owed_count && !setup && !block_apart(addr, mscnt)) blocks_settle();
}

/* A sent block's batch has to be built after all: VU1's memory as it would be here. */
static void block_break(void)
{
    blocks_settle();
    block_play.after = *block_play.start;
    block_unpacks(&block_play.after, block_play.words, block_play.at + 1);
    block_play.broken = 1;
}

/* Whether the block being recorded brought the pose's whole pool, and none of its bones: those it cannot keep. */
static int block_pool(const MeshPose *p)
{
    const unsigned need = p->kind ? 15 : 7;
    int own = block_record.fields[180] == 15;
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
        if (!block_pool(pose)) { WHY(6); return; }
        block_record.pose = pose;
    }
    r->pose = pose;
    if (!batch) return;   /* a setup or a pass */
    if (!e) { WHY(7); return; }
    for (unsigned q = base; q < base + 1 + 3 * n; q++) if (block_record.fields[q & 1023] != 15) WHY(8);
    if (!pose) for (unsigned k = 0; k < n; k++)
        if ((block_record.fields[(181 + (m[base + 1 + 3 * k].w[3] & 0xFFFF)) & 1023] & 7) != 7) WHY(9);
    if ((m[base].w[3] & 0x7FFF) + 151 >= BLOCK_LOW) WHY(10);
    r->base = (uint16_t)base; r->batch = e;
    memcpy(r->header, m[base].w, 16);
}

static int block_same(const Vif *a, const Vif *b)
{
    return a->cl == b->cl && a->wl == b->wl && a->mode == b->mode && a->mask == b->mask && a->base == b->base &&
           a->offset == b->offset && a->tops == b->tops && a->dbf == b->dbf && a->itop == b->itop &&
           !memcmp(a->row, b->row, sizeof a->row) && !memcmp(a->col, b->col, sizeof a->col);
}

/* The words of one transfer to VIF1: 1 when they are dealt with. */
static int block_feed(Vif *v, const uint32_t *words, uint32_t n)
{
    static int on = -1;
    static unsigned emptied;
    if (on < 0) { const char *s = getenv("DHD_VITA_BLOCKS"); on = s ? atoi(s) : 1; }
    if (!v->need || (v->code >> 24 & 0x60) == 0x60) vita_block_counts[3] += n;   /* not textures and programs */
    if (!on || n < BLOCK_LEAST || v->need || !vif_block_source || mesh.state != MESH_ON || mesh.mode != MESH_SKIP) return 0;
    if (!blocks) {
        blocks = calloc(BLOCK_SETS * BLOCK_WAYS, sizeof *blocks);
        block_kept = malloc(BLOCK_KEPT * sizeof *block_kept);
        block_runs = malloc(BLOCK_RUNS * sizeof *block_runs);
        block_lows = malloc(BLOCK_LOWS * sizeof *block_lows);
        if (!blocks || !block_kept || !block_runs || !block_lows) { on = 0; return 0; }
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
        if (set[i].state && set[i].words == n && !memcmp(set[i].hash, hash, sizeof hash)) b = &set[i];
    if (!b) {
        static unsigned turn;
        for (unsigned i = 0; i < BLOCK_WAYS && !b; i++) if (!set[i].state) b = &set[i];
        if (!b) b = &set[turn++ % BLOCK_WAYS];
        *b = (Block){{hash[0], hash[1]}, n, 0, 1, 0};
        vita_block_why[0] += n;
        return 0;
    }
    if (b->state == 3) {   /* another try now and then: the first ones may all have come before its meshes were kept */
        vita_block_why[b->why] += n;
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
        if (v->itop != start.itop || v->base != start.base || v->offset != start.offset) WHY(11);
        if (generation != vita_static_counts[3]) return 1;
        if (block_record.ok && block_record.run < 2) block_why = 30;
        if (block_record.ok && v->need) block_why = 31;
        b->why = block_why; if (!block_record.ok) vita_block_why[29] += n;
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
        for (uint32_t j = 0; j < r->lows; j++) memcpy(m[block_lows[r->low + j].at].w, block_lows[r->low + j].w, 16);
        if (r->at == n) break;
        block_play.at = r->at;
        v->code = words[r->at];
        if (on == 2 && (r->batch || r->pose)) {   /* the comparison: the memory made, the keys taken from it */
            block_break();
            uint32_t key[4]; unsigned entries;
            const int comparable = r->batch && (vu1.vi[2] & 1023) == r->base;
            if (r->pose && mesh_pose_find(m, r->pose->kind) != r->pose) vita_block_counts[5]++;
            if (comparable) mesh_static_key(m, vu1.vi[2] & 1023, m[vu1.vi[2] & 1023].w[0] & 0x7FFF, r->pose, key, &entries);
            if (comparable && memcmp(key, r->batch->key, sizeof key)) vita_block_counts[5]++;
            block_play.broken = 0;
        }
        if (r->pose && r->pose->state != 1) block_break();   /* the VU's since it was kept */
        else block_pose = r->pose;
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
    unsigned left = 0;
    for (unsigned i = 0; i < owed_count; i++) {   /* what this block writes is not owed by the ones before */
        uint32_t any = 0;
        for (unsigned j = 0; j < 32; j++) any |= owed[i].need[j] &= ~k->written[j];
        if (any) { if (left != i) owed[left] = owed[i]; left++; }
    }
    owed_count = left;
    if (owed_count == BLOCK_OWED) blocks_settle();
    owed[owed_count].words = (const uint32_t *)GUEST(vif_block_source); owed[owed_count].n = n;
    memcpy(owed[owed_count].hash, hash, sizeof hash);
    memcpy(owed[owed_count].need, k->written, sizeof k->written);
    owed[owed_count++].start = start;
    for (unsigned j = 0; j < 32; j++) owed_any[j] |= k->written[j];
    return 1;
}
