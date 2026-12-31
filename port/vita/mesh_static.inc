/* The Vita's static meshes (finding 299), included by port/hle/vu1_mesh.inc: nearly every batch of a picture has
   the strip and the pool it had in the last one, under another matrix. The second time one comes its vertices are
   kept in GPU memory, as the pool and the strip give them; from then on the queue gets a GsMeshObject, the batch's
   box says whether it is seen, and the shader does the loop's maths, the cut at the near bound too (DHD_VITA_NEAR=0:
   mesh_build's). The lit loops and the highlight go with their passes, below (MeshPose). The environment loops and a
   batch that changes every picture stay with mesh_build. */
enum { STATIC_SETS = 1024, STATIC_WAYS = 16, STATIC_INDICES = 2 << 20 };
typedef struct {
    uint32_t key[4];
    uint32_t vertex, index;
    uint16_t indices;
    uint8_t state;            /* 0 free, 1 seen once, 2 kept, 3 not to be kept */
    uint8_t board, size;      /* faces the camera (mesh_board_keep): a MESH_ST_ of the loop's, or 0; a sprite's texture, TW | TH << 4 */
    float centre[3], half[3];
} MeshStatic;
static MeshStatic *mesh_statics;

unsigned vita_static_counts[7];            /* sent, kept, unseen, times emptied; poses sent, kept, given up: gxm_render.c's log */
unsigned vita_built[3];                    /* batches the CPU builds, their vertices, those of the lit loops */

#include "mesh_pose.inc"
extern GsMeshVertex *vita_static_vertices;   /* gxm_render.c, once it has them */
uint16_t *vita_static_indices;

static int block_owes_any(unsigned first, unsigned count);
static void blocks_settle(void);
/* The batch's strip and pool entries in four words, whichever of the five prelit loops draws it: the game changes the
   loop with the object's place and light. A posed batch: its strip and its pose. The pool entries it names, in *entries. */
static void mesh_static_key(const ps2_q128 *m, unsigned base, unsigned n, const MeshPose *pose, uint32_t key[4], unsigned *entries)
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
    if (pose) {
        a = veorq_u32(vmlaq_u32(vld1q_u32(pose->key), a, by), vdupq_n_u32(pose->kind + 1));
        if (*entries > pose->entries && *entries <= mesh_reach) {   /* a part before's entries: the pose's key has not got them */
            if (block_owes_any(181 + pose->entries, *entries - pose->entries) || block_owes_any(373 + pose->entries, *entries - pose->entries)) blocks_settle();
            for (unsigned k = pose->entries; k < *entries; k++) {
                b = vmlaq_u32(vandq_u32(vld1q_u32(m[181 + k].w), place), b, by);
                c = vmlaq_u32(vandq_u32(vld1q_u32(m[373 + k].w), place), c, by);
            }
        }
    }
    else for (unsigned k = 0; k < *entries && 181 + k < 1024; k++) {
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

static uint32_t static_vertices, static_indices;   /* in use, from the half's start */
static unsigned static_half;
enum { HALF_VERTICES = VITA_STATIC_VERTICES / 2 / 3 * 3, HALF_INDICES = STATIC_INDICES / 2 };

/* The half in use is full: all are forgotten and the other half is written. The pictures still being drawn have theirs
   in the full one, which stays as it is until the other fills, thousands of batches later (written over at once, the
   ground was gone for two or three pictures). */
static void mesh_static_empty(void)
{
    memset(mesh_statics, 0, STATIC_SETS * STATIC_WAYS * sizeof *mesh_statics);
    if (mesh_poses) memset(mesh_poses, 0, POSES * sizeof *mesh_poses);
    static_vertices = static_indices = 0;
    static_half ^= 1;
    vita_static_counts[3]++;
}

/* Room for so many more; when there is none, all but e (and its pose) are forgotten. */
static void mesh_static_room(MeshStatic *e, MeshPose *pose, unsigned vertices, unsigned indices)
{
    if (static_vertices + vertices <= HALF_VERTICES && static_indices + indices <= HALF_INDICES) return;
    const MeshStatic now = *e;
    MeshPose posed;
    if (pose) posed = *pose;
    mesh_static_empty();
    *e = now;
    if (pose) *pose = posed;
}

/* The trees (28E0, mesh_build_trees) and the sprites (2CE0, 2BC0): quads that always face the camera. Each vertex is its point of the object
   and, in uz and w, how far to the side and down of it, which the shader adds in clip space (GS_MESH_LEAN). The loops drop a quad when a
   corner is past the guard band or before the near bound; here the GPU cuts it. The sizes are the loops' own LOIs. */
static void mesh_board_size(const MeshProgram *prog, float size[2])
{
    const unsigned at = prog->st == MESH_ST_TREES ? 0x2938 : prog->vi13 == 0x586 ? 0x2C60 : 0x2B50;
    memcpy(&size[0], (const uint8_t *)micro(1) + at, 4);
    memcpy(&size[1], (const uint8_t *)micro(1) + at + 0x20, 4);
}
/* TW and TH of a TEX0: a sprite's texture coordinates are texels, kept as parts of the texture. */
static inline unsigned mesh_tex_size(const uint32_t tex0[2]) { return (tex0[0] >> 26 & 15) | (tex0[0] >> 30 | (tex0[1] & 3) << 2) << 4; }
/* The loops read some of a quad's qwords: the others are where they write, and hold what was there before. */
static inline int mesh_board_reads(int st, unsigned row) { return st == MESH_ST_TREES ? 0x147 >> row % 12 & 1 : row % 6 < 4; }
static unsigned mesh_board_tex;   /* the last batch's that brought one */
static void mesh_board_key(const ps2_q128 *m, unsigned base, unsigned rows, const MeshProgram *prog, uint32_t key[4])
{
    const uint32x4_t by = vdupq_n_u32(0x01000193u);
    float size[2];
    mesh_board_size(prog, size);
    uint32x4_t a = {rows, (uint32_t)prog->st, prog->st == MESH_ST_SPRITES ? mesh_board_tex : 0, 1}, b = vreinterpretq_u32_f32(vcombine_f32(vld1_f32(size), vdup_n_f32(0)));
    for (unsigned k = 0; k < rows; k++) {
        if (!mesh_board_reads(prog->st, k)) continue;
        const uint32x4_t next = vmlaq_u32(vld1q_u32(m[base + 1 + k].w), a, by);
        a = b; b = next;
    }
    a = vmlaq_u32(b, a, by); a = veorq_u32(a, vshrq_n_u32(a, 15)); a = vmlaq_u32(vextq_u32(a, a, 1), a, by);
    vst1q_u32(key, a);
}
static int mesh_board_keep(MeshStatic *e, const ps2_q128 *m, unsigned base, unsigned n, const MeshProgram *prog)
{
    static const uint8_t corner[6] = {0, 1, 2, 1, 2, 3};
    const int trees = prog->st == MESH_ST_TREES;
    const unsigned quads = trees ? n / 4 : n;
    if (trees ? n & 3 : (m[base].w[2] & 0xFFFFFF) != 0x4F3413) return 0;   /* UV RGBAQ XYZF2, UV - XYZF2 */
    const float across = 1.0f / (float)(16 << (mesh_board_tex & 15)), down = 1.0f / (float)(16 << (mesh_board_tex >> 4));
    mesh_static_room(e, NULL, 4 * quads, 6 * quads);
    float size[2];
    mesh_board_size(prog, size);
    e->vertex = static_half * HALF_VERTICES + static_vertices; e->index = static_half * HALF_INDICES + static_indices;
    GsMeshVertex *o = vita_static_vertices + e->vertex;
    uint16_t *list = vita_static_indices + e->index;
    for (unsigned q = 0; q < quads; q++) {
        const ps2_q128 *r = &m[base + 1 + q * (trees ? 12 : 6)], *c = &r[1];
        if ((c->w[0] | c->w[1] | c->w[2] | c->w[3]) > 255) return 0;
        for (unsigned i = 0; i < 4; i++, o++) {
            const unsigned right = i & 1, low = i >> 1;
            const float *p = trees ? r[6 * low].f : r[2].f, side = p[3] * size[0];
            for (unsigned k = 0; k < 4; k++) if (!(p[k] - p[k] == 0)) return 0;
            *o = (GsMeshVertex){.x = p[0], .y = p[1], .z = p[2], .uz = right ? side : -side,
                                .rgba = c->w[0] | c->w[1] << 8 | c->w[2] << 16 | c->w[3] << 24};
            if (trees) {
                const int32_t *st = r[6 * low + 2].sw;
                o->u = (float)st[right * 2] * (1.0f / 4096.0f); o->v = (float)st[right * 2 + 1] * (1.0f / 4096.0f);
            } else {
                o->w = low ? p[3] * size[1] : -p[3] * size[1];
                o->u = (float)(r[right * 3].w[0] & 0x3FFF) * across; o->v = (float)(r[low * 3].w[1] & 0x3FFF) * down;
            }
        }
        for (unsigned i = 0; i < 6; i++) *list++ = (uint16_t)(q * 4 + corner[i]);
    }
    e->indices = (uint16_t)(6 * quads); e->board = (uint8_t)prog->st; e->size = (uint8_t)mesh_board_tex;
    static_vertices += 4 * quads; static_indices += 6 * quads;
    return 1;
}

static uint32_t keep_refused[4];           /* the vertex that the last refusal is about: its place, r[1], r[2]'s word 3, entry */
/* A batch's vertices, triangles and box into e; 0 for a form the shader does not have. */
static int mesh_static_keep(MeshStatic *e, const ps2_q128 *m, unsigned base, unsigned n, MeshPose *pose)
{
    mesh_static_room(e, pose, 2 * n + 3, 3 * n);
    e->board = 0;
    /* a posed vertex takes one and a half of the others' places */
    const uint32_t first = static_half * HALF_VERTICES, vertices = first + (pose ? (static_vertices + 2) / 3 * 3 : static_vertices);
    const uint32_t indices = static_half * HALF_INDICES + static_indices;
    GsMeshVertex *out = vita_static_vertices + vertices;
    uint16_t *list = vita_static_indices + indices;
    const int flip = m[base].w[3] & 0x8000 ? 0 : 1;   /* mesh_build's parity */
    float low[3], high[3];
    unsigned count = 0;
    for (unsigned k = 0; k < n; k++) {
        const ps2_q128 *r = &m[base + 1 + 3 * k];
        const unsigned at = r[0].w[3] & 0xFFFF;
        keep_refused[0] = k; keep_refused[1] = r[1].w[0] | r[1].w[1] | r[1].w[2] | r[1].w[3]; keep_refused[2] = r[2].w[3]; keep_refused[3] = at;
        if ((r[1].w[0] | r[1].w[1] | r[1].w[2] | r[1].w[3]) > 255 || r[2].w[3] & ~0x800000u) return 0;
        const float *p = m[(181 + at) & 1023].f;
        if (pose && at >= (pose->kind ? pose->entries : mesh_reach)) return 0;
        if (pose && at >= pose->entries)
            for (unsigned i = 0; i < 3; i++) if (m[373 + at].sw[i] != (int16_t)m[373 + at].sw[i]) return 0;
        for (unsigned i = 0; i < 3; i++) {
            if (!(p[i] - p[i] == 0)) return 0;
            if (!k || p[i] < low[i]) low[i] = p[i];
            if (!k || p[i] > high[i]) high[i] = p[i];
        }
        const GsMeshVertex v = {p[0], p[1], p[2], 1, r[2].sw[0] / 4096.0f, r[2].sw[1] / 4096.0f, r[2].sw[2] / 4096.0f,
                                r[1].w[0] | r[1].w[1] << 8 | r[1].w[2] << 16 | r[1].w[3] << 24};
        if (!pose) out[k] = v;
        else {
            GsMeshSkinVertex s = {.u = v.u, .v = v.v, .uz = v.uz, .rgba = v.rgba};
            mesh_pose_vertex(&s, pose, m, at);
            ((GsMeshSkinVertex *)out)[k] = s;
        }
        if (k < 2 || r[2].w[3]) continue;
        const int keep_order = !flip == !(k & 1);   /* for the culling loop; the others draw both sides */
        list[count++] = (uint16_t)(keep_order ? k - 2 : k - 1);
        list[count++] = (uint16_t)(keep_order ? k - 1 : k - 2);
        list[count++] = (uint16_t)k;
    }
    for (unsigned i = 0; i < 3; i++) { e->centre[i] = (low[i] + high[i]) / 2; e->half[i] = (high[i] - low[i]) / 2; }
    e->vertex = pose ? vertices / 3 * 2 : vertices; e->index = indices; e->indices = (uint16_t)count;
    static_vertices = vertices - first + (pose ? (3 * n + 1) / 2 : n); static_indices += count;
    return 1;
}

/* ---- the passes ---- */

static int mesh_skins_on(void)
{
    static int on = -1;
    if (on < 0) { const char *s = getenv("DHD_VITA_SKINS"); on = !s || atoi(s); }
    return on && mesh.state == MESH_ON && mesh.mode == MESH_SKIP && __atomic_load_n(&vita_static_vertices, __ATOMIC_ACQUIRE);
}

/* The pool in VU1's memory, once it is really there (mesh_blocks.inc). */
static int block_setup(uint32_t addr, int mscnt);
static MeshPose *mesh_pose_here(unsigned kind)
{
    const unsigned n = vu1.vu0_mem[180].w[3] & 0xFFFF;
    if (block_owes_any(181, n) || (!(kind & POSE_PLAIN) && block_owes_any(373, n))) blocks_settle();
    return mesh_pose_find(vu1.vu0_mem, kind);
}

/* The five prelit loops, whose batches may be posed as well. */
static int mesh_program_index(unsigned vi13);
static int mesh_pose_plain(unsigned vi13)
{
    const int p = mesh_program_index(vi13);
    return p >= 0 && p < 5 && (mesh.enabled >> p & 1);
}
/* The pose of the batch at hand: a prelit loop has one only after a pass with bones. */
static inline MeshPose *mesh_pose_of(const MeshProgram *prog)
{
    return prog->colour >= MESH_COLOUR_LIT_D5 || (mesh_posed && mesh_posed->kind && prog->st <= MESH_ST_OFFSET) ? mesh_posed : NULL;
}

/* A pass over a pool, before the VU would run it: 1 when the shader does it. */
static int mesh_pose_pass(unsigned addr, int mscnt)
{
    if (mscnt) return 0;
    if ((addr == 0x30 || addr == 0x50) && mesh_overlay_b()) return 0;   /* kicks a GIF packet below the pool */
    mesh_posed = NULL;
    if ((addr != 0 && addr != 0x10 && addr != 0x20 && addr != 0x40) || !mesh_skins_on() || !mesh_overlay_b() ||
        !((vu1.vi[13] == 0x20C && mesh.enabled & 1 << 5) || (vu1.vi[13] == 0x260 && mesh.enabled & 1 << 6) ||
          (addr != 0x40 && mesh_pose_plain(vu1.vi[13])))) {
        if (addr != 0x1CB0 && addr != 0x1040 && !block_setup(addr, mscnt)) mesh_reach = 0;   /* (a loop or its setup leaves the pool as it is) */
        return 0;
    }
    const unsigned kind = addr == 0x40 ? POSE_NONE : addr ? POSE_THREE : POSE_ONE;
    MeshPose *e = block_pose ? block_pose : mesh_pose_here(kind | (mesh_pose_plain(vu1.vi[13]) ? POSE_PLAIN : 0));
    if (!e || e->state != 1) { mesh_reach = 0; return 0; }
    int owes = 0;
    for (unsigned i = 0; i < e->bones; i++) owes |= block_owes_any(856 + 4 * e->from[i], 4);
    if (owes) blocks_settle();
    mesh_pose_take(e, vu1.vu0_mem);
    vu1.vi[2] = vu1.vi[14] = 0x238;   /* the pass's end (0580, 06D0, 12D0) */
    vu1.vu0_ctrl[10] = kind == POSE_NONE ? 0x12E0 : kind == POSE_ONE ? 0x6E0 : 0x590;
    return 1;
}

/* The box under the loop's matrix: 0 beside the picture or behind the eye, 1 in front of the near bound, 2 across it.
   The picture's edges as mesh_positions_neon has them. Kept pure NEON (no VFP inside the loop) to avoid A9 pipeline flushes. */
static int mesh_static_seen(const MeshStatic *e, const ps2_q128 *matrix, const float clip[4])
{
    const float32x2_t high = {2048 + 328, 2048 + 120}, low = {2048 - 328, 2048 - 120};
    const float32x4_t m0 = vld1q_f32(matrix[0].f), m1 = vld1q_f32(matrix[1].f),
                      m2 = vld1q_f32(matrix[2].f), m3 = vld1q_f32(matrix[3].f);
    const float32x2_t w0 = vdup_lane_f32(vget_high_f32(m0), 1), w1 = vdup_lane_f32(vget_high_f32(m1), 1),
                      w2 = vdup_lane_f32(vget_high_f32(m2), 1), w3 = vdup_lane_f32(vget_high_f32(m3), 1);
    const float32x2_t xy0 = vget_low_f32(m0), xy1 = vget_low_f32(m1), xy2 = vget_low_f32(m2), xy3 = vget_low_f32(m3);
    const float32x4_t s0 = vcombine_f32(vsub_f32(xy0, vmul_f32(high, w0)), vsub_f32(vmul_f32(low, w0), xy0));
    const float32x4_t s1 = vcombine_f32(vsub_f32(xy1, vmul_f32(high, w1)), vsub_f32(vmul_f32(low, w1), xy1));
    const float32x4_t s2 = vcombine_f32(vsub_f32(xy2, vmul_f32(high, w2)), vsub_f32(vmul_f32(low, w2), xy2));
    const float32x4_t s3 = vcombine_f32(vsub_f32(xy3, vmul_f32(high, w3)), vsub_f32(vmul_f32(low, w3), xy3));
    const float32x2_t c01 = vld1_f32(e->centre), h01 = vld1_f32(e->half);
    const float32x2_t c2_1 = {e->centre[2], 1.0f}, h2_0 = {e->half[2], 0.0f};
    float32x4_t off = vmlaq_lane_f32(s3, s0, c01, 0);
    off = vmlaq_lane_f32(off, s1, c01, 1);
    off = vmlaq_lane_f32(off, s2, c2_1, 0);
    float32x4_t reach = vmulq_lane_f32(vabsq_f32(s0), h01, 0);
    reach = vmlaq_lane_f32(reach, vabsq_f32(s1), h01, 1);
    reach = vmlaq_lane_f32(reach, vabsq_f32(s2), h2_0, 0);
    /* a side the whole box is past: off - reach > 0, so reach - off has its sign bit */
    const uint32x4_t past = vshrq_n_u32(vreinterpretq_u32_f32(vsubq_f32(reach, off)), 31);
    const uint32x2_t any = vorr_u32(vget_low_u32(past), vget_high_u32(past));
    if (vget_lane_u32(any, 0) | vget_lane_u32(any, 1)) return 0;
    const float32x4_t mw = vcombine_f32(vzip_f32(vget_high_f32(m0), vget_high_f32(m1)).val[1],
                                        vzip_f32(vget_high_f32(m2), vget_high_f32(m3)).val[1]);
    const float32x4_t wp = vmulq_f32(mw, vcombine_f32(c01, c2_1));
    const float32x4_t dp = vmulq_f32(vabsq_f32(mw), vcombine_f32(h01, h2_0));
    const float32x2_t wd = vpadd_f32(vadd_f32(vget_low_f32(wp), vget_high_f32(wp)),
                                     vadd_f32(vget_low_f32(dp), vget_high_f32(dp)));
    const float w = vget_lane_f32(wd, 0), depth = vget_lane_f32(wd, 1);
    if (w + depth <= 0) return 0;
    const float near_bound = -fabsf(clip[3]) - clip[2];
    return w - depth > 0 && w - depth >= near_bound ? 1 : 2;
}

static MeshStatic *block_batch, *mesh_static_last;   /* mesh_blocks.inc: the batch when already known; the last one's */
static unsigned mesh_static_base;
static void block_break(void);
static int mesh_static_draw(MeshStatic *e, const MeshProgram *prog, const ps2_q128 *m, unsigned base, unsigned n);

/* A batch of a posed pool that the shader does not have: this picture goes without it, the next ones have the pass from
   the VU again (which could not run it now: the pool's batches lie over its bones). */
static int mesh_pose_drop(void)
{
    const uint32_t *h = vu1.vu0_mem[vu1.vi[2] & 1023].w;
    if (vita_static_counts[6]++ < 8)
        hle_log("vita: a pool of %u entries is the VU's again: loop %s, batch at %X: %08X %08X %08X %08X, vertex %u: %X %X %u\n", mesh_posed->entries,
                mesh_programs[mesh.object].name, vu1.vi[2] & 1023, h[0], h[1], h[2], h[3], keep_refused[0], keep_refused[1], keep_refused[2], keep_refused[3]);
    mesh_posed->state = 2;
    return 1;
}

/* The VU thread: the batch as an object in the queue; 0 when it has to be built. */
static int mesh_static_send(unsigned addr)
{
    static int on = -1;
    if (on < 0) on = !getenv("DHD_VITA_NO_STATIC");
    const MeshProgram *prog = &mesh_programs[mesh.object];
    const ps2_q128 *m = vu1.vu0_mem;
    const unsigned base = vu1.vi[2] & 1023, n = m[base].w[0] & 0x7FFF;
    if (prog->colour == MESH_COLOUR_HIGHLIGHT && addr == 0x1CB0 && on && mesh_skins_on()) {   /* no pass: its first batch */
        MeshPose *e = block_pose ? block_pose : mesh_pose_here(POSE_NONE);
        mesh_posed = NULL;   /* (the last pass's, of another pool) */
        if (e && e->state == 1) mesh_pose_take(e, m);
    }
    MeshPose *pose = prog->colour <= MESH_COLOUR_HIGHLIGHT ? mesh_pose_of(prog) : NULL;
    const int board = prog->st == MESH_ST_TREES || prog->st == MESH_ST_SPRITES;
    const unsigned rows = prog->st == MESH_ST_SPRITES ? 6 * n : 3 * n;
    static int has_verts;
    if (!has_verts && __atomic_load_n(&vita_static_vertices, __ATOMIC_ACQUIRE)) has_verts = 1;
    if (!on || mesh.mode != MESH_SKIP || (!pose && prog->colour != MESH_COLOUR_SCALED && prog->colour != MESH_COLOUR_RAW) ||
        (prog->st > MESH_ST_OFFSET && !board) || prog->ortho || prog->tag_loi || n < (board ? 1 : 3) || n > GS_MESH_MAX_VERTICES || base + 1 + rows > 1024 ||
        !has_verts) {
        if (pose) return mesh_pose_drop();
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
        if (pose) return mesh_pose_drop();
        block_break();
        return 0;
    }
    uint32_t key[4];
    unsigned entries = 1;
    if (prog->st == MESH_ST_SPRITES && m[base].w[3] & 0x7FFF) mesh_board_tex = mesh_tex_size(m[(149 + (m[base].w[3] & 0x7FFF)) & 1023].w);
    if (board) mesh_board_key(m, base, rows, prog, key);
    else mesh_static_key(m, base, n, pose, key, &entries);
    MeshStatic *set = &mesh_statics[(key[0] ^ key[0] >> 16) % STATIC_SETS * STATIC_WAYS], *e = NULL, *room = NULL;
    for (unsigned i = 0; i < STATIC_WAYS && !e; i++) {
        if (set[i].state && set[i].key[0] == key[0] && set[i].key[1] == key[1] &&
            set[i].key[2] == key[2] && set[i].key[3] == key[3]) e = &set[i];
        else if (!room && !set[i].state) room = &set[i];
    }
    if (!e) {   /* the first time: only its key, in a free place or one of a batch not kept */
        static unsigned turn;
        for (unsigned i = 0; i < STATIC_WAYS && !room; i++, turn++)
            if (set[turn % STATIC_WAYS].state != 2) room = &set[turn % STATIC_WAYS];
        if (room) { memcpy(room->key, key, sizeof key); room->state = 1; }
        if (!pose || !room) return pose ? mesh_pose_drop() : 0;
        e = room;   /* a posed one at once: the VU has not made its vertices */
    }
    if (e->state == 1) {
        e->state = (board ? mesh_board_keep(e, m, base, n, prog) : 181 + entries <= 1024 && mesh_static_keep(e, m, base, n, pose)) ? 2 : 3;
        if (board && e->state == 3) {
            static unsigned said;
            if (said++ < 4) hle_log("vita: a batch of %s is not kept: %08X %08X %08X %08X\n", prog->name, m[base].w[0], m[base].w[1], m[base].w[2], m[base].w[3]);
        }
        vita_static_counts[1] += e->state == 2;
    }
    if (e->state != 2) return pose ? mesh_pose_drop() : 0;
    mesh_static_last = e; mesh_static_base = base;
    if (mesh_static_draw(e, prog, m, base, n)) return 1;
    return pose ? mesh_pose_drop() : 0;
}

static int mesh_static_draw(MeshStatic *e, const MeshProgram *prog, const ps2_q128 *m, unsigned base, unsigned n)
{
    static MeshCounts counts;
    static struct { GsMeshHeader h; GsMeshObject o; } item;
    MeshInput in = {.vf = vu1.vf, .memory = vu1.vu0_mem, .base = base, .object = mesh.object, .count = &counts};
    if (prog->colour == MESH_COLOUR_SCALED) {
        /* Integer IEEE >= 0.0f check (avoids GCC's scalar VFP lowering of vcgeq_f32 on ARMv7). */
        const uint32_t *tw = vu1.vf[31].w;
        for (unsigned i = 0; i < 4; i++)
            if (tw[i] > 0x7F800000u && tw[i] != 0x80000000u) return 0;
        memcpy(item.o.tint, tw, 16);
    }
    if (!mesh_header(&in, prog, &item.h)) return 0;
    if (e->board == MESH_ST_SPRITES && item.h.flags & GS_MESH_TEXTURE && mesh_tex_size(item.h.ad[0]) != e->size) return 0;
    const MeshPose *pose = mesh_pose_of(prog);
    const int seen = e->board || (pose && pose->kind) ? 2 : mesh_static_seen(e, &vu1.vf[1], item.h.clip);   /* a posed one's box is not known */
    static int near_cut = -1;
    if (near_cut < 0) { const char *s = getenv("DHD_VITA_NEAR"); near_cut = !s || atoi(s); }
    if (seen == 2 && !pose && !e->board && (!near_cut || !prog->clip)) return 0;   /* (without CLIP the VU kicks it as it comes) */
    unsigned words = sizeof item.h / 4;
    if (seen && e->indices) {
        item.h.flags |= GS_MESH_STATIC;
        item.h.indices = e->indices;
        memcpy(item.o.matrix, &vu1.vf[1], sizeof item.o.matrix);
        if (prog->colour != MESH_COLOUR_SCALED) for (unsigned i = 0; i < 4; i++) item.o.tint[i] = 1;
        item.o.skin = pose ? mesh_posed_skin + 1 : e->board ? GS_MESH_LEAN : 0;
        /* (the loop leaves a strip's first vertex without the offset: not kept here) */
        for (unsigned i = 0; i < 2; i++) item.o.shift[i] = prog->st == MESH_ST_UV || e->board ? 0 : vu1.vf[19].f[i];
        item.o.vertex = e->vertex; item.o.index = e->index;
        words = sizeof item / 4;
    } else vita_static_counts[2]++;
    vita_static_counts[0]++;
    if (prog->backface) vu1.vf[6].f[0] = !(m[base].w[3] & 0x8000) == !(n & 1) ? -1.0f : 1.0f;   /* as mesh_build leaves it */
    graphics_gif_feed(GS_PATH_MESH, (const uint32_t *)&item, words);
    return 1;
}
