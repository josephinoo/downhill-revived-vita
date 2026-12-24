/* The Vita's static meshes (finding 299), included by port/hle/vu1_mesh.inc: nearly every batch of a picture has
   the strip and the pool it had in the last one, under another matrix. The second time one comes its vertices are
   kept in GPU memory, as the pool and the strip give them; from then on the queue gets a GsMeshObject, the batch's
   box says whether it is seen, and the shader does the loop's maths, the cut at the near bound too (DHD_VITA_NEAR=0:
   mesh_build's). The lit, highlighted and environment loops and a batch that changes every picture stay with
   mesh_build. */
enum { STATIC_SETS = 1024, STATIC_WAYS = 16, STATIC_INDICES = 1 << 20 };
typedef struct {
    uint32_t key[4];
    uint32_t vertex, index;
    uint16_t indices;
    uint8_t state;            /* 0 free, 1 seen once, 2 kept, 3 not to be kept */
    float centre[3], half[3];
} MeshStatic;
static MeshStatic *mesh_statics;
extern GsMeshVertex *vita_static_vertices;   /* gl_render.c, once it has them */
uint16_t *vita_static_indices;
unsigned vita_static_counts[4];            /* sent, kept, unseen, times emptied: gl_render.c's log */

/* The batch's strip and pool entries in four words, whichever of the five prelit loops draws it: the game changes the
   loop with the object's place and light. The pool entries it names, in *entries. */
static void mesh_static_key(const ps2_q128 *m, unsigned base, unsigned n, uint32_t key[4], unsigned *entries)
{
    const uint32x4_t index = {0, 0, 0, 0xFFFF}, place = {~0u, ~0u, ~0u, 0}, by = vdupq_n_u32(0x01000193u);
    uint32x4_t a = {n, 0, m[base].w[3] & 0x8000, 1}, b = vdupq_n_u32(2), c = vdupq_n_u32(3), most = vdupq_n_u32(0);
    for (unsigned k = 0; k < n; k++) {
        const uint32_t *r = m[base + 1 + 3 * k].w;
        const uint32x4_t at = vandq_u32(vld1q_u32(r), index);
        most = vmaxq_u32(most, at);
        a = vmlaq_u32(at, a, by); b = vmlaq_u32(vld1q_u32(r + 4), b, by); c = vmlaq_u32(vld1q_u32(r + 8), c, by);
    }
    *entries = vgetq_lane_u32(most, 3) + 1;
    for (unsigned k = 0; k < *entries && 181 + k < 1024; k++) {
        /* a different start for each of three chains, so the adds do not wait for each other */
        const uint32x4_t p = vandq_u32(vld1q_u32(m[181 + k].w), place);
        const uint32x4_t next = vmlaq_u32(p, a, by);
        a = b; b = c; c = next;
    }
    a = vmlaq_u32(b, a, by); a = vmlaq_u32(c, a, by);
    a = veorq_u32(a, vshrq_n_u32(a, 15));
    a = vmlaq_u32(vextq_u32(a, a, 1), a, by);   /* every word from two lanes */
    vst1q_u32(key, a);
}

/* A batch's vertices, triangles and box into e; 0 for a form the shader does not have. */
static int mesh_static_keep(MeshStatic *e, const ps2_q128 *m, unsigned base, unsigned n)
{
    static uint32_t vertices, indices;
    if (vertices + n > VITA_STATIC_VERTICES || indices + 3 * n > STATIC_INDICES) {
        /* shortcut: all of them go at once and the pictures still being drawn may show wrong meshes for a moment;
           halves, if the log counts this in play */
        const MeshStatic now = *e;
        memset(mesh_statics, 0, STATIC_SETS * STATIC_WAYS * sizeof *mesh_statics);
        vertices = indices = 0;
        *e = now;
        vita_static_counts[3]++;
    }
    GsMeshVertex *out = vita_static_vertices + vertices;
    uint16_t *list = vita_static_indices + indices;
    const int flip = m[base].w[3] & 0x8000 ? 0 : 1;   /* mesh_build's parity */
    float low[3], high[3];
    unsigned count = 0;
    for (unsigned k = 0; k < n; k++) {
        const ps2_q128 *r = &m[base + 1 + 3 * k];
        if ((r[1].w[0] | r[1].w[1] | r[1].w[2] | r[1].w[3]) > 255 || r[2].w[3] & ~0x800000u) return 0;
        const float *p = m[(181 + (r[0].w[3] & 0xFFFF)) & 1023].f;
        for (unsigned i = 0; i < 3; i++) {
            if (!(p[i] - p[i] == 0)) return 0;
            if (!k || p[i] < low[i]) low[i] = p[i];
            if (!k || p[i] > high[i]) high[i] = p[i];
        }
        out[k] = (GsMeshVertex){p[0], p[1], p[2], 1, r[2].sw[0] / 4096.0f, r[2].sw[1] / 4096.0f, r[2].sw[2] / 4096.0f,
                              r[1].w[0] | r[1].w[1] << 8 | r[1].w[2] << 16 | r[1].w[3] << 24};
        if (k < 2 || r[2].w[3]) continue;
        const int keep_order = !flip == !(k & 1);   /* for the culling loop; the others draw both sides */
        list[count++] = (uint16_t)(keep_order ? k - 2 : k - 1);
        list[count++] = (uint16_t)(keep_order ? k - 1 : k - 2);
        list[count++] = (uint16_t)k;
    }
    for (unsigned i = 0; i < 3; i++) { e->centre[i] = (low[i] + high[i]) / 2; e->half[i] = (high[i] - low[i]) / 2; }
    e->vertex = vertices; e->index = indices; e->indices = (uint16_t)count;
    vertices += n; indices += count;
    return 1;
}

/* The box under the loop's matrix: 0 beside the picture or behind the eye, 1 in front of the near bound, 2 across it.
   The picture's edges as mesh_positions_neon has them. */
static int mesh_static_seen(const MeshStatic *e, const ps2_q128 *matrix, const float clip[4])
{
    const float32x2_t high = {2048 + 328, 2048 + 120}, low = {2048 - 328, 2048 - 120};
    float32x4_t off = vdupq_n_f32(0), reach = off;
    float w = matrix[3].f[3], depth = 0;
    for (unsigned j = 0; j < 4; j++) {
        const float32x2_t xy = vld1_f32(matrix[j].f), ww = vdup_n_f32(matrix[j].f[3]);
        const float32x4_t side = vcombine_f32(vsub_f32(xy, vmul_f32(high, ww)), vsub_f32(vmul_f32(low, ww), xy));
        if (j == 3) { off = vaddq_f32(off, side); break; }
        off = vmlaq_n_f32(off, side, e->centre[j]);
        reach = vmlaq_n_f32(reach, vabsq_f32(side), e->half[j]);
        w += matrix[j].f[3] * e->centre[j];
        depth += fabsf(matrix[j].f[3]) * e->half[j];
    }
    /* a side the whole box is past: off - reach > 0, so reach - off has its sign bit */
    const uint32x4_t past = vshrq_n_u32(vreinterpretq_u32_f32(vsubq_f32(reach, off)), 31);
    const uint32x2_t any = vorr_u32(vget_low_u32(past), vget_high_u32(past));
    if ((vget_lane_u32(any, 0) | vget_lane_u32(any, 1)) || w + depth <= 0) return 0;
    const float near_bound = -fabsf(clip[3]) - clip[2];
    return w - depth > 0 && w - depth >= near_bound ? 1 : 2;
}

static MeshStatic *block_batch, *mesh_static_last;   /* mesh_blocks.inc: the batch when already known; the last one's */
static unsigned mesh_static_base;
static void block_break(void);
static int mesh_static_draw(MeshStatic *e, const MeshProgram *prog, const ps2_q128 *m, unsigned base, unsigned n);

/* The VU thread: the batch as an object in the queue; 0 when it has to be built. */
static int mesh_static_send(void)
{
    static int on = -1;
    if (on < 0) on = !getenv("DHD_VITA_NO_STATIC");
    const MeshProgram *prog = &mesh_programs[mesh.object];
    const ps2_q128 *m = vu1.vu0_mem;
    const unsigned base = vu1.vi[2] & 1023, n = m[base].w[0] & 0x7FFF;
    if (!on || mesh.mode != MESH_SKIP || (prog->colour != MESH_COLOUR_SCALED && prog->colour != MESH_COLOUR_RAW) ||
        prog->st > MESH_ST_OFFSET || prog->ortho || prog->tag_loi || n < 3 || n > GS_MESH_MAX_VERTICES || base + 1 + 3 * n > 1024 ||
        !__atomic_load_n(&vita_static_vertices, __ATOMIC_ACQUIRE)) {
        if (block_batch) block_break();
        return 0;
    }
    if (!mesh_statics) {
        mesh_statics = calloc(STATIC_SETS * STATIC_WAYS, sizeof *mesh_statics);
        vita_static_indices = malloc(STATIC_INDICES * sizeof *vita_static_indices);
        if (!mesh_statics || !vita_static_indices) { on = 0; return 0; }
    }
    if (block_batch) {
        if (mesh_static_draw(block_batch, prog, m, base, n)) return 1;
        block_break();
        return 0;
    }
    uint32_t key[4];
    unsigned entries;
    mesh_static_key(m, base, n, key, &entries);
    MeshStatic *set = &mesh_statics[(key[0] ^ key[0] >> 16) % STATIC_SETS * STATIC_WAYS], *e = NULL, *room = NULL;
    for (unsigned i = 0; i < STATIC_WAYS && !e; i++) {
        if (set[i].state && !memcmp(set[i].key, key, sizeof key)) e = &set[i];
        else if (!room && !set[i].state) room = &set[i];
    }
    if (!e) {   /* the first time: only its key, in a free place or one of a batch not kept */
        static unsigned turn;
        for (unsigned i = 0; i < STATIC_WAYS && !room; i++, turn++)
            if (set[turn % STATIC_WAYS].state != 2) room = &set[turn % STATIC_WAYS];
        if (room) { memcpy(room->key, key, sizeof key); room->state = 1; }
        return 0;
    }
    if (e->state == 1) {
        e->state = 181 + entries <= 1024 && mesh_static_keep(e, m, base, n) ? 2 : 3;
        vita_static_counts[1] += e->state == 2;
    }
    if (e->state != 2) return 0;
    mesh_static_last = e; mesh_static_base = base;
    return mesh_static_draw(e, prog, m, base, n);
}

static int mesh_static_draw(MeshStatic *e, const MeshProgram *prog, const ps2_q128 *m, unsigned base, unsigned n)
{
    static MeshCounts counts;
    static struct { GsMeshHeader h; GsMeshObject o; } item;
    MeshInput in = {.vf = vu1.vf, .memory = vu1.vu0_mem, .base = base, .object = mesh.object, .count = &counts};
    if (prog->colour == MESH_COLOUR_SCALED)
        for (unsigned i = 0; i < 4; i++) if (!((item.o.tint[i] = vu1.vf[31].f[i]) >= 0)) return 0;
    if (!mesh_header(&in, prog, &item.h)) return 0;
    const int seen = mesh_static_seen(e, &vu1.vf[1], item.h.clip);
    static int near_cut = -1;
    if (near_cut < 0) { const char *s = getenv("DHD_VITA_NEAR"); near_cut = !s || atoi(s); }
    if (seen == 2 && (!near_cut || !prog->clip)) return 0;   /* (without CLIP the VU kicks it as it comes) */
    unsigned words = sizeof item.h / 4;
    if (seen && e->indices) {
        item.h.flags |= GS_MESH_STATIC;
        item.h.indices = e->indices;
        memcpy(item.o.matrix, &vu1.vf[1], sizeof item.o.matrix);
        if (prog->colour == MESH_COLOUR_RAW) for (unsigned i = 0; i < 4; i++) item.o.tint[i] = 1;
        /* (the loop leaves a strip's first vertex without the offset: not kept here) */
        for (unsigned i = 0; i < 2; i++) item.o.shift[i] = prog->st == MESH_ST_UV ? 0 : vu1.vf[19].f[i];
        item.o.vertex = e->vertex; item.o.index = e->index;
        words = sizeof item / 4;
    } else vita_static_counts[2]++;
    vita_static_counts[0]++;
    if (prog->backface) vu1.vf[6].f[0] = !(m[base].w[3] & 0x8000) == !(n & 1) ? -1.0f : 1.0f;   /* as mesh_build leaves it */
    graphics_gif_feed(GS_PATH_MESH, (const uint32_t *)&item, words);
    return 1;
}
