/* A translated VU1 mesh batch (finding 164): what the VU thread hands the GS front end instead of
   the GIF packet a VU1 world-mesh batch (overlay B's loop 0170, MSCAL 0078) would kick. The
   native renderer draws it with a vertex shader doing the loop's maths per vertex (native.wgsl's
   native_mesh_vertex): perspective, fog, texture coordinates times Q, the guard band test; GPU
   culling and clipping replace the VU's back-face flags and, off the guard band sideways, its
   clipper. The loop's matrix product and its colour are made here, on the VU thread, which needs
   the product for the near-bound test anyway (vu1_mesh.inc, finding 249).

   One item of the GS queue (path GS_PATH_MESH): the header, `vertices` GsMeshVertex, then
   `indices` 16-bit indices into them (the triangles the strip draws, each in the winding the
   back-face cull wants), padded to a whole word. A triangle that crosses the near bound is not
   left to the GPU's clipper: the VU thread clips it as the loop's own clipper does and the item
   carries the fan's vertices after the strip's and its triangles before the strip's, the order
   the program kicks them in (finding 253). The vertex is as large as a NativeVertex (32
   bytes), so the GS thread copies it as it is into the field's vertex array; a mesh pipeline
   reads its fields at their own places (pipelines.rs). */
#ifndef PORT_GS_MESH_H
#define PORT_GS_MESH_H
#include <stdint.h>

enum {
    GS_MESH_MAGIC = 0x3170564Du,   /* "MVp1" */
    GS_MESH_SHADOW = 1,            /* the VU program ran too and kicked its packet (exact Z probe): no register writes */
    GS_MESH_TEXTURE = 2,           /* ad[] holds the batch's A+D texture qwords (TEX0, TEX1, MIPTBP1, TEXFLUSH) */
    GS_MESH_TWO_SIDED = 4,         /* no back-face culling (the loop draws both sides) */
    GS_MESH_STATIC = 8,            /* the Vita: no vertices, a GsMeshObject; they are in GPU memory (port/vita/mesh_static.inc) */
    GS_MESH_PARTS = 16,            /* the Vita, with GS_MESH_STATIC: a GsMeshParts follows, a whole node's batches (port/vita/draw_node.inc) */
    GS_MESH_KEEP_PRIM = 32,        /* the Vita: drawn with the PRIM that is there */
    GS_MESH_TEXELS = 64,           /* the Vita: u and v in sixteenths of a texel, of the texture that is there */
    GS_MESH_MAX_VERTICES = 64,     /* a batch's strip */
    /* An item's vertices: the strip's, then those of the fans the loop's clipper makes of the
       triangles that cross the near bound (vu1_mesh.inc, finding 253): at most 9 a triangle. */
    GS_MESH_FAN_VERTICES = 9,
    GS_MESH_MAX_ITEM_VERTICES = GS_MESH_MAX_VERTICES + (GS_MESH_MAX_VERTICES - 2) * GS_MESH_FAN_VERTICES
};

typedef struct {
    float x, y, z, w;              /* clip-space position: the loop's matrix (VU vf1..vf4, z scaled) times the batch's
                                      entry in the object's pool, summed in the loop's order */
    float u, v, uz;                /* texture coordinates (ITOF12, the object's UV offset added past vertex 0), Q factor */
    uint32_t rgba;                 /* the colour the loop kicks, in bytes: the V4-5 colour (r << 3, g << 3, b << 3,
                                      a << 7) lit or scaled as the loop does, clamped to 255 and truncated */
} GsMeshVertex;

typedef struct {
    uint32_t magic, flags, vertices, indices;
    uint64_t prim;                 /* PRIM, as the strip's GIF tag writes it */
    uint32_t pad[2];
    uint32_t ad[4][4];             /* GS_MESH_TEXTURE: the four A+D qwords the batch kicks first */
    float clip[4];                 /* the guard band: x, y and w offsets, bound (VU data 996) */
    float fog[4];                  /* fog = clamp(fog[0] + fog[1] / w, 0, fog[2]) */
} GsMeshHeader;

/* What a GS_MESH_STATIC item's shader does to the vertices, as the pool and the strip give them. */
typedef struct {
    float matrix[16];              /* the loop's (vf1..vf4), column by column */
    float tint[4], shift[2];       /* the colour's scale, the texture's offset */
    uint32_t skin;                 /* 0, or 1 + its GsMeshSkin's place in vita_skins: a posed or lit object; GS_MESH_LEAN: the vertices' uz and w move them in clip space */
    uint32_t vertex, index;        /* its first in vita_static_vertices, vita_static_indices */
} GsMeshObject;
#define GS_MESH_LEAN 0x80000000u
typedef struct { uint32_t clamp[4], count; } GsMeshParts;      /* CLAMP_1, as an A+D qword; then count GsMeshPart */
typedef struct { uint32_t vertex, index, indices; } GsMeshPart;
enum { VITA_STATIC_VERTICES = 786432 };   /* 24 MiB */
/* A posed or lit object (a rider, a bike): its vertices as the pool and the strip give them, in the same memory... */
typedef struct {
    float x, y, z;
    uint8_t bone[4];               /* each of the vertex's three, and the normal's: its first row in GsMeshSkin.bones */
    float weight[2];               /* the first two's; the third has what is left of 1 */
    int16_t normal[4];
    float u, v, uz;
    uint32_t rgba;
} GsMeshSkinVertex;
/* ...and what shaders/skin_v.cg does to them, once an object. */
enum { GS_MESH_BONES = 28, VITA_SKINS = 2048 };   /* (a rider's skeleton has 27; a race's picture up to 170 objects) */
typedef struct {
    float light[3][4], lamp[3][4], tint[4], base[4], shine[4];
    float bones[GS_MESH_BONES * 4][4];
    uint32_t rows;                 /* of bones in use */
} GsMeshSkin;

/* The setting (REVIVED SETTINGS' Native VU, dhd.ini native_vu, DHD_NATIVE_VU1; finding 194) as one
   word: the translated loops, a bit each in vu1_mesh.inc's mesh_programs order (GS_MESH_LOOP_NAMES),
   and its test flags. "on" (or 1, true, yes, all) is every loop; "off" (0, false, no, empty) none;
   otherwise the loops by address or group (prelit, lit, shadow, all), comma separated, then a
   flag: ":skip" or ":shadow" forces a mode. */
#define GS_MESH_LOOP_NAMES "0170", "1708", "08B0", "0798", "18B0", "1110", "13A0", "1510", "3140", "0AA0", "0C30", "2DE8", "28E0"
enum {
    GS_MESH_LOOPS = 13,
    GS_MESH_PRELIT = 0x1F, GS_MESH_LIT = 0x6E0, GS_MESH_SHADOW_LOOPS = 0x100, GS_MESH_ALL = (1 << GS_MESH_LOOPS) - 1,
    GS_MESH_FORCE_SKIP = 1 << 16, GS_MESH_FORCE_SHADOW = 1 << 17
};
unsigned gs_mesh_parse(const char *value);
/* The setting as the game thread last read it (gs_mesh_setting_read: at the native renderer's start
   and when REVIVED SETTINGS changes a picture option, gs_present_options_apply; in the browser the
   GS worker reads it, gpu_rust_web.c), for the VU thread, which reads no environment; -1 (or 0)
   until it was read. Atomic loads and stores (any thread).
   The threaded browser build (DHD_WEB_THREADS) runs the GS and the VU in two wasm modules on one
   shared memory, so this word and gs.h's gs_mesh_mode are at a fixed place both modules know
   (port/web/web_queue.h's first control block) instead of a variable of one of them. */
#if defined(DHD_WEB_THREADS)
#include "web_queue.h"   /* -Iport/web */
#define gs_mesh_setting (WQ->mesh_setting)
#define gs_mesh_mode (WQ->mesh_mode)
#else
extern int gs_mesh_setting;
#endif
void gs_mesh_setting_read(void);

#endif
