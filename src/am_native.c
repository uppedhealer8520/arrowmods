// am_native.c - native (C / C++) plugins: mods/<name>/plugin.dll or plugin.so exporting
// am_plugin_init(const AmHost *). The host table wraps the same internal API as Lua and JS.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "am_api.h"
#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#else
#  include <dlfcn.h>
#endif

static char cur_dir[4096];

static void resolve(char *out, size_t n, const char *p) { am_mod_path(out, n, cur_dir, p); }
#define FAIL(what) do { am_log("  [%s] %s: %s", am_mod_name(), what, err); return 0; } while (0)

// glow: legacy 1/0/-1 flag (1 and -1 = green), or a colour in glow_colour (1..255) when the host
// struct is new enough to have it
static int native_glow(const AmTypeDesc *td) {
    if (td->size >= offsetof(AmTypeDesc, glow_colour) + sizeof td->glow_colour && td->glow_colour > 0) return td->glow_colour;
    return td->glow < 0 ? AM_GLOW_GREEN : td->glow ? AM_GLOW_GREEN : 0;
}
static int h_define(const AmTypeDesc *td) {
    char err[256];
    if (!td || td->size < offsetof(AmTypeDesc, user) + sizeof td->user) { am_log("  [%s] define: AmTypeDesc too small", am_mod_name()); return 0; }
    AmDef d = { td->type, td->key, td->name, td->desc, native_glow(td), td->toolbar < 0 ? 1 : !!td->toolbar,
                0,
                td->tick ? (AmCb){ AM_NATIVE, -1, (void *)td->tick, td->user } : AM_NOCB,
                td->late ? (AmCb){ AM_NATIVE, -1, (void *)td->late, td->user } : AM_NOCB };
    if (td->size >= offsetof(AmTypeDesc, when) + sizeof td->when) d.when = td->when;
    if (td->size >= offsetof(AmTypeDesc, tick_powered) + sizeof td->tick_powered) d.tick_powered = td->tick_powered;
    int id = am_define(&d, err, sizeof err);
    if (!id) FAIL("define");
    if (td->sprite) {
        char path[4096]; resolve(path, sizeof path, td->sprite);
        if (!am_sprite(id, path, err, sizeof err)) FAIL("define: sprite");
    }
    return id;
}
static int h_rules(int type, int colour, const int (*tg)[2], int n) {
    char err[256]; if (!am_rules_set(type, colour, tg, n, err, sizeof err)) FAIL("rules"); return 1;
}
static int h_rules_clear(int type) { char err[256]; if (!am_rules_clear(type, err, sizeof err)) FAIL("rules_clear"); return 1; }
static int h_colour(const char *name) {
    char err[256]; int n = am_colour(name, err, sizeof err); if (!n) FAIL("colour"); return n;
}
static int h_sprite(int type, const char *png) {
    char err[256], path[4096];
    if (!png) return 0;
    resolve(path, sizeof path, png);
    if (!am_sprite(type, path, err, sizeof err)) FAIL("sprite");
    return 1;
}
static int h_toolbar(const int *t, int n) { char err[256]; if (!am_toolbar_group(t, n, err, sizeof err)) FAIL("toolbar"); return 1; }
static int h_on_tick(AmTickFn fn, void *user) { return fn && am_on_tick((AmCb){ AM_NATIVE, -1, (void *)fn, user }); }
static int h_on_late(AmTickFn fn, void *user) { return fn && am_on_late((AmCb){ AM_NATIVE, -1, (void *)fn, user }); }
static void h_log(const char *fmt, ...) {
    char b[1024];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    am_log("%s", b);
}

AM_HIDDEN void am_native_load(const char *path, const char *dir, const char *name) {
    snprintf(cur_dir, sizeof cur_dir, "%s", dir);
#ifdef _WIN32
    HMODULE h = LoadLibraryA(path);
    if (!h) { am_log("  error: cannot load %s (error %lu)", path, (unsigned long)GetLastError()); return; }
    AmPluginInit init = (AmPluginInit)(void *)GetProcAddress(h, "am_plugin_init");
#else
    void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!h) { am_log("  error: cannot load %s: %s", path, dlerror()); return; }
    AmPluginInit init = (AmPluginInit)dlsym(h, "am_plugin_init");
#endif
    if (!init) { am_log("  error: %s has no am_plugin_init", path); return; }
    // One host table per plugin (mod_name and mod_dir differ); kept for the whole game.
    AmHost *host = calloc(1, sizeof *host);
    char *nm = malloc(strlen(name) + 1), *dr = malloc(strlen(dir) + 1);
    if (!host || !nm || !dr) { free(host); free(nm); free(dr); return; }
    strcpy(nm, name); strcpy(dr, dir);
    *host = (AmHost){
        AM_API_VERSION, sizeof(AmHost), nm, dr,
        h_define, h_rules, h_rules_clear, h_sprite, h_toolbar, h_on_tick, h_on_late, am_type_lookup,
        am_get, am_blocked, am_will_receive, am_in_bounds, am_claimed, am_tick,
        am_q_set, am_q_remove, am_q_move, am_q_swap, am_q_rot, am_q_flip, am_q_extra, am_q_signal, am_q_send,
        h_log,
        h_colour,
    };
    if (!init(host)) am_log("  %s refused to load", name);
}
