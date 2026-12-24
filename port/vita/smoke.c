/* The smallest vitaGL program: a triangle, the pad and a log. It proves the toolchain, the package and
   the emulator loop (run_vita3k.py) before any of the game is in it (finding 299). */
#include <psp2/ctrl.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <stdarg.h>
#include <stdio.h>
#include <vita2d.h>
#include <vitaGL.h>

#define DATA "ux0:data/downhill"

static void say(const char *format, ...)
{
    char line[256];
    va_list args;
    va_start(args, format);
    int n = vsnprintf(line, sizeof line, format, args);
    va_end(args);
    SceUID f = sceIoOpen(DATA "/smoke.log", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
    if (f >= 0) { sceIoWrite(f, line, n); sceIoClose(f); }
}

/* No shader compiler, so no vitaGL: vita2d's shaders are built in. START closes. */
static void missing_compiler(void)
{
    vita2d_init();
    vita2d_set_clear_color(RGBA8(20, 40, 70, 255));
    vita2d_pgf *font = vita2d_load_default_pgf();
    say("font: %s\n", font ? "ok" : "FAILED");
    SceCtrlData pad = {0};
    for (unsigned frame = 0; !(pad.buttons & SCE_CTRL_START); frame++) {
        sceCtrlPeekBufferPositive(0, &pad, 1);
        vita2d_start_drawing();
        vita2d_clear_screen();
        vita2d_draw_rectangle(60, 60, 840, 6, RGBA8(255, 150, 0, 255));
        vita2d_draw_rectangle(60 + frame * 4 % 800, 440, 40, 40, RGBA8(255, 150, 0, 255));
        if (font) {
            vita2d_pgf_draw_text(font, 60, 130, RGBA8(255, 255, 255, 255), 1.6f, "Downhill Revived - PS Vita test");
            vita2d_pgf_draw_text(font, 60, 200, RGBA8(255, 255, 255, 255), 1.1f, "This is not the game yet: it checks the build and the emulator.");
            vita2d_pgf_draw_text(font, 60, 270, RGBA8(255, 210, 120, 255), 1.1f, "vitaGL needs ur0:data/libshacccg.suprx, which is missing.");
            vita2d_pgf_draw_text(font, 60, 340, RGBA8(200, 200, 200, 255), 1.0f, "START: close");
        }
        vita2d_end_drawing();
        vita2d_swap_buffers();
        if (frame == 30) say("ready: no shader compiler\n");
    }
    sceKernelExitProcess(0);
}

static GLuint shader(GLenum kind, const char *source)
{
    GLuint s = glCreateShader(kind);
    GLint ok = 0;
    glShaderSource(s, 1, &source, NULL);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    say("shader %x: %s\n", kind, ok ? "ok" : "FAILED");
    return s;
}

int main(void)
{
    sceIoMkdir(DATA, 0777);
    sceIoRemove(DATA "/smoke.log");
    SceIoStat st;
    int compiler = sceIoGetstat("ur0:data/libshacccg.suprx", &st) >= 0;
    say("start: shader compiler %s\n", compiler ? "present" : "MISSING (ur0:data/libshacccg.suprx)");
    if (!compiler) {
        missing_compiler();
        return 0;
    }
    vglInitExtended(0, 960, 544, 0x1000000, SCE_GXM_MULTISAMPLE_NONE);
    say("vitaGL: %s\n", glGetString(GL_VERSION));
    GLuint program = glCreateProgram();
    glAttachShader(program, shader(GL_VERTEX_SHADER,
        "void main(float2 at, float3 tint, out float4 p : POSITION, out float3 c : COLOR) { p = float4(at, 0, 1); c = tint; }"));
    glAttachShader(program, shader(GL_FRAGMENT_SHADER, "float4 main(float3 c : COLOR) { return float4(c, 1); }"));
    glBindAttribLocation(program, 0, "at");
    glBindAttribLocation(program, 1, "tint");
    glLinkProgram(program);
    glUseProgram(program);
    static const float at[] = {-.6f, -.6f, .6f, -.6f, 0, .7f}, tint[] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    for (unsigned frame = 0;; frame++) {
        SceCtrlData pad;
        sceCtrlPeekBufferPositive(0, &pad, 1);
        glClearColor(pad.buttons & SCE_CTRL_CROSS ? .5f : .1f, .2f, .3f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, at);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 0, tint);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        vglSwapBuffers(GL_FALSE);
        if (frame == 30) say("ready: gl error %x\n", glGetError());
    }
}
