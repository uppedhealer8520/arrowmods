/* am_plugin.h - the arrowmods mod API for native (C / C++) plugins. API version 2.
 *
 * A plugin is a shared library in its own mod folder:
 *     mods/<name>/plugin.dll   (Windows, also when the game runs under Proton)
 *     mods/<name>/plugin.so    (Linux)
 * It exports one function:
 *     AM_EXPORT int am_plugin_init(const AmHost *host);
 * which runs while mods load (the same alphabetical order as Lua and JS mods). Return 0 to refuse
 * loading. Keep the host pointer: it stays valid for the whole game.
 *
 * Everything here is plain C, so a plugin built with MinGW or MSVC works with either build of
 * arrowmods. New functions are only ever added at the end of AmHost; check host->size before
 * using one added after the version you built against.
 *
 * Plugins are native code with no sandbox: install only plugins you trust.
 * See API.md for the tick order, claims and the rest of the contract.
 */
#ifndef AM_PLUGIN_H
#define AM_PLUGIN_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef _WIN32
#  define AM_EXPORT __declspec(dllexport)
#else
#  define AM_EXPORT __attribute__((visibility("default")))
#endif

#define AM_API_VERSION 2

/* Rotation: 0 up, 1 right, 2 down, 3 left. Up is y - 1. */
typedef struct AmCell {
    int present, type, rot, flip, signal, extra;
} AmCell;

/* The arrow passed to tick and late callbacks. Valid only during the call. */
typedef struct AmArrow {
    int32_t x, y;
    int type, rot, flip, extra, signal;
    int powered;            /* a signal reaches it this tick (the game's own rules, projectiles too) */
    uint32_t tick;
    int hit;                /* a projectile hit it: it is powered this tick because of that (arrowmods 2.1+) */
    int inputs;             /* how many signals are coming in this tick; powered is inputs > 0 (2.5+) */
} AmArrow;

typedef void (*AmArrowFn)(void *user, const AmArrow *a);
typedef void (*AmTickFn)(void *user, uint32_t tick);

typedef struct AmTypeDesc {
    uint32_t size;          /* sizeof(AmTypeDesc) */
    int type;               /* 1..43 to take over a game type, or 0 for a new type with key */
    const char *key;        /* new type: name unique within the mod, e.g. "splitter" */
    const char *name;       /* shown to players */
    const char *desc;       /* tooltip "On activation:" line, may be NULL */
    int glow;               /* glow green while powered: 1, 0, or -1 for the default (1); for another colour use glow_colour */
    int toolbar;            /* put it in the "Mods" toolbar row: 1, 0, or -1 for the default (1) */
    const char *sprite;     /* PNG, relative to the mod's folder, or NULL */
    AmArrowFn tick;         /* phase 3, every arrow of this type, may be NULL */
    AmArrowFn late;         /* phase 5, after this tick's edits are applied, may be NULL */
    void *user;             /* passed back to tick and late */
    int glow_colour;        /* signal colour while powered, 1..255; 0 = use glow (green when on). Added in 2.3 */
    const char *when;       /* tooltip "Activates:" line, may be NULL. Added in 2.5 */
    int tick_powered;       /* if nonzero, tick is only called when the arrow is powered; glow and
                               send rules still apply every tick. A speed hint for types that do
                               nothing while unpowered (the common case). Added in 2.6 */
} AmTypeDesc;

typedef struct AmHost {
    uint32_t api;           /* AM_API_VERSION of the running arrowmods */
    uint32_t size;          /* sizeof(AmHost) of the running arrowmods */
    const char *mod_name;
    const char *mod_dir;

    /* ---- load time only (inside am_plugin_init). Errors go to arrowmods.log. */
    int  (*define)(const AmTypeDesc *d);                     /* the type's ID, or 0 */
    int  (*rules)(int type, int colour, const int (*targets)[2], int n);
    int  (*rules_clear)(int type);
    int  (*sprite)(int type, const char *png_path);
    int  (*toolbar)(const int *types, int n);
    int  (*on_tick)(AmTickFn fn, void *user);
    int  (*on_late)(AmTickFn fn, void *user);
    int  (*type_of)(const char *mod_colon_key);              /* another mod's type, or 0 */

    /* ---- inside callbacks only. Edits return 1 if queued, 0 if refused (see API.md "Claims"). */
    int  (*get)(int32_t x, int32_t y, AmCell *out);          /* 1 if an arrow is there */
    int  (*blocked)(int32_t x, int32_t y);
    int  (*will_receive)(int32_t x, int32_t y);
    int  (*in_bounds)(int32_t x, int32_t y);
    int  (*claimed)(int32_t x, int32_t y);
    uint32_t (*tick)(void);
    int  (*set)(int32_t x, int32_t y, int type, int rot, int flip, int extra);
    int  (*remove)(int32_t x, int32_t y);
    int  (*move)(int32_t x1, int32_t y1, int32_t x2, int32_t y2);
    int  (*swap)(int32_t x1, int32_t y1, int32_t x2, int32_t y2);
    int  (*rotate)(int32_t x, int32_t y, int rot);
    int  (*flip)(int32_t x, int32_t y, int flip);
    int  (*extra)(int32_t x, int32_t y, int value);
    int  (*signal)(int32_t x, int32_t y, int colour);
    int  (*send)(int32_t x, int32_t y);

    /* ---- anytime */
    void (*log)(const char *fmt, ...);

    /* ---- the signal colour (1..15) for a name such as "cyan", or 0. Added in 2.5 */
    int  (*colour)(const char *name);
} AmHost;

typedef int (*AmPluginInit)(const AmHost *host);

#ifdef __cplusplus
}
#endif
#endif
