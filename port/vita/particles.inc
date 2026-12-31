/* The Vita's particles (finding 299), included by port/hle/vif.c: overlay A's 2E48 (tracks and trails: a strip with two vertices a point) and
   0E10 (snow, dust and smoke: sprites) as mesh items, in clip space. The programs' own steps, but nothing is written to VU1's memory and
   no GIF packet is made: the mesh shader divides, fogs and clips. What a later program reads of theirs, vf29 to vf31, is left as they leave it.
   DHD_VITA_PARTICLES=0: on the VU. */
static struct { GsMeshHeader h; GsMeshVertex v[GS_MESH_MAX_ITEM_VERTICES + (GS_MESH_MAX_ITEM_VERTICES * 3 * 2 + 31) / 32]; } particle_item;
static uint16_t particle_index[GS_MESH_MAX_ITEM_VERTICES * 3];
static unsigned particle_vertices, particle_indices;
unsigned vita_particles[2];   /* points and sprites drawn */

static void particles_flush(void)
{
    if (particle_indices) {
        particle_item.h.vertices = particle_vertices; particle_item.h.indices = particle_indices;
        memcpy(particle_item.v + particle_vertices, particle_index, particle_indices * sizeof *particle_index);
        graphics_gif_feed(GS_PATH_MESH, (const uint32_t *)&particle_item,
                          (unsigned)((sizeof particle_item.h + particle_vertices * sizeof *particle_item.v + particle_indices * 2 + 3) / 4));
    }
    particle_vertices = particle_indices = 0;
}
static void particles_begin(uint32_t flags, uint64_t prim)
{
    GsMeshHeader *h = &particle_item.h;
    h->magic = GS_MESH_MAGIC; h->flags = GS_MESH_TWO_SIDED | flags; h->prim = prim;
    memcpy(h->clip, ((const ps2_q128 *)data_mem(1))[996].f, sizeof h->clip);
    h->fog[0] = vu1.vf[29].f[3]; h->fog[1] = vu1.vf[27].f[3]; h->fog[2] = vu1.vf[31].f[3];
    particle_vertices = particle_indices = 0;
}
static inline float32x4_t particle_place(const float32x4_t m[4], float32x4_t p)
{
    return vmlaq_lane_f32(vmlaq_lane_f32(vmlaq_lane_f32(m[3], m[0], vget_low_f32(p), 0), m[1], vget_low_f32(p), 1), m[2], vget_high_f32(p), 0);
}
/* CLIP against the GS's 4,096 pixels and w = 1, as both programs ask */
static inline int particle_outside(float x, float y, float w) { const float most = 4096 * w; return !(w >= 1 && x >= 0 && y >= 0 && x <= most && y <= most); }

static void particles_trail(const ps2_q128 *m)
{
    const unsigned n = m[520].w[0] & 0x7FFF;
    const float *step = m[521].f, *from = m[522].f, *k = m[523].f;
    const float32x4_t place[4] = {vld1q_f32(vu1.vf[1].f), vld1q_f32(vu1.vf[2].f), vld1q_f32(vu1.vf[3].f), vsetq_lane_f32(vu1.vf[4].f[2] + k[2], vld1q_f32(vu1.vf[4].f), 2)};
    const float32x4_t way[3] = {vmulq_n_f32(place[0], k[3]), vmulq_n_f32(place[1], k[3]), vmulq_n_f32(place[2], k[3])};
    const float wide = from[2], narrow = k[1] * from[3], wide_by = step[2], narrow_by = k[1] * step[3], twice = 0.5f / k[3];
    float s = from[0] + step[0] * (float)((int)n - 1), t = from[1] + step[1] * (float)((int)n - 1);
    int before = 1;   /* the point before is outside, or there is none */
    particles_begin(GS_MESH_KEEP_PRIM, 0);
    for (unsigned i = 0; i < n; i++) {
        if (particle_vertices + 2 > GS_MESH_MAX_ITEM_VERTICES) {   /* the strip goes on: its last two again */
            const GsMeshVertex last[2] = {particle_item.v[particle_vertices - 2], particle_item.v[particle_vertices - 1]};
            particles_flush();
            memcpy(particle_item.v, last, sizeof last); particle_vertices = 2;
        }
        const ps2_q128 *p = &m[8 + i], *d = &m[264 + i];
        const float32x4_t delta = vcvtq_n_f32_s32(vld1q_s32(d->sw), 4);
        const float32x4_t at = particle_place(place, vld1q_f32(p->f));
        const float32x4_t v = vmlaq_lane_f32(vmlaq_lane_f32(vmulq_lane_f32(way[0], vget_low_f32(delta), 0), way[1], vget_low_f32(delta), 1), way[2], vget_high_f32(delta), 0);
        if (s > 1) s = 1;
        if (t > 1) t = 1;
        const float w = vgetq_lane_f32(at, 3), side = vgetq_lane_f32(delta, 3);
        float a = wide + wide_by * w, b = narrow + narrow_by * w;
        const int gone = !(a > 0 && b > 0) || p->w[3] & 2;
        if (a > k[0]) a = k[0];
        if (b > k[1]) b = k[1];
        a *= s; b *= t;
        const float32x4_t reach = vmulq_n_f32(v, side * t);
        GsMeshVertex *o = &particle_item.v[particle_vertices];
        vst1q_f32(&o[0].x, vsubq_f32(at, reach));
        vst1q_f32(&o[1].x, vaddq_f32(at, reach));
        o[0].u = o[1].u = p->f[3] * a;
        const float middle = twice * vgetq_lane_f32(v, 3) * b;
        o[0].v = middle - side * b; o[1].v = middle + side * b;
        o[0].uz = o[1].uz = 1; o[0].rgba = o[1].rgba = 0xFFFFFFFFu;
        const int out = particle_outside(o[0].x, o[0].y, o[0].w) || particle_outside(o[1].x, o[1].y, o[1].w);
        if (!(out | before | gone)) {
            uint16_t *l = &particle_index[particle_indices];
            const uint16_t q = (uint16_t)(particle_vertices - 2);
            l[0] = q; l[1] = q + 1; l[2] = q + 2; l[3] = q + 1; l[4] = q + 2; l[5] = q + 3;
            particle_indices += 6;
        }
        before = out;
        particle_vertices += 2;
        s -= step[0]; t -= step[1];
    }
    particles_flush();
    vita_particles[0] += n;
    memcpy(vu1.vf[29].f, k, 12);
    vu1.vf[30].f[0] = wide; vu1.vf[30].f[1] = narrow; vu1.vf[31].f[0] = wide_by; vu1.vf[31].f[1] = narrow_by;
}

static int particles_sprites(const ps2_q128 *m)
{
    const ps2_q128 *tag = &m[524];
    const unsigned n = tag->w[0] & 0x7FFF, prim = tag->w[1] >> 15 & 0x7FF;
    if (tag->w[1] >> 28 != 5 || (tag->w[1] >> 26 & 3) || !(tag->w[1] >> 14 & 1) || (tag->w[2] & 0xFFFFF) != 0x43431 || (prim & 0x107) != 0x106) return 0;
    const float *a = m[525].f, *b = m[526].f, *size = vu1.vf[27].f;
    const float32x4_t place[4] = {vld1q_f32(vu1.vf[1].f), vld1q_f32(vu1.vf[2].f), vld1q_f32(vu1.vf[3].f), vld1q_f32(vu1.vf[4].f)};
    particles_begin(GS_MESH_TEXELS, (prim & ~0x107u) | 4);
    int slip = 0;   /* a packet's last (49) out of view: the program falls through 0FC0 and the next one gets a step twice, larger and brighter */
    for (unsigned i = n; i--;) {
        const int again = slip;
        slip = (n - 1 - i) % 49 == 48;
        const ps2_q128 *p = &m[8 + i], *e = &m[264 + i], *uv = &m[520 + (e->w[2] & 3)];
        const float32x4_t at = particle_place(place, vld1q_f32(p->f));
        float c[4];
        vst1q_f32(c, at);
        const float life = p->f[3], age = (float)e->sw[3];
        if (particle_item.h.fog[0] * c[3] + particle_item.h.fog[1] < c[3]) continue;   /* all fog: its second CLIP has the fog for w */
        const float grown = life * tag->f[3] + (again ? a[1] : 0) + (a[1] + b[1] * age) * (a[2] + b[2] * age);
        const float x = size[0] * grown, y = size[1] * grown;
        if (particle_outside(c[0] - x, c[1] - y, c[3]) || particle_outside(c[0] + x, c[1] + y, c[3])) continue;
        slip = 0;
        float seen = b[0] * life + (again ? a[3] : -b[0]);
        const float early = a[0] * life + (again ? a[2] : 0);
        if (seen > early) seen = early;
        if (seen > 1) seen = 1;
        const uint32_t rgba = (e->w[0] & 255) | (e->w[1] & 255) << 8 | (e->w[2] & 255) << 16 | ((uint32_t)(int)((a[3] + b[3] * age) * seen) & 255) << 24;
        if (particle_vertices + 4 > GS_MESH_MAX_ITEM_VERTICES) particles_flush();
        GsMeshVertex *o = &particle_item.v[particle_vertices];
        for (unsigned j = 0; j < 4; j++, o++) {
            const unsigned right = j & 1, low = j >> 1;
            *o = (GsMeshVertex){right ? c[0] + x : c[0] - x, low ? c[1] + y : c[1] - y, c[2], c[3], (float)(uv->w[right * 2] & 0x3FFF), (float)(uv->w[low * 2 + 1] & 0x3FFF), 1, rgba};
        }
        uint16_t *l = &particle_index[particle_indices];
        const uint16_t q = (uint16_t)particle_vertices;
        l[0] = q; l[1] = q + 1; l[2] = q + 2; l[3] = q + 1; l[4] = q + 2; l[5] = q + 3;
        particle_indices += 6; particle_vertices += 4;
        vita_particles[1]++;
    }
    particles_flush();
    return 1;
}

/* A packet of sprites as a program kicks it (29C0 and 2CE8's burst, 199 of them; 02D0 and 1240's): on the screen already, so w is free
   to carry a sprite's fog (255 / w). What comes
   before the sprites goes as it is. 1: sent. */
static int particles_packet(unsigned at)
{
    const ps2_q128 *m = (const ps2_q128 *)data_mem(1), *tag = &m[at];
    unsigned before = 0;
    if ((tag->w[0] & 0xFFFF) == 0x8000) return 1;   /* nothing in it */
    if (!(tag->w[0] & 0x8000) && tag->w[1] >> 28 == 3 && !(tag->w[1] >> 26 & 3) && (tag->w[0] & 0x7FFF) == 1) { before = 4; tag += 4; }
    if (at + before > 1023) return 0;
    const unsigned n = tag->w[0] & 0x7FFF, prim = tag->w[1] >> 15 & 0x7FF;
    if (!(tag->w[0] & 0x8000) || !n || at + before + 1 + 5 * n > 1024 || tag->w[1] >> 28 != 5 || (tag->w[1] >> 26 & 3) || !(tag->w[1] >> 14 & 1) ||
        (tag->w[2] & 0xFFFFF) != 0x43431 || (prim & 0x107) != 0x106) return 0;
    if (before) graphics_gif_feed(1, m[at].w, before * 4);
    particles_begin(GS_MESH_TEXELS, (prim & ~0x107u) | 4);
    particle_item.h.fog[0] = 0; particle_item.h.fog[1] = particle_item.h.fog[2] = 255;
    const ps2_q128 *r = tag + 1;
    for (unsigned i = 0; i < n; i++, r += 5) {
        if (r[4].w[3] & 0x8000) continue;
        if (particle_vertices + 4 > GS_MESH_MAX_ITEM_VERTICES) particles_flush();
        const float32x2_t from = vcvt_n_f32_u32(vand_u32(vld1_u32(r[2].w), vdup_n_u32(0xFFFF)), 4), to = vcvt_n_f32_u32(vand_u32(vld1_u32(r[4].w), vdup_n_u32(0xFFFF)), 4);
        const float32x2_t uv = vcvt_f32_u32(vand_u32(vld1_u32(r[1].w), vdup_n_u32(0x3FFF))), uv_to = vcvt_f32_u32(vand_u32(vld1_u32(r[3].w), vdup_n_u32(0x3FFF)));
        const unsigned fog = r[4].w[3] >> 4 & 255;
        const float w = prim & 0x20 ? 255.0f / (fog ? (float)fog : 0.01f) : 1, z = (float)(r[4].w[2] >> 4 & 0xFFFFFF) * w;
        const float32x2_t a = vmul_n_f32(from, w), b = vmul_n_f32(to, w);
        const uint32_t rgba = (r[0].w[0] & 255) | (r[0].w[1] & 255) << 8 | (r[0].w[2] & 255) << 16 | r[0].w[3] << 24;
        GsMeshVertex *o = &particle_item.v[particle_vertices];
        o[0] = (GsMeshVertex){a[0], a[1], z, w, uv[0], uv[1], 1, rgba}; o[1] = (GsMeshVertex){b[0], a[1], z, w, uv_to[0], uv[1], 1, rgba};
        o[2] = (GsMeshVertex){a[0], b[1], z, w, uv[0], uv_to[1], 1, rgba}; o[3] = (GsMeshVertex){b[0], b[1], z, w, uv_to[0], uv_to[1], 1, rgba};
        uint16_t *l = &particle_index[particle_indices];
        const uint16_t q = (uint16_t)particle_vertices;
        l[0] = q; l[1] = q + 1; l[2] = q + 2; l[3] = q + 1; l[4] = q + 2; l[5] = q + 3;
        particle_indices += 6; particle_vertices += 4;
    }
    particles_flush();
    vita_particles[1] += n;
    return 1;
}

static int particles_on(void)
{
    static int on = -1;
    if (on < 0) { const char *v = getenv("DHD_VITA_PARTICLES"); on = !v || atoi(v); }
    return on && mesh.state == MESH_ON && mesh.mode == MESH_SKIP;
}
/* The VU thread, before a program: 1 when it is one of the two and its particles are on their way. */
static int particles_run(uint32_t addr, int mscnt)
{
    if (mscnt || (addr != 0x2E48 && addr != 0x0E10)) return 0;
    if (!particles_on() || !vu1c_overlay_a()) return 0;
    const ps2_q128 *m = (const ps2_q128 *)data_mem(1);
    if (addr == 0x0E10) return particles_sprites(m);
    if (m[520].w[1] != 0x60000000 || (m[520].w[2] & 0xFFFFFF) != 0x412412) return 0;
    particles_trail(m);
    return 1;
}
