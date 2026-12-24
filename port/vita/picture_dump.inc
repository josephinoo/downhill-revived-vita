/* DHD_PICTURE_DUMP=prefix: every DHD_PICTURE_DUMP_EVERY-th picture (300 unless set) the native renderer
   is given, in one file (prefix-N.dhdp), and what the renderer made of it (prefix-N.ppm), for
   port/vita/viewer.c to draw on the Vita (finding 299). Little-endian, in order: the header's words,
   vertices, indices, commands (each up to its first pointer, then its texture's number or -1),
   conversions, surfaces, textures (w, h, RGBA8), each IMPORT's and ALPHA_UPLOAD's pixels, the movie.
   These files hold game data: never commit one. Included by gpu_rust_shared.inc. */
typedef struct PictureDumpTexture { const DhdrTexture *gpu; uint32_t *pixels, w, h; } PictureDumpTexture;
/* shortcut: every texture made is kept until exit (memory only grows), free them if a dump ever runs a whole race */
enum { PICTURE_DUMP_TEXTURES = 1 << 16 };
static PictureDumpTexture picture_dump_textures[PICTURE_DUMP_TEXTURES];
static unsigned picture_dump_texture_count;

static void picture_dump_texture(const DhdrTexture *gpu, const uint32_t *pixels, unsigned w, unsigned h)
{
#ifdef __vita__
    return;   /* no memory for the copies: its files have no textures */
#endif
    if (!getenv("DHD_PICTURE_DUMP") || picture_dump_texture_count == PICTURE_DUMP_TEXTURES) return;
    uint32_t *copy = malloc((size_t)w * h * 4);
    if (!copy) return;
    memcpy(copy, pixels, (size_t)w * h * 4);
    unsigned i = picture_dump_texture_count;   /* the GS worker alone makes them; the render thread reads */
    picture_dump_textures[i] = (PictureDumpTexture){gpu, copy, w, h};
    __atomic_store_n(&picture_dump_texture_count, i + 1, __ATOMIC_RELEASE);
}

/* The newest texture at that address (a released one's address is used again), or -1. */
static int32_t picture_dump_find(const DhdrTexture *gpu)
{
    if (gpu)
        for (unsigned i = __atomic_load_n(&picture_dump_texture_count, __ATOMIC_ACQUIRE); i--;)
            if (picture_dump_textures[i].gpu == gpu) return (int32_t)i;
    return -1;
}

static int32_t picture_dump_number(int32_t *used, uint32_t *count, const DhdrTexture *gpu)
{
    int32_t t = picture_dump_find(gpu);
    if (t < 0) return -1;
    for (uint32_t i = 0; i < *count; i++) if (used[i] == t) return (int32_t)i;
    used[*count] = t;
    return (int32_t)(*count)++;
}

static void picture_dump(DhdrNative *r, const DhdrPicture *p, const uint32_t *indices, uint32_t index_count)
{
    static unsigned number;
    const char *prefix = getenv("DHD_PICTURE_DUMP"), *every = getenv("DHD_PICTURE_DUMP_EVERY");
    unsigned step = every && atoi(every) > 0 ? (unsigned)atoi(every) : 300;
    if (!prefix || ++number % step) return;
    char path[1024];
    int32_t *used = malloc((p->command_count + p->convert_count + 1) * sizeof *used);
    snprintf(path, sizeof path, "%s-%u.dhdp", prefix, number);
    FILE *f = used ? fopen(path, "wb") : NULL;
    if (!f) { free(used); return; }
    uint32_t textures = 0;
    for (uint32_t i = 0; i < p->command_count; i++) picture_dump_number(used, &textures, p->commands[i].texture);
    for (uint32_t i = 0; i < p->convert_count; i++) picture_dump_number(used, &textures, p->converts[i].base);
    uint32_t head[11] = {0x50444844, 1, p->vertex_count, index_count, p->command_count, p->convert_count,
                         p->surface_count, textures, (uint32_t)p->display_surface,
                         p->movie_on ? p->movie_width : 0, p->movie_on ? p->movie_height : 0};
    fwrite(head, sizeof head, 1, f);
    fwrite(p->display, sizeof p->display, 1, f);
    fwrite(p->vertices, sizeof *p->vertices, p->vertex_count, f);
    fwrite(indices, 4, index_count, f);
    for (uint32_t i = 0; i < p->command_count; i++) {
        const DhdrCommand *k = &p->commands[i];
        int32_t t = picture_dump_number(used, &textures, k->texture);
        fwrite(k, offsetof(DhdrCommand, texture), 1, f);
        fwrite(&t, 4, 1, f);
    }
    for (uint32_t i = 0; i < p->convert_count; i++) {
        const DhdrConvert *c = &p->converts[i];
        int32_t t = picture_dump_number(used, &textures, c->base);
        fwrite(c, offsetof(DhdrConvert, base), 1, f);
        fwrite(&t, 4, 1, f);
    }
    fwrite(p->surfaces, sizeof *p->surfaces, p->surface_count, f);
    for (uint32_t i = 0; i < textures; i++) {
        const PictureDumpTexture *t = &picture_dump_textures[used[i]];
        fwrite(&t->w, 4, 2, f);
        fwrite(t->pixels, 4, (size_t)t->w * t->h, f);
    }
    for (uint32_t i = 0; i < p->command_count; i++) {
        const DhdrCommand *k = &p->commands[i];
        if (k->pixels) fwrite(k->pixels, 4, k->kind == DHDR_CMD_IMPORT ? (size_t)k->w * k->h : 64 * 32, f);
    }
    if (p->movie_on) fwrite(p->movie, 4, (size_t)p->movie_width * p->movie_height, f);
    fclose(f);
    free(used);
    uint32_t w = 0, h = 0;
    if (!dhdr_native_read_begin(r, &w, &h)) return;
    uint32_t *out = malloc((size_t)w * h * 4);
    if (out && dhdr_native_read_finish(r, out)) {
        snprintf(path, sizeof path, "%s-%u.ppm", prefix, number);
        if ((f = fopen(path, "wb"))) {
            fprintf(f, "P6 %u %u 255\n", w, h);
            for (size_t i = 0; i < (size_t)w * h; i++) fwrite(&out[i], 3, 1, f);
            fclose(f);
        }
    }
    free(out);
}
