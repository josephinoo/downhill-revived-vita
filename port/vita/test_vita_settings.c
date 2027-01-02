/* cc -Wall -Wextra -Werror -DDHD_VITA_SETTINGS_TEST -Iport/render/include port/vita/test_vita_settings.c -o build/vita/test_vita_settings && build/vita/test_vita_settings
   Checks dhd.ini load, save, read, comment preservation, alias deduplication, and vita.txt > dhd.ini > Vita default precedence. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rust_vita.c"

static char log_vars[2048];
static char log_unknown[256];

static const char *test_get(const char *name) { return getenv(name); }
static void test_set(const char *name, const char *value)
{
    setenv(name, value, 1);
    size_t n = strlen(log_vars);
    snprintf(log_vars + n, sizeof log_vars - n, "%s=%s;", name, value);
}
static void test_unknown(const char *key)
{
    size_t n = strlen(log_unknown);
    snprintf(log_unknown + n, sizeof log_unknown - n, "%s;", key);
}

int main(void)
{
    const char *path = "/tmp/dhd_test_vita_settings.ini";
    remove(path);

    /* Disabled paths do nothing. */
    assert(dhd_settings_save("none", "shadows", "1") == 0);
    assert(dhd_settings_save("0", "shadows", "1") == 0);
    assert(dhd_settings_load("none", test_get, test_set, test_unknown) == 0);
    assert(dhd_settings_read("none", "shadows", log_unknown, sizeof log_unknown) == 0);

    /* Reject bad keys and multiline values. */
    assert(dhd_settings_save(path, "bad key", "1") == 0);
    assert(dhd_settings_save(path, "shadows", "1\nevil=2") == 0);

    /* Save REVIVED SETTINGS and OPTIONS > AUDIO / OTHER (game_options). */
    assert(dhd_settings_save(path, "shadows", "1") == 1);
    assert(dhd_settings_save(path, "unlock_all", "1") == 1);
    assert(dhd_settings_save(path, "game_options", "1 800 808 400 0 1 2 1 1 0 1 0 2 1 1 0") == 1);
    /* Overwriting an existing key updates it in place without duplicating it. */
    assert(dhd_settings_save(path, "DHD_SHADOWS", "0") == 1);
    assert(dhd_settings_save(path, "shadows", "1") == 1);

    char out[256] = "";
    assert(dhd_settings_read(path, "shadows", out, sizeof out) == 1 && !strcmp(out, "1"));
    assert(dhd_settings_read(path, "DHD_SHADOWS", out, sizeof out) == 1 && !strcmp(out, "1"));
    assert(dhd_settings_read(path, "game_options", out, sizeof out) == 1 &&
           !strcmp(out, "1 800 808 400 0 1 2 1 1 0 1 0 2 1 1 0"));
    assert(dhd_settings_read(path, "missing_key", out, sizeof out) == 0);

    /* Verify comments, unknown keys, and non-matching lines are preserved on save. */
    FILE *f = fopen(path, "ab");
    assert(f != NULL);
    fputs("# user comment\nunknown_foo = bar\nparticles = 0 ; inline comment\n", f);
    fclose(f);
    assert(dhd_settings_save(path, "unlock_all", "0") == 1);
    assert(dhd_settings_read(path, "particles", out, sizeof out) == 1 && !strcmp(out, "0"));
    assert(dhd_settings_read(path, "unlock_all", out, sizeof out) == 1 && !strcmp(out, "0"));
    size_t flen = 0;
    char *raw = read_whole(path, &flen);
    assert(raw && strstr(raw, "# user comment") && strstr(raw, "unknown_foo = bar"));
    /* Only one shadows line should exist. */
    char *first = strstr(raw, "shadows = ");
    assert(first && !strstr(first + 1, "shadows = ") && !strstr(raw, "DHD_SHADOWS = "));
    free(raw);

    /* Precedence: vita.txt/env override > dhd.ini > Vita fixed default. */
    unsetenv("DHD_SHADOWS");
    unsetenv("DHD_PARTICLES");
    unsetenv("DHD_UNLOCK_ALL");
    unsetenv("DHD_ENV_OVERRIDES");
    fixed_applied = 0;
    /* Simulate vita.txt forcing DHD_PARTICLES=1 before settings_first() populates Vita defaults. */
    setenv("DHD_PARTICLES", "1", 1);
    settings_first();
    assert(!strcmp(getenv("DHD_SHADOWS"), "0"));   /* Vita default applied */
    log_vars[0] = log_unknown[0] = 0;
    assert(dhd_settings_load(path, test_get, test_set, test_unknown) == 1);
    /* dhd.ini (shadows=1) overrides Vita default (0). */
    assert(!strcmp(getenv("DHD_SHADOWS"), "1"));
    /* vita.txt override (DHD_PARTICLES=1) beats dhd.ini (particles=0) and is marked locked. */
    assert(!strcmp(getenv("DHD_PARTICLES"), "1"));
    assert(getenv("DHD_ENV_OVERRIDES") && strstr(getenv("DHD_ENV_OVERRIDES"), ",DHD_PARTICLES,"));
    assert(!strstr(getenv("DHD_ENV_OVERRIDES"), ",DHD_SHADOWS,"));
    /* Unknown key is reported once; game_options is NOT reported unknown. */
    assert(strstr(log_unknown, "unknown_foo;") && !strstr(log_unknown, "game_options"));

    remove(path);
    puts("test_vita_settings: OK");
    return 0;
}
