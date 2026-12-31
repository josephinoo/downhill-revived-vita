/* Included by mesh_static.inc and test_skin.c. What overlay B does to a pool before its lit batches: poses it by one to three bones a vertex and lights it (programs
   0000, 0010, 0020), or lights it (0040); the highlight's loop (1510) does its light itself. Those pools and strips
   never change, only the bones and the light: so the vertices are kept too, as the game sends them, and a picture
   sends the bones in use and the light (GsMeshSkin). The shader (shaders/skin_v.cg) does the pass and the loop, and
   the VU runs neither. DHD_VITA_SKINS=0: it does. */
enum { POSES = 4096, POSE_NONE = 0, POSE_ONE = 1, POSE_THREE = 3, POSE_PLAIN = 4 /* with one of those: no light, so the pool comes without normals */, POSE_NO_BONE = 255 };
typedef struct {
    uint32_t key[4];           /* the pool's words, the kind and the count with them */
    uint8_t state;             /* 0 free, 1 good, 2 the VU's: a form the shader does not have */
    uint8_t kind, bones;       /* bones a vertex; bones in use */
    uint8_t plain;             /* POSE_PLAIN or 0 */
    uint16_t entries;
    uint8_t from[GS_MESH_BONES], to[32];   /* a bone in use: its place in data 856 and up; and back (in fours of qwords) */
} MeshPose;
static MeshPose *mesh_poses;
static MeshPose *mesh_posed;   /* the pose of the pass that ran last, for its batches; NULL when the VU ran it */
static uint32_t mesh_posed_skin;
static unsigned mesh_reach;    /* A model of more vertices than a pool holds comes in parts, and the last part's strips use what the parts
                                  before left behind it: the entries lit alike since the first part (POSE_NONE only), 0 when the VU ran a pass */
GsMeshSkin *vita_skins;        /* gxm_render.c reads them */
static MeshPose *block_pose;   /* mesh_blocks.inc: the pose when already known */

/* The pose of the pool in VU1's memory; NULL for one the shader does not have. */
static MeshPose *mesh_pose_find(const ps2_q128 *m, unsigned kind)
{
    const unsigned plain = kind & POSE_PLAIN;   /* 373 and up then holds what another model left */
    const unsigned n = m[180].w[3] & 0xFFFF;   /* the passes count with it (03E8, 0638, 1260) */
    if (n < 1 || n > 192) return NULL;
    if (!mesh_poses) {
        mesh_poses = calloc(POSES, sizeof *mesh_poses);
        vita_skins = malloc(VITA_SKINS * sizeof *vita_skins);
        if (!mesh_poses || !vita_skins) { free(mesh_poses); mesh_poses = NULL; return NULL; }
    }
    const uint32x4_t by = vdupq_n_u32(0x01000193u), three = {~0u, ~0u, ~0u, 0}, all = kind ? vdupq_n_u32(~0u) : three;
    uint32x4_t a = {n, kind, 0, 1}, b = vdupq_n_u32(2);
    for (unsigned k = 0; k < n; k++) {
        a = vmlaq_u32(vandq_u32(vld1q_u32(m[181 + k].w), all), a, by);
        if (!plain) b = vmlaq_u32(vandq_u32(vld1q_u32(m[373 + k].w), three), b, by);
    }
    a = vmlaq_u32(b, a, by);
    a = veorq_u32(a, vshrq_n_u32(a, 15));
    a = vmlaq_u32(vextq_u32(a, a, 1), a, by);
    uint32_t key[4];
    vst1q_u32(key, a);
    MeshPose *e = NULL;
    for (unsigned i = 0, at = (key[0] ^ key[0] >> 16) % POSES; i < 16 && !e; i++, at = (at + 1) % POSES)
        if (!mesh_poses[at].state || !memcmp(mesh_poses[at].key, key, sizeof key)) e = &mesh_poses[at];
    if (!e) return NULL;
    if (e->state) return e;
    kind &= ~POSE_PLAIN;
    *e = (MeshPose){.kind = (uint8_t)kind, .plain = (uint8_t)plain, .entries = (uint16_t)n, .state = 1};
    memcpy(e->key, key, sizeof key);
    uint32_t used = 0;
    for (unsigned k = 0; k < n; k++) {
        for (unsigned i = 0; i < kind; i++) {
            const unsigned bone = m[181 + k].w[i] & 0x7F;
            if (bone % 4) e->state = 2;
            used |= 1u << bone / 4;
        }
        for (unsigned i = 0; i < 3 && !plain; i++) if (m[373 + k].sw[i] != (int16_t)m[373 + k].sw[i]) e->state = 2;
    }
    for (unsigned i = 0; i < 32; i++) {
        if (!(used >> i & 1)) continue;
        if (e->bones == GS_MESH_BONES) { e->state = 2; break; }
        e->to[i] = e->bones; e->from[e->bones++] = (uint8_t)i;
    }
    vita_static_counts[5]++;
    return e;
}

/* Entry i of a pool as the shader takes it. */
static void mesh_pose_vertex(GsMeshSkinVertex *v, const MeshPose *e, const ps2_q128 *m, unsigned i)
{
    const ps2_q128 *at = &m[181 + i];
    v->x = at->f[0]; v->y = at->f[1]; v->z = at->f[2];
    v->weight[0] = 1; v->weight[1] = 0;
    if (e->kind == POSE_THREE) {   /* 03E8, 0430-04E8: the second weight is the first's fraction of 1/2048 */
        const float fine = at->f[3] * 2048.0f;
        v->weight[0] = at->f[3]; v->weight[1] = fine - (float)(int)fine;
    }
    unsigned lit = i, turned = i;   /* whose normal, and by whose bone (bone[3]) */
    if (e->kind == POSE_ONE) {      /* 0640 is a turn behind itself: the next entry's bone, the ends as they fall */
        const unsigned last = e->entries - 1;
        turned = i < last ? i + 1 : last;
        lit = i == last && last > 1 ? last - 1 : i ? i : last > 0;
    }
    for (unsigned k = 0; k < 4; k++) {
        const uint32_t bone = k < 3 ? at->w[k] : m[181 + turned].w[0];
        v->bone[k] = k < e->kind || (k == 3 && e->kind) ? (uint8_t)(e->to[(bone & 0x7F) / 4] * 4) : 0;
        /* (0640 writes no light for the last but one: next to nothing in the place's whole numbers) */
        v->normal[k] = k < 3 && !e->plain && !(e->kind == POSE_ONE && i + 2 == e->entries) ? (int16_t)m[373 + lit].sw[k] : 0;
    }
}

/* The bones in use (all of them: at bones), the light and the loop's colours, from VU1's memory, for the shader: their place in vita_skins.
   loop: VI13's; scale: VF31. */
static uint32_t mesh_pose_skin(const MeshPose *e, const ps2_q128 *m, unsigned loop, const float *scale, const ps2_q128 *bones)
{
    static uint32_t turn;
    static const float ones[4] = {1, 1, 1, 1};
    const int lit = loop == 0x20C || loop == 0x260, plain = !lit && loop != 0x288;   /* plain: a prelit loop's, posed only */
    const uint32_t place = turn++ % VITA_SKINS;
    GsMeshSkin *s = &vita_skins[place];
    const float32x4_t fixed = vdupq_n_f32(1 / 4096.0f), byte = vdupq_n_f32(1 / 255.0f), d1015 = vld1q_f32(m[1015].f);
    for (unsigned i = 0; i < 3; i++) {
        vst1q_f32(s->light[i], vmulq_f32(vld1q_f32(m[6 + i].f), fixed));   /* the normals' ITOF12 is done here, once */
        vst1q_f32(s->lamp[i], !lit ? vdupq_n_f32(0) : vsetq_lane_f32(0, vmulq_lane_f32(vld1q_f32(m[17 + i].f), vget_high_f32(d1015), 1), 3));
    }
    if (!lit) s->lamp[0][3] = s->lamp[1][3] = 1;   /* 1510: ^16, and the colour without the lamps */
    vst1q_f32(s->tint, vld1q_f32(plain ? (loop == 0x0E0 || loop == 0x2FE ? ones : scale) : loop == 0x288 ? scale : loop == 0x20C ? m[5].f : ones));
    vst1q_f32(s->base, !lit ? vdupq_n_f32(0) : vsetq_lane_f32(0, vmulq_f32(d1015, byte), 3));
    vst1q_f32(s->shine, plain ? vdupq_n_f32(0) : vmulq_f32(vld1q_f32(m[20].f), byte));
    for (unsigned i = 0; i < e->bones; i++) memcpy(s->bones[4 * i], bones[4 * e->from[i]].f, 64);
    if (!e->bones) {
        static const float still[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
        memcpy(s->bones, still, sizeof still);
    }
    s->rows = e->bones ? 4 * e->bones : 4;
    vita_static_counts[4]++;
    return place;
}

/* The same for the pass that would have run: what its batches are drawn with. */
static void mesh_pose_take(MeshPose *e, const ps2_q128 *m)
{
    const GsMeshSkin *s = &vita_skins[mesh_posed_skin = mesh_pose_skin(e, m, vu1.vi[13], vu1.vf[31].f, m + 856)];
    if (e->kind) mesh_reach = 0;
    else {
        static GsMeshSkin before;
        const size_t lit_bytes = offsetof(GsMeshSkin, bones);
        const int alike = !memcmp(&before, s, lit_bytes);
        if (!alike || mesh_reach < e->entries) mesh_reach = e->entries;
        if (!alike) memcpy(&before, s, lit_bytes);
    }
    mesh_posed = e;
}

