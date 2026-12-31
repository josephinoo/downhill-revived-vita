/* The Vita's direct nodes (finding 299), included by port/hle/vif.c after mesh_blocks.inc: a node of the scenery as scene_walk.c's
   mesh_direct sends it, drawn from the kept meshes. No VIF packet is unpacked and no VU1 program runs for it, and nothing of VU1's memory
   or registers changes, so for the packets around it the node was not in view.
   When its meshes are not at hand (the store was emptied, a batch that only the VU's clipper can draw), the packet the game would have sent is
   done here instead (node_as_packet), and VU1's low memory is put back after it.
   DHD_VITA_DIRECT=0: every node as a packet. */
typedef struct {
    uint32_t taken, at, words, kind;   /* kind: mesh_programs' index, textures << 8, quads of GS registers << 16; 5 to 7: eight quads of light follow them
                                          (mesh_light), then the bones, << 24 of them, of four quads */
    uint32_t clamp[4];                 /* an A+D qword: CLAMP_1 */
    float object[4][4];
    uint32_t code[4];                  /* the packet's VIF code for the next two */
    float offset[4], colour[4];        /* data 4 and 5: s, t, the depth's scale, the fog's base; the colour's scale */
    uint32_t texture[][3][4];          /* A+D: TEX0, TEX1, MIPTBP1; then a GIF packet of the registers that this node and those after it draw with */
} DrawNode;
enum { NODE_PARTS = 320 };
unsigned vita_node_counts[4];          /* drawn direct, their batches, as packets after all, meshes that cannot be direct */

/* Nodes that went as packets, by the reason: 0 a mesh not kept, or one that cannot; 1 special (0022F040), 5 extra words, 6 textures, 8 several transfers, 10 0021DE28's. */
unsigned vita_node_packets[12];

/* Whether every batch of a kept block can be drawn with nothing but its node: decided once for each block. NODE_LIT: it needs the light; NODE_BONES: and bones. */
static int node_fits(const BlockKept *k)
{
    unsigned parts = 0;
    const MeshPose *const pose = k->runs > 1 ? block_runs[k->run + k->runs - 2].pose : NULL;   /* (a big model's parts have one each) */
    int textured = 0;
    const int board = k->runs > 1 && block_runs[k->run + k->runs - 2].batch ? block_runs[k->run + k->runs - 2].batch->board : 0, sprites = board == MESH_ST_SPRITES;
    for (uint32_t i = 0; i < k->runs; i++) {
        const BlockRun *r = &block_runs[k->run + i];
        for (unsigned j = 0; j < r->lows; j++) if (block_lows[r->low + j].at != 180) return NODE_NOT;   /* (the pool's head: a pass's alone) */
        if (i + 1 == k->runs) break;   /* the end */
        if (!r->pose != !pose || (pose && !r->pose->kind != !pose->kind)) return NODE_NOT;
        if (pose && !r->batch && (r->code & 0xFFFF) <= 0x40 / 8) continue;   /* the pass that poses and lights the pool */
        const uint32_t *h = r->header, prim = h[1] >> 15 & 0x7FF, n = h[0] & 0x7FFF;
        /* as mesh_header asks */
        if (!r->batch || !(h[0] & 0x8000) || n < 1 || n > GS_MESH_MAX_VERTICES || (h[1] >> 26 & 3) || h[1] >> 28 != (sprites ? 6 : 3) || r->batch->board != board ||
            (sprites ? (h[2] & 0xFFFFFF) != 0x4F3413 : (h[2] & 0xFFF) != 0x412) || !(h[1] >> 14 & 1) || (prim & 7) != (sprites ? 6 : 4) || ((prim & 0x110) == 0x110) != sprites || ++parts > NODE_PARTS) return NODE_NOT;
        textured |= h[3] & 0x7FFF;
        if ((prim & 0x10) && !textured) return NODE_NOT;   /* one that an earlier packet left */
    }
    return !parts ? NODE_NOT : board ? (board == MESH_ST_TREES ? NODE_TREES : NODE_SPRITES) : !pose ? NODE_FITS : pose->kind ? NODE_BONES : NODE_LIT;
}

/* The VU thread, when a block that came by address was sent from its record. */
static void node_learn(BlockSource *s, uint16_t kept)
{
    if (s->direct && s->store == block_store) return;
    s->kept = kept; s->store = block_store;
    const int fits = node_fits(&block_kept[kept]);
    vita_node_counts[3] += fits == NODE_NOT;
    atomic_store_explicit(&s->direct, (uint8_t)fits, memory_order_release);
}

/* The game's thread: whether the mesh at `at` can go as a node of that kind. */
static inline int node_lit(uint32_t kind) { return (kind & 0xFF) >= 5 && (kind & 0xFF) <= 7; }
static inline unsigned node_wants(uint32_t kind)
{
    return kind >> 24 ? NODE_BONES : node_lit(kind) ? NODE_LIT : (kind & 0xFF) == 12 || (kind & 0xFF) == 15 ? NODE_TREES : (kind & 0xFF) > 12 ? NODE_SPRITES : NODE_FITS;
}
int vita_node_ready(uint32_t at, uint32_t words, uint32_t kind)
{
    const int ready = vita_block_steady(at, words) && atomic_load_explicit(&block_source(at, words)->direct, memory_order_relaxed) == node_wants(kind);
    vita_node_packets[0] += !ready;
    if (!ready) *(volatile uint8_t *)block_place(at, words) = 0;   /* a mesh, not a block that is new each time: no rest for it */
    return ready;
}

static inline const uint32_t *node_light_at(const DrawNode *d) { return d->texture[d->kind >> 8 & 0xFF][0] + (d->kind >> 16 & 0xFF) * 4; }
/* The node's light where the pass and the lit loops read it (data 5 to 8, 20 and 1015), and what was there in `kept`. */
static void node_light(const DrawNode *d, ps2_q128 *m, ps2_q128 kept[6], int back)
{
    static const uint16_t at[6] = {5, 6, 7, 8, 1015, 20};
    static const uint8_t from[6] = {0, 1, 2, 3, 5, 7};
    const uint32_t *light = node_light_at(d);
    for (unsigned i = 0; i < 6; i++) {
        if (back) { m[at[i]] = kept[i]; continue; }
        kept[i] = m[at[i]];
        memcpy(m[at[i]].w, i ? light + from[i] * 4 : (const uint32_t *)d->colour, 16);
    }
}
static inline const uint32_t *node_bones_at(const DrawNode *d) { return node_light_at(d) + (node_lit(d->kind) ? 32 : 0); }
static uint32_t node_skin(const DrawNode *d, const MeshPose *pose)
{
    ps2_q128 *m = (ps2_q128 *)data_mem(1), kept[6];
    const int lit = node_lit(d->kind);
    if (lit) node_light(d, m, kept, 0);
    const uint32_t place = mesh_pose_skin(pose, m, mesh_programs[d->kind & 0xFF].vi13, d->colour, (const ps2_q128 *)node_bones_at(d));
    if (lit) node_light(d, m, kept, 1);
    return place;
}

static int node_draw(const DrawNode *d, const BlockKept *k)
{
    static struct { GsMeshHeader h; GsMeshObject o; GsMeshParts p; GsMeshPart part[NODE_PARTS]; } item;
    static struct { const MeshStatic *batch; const MeshPose *pose; uint32_t prim, texture; } seen[NODE_PARTS];
    const ps2_q128 *m = (const ps2_q128 *)data_mem(1);
    const MeshProgram *prog = &mesh_programs[d->kind & 0xFF];
    const unsigned textures = d->kind >> 8 & 0xFF;
    const uint32_t *const scale = (const uint32_t *)d->colour;
    if (prog->colour == MESH_COLOUR_SCALED) for (unsigned i = 0; i < 4; i++) if (scale[i] > 0x7F800000u && scale[i] != 0x80000000u) return 0;
    /* the setup programs' part (1AE0): the projection (data 9) times the object's place, the depth scaled */
    ps2_q128 clip_from[4];
    const float32x4_t p0 = vld1q_f32(m[9].f), p1 = vld1q_f32(m[10].f), p2 = vld1q_f32(m[11].f), p3 = vld1q_f32(m[12].f);
    for (unsigned i = 0; i < 4; i++) {
        const float *o = d->object[i];
        float32x4_t c = vmulq_n_f32(p0, o[0]);
        c = vmlaq_n_f32(c, p1, o[1]); c = vmlaq_n_f32(c, p2, o[2]); c = vmlaq_n_f32(c, p3, o[3]);
        vst1q_f32(clip_from[i].f, c);
        clip_from[i].f[2] *= d->offset[2];
    }
    const float *const bounds = m[996].f, *const fog = m[21].f;
    unsigned count = 0, texture = 0;
    const BlockRun *r = &block_runs[k->run], *const end = r + k->runs - 1;
    for (; r < end; r++) {
        __builtin_prefetch(r + 2);
        __builtin_prefetch(r[1].batch);
        const MeshPose *const pose = r->pose;
        if (pose && (pose->state != 1 || (pose->bones && pose->from[pose->bones - 1] >= d->kind >> 24))) return 0;
        if (!r->batch) continue;   /* the pass */
        const unsigned own = r->header[3] & 0x7FFF;   /* 0: the batch before's */
        if (own) texture = own;
        if ((texture && ((texture - 1) % 3 || (texture - 1) / 3 >= textures))) return 0;
        if (r->batch->board == MESH_ST_SPRITES && texture && mesh_tex_size(d->texture[(texture - 1) / 3][0]) != r->batch->size) return 0;
        const int in = r->batch->board || (pose && pose->kind) ? 2 : mesh_static_seen(r->batch, clip_from, bounds);   /* a posed one's box is not known */
        if (in == 2 && !prog->clip && !pose && !r->batch->board) return 0;
        if (in && r->batch->indices) { seen[count].batch = r->batch; seen[count].pose = pose; seen[count].prim = r->header[1] >> 15 & 0x7FF; seen[count++].texture = texture; }
    }
    vita_node_counts[0]++; vita_node_counts[1] += count;
    if (!count) return 1;
    item.h.magic = GS_MESH_MAGIC;
    memcpy(item.h.clip, bounds, sizeof item.h.clip);
    if (prog->fog_max) { item.h.fog[0] = item.h.fog[2] = fog[1]; item.h.fog[1] = 0; }
    else { item.h.fog[0] = d->offset[3] + fog[0]; item.h.fog[1] = fog[3]; item.h.fog[2] = fog[1]; }
    memcpy(item.h.ad[3], m[164].w, 16);
    memcpy(item.o.matrix, clip_from, sizeof item.o.matrix);
    for (unsigned i = 0; i < 4; i++) item.o.tint[i] = prog->colour == MESH_COLOUR_SCALED ? d->colour[i] : 1;
    for (unsigned i = 0; i < 2; i++) item.o.shift[i] = prog->st == MESH_ST_UV || prog->st >= MESH_ST_TREES ? 0 : d->offset[i];
    item.o.vertex = seen[0].batch->vertex; item.o.index = seen[0].batch->index;
    memcpy(item.p.clamp, d->clamp, sizeof item.p.clamp);
    for (unsigned from = 0, to; from < count; from = to) {   /* one item for all that one texture and PRIM draw */
        uint32_t indices = 0;
        const MeshPose *const pose = seen[from].pose;
        if (!from) item.o.skin = pose ? node_skin(d, pose) + 1 : prog->st >= MESH_ST_TREES ? GS_MESH_LEAN : 0;
        else if (pose != seen[from - 1].pose && pose->kind) item.o.skin = node_skin(d, pose) + 1;   /* (without bones all have the same) */
        for (to = from; to < count && (seen[to].pose == pose || !pose->kind) && seen[to].prim == seen[from].prim && seen[to].texture == seen[from].texture; to++) {
            const MeshStatic *e = seen[to].batch;
            item.part[to - from] = (GsMeshPart){e->vertex, e->index, e->indices};
            indices += e->indices;
        }
        item.h.flags = GS_MESH_STATIC | GS_MESH_PARTS | (prog->backface ? 0 : GS_MESH_TWO_SIDED) | (seen[from].texture ? GS_MESH_TEXTURE : 0);
        item.h.prim = (seen[from].prim & (prog->st == MESH_ST_SPRITES ? ~0x107u : ~7u)) | 4; item.h.indices = indices; item.p.count = to - from;
        if (seen[from].texture) memcpy(item.h.ad, d->texture[(seen[from].texture - 1) / 3], 48);
        graphics_gif_feed(GS_PATH_MESH, (const uint32_t *)&item, (unsigned)((const uint32_t *)&item.part[to - from] - (const uint32_t *)&item));
    }
    return 1;
}

static void node_as_packet(const DrawNode *d, const uint32_t *words)
{
    static const uint16_t setup[] = {0x0078, 0x1638, 0x07F0, 0x06F0, 0x17E0, 0x1050, 0x12F0, 0x1430, [12] = 0x28D0, 0x2C20, 0x2B10, 0x2738};   /* mesh_programs' */
    static ps2_q128 low[BLOCK_LOW];
    ps2_q128 *m = (ps2_q128 *)data_mem(1);
    Vif *v = &vif[1];
    const unsigned at = setup[d->kind & 0xFF], textures = d->kind >> 8 & 0xFF;
    vita_node_counts[2]++;
    memcpy(low, m, sizeof low);
    ps2_q128 kept[6];
    memset(m[20].w, 0, 16);
    if (node_lit(d->kind)) node_light(d, m, kept, 0);
    memcpy(m[0].w, d->object, 64);
    memcpy(m[4].w, d->offset, 16); memcpy(m[5].w, d->colour, 16);
    memcpy(m[150].w, d->texture, textures * 48);
    const uint32_t clamp[8] = {0x8001, 0x10000000, 14, 0, d->clamp[0], d->clamp[1], d->clamp[2], d->clamp[3]};
    graphics_gif_feed(2, clamp, 8);
    if (d->kind >> 24) {   /* they stay: every one that needs bones brings them */
        const uint32_t bones = 0x6C000358u | (d->kind >> 24) * 4 << 16;
        vif_block_source = 0;
        vif_words(v, &bones, 1);
        vif_words(v, node_bones_at(d), (d->kind >> 24) * 16);
    }
    v->code = (uint32_t)MSCALF << 24 | at / 8; v->tpc = at / 8;
    graphics_provenance.program = at;
    run_micro(v, at);
    vif_block_source = d->at; vif_block_by_address = 1;
    if (!block_feed(v, words, d->words)) vif_words(v, words, d->words);
    if (node_lit(d->kind)) node_light(d, m, kept, 1);
    memcpy(m, low, sizeof low);
}

static void node_one(const DrawNode *d)
{
    extern unsigned vita_pictures_shown;
    const uint32_t *words = (const uint32_t *)GUEST(d->at);
    BlockSource *s = block_source(d->at, d->words);
    if (d->kind >> 24) kick(NULL, 0x6C);   /* the program 0030 between the bones and the part: the packet there, an empty one */
    const uint32_t registers = d->kind >> 16 & 0xFF;
    if (registers) graphics_gif_feed(2, d->texture[d->kind >> 8 & 0xFF][0], registers * 4);   /* seen or not */
    block_now = __atomic_load_n(&vita_pictures_shown, __ATOMIC_RELAXED);
    if (s->at == d->at && s->words == d->words && s->store == block_store && block_emptied == vita_static_counts[3] &&
        atomic_load_explicit(&s->direct, memory_order_relaxed) == node_wants(d->kind)) {
        const BlockKept *k = &block_kept[s->kept];
        uint32_t hash[2];
        block_source_hash(s, words, d->words, BLOCK_REST, hash);
        int changed = hash[0] != s->hash[0] || hash[1] != s->hash[1];
        for (uint32_t i = 0; i + 1 < k->runs && !changed; i++) {   /* another mesh in its place: its programs are elsewhere */
            const BlockRun *r = &block_runs[k->run + i];
            if (i + 3 < k->runs) __builtin_prefetch(words + r[2].at);
            changed = words[r->at] != r->code;
        }
        if (changed) {   /* its words may be half written: this picture goes without it, as in block_look */
            vita_block_counts[7]++;
            atomic_store_explicit(&s->state, SOURCE_COPIED, memory_order_release);
            return;
        }
        if (node_draw(d, k)) return;
    }
    node_as_packet(d, words);
}

/* The VU thread: a node from the queue, or the parts of one. */
void vita_node(const uint32_t *item, uint32_t count)
{
    for (const uint32_t *const end = item + count; item < end;) {
        const DrawNode *d = (const DrawNode *)item;
        item = node_bones_at(d) + (d->kind >> 24) * 16;
        node_one(d);
    }
}
