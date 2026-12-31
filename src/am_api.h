// am_api.h - internal API shared by arrowmods.c and the Lua, JavaScript and native bindings.
// The public, stable contract is am_plugin.h; this header adds what the bindings need.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "am_plugin.h"

#ifdef _WIN32
#  define AM_HIDDEN
#else
#  define AM_HIDDEN __attribute__((visibility("hidden")))
#endif

enum { AM_LUA = 1, AM_JS = 2, AM_NATIVE = 3, AM_PY = 4 };   // who owns a callback
#define AM_NTYPES 64                  // cell type bytes 0..63 (6-bit type field; 0 = empty)
#define AM_NGAME  44                  // types 1..43 exist in the game and have engine send rules
#define AM_FIRST_MOD 44               // mod host types: 44..63
// 2.4: every host type 44..63 stores 256 variants in the high byte of the arrow's extra, so a
// mod type is a logical ID: L = host + variant * AM_NHOST (variant 0 = the host itself, so the IDs
// 44..63 of older versions are unchanged). The pool is shared by all mods, in ID order.
#define AM_NHOST 20
#define AM_NVAR  256
#define AM_MAXTYPES (AM_FIRST_MOD + AM_NHOST * AM_NVAR)   // logical IDs 1..5163

// A callback: a script function (engine + ref) or a native one (fn + user). none: ref < 0 and !fn.
typedef struct { int engine, ref; void *fn, *user; } AmCb;
#define AM_NOCB ((AmCb){ 0, -1, NULL, NULL })

// ---- reading the map: only while a callback runs (the map being ticked); 0 / false otherwise
AM_HIDDEN int  am_get(int32_t x, int32_t y, AmCell *c);    // 1 if an arrow is there
AM_HIDDEN int  am_will_receive(int32_t x, int32_t y);      // a signal is sent into (x,y) next tick
AM_HIDDEN int  am_in_bounds(int32_t x, int32_t y);
AM_HIDDEN int  am_blocked(int32_t x, int32_t y);
AM_HIDDEN int  am_claimed(int32_t x, int32_t y);
AM_HIDDEN uint32_t am_tick(void);
AM_HIDDEN int  am_in_callback(void);

// ---- changing the map: checked and queued during callbacks, applied after the phase (API.md)
AM_HIDDEN int am_q_set(int32_t x, int32_t y, int type, int rot, int flip, int extra);
AM_HIDDEN int am_q_remove(int32_t x, int32_t y);
AM_HIDDEN int am_q_move(int32_t x1, int32_t y1, int32_t x2, int32_t y2);
AM_HIDDEN int am_q_swap(int32_t x1, int32_t y1, int32_t x2, int32_t y2);
AM_HIDDEN int am_q_rot(int32_t x, int32_t y, int rot);
AM_HIDDEN int am_q_flip(int32_t x, int32_t y, int flip);
AM_HIDDEN int am_q_extra(int32_t x, int32_t y, int extra);
AM_HIDDEN int am_q_signal(int32_t x, int32_t y, int colour);
AM_HIDDEN int am_q_send(int32_t x, int32_t y);             // deliver a signal into (x,y) next tick

// 2.7: memory that loop replay knows about (arrows.memory). next: a value is only there during the
// tick after the one that set it. Both calls only in callbacks; they return 1 and the value in *v /
// *old if there was one.
AM_HIDDEN int am_mem_new(int next);                        // a store's number, or -1
AM_HIDDEN int am_mem_get(int store, int64_t k, int64_t *v);
AM_HIDDEN int am_mem_set(int store, int64_t k, int has, int64_t v, int64_t *old);
// 2.7: lock a cell for the next tick (keeps its signal and power, refuses edits by mods).
AM_HIDDEN int am_lock(int32_t x, int32_t y);
AM_HIDDEN int am_locked(int32_t x, int32_t y);             // it is locked in this tick
AM_HIDDEN void am_no_replay(void);                         // the running callback did something a replay would miss

#define AM_GLOW_GREEN 4

// ---- load time (while mods are being loaded): return 0 and fill err on failure
typedef struct {
    int type;               // 1..43 to take over a game type, or 0 with key for a new type
    const char *key, *name, *desc;
    int glow;               // signal colour shown while powered: 0 = none, 1..255 (AM_GLOW_GREEN = 4 is the default)
    int toolbar;            // put it in the "Mods" toolbar row
    int tick_powered;       // 2.6: only call tick when the arrow is powered (glow + sends still run)
    AmCb tick, late;
    const char *when;       // tooltip "Activates:" line (desc is "On activation:"), may be NULL
    int replay;             // 2.7: the callbacks may be replayed when the map loops (Lua: replay = true)
    int watch;              // 2.7: skip late while the cell behind stays the same (Lua: watch = "back")
} AmDef;
AM_HIDDEN int am_define(const AmDef *d, char *err, size_t errn);   // the type's ID, or 0
// The signal colour (1..15) for a colour name such as "cyan". 0 and err on failure.
AM_HIDDEN int am_colour(const char *name, char *err, size_t errn);
AM_HIDDEN int am_toolbar_group(const int *types, int n, char *err, size_t errn);
// Send rule for a type, given for the arrow pointing up and not flipped: targets as (dx,dy) with
// up = (0,-1); each must be one step, one diagonal step or two steps straight. Up to 4 targets.
// colour: the signal colour the arrow sends while lit (0 = any colour; ignored for 44..63).
AM_HIDDEN int am_rules_set(int type, int colour, const int (*targets)[2], int n, char *err, size_t errn);
AM_HIDDEN int am_rules_clear(int type, char *err, size_t errn);
AM_HIDDEN int am_sprite(int type, const char *png_path, char *err, size_t errn);
AM_HIDDEN int am_on_tick(AmCb cb);
AM_HIDDEN int am_on_tick_for(AmCb cb, int type);           // 2.7: only called while an arrow of this mod type is on the map
AM_HIDDEN int am_on_late(AmCb cb);
AM_HIDDEN int am_type_lookup(const char *mod_colon_key);   // 0 if not defined
AM_HIDDEN void am_log(const char *fmt, ...);
// Path of file rel inside a mod's folder dir. Absolute paths and ".." are refused: out is set to
// "" (which no fopen accepts) and 0 is returned.
AM_HIDDEN int am_mod_path(char *out, size_t n, const char *dir, const char *rel);
AM_HIDDEN const char *am_mod_name(void);                   // mod being loaded (for messages)

// ---- implemented by the bindings
AM_HIDDEN void am_lua_load(const char *path, const char *dir, const char *name);
AM_HIDDEN void am_lua_tick(int ref, const AmArrow *a);
AM_HIDDEN void am_lua_global(int ref, uint32_t tick);
AM_HIDDEN void am_js_load(const char *path, const char *dir, const char *name);
AM_HIDDEN void am_js_tick(int ref, const AmArrow *a);
AM_HIDDEN void am_js_global(int ref, uint32_t tick);
AM_HIDDEN void am_py_load(const char *path, const char *dir, const char *name);
AM_HIDDEN void am_py_tick(int ref, const AmArrow *a);
AM_HIDDEN void am_py_global(int ref, uint32_t tick);
AM_HIDDEN void am_native_load(const char *path, const char *dir, const char *name);
