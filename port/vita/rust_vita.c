/* What the game's C takes from the Rust library besides the renderer (port/render), on the Vita
   (finding 299): dhd.ini load/save/read (REVIVED SETTINGS and OPTIONS > AUDIO / OTHER), default
   bindings, no network, no disc check, no Discord.
   Precedence: ux0:data/downhill/vita.txt overrides ux0:data/downhill/dhd.ini, which overrides the
   Vita's built-in defaults below.
   shortcut: controller rebinding (dhd_controls_edit) is not yet implemented on the Vita; port
   controls.rs or build dhd_settings for armv7 when rebinding matters. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "dhd_disc.h"
#include "dhd_presence.h"
#include "dhd_settings.h"
#include "../hle/controls_table.h"
#include "../hle/settings_table.h"
#include "../net/ws.h"

#define DATA "ux0:data/downhill"

static const char *const vita_fixed[][2] = {
    {"DHD_ISO", DATA "/game.iso"}, {"DHD_DATA_DIR", DATA}, {"DHD_MEMCARD_DIR", DATA}, {"DHD_LAUNCHER", "0"},
    {"DHD_RENDER", "native"}, {"DHD_NATIVE_VU1", "on"}, {"DHD_SCALE", "1.5"}, {"DHD_WINDOW", "windowed"},
    {"DHD_WINDOW_WIDTH", "960"}, {"DHD_WINDOW_HEIGHT", "544"}, {"DHD_WIDESCREEN", "960:544"}, {"DHD_ASPECT", "wide"}, {"DHD_FPS", "30"}, {"DHD_FPS_MAX", "30"},   /* even: the game's thread needs some 27 ms a picture (finding 299) */
    /* what a phone's Performance Mode leaves out, but the particles; the flare would also need the Z read back */
    {"DHD_SKIP_MOVIES", "1"}, {"DHD_SHADOWS", "0"}, {"DHD_LENS_FLARE", "0"}, {"DHD_DISCORD", "0"},
    {"DHD_PARTICLE_DENSITY", "100"},
    /* below 30 pictures a second the sound keeps real time, and comes a picture (60-100 ms) at a time */
    {"DHD_SOUND_WALL", "1"}, {"DHD_SND_LATENCY_MS", "130"}, {"DHD_SND_HOST_TRACE", "1"},
    {"DHD_REAR_PANEL", "1"}, {"DHD_FONT", "sharp"}, {"DHD_TEXTURE_CACHE_MB", "40"}, {"DHD_NATIVE_TEXTURE_MB", "80"},   /* 128 hit 154/155 MiB in a race (counted at 4 B/px; ~1 B/px in gxm_render.c) */
    {"SDL_THREAD_STACK_SIZE", "1048576"},   /* SDL gives a Vita thread 64 KiB: too little for the VU and the renderer */
};
_Static_assert(sizeof vita_fixed / sizeof *vita_fixed <= 32, "fixed_applied mask width");
static unsigned fixed_applied;

/* Before main: every later getenv sees these. vita.txt wins over dhd.ini; vita_fixed is the fallback. */
#ifndef DHD_VITA_SETTINGS_TEST
__attribute__((constructor))
#endif
static void settings_first(void)
{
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
    for (unsigned i = 0; i < sizeof vita_fixed / sizeof *vita_fixed; i++) {
        if (!getenv(vita_fixed[i][0])) {
            setenv(vita_fixed[i][0], vita_fixed[i][1], 0);
            fixed_applied |= 1u << i;
        }
    }
}

/* ---- dhd.ini load, read and save (port/render/settings/src/ini.rs rules) ---- */
static const char INI_HEADER[] =
    "; Downhill Revived settings: one \"key = value\" per line. The launcher and\n"
    "; OPTIONS > REVIVED SETTINGS in the game write them here. DHD_* environment variables override them.\n";

static const struct { const char *key, *env; } extra_keys[] = {
    {"width", "DHD_WINDOW_WIDTH"}, {"height", "DHD_WINDOW_HEIGHT"}, {"iso", "DHD_ISO"},
    {"memory_card", "DHD_MEMCARD"}, {"texture_pack", "DHD_TEXTURE_PACK"},
    {"game_options", ""}, {"install_id", ""}, {"keyboard", ""},
    {"pad1", ""}, {"pad2", ""}, {"pad3", ""}, {"pad4", ""},
    {"server", "DHD_NET_SERVER"}, {"name", "DHD_NET_NAME"}, {"room", "DHD_NET_ROOM"},
};

static int ini_disabled(const char *path)
{
    return !path || !*path || !strcasecmp(path, "none") || !strcmp(path, "0");
}

static int is_fixed_default(const char *env)
{
    for (unsigned i = 0; i < sizeof vita_fixed / sizeof *vita_fixed; i++)
        if ((fixed_applied & (1u << i)) && !strcmp(vita_fixed[i][0], env)) return 1;
    return 0;
}

static int lookup_key(const char *key, const char **canon_key, const char **env_out)
{
    for (unsigned i = 0; i < sizeof setting_table / sizeof *setting_table; i++) {
        if (!strcasecmp(key, setting_table[i].key) ||
            (*setting_table[i].env && !strcasecmp(key, setting_table[i].env))) {
            if (canon_key) *canon_key = setting_table[i].key;
            if (env_out) *env_out = setting_table[i].env;
            return 1;
        }
    }
    for (unsigned i = 0; i < sizeof extra_keys / sizeof *extra_keys; i++) {
        if (!strcasecmp(key, extra_keys[i].key) ||
            (*extra_keys[i].env && !strcasecmp(key, extra_keys[i].env))) {
            if (canon_key) *canon_key = extra_keys[i].key;
            if (env_out) *env_out = extra_keys[i].env;
            return 1;
        }
    }
    if (canon_key) *canon_key = key;
    if (env_out) *env_out = "";
    return 0;
}

static int same_key(const char *a, const char *b)
{
    const char *ca, *ea, *cb, *eb;
    lookup_key(a, &ca, &ea);
    lookup_key(b, &cb, &eb);
    if (!strcasecmp(ca, cb)) return 1;
    return *ea && *eb && !strcasecmp(ea, eb);
}

static int valid_kv(const char *key, const char *value)
{
    if (!key || !*key || !value) return 0;
    for (const unsigned char *p = (const unsigned char *)key; *p; p++)
        if (!isalnum(*p) && *p != '_') return 0;
    for (const char *p = value; *p; p++)
        if (*p == '\n' || *p == '\r') return 0;
    return 1;
}

/* Extracts trimmed key and unquoted/comment-stripped value from a single line (without line ending). */
static int parse_line(const char *line, size_t len, char *key, size_t kcap, char *val, size_t vcap)
{
    if (len >= 3 && (unsigned char)line[0] == 0xEF && (unsigned char)line[1] == 0xBB && (unsigned char)line[2] == 0xBF)
        line += 3, len -= 3;
    while (len && (*line == ' ' || *line == '\t' || *line == '\r')) line++, len--;
    while (len && (line[len - 1] == ' ' || line[len - 1] == '\t' || line[len - 1] == '\r')) len--;
    if (!len || *line == ';' || *line == '#' || *line == '[') return 0;
    const char *eq = memchr(line, '=', len);
    if (!eq) return 0;
    size_t kl = (size_t)(eq - line);
    while (kl && (line[kl - 1] == ' ' || line[kl - 1] == '\t')) kl--;
    if (!kl || kl >= kcap) return 0;
    memcpy(key, line, kl);
    key[kl] = 0;

    const char *v = eq + 1;
    size_t vl = len - (size_t)(v - line);
    while (vl && (*v == ' ' || *v == '\t')) v++, vl--;
    if (vl && *v == '"') {
        const char *end = memchr(v + 1, '"', vl - 1);
        if (end) {
            v++;
            vl = (size_t)(end - v);
        }
    } else {
        for (size_t i = 0; i < vl; i++) {
            if ((v[i] == ';' || v[i] == '#') && (i == 0 || v[i - 1] == ' ' || v[i - 1] == '\t')) {
                vl = i;
                break;
            }
        }
        while (vl && (v[vl - 1] == ' ' || v[vl - 1] == '\t')) vl--;
    }
    if (vl >= vcap) vl = vcap - 1;
    memcpy(val, v, vl);
    val[vl] = 0;
    return 1;
}

static char *read_whole(const char *path, size_t *out_len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0 || sz > (1 << 20) || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t got = sz ? fread(buf, 1, (size_t)sz, f) : 0;
    fclose(f);
    buf[got] = 0;
    *out_len = got;
    return buf;
}

static int list_has(const char *list, const char *name)
{
    char needle[80];
    int n = snprintf(needle, sizeof needle, ",%s,", name);
    return n > 0 && (size_t)n < sizeof needle && strstr(list, needle) != NULL;
}

static void list_add(char *list, size_t cap, const char *name)
{
    if (list_has(list, name)) return;
    size_t len = strlen(list);
    if (!len && cap > 1) list[len++] = ',', list[len] = 0;
    snprintf(list + len, cap - len, "%s,", name);
}

int dhd_settings_load(const char *path, DhdSettingsGet get, DhdSettingsSet set, DhdSettingsUnknown unknown)
{
    if (ini_disabled(path) || !get || !set) return 0;
    char overrides[1024] = "", applied[1024] = "";
    for (unsigned i = 0; i < sizeof setting_table / sizeof *setting_table; i++) {
        const char *env = setting_table[i].env;
        if (*env && get(env) && !is_fixed_default(env)) list_add(overrides, sizeof overrides, env);
    }
    for (unsigned i = 0; i < sizeof extra_keys / sizeof *extra_keys; i++) {
        const char *env = extra_keys[i].env;
        if (*env && get(env) && !is_fixed_default(env)) list_add(overrides, sizeof overrides, env);
    }
    if (*overrides) set("DHD_ENV_OVERRIDES", overrides);

    size_t len = 0;
    char *buf = read_whole(path, &len);
    if (!buf) return 0;

    size_t pos = 0;
    while (pos < len) {
        const char *nl = memchr(buf + pos, '\n', len - pos);
        size_t end = nl ? (size_t)(nl - buf) : len;
        char key[128], val[512];
        if (parse_line(buf + pos, end - pos, key, sizeof key, val, sizeof val)) {
            const char *canon = NULL, *env = NULL;
            if (!lookup_key(key, &canon, &env)) {
                if (unknown) unknown(key);
            } else if (*env && *val && !list_has(overrides, env) && !list_has(applied, env)) {
                set(env, val);
                list_add(applied, sizeof applied, env);
            }
        }
        pos = nl ? end + 1 : len;
    }
    free(buf);
    return 1;
}

static int save_one(const char *path, const char *key, const char *value)
{
    if (!valid_kv(key, value)) return 0;
    const char *canon = key;
    lookup_key(key, &canon, NULL);

    size_t len = 0;
    char *old = read_whole(path, &len);
    int quote = *value && (value[0] == ' ' || value[0] == '\t' || strchr(value, ';') || strchr(value, '#'));
    char newline[640];
    int nlen = snprintf(newline, sizeof newline, quote ? "%s = \"%s\"\n" : "%s = %s\n", canon, value);
    if (nlen <= 0 || (size_t)nlen >= sizeof newline) { free(old); return 0; }

    size_t cap = (old ? len : sizeof INI_HEADER) + (size_t)nlen + 8;
    char *out = malloc(cap);
    if (!out) { free(old); return 0; }
    size_t used = 0;
    int replaced = 0;
    if (!old) {
        memcpy(out, INI_HEADER, sizeof INI_HEADER - 1);
        used = sizeof INI_HEADER - 1;
    } else {
        size_t pos = 0;
        while (pos < len) {
            const char *nl = memchr(old + pos, '\n', len - pos);
            size_t line_end = nl ? (size_t)(nl - old) + 1 : len;
            size_t content_len = nl ? (size_t)(nl - old) - pos : len - pos;
            char k[128], v[512];
            if (parse_line(old + pos, content_len, k, sizeof k, v, sizeof v) && same_key(k, canon)) {
                if (!replaced) {
                    memcpy(out + used, newline, (size_t)nlen);
                    used += (size_t)nlen;
                    replaced = 1;
                }
            } else {
                memcpy(out + used, old + pos, line_end - pos);
                used += line_end - pos;
            }
            pos = line_end;
        }
        free(old);
    }
    if (!replaced) {
        if (used && out[used - 1] != '\n') out[used++] = '\n';
        memcpy(out + used, newline, (size_t)nlen);
        used += (size_t)nlen;
    }

    char tmp[512];
    int tn = snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (tn <= 0 || (size_t)tn >= sizeof tmp) { free(out); return 0; }
    FILE *f = fopen(tmp, "wb");
    if (!f) { free(out); return 0; }
    int ok = fwrite(out, 1, used, f) == used && fflush(f) == 0;
    if (fclose(f) != 0) ok = 0;
    free(out);
    if (!ok) { remove(tmp); return 0; }
    /* Vita's sceIoRename fails with EEXIST when the destination already exists. */
    if (rename(tmp, path) != 0 && (remove(path) != 0 || rename(tmp, path) != 0)) {
        remove(tmp);
        return 0;
    }
    return 1;
}

int dhd_settings_save(const char *path, const char *key, const char *value)
{
    if (ini_disabled(path) || !key || !value) return 0;
    if (!strcasecmp(key, "size")) {
        if (!strcasecmp(value, "monitor")) return save_one(path, "width", "monitor") && save_one(path, "height", "monitor");
        char w[16], h[16], extra;
        if (sscanf(value, "%15[0-9]x%15[0-9]%c", w, h, &extra) == 2) return save_one(path, "width", w) && save_one(path, "height", h);
        return 0;
    }
    return save_one(path, key, value);
}

int dhd_settings_read(const char *path, const char *key, char *out, size_t size)
{
    if (ini_disabled(path) || !key) return 0;
    size_t len = 0;
    char *buf = read_whole(path, &len);
    if (!buf) return 0;
    int found = 0;
    size_t pos = 0;
    while (pos < len) {
        const char *nl = memchr(buf + pos, '\n', len - pos);
        size_t end = nl ? (size_t)(nl - buf) : len;
        char k[128], v[512];
        if (parse_line(buf + pos, end - pos, k, sizeof k, v, sizeof v) && same_key(k, key) && *v) {
            if (out && size) snprintf(out, size, "%s", v);
            found = 1;
            break;
        }
        pos = nl ? end + 1 : len;
    }
    free(buf);
    return found;
}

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
