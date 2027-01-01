/* What the game's C takes from the Rust library besides the renderer (port/render), on the Vita
   (finding 299): dhd.ini and the bindings at their defaults, no network, no disc check, no Discord.
   The settings come from ux0:data/downhill/vita.txt instead: DHD_NAME=value lines.
   shortcut: PC SETTINGS changes and rebinding are not kept; build dhd_settings for armv7 when they matter. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dhd_disc.h"
#include "dhd_presence.h"
#include "dhd_settings.h"
#include "../hle/controls_table.h"
#include "../net/ws.h"

#define DATA "ux0:data/downhill"

/* Before main: every later getenv sees these. The file goes first, so it decides. */
__attribute__((constructor)) static void settings_first(void)
{
    static const char *const fixed[][2] = {
        {"DHD_ISO", DATA "/game.iso"}, {"DHD_DATA_DIR", DATA}, {"DHD_MEMCARD_DIR", DATA}, {"DHD_LAUNCHER", "0"},
        {"DHD_RENDER", "native"}, {"DHD_NATIVE_VU1", "on"}, {"DHD_SCALE", "1.5"}, {"DHD_WINDOW", "windowed"},
        {"DHD_WINDOW_WIDTH", "960"}, {"DHD_WINDOW_HEIGHT", "544"}, {"DHD_WIDESCREEN", "960:544"}, {"DHD_ASPECT", "wide"}, {"DHD_FPS", "30"}, {"DHD_FPS_MAX", "30"},   /* even: the game's thread needs some 27 ms a picture (finding 299) */
        /* what a phone's Performance Mode leaves out, but the particles; the flare would also need the Z read back */
        {"DHD_SKIP_MOVIES", "1"}, {"DHD_SHADOWS", "0"}, {"DHD_LENS_FLARE", "0"}, {"DHD_DISCORD", "0"},
        {"DHD_PARTICLE_DENSITY", "70"},   /* a bit less dust and spray: VU1 programs run for them, not translated ones */
        /* below 30 pictures a second the sound keeps real time, and comes a picture (60-100 ms) at a time */
        {"DHD_SOUND_WALL", "1"}, {"DHD_SND_LATENCY_MS", "130"}, {"DHD_SND_HOST_TRACE", "1"},
        {"DHD_REAR_PANEL", "1"}, {"DHD_FONT", "original"}, {"DHD_TEXTURE_CACHE_MB", "40"}, {"DHD_NATIVE_TEXTURE_MB", "80"},   /* 128 hit 154/155 MiB in a race (counted at 4 B/px; ~1 B/px in gxm_render.c) */
        {"SDL_THREAD_STACK_SIZE", "1048576"},   /* SDL gives a Vita thread 64 KiB: too little for the VU and the renderer */
    };
    FILE *f = fopen(DATA "/vita.txt", "r");
    char line[512];
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *eq = strchr(line, '=');
        if (!eq || strncmp(line, "DHD_", 4)) continue;
        *eq = 0;
        setenv(line, eq + 1, 1);
    }
    if (f) fclose(f);
    for (unsigned i = 0; i < sizeof fixed / sizeof *fixed; i++) setenv(fixed[i][0], fixed[i][1], 0);
}

int dhd_settings_load(const char *path, DhdSettingsGet get, DhdSettingsSet set, DhdSettingsUnknown unknown)
{
    (void)path; (void)get; (void)set; (void)unknown;
    return 0;
}
int dhd_settings_save(const char *path, const char *key, const char *value) { (void)path; (void)key; (void)value; return 0; }
int dhd_settings_read(const char *path, const char *key, char *out, size_t size) { (void)path; (void)key; if (size) *out = 0; return 0; }
int dhd_settings_install_id(const char *path, char *out, size_t size) { (void)path; if (size) *out = 0; return 0; }

/* controls.rs PAD_DEFAULTS, and KEYBOARD_DEFAULTS' first keys (Vita3K sends a keyboard as the pad). */
void dhd_controls_layouts(const char *const values[DHD_CONTROLS_DEVICES], DhdControlsLayout out[DHD_CONTROLS_DEVICES],
                          DhdSettingsUnknown problem)
{
    static const char *const pad[CONTROL_BUTTONS] = {"south", "east", "west", "north", "lb", "rb", "lt", "rt", "ls", "rs",
                                                     "start", "back", "dpad_up", "dpad_down", "dpad_left", "dpad_right"};
    static const char *const keys[CONTROL_BUTTONS] = {"space", "c", "z", "s", "a", "d", "q", "e", "f", "w",
                                                      "enter", "tab", "up", "down", "left", "right"};
    (void)values; (void)problem;
    memset(out, 0, DHD_CONTROLS_DEVICES * sizeof *out);
    for (int b = 0; b < CONTROL_BUTTONS; b++) {
        for (int i = 0; i < CONTROL_PAD_INPUTS; i++)
            if (!strcmp(control_pad_inputs[i].name, pad[b]))
                for (int d = CONTROL_PAD1; d < CONTROL_DEVICES; d++) out[d].input[b][0] = control_pad_inputs[i].id;
        for (int i = 0; i < CONTROL_KEYS; i++)
            if (!strcmp(control_keys[i].name, keys[b])) out[CONTROL_KEYBOARD].input[b][0] = control_keys[i].vk;
    }
}
int dhd_controls_edit(const char *const values[DHD_CONTROLS_DEVICES], int device, int edit, int target, int slot, int input,
                      int kind, char *value, size_t value_size, char *message, size_t message_size)
{
    (void)values; (void)device; (void)edit; (void)target; (void)slot; (void)input; (void)kind;
    if (value_size) *value = 0;
    if (message_size) snprintf(message, message_size, "Not on the Vita yet");
    return CONTROL_REFUSED;
}
size_t dhd_settings_schema_json(char *out, size_t size) { if (size) *out = 0; return 0; }
size_t dhd_settings_values_json(const char *path, char *out, size_t size) { (void)path; if (size) *out = 0; return 0; }
void dhd_settings_rider_name(const char *typed, char *out, size_t size) { snprintf(out, size, "%s", typed); }

int dhd_disc_check(const char *iso, const char *cache, uint8_t digest[32], char *note, size_t size, const int *stop, uint32_t pause_us)
{
    (void)iso; (void)cache; (void)digest; (void)stop; (void)pause_us;
    snprintf(note, size, "not checked on the Vita");
    return -3;
}
int dhd_presence_start(const char *setting, DhdPresenceLog log) { (void)setting; (void)log; return 0; }
void dhd_presence_set(int kind, const char *track, int place, int riders, const char *room, int members, int max_members)
{
    (void)kind; (void)track; (void)place; (void)riders; (void)room; (void)members; (void)max_members;
}
void dhd_presence_stop(void) {}

WsConn *ws_start(const char *url, const WsHandler *h) { (void)url; (void)h; return NULL; }
void ws_send(WsConn *ws, int binary, const void *data, size_t n) { (void)ws; (void)binary; (void)data; (void)n; }
void ws_stop(WsConn *ws) { (void)ws; }
int ws_race_rtt_ms(WsConn *ws) { (void)ws; return -1; }
void ws_test_cut(int ms) { (void)ms; }
int http_get(const char *url, char *out, size_t cap) { (void)url; (void)out; (void)cap; return -1; }

int dhdr_png_size(const uint8_t *data, size_t size, uint32_t *w, uint32_t *h)
{
    static const uint8_t magic[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    if (size < 24 || memcmp(data, magic, 8)) return 0;
    *w = (uint32_t)data[16] << 24 | data[17] << 16 | data[18] << 8 | data[19];
    *h = (uint32_t)data[20] << 24 | data[21] << 16 | data[22] << 8 | data[23];
    return *w && *h;
}
int dhdr_png_decode(const uint8_t *data, size_t size, uint8_t *rgba, uint32_t w, uint32_t h, uint32_t opaque)
{
    (void)data; (void)size; (void)rgba; (void)w; (void)h; (void)opaque;
    return 0;   /* only texture packs and the controllers' own button pictures; the disc's are drawn */
}
