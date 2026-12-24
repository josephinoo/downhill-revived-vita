/* Draws one picture of the game (picture_dump.inc) with vitaGL: ux0:data/downhill/picture.dhdp
   (finding 299). Precompiled shaders (app0:vertex.gxp, fragment.gxp: texture times colour, vita2d's
   imgui ones, MIT), so it needs no libshacccg.suprx.
   shortcut: flat 2D pictures only (no depth, alpha test, fog, conversions or surface reads), gl_render.c replaces it. */
#include <psp2/ctrl.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vitaGL.h>
#include "dhd_render.h"

#define DATA "ux0:data/downhill"

static void say(const char *format, ...)
{
    char line[256];
    va_list args;
    va_start(args, format);
    int n = vsnprintf(line, sizeof line, format, args);
    va_end(args);
    SceUID f = sceIoOpen(DATA "/viewer.log", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
    if (f >= 0) { sceIoWrite(f, line, n < (int)sizeof line ? n : (int)sizeof line - 1); sceIoClose(f); }
}

static void stop(const char *why) { say("FAILED: %s\n", why); sceKernelExitProcess(1); }

static uint8_t *load(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) stop(path);
    fseek(f, 0, SEEK_END); *size = ftell(f); rewind(f);
    uint8_t *data = malloc(*size);
    if (!data || fread(data, 1, *size, f) != *size) stop(path);
    fclose(f);
    return data;
}

static uint8_t *at, *end;
static void *take(size_t bytes)
{
    if (bytes > (size_t)(end - at)) stop("picture file cut short");
    void *here = at;
    at += bytes;
    return here;
}

/* glShaderBinary takes vitaGL's own form (custom_shaders.c unserialize_shader): how many matrix uniforms,
   their parameters' numbers, then the GXP. */
static GLuint shader(GLenum kind, const char *path, uint32_t matrices, uint32_t matrix)
{
    size_t size, front = 4 + 4 * matrices;
    uint8_t *gxp = load(path, &size), *data = malloc(size + front);
    if (!data) stop("memory");
    memcpy(data, &matrices, 4);
    if (matrices) memcpy(data + 4, &matrix, 4);
    memcpy(data + front, gxp, size);
    free(gxp);
    size += front;
    GLuint s = glCreateShader(kind);
    glShaderBinary(1, &s, 0, data, size);
    say("shader %s: %u bytes, error %x\n", path, (unsigned)size, glGetError());
    return s;
}

static GLenum factor(unsigned d3d)   /* D3D11's numbers, as blend_key has them */
{
    switch (d3d) {
    case 1: return GL_ZERO;
    case 5: return GL_SRC_ALPHA;
    case 6: return GL_ONE_MINUS_SRC_ALPHA;
    default: return GL_ONE;
    }
}

typedef struct Corner { float x, y, u, v, r, g, b, a; } Corner;
enum { COMMAND = 216 };   /* a command up to its first pointer; then its texture's number */
_Static_assert(offsetof(DhdrCommand, texture) == COMMAND, "picture_dump.inc's command");

int main(void)
{
    sceIoRemove(DATA "/viewer.log");
    size_t size;
    at = load(DATA "/picture.dhdp", &size);
    end = at + size;
    const uint32_t *head = take(92);
    if (head[0] != 0x50444844 || head[1] != 1) stop("not a picture file");
    uint32_t vertex_count = head[2], index_count = head[3], command_count = head[4], texture_count = head[7];
    if (vertex_count > 1u << 20 || index_count > 1u << 22 || command_count > 1u << 16 || texture_count > 4096) stop("sizes");
    const DhdrVertex *vertices = take((size_t)vertex_count * 32);
    const uint32_t *indices = take((size_t)index_count * 4);
    const uint8_t *commands = take((size_t)command_count * (COMMAND + 4));
    take((size_t)head[5] * (offsetof(DhdrConvert, base) + 4));
    take((size_t)head[6] * sizeof(DhdrSurfaceInfo));

    vglInitExtended(0, 960, 544, 0x1000000, SCE_GXM_MULTISAMPLE_NONE);
    say("vitaGL: %s\n", glGetString(GL_VERSION));
    GLuint program = glCreateProgram();
    glAttachShader(program, shader(GL_VERTEX_SHADER, "app0:vertex.gxp", 1, 3));
    glAttachShader(program, shader(GL_FRAGMENT_SHADER, "app0:fragment.gxp", 0, 0));
    glLinkProgram(program);
    glUseProgram(program);
    GLint position = glGetAttribLocation(program, "aPosition"), uv = glGetAttribLocation(program, "aTexcoord"),
          color = glGetAttribLocation(program, "aColor"), wvp = glGetUniformLocation(program, "wvp");
    say("program: position %d uv %d color %d wvp %d error %x\n", position, uv, color, wvp, glGetError());
    if (position < 0 || uv < 0 || color < 0 || wvp == -1) stop("program");

    GLuint *names = calloc(texture_count + 1, sizeof *names);   /* the last one: white */
    if (!names) stop("memory");
    glGenTextures(texture_count + 1, names);
    for (uint32_t i = 0; i <= texture_count; i++) {
        static const uint32_t white[64] = {[0 ... 63] = 0xFFFFFFFF};
        uint32_t w = 8, h = 8;
        const void *pixels = white;
        if (i < texture_count) {
            w = *(uint32_t *)take(4); h = *(uint32_t *)take(4);
            if (!w || !h || w > 4096 || h > 4096) stop("texture size");
            pixels = take((size_t)w * h * 4);
        }
        glBindTexture(GL_TEXTURE_2D, names[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }

    uint32_t total = index_count ? index_count : vertex_count, skipped = 0;
    Corner *corners = calloc(total + 1, sizeof *corners);
    if (!corners) stop("memory");
    for (uint32_t c = 0; c < command_count; c++) {
        DhdrCommand k;
        int32_t texture;
        memcpy(&k, commands + c * (COMMAND + 4), COMMAND);
        memcpy(&texture, commands + c * (COMMAND + 4) + COMMAND, 4);
        if (k.kind != DHDR_CMD_DRAW) continue;
        if (k.first > total || k.count > total - k.first) stop("command range");
        for (uint32_t i = k.first; i < k.first + k.count; i++) {
            uint32_t n = index_count ? indices[i] : i;
            if (n >= vertex_count) stop("index");
            const DhdrVertex *v = &vertices[n];
            unsigned r = v->rgba & 255, g = v->rgba >> 8 & 255, b = v->rgba >> 16 & 255, a = v->rgba >> 24;
            float q = v->q > 1e-30f || v->q < -1e-30f ? v->q : 1, unit = texture >= 0 ? 128 : 255;
            /* the GS's 128 is one; the shader multiplies by the texel / 255 */
            float alpha = texture < 0 ? a / 128.0f : k.constants.flags & 2 ? a * 255 / 16384.0f : a / 128.0f;
            corners[i] = (Corner){v->x, v->y, v->s / q, v->t / q, r / unit, g / unit, b / unit, alpha};
        }
    }

    GLuint buffer;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, total * sizeof *corners, corners, GL_STATIC_DRAW);
    free(corners);

    static const float ortho[16] = {2 / 640.0f, 0, 0, 0, 0, -2 / 224.0f, 0, 0, 0, 0, 1, 0, -1, 1, 0, 1};
    SceCtrlData pad = {0};
    for (unsigned frame = 0; !(pad.buttons & SCE_CTRL_START); frame++) {
        sceCtrlPeekBufferPositive(0, &pad, 1);
        glViewport(0, 0, 960, 544);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glUseProgram(program);
        glUniformMatrix4fv(wvp, 1, GL_FALSE, ortho);
        glEnableVertexAttribArray(position); glEnableVertexAttribArray(uv); glEnableVertexAttribArray(color);
        skipped = 0;
        for (uint32_t c = 0; c < command_count; c++) {
            DhdrCommand k;
            int32_t texture;
            memcpy(&k, commands + c * (COMMAND + 4), COMMAND);
            memcpy(&texture, commands + c * (COMMAND + 4) + COMMAND, 4);
            if (k.kind != DHDR_CMD_DRAW || k.convert >= 0 || k.texture_surface >= 0) { skipped++; continue; }
            if (texture >= (int32_t)texture_count) stop("texture number");
            if (k.blend_key & 1) {
                glEnable(GL_BLEND);
                glBlendFunc(factor(k.blend_key >> 1 & 31), factor(k.blend_key >> 6 & 31));
            } else glDisable(GL_BLEND);
            glColorMask(k.color_mask & 1, k.color_mask >> 1 & 1, k.color_mask >> 2 & 1, k.color_mask >> 3 & 1);
            glBindTexture(GL_TEXTURE_2D, names[texture >= 0 ? (uint32_t)texture : texture_count]);
            /* first stays 0: in Vita3K a draw with first set loses its vertices numbered count and up */
            const char *base = (const char *)(k.first * sizeof(Corner));
            glVertexAttribPointer(position, 2, GL_FLOAT, GL_FALSE, sizeof(Corner), base + offsetof(Corner, x));
            glVertexAttribPointer(uv, 2, GL_FLOAT, GL_FALSE, sizeof(Corner), base + offsetof(Corner, u));
            glVertexAttribPointer(color, 4, GL_FLOAT, GL_FALSE, sizeof(Corner), base + offsetof(Corner, r));
            glDrawArrays(GL_TRIANGLES, 0, k.count);
        }
        glColorMask(1, 1, 1, 1);
        vglSwapBuffers(GL_FALSE);
        if (frame == 30) say("ready: %u commands, %u skipped, error %x\n", (unsigned)command_count, (unsigned)skipped, glGetError());
    }
    sceKernelExitProcess(0);
}
