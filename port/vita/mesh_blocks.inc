/* The Vita's repeated VIF1 blocks (finding 299), included by port/hle/vif.c: in a race nine words of ten sent to VIF1
   are blocks that came before, word for word. One whose batches are all kept meshes (mesh_static.inc) and use only
   what the block itself unpacks is recorded; from then on its batches are sent and nothing is unpacked but the few
   constants (matrix, texture registers) that the loops' setups and the batches' headers read. A rider's block has its
   pass too: the pose is kept with it (mesh_static.inc) and its bones come in a transfer of their own. What else it would
   have left in VU1's memory is owed: made from the game's copy of the block when a program that may read it runs.
   DHD_VITA_BY_ADDRESS=0: every block copied into the queue. DHD_VITA_BLOCKS=0: off; 2: unpacks all the same and compares every batch's key. */
enum { BLOCK_SETS = 2048, BLOCK_WAYS = 8, BLOCK_KEPT = 8192, BLOCK_RUNS = 49152, BLOCK_LOWS = 49152, BLOCK_LEAST = 16, BLOCK_OWED = 16, BLOCK_AGAIN = 64,
       BLOCK_LOW = 181, BLOCK_HIGH = 996 };   /* the pool and the batches: no setup program reads there */
typedef struct {
    uint32_t cl, wl, mask, base, offset, tops, dbf, itop;
    uint32_t row[4], col[4];
    uint8_t mode;
} VifState;
typedef struct { uint32_t written[32]; uint32_t summary; VifState start, end; uint32_t run, runs; } BlockKept;
typedef struct { uint32_t hash[2], words; uint16_t kept; uint8_t state; } Block;   /* 0 free, 1 seen, 2 kept, 3 not (kept: times seen since) */
typedef struct { uint32_t at, code, low; uint16_t base, lows; MeshStatic *batch; MeshPose *pose; uint32_t header[4]; } BlockRun;   /* no batch: a setup, a pass (pose), or the end */
typedef struct { uint32_t at, w[4]; } BlockLow;
static Block *blocks;
static BlockKept *block_kept;
static BlockRun *block_runs;
static BlockLow *block_lows;
static uint32_t block_kept_count, block_run_count, block_low_count;
static struct { const uint32_t *words; uint32_t n, hash[2]; VifState start; } owed[BLOCK_OWED];
static uint32_t owed_need[BLOCK_OWED][28] __attribute__((aligned(16)));   /* words 4..31 only */
static uint32_t owed_summary[BLOCK_OWED];
static uint16_t owed_live;
static uint32_t owed_any[32] __attribute__((aligned(16)));   /* every owed[].need together */
static struct { int on, ok; const uint32_t *words; uint32_t n, at, run, low, fresh[32]; uint8_t fields[1024]; MeshPose *pose; } block_record;
static struct { const uint32_t *words; uint32_t at; VifState start; Vif after; int broken; } block_play;
uint32_t vif_block_source;              /* graphics_queue.c: the guest address of the words, 0 when not known */
#include <stdatomic.h>
int vif_block_by_address;               /* the words are the game's own memory, not a copy in the queue */
unsigned vita_block_counts[10];          /* blocks sent, their words, owed ones made, geometry words asked, changed since, wrong keys,
                                           words that came by address, blocks that changed under their address */
#include "block_source.inc"
static uint32_t block_store = 1;         /* one more each time block_kept starts again */
static unsigned block_emptied;           /* vita_static_counts[3] when it did */
static void node_learn(BlockSource *s, uint16_t kept);   /* draw_node.inc */
unsigned vita_texture_words;   /* of textures sent by address: gxm_render.c's log */

static inline void vif_state_save(VifState *s, const Vif *v)
{
    s->cl = v->cl; s->wl = v->wl; s->mode = v->mode; s->mask = v->mask; s->base = v->base;
    s->offset = v->offset; s->tops = v->tops; s->dbf = v->dbf; s->itop = v->itop;
    memcpy(s->row, v->row, 16); memcpy(s->col, v->col, 16);
}
static inline void vif_state_apply(Vif *v, const VifState *s)
{
    v->cl = s->cl; v->wl = s->wl; v->mode = s->mode; v->mask = s->mask; v->base = s->base;
    v->offset = s->offset; v->tops = s->tops; v->dbf = s->dbf; v->itop = s->itop;
    memcpy(v->row, s->row, 16); memcpy(v->col, s->col, 16);
    v->need = 0;
}
static inline void vif_state_make(Vif *v, const VifState *s)
{
    memset(v, 0, sizeof *v);
    v->unit = 1;
    vif_state_apply(v, s);
}

static void vif_words(Vif *v, const uint32_t *words, uint32_t n);
static void block_refuse(void) { block_record.ok = 0; }   /* a program or GS data in the block */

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
    if (!owed_live) return;
    ps2_q128 *m = (ps2_q128 *)data_mem(1);
    memcpy(now, m, sizeof now);
    uint32_t live = owed_live;
    while (live) {
        const unsigned i = (unsigned)__builtin_ctz(live);
        live &= live - 1;
        uint32_t any = 0;
        for (unsigned j = 1; j < 28; j++) any |= owed_need[i][j];
        if (!any) continue;
        if (block_mode == 2) {
            uint32_t hash[2];
            block_hash(owed[i].words, owed[i].n, hash);
            if (hash[0] != owed[i].hash[0]) vita_block_counts[4]++;
        }
        Vif v;
        vif_state_make(&v, &owed[i].start);
        block_unpacks(&v, owed[i].words, owed[i].n);
        for (unsigned j = 1; j < 28; j++) {
            uint32_t w = owed_need[i][j];
            while (w) {
                const unsigned q = (j + 4u) * 32u + (unsigned)__builtin_ctz(w);
                w &= w - 1;
                now[q] = m[q];
            }
        }
        vita_block_counts[2]++;
    }
    memcpy(m, now, sizeof now);
    owed_live = 0;
    memset(owed_any, 0, sizeof owed_any);
}

static int block_owes(unsigned q) { return owed_any[(q & 1023) / 32] >> (q & 31) & 1; }
static int block_owes_any(unsigned first, unsigned count)
{
    if (!owed_live) return 0;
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

static inline void block_clear_owed_word(uint32_t word, uint32_t mask)
{
    owed_any[word] &= ~mask;
    if (word < 4) return;
    const uint32_t idx = word - 4;
    uint32_t live = owed_live;
    while (live) {
        const unsigned i = (unsigned)__builtin_ctz(live);
        live &= live - 1;
        if (owed_summary[i] & (1u << idx)) {
            if (!(owed_need[i][idx] &= ~mask)) {
                owed_summary[i] &= ~(1u << idx);
                if (!owed_summary[i]) owed_live &= (uint16_t)~(1u << i);
            }
        }
    }
}

/* An UNPACK that is really done: into the record, and over what is owed. */
__attribute__((noinline)) static void block_unpack(const Vif *v, uint32_t cmd, uint32_t num)
{
    if (block_quiet || (!block_record.on && !owed_live)) return;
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
                    block_clear_owed_word(word, bit);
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
                    if (owed_any[word] & mask) block_clear_owed_word(word, mask);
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
            else block_clear_owed_word(q >> 5, bit);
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
    *r = (BlockRun){.at = at, .code = at < block_record.n ? block_record.words[at] : 0, .low = block_low_count + block_record.low};
    /* fresh only ever sets bits for q < BLOCK_LOW (181, words 0..5) or q >= BLOCK_HIGH (996, word 31). */
    static const uint8_t fresh_words[7] = {0, 1, 2, 3, 4, 5, 31};
    for (unsigned wi = 0; wi < 7; wi++) {
        const unsigned j = fresh_words[wi];
        uint32_t w = block_record.fresh[j];
        block_record.fresh[j] = 0;
        while (w) {
            const unsigned q = j * 32u + (unsigned)__builtin_ctz(w);
            w &= w - 1;
            if (block_record.fields[q] != 15 || r->lows == 256) { block_record.ok = 0; return NULL; }
            BlockLow *l = &block_lows[r->low + r->lows++];
            l->at = q; memcpy(l->w, m[q].w, 16);
        }
    }
    block_record.low += r->lows;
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
                                          addr == 0x1050 || addr == 0x12F0 || addr == 0x1430 ||
                                          addr == 0x28D0 || addr == 0x2738 || addr == 0x2C20 || addr == 0x2B10);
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
    if (owed_live && !setup && !packet && !block_apart(addr, mscnt)) blocks_settle();
}

/* A sent block's batch has to be built after all: VU1's memory as it would be here. */
static void block_break(void)
{
    blocks_settle();
    vif_state_make(&block_play.after, &block_play.start);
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
        own &= (block_record.fields[181 + k] & need) == need && (p->plain || (block_record.fields[373 + k] & 7) == 7);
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
    MeshPose *pose = !batch ? mesh_posed : mesh.object >= 0 ? mesh_pose_of(&mesh_programs[mesh.object]) : NULL;
    BlockRun *r = &block_runs[block_run_count + block_record.run - 1];
    if (pose && pose != block_record.pose) {   /* its pass, or a highlight's first batch */
        if (!block_pool(pose)) { block_record.ok = 0; return; }
        block_record.pose = pose;
    }
    r->pose = pose;
    if (!batch) return;   /* a setup or a pass */
    if (!e) { block_record.ok = 0; return; }
    if (e->board) {
        if (block_record.fields[base] != 15) block_record.ok = 0;
        for (unsigned k = 0, rows = e->board == MESH_ST_SPRITES ? 6 * n : 3 * n; k < rows; k++)
            if (mesh_board_reads(e->board, k) && block_record.fields[(base + 1 + k) & 1023] != 15) block_record.ok = 0;
    } else for (unsigned q = base; q < base + 1 + 3 * n; q++) if (block_record.fields[q & 1023] != 15) block_record.ok = 0;
    if (!pose && !e->board) for (unsigned k = 0; k < n; k++)
        if ((block_record.fields[(181 + (m[base + 1 + 3 * k].w[3] & 0xFFFF)) & 1023] & 7) != 7) block_record.ok = 0;
    if (pose) for (unsigned k = 0; k < n; k++) {   /* entries of a part before (mesh_reach): this block's too, or not kept */
        const unsigned at = m[base + 1 + 3 * k].w[3] & 0xFFFF;
        if (at >= pose->entries && ((block_record.fields[(181 + at) & 1023] & 7) != 7 || (block_record.fields[(373 + at) & 1023] & 7) != 7)) block_record.ok = 0;
    }
    if ((m[base].w[3] & 0x7FFF) + 151 >= BLOCK_LOW) block_record.ok = 0;
    r->base = (uint16_t)base; r->batch = e;
    memcpy(r->header, m[base].w, 16);
}

/* Whether the loop at hand draws such a batch: the same block may come after another setup than the one it was kept with. */
static int block_loop(const MeshStatic *e)
{
    const int p = mesh_program_index(vu1.vi[13]);
    return p >= 0 && e->board == (mesh_programs[p].st >= MESH_ST_TREES ? mesh_programs[p].st : 0);
}

static int block_same(const Vif *a, const VifState *b)
{
    return a->cl == b->cl && a->wl == b->wl && a->mode == b->mode && a->mask == b->mask && a->base == b->base &&
           a->offset == b->offset && a->tops == b->tops && a->dbf == b->dbf && a->itop == b->itop &&
           a->row[0] == b->row[0] && a->row[1] == b->row[1] && a->row[2] == b->row[2] && a->row[3] == b->row[3] &&
           a->col[0] == b->col[0] && a->col[1] == b->col[1] && a->col[2] == b->col[2] && a->col[3] == b->col[3];
}

/* Places whose block is another one each time (the riders'): hashed only now and then, to see whether that has ended.
   One found again starts from nothing; two places that share an entry only cost hashes or a later start. */
enum { BLOCK_PLACES = 4096, PLACE_POOR = 8, PLACE_REST = 32 };   /* times in vain until it rests; times it then rests */
static uint8_t block_places[BLOCK_PLACES];
static inline uint8_t *block_place(uint32_t at, uint32_t n) { return &block_places[(at >> 4 ^ at >> 16 ^ n * 5) % BLOCK_PLACES]; }
static int block_look(Vif *v, const uint32_t *words, uint32_t n);

/* The words of one transfer to VIF1: 1 when they are dealt with. */
/* A texture of the course: a DIRECT with its registers and one image, nothing else. Up to 940 KB of them a picture, always the
   same words from the same place (finding 299), were copied twice and read once more. One that came the same BLOCK_STEADY
   times is sent as its address and hash. Here an eighth of it is compared each time, so another texture in its place is seen at
   once. 1: sent; 0: a texture to send whole; -1: no texture. */
static int texture_feed(Vif *v, const uint32_t *words, uint32_t n)
{
    if (n < 1024 || v->need || !vif_block_source) return -1;
    BlockSource *const s = block_source(vif_block_source, n);
    const int own = s->at == vif_block_source && s->words == n;
    const uint32_t state = atomic_load_explicit(&s->state, memory_order_relaxed);
    const int texture = !words[0] && (words[1] >> 24 & 0x7E) == DIRECT && (words[1] & 0xFFFF) * 4 + 2 == n &&
                        (words[22] & 0x7FFF) * 4 + 26 == n && (words[23] >> 26 & 3) == 2;
    if (vif_block_by_address && own && s->texture) {
        uint32_t hash[2];
        if (texture) {
            block_source_hash(s, words, n, 1, hash);
            if (hash[0] == s->hash[0] && hash[1] == s->hash[1]) {
                const uint32_t known[4] = {vif_block_source, n, hash[0], hash[1]};
                vif_words(v, words, 2);
                graphics_gif_feed(GS_PATH_TEXTURE, known, 4);
                v->have += n - 2; v->need = 0;
                vita_texture_words += n;
                return 1;
            }
        }
        atomic_store_explicit(&s->state, 0, memory_order_release);   /* the next pictures' copies tell whether it stays */
        return 0;
    }
    if (!texture) return -1;
    if (state != SOURCE_READY || (!own && block_now - s->used >= BLOCK_GONE)) {
        uint32_t hash[2];
        block_hash(words, n, hash);
        block_source_seen(vif_block_source, n, hash);
        if (s->at == vif_block_source && s->words == n) { s->texture = 1; s->used = block_now; }
    }
    return 0;
}
static int block_feed(Vif *v, const uint32_t *words, uint32_t n)
{
    extern unsigned vita_pictures_shown;
    block_now = __atomic_load_n(&vita_pictures_shown, __ATOMIC_RELAXED);
    const int texture = texture_feed(v, words, n);
    if (texture >= 0) return texture;
    if (n < BLOCK_LEAST || v->need || !vif_block_source || vif_block_by_address || block_mode == 2) return block_look(v, words, n);
    uint8_t *const place = block_place(vif_block_source, n);
    if (*place >= PLACE_POOR && *place < PLACE_POOR + PLACE_REST) {
        ++*place;
        vita_block_counts[3] += n; vita_block_counts[9] += n;
        return 0;
    }
    const int done = block_look(v, words, n);
    if (done) *place = 0;
    else { vita_block_counts[8] += n; *place = *place >= PLACE_POOR ? PLACE_POOR : *place + 1; }
    return done;
}
static int block_look(Vif *v, const uint32_t *words, uint32_t n)
{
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
    if (block_emptied != vita_static_counts[3] || block_kept_count == BLOCK_KEPT || block_run_count + 256 > BLOCK_RUNS || block_low_count + 1024 > BLOCK_LOWS) {
        memset(blocks, 0, BLOCK_SETS * BLOCK_WAYS * sizeof *blocks);
        block_kept_count = block_run_count = block_low_count = 0;
        block_emptied = vita_static_counts[3];
        block_store++;
    }
    uint32_t hash[2];
    BlockSource *const s = vif_block_by_address ? block_source(vif_block_source, n) : NULL;
    if (s && on != 2 && s->at == vif_block_source && s->words == n) block_source_hash(s, words, n, BLOCK_REST, hash);
    else block_hash(words, n, hash);
    const uint32_t plain[2] = {hash[0], hash[1]};
    int changed = 0;
    if (s) {
        vita_block_counts[6] += n;
        if (s->at == vif_block_source && s->words == n && (s->hash[0] != hash[0] || s->hash[1] != hash[1])) {
            changed = 1;
            vita_block_counts[7]++;
            hash[0] = s->hash[0]; hash[1] = s->hash[1];
            atomic_store_explicit(&s->state, SOURCE_COPIED, memory_order_release);
        }
    }
    hash[1] ^= v->tops << 20 ^ v->dbf << 31 ^ v->base << 10 ^ v->offset ^ v->mask * 31;   /* one record for each half of the double buffer */
    Block *set = &blocks[hash[0] % BLOCK_SETS * BLOCK_WAYS], *b = NULL, *free_slot = NULL;
    for (unsigned i = 0; i < BLOCK_WAYS; i++) {
        if (!set[i].state) { free_slot = &set[i]; break; }
        if (set[i].words == n && set[i].hash[0] == hash[0] && set[i].hash[1] == hash[1]) { b = &set[i]; break; }
    }
    if (s && !changed && b && b->state == 2) {   /* another block in its place: its programs are not where the record has them */
        const BlockRun *r = &block_runs[block_kept[b->kept].run], *const rend = r + block_kept[b->kept].runs;
        for (; r < rend && r->at < n; r++) {
            __builtin_prefetch(r + 3);
            if (r + 2 < rend) __builtin_prefetch(words + r[2].at);
            changed |= words[r->at] != r->code;
        }
        if (changed) { vita_block_counts[7]++; atomic_store_explicit(&s->state, SOURCE_COPIED, memory_order_release); }
    }
    if (changed) {   /* the state it would have left is all that is kept of it */
        if (b && b->state == 2 && block_same(v, &block_kept[b->kept].start)) vif_state_apply(v, &block_kept[b->kept].end);
        return 1;
    }
    if (!b) {
        static unsigned turn;
        b = free_slot ? free_slot : &set[turn++ % BLOCK_WAYS];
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
        VifState start;
        vif_state_save(&start, v);
        const unsigned generation = vita_static_counts[3];
        block_record.on = block_record.ok = 1; block_record.words = words; block_record.n = n; block_record.run = block_record.low = 0;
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
        k->start = start; vif_state_save(&k->end, v); k->run = block_run_count; k->runs = block_record.run;
        block_run_count += block_record.run; block_low_count += block_record.low;
        memset(k->written, 0, sizeof k->written);
        for (unsigned q = BLOCK_LOW; q < BLOCK_HIGH; q++)
            if (block_record.fields[q]) k->written[q / 32] |= 1u << (q & 31);
        uint32_t sum = 0;
        for (unsigned j = 0; j < 28; j++) if (k->written[j + 4]) sum |= 1u << j;
        k->summary = sum;
        if (b->state != 2) b->kept = (uint16_t)block_kept_count++;
        b->state = 2;
        block_source_seen(vif_block_source, n, plain);   /* the same words, whatever state VIF1 was in */
        if (s && s->at == vif_block_source && s->words == n) node_learn(s, b->kept);
        return 1;
    }
    block_source_seen(vif_block_source, n, plain);
    const BlockKept *k = &block_kept[b->kept];
    VifState start;
    vif_state_save(&start, v);
    ps2_q128 *m = (ps2_q128 *)data_mem(1);
    vita_block_counts[0]++; vita_block_counts[1] += n;
    block_play.words = words; block_play.start = start; block_play.broken = 0;
    const BlockRun *r = &block_runs[k->run], *const rend = r + k->runs;
    for (; r < rend; r++) {
        __builtin_prefetch(r + 2);
        if (r + 1 < rend && r[1].batch) { __builtin_prefetch(r[1].batch); __builtin_prefetch((const char *)r[1].batch + 32); }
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
            if (r->pose && mesh_pose_find(m, r->pose->kind | r->pose->plain) != r->pose) vita_block_counts[5]++;
            if (comparable) mesh_static_key(m, vu1.vi[2] & 1023, m[vu1.vi[2] & 1023].w[0] & 0x7FFF, r->pose, key, &entries);
            if (comparable && memcmp(key, r->batch->key, sizeof key)) vita_block_counts[5]++;
            block_play.broken = 0;
        }
        if (!r->batch) {
            v->tpc = v->code & 0xFFFF;
            graphics_provenance.program = v->tpc * 8u;
        } else if ((vu1.vi[2] & 1023) != r->base || !block_loop(r->batch)) block_break();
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
    vif_state_apply(v, &k->end);
    /* Load k->written[4..31] once into 7 Q registers for overlap test, owed_any update, vbic and new owed entry. */
    const uint32x4_t w0 = vld1q_u32(k->written + 4),  w1 = vld1q_u32(k->written + 8);
    const uint32x4_t w2 = vld1q_u32(k->written + 12), w3 = vld1q_u32(k->written + 16);
    const uint32x4_t w4 = vld1q_u32(k->written + 20), w5 = vld1q_u32(k->written + 24);
    const uint32x4_t w6 = vld1q_u32(k->written + 28);
    uint32x4_t a0 = vld1q_u32(owed_any + 4),  a1 = vld1q_u32(owed_any + 8);
    uint32x4_t a2 = vld1q_u32(owed_any + 12), a3 = vld1q_u32(owed_any + 16);
    uint32x4_t a4 = vld1q_u32(owed_any + 20), a5 = vld1q_u32(owed_any + 24);
    uint32x4_t a6 = vld1q_u32(owed_any + 28);
    if (owed_live) {
        uint32x4_t hit = vorrq_u32(vorrq_u32(vandq_u32(a0, w0), vandq_u32(a1, w1)),
                                   vorrq_u32(vandq_u32(a2, w2), vandq_u32(a3, w3)));
        hit = vorrq_u32(hit, vorrq_u32(vandq_u32(a4, w4), vorrq_u32(vandq_u32(a5, w5), vandq_u32(a6, w6))));
        const uint32x2_t hf = vorr_u32(vget_low_u32(hit), vget_high_u32(hit));
        if (vget_lane_u32(hf, 0) | vget_lane_u32(hf, 1)) {
            const uint32_t ksum = k->summary;
            uint32_t live = owed_live;
            while (live) {
                const unsigned i = (unsigned)__builtin_ctz(live);
                live &= live - 1;
                if (!(owed_summary[i] & ksum)) continue;
                uint32_t *need = owed_need[i];
                const uint32x4_t r0 = vbicq_u32(vld1q_u32(need + 0), w0),  r1 = vbicq_u32(vld1q_u32(need + 4), w1);
                const uint32x4_t r2 = vbicq_u32(vld1q_u32(need + 8), w2),  r3 = vbicq_u32(vld1q_u32(need + 12), w3);
                const uint32x4_t r4 = vbicq_u32(vld1q_u32(need + 16), w4), r5 = vbicq_u32(vld1q_u32(need + 20), w5);
                const uint32x4_t r6 = vbicq_u32(vld1q_u32(need + 24), w6);
                vst1q_u32(need + 0, r0);  vst1q_u32(need + 4, r1);  vst1q_u32(need + 8, r2);
                vst1q_u32(need + 12, r3); vst1q_u32(need + 16, r4); vst1q_u32(need + 20, r5);
                vst1q_u32(need + 24, r6);
                uint32x4_t any = vorrq_u32(vorrq_u32(r0, r1), vorrq_u32(r2, r3));
                any = vorrq_u32(any, vorrq_u32(r4, vorrq_u32(r5, r6)));
                const uint32x2_t folded = vorr_u32(vget_low_u32(any), vget_high_u32(any));
                if (!(vget_lane_u32(folded, 0) | vget_lane_u32(folded, 1))) {
                    owed_live &= (uint16_t)~(1u << i);
                    owed_summary[i] = 0;
                }
            }
        }
    }
    if (owed_live == 0xFFFFu) {
        blocks_settle();
        a0 = a1 = a2 = a3 = a4 = a5 = a6 = vdupq_n_u32(0);
    }
    const unsigned slot = (unsigned)__builtin_ctz((uint32_t)(~owed_live));
    if (s && s->at == vif_block_source && s->words == n) node_learn(s, b->kept);
    owed_live |= (uint16_t)(1u << slot);
    owed[slot].words = (const uint32_t *)GUEST(vif_block_source); owed[slot].n = n;
    memcpy(owed[slot].hash, hash, sizeof hash);
    owed[slot].start = start;
    owed_summary[slot] = k->summary;
    uint32_t *sn = owed_need[slot];
    vst1q_u32(sn + 0, w0);  vst1q_u32(sn + 4, w1);  vst1q_u32(sn + 8, w2);
    vst1q_u32(sn + 12, w3); vst1q_u32(sn + 16, w4); vst1q_u32(sn + 20, w5);
    vst1q_u32(sn + 24, w6);
    vst1q_u32(owed_any + 4, vorrq_u32(a0, w0));  vst1q_u32(owed_any + 8, vorrq_u32(a1, w1));
    vst1q_u32(owed_any + 12, vorrq_u32(a2, w2)); vst1q_u32(owed_any + 16, vorrq_u32(a3, w3));
    vst1q_u32(owed_any + 20, vorrq_u32(a4, w4)); vst1q_u32(owed_any + 24, vorrq_u32(a5, w5));
    vst1q_u32(owed_any + 28, vorrq_u32(a6, w6));
    return 1;
}
