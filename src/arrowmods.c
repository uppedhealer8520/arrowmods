// arrowmods.c - mod loader for Logic Arrows (game build 07d780c972394cf4).
//
// The game's unfinished green arrows (32, 36..41) are no longer built in: they come from the
// greenarrows mod (mods/greenarrows), written against the same API as every other mod.
//
// Mods (API 2, see API.md and mods/README.md): Lua (.lua), JavaScript (.js) and native plugins
// (plugin.dll / plugin.so, am_plugin.h) in a "mods" folder next to this library. A mod can add
// new arrow types 44..63 (IDs kept in arrowmods.ids), take over game types (defining 32 or 36..41
// replaces the built-in one), run per-arrow tick and late callbacks with claimed edits, add
// toolbar rows, change send rules, replace sprites and give arrows names and hover text.
//
// Power follows the game's own rules: a cell is powered on tick N exactly when an ordinary arrow
// in its place would light up on tick N.
//
// Linux: LD_PRELOAD.  Windows: built as dwmapi.dll next to "Logic Arrows.exe" (it forwards every
// dwmapi function to the real one). The game files are never modified; every hooked or called
// function is checked byte-for-byte first and on a different game build nothing is changed.
//
// Log: arrowmods.log next to the library. Verbose: env var ARROWMODS_DEBUG=1 (2 adds traces),
// or a file arrowmods.debug next to the library containing 1 or 2.

#ifdef _WIN32
#  define __USE_MINGW_ANSI_STDIO 1
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  define HIDDEN
#else
#  define _GNU_SOURCE
#  include <dirent.h>
#  include <dlfcn.h>
#  include <link.h>
#  include <pthread.h>
#  include <sys/mman.h>
#  include <sys/stat.h>
#  include <unistd.h>
#  define HIDDEN __attribute__((visibility("hidden")))
#endif
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "am_api.h"

#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#define AM_VERSION "2.3"

enum { T_NORMAL = 1, T_PROJECTILE = 31, T_DETECTOR = 32, T_SCRIPT = 33, T_MESSAGE = 34, T_FLASH = 35,
       T_PISTON = 36, T_SWAP = 37, T_ROTATOR = 38, T_MIRROR = 39, T_RECEIVER = 40, T_SENDER = 41 };

// Who drives each arrow type's tick behaviour.
enum { K_NONE = 0, K_SCRIPT = 2 };
typedef struct {
    uint8_t kind, glow, toolbar;
    AmCb tick, late;        // per-arrow callbacks (phase 3 and phase 5)
    char name[48], mod[64], key[48], desc[256];
} TypeDef;
static TypeDef tdef[AM_NTYPES];
static int managed(unsigned t) { return t < AM_NTYPES && tdef[t].kind != K_NONE; }

// ------------------------------------------------------------- game functions
// Hooked functions list the exact prologue bytes that get moved into the trampoline (whole
// instructions, at least 14 bytes, nothing position-dependent); called functions list their first
// bytes as a build check.
enum {
    F_TOOLBAR,   // PlayerRights::default_toolbar_arrow_groups (sret)
    F_TOOLCFG,   // PlayerRights::toolbar_configuration_groups (sret)
    F_RIGHTS,    // GameToolbarUi::set_player_rights(self, &PlayerRights)
    F_CRIGHTS,   // Controls::set_player_rights(self, &PlayerRights)
    F_QPICK,     // Controls::quick_pick_arrow_type(self, type): checks self+0x9e0 groups
    F_CTLUPD,    // Controls::update(self, ...): runs every frame
    F_UT0, F_UT1, F_UT2,  // chunk_updates::update_tick (map, stats, extra), 3 instantiations
    F_SET_TYPE,  // GameMap::set_arrow_type_and_data(map,x,y,type,0,0x200000000,0)
    F_SNAPSHOT,  // GameMap::restore_snapshot           (bulk change)
    F_CELLCFG,   // GameMap::restore_cell_configuration (undo/redo)
    F_COPYREG,   // ScriptWorld::copy_region             (scripts)
    F_TEX,       // utils::assets::process_texture_bytes(sret, bytes, len, name, name_len)
    F_GET_TYPE,  // GameMap::get_arrow_type(map,x,y) -> u8
    F_SET_SIG,   // GameMap::set_arrow_signal(map,x,y,sig)
    F_SET_FLIP,  // GameMap::set_arrow_flipped(map,x,y,flip,0)
    F_SET_ROT,   // GameMap::set_arrow_rotation(map,x,y,rot,0)
    F_SET_EXTRA, // GameMap::set_arrow_extra(map,x,y,extra,0)
    F_REMOVE,    // GameMap::remove_arrow(map,x,y,0)
    F_ADD_IN,    // chunk_updates::add_incoming_signal_impl(map,x,y,0)
    F_BLOCKED,   // chunk_updates::is_cell_blocked_by_active_blocker(map,x,y)
    F_DESC,      // i18n::arrow_description_text_opt(sret Option<String>, lang, key, key_len, type)
    F_PROJ,      // chunk_updates::projectile_incoming(map, chunk, x, y, amount)
    F_COUNT
};
typedef struct { uint32_t va; uint8_t n; uint8_t b[24]; } Fn;

#ifdef _WIN32
// Windows build of game build 07d780c972394cf4 (exe timestamp 0x6af512a0); RVAs.
#define EXE_STAMP 0x6af512a0u
#define EXE_SIZE  0x57c1000u
#define W12 0x55,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x56,0x57,0x53
#define WBIG(a, b) {W12,0x48,0x81,0xec,a,b,0x00,0x00}
#define WSMALL(a)  {W12,0x48,0x83,0xec,a}
static const Fn FN[F_COUNT] = {
    [F_TOOLBAR]   = {0x5a9cb0, 21, {0x55,0x56,0x57,0x53,0x48,0x83,0xec,0x48,0x48,0x8d,0x6c,0x24,0x40,0x48,0xc7,0x45,0x00,0xfe,0xff,0xff,0xff}},
    [F_TOOLCFG]   = {0x5a9f70, 19, WBIG(0xd8, 0x01)},
    [F_RIGHTS]    = {0x50b080, 19, WBIG(0xa8, 0x00)},
    [F_CRIGHTS]   = {0x68a3f0, 16, {0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x56,0x57,0x55,0x53,0x48,0x83,0xec,0x48}},
    [F_QPICK]     = {0x66b390, 19, WBIG(0xa8, 0x00)},
    [F_CTLUPD]    = {0x671790, 19, WBIG(0x98, 0x01)},
    [F_UT0]       = {0x8a4370, 19, WBIG(0x58, 0x05)},
    [F_UT1]       = {0x8a8f30, 19, WBIG(0xe8, 0x05)},
    [F_UT2]       = {0x8ae900, 19, WBIG(0xf8, 0x05)},
    [F_SET_TYPE]  = {0x8ce560, 19, WBIG(0xe8, 0x00)},
    [F_SNAPSHOT]  = {0x8c5da0, 19, WBIG(0xe8, 0x01)},
    [F_CELLCFG]   = {0x8de200, 16, WSMALL(0x68)},
    [F_COPYREG]   = {0x9414c0, 19, WBIG(0x68, 0x02)},
    [F_TEX]       = {0x7c0270, 19, {0x55,0x56,0x57,0x53,0x48,0x81,0xec,0xa8,0x00,0x00,0x00,0x48,0x8d,0xac,0x24,0x80,0x00,0x00,0x00}},
    [F_GET_TYPE]  = {0x8c55a0, 16, {0x55,0x56,0x57,0x53,0x48,0x83,0xec,0x38,0x48,0x8d,0x6c,0x24,0x30,0x48,0xc7,0x45}},
    [F_SET_SIG]   = {0x8c8040, 16, {W12,0x48,0x81,0xec,0x28}},
    [F_SET_FLIP]  = {0x8c88d0, 16, WSMALL(0x48)},
    [F_SET_ROT]   = {0x8cc330, 16, WSMALL(0x48)},
    [F_SET_EXTRA] = {0x8c57e0, 16, {0x55,0x41,0x57,0x41,0x56,0x41,0x54,0x56,0x57,0x53,0x48,0x83,0xec,0x50,0x48,0x8d}},
    [F_REMOVE]    = {0x8c50a0, 16, {0x55,0x41,0x57,0x41,0x56,0x56,0x57,0x53,0x48,0x83,0xec,0x48,0x48,0x8d,0x6c,0x24}},
    [F_ADD_IN]    = {0x8e9250, 17, {0x55,0x41,0x57,0x41,0x56,0x56,0x57,0x53,0x48,0x83,0xec,0x48,0x48,0x8d,0x6c,0x24,0x40}},
    [F_BLOCKED]   = {0x8f18a0, 16, {W12,0x48,0x81,0xec,0xb8}},
    [F_DESC]      = {0x7bfdb0, 19, {0x55,0x56,0x57,0x53,0x48,0x81,0xec,0x88,0x00,0x00,0x00,0x48,0x8d,0xac,0x24,0x80,0x00,0x00,0x00}},
    [F_PROJ]      = {0x8e1f60, 21, {0x55,0x56,0x57,0x53,0x48,0x83,0xec,0x48,0x48,0x8d,0x6c,0x24,0x40,0x48,0xc7,0x45,0x00,0xfe,0xff,0xff,0xff}},
};
#define VA_RULES 0x540ad50   // send_rule_table: [SendRuleDirections; 44] (42 bytes each)
// Renderer type limit: "mov $26,reg; cmp $43,%al; ja" draws every type above 43 as type 26.
// The limit byte is raised to 63 so mod types 44..63 are drawn with their own atlas cell.
#define RENDER_PATCHES \
    { 0x63cc38, 7, {0x41,0xb0,0x1a,0x3c,0x2b,0x0f,0x87}, 4 },  /* GameRender::render_base */ \
    { 0x63cc84, 7, {0x41,0xb0,0x1a,0x3c,0x2b,0x0f,0x87}, 4 },  /* GameRender::render_base */ \
    { 0x7c34b1, 6, {0x40,0xb5,0x1a,0x3c,0x2b,0x77}, 4 },       /* push_signal_highlight_instance */ \
    { 0x7c39dc, 5, {0xb3,0x1a,0x3c,0x2b,0x77}, 3 },            /* encode_chunk_arrow_instance */
#else
// Linux build 07d780c972394cf4; addresses relative to the load base.
#define L10 0x55,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53
#define PRO_BIG(a, b)   {L10,0x48,0x81,0xec,a,b,0x00,0x00}
#define PRO_SMALL(a, m) {L10,0x48,0x83,0xec,a,0x48,0x89,m}
static const Fn FN[F_COUNT] = {
    [F_TOOLBAR]   = {0x45c9bf0, 17, {0x41,0x57,0x41,0x56,0x53,0x48,0x83,0xec,0x20,0x48,0x89,0xfb,0xbf,0xc0,0x00,0x00,0x00}},
    [F_TOOLCFG]   = {0x45c9e90, 17, PRO_BIG(0x88, 0x01)},
    [F_RIGHTS]    = {0x4564bd0, 17, PRO_SMALL(0x68, 0xf3)},
    [F_CRIGHTS]   = {0x46784c0, 17, PRO_SMALL(0x28, 0xfb)},
    [F_QPICK]     = {0x465ce30, 17, PRO_BIG(0x98, 0x00)},
    [F_CTLUPD]    = {0x46624f0, 17, PRO_BIG(0x88, 0x01)},
    [F_UT0]       = {0x4844200, 17, PRO_BIG(0x28, 0x05)},
    [F_UT1]       = {0x48481c0, 17, PRO_BIG(0x88, 0x05)},
    [F_UT2]       = {0x484d080, 17, PRO_BIG(0xb8, 0x05)},
    [F_SET_TYPE]  = {0x486ca90, 17, PRO_BIG(0xb8, 0x00)},
    [F_SNAPSHOT]  = {0x4865950, 17, PRO_BIG(0x38, 0x01)},
    [F_CELLCFG]   = {0x487ac70, 17, PRO_SMALL(0x38, 0xd3)},
    [F_COPYREG]   = {0x48d8940, 17, PRO_BIG(0x38, 0x02)},
    [F_TEX]       = {0x475edb0, 15, {0x41,0x57,0x41,0x56,0x53,0x48,0x81,0xec,0x80,0x00,0x00,0x00,0x49,0x89,0xfe}},
    [F_GET_TYPE]  = {0x48652a0, 8, {0x41,0x56,0x53,0x50,0x89,0xf1,0xc1,0xf9}},
    [F_SET_SIG]   = {0x4867810, 8, {0x55,0x41,0x57,0x41,0x56,0x41,0x55,0x41}},
    [F_SET_FLIP]  = {0x4867eb0, 8, {0x55,0x41,0x57,0x41,0x56,0x41,0x55,0x41}},
    [F_SET_ROT]   = {0x486ad00, 8, {0x55,0x41,0x57,0x41,0x56,0x41,0x55,0x41}},
    [F_SET_EXTRA] = {0x4865490, 8, {0x55,0x41,0x57,0x41,0x56,0x41,0x55,0x41}},
    [F_REMOVE]    = {0x4864e80, 8, {0x55,0x41,0x57,0x41,0x56,0x53,0x50,0x89}},
    [F_ADD_IN]    = {0x4884a70, 15, {0x55,0x41,0x57,0x41,0x56,0x41,0x54,0x53,0x48,0x83,0xec,0x10,0x48,0x89,0xfb}},
    [F_BLOCKED]   = {0x488bfc0, 8, {0x55,0x41,0x57,0x41,0x56,0x41,0x55,0x41}},
    [F_DESC]      = {0x475e9a0, 17, {0x55,0x41,0x57,0x41,0x56,0x41,0x54,0x53,0x48,0x83,0xec,0x50,0x89,0xf5,0x49,0x89,0xfe}},
    // ends with jne rel32 (6 bytes): hook() rewrites it in the trampoline
    [F_PROJ]      = {0x487e850, 19, {0x41,0x57,0x41,0x56,0x41,0x54,0x53,0x50,0x48,0x83,0x7e,0x10,0x00,0x0f,0x85,0x2d,0x01,0x00,0x00}},
};
#define VA_RULES 0x54c8210   // send_rule_table: [SendRuleDirections; 44] (42 bytes each)
#define RENDER_PATCHES \
    { 0x463c0c8, 7, {0x41,0xb2,0x1a,0x3c,0x2b,0x0f,0x87}, 4 }, /* GameRender::render_base */ \
    { 0x463c114, 7, {0x41,0xb2,0x1a,0x3c,0x2b,0x0f,0x87}, 4 }, /* GameRender::render_base */ \
    { 0x4761c99, 6, {0x41,0xb6,0x1a,0x3c,0x2b,0x48}, 4 },      /* push_signal_highlight_instance */ \
    { 0x47621ba, 5, {0xb3,0x1a,0x3c,0x2b,0x77}, 3 },           /* encode_chunk_arrow_instance */
#endif
typedef struct { uint32_t va; uint8_t n, b[8], at; } BytePatch;
// Main menu status line: the build label in the bottom-right corner is "<date>" built from a
// &'static str slot, or format!("{} demo", date) in the demo build. The branches on the demo flag
// are forced to the format path, the template becomes "{}" and the slot points at our text.
typedef struct { uint32_t va; uint8_t n, b[8], to[8]; } MenuPatch;
#ifdef _WIN32
#define MENU_DATE 0x2632fb0
#define MENU_SLOT 0x2632fb8
#define MENU_TMPL 0x2632fc8
static const MenuPatch MENU[] = {
    { 0x527c8e, 2, {0x75,0x1b}, {0xeb,0x1b} },
    { 0x527ca9, 2, {0x74,0x72}, {0x90,0x90} },
    { 0x527d1b, 2, {0x75,0x8e}, {0xeb,0x8e} },
};
#else
#define MENU_DATE 0x2142f0
#define MENU_SLOT 0x540eac0
#define MENU_TMPL 0x1cd965
static const MenuPatch MENU[] = {
    { 0x4578500, 2, {0x74,0x6f}, {0x90,0x90} },
    { 0x457856f, 2, {0x75,0x91}, {0xeb,0x91} },
    { 0x4578a7b, 6, {0x0f,0x85,0x81,0xfa,0xff,0xff}, {0xe9,0x82,0xfa,0xff,0xff,0x90} },
};
#endif
static const uint8_t MENU_TMPL_OLD[8] = {0xc0,0x05,' ','d','e','m','o',0x00}, MENU_TMPL_NEW[2] = {0xc0,0x00};
static char menu_text[160];
static int loading_now;   // mods are being loaded (load errors are counted)
static int menu_ok, mods_ok, mods_failed, cur_mod_failed;
static const BytePatch RENDER[] = { RENDER_PATCHES };
#define NRENDER (sizeof RENDER / sizeof *RENDER)

// Send-rule target codes -> (dx,dy), same source: 0-3 one step, 4-7 diagonals, 8-11 two steps.
static const int8_t CODE_OFF[12][2] = { {0,-1},{1,0},{0,1},{-1,0}, {1,-1},{1,1},{-1,1},{-1,-1}, {0,-2},{2,0},{0,2},{-2,0} };
#define NRULES AM_NGAME   // entries in the game's send-rule table (types 0..43)
#define GLOW 4       // signal colour 4 is drawn green by the game's shaders

// GameMap fields
#define MAP_BOUNDED 0xf0
#define MAP_HALF    0xf4
#define MAP_CTRL    0x138
#define MAP_MASK    0x140
#define MAP_ITEMS   0x150
#define MAP_REBUILD 0x47e     // bool: update_tick rebuilds the whole signal network first
// Rc<RefCell<Chunk>> fields (from the Rc pointer)
#define CH_BORROW   0x10
#define CH_CELLS    0x180
#define CH_CX       0x5168
#define CH_CY       0x516c
// 12-byte cell record
#define R_EXTRA  0
#define R_TYPE   2
#define R_ROT    3
#define R_SIGNAL 4
#define R_FLIP   8
#define RULE_SIZE 42

typedef uint8_t (*get_type_fn)(void *, int32_t, int32_t);
typedef void    (*set_sig_fn)(void *, int32_t, int32_t, uint32_t);
typedef void    (*set_u_fn)(void *, int32_t, int32_t, uint32_t, uint32_t);
typedef void    (*set_type_fn)(void *, int32_t, int32_t, uint32_t, uint32_t, uint64_t, uint64_t);
typedef void    (*xy_u_fn)(void *, int32_t, int32_t, uint32_t);
typedef uint8_t (*blocked_fn)(void *, int32_t, int32_t);
typedef void   *(*fn6)(void *, void *, void *, void *, void *, void *);
typedef void    (*tex_fn)(void *, const uint8_t *, size_t, const char *, size_t);

static uintptr_t base;
static int debug;
static char logpath[4096], libdir[4096];

#ifdef _WIN32
static CRITICAL_SECTION mu;                 // recursive
#define LOCK()   EnterCriticalSection(&mu)
#define UNLOCK() LeaveCriticalSection(&mu)
// Rust's System allocator on Windows: HeapAlloc on the process heap (alignment <= 16).
static void *game_alloc(size_t n) { return HeapAlloc(GetProcessHeap(), 0, n); }
static void *game_realloc(void *p, size_t n) { return HeapReAlloc(GetProcessHeap(), 0, p, n); }
#define PATHSEP '\\'
#else
static pthread_mutex_t mu = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
#define LOCK()   pthread_mutex_lock(&mu)
#define UNLOCK() pthread_mutex_unlock(&mu)
static void *game_alloc(size_t n) { return malloc(n); }
static void *game_realloc(void *p, size_t n) { return realloc(p, n); }
#define PATHSEP '/'
#endif

static get_type_fn g_get_type;
static set_sig_fn  g_set_sig;
static set_u_fn    g_set_flip, g_set_rot, g_set_extra;
static set_type_fn g_set_type;
static xy_u_fn     g_remove, g_add_in;
static blocked_fn  g_blocked;

static fn6 orig_toolbar, orig_toolcfg;
static fn6 orig_ut[3];
static tex_fn orig_tex;

static void logf_(const char *fmt, ...) {
    char b[1024];
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if (n > (int)sizeof b - 1) n = sizeof b - 1;
    FILE *f = fopen(logpath, "ab");
    if (f) { fwrite(b, 1, (size_t)n, f); fclose(f); }
}
#define DBG(...) do { if (debug >= 2) logf_(__VA_ARGS__); } while (0)

HIDDEN int am_mod_path(char *out, size_t n, const char *dir, const char *rel) {
    if (n) out[0] = 0;
    if (!rel || !rel[0] || rel[0] == '/' || rel[0] == '\\' || strchr(rel, ':')) return 0;
    for (const char *s = rel; *s; ) {             // no ".." component
        const char *e = s; while (*e && *e != '/' && *e != '\\') e++;
        if (e - s == 2 && s[0] == '.' && s[1] == '.') return 0;
        s = *e ? e + 1 : e;
    }
    int w = snprintf(out, n, "%s%c%s", dir, PATHSEP, rel);
    if (w < 0 || (size_t)w >= n) { if (n) out[0] = 0; return 0; }
    return 1;
}

HIDDEN void am_log(const char *fmt, ...) {
    if (loading_now && !strncmp(fmt, "  error", 7)) cur_mod_failed = 1;
    char b[1024];
    va_list ap; va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    logf_("%s\n", b);
}

// ----------------------------------------------------------------- patching
static uint8_t *tramp_pool;
static int tramp_used;

static int write_code(void *at, const void *bytes, size_t n) {
#ifdef _WIN32
    DWORD old;
    if (!VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old)) return 0;
    memcpy(at, bytes, n);
    VirtualProtect(at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, n);
#else
    long pg = sysconf(_SC_PAGESIZE);
    uintptr_t lo = (uintptr_t)at & ~(uintptr_t)(pg - 1);
    uintptr_t hi = ((uintptr_t)at + n + pg - 1) & ~(uintptr_t)(pg - 1);
    if (mprotect((void *)lo, hi - lo, PROT_READ | PROT_WRITE | PROT_EXEC)) return 0;
    memcpy(at, bytes, n);
    mprotect((void *)lo, hi - lo, PROT_READ | PROT_EXEC);
#endif
    return 1;
}

static int code_ok(int id) { return memcmp((void *)(base + FN[id].va), FN[id].b, FN[id].n) == 0; }

// Replace the first FN[id].n bytes (whole instructions) with an absolute jump to repl; the
// trampoline runs those bytes and jumps back, so it behaves as the original function.
static void *hook(int id, void *repl, const char *name) {
    uint8_t *f = (uint8_t *)(base + FN[id].va);
    size_t n = FN[id].n;
    if (n < 14 || n > 24 || !code_ok(id)) { logf_("%s: code differs from expected, not hooked\n", name); return NULL; }
    uint8_t *t = tramp_pool + 64 * tramp_used++;
    uintptr_t back = (uintptr_t)f + n;
    if (f[n - 6] == 0x0f && (f[n - 5] & 0xf0) == 0x80) {
        // The copied code ends with a conditional jump rel32, which can't run from the trampoline
        // as it is: jcc over the jump back to an absolute jump to the original target.
        int32_t rel; memcpy(&rel, f + n - 2 - 2, 4);
        uintptr_t target = (uintptr_t)f + n + rel;
        size_t k = n - 6;
        memcpy(t, f, k);
        t[k] = 0x0f; t[k + 1] = f[n - 5]; int32_t skip = 14; memcpy(t + k + 2, &skip, 4);
        uint8_t *j = t + k + 6;
        j[0] = 0xff; j[1] = 0x25; memset(j + 2, 0, 4); memcpy(j + 6, &back, 8);
        j += 14;
        j[0] = 0xff; j[1] = 0x25; memset(j + 2, 0, 4); memcpy(j + 6, &target, 8);
    } else {
        memcpy(t, f, n);
        t[n] = 0xff; t[n + 1] = 0x25; memset(t + n + 2, 0, 4); memcpy(t + n + 6, &back, 8);
    }
    uint8_t patch[24];
    uintptr_t r = (uintptr_t)repl;
    patch[0] = 0xff; patch[1] = 0x25; memset(patch + 2, 0, 4); memcpy(patch + 6, &r, 8);
    memset(patch + 14, 0x90, n - 14);                      // never executed
    if (!write_code(f, patch, n)) { logf_("%s: could not write code\n", name); return NULL; }
    DBG("%s hooked\n", name);
    return t;
}

// "Notify, then continue" stubs: they call a C function with the original arguments and then jump
// into the original function untouched, so they work whatever the original's full signature is.
// All argument registers (integer and vector) are preserved; the stack is never rewritten.
#ifdef _WIN32
// Windows x64: arguments in rcx, rdx, r8, r9 (+ xmm0-3); the callee gets 32 bytes of shadow space.
// On entry rsp is 8 mod 16; 4 pushes + 0x68 bring it back to 0 mod 16 for the call.
#define NOTIFY_STUB(stub, cfn, orig)                                                         \
    void *orig;                                                                              \
    __asm__(".text\n.p2align 4\n.globl " #stub "\n" #stub ":\n"                              \
            "push %rcx\npush %rdx\npush %r8\npush %r9\n"                                     \
            "sub $0x68,%rsp\n"                                                               \
            "movdqu %xmm0,0x20(%rsp)\nmovdqu %xmm1,0x30(%rsp)\n"                             \
            "movdqu %xmm2,0x40(%rsp)\nmovdqu %xmm3,0x50(%rsp)\n"                             \
            "call " #cfn "\n"                                                                \
            "movdqu 0x20(%rsp),%xmm0\nmovdqu 0x30(%rsp),%xmm1\n"                             \
            "movdqu 0x40(%rsp),%xmm2\nmovdqu 0x50(%rsp),%xmm3\n"                             \
            "add $0x68,%rsp\n"                                                               \
            "pop %r9\npop %r8\npop %rdx\npop %rcx\n"                                         \
            "jmp *" #orig "(%rip)\n");                                                       \
    extern void stub(void);
#else
#define NOTIFY_STUB(stub, cfn, orig)                                                         \
    HIDDEN void *orig;                                                                       \
    __asm__(".text\n.p2align 4\n.globl " #stub "\n.hidden " #stub "\n" #stub ":\n"           \
            "push %rdi\npush %rsi\npush %rdx\npush %rcx\npush %r8\npush %r9\npush %rax\n"    \
            "sub $0x80,%rsp\n"                                                               \
            "movdqu %xmm0,0x00(%rsp)\nmovdqu %xmm1,0x10(%rsp)\nmovdqu %xmm2,0x20(%rsp)\n"    \
            "movdqu %xmm3,0x30(%rsp)\nmovdqu %xmm4,0x40(%rsp)\nmovdqu %xmm5,0x50(%rsp)\n"    \
            "movdqu %xmm6,0x60(%rsp)\nmovdqu %xmm7,0x70(%rsp)\n"                             \
            "call " #cfn "\n"                                                                \
            "movdqu 0x00(%rsp),%xmm0\nmovdqu 0x10(%rsp),%xmm1\nmovdqu 0x20(%rsp),%xmm2\n"    \
            "movdqu 0x30(%rsp),%xmm3\nmovdqu 0x40(%rsp),%xmm4\nmovdqu 0x50(%rsp),%xmm5\n"    \
            "movdqu 0x60(%rsp),%xmm6\nmovdqu 0x70(%rsp),%xmm7\n"                             \
            "add $0x80,%rsp\n"                                                               \
            "pop %rax\npop %r9\npop %r8\npop %rcx\npop %rdx\npop %rsi\npop %rdi\n"           \
            "jmp *" #orig "(%rip)\n");                                                       \
    extern void stub(void);
#endif

// --------------------------------------------------------------- toolbar rows
// Rows added to every toolbar group list the game builds: the green row, the "Mods" row (types
// mods defined with toolbar = true) and any rows mods asked for.
typedef struct { size_t cap; uint8_t *ptr; size_t len; } VecU8;
typedef struct { size_t cap; VecU8 *ptr; size_t len; } VecVecU8;
#define MAX_ROWS 12
#define MAX_ROW_LEN 16
typedef struct { uint8_t t[MAX_ROW_LEN]; uint8_t n; } Row;
static Row rows[MAX_ROWS]; static int nrows;
static Row modrow;                 // the "Mods" row (types defined with toolbar = true), added last
static int rows_frozen;            // the first toolbar has been built: rows can't change any more
static int render_ok;              // the renderer draws types 44..63

static void add_rows(VecVecU8 *v) {
    if (!v || v->len > 64) return;
    for (int r = 0; r < nrows; r++) {
        int have = 0;
        for (size_t i = 0; i < v->len && !have; i++)
            if (v->ptr[i].len == rows[r].n && memcmp(v->ptr[i].ptr, rows[r].t, rows[r].n) == 0) have = 1;
        if (have) continue;
        if (v->len == v->cap) {
            VecU8 *np = v->cap ? game_realloc(v->ptr, (v->cap + 1) * sizeof *np) : game_alloc(sizeof *np);
            if (!np) return;
            v->ptr = np; v->cap++;
        }
        uint8_t *g = game_alloc(rows[r].n);
        if (!g) return;
        memcpy(g, rows[r].t, rows[r].n);
        v->ptr[v->len++] = (VecU8){ rows[r].n, g, rows[r].n };
    }
    rows_frozen = 1;
}
static void *hk_toolbar(void *o, void *a, void *b, void *c, void *d, void *e) { orig_toolbar(o, a, b, c, d, e); add_rows(o); return o; }
static void *hk_toolcfg(void *o, void *a, void *b, void *c, void *d, void *e) { orig_toolcfg(o, a, b, c, d, e); add_rows(o); return o; }
// set_player_rights(self, &rights): add the rows to the rights before the original copies them.
HIDDEN void note_rights(void *self, void *rights) { (void)self; add_rows(rights); }
// quick_pick_arrow_type(self, type): it checks Controls' own group list.
HIDDEN void note_qpick(void *ctl, unsigned type) {
    if (managed(type & 0xff)) add_rows((VecVecU8 *)((uint8_t *)ctl + 0x9e0));
}
// Controls keeps its own copy of the allowed-arrow groups and checks it when picking, placing,
// pasting, copying and rotating; without the rows, pasted mod arrows are dropped.
// Controls::update runs every frame, so the rows are (re)added there; a no-op once present.
HIDDEN void note_controls(void *ctl) { add_rows((VecVecU8 *)((uint8_t *)ctl + 0x9e0)); }
NOTIFY_STUB(stub_rights,  note_rights,   orig_rights)
NOTIFY_STUB(stub_crights, note_rights,   orig_crights)
NOTIFY_STUB(stub_qpick,   note_qpick,    orig_qpick)
NOTIFY_STUB(stub_ctlupd,  note_controls, orig_ctlupd)

// ---------------------------------------------------------------- rules
static uint8_t *rule(int t) { return (uint8_t *)(base + VA_RULES) + t * RULE_SIZE; }
static int rules_ready(void) { return rule(T_NORMAL)[0] == 1; }   // built lazily by the game

// Rule changes from mods wait until the game has built its table, then are copied in; every map
// rebuilds its signal network on its next tick.
static struct { uint8_t set, bytes[RULE_SIZE]; } rule_patch[NRULES];
static int rule_patches_pending;
static uint32_t rules_gen;
static void apply_rule_patches(void) {
    if (!rule_patches_pending || !rules_ready()) return;
    for (int t = 0; t < NRULES; t++) if (rule_patch[t].set) memcpy(rule(t), rule_patch[t].bytes, RULE_SIZE);
    rule_patches_pending = 0;
    rules_gen++;
    logf_("send rules changed by mods applied\n");
}

// --------------------------------------------- chunk lookup (the game's own hash table)
// Small direct-mapped cache of chunk lookups. It is only trusted while the map and its table
// (ctrl pointer, item count) are unchanged, and it is cleared at the start of every tick pass and
// after every edit the mod makes, so it never outlives a chunk.
#define CC_N 64
static struct { uint32_t k, gen; uint8_t *c; } cc[CC_N];
static uint32_t cc_gen = 1;
static void *memo_map; static uint8_t *memo_ctrl; static size_t memo_items;
typedef struct { char k[128]; uint8_t id; } RegEnt;
static RegEnt reg[AM_NTYPES];      // ID registry (see "ID registry" below)
static void memo_reset(void) { memo_map = NULL; }

static uint8_t *chunk_lookup(void *map, int32_t cx, int32_t cy);
static uint8_t *chunk_at(void *map, int32_t cx, int32_t cy) {
    uint8_t *m = map;
    uint8_t *ctrl = *(uint8_t **)(m + MAP_CTRL);
    size_t items = *(size_t *)(m + MAP_ITEMS);
    if (map != memo_map || ctrl != memo_ctrl || items != memo_items) {
        if (++cc_gen == 0) { memset(cc, 0, sizeof cc); cc_gen = 1; }
        memo_map = map; memo_ctrl = ctrl; memo_items = items;
    }
    uint32_t k = ((uint32_t)cx << 16) | ((uint32_t)cy & 0xffff);
    unsigned slot = ((unsigned)cx * 7u + (unsigned)cy) & (CC_N - 1);
    if (cc[slot].gen == cc_gen && cc[slot].k == k) return cc[slot].c;
    uint8_t *c = chunk_lookup(map, cx, cy);
    cc[slot].k = k; cc[slot].gen = cc_gen; cc[slot].c = c;
    return c;
}
static uint8_t *chunk_lookup(void *map, int32_t cx, int32_t cy) {
    uint8_t *m = map;
    if (!*(size_t *)(m + MAP_ITEMS)) return NULL;
    uint8_t *ctrl = *(uint8_t **)(m + MAP_CTRL);
    size_t mask = *(size_t *)(m + MAP_MASK);
    uint32_t k = ((uint32_t)cx << 16) | ((uint32_t)cy & 0xffff);
    uint64_t h = (uint64_t)((k >> 16) ^ k) * 0x517cc1b727220a95ull;
    uint8_t h2 = (uint8_t)(h >> 57);
    size_t pos = (size_t)((h >> 32) ^ h) & mask;
    for (size_t stride = 0; stride <= mask + 16; ) {
        const uint8_t *g = ctrl + pos;
        for (int i = 0; i < 16; i++)
            if (g[i] == h2) {
                uint8_t *b = ctrl - (((pos + i) & mask) + 1) * 16;
                if (*(uint32_t *)b == k) return *(uint8_t **)(b + 8);
            }
        for (int i = 0; i < 16; i++) if (g[i] == 0xff) return NULL;
        stride += 16; pos = (pos + stride) & mask;
    }
    return NULL;
}

static uint8_t *rec_at(void *map, int32_t x, int32_t y) {
    uint8_t *c = chunk_at(map, x >> 4, y >> 4);
    if (!c || *(int64_t *)(c + CH_BORROW) != 0) return NULL;
    return c + CH_CELLS + ((y & 15) * 16 + (x & 15)) * 12;
}
static uint8_t type_at(void *map, int32_t x, int32_t y) { uint8_t *r = rec_at(map, x, y); return r ? r[R_TYPE] : 0; }

static int in_bounds(void *map, int32_t x, int32_t y) {
    if (*(int32_t *)((uint8_t *)map + MAP_BOUNDED) != 1) return 1;
    int32_t half = *(int32_t *)((uint8_t *)map + MAP_HALF) / 2;
    int32_t cx = x >> 4, cy = y >> 4;
    return cx >= -half && cx <= half && cy >= -half && cy <= half;
}

// ----------------------------------------------------- per-arrow state
typedef struct {
    void *map; int32_t x, y;
    uint8_t used, type, listed;
    uint8_t powered;       // power computed for the current tick
    uint32_t ptick;        // tick the power value belongs to
    uint32_t push_tick;    // a mod sent a signal into it for this tick
    uint32_t hit_tick;     // a projectile hits it on this tick
} St;
static St *st; static size_t stcap, stcount;
static void relink_all(void);   // St entries move on rehash: lists keep pointers to them

static size_t sthash(void *m, int32_t x, int32_t y) {
    uint64_t h = (uint64_t)(uintptr_t)m * 0x9E3779B97F4A7C15ull ^ (uint64_t)(uint32_t)x * 0xC2B2AE3D27D4EB4Full ^ (uint64_t)(uint32_t)y * 0x165667B19E3779F9ull;
    return (size_t)(h ^ (h >> 29));
}
static void st_rehash(size_t ncap) {
    St *old = st; size_t ocap = stcap;
    St *n = calloc(ncap, sizeof *n);
    if (!n) return;
    st = n; stcap = ncap; stcount = 0;
    for (size_t i = 0; i < ocap; i++) if (old[i].used && old[i].listed) {
        size_t h = sthash(old[i].map, old[i].x, old[i].y) & (stcap - 1);
        while (st[h].used) h = (h + 1) & (stcap - 1);
        st[h] = old[i]; stcount++;
    }
    free(old);
    relink_all();
}
static St *st_find(void *m, int32_t x, int32_t y) {
    if (!stcap) return NULL;
    for (size_t h = sthash(m, x, y) & (stcap - 1); st[h].used; h = (h + 1) & (stcap - 1))
        if (st[h].map == m && st[h].x == x && st[h].y == y) return &st[h];
    return NULL;
}
static St *st_get(void *m, int32_t x, int32_t y, uint8_t type) {
    St *s = st_find(m, x, y);
    if (!s) {
        if (stcount * 2 + 2 > stcap) st_rehash(stcap < 256 ? 256 : stcount * 4 > stcap ? stcap * 2 : stcap);
        if (!stcap) return NULL;
        size_t h = sthash(m, x, y) & (stcap - 1);
        while (st[h].used) h = (h + 1) & (stcap - 1);
        s = &st[h]; memset(s, 0, sizeof *s);
        s->map = m; s->x = x; s->y = y; s->used = 1; s->type = type;
        stcount++;
    } else if (s->type != type) {
        uint8_t listed = s->listed;
        memset(&s->powered, 0, sizeof *s - offsetof(St, powered));
        s->type = type; s->listed = listed;
    }
    return s;
}

// ------------------------------------------------ managed arrow list per map
typedef struct { int32_t x, y; St *s; } Pos;
typedef struct {
    void *map, *ctrl; size_t items;
    uint32_t epoch, tick, rules_gen; uint64_t used_at;
    Pos *g; size_t n, cap;
} MapSt;
#define NMAPS 8
static MapSt maps[NMAPS];
static uint32_t g_epoch = 1;      // bumped by bulk edits; a map whose epoch differs is rescanned
static uint64_t use_clock;

static void relink_all(void) {
    for (int i = 0; i < NMAPS; i++)
        for (size_t j = 0; j < maps[i].n; j++) maps[i].g[j].s = st_find(maps[i].map, maps[i].g[j].x, maps[i].g[j].y);
}
static MapSt *map_find(void *map) {
    for (int i = 0; i < NMAPS; i++) if (maps[i].map == map) return &maps[i];
    return NULL;
}
static MapSt *map_get(void *map) {
    MapSt *m = map_find(map);
    if (!m) {
        m = &maps[0];
        for (int i = 1; i < NMAPS; i++) if (maps[i].used_at < m->used_at) m = &maps[i];
        for (size_t i = 0; i < m->n; i++) if (m->g[i].s) m->g[i].s->listed = 0;
        Pos *g = m->g; size_t cap = m->cap;
        memset(m, 0, sizeof *m);
        m->map = map; m->g = g; m->cap = cap;      // epoch 0 -> rescanned on first use
    }
    m->used_at = ++use_clock;
    return m;
}
static void list_add(MapSt *m, int32_t x, int32_t y, uint8_t type) {
    St *s = st_get(m->map, x, y, type);
    if (!s || s->listed) return;
    if (m->n == m->cap) {
        size_t n = m->cap ? m->cap * 2 : 64;
        Pos *p = realloc(m->g, n * sizeof *p);
        if (!p) return;
        m->g = p; m->cap = n;
    }
    m->g[m->n++] = (Pos){ x, y, s };
    s->listed = 1;
}
static void rescan(MapSt *m) {
    for (size_t i = 0; i < m->n; i++) if (m->g[i].s) m->g[i].s->listed = 0;
    m->n = 0;
    uint8_t *mp = m->map;
    size_t items = *(size_t *)(mp + MAP_ITEMS);
    if (items) {
        uint8_t *ctrl = *(uint8_t **)(mp + MAP_CTRL);
        size_t mask = *(size_t *)(mp + MAP_MASK);
        for (size_t i = 0; i <= mask; i++) {
            if (ctrl[i] & 0x80) continue;
            uint8_t *c = *(uint8_t **)(ctrl - (i + 1) * 16 + 8);
            if (!c || *(int64_t *)(c + CH_BORROW) != 0) continue;
            int32_t cx = *(int32_t *)(c + CH_CX), cy = *(int32_t *)(c + CH_CY);
            for (int idx = 0; idx < 256; idx++) {
                uint8_t t = c[CH_CELLS + idx * 12 + R_TYPE];
                if (managed(t)) list_add(m, cx * 16 + (idx & 15), cy * 16 + (idx >> 4), t);
            }
        }
    }
    m->ctrl = *(void **)(mp + MAP_CTRL);
    m->items = items;
    m->epoch = __atomic_load_n(&g_epoch, __ATOMIC_ACQUIRE);
    DBG("rescan map %p: %zu chunks, %zu managed\n", m->map, items, m->n);
}
// Bring the list up to date: rescan after bulk edits or chunk-table changes, then drop entries
// whose cell no longer holds a managed arrow.
static void refresh(MapSt *m) {
    uint8_t *mp = m->map;
    if (m->epoch != __atomic_load_n(&g_epoch, __ATOMIC_ACQUIRE) ||
        m->ctrl != *(void **)(mp + MAP_CTRL) || m->items != *(size_t *)(mp + MAP_ITEMS)) { rescan(m); return; }
    size_t keep = 0;
    for (size_t i = 0; i < m->n; i++) {
        Pos p = m->g[i];
        uint8_t t = type_at(m->map, p.x, p.y);
        St *s = p.s;
        if (managed(t) && s) { m->g[keep++] = p; if (s->type != t) st_get(m->map, p.x, p.y, t); }
        else if (s) s->listed = 0;
    }
    m->n = keep;
}

// Engine write points. set_arrow_type_and_data adds a managed arrow to its map's list directly;
// bulk operations make every map rescan on its next tick.
HIDDEN void note_set_type(void *map, int32_t x, int32_t y, uint32_t type) {
    if (!managed(type & 0xff)) return;
    LOCK();
    MapSt *m = map_find(map);
    if (m) list_add(m, x, y, (uint8_t)type);
    UNLOCK();
}
HIDDEN void note_bulk(void *map) { __atomic_add_fetch(&g_epoch, 1, __ATOMIC_RELEASE); if (debug >= 2) logf_("bulk change (restore/paste) on %p\n", map); }

// add_incoming_signal_impl: the game puts a signal straight into a cell this way only for player
// input (clicking an arrow or stepping with one selected, key-bound arrows, key mode). A managed
// arrow given a signal like that is powered on the next tick, the same as a mod's send.
HIDDEN void note_add_in(void *map, int32_t x, int32_t y) {
    if (!managed(type_at(map, x, y))) return;
    LOCK();
    MapSt *m = map_find(map);
    St *s = m ? st_find(map, x, y) : NULL;
    if (s) s->push_tick = m->tick + 1;
    UNLOCK();
}

// projectile_incoming: the engine ignores projectiles landing on the detector, the green arrows
// (36..41) and every type from 44. A managed arrow hit by one is powered in that tick, like a
// normal arrow, and the callbacks see hit = true.
HIDDEN void note_proj(void *map, uint8_t *chunk, int32_t x, int32_t y) {
    if (!chunk) return;
    int32_t gx = *(int32_t *)(chunk + CH_CX) * 16 + (x & 15), gy = *(int32_t *)(chunk + CH_CY) * 16 + (y & 15);
    uint8_t t = chunk[CH_CELLS + (((y & 15) * 16) + (x & 15)) * 12 + R_TYPE];
    if (!managed(t)) return;
    LOCK();
    MapSt *m = map_find(map);
    St *s = m ? st_find(map, gx, gy) : NULL;
    // Called by the engine during tick N, after power was worked out for N: a normal arrow hit now
    // lights in this same tick, so the arrow is powered now, before the tick callbacks run.
    if (s) { s->hit_tick = m->tick; if (s->ptick == m->tick) s->powered = 1; }
    UNLOCK();
    if (debug >= 2) logf_("projectile hits type %d at (%d,%d)\n", t, gx, gy);
}

NOTIFY_STUB(stub_set_type, note_set_type, orig_set_type)
NOTIFY_STUB(stub_proj,     note_proj,     orig_proj)
NOTIFY_STUB(stub_add_in,   note_add_in,   orig_add_in)
NOTIFY_STUB(stub_snapshot, note_bulk, orig_snapshot)
NOTIFY_STUB(stub_cellcfg,  note_bulk, orig_cellcfg)
NOTIFY_STUB(stub_copyreg,  note_bulk, orig_copyreg)

// ----------------------------------------------------------- tick logic
typedef struct { uint8_t present, type, rot, flip; uint16_t extra; uint8_t sig; } Cell;

static Cell read_cell(void *map, int32_t x, int32_t y) {
    Cell c = {0};
    uint8_t *r = rec_at(map, x, y);
    if (!r || !r[R_TYPE]) return c;
    c.present = 1; c.type = r[R_TYPE]; c.rot = r[R_ROT] & 3; c.flip = r[R_FLIP] & 1;
    c.extra = *(uint16_t *)(r + R_EXTRA); c.sig = r[R_SIGNAL];
    return c;
}

static int movable(const Cell *c) {
    if (!c->present) return 0;
    switch (c->type) { case T_SCRIPT: case T_MESSAGE: case T_PROJECTILE: case T_FLASH: return 0; }
    return 1;
}

// Does the engine make this cell send this tick? Same test as update_tick: a lit cell with a
// send rule whose colour is "any" (0) or equals the cell's signal colour.
static int sends(const uint8_t *r) {
    uint8_t s = r[R_SIGNAL], t = r[R_TYPE];
    if (!s || t < 1 || t >= NRULES) return 0;
    const uint8_t *ru = rule(t);
    return ru[0] && (ru[1] == 0 || ru[1] == s);
}

// Is anything sending into (x,y) this tick? Only the 12 cells a send rule can reach from are checked.
static int powered_at(void *map, int32_t x, int32_t y) {
    // Cells at least two away from the chunk edge read all 12 neighbours from their own chunk.
    uint8_t *own = NULL;
    int lx = x & 15, ly = y & 15;
    if (lx >= 2 && lx <= 13 && ly >= 2 && ly <= 13) own = rec_at(map, x, y);
    for (int code = 0; code < 12; code++) {
        int32_t sx = x - CODE_OFF[code][0], sy = y - CODE_OFF[code][1];
        uint8_t *r = own ? own - (CODE_OFF[code][1] * 16 + CODE_OFF[code][0]) * 12 : rec_at(map, sx, sy);
        if (!r || !r[R_TYPE]) continue;
        if (!sends(r)) continue;
        const uint8_t *ru = rule(r[R_TYPE]);
        int o = (r[R_ROT] & 3) * 2 + (r[R_FLIP] & 1);
        int n = ru[2 + o]; if (n > 4) n = 4;
        for (int k = 0; k < n; k++) if (ru[10 + o * 4 + k] == code) return 1;
    }
    return 0;
}

static void set_glow(void *map, int32_t x, int32_t y, int colour, int on) {
    uint8_t *r = rec_at(map, x, y);
    uint8_t want = on ? (uint8_t)colour : 0;
    if (r && r[R_SIGNAL] != want) g_set_sig(map, x, y, want);
}

static void place(void *map, int32_t x, int32_t y, const Cell *c) {
    g_set_type(map, x, y, c->type, 0, 0x200000000ull, 0);
    g_set_rot(map, x, y, c->rot, 0);
    g_set_flip(map, x, y, c->flip, 0);
    g_set_extra(map, x, y, c->extra, 0);
}
// Move an arrow: same as place, but it keeps its signal state. A freshly placed arrow starts in
// its initial state, which for some types is not neutral: the one-tick block (type 9) fires when
// placed and then stays spent (signal 2), so moving it as a new arrow would make it fire again.
static void move_to(void *map, int32_t x, int32_t y, const Cell *c) {
    place(map, x, y, c);
    memo_reset();
    uint8_t *r = rec_at(map, x, y);
    if (r && r[R_SIGNAL] != c->sig) g_set_sig(map, x, y, c->sig);
}
static int still(void *map, int32_t x, int32_t y, const Cell *c) {
    return g_get_type(map, x, y) == (c->present ? c->type : 0);
}

// ---- callbacks: context, claims, queued edits
static void *cur_map; static uint32_t cur_tick;

// Claims (API.md "Edits and claims"): every structural edit claims the cells it touches for the
// current phase; a structural edit on a cell claimed by another callback is refused when it is
// made. The owner is the callback (or built-in action) running now: one arrow may make several
// edits to the same cell (a mirror rotates and flips).
typedef struct { int32_t x, y; uint32_t gen, owner; } Claim;
static Claim *cl; static size_t clcap, clcount; static uint32_t cl_gen = 1, cl_owner;
static size_t clhash(int32_t x, int32_t y) {
    uint64_t h = (uint64_t)(uint32_t)x * 0x9E3779B97F4A7C15ull ^ (uint64_t)(uint32_t)y * 0xC2B2AE3D27D4EB4Full;
    return (size_t)(h ^ (h >> 31));
}
static void claims_reset(void) {
    if (++cl_gen == 0) { if (cl) memset(cl, 0, clcap * sizeof *cl); cl_gen = 1; }
    clcount = 0;
}
static Claim *claim_find(int32_t x, int32_t y) {
    if (!clcap) return NULL;
    for (size_t h = clhash(x, y) & (clcap - 1); cl[h].gen == cl_gen; h = (h + 1) & (clcap - 1))
        if (cl[h].x == x && cl[h].y == y) return &cl[h];
    return NULL;
}
// claimed by someone other than the current callback
static int claimed_at(int32_t x, int32_t y) { Claim *c = claim_find(x, y); return c && c->owner != cl_owner; }
static void claim(int32_t x, int32_t y) {
    if (claim_find(x, y)) return;
    if ((clcount + 1) * 2 > clcap) {
        size_t ncap = clcap ? clcap * 2 : 256;
        Claim *n = calloc(ncap, sizeof *n);
        if (!n) return;
        for (size_t i = 0; i < clcap; i++) if (cl[i].gen == cl_gen) {
            size_t h = clhash(cl[i].x, cl[i].y) & (ncap - 1);
            while (n[h].gen == cl_gen) h = (h + 1) & (ncap - 1);
            n[h] = cl[i];
        }
        free(cl); cl = n; clcap = ncap;
    }
    size_t h = clhash(x, y) & (clcap - 1);
    while (cl[h].gen == cl_gen) h = (h + 1) & (clcap - 1);
    cl[h] = (Claim){ x, y, cl_gen, cl_owner };
    clcount++;
}

enum { Q_SET, Q_REMOVE, Q_ROT, Q_FLIP, Q_EXTRA, Q_SIGNAL, Q_SEND, Q_MOVE, Q_SWAP };
typedef struct { uint8_t op; int32_t x, y; int a, b, c, d; } Edit;
static Edit *eq; static size_t eqn, eqcap;
static int q_push(uint8_t op, int32_t x, int32_t y, int a, int b, int c, int d) {
    if (eqn == eqcap) {
        size_t n = eqcap ? eqcap * 2 : 256;
        Edit *p = realloc(eq, n * sizeof *p);
        if (!p) return 0;
        eq = p; eqcap = n;
    }
    eq[eqn++] = (Edit){ op, x, y, a, b, c, d };
    return 1;
}
static int present_at(int32_t x, int32_t y) { return read_cell(cur_map, x, y).present; }
HIDDEN int am_q_set(int32_t x, int32_t y, int type, int rot, int flip, int extra) {
    if (!cur_map || type < 1 || type >= AM_NTYPES || !in_bounds(cur_map, x, y) || claimed_at(x, y)) return 0;
    claim(x, y);
    return q_push(Q_SET, x, y, type, rot & 3, flip & 1, extra & 0xffff);
}
HIDDEN int am_q_remove(int32_t x, int32_t y) {
    if (!cur_map || !present_at(x, y) || claimed_at(x, y)) return 0;
    claim(x, y);
    return q_push(Q_REMOVE, x, y, 0, 0, 0, 0);
}
HIDDEN int am_q_rot(int32_t x, int32_t y, int rot) {
    if (!cur_map || !present_at(x, y) || claimed_at(x, y)) return 0;
    claim(x, y);
    return q_push(Q_ROT, x, y, rot & 3, 0, 0, 0);
}
HIDDEN int am_q_flip(int32_t x, int32_t y, int flip) {
    if (!cur_map || !present_at(x, y) || claimed_at(x, y)) return 0;
    claim(x, y);
    return q_push(Q_FLIP, x, y, flip & 1, 0, 0, 0);
}
HIDDEN int am_q_move(int32_t x1, int32_t y1, int32_t x2, int32_t y2) {
    if (!cur_map || (x1 == x2 && y1 == y2) || claimed_at(x1, y1) || claimed_at(x2, y2)) return 0;
    Cell a = read_cell(cur_map, x1, y1);
    if (!movable(&a) || present_at(x2, y2) || !in_bounds(cur_map, x2, y2)) return 0;
    claim(x1, y1); claim(x2, y2);
    return q_push(Q_MOVE, x1, y1, x2, y2, 0, 0);
}
HIDDEN int am_q_swap(int32_t x1, int32_t y1, int32_t x2, int32_t y2) {
    if (!cur_map || (x1 == x2 && y1 == y2) || claimed_at(x1, y1) || claimed_at(x2, y2)) return 0;
    Cell a = read_cell(cur_map, x1, y1), b = read_cell(cur_map, x2, y2);
    if (!a.present && !b.present) return 0;
    if ((a.present && !movable(&a)) || (b.present && !movable(&b))) return 0;
    if (!in_bounds(cur_map, x1, y1) || !in_bounds(cur_map, x2, y2)) return 0;
    claim(x1, y1); claim(x2, y2);
    return q_push(Q_SWAP, x1, y1, x2, y2, 0, 0);
}
HIDDEN int am_q_extra(int32_t x, int32_t y, int extra) {
    return cur_map && present_at(x, y) && q_push(Q_EXTRA, x, y, extra & 0xffff, 0, 0, 0);
}
HIDDEN int am_q_signal(int32_t x, int32_t y, int colour) {
    return cur_map && present_at(x, y) && q_push(Q_SIGNAL, x, y, colour & 0xff, 0, 0, 0);
}
HIDDEN int am_q_send(int32_t x, int32_t y) { return cur_map && q_push(Q_SEND, x, y, 0, 0, 0, 0); }

HIDDEN int am_in_callback(void) { return cur_map != NULL; }
HIDDEN uint32_t am_tick(void) { return cur_tick; }
HIDDEN int am_get(int32_t x, int32_t y, AmCell *c) {
    memset(c, 0, sizeof *c);
    if (!cur_map) return 0;
    Cell k = read_cell(cur_map, x, y);
    if (!k.present) return 0;
    c->present = 1; c->type = k.type; c->rot = k.rot; c->flip = k.flip; c->signal = k.sig; c->extra = k.extra;
    return 1;
}
// Engine senders, plus sends already applied for next tick (a mod's send into a managed arrow).
HIDDEN int am_will_receive(int32_t x, int32_t y) {
    if (!cur_map) return 0;
    St *s = st_find(cur_map, x, y);
    if (s && s->push_tick == cur_tick + 1) return 1;
    return powered_at(cur_map, x, y);
}
HIDDEN int am_in_bounds(int32_t x, int32_t y) { return cur_map ? in_bounds(cur_map, x, y) : 0; }
HIDDEN int am_blocked(int32_t x, int32_t y) { int b = cur_map ? g_blocked(cur_map, x, y) != 0 : 0; memo_reset(); return b; }
HIDDEN int am_claimed(int32_t x, int32_t y) { return cur_map ? claimed_at(x, y) : 0; }

static void dump_cell(const char *tag, void *map, int32_t x, int32_t y) {
    uint8_t *r = rec_at(map, x, y);
    if (!r) { logf_("%s (%d,%d): no chunk\n", tag, x, y); return; }
    int idx = (y & 15) * 16 + (x & 15);
    uint8_t *ch = r - CH_CELLS - idx * 12;
    logf_("%s (%d,%d): rec", tag, x, y);
    for (int k = 0; k < 12; k++) logf_(" %02x", r[k]);
    logf_(" | 24c8 %04x 2d28 %04x 2f28 %04x 4468 %04x | 5186 %d 5187 %d 518a %d\n", *(uint16_t *)(ch + 0x24c8 + idx * 2),
          *(uint16_t *)(ch + 0x2d28 + idx * 2), *(uint16_t *)(ch + 0x2f28 + idx * 2), *(uint16_t *)(ch + 0x4468 + idx * 2),
          ch[0x5186], ch[0x5187], ch[0x518a]);
}
static void apply_edits(void *map, uint32_t tick) {
    for (size_t i = 0; i < eqn; i++) {
        Edit *e = &eq[i];
        memo_reset();
        uint8_t t = g_get_type(map, e->x, e->y);
        if (debug >= 2 && e->op != Q_SIGNAL) {
            logf_("t%u map %p edit op %d at (%d,%d) type %d args %d %d %d %d | rec %p %p flags %d %d\n", tick, map, e->op, e->x, e->y, t, e->a, e->b, e->c, e->d,
                  *(void **)((uint8_t *)map + 0x3f8), *(void **)((uint8_t *)map + 0x428), ((uint8_t *)map)[0x47e], ((uint8_t *)map)[0x481]);
            if (debug >= 3) dump_cell("  before", map, e->x, e->y);
        }
        switch (e->op) {
        case Q_SET:
            if (!in_bounds(map, e->x, e->y)) break;
            if (t) g_remove(map, e->x, e->y, 0);
            { Cell c = { 1, (uint8_t)e->a, (uint8_t)e->b, (uint8_t)e->c, (uint16_t)e->d, 0 }; place(map, e->x, e->y, &c); }
            break;
        case Q_REMOVE: if (t) g_remove(map, e->x, e->y, 0); break;
        case Q_ROT:    if (t) g_set_rot(map, e->x, e->y, e->a, 0); break;
        case Q_FLIP:   if (t) g_set_flip(map, e->x, e->y, e->a, 0); break;
        case Q_EXTRA:  if (t) g_set_extra(map, e->x, e->y, e->a, 0); break;
        case Q_SIGNAL: if (t) g_set_sig(map, e->x, e->y, e->a); break;
        case Q_SEND:
            if (managed(t)) { St *s = st_find(map, e->x, e->y); if (s) s->push_tick = tick + 1; }
            else if (t && !g_blocked(map, e->x, e->y)) g_add_in(map, e->x, e->y, 0);
            break;
        case Q_MOVE: {          // (x,y) -> (a,b); the arrow keeps its signal state
            Cell c = read_cell(map, e->x, e->y);
            if (!c.present || g_get_type(map, e->a, e->b)) break;
            g_remove(map, e->x, e->y, 0);
            move_to(map, e->a, e->b, &c);
            break;
        }
        case Q_SWAP: {
            Cell a = read_cell(map, e->x, e->y), b = read_cell(map, e->a, e->b);
            if (a.present) g_remove(map, e->x, e->y, 0);
            if (b.present) g_remove(map, e->a, e->b, 0);
            if (a.present) move_to(map, e->a, e->b, &a);
            if (b.present) move_to(map, e->x, e->y, &b);
            break;
        }
        }
        if (debug >= 3 && e->op != Q_SIGNAL && e->op != Q_SEND) {
            dump_cell("  after ", map, e->x, e->y);
            if (e->op == Q_MOVE || e->op == Q_SWAP) dump_cell("  after2", map, e->a, e->b);
        }
    }
    eqn = 0;
    memo_reset();
}

// Callback dispatch: Lua, JS or native.
static int has_cb(const AmCb *c) { return c->fn || (c->engine && c->ref >= 0); }
static void call_arrow(const AmCb *c, const AmArrow *a) {
    cl_owner++;
    if (c->engine == AM_NATIVE) { if (c->fn) ((AmArrowFn)c->fn)(c->user, a); }
    else if (c->engine == AM_LUA) am_lua_tick(c->ref, a);
    else if (c->engine == AM_JS) am_js_tick(c->ref, a);
    else if (c->engine == AM_PY) am_py_tick(c->ref, a);
}
static void call_global(const AmCb *c, uint32_t tick) {
    cl_owner++;
    if (c->engine == AM_NATIVE) { if (c->fn) ((AmTickFn)c->fn)(c->user, tick); }
    else if (c->engine == AM_LUA) am_lua_global(c->ref, tick);
    else if (c->engine == AM_JS) am_js_global(c->ref, tick);
    else if (c->engine == AM_PY) am_py_global(c->ref, tick);
}
// Global callbacks: arrows.on_tick (phase 3) and arrows.on_late (phase 5)
#define MAX_GCB 64
static AmCb gcb[MAX_GCB], lcb[MAX_GCB]; static int ngcb, nlcb;

// Send rules for mod types 44..63 (the game's table stops at 43): target codes per orientation
// (rotation * 2 + flip). A powered arrow of such a type sends into its targets (arriving next tick).
static struct { uint8_t set, n, code[8][4]; } soft_rule[AM_NTYPES];

// Before the engine runs tick N: work out which managed arrows receive a signal on tick N (from
// the state the engine is about to send from) and let firing detectors send.
static void pre_tick(void *map) {
    memo_reset();
    if (!rules_ready()) return;
    apply_rule_patches();
    MapSt *m = map_get(map);
    if (m->rules_gen != rules_gen) { *((uint8_t *)map + MAP_REBUILD) = 1; m->rules_gen = rules_gen; }
    refresh(m);
    uint32_t tk = ++m->tick;
    for (size_t i = 0; i < m->n; i++) {
        Pos p = m->g[i];
        St *s = p.s;
        if (!s) continue;
        s->powered = (uint8_t)((s->push_tick == tk || powered_at(map, p.x, p.y)) && !g_blocked(map, p.x, p.y));
        s->ptick = tk;
        if (debug >= 2 && s->powered) logf_("t%u map %p powered type %d at (%d,%d)%s\n", tk, map, s->type, p.x, p.y, s->push_tick == tk ? " (sent)" : "");
    }
}

// After the engine ran tick N: glow, soft sends and the tick callbacks (all reading the state as
// the engine left it), then apply their edits, then the late phase.
static void post_tick(void *map) {
    memo_reset();
    MapSt *m = map_find(map);
    if (!m || !rules_ready() || (!m->n && !ngcb && !nlcb)) return;

    // 1. glow + soft sends + tick callbacks (edits are queued and claim cells)
    size_t ng = m->n;
    cur_map = map; cur_tick = m->tick;
    claims_reset();
    for (size_t i = 0; i < ng; i++) {
        Pos p = m->g[i];
        St *s = p.s;
        uint8_t *r = rec_at(map, p.x, p.y);
        if (!s || !r || r[R_TYPE] != s->type || s->ptick != m->tick) continue;
        const TypeDef *d = &tdef[s->type];
        {
            if (d->kind != K_SCRIPT) continue;
            if (d->glow) { set_glow(map, p.x, p.y, d->glow, s->powered); r = rec_at(map, p.x, p.y); if (!r) continue; }
            int rot = r[R_ROT] & 3, flip = r[R_FLIP] & 1;
            if (s->powered && soft_rule[s->type].set) {
                const uint8_t *code = soft_rule[s->type].code[rot * 2 + flip];
                for (int k = 0; k < soft_rule[s->type].n; k++)
                    q_push(Q_SEND, p.x + CODE_OFF[code[k]][0], p.y + CODE_OFF[code[k]][1], 0, 0, 0, 0);
            }
            if (has_cb(&d->tick)) {
                AmArrow a = { p.x, p.y, r[R_TYPE], rot, flip, *(uint16_t *)(r + R_EXTRA), r[R_SIGNAL], s->powered, m->tick, s->hit_tick == m->tick };
                call_arrow(&d->tick, &a);
                memo_reset();
            }
        }
    }
    for (int i = 0; i < ngcb; i++) { call_global(&gcb[i], m->tick); memo_reset(); }
    cur_map = NULL;

    // 2. apply the mods' edits
    apply_edits(map, m->tick);

    // 3. late phase: per-arrow late callbacks and on_late, reading the map after this tick's
    //    edits; their edits are applied right after. Arrows moved this tick are reached at their
    //    new cell once the list catches up (next tick), so late runs where the list says.
    int any_late = nlcb > 0;
    for (int t = 1; t < AM_NTYPES && !any_late; t++) any_late = tdef[t].kind == K_SCRIPT && has_cb(&tdef[t].late);
    if (any_late) {
        memo_reset();
        cur_map = map; cur_tick = m->tick;
        claims_reset();
        for (size_t i = 0; i < m->n; i++) {
            Pos p = m->g[i];
            St *s = p.s;
            uint8_t *r = rec_at(map, p.x, p.y);
            if (!s || !r || r[R_TYPE] != s->type) continue;
            const TypeDef *d = &tdef[s->type];
            if (d->kind != K_SCRIPT || !has_cb(&d->late)) continue;
            AmArrow a = { p.x, p.y, r[R_TYPE], r[R_ROT] & 3, r[R_FLIP] & 1, *(uint16_t *)(r + R_EXTRA), r[R_SIGNAL],
                          s->ptick == m->tick ? s->powered : 0, m->tick, s->hit_tick == m->tick };
            call_arrow(&d->late, &a);
            memo_reset();
        }
        for (int i = 0; i < nlcb; i++) { call_global(&lcb[i], m->tick); memo_reset(); }
        cur_map = NULL;
        apply_edits(map, m->tick);
    }
    if (debug && m->tick % 600 == 1) logf_("map %p tick %u: %zu managed arrows\n", map, m->tick, m->n);
}

// update_tick(map, stats, extra): arguments (and any return value) are passed through.
#ifdef _WIN32
static uint64_t now_ns(void) {
    static LARGE_INTEGER f; LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (uint64_t)((double)c.QuadPart * 1e9 / (double)f.QuadPart);
}
#else
static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
#endif
static uint64_t prof_ns, prof_game, prof_n, prof_t;

static void *tick(int v, void *map, void *a2, void *a3, void *a4, void *a5, void *a6) {
    uint64_t t0 = debug ? now_ns() : 0;
    LOCK();
    pre_tick(map);
    UNLOCK();
    uint64_t t1 = debug ? now_ns() : 0;
    void *ret = orig_ut[v](map, a2, a3, a4, a5, a6);
    uint64_t t2 = debug ? now_ns() : 0;
    LOCK();
    post_tick(map);
    UNLOCK();
    if (debug) {
        uint64_t t3 = now_ns();
        prof_ns += (t1 - t0) + (t3 - t2); prof_game += t2 - t1; prof_n++;
        if (!prof_t) prof_t = t3;
        if (prof_n == 2000 || t3 - prof_t > 5000000000ull) {
            logf_("mod cost: %.2f us per tick, game tick %.2f us (avg of %llu)\n", prof_ns / 1000.0 / prof_n,
                  prof_game / 1000.0 / prof_n, (unsigned long long)prof_n);
            prof_ns = prof_game = prof_n = 0; prof_t = t3;
        }
    }
    return ret;
}
static void *hk_ut0(void *m, void *b, void *c, void *d, void *e, void *f) { return tick(0, m, b, c, d, e, f); }
static void *hk_ut1(void *m, void *b, void *c, void *d, void *e, void *f) { return tick(1, m, b, c, d, e, f); }
static void *hk_ut2(void *m, void *b, void *c, void *d, void *e, void *f) { return tick(2, m, b, c, d, e, f); }

// ------------------------------------------------------------------ sprites
// The arrow atlas (atlas.png, 2048x2048, 8x8 cells of 256x256, cell = type - 1) is decoded by
// process_texture_bytes into premultiplied RGBA; mod sprites are painted into the result.
#define CELL 256
typedef struct { int type; uint8_t *px; } Sprite;     // CELL*CELL premultiplied RGBA
static Sprite sprites[AM_NTYPES]; static int nsprites;
typedef struct { size_t cap; uint8_t *ptr; size_t len; uint32_t w, h; } ImageBuf;

static void hk_tex(void *out, const uint8_t *bytes, size_t len, const char *name, size_t nl) {
    orig_tex(out, bytes, len, name, nl);
    if (debug) logf_("texture %.*s\n", (int)(nl < 64 ? nl : 64), name);
    // light theme: atlas.png, dark theme: atlas-dark.png (same layout)
    if (!((nl == 9 && !memcmp(name, "atlas.png", 9)) || (nl == 14 && !memcmp(name, "atlas-dark.png", 14)))) return;
    ImageBuf *im = out;
    if (!im->ptr || im->w != 2048 || im->h != 2048 || im->len < (size_t)2048 * 2048 * 4) {
        logf_("%.*s: unexpected size %ux%u, sprites not painted\n", (int)nl, name, im->w, im->h);
        return;
    }
    // Placeholder for types 44..63 (empty cells in the game's atlas): a grey copy of the normal
    // arrow, so a mod arrow without a sprite, or one from a removed mod, is still visible.
    int nph = 0;
    for (int t = AM_FIRST_MOD; t < AM_NTYPES; t++) {
        int has = 0;
        for (int i = 0; i < nsprites; i++) has |= sprites[i].type == t;
        if (has) continue;
        int idx = t - 1, x0 = (idx % 8) * CELL, y0 = (idx / 8) * CELL;      // normal arrow: cell 0
        for (int y = 0; y < CELL; y++)
            for (int x = 0; x < CELL; x++) {
                const uint8_t *s = im->ptr + ((size_t)y * 2048 + x) * 4;
                uint8_t *d = im->ptr + ((size_t)(y0 + y) * 2048 + x0 + x) * 4;
                uint8_t g = (uint8_t)((s[0] + s[1] + s[2]) / 3 * 3 / 5 + s[3] / 5);   // premultiplied grey
                d[0] = d[1] = d[2] = g < s[3] ? g : s[3]; d[3] = s[3];
            }
        nph++;
    }
    for (int i = 0; i < nsprites; i++) {
        int idx = sprites[i].type - 1, x0 = (idx % 8) * CELL, y0 = (idx / 8) * CELL;
        for (int y = 0; y < CELL; y++)
            memcpy(im->ptr + ((size_t)(y0 + y) * 2048 + x0) * 4, sprites[i].px + (size_t)y * CELL * 4, CELL * 4);
    }
    logf_("painted %d mod sprite(s) and %d placeholder(s) into %.*s\n", nsprites, nph, (int)nl, name);
}

// ------------------------------------------------------------- names and hover text
// The tooltip asks arrow_description_text_opt for "arrow.<type>.<field>" (fields: name, activates,
// activation, always). For a mod's type it answers name and activation (the mod's desc) itself.
typedef void *(*desc_fn)(void *out, uint32_t lang, const char *key, size_t klen, uint32_t type);
static desc_fn orig_desc;
static void put_string(void *out, const char *s) {          // Option<String>::Some, game allocator
    size_t n = strlen(s);
    uint8_t *p = game_alloc(n ? n : 1);
    uint64_t *o = out;
    if (!p) { o[0] = (uint64_t)-1; return; }
    memcpy(p, s, n);
    o[0] = n; o[1] = (uint64_t)(uintptr_t)p; o[2] = n;
}
static int reg_owner(int id);
static void *hk_desc(void *out, uint32_t lang, const char *key, size_t klen, uint32_t type) {
    type &= 0xff;
    if (type < AM_NTYPES && key && (tdef[type].kind == K_SCRIPT || type >= AM_FIRST_MOD)) {
        const TypeDef *t = &tdef[type];
        // "activates" is when it activates, "activation" is what it does: desc goes in the latter
        int is_name = klen == 4 && !memcmp(key, "name", 4), is_act = klen == 10 && !memcmp(key, "activation", 10);
        char buf[160];
        const char *txt = NULL;
        if (t->kind != K_SCRIPT) {                              // 44..63 with no mod loaded for it
            int i = reg_owner((int)type);
            if (is_name) txt = "Mod arrow (mod not loaded)";
            else if (is_act) { snprintf(buf, sizeof buf, "Type %u%s%s. Install that mod to use it.", type, i >= 0 ? ", from " : "", i >= 0 ? reg[i].k : ""); txt = buf; }
        } else if (is_name && t->name[0]) txt = t->name;
        else if (is_act && t->desc[0]) txt = t->desc;
        else if (!is_name && (type >= AM_FIRST_MOD || t->desc[0])) txt = NULL;   // drop the game's other lines
        else return orig_desc(out, lang, key, klen, type);
        if (txt) put_string(out, txt); else *(uint64_t *)out = (uint64_t)-1;
        return out;
    }
    return orig_desc(out, lang, key, klen, type);
}

// ------------------------------------------------------------- load-time API
static const char *loading_mod = "";
HIDDEN const char *am_mod_name(void) { return loading_mod; }
static int loading;      // mods may only register while loading

#define ERR(...) do { if (err && errn) snprintf(err, errn, __VA_ARGS__); return 0; } while (0)

static void rows_add_mod_type(int type) {
    for (int i = 0; i < modrow.n; i++) if (modrow.t[i] == type) return;
    if (modrow.n >= MAX_ROW_LEN) return;
    int i = modrow.n++;                      // keep the row sorted by type
    while (i > 0 && modrow.t[i - 1] > type) { modrow.t[i] = modrow.t[i - 1]; i--; }
    modrow.t[i] = (uint8_t)type;
}
// ---- ID registry: mod types 44..63 by "mod:key", kept in arrowmods.ids next to the library so
// a type keeps its ID (and saved maps keep their arrows) across starts and mod changes.
static int nreg, reg_dirty;
static void reg_path(char *out, size_t n) { snprintf(out, n, "%s%carrowmods.ids", libdir, PATHSEP); }
static int reg_find(const char *k) { for (int i = 0; i < nreg; i++) if (!strcmp(reg[i].k, k)) return reg[i].id; return 0; }
static int reg_owner(int id) { for (int i = 0; i < nreg; i++) if (reg[i].id == id) return i; return -1; }
static void reg_load(void) {
    char p[4200]; reg_path(p, sizeof p);
    FILE *f = fopen(p, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f) && nreg < AM_NTYPES - AM_FIRST_MOD) {
        char *eq = strchr(line, '=');
        if (line[0] == '#' || !eq) continue;
        char *e = eq; while (e > line && (e[-1] == ' ' || e[-1] == '\t')) e--;
        *e = 0;
        int id = atoi(eq + 1);
        if (!line[0] || !strchr(line, ':') || id < AM_FIRST_MOD || id >= AM_NTYPES || reg_owner(id) >= 0 || reg_find(line)) {
            logf_("arrowmods.ids: ignored line for '%s'\n", line); continue;
        }
        snprintf(reg[nreg].k, sizeof reg[nreg].k, "%s", line); reg[nreg].id = (uint8_t)id; nreg++;
    }
    fclose(f);
}
static void reg_save(void) {
    if (!reg_dirty) return;
    char p[4200]; reg_path(p, sizeof p);
    FILE *f = fopen(p, "w");
    if (!f) { logf_("cannot write %s\n", p); return; }
    fprintf(f, "# arrowmods: arrow type IDs given to mods. Keep this file, or maps using mod arrows lose them.\n");
    for (int id = AM_FIRST_MOD; id < AM_NTYPES; id++) { int i = reg_owner(id); if (i >= 0) fprintf(f, "%s = %d\n", reg[i].k, id); }
    fclose(f);
    reg_dirty = 0;
}
static int valid_key(const char *k) {
    if (!k[0] || strlen(k) > 40) return 0;
    for (const char *c = k; *c; c++) if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '_' || *c == '-')) return 0;
    return 1;
}
HIDDEN int am_type_lookup(const char *k) {
    int id = k ? reg_find(k) : 0;
    return id && tdef[id].kind == K_SCRIPT ? id : 0;
}

HIDDEN int am_define(const AmDef *d, char *err, size_t errn) {
    if (!loading) ERR("arrows can only be defined while the mod loads");
    int type = d->type;
    if (d->key) {
        if (type) ERR("give either key (a new type) or type (1..%d), not both", AM_NGAME - 1);
        if (!valid_key(d->key)) ERR("key '%s': use 1..40 of a-z, 0-9, _ and -", d->key);
        char full[128]; snprintf(full, sizeof full, "%s:%s", loading_mod, d->key);
        type = reg_find(full);
        if (type && tdef[type].kind == K_SCRIPT) ERR("key '%s' is already defined by this mod", d->key);
        if (!type) {
            for (int id = AM_FIRST_MOD; id < AM_NTYPES && !type; id++) if (reg_owner(id) < 0) type = id;
            if (!type) ERR("no free arrow type left (all %d mod types are taken, see arrowmods.ids)", AM_NTYPES - AM_FIRST_MOD);
            snprintf(reg[nreg].k, sizeof reg[nreg].k, "%s", full); reg[nreg].id = (uint8_t)type; nreg++;
            reg_dirty = 1;
            logf_("  new type %s gets ID %d\n", full, type);
        }
    } else if (type < 1 || type >= AM_NGAME) ERR("type must be 1..%d (or give a key for a new type)", AM_NGAME - 1);
    if (d->glow < 0 || d->glow > 255) ERR("glow must be true, false or a signal colour 0..255");
    TypeDef *t = &tdef[type];
    if (t->kind == K_SCRIPT) logf_("  note: %s redefines type %d (was defined by %s)\n", loading_mod, type, t->mod);
    t->kind = K_SCRIPT; t->glow = (uint8_t)d->glow; t->toolbar = (uint8_t)!!d->toolbar;
    t->tick = d->tick; t->late = d->late;
    snprintf(t->name, sizeof t->name, "%s", d->name ? d->name : "");
    snprintf(t->desc, sizeof t->desc, "%s", d->desc ? d->desc : "");
    snprintf(t->key, sizeof t->key, "%s", d->key ? d->key : "");
    snprintf(t->mod, sizeof t->mod, "%s", loading_mod);
    if (d->toolbar) rows_add_mod_type(type);
    return type;
}

HIDDEN int am_toolbar_group(const int *types, int n, char *err, size_t errn) {
    if (!loading) ERR("toolbar rows can only be added while the mod loads");
    if (n < 1 || n > MAX_ROW_LEN) ERR("a toolbar row holds 1..%d arrows", MAX_ROW_LEN);
    if (nrows >= MAX_ROWS - 1) ERR("too many toolbar rows (max %d)", MAX_ROWS - 1);
    Row *r = &rows[nrows];
    r->n = 0;
    for (int i = 0; i < n; i++) {
        if (types[i] < 1 || types[i] >= AM_NTYPES) ERR("arrow type %d is not 1..%d", types[i], AM_NTYPES - 1);
        r->t[r->n++] = (uint8_t)types[i];
    }
    nrows++;
    return 1;
}

static int off_code(int dx, int dy) {
    for (int c = 0; c < 12; c++) if (CODE_OFF[c][0] == dx && CODE_OFF[c][1] == dy) return c;
    return -1;
}
// Turn a target code by the arrow's rotation (clockwise quarter turns) after an optional flip
// (mirror left/right in the arrow's own frame), the same way the game's table is laid out.
static int code_orient(int c, int rot, int flip) {
    static const int FLIP[12] = { 0, 3, 2, 1, 7, 6, 5, 4, 8, 11, 10, 9 };
    if (flip) c = FLIP[c];
    int group = c / 4, d = c % 4;
    return group * 4 + (d + rot) % 4;
}
HIDDEN int am_rules_set(int type, int colour, const int (*tg)[2], int n, char *err, size_t errn) {
    if (!loading) ERR("send rules can only be changed while the mod loads");
    if (type < 1 || type >= AM_NTYPES) ERR("type must be 1..%d", AM_NTYPES - 1);
    if (n < 0 || n > 4) ERR("a send rule has at most 4 targets");
    if (colour < 0 || colour > 255) ERR("bad colour %d", colour);
    int codes[4];
    for (int i = 0; i < n; i++) {
        codes[i] = off_code(tg[i][0], tg[i][1]);
        if (codes[i] < 0) ERR("target {%d,%d} is not one step, one diagonal or two steps straight", tg[i][0], tg[i][1]);
    }
    if (type >= NRULES) {           // mod type: arrowmods sends for it
        if (tdef[type].kind != K_SCRIPT) ERR("type %d is not defined (define it first)", type);
        soft_rule[type].set = n > 0; soft_rule[type].n = (uint8_t)n;
        for (int o = 0; o < 8; o++) for (int k = 0; k < n; k++) soft_rule[type].code[o][k] = (uint8_t)code_orient(codes[k], o / 2, o & 1);
        return 1;
    }
    uint8_t *b = rule_patch[type].bytes;
    memset(b, 0xff, RULE_SIZE);
    b[0] = n > 0; b[1] = (uint8_t)colour;
    for (int o = 0; o < 8; o++) {
        b[2 + o] = (uint8_t)n;
        for (int k = 0; k < n; k++) b[10 + o * 4 + k] = (uint8_t)code_orient(codes[k], o / 2, o & 1);
    }
    rule_patch[type].set = 1; rule_patches_pending = 1;
    return 1;
}
HIDDEN int am_rules_clear(int type, char *err, size_t errn) { return am_rules_set(type, 0, NULL, 0, err, errn); }

HIDDEN int am_sprite(int type, const char *path, char *err, size_t errn) {
    if (!loading) ERR("sprites can only be set while the mod loads");
    if (type < 1 || type >= AM_NTYPES) ERR("type must be 1..%d", AM_NTYPES - 1);
    if (!path || !path[0]) ERR("sprite must be a file inside the mod's folder (no absolute paths or \"..\")");
    FILE *f = fopen(path, "rb");
    if (!f) ERR("cannot open %s", path);
    fseek(f, 0, SEEK_END); long len = ftell(f); fseek(f, 0, SEEK_SET);
    if (len <= 0 || len > 16 << 20) { fclose(f); ERR("%s: bad size", path); }
    uint8_t *buf = malloc((size_t)len);
    if (!buf || fread(buf, 1, (size_t)len, f) != (size_t)len) { fclose(f); free(buf); ERR("cannot read %s", path); }
    fclose(f);
    int w, h, ch;
    uint8_t *img = stbi_load_from_memory(buf, (int)len, &w, &h, &ch, 4);
    free(buf);
    if (!img) ERR("%s: not a PNG image (%s)", path, stbi_failure_reason());
    // Scale to 256x256 (box filter when shrinking, nearest when growing) and premultiply alpha.
    uint8_t *px = malloc(CELL * CELL * 4);
    if (!px) { stbi_image_free(img); ERR("out of memory"); }
    for (int y = 0; y < CELL; y++)
        for (int x = 0; x < CELL; x++) {
            int sx0 = x * w / CELL, sx1 = (x + 1) * w / CELL, sy0 = y * h / CELL, sy1 = (y + 1) * h / CELL;
            if (sx1 <= sx0) sx1 = sx0 + 1;
            if (sy1 <= sy0) sy1 = sy0 + 1;
            unsigned acc[4] = {0}, cnt = 0;
            for (int yy = sy0; yy < sy1; yy++)
                for (int xx = sx0; xx < sx1; xx++) {
                    const uint8_t *s = img + ((size_t)yy * w + xx) * 4;
                    unsigned a = s[3];
                    acc[0] += s[0] * a; acc[1] += s[1] * a; acc[2] += s[2] * a; acc[3] += a; cnt++;
                }
            uint8_t *d = px + ((size_t)y * CELL + x) * 4;
            for (int k = 0; k < 3; k++) d[k] = (uint8_t)((acc[k] / 255 + cnt / 2) / cnt);
            d[3] = (uint8_t)((acc[3] + cnt / 2) / cnt);
        }
    stbi_image_free(img);
    for (int i = 0; i < nsprites; i++) if (sprites[i].type == type) { free(sprites[i].px); sprites[i].px = px; return 1; }
    sprites[nsprites++] = (Sprite){ type, px };
    return 1;
}

HIDDEN int am_on_tick(AmCb cb) {
    if (!loading || ngcb >= MAX_GCB) return 0;
    gcb[ngcb++] = cb;
    return 1;
}
HIDDEN int am_on_late(AmCb cb) {
    if (!loading || nlcb >= MAX_GCB) return 0;
    lcb[nlcb++] = cb;
    return 1;
}

// ------------------------------------------------------------- mod loading
static int ends_with(const char *s, const char *suf) {
    size_t a = strlen(s), b = strlen(suf);
    return a >= b && strcmp(s + a - b, suf) == 0;
}
static int is_file(const char *p) { FILE *f = fopen(p, "rb"); if (f) fclose(f); return f != NULL; }

// Load order: higher priority first, then by name. A mod sets its priority with "@priority N" in
// a comment near the top of its script (first 4 KB), or "priority = N" in a mod.ini in its folder
// (the way for native plugins). Default 0.
typedef struct { char *name; int prio; } ModEnt;
static int cmpmod(const void *a, const void *b) {
    const ModEnt *x = a, *y = b;
    if (x->prio != y->prio) return x->prio > y->prio ? -1 : 1;
    return strcmp(x->name, y->name);
}
static int find_int_after(const char *buf, const char *tag, int *out) {
    for (const char *p = strstr(buf, tag); p; p = strstr(p + 1, tag)) {
        const char *q = p + strlen(tag);
        while (*q == ' ' || *q == '\t' || *q == '=' || *q == ':') q++;
        char *end; long v = strtol(q, &end, 10);
        if (end != q && v >= -1000000 && v <= 1000000) { *out = (int)v; return 1; }
    }
    return 0;
}
static int read_head(const char *path, char *buf, size_t n) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t k = fread(buf, 1, n - 1, f); fclose(f);
    buf[k] = 0;
    return 1;
}
static int mod_priority(const char *dir, const char *entry) {
    char path[4096], buf[4096]; int v = 0;
    snprintf(path, sizeof path, "%s%c%s%cmod.ini", dir, PATHSEP, entry, PATHSEP);
    if (read_head(path, buf, sizeof buf) && find_int_after(buf, "priority", &v)) return v;
    static const char *mains[] = { "main.lua", "main.js", "main.py" };
    if (ends_with(entry, ".lua") || ends_with(entry, ".js") || ends_with(entry, ".py")) {
        snprintf(path, sizeof path, "%s%c%s", dir, PATHSEP, entry);
        if (read_head(path, buf, sizeof buf) && find_int_after(buf, "@priority", &v)) return v;
        return 0;
    }
    for (int i = 0; i < 3; i++) {
        snprintf(path, sizeof path, "%s%c%s%c%s", dir, PATHSEP, entry, PATHSEP, mains[i]);
        if (read_head(path, buf, sizeof buf)) return find_int_after(buf, "@priority", &v) ? v : 0;
    }
    return 0;
}

// Native plugins are machine code with the same access as the game itself: no sandbox is
// possible. One loads only if its folder name is a line of arrowmods-trust.txt, which sits next to
// the mods folder (not in it, so dropping a mod folder in can never trust itself).
#define TRUST_FILE "arrowmods-trust.txt"
static int native_trusted(const char *name) {
    char p[4200], line[512];
    snprintf(p, sizeof p, "%s%c" TRUST_FILE, libdir, PATHSEP);
    FILE *f = fopen(p, "r");
    if (!f) return 0;
    int ok = 0;
    while (!ok && fgets(line, sizeof line, f)) {
        char *a = line, *e;
        while (*a == ' ' || *a == '\t') a++;
        e = a + strlen(a);
        while (e > a && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t')) *--e = 0;
        if (*a && *a != '#' && !strcmp(a, name)) ok = 1;
    }
    fclose(f);
    return ok;
}

static void load_one(const char *dir, const char *entry) {
    char path[4096], sub[4096], name[256];
    snprintf(name, sizeof name, "%s", entry);
    snprintf(path, sizeof path, "%s%c%s", dir, PATHSEP, entry);
    if (ends_with(entry, ".lua") || ends_with(entry, ".js") || ends_with(entry, ".py")) {
        int js = ends_with(entry, ".js"), py = ends_with(entry, ".py");
        name[strlen(name) - (js || py ? 3 : 4)] = 0;
        loading_mod = name;
        logf_("mod %s (%s)\n", name, entry);
        if (js) am_js_load(path, dir, name); else if (py) am_py_load(path, dir, name); else am_lua_load(path, dir, name);
        return;
    }
    snprintf(sub, sizeof sub, "%s%cmain.lua", path, PATHSEP);
    if (is_file(sub)) { loading_mod = name; logf_("mod %s (%s/main.lua)\n", name, entry); am_lua_load(sub, path, name); return; }
    snprintf(sub, sizeof sub, "%s%cmain.js", path, PATHSEP);
    if (is_file(sub)) { loading_mod = name; logf_("mod %s (%s/main.js)\n", name, entry); am_js_load(sub, path, name); return; }
    snprintf(sub, sizeof sub, "%s%cmain.py", path, PATHSEP);
    if (is_file(sub)) { loading_mod = name; logf_("mod %s (%s/main.py)\n", name, entry); am_py_load(sub, path, name); return; }
#ifdef _WIN32
    snprintf(sub, sizeof sub, "%s%cplugin.dll", path, PATHSEP);
#else
    snprintf(sub, sizeof sub, "%s%cplugin.so", path, PATHSEP);
#endif
    if (is_file(sub)) {
        loading_mod = name; logf_("mod %s (native plugin %s)\n", name, sub);
        if (!native_trusted(name)) {
            am_log("  error: not loaded: native plugins run with full access to your computer. If you trust "
                   "this mod, add a line \"%s\" to " TRUST_FILE " next to the mods folder.", name);
            return;
        }
        am_native_load(sub, path, name);
        return;
    }
}

static void load_mods(void) {
    char dir[4096];
    snprintf(dir, sizeof dir, "%s%cmods", libdir, PATHSEP);
    char *names[512]; int n = 0;
#ifdef _WIN32
    char pat[4200]; snprintf(pat, sizeof pat, "%s\\*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) { logf_("no mods folder (%s)\n", dir); return; }
    do {
        if (fd.cFileName[0] == '.' || n >= 512) continue;
        names[n++] = strdup(fd.cFileName);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(dir);
    if (!d) { logf_("no mods folder (%s)\n", dir); return; }
    struct dirent *e;
    while ((e = readdir(d)) && n < 512) if (e->d_name[0] != '.') names[n++] = strdup(e->d_name);
    closedir(d);
#endif
    static ModEnt ents[512];
    for (int i = 0; i < n; i++) { ents[i].name = names[i]; ents[i].prio = mod_priority(dir, names[i]); }
    qsort(ents, (size_t)n, sizeof *ents, cmpmod);
    for (int i = 0; i < n; i++) if (ents[i].prio) logf_("priority %d: %s\n", ents[i].prio, ents[i].name);
    reg_load();
    loading = 1;
    loading_now = 1;
    for (int i = 0; i < n; i++) {
        cur_mod_failed = 0;
        load_one(dir, ents[i].name);
        if (cur_mod_failed) mods_failed++; else mods_ok++;
        free(ents[i].name);
    }
    loading_now = 0;
    loading = 0; loading_mod = "";
    reg_save();
    int ndef = 0;
    for (int t = 0; t < AM_NTYPES; t++) if (tdef[t].kind == K_SCRIPT) ndef++;
    logf_("mods loaded: %d arrow type(s) defined, %d toolbar row(s), %d sprite(s), %d tick / %d late handler(s)%s\n",
          ndef, nrows, nsprites, ngcb, nlcb, rule_patches_pending ? ", send rules changed" : "");
}

// ------------------------------------------------------------------- init
// After loading: the "Mods" row goes after the mods' own rows, without the types those already hold.
static void finish_rows(void) {
    Row m = { {0}, 0 };
    for (int i = 0; i < modrow.n; i++) {
        int dup = 0;
        for (int r = 0; r < nrows && !dup; r++) for (int k = 0; k < rows[r].n; k++) if (rows[r].t[k] == modrow.t[i]) { dup = 1; break; }
        if (!dup) m.t[m.n++] = modrow.t[i];
    }
    if (m.n && nrows < MAX_ROWS) rows[nrows++] = m;
}

// Verify everything, then hook. Returns quietly (mod disabled) on any mismatch.
static int install(void) {
    for (int i = 0; i < F_COUNT; i++)
        if (!code_ok(i)) { logf_("game build not recognised (function %d at %#lx differs); mods disabled\n", i, (unsigned long)FN[i].va); return 0; }

    g_get_type  = (get_type_fn)(base + FN[F_GET_TYPE].va);
    g_set_sig   = (set_sig_fn)(base + FN[F_SET_SIG].va);
    g_set_flip  = (set_u_fn)(base + FN[F_SET_FLIP].va);
    g_set_rot   = (set_u_fn)(base + FN[F_SET_ROT].va);
    g_set_extra = (set_u_fn)(base + FN[F_SET_EXTRA].va);
    g_remove    = (xy_u_fn)(base + FN[F_REMOVE].va);
    g_add_in    = (xy_u_fn)(base + FN[F_ADD_IN].va);
    g_blocked   = (blocked_fn)(base + FN[F_BLOCKED].va);

#ifdef _WIN32
    tramp_pool = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tramp_pool) { logf_("VirtualAlloc failed; mods disabled\n"); return 0; }
#else
    tramp_pool = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (tramp_pool == MAP_FAILED) { logf_("mmap failed; mods disabled\n"); return 0; }
#endif

    // Tracking hooks first: the tick logic relies on them.
    orig_set_type = hook(F_SET_TYPE, (void *)stub_set_type, "set_arrow_type_and_data");
    orig_snapshot = hook(F_SNAPSHOT, (void *)stub_snapshot, "restore_snapshot");
    orig_cellcfg  = hook(F_CELLCFG,  (void *)stub_cellcfg,  "restore_cell_configuration");
    orig_copyreg  = hook(F_COPYREG,  (void *)stub_copyreg,  "copy_region");
    orig_add_in   = hook(F_ADD_IN,   (void *)stub_add_in,   "add_incoming_signal");
    orig_proj     = hook(F_PROJ,     (void *)stub_proj,     "projectile_incoming");
    int tracking = orig_set_type && orig_snapshot && orig_cellcfg && orig_copyreg;
    g_set_type = (set_type_fn)(base + FN[F_SET_TYPE].va);   // through the stub, so arrows the mod moves stay listed

    if (tracking) {
        orig_ut[0] = (fn6)hook(F_UT0, (void *)hk_ut0, "update_tick 0");
        orig_ut[1] = (fn6)hook(F_UT1, (void *)hk_ut1, "update_tick 1");
        orig_ut[2] = (fn6)hook(F_UT2, (void *)hk_ut2, "update_tick 2");
    }
    orig_toolbar = (fn6)hook(F_TOOLBAR, (void *)hk_toolbar, "toolbar groups");
    orig_toolcfg = (fn6)hook(F_TOOLCFG, (void *)hk_toolcfg, "toolbar configuration");
    orig_rights  = hook(F_RIGHTS,  (void *)stub_rights,  "player rights");
    orig_crights = hook(F_CRIGHTS, (void *)stub_crights, "controls rights");
    orig_qpick   = hook(F_QPICK,   (void *)stub_qpick,   "quick pick");
    orig_ctlupd  = hook(F_CTLUPD,  (void *)stub_ctlupd,  "controls update");
    orig_tex = (tex_fn)hook(F_TEX, (void *)hk_tex, "texture loader");
    orig_desc = (desc_fn)hook(F_DESC, (void *)hk_desc, "arrow descriptions");
    // Renderer: let types 44..63 be drawn (all four sites checked first; all or none)
    int rok = 1;
    for (size_t i = 0; i < NRENDER; i++) rok &= memcmp((void *)(base + RENDER[i].va), RENDER[i].b, RENDER[i].n) == 0;
    for (size_t i = 0; i < NRENDER && rok; i++) { uint8_t v = AM_NTYPES - 1; rok &= write_code((uint8_t *)(base + RENDER[i].va) + RENDER[i].at, &v, 1); }
    render_ok = rok;

    // main menu status line (all or nothing; any mismatch leaves the label alone)
    {
        uint8_t *slot = (uint8_t *)(base + MENU_SLOT), *date = (uint8_t *)(base + MENU_DATE);
        uintptr_t sp; uint64_t sl; memcpy(&sp, slot, 8); memcpy(&sl, slot + 8, 8);
        int ok = sp == (uintptr_t)date && sl == 8 && memcmp((void *)(base + MENU_TMPL), MENU_TMPL_OLD, 8) == 0;
        for (size_t i = 0; i < sizeof MENU / sizeof *MENU && ok; i++) ok = memcmp((void *)(base + MENU[i].va), MENU[i].b, MENU[i].n) == 0;
        if (ok) {
            int n = snprintf(menu_text, sizeof menu_text, "%.8s\narrowmods " AM_VERSION ": %d mod%s", (const char *)date, mods_ok, mods_ok == 1 ? "" : "s");
            if (mods_failed && n > 0 && (size_t)n < sizeof menu_text)
                snprintf(menu_text + n, sizeof menu_text - (size_t)n, ", %d failed, see log", mods_failed);
            uintptr_t np = (uintptr_t)menu_text; uint64_t nl = strlen(menu_text);
            uint8_t ns[16]; memcpy(ns, &np, 8); memcpy(ns + 8, &nl, 8);
            ok = write_code(slot, ns, 16) && write_code((uint8_t *)(base + MENU_TMPL), MENU_TMPL_NEW, 2);
            for (size_t i = 0; i < sizeof MENU / sizeof *MENU && ok; i++) ok = write_code((uint8_t *)(base + MENU[i].va), MENU[i].to, MENU[i].n);
        }
        menu_ok = ok;
    }
    logf_("ready: tracking %s, ticks %s, toolbar %s, sprites %s, names %s, types 44-63 drawn %s, direct input %s, projectiles %s, menu label %s\n", tracking ? "ok" : "FAILED",
          (orig_ut[0] && orig_ut[1] && orig_ut[2]) ? "ok" : "PARTIAL",
          (orig_toolbar && orig_toolcfg && orig_rights && orig_crights && orig_qpick && orig_ctlupd) ? "ok" : "PARTIAL",
          orig_tex ? "ok" : "FAILED", orig_desc ? "ok" : "FAILED", render_ok ? "ok" : "NO (renderer code differs)", orig_add_in ? "ok" : "FAILED", orig_proj ? "ok" : "FAILED", menu_ok ? "ok" : "not changed");
    return 1;
}

// Debug level: env var ARROWMODS_DEBUG, else an arrowmods.debug file next to the library.
static void read_debug_setting(void) {
    const char *e = getenv("ARROWMODS_DEBUG");
    if (!e) e = getenv("GREEN_ARROWS_DEBUG");
    if (e && *e >= '1' && *e <= '9') { debug = *e - '0'; return; }
    char f[4200]; snprintf(f, sizeof f, "%s%carrowmods.debug", libdir, PATHSEP);
    FILE *df = fopen(f, "r");                      // contents "2" = traces too
    if (df) { int c = fgetc(df); fclose(df); debug = (c >= '1' && c <= '9') ? c - '0' : 1; }
}

// Common start-up once base and libdir are known: verify the build, load mods, hook.
static void start(void) {
    snprintf(logpath, sizeof logpath, "%s%carrowmods.log", libdir, PATHSEP);
    read_debug_setting();
    logf_("---- arrowmods " AM_VERSION " loaded\n");
    for (int i = 0; i < F_COUNT; i++)
        if (!code_ok(i)) { logf_("game build not recognised (function %d at %#lx differs); mods disabled\n", i, (unsigned long)FN[i].va); return; }
    load_mods();
    finish_rows();
    install();
}

#ifdef _WIN32
// --------------------------------------------------------- Windows: dwmapi.dll proxy
// The game imports dwmapi.dll, which Windows looks for next to the exe first. Every export of the
// real System32 dwmapi.dll is forwarded through a jump slot (see dwmapi_proxy.S); the slots are
// filled here, before the game calls any of them.
extern void *dwm_slots[];
extern const char *const dwm_names[];
extern const unsigned short dwm_ords[];
extern const unsigned dwm_count;
static HRESULT WINAPI dwm_missing(void) { return E_NOTIMPL; }

static void load_real_dwmapi(void) {
    char path[MAX_PATH];
    UINT n = GetSystemDirectoryA(path, MAX_PATH);
    HMODULE real = NULL;
    if (n && n < MAX_PATH - 12) { strcpy(path + n, "\\dwmapi.dll"); real = LoadLibraryA(path); }
    for (unsigned i = 0; i < dwm_count; i++) {
        FARPROC p = NULL;
        if (real) p = dwm_names[i] ? GetProcAddress(real, dwm_names[i]) : GetProcAddress(real, MAKEINTRESOURCEA(dwm_ords[i]));
        dwm_slots[i] = p ? (void *)p : (void *)dwm_missing;
    }
}

static int init_mod(HINSTANCE self) {
    char exe[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, exe, MAX_PATH);
    if (!n || n >= MAX_PATH) return 0;
    const char *slash = strrchr(exe, '\\');
    if (!slash || _stricmp(slash + 1, "Logic Arrows.exe") != 0) return 0;   // only inside the game

    n = GetModuleFileNameA(self, libdir, sizeof libdir);
    char *d = n ? strrchr(libdir, '\\') : NULL;
    if (d) *d = 0; else strcpy(libdir, ".");

    base = (uintptr_t)GetModuleHandleA(NULL);
    InitializeCriticalSection(&mu);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    if (nt->FileHeader.TimeDateStamp != EXE_STAMP || nt->OptionalHeader.SizeOfImage != EXE_SIZE) {
        snprintf(logpath, sizeof logpath, "%s\\arrowmods.log", libdir);
        logf_("---- arrowmods " AM_VERSION ": game build not recognised (exe %#lx/%#lx); mods disabled\n",
              (unsigned long)nt->FileHeader.TimeDateStamp, (unsigned long)nt->OptionalHeader.SizeOfImage);
        return 0;
    }
    return 1;
}

#ifndef AM_HARNESS
BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(self);
        load_real_dwmapi();
        if (init_mod(self)) start();
    }
    return TRUE;
}
#endif
#else
// ----------------------------------------------------------------- Linux: LD_PRELOAD
static int find_base(struct dl_phdr_info *i, size_t s, void *d) { (void)s; (void)d; base = i->dlpi_addr; return 1; }

static int init_mod(void) {
    char exe[4096];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n <= 0) return 0;
    exe[n] = 0;
    const char *slash = strrchr(exe, '/');
    if (!slash || strcmp(slash + 1, "Logic Arrows") != 0) return 0;   // only inside the game
    Dl_info di;
    if (dladdr((void *)init_mod, &di) && di.dli_fname) {
        snprintf(libdir, sizeof libdir, "%s", di.dli_fname);
        char *d = strrchr(libdir, '/');
        if (d) *d = 0; else strcpy(libdir, ".");
    } else strcpy(libdir, "/tmp");
    dl_iterate_phdr(find_base, NULL);
    return 1;
}

#ifndef AM_HARNESS
__attribute__((constructor)) static void init(void) { if (init_mod()) start(); }
#endif
#endif
