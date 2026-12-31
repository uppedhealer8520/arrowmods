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

#define AM_VERSION "2.7"

enum { T_NORMAL = 1, T_PROJECTILE = 31, T_DETECTOR = 32, T_SCRIPT = 33, T_MESSAGE = 34, T_FLASH = 35,
       T_PISTON = 36, T_SWAP = 37, T_ROTATOR = 38, T_MIRROR = 39, T_RECEIVER = 40, T_SENDER = 41 };

// Who drives each arrow type's tick behaviour.
enum { K_NONE = 0, K_SCRIPT = 2 };
typedef struct {
    uint8_t kind, glow, toolbar;
    uint8_t tick_powered;   // skip the tick callback when the arrow is not powered (opt-in, 2.6+)
    uint8_t replay;         // its callbacks may be replayed when the map loops (2.7, am_replay.h)
    uint8_t watch;          // late is skipped while the cell behind stays the same (2.7, watch_quiet)
    AmCb tick, late;        // per-arrow callbacks (phase 3 and phase 5)
    char name[48], mod[64], key[48], desc[256], when[256];
} TypeDef;
static TypeDef tdef[AM_MAXTYPES];           // by logical ID (see am_api.h)
static int host_live[AM_NTYPES];             // host 44..63: number of defined logical types on it
// Is a cell of this type byte driven by a mod?
static int managed(unsigned t) {
    if (t >= AM_NTYPES) return 0;
    return t >= AM_FIRST_MOD ? host_live[t] > 0 : tdef[t].kind != K_NONE;
}
// Logical IDs: a host cell (44..63) keeps its variant in the high byte of extra.
static int L_host(int L) { return L < AM_FIRST_MOD ? L : AM_FIRST_MOD + (L - AM_FIRST_MOD) % AM_NHOST; }
static int L_var(int L)  { return L < AM_FIRST_MOD ? 0 : (L - AM_FIRST_MOD) / AM_NHOST; }
static int is_host(unsigned t) { return t >= AM_FIRST_MOD && t < AM_NTYPES; }
// Logical ID of a 12-byte cell record (R_EXTRA = 0, R_TYPE = 2)
static int rec_logical(const uint8_t *r) { return is_host(r[2]) ? r[2] + r[1] * AM_NHOST : r[2]; }
// The part of extra a mod sees: the low byte for mod types, all 16 bits for game types
static int rec_extra(const uint8_t *r) { return is_host(r[2]) ? r[0] : *(const uint16_t *)r; }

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
    F_SINGLE,    // SelectedMap::set_single_arrow_with_payloads(sel, packed cell, a, b): picking a type
    F_LAYOUT,    // GameToolbarUi::refresh_layout(self): rebuilds the toolbar slots and icons
    F_RECORD,    // CellHistoryRecorder::record(self, chunk, cell): what a cell was before this tick, for undo
    // only hooked for timing (am_time.h)
    F_SIMSTEP,   // GameScene::update_simulation_once_with_history(self, bool)
    F_MAPSNAP,   // GameMap::snapshot(sret, self)
    F_PREDICT,   // GameScene::update_signal_prediction(self, time, time)
    F_BACKHIST,  // GameMap::finish_history_tick(self, snapshot)
    F_UNDOHIST,  // GameScene::finish_construction_recording_with_history(sret, self, recording, bool)
    F_CHANGES,   // GameMap::finish_structural_changes(sret, self)
    F_UNDOREC,   // Controls::record_simulation_action(self, action)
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
    [F_SET_SIG]   = {0x8c8040, 19, WBIG(0x28, 0x01)},
    [F_SET_FLIP]  = {0x8c88d0, 16, WSMALL(0x48)},
    [F_SET_ROT]   = {0x8cc330, 16, WSMALL(0x48)},
    [F_SET_EXTRA] = {0x8c57e0, 16, {0x55,0x41,0x57,0x41,0x56,0x41,0x54,0x56,0x57,0x53,0x48,0x83,0xec,0x50,0x48,0x8d}},
    [F_REMOVE]    = {0x8c50a0, 16, {0x55,0x41,0x57,0x41,0x56,0x56,0x57,0x53,0x48,0x83,0xec,0x48,0x48,0x8d,0x6c,0x24}},
    [F_ADD_IN]    = {0x8e9250, 17, {0x55,0x41,0x57,0x41,0x56,0x56,0x57,0x53,0x48,0x83,0xec,0x48,0x48,0x8d,0x6c,0x24,0x40}},
    [F_BLOCKED]   = {0x8f18a0, 16, {W12,0x48,0x81,0xec,0xb8}},
    [F_DESC]      = {0x7bfdb0, 19, {0x55,0x56,0x57,0x53,0x48,0x81,0xec,0x88,0x00,0x00,0x00,0x48,0x8d,0xac,0x24,0x80,0x00,0x00,0x00}},
    [F_PROJ]      = {0x8e1f60, 21, {0x55,0x56,0x57,0x53,0x48,0x83,0xec,0x48,0x48,0x8d,0x6c,0x24,0x40,0x48,0xc7,0x45,0x00,0xfe,0xff,0xff,0xff}},
    [F_SINGLE]    = {0x8c2f40, 19, WBIG(0xa8, 0x00)},
    [F_LAYOUT]    = {0x5098d0, 19, WBIG(0xa8, 0x00)},
    [F_RECORD]    = {0x8da660, 12, {0x55,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x56,0x57,0x53}},
    [F_SIMSTEP]   = {0x7a2300, 19, WBIG(0x98, 0x08)},
    [F_MAPSNAP]   = {0x8d9800, 19, WBIG(0xa8, 0x01)},
    [F_PREDICT]   = {0x68cd00, 19, WBIG(0xa8, 0x0a)},
    [F_BACKHIST]  = {0x8dc680, 19, WBIG(0x58, 0x02)},
    [F_UNDOHIST]  = {0x6305c0, 19, WBIG(0xa8, 0x03)},
    [F_CHANGES]   = {0x8ddd00, 19, WBIG(0x18, 0x01)},
    [F_UNDOREC]   = {0x668cc0, 19, WBIG(0x98, 0x00)},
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
    [F_SET_SIG]   = {0x4867810, 17, PRO_BIG(0xe8, 0x00)},
    [F_SET_FLIP]  = {0x4867eb0, 8, {0x55,0x41,0x57,0x41,0x56,0x41,0x55,0x41}},
    [F_SET_ROT]   = {0x486ad00, 8, {0x55,0x41,0x57,0x41,0x56,0x41,0x55,0x41}},
    [F_SET_EXTRA] = {0x4865490, 8, {0x55,0x41,0x57,0x41,0x56,0x41,0x55,0x41}},
    [F_REMOVE]    = {0x4864e80, 8, {0x55,0x41,0x57,0x41,0x56,0x53,0x50,0x89}},
    [F_ADD_IN]    = {0x4884a70, 15, {0x55,0x41,0x57,0x41,0x56,0x41,0x54,0x53,0x48,0x83,0xec,0x10,0x48,0x89,0xfb}},
    [F_BLOCKED]   = {0x488bfc0, 8, {0x55,0x41,0x57,0x41,0x56,0x41,0x55,0x41}},
    [F_DESC]      = {0x475e9a0, 17, {0x55,0x41,0x57,0x41,0x56,0x41,0x54,0x53,0x48,0x83,0xec,0x50,0x89,0xf5,0x49,0x89,0xfe}},
    // ends with jne rel32 (6 bytes): hook() rewrites it in the trampoline
    [F_PROJ]      = {0x487e850, 19, {0x41,0x57,0x41,0x56,0x41,0x54,0x53,0x50,0x48,0x83,0x7e,0x10,0x00,0x0f,0x85,0x2d,0x01,0x00,0x00}},
    [F_SINGLE]    = {0x4863280, 17, PRO_BIG(0x98, 0x00)},
    [F_LAYOUT]    = {0x45639a0, 10, {L10}},
    [F_RECORD]    = {0x48775e0, 14, {L10,0x48,0x83,0xec,0x18}},
    [F_SIMSTEP]   = {0x473c230, 17, PRO_BIG(0x18, 0x08)},
    [F_MAPSNAP]   = {0x4876990, 17, PRO_BIG(0x68, 0x01)},
    [F_PREDICT]   = {0x467a6d0, 17, PRO_BIG(0x28, 0x0a)},
    [F_BACKHIST]  = {0x48794f0, 17, PRO_BIG(0xd8, 0x01)},
    [F_UNDOHIST]  = {0x4632000, 17, PRO_BIG(0x48, 0x03)},
    [F_CHANGES]   = {0x487a770, 17, PRO_BIG(0xe8, 0x00)},
    [F_UNDOREC]   = {0x46597c0, 14, {L10,0x48,0x83,0xec,0x58}},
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
static void game_free(void *p) { HeapFree(GetProcessHeap(), 0, p); }
#define PATHSEP '\\'
#else
static pthread_mutex_t mu = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
#define LOCK()   pthread_mutex_lock(&mu)
#define UNLOCK() pthread_mutex_unlock(&mu)
static void *game_alloc(size_t n) { return malloc(n); }
static void *game_realloc(void *p, size_t n) { return realloc(p, n); }
static void game_free(void *p) { free(p); }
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
// A toolbar slot is one byte: a game type, a host type 44..63 (variant 0 of that host) or an
// alias byte 65..254 that stands for one variant type (see "Variant types" below).
// The toolbar shows groups of up to 5 slots (the game's own: 8 groups of 2..5). Page 0 is the
// normal toolbar: the game's groups plus the rows mods asked for (arrows.toolbar). Pages 1.. hold
// only the other mod types (toolbar = true), in groups of 5, a new group for each mod, up to 8
// groups a page; flipping a page swaps the toolbar's whole group list.
// Controls keeps its own list, which decides what may be picked, placed, pasted and rotated: it
// always gets every row of every page, plus a hidden row with every host type in use (so
// arrows of any variant can be pasted). So nothing depends on the page shown.
typedef struct { size_t cap; uint8_t *ptr; size_t len; } VecU8;
typedef struct { size_t cap; VecU8 *ptr; size_t len; } VecVecU8;
#define MAX_ROWS 12
#define MAX_ROW_LEN 16
#define GROUP_SLOTS 5              // slots in one toolbar group (the game's layout is [u8; 5])
#define PAGE_GROUPS 9              // groups on one mod page (the user's choice)
typedef struct { uint8_t t[24]; uint8_t n; } Row;          // up to MAX_ROW_LEN; hostrow up to 20
typedef struct { int t[MAX_ROW_LEN]; uint8_t n; } LRow;   // a mod's row, by logical ID
static LRow urows[MAX_ROWS]; static int nurows;   // rows mods asked for (arrows.toolbar)
static Row rows[MAX_ROWS]; static int nrows;      // the same as toolbar bytes (built at install)
static int *modlist; static int nmodlist, modlist_cap;   // toolbar = true types not in a mod's row
typedef struct { Row r; int page; int mod_first; } MGroup;   // a group on a mod page (page 1..)
static MGroup *mgroups; static int nmgroups;
static Row hostrow;                // Controls only: every host type in use
static int page, npages;           // page shown (0 = normal toolbar), number of mod pages
static int rows_frozen;            // the first toolbar has been built
static int render_ok;              // the renderer draws types 44..63 (and variants, see caves)
static void *ui_toolbar, *ui_controls;   // last GameToolbarUi / Controls seen (for page flips)
static VecVecU8 ui_saved; static int ui_saved_ok;   // the toolbar's own list while a mod page shows

static int row_has(const VecVecU8 *v, const uint8_t *t, int n) {
    for (size_t i = 0; i < v->len; i++)
        if (v->ptr[i].len == (size_t)n && memcmp(v->ptr[i].ptr, t, (size_t)n) == 0) return 1;
    return 0;
}
static void add_row(VecVecU8 *v, const uint8_t *t, int n) {
    if (!n || row_has(v, t, n)) return;
    if (v->len == v->cap) {
        VecU8 *np = v->cap ? game_realloc(v->ptr, (v->cap + 1) * sizeof *np) : game_alloc(sizeof *np);
        if (!np) return;
        v->ptr = np; v->cap++;
    }
    size_t cap = n > MAX_ROW_LEN ? (size_t)n : MAX_ROW_LEN;
    uint8_t *g = game_alloc(cap);
    if (!g) return;
    memcpy(g, t, (size_t)n);
    v->ptr[v->len++] = (VecU8){ cap, g, (size_t)n };
}
static void free_groups(VecVecU8 *v) {
    for (size_t i = 0; i < v->len; i++) if (v->ptr[i].cap) game_free(v->ptr[i].ptr);
    if (v->cap) game_free(v->ptr);
    *v = (VecVecU8){ 0, NULL, 0 };
}
// controls: 0 = a toolbar / player-rights list (page 0 only), 1 = Controls (everything).
static void add_rows_to(VecVecU8 *v, int controls) {
    if (!v || v->len > 256) return;
    for (int r = 0; r < nrows; r++) add_row(v, rows[r].t, rows[r].n);
    if (controls) {
        for (int g = 0; g < nmgroups; g++) add_row(v, mgroups[g].r.t, mgroups[g].r.n);
        add_row(v, hostrow.t, hostrow.n);
    }
    rows_frozen = 1;
}
static void add_rows(VecVecU8 *v) { add_rows_to(v, 0); }
static void *hk_toolbar(void *o, void *a, void *b, void *c, void *d, void *e) { orig_toolbar(o, a, b, c, d, e); add_rows(o); return o; }
static void *hk_toolcfg(void *o, void *a, void *b, void *c, void *d, void *e) { orig_toolcfg(o, a, b, c, d, e); add_rows(o); return o; }
static VecVecU8 *ctl_groups(void *ctl) { return (VecVecU8 *)((uint8_t *)ctl + 0x9e0); }
#define UI_GROUPS 0x1e8            // GameToolbarUi: Vec<Vec<u8>> moved in by set_player_rights
// A page flip only touches the toolbar if its list is still the one it was given (by
// set_player_rights, or by the last flip): a toolbar that was freed or rebuilt is left alone.
static void *ui_list;              // the toolbar's group list buffer as last seen
// set_player_rights(self, &rights): the toolbar frees its list and takes the rights' one, so a
// list saved for a page flip is ours to free, and the toolbar is back on page 0.
HIDDEN void note_rights(void *self, void *rights) {
    if (ui_saved_ok) { free_groups(&ui_saved); ui_saved_ok = 0; }
    page = 0;
    ui_toolbar = self; add_rows(rights);
    ui_list = ((VecVecU8 *)rights)->ptr;           // moved into the toolbar by the original
}
HIDDEN void note_crights(void *self, void *rights) { ui_controls = self; add_rows_to(rights, 1); }
// quick_pick_arrow_type(self, type): it checks Controls' own group list.
HIDDEN void note_qpick(void *ctl, unsigned type) { (void)type; ui_controls = ctl; add_rows_to(ctl_groups(ctl), 1); }
// Controls::update runs every frame, so the rows are (re)added there; a no-op once present.
static void poll_page_keys(void);
static uint64_t tm_frames;                     // frames drawn, for am_time.h
HIDDEN void note_controls(void *ctl) {
    tm_frames++;
    ui_controls = ctl;
    if (debug >= 2 && ui_toolbar) {
        static uint64_t last = (uint64_t)-1;
        uint64_t sel = *(uint64_t *)((uint8_t *)ui_toolbar + 0x250);
        if (sel != last) { logf_("toolbar row selected: %llu (page %d)\n", (unsigned long long)sel, page + 1); last = sel; }
    }
    poll_page_keys();
    add_rows_to(ctl_groups(ctl), 1);
}
NOTIFY_STUB(stub_rights,  note_rights,   orig_rights)
NOTIFY_STUB(stub_crights, note_crights,  orig_crights)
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
#define CC_N 1024
static struct { uint32_t k, gen; uint8_t *c; } cc[CC_N];
static uint32_t cc_gen = 1;
static void *memo_map; static uint8_t *memo_ctrl; static size_t memo_items;
typedef struct { char k[128]; int id; } RegEnt;
#define NREG (AM_MAXTYPES - AM_FIRST_MOD)
static RegEnt reg[NREG];           // ID registry (see "ID registry" below)
static int16_t reg_of_id[AM_MAXTYPES];   // registry index + 1 per ID, 0 = free
static void memo_reset(void) { memo_map = NULL; }

static int rp_pass;                                          // loop replay (am_replay.h): reads are being recorded
static void rp_track(void *map, int32_t cx, int32_t cy);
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
    unsigned slot = ((unsigned)cx * 37u + (unsigned)cy) & (CC_N - 1);
    if (rp_pass >= 0) rp_track(map, cx, cy);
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
    int inputs;            // signals coming in on tick ptick (2.5)
    int pushes;            // how many of them are sends and player input for push_tick
    uint64_t wcell; uint32_t wtick; uint8_t wnew;   // watch_quiet: the cell behind, when it was seen, it was new then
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

// ---- checksums for loop replay: order does not matter for h2_add
typedef struct { uint64_t a, b; } H2;
static uint64_t mix64(uint64_t h) {
    h = (h ^ (h >> 30)) * 0xbf58476d1ce4e5b9ull; h = (h ^ (h >> 27)) * 0x94d049bb133111ebull; return h ^ (h >> 31);
}
static H2 h2_of(uint64_t p, uint64_t q, uint64_t r) {
    uint64_t x = mix64(p + 0x9E3779B97F4A7C15ull) ^ q; x = mix64(x + 0x9E3779B97F4A7C15ull) ^ r;
    return (H2){ mix64(x + 0x3C6EF372FE94F82Aull), mix64(x ^ 0xDAA66D2C7DDF743Full) };
}
static void h2_add(H2 *s, H2 h) { s->a += h.a; s->b += h.b; }
static void h2_sub(H2 *s, H2 h) { s->a -= h.a; s->b -= h.b; }
static int h2_eq(H2 x, H2 y) { return x.a == y.a && x.b == y.b; }

// ------------------------------------------------ managed arrow list per map
typedef struct { int32_t x, y; St *s; uint8_t *r; } Pos;   // r: the cell record, only valid from refresh to the engine's tick
typedef struct {
    void *map, *ctrl; size_t items;
    uint32_t epoch, tick, rules_gen; uint64_t used_at;
    Pos *g; size_t n, cap;
    // for loop replay: which map this is, and sums of the projectile hits (for tick hit_due), signals
    // put into managed arrows (sent_due) and "next" memory (pulse_due)
    uint32_t id, hit_due, sent_due, pulse_due; H2 hit_sum, sent_sum, pulse_sum;
    // locked cells (arrows.lock): lk = this tick's with what they hold, lk_next = asked for tick lk_due
    struct Fast *fast;                                        // am_fast.h
    struct Lock *lk, *lk_next; size_t nlk, caplk, nlkn, caplkn; uint32_t lk_due; H2 lk_sum;
} MapSt;
// A cell that keeps its state for a tick. type 0: nothing was there when the tick began.
typedef struct Lock { int32_t x, y; uint8_t type, sig; } Lock;
#define NMAPS 8
static MapSt maps[NMAPS];
static uint32_t g_epoch = 1;      // bumped by bulk edits; a map whose epoch differs is rescanned
static uint64_t use_clock;
static uint32_t map_ids;
static MapSt *cur_ms;             // the map whose callbacks are running

static void relink_all(void) {
    for (int i = 0; i < NMAPS; i++)
        for (size_t j = 0; j < maps[i].n; j++) maps[i].g[j].s = st_find(maps[i].map, maps[i].g[j].x, maps[i].g[j].y);
}
static MapSt *map_find(void *map) {
    for (int i = 0; i < NMAPS; i++) if (maps[i].map == map) return &maps[i];
    return NULL;
}
static void fast_free(struct Fast *f);
static MapSt *map_get(void *map) {
    MapSt *m = map_find(map);
    if (!m) {
        m = &maps[0];
        for (int i = 1; i < NMAPS; i++) if (maps[i].used_at < m->used_at) m = &maps[i];
        for (size_t i = 0; i < m->n; i++) if (m->g[i].s) m->g[i].s->listed = 0;
        Pos *g = m->g; size_t cap = m->cap;
        free(m->lk); free(m->lk_next); fast_free(m->fast);
        memset(m, 0, sizeof *m);
        m->map = map; m->g = g; m->cap = cap; m->id = ++map_ids;      // epoch 0 -> rescanned on first use
    }
    m->used_at = ++use_clock;
    return m;
}
static Lock *lock_at(int32_t x, int32_t y);
static void sum_for(uint32_t *due, H2 *sum, uint32_t t, int32_t x, int32_t y) {
    if (*due != t) { *due = t; *sum = (H2){0}; }
    h2_add(sum, h2_of((uint64_t)(uint32_t)x << 32 | (uint32_t)y, 0, 0));
}
// One more signal put straight into a managed arrow for tick t (a send or player input).
static void push(MapSt *m, St *s, uint32_t t) {
    if (s->push_tick != t) { s->push_tick = t; s->pushes = 0; }
    s->pushes++;
    sum_for(&m->sent_due, &m->sent_sum, t, s->x, s->y);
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
    m->g[m->n++] = (Pos){ x, y, s, NULL };
    s->listed = 1;
}
static void rescan(MapSt *m) {
    // r stays NULL: pre_tick looks the records up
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
        p.r = rec_at(m->map, p.x, p.y);
        uint8_t t = p.r ? p.r[R_TYPE] : 0;
        St *s = p.s;
        if (managed(t) && s) { m->g[keep++] = p; if (s->type != t) st_get(m->map, p.x, p.y, t); }
        else if (s) s->listed = 0;
    }
    m->n = keep;
}

// ---- locked cells (2.7). A mod locks a cell for the next tick, the same delay as a signal; while
// locked, its arrow keeps the signal it had (tick() puts it back after the game's own tick), a mod
// arrow keeps the power it had, and edits by mods are refused. Players can still edit it.
static struct { int32_t x, y; uint32_t gen, i; } *lkt; static size_t lktcap; static uint32_t lkt_gen;   // the running map's lk by cell
static Lock *lkt_base;
static size_t lkt_slot(int32_t x, int32_t y) {
    size_t h = (size_t)mix64((uint64_t)(uint32_t)x << 32 | (uint32_t)y) & (lktcap - 1);
    while (lkt[h].gen == lkt_gen && (lkt[h].x != x || lkt[h].y != y)) h = (h + 1) & (lktcap - 1);
    return h;
}
static Lock *lock_at(int32_t x, int32_t y) {                  // only valid between lock_begin and the end of that map's tick
    if (!lktcap || !lkt_base) return NULL;
    size_t h = lkt_slot(x, y);
    return lkt[h].gen == lkt_gen ? &lkt_base[lkt[h].i] : NULL;
}
static void lock_begin(MapSt *m, uint32_t tk) {               // the locks asked for tick tk take effect
    m->nlk = 0; m->lk_sum = (H2){0}; lkt_base = NULL;
    if (!m->nlkn || m->lk_due != tk) { m->nlkn = 0; return; }
    Lock *l = m->lk; size_t c = m->caplk;
    m->lk = m->lk_next; m->caplk = m->caplkn; m->lk_next = l; m->caplkn = c;
    size_t n = m->nlkn; m->nlkn = 0;
    if (n * 2 > lktcap) {
        size_t cap = lktcap ? lktcap : 64; while (cap < n * 2) cap *= 2;
        void *p = calloc(cap, sizeof *lkt); if (!p) return;
        free(lkt); lkt = p; lktcap = cap; lkt_gen = 0;
    }
    if (++lkt_gen == 0) { memset(lkt, 0, lktcap * sizeof *lkt); lkt_gen = 1; }
    lkt_base = m->lk;
    for (size_t i = 0; i < n; i++) {
        Lock k = m->lk[i];
        size_t h = lkt_slot(k.x, k.y);
        if (lkt[h].gen == lkt_gen) continue;                  // two locks on one cell
        const uint8_t *r = rec_at(m->map, k.x, k.y);
        k.type = r ? r[R_TYPE] : 0; k.sig = r ? r[R_SIGNAL] : 0;
        const St *s = managed(k.type) ? st_find(m->map, k.x, k.y) : NULL;   // what a mod arrow is held at
        h2_add(&m->lk_sum, h2_of((uint64_t)(uint32_t)k.x << 32 | (uint32_t)k.y, 3, s && s->ptick + 1 == tk ? (uint64_t)(uint32_t)s->inputs : 0));
        lkt[h].x = k.x; lkt[h].y = k.y; lkt[h].gen = lkt_gen; lkt[h].i = (uint32_t)m->nlk;
        m->lk[m->nlk++] = k;
    }
}
static void lock_hold(MapSt *m) {                             // after the game's tick: signals back to what they were
    for (size_t i = 0; i < m->nlk; i++) {
        const Lock *k = &m->lk[i];
        const uint8_t *r = k->type ? rec_at(m->map, k->x, k->y) : NULL;
        if (r && r[R_TYPE] == k->type && r[R_SIGNAL] != k->sig) g_set_sig(m->map, k->x, k->y, k->sig);
    }
}

// Engine write points. set_arrow_type_and_data adds a managed arrow to its map's list directly;
// bulk operations make every map rescan on its next tick.
HIDDEN void note_set_type(void *map, int32_t x, int32_t y, uint32_t type) {
    if ((type & 0xff) >= AM_NTYPES) { static int warned; if (!warned++) logf_("warning: type byte %u placed at (%d,%d)\n", type & 0xff, x, y); }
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
    LOCK();
    MapSt *m = managed(type_at(map, x, y)) ? map_find(map) : NULL;
    St *s = m ? st_find(map, x, y) : NULL;
    if (s) push(m, s, m->tick + 1);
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
    if (s && !(m->nlk && lock_at(gx, gy))) { sum_for(&m->hit_due, &m->hit_sum, m->tick, gx, gy); s->hit_tick = m->tick; if (s->ptick == m->tick) { s->powered = 1; s->inputs++; } }
    UNLOCK();
    if (debug >= 2) logf_("projectile hits type %d at (%d,%d)\n", t, gx, gy);
}

NOTIFY_STUB(stub_set_type, note_set_type, orig_set_type)
NOTIFY_STUB(stub_proj,     note_proj,     orig_proj)
NOTIFY_STUB(stub_add_in,   note_add_in,   orig_add_in)
HIDDEN void note_restore(void *map);   // am_fast.h
NOTIFY_STUB(stub_snapshot, note_restore, orig_snapshot)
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

// The game's send rules in a form that is quick to test: for each type, the signal colour it sends
// with (0 = any) and, per orientation (rotation * 2 + flip), a bit for each target code it reaches.
// Made from the game's table by pre_tick, again whenever mods change a rule.
static struct { uint8_t colour; uint16_t to[8]; } send_tab[256];
static uint32_t send_tab_gen = (uint32_t)-1;
static void send_tab_update(void) {
    if (send_tab_gen == rules_gen) return;
    memset(send_tab, 0, sizeof send_tab);
    for (int t = 1; t < NRULES; t++) {
        const uint8_t *ru = rule(t);
        if (!ru[0]) continue;
        send_tab[t].colour = ru[1];
        for (int o = 0; o < 8; o++)
            for (int k = 0; k < ru[2 + o] && k < 4; k++) if (ru[10 + o * 4 + k] < 12) send_tab[t].to[o] |= (uint16_t)(1u << ru[10 + o * 4 + k]);
    }
    send_tab_gen = rules_gen;
}
// Does the arrow at r send this tick into the cell that target code reaches from it? Same test as
// update_tick: a lit cell with a send rule whose colour is "any" or equals the cell's signal colour.
static inline int feeds(const uint8_t *r, int code) {
    uint8_t s = r[R_SIGNAL], t = r[R_TYPE];
    if (!s || (send_tab[t].colour && send_tab[t].colour != s)) return 0;
    return send_tab[t].to[(r[R_ROT] & 3) * 2 + (r[R_FLIP] & 1)] >> code & 1;
}

// How many arrows are sending into (x,y) this tick. Only the 12 cells a send rule can reach from are
// checked.
static int inputs_rec(void *map, int32_t x, int32_t y, const uint8_t *own) {   // own: record of (x,y) or NULL
    // Cells at least two away from the chunk edge read all 12 neighbours from their own chunk.
    int lx = x & 15, ly = y & 15, found = 0;
    if (lx >= 2 && lx <= 13 && ly >= 2 && ly <= 13) {
        if (!own) own = rec_at(map, x, y);
        if (!own) return 0;                        // no chunk, so no neighbours either
        // Most cells have no lit neighbour: look at the 12 signal bytes before anything else.
        #define SIG(dx, dy) own[((dy) * 16 + (dx)) * 12 + R_SIGNAL]
        if (!(SIG(0,-1) | SIG(1,0) | SIG(0,1) | SIG(-1,0) | SIG(1,-1) | SIG(1,1) | SIG(-1,1) | SIG(-1,-1) |
              SIG(0,-2) | SIG(2,0) | SIG(0,2) | SIG(-2,0))) return 0;
        #undef SIG
        for (int code = 0; code < 12; code++)
            found += feeds(own - (CODE_OFF[code][1] * 16 + CODE_OFF[code][0]) * 12, code);
        return found;
    }
    for (int code = 0; code < 12; code++) {
        const uint8_t *r = rec_at(map, x - CODE_OFF[code][0], y - CODE_OFF[code][1]);
        if (r) found += feeds(r, code);
    }
    return found;
}

static int inputs_at(void *map, int32_t x, int32_t y) { return inputs_rec(map, x, y, NULL); }

static void set_glow(void *map, int32_t x, int32_t y, int colour, int on) {
    uint8_t *r = rec_at(map, x, y);
    uint8_t want = on ? (uint8_t)colour : 0;
    if (r && r[R_SIGNAL] != want) g_set_sig(map, x, y, want);
}

static void place(void *map, int32_t x, int32_t y, const Cell *c) {
    g_set_type(map, x, y, c->type, 0, 0x200000000ull, 0);
    // The new cell usually has these values already; each setter is a costly call even then.
    memo_reset();
    const uint8_t *r = rec_at(map, x, y);
    if (!r || (r[R_ROT] & 3) != c->rot) g_set_rot(map, x, y, c->rot, 0);
    if (!r || (r[R_FLIP] & 1) != c->flip) g_set_flip(map, x, y, c->flip, 0);
    if (!r || *(const uint16_t *)(r + R_EXTRA) != c->extra) g_set_extra(map, x, y, c->extra, 0);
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
// ... or locked: every edit that checks claims is refused on a locked cell
static int claimed_at(int32_t x, int32_t y) { if (lkt_base && lock_at(x, y)) return 1; Claim *c = claim_find(x, y); return c && c->owner != cl_owner; }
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
    if (!cur_map || type < 1 || type >= AM_MAXTYPES || !in_bounds(cur_map, x, y) || claimed_at(x, y)) return 0;
    claim(x, y);
    if (type >= AM_FIRST_MOD) { extra = (L_var(type) << 8) | (extra & 0xff); type = L_host(type); }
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
    return cur_map && present_at(x, y) && !lock_at(x, y) && q_push(Q_EXTRA, x, y, extra & 0xffff, 0, 0, 0);
}
HIDDEN int am_q_signal(int32_t x, int32_t y, int colour) {
    return cur_map && present_at(x, y) && !lock_at(x, y) && q_push(Q_SIGNAL, x, y, colour & 0xff, 0, 0, 0);
}
HIDDEN int am_q_send(int32_t x, int32_t y) { return cur_map && q_push(Q_SEND, x, y, 0, 0, 0, 0); }

HIDDEN int am_in_callback(void) { return cur_map != NULL; }
HIDDEN uint32_t am_tick(void) { return cur_tick; }
HIDDEN int am_get(int32_t x, int32_t y, AmCell *c) {
    memset(c, 0, sizeof *c);
    if (!cur_map) return 0;
    Cell k = read_cell(cur_map, x, y);
    if (!k.present) return 0;
    c->present = 1; c->rot = k.rot; c->flip = k.flip; c->signal = k.sig;
    if (is_host(k.type)) { c->type = k.type + (k.extra >> 8) * AM_NHOST; c->extra = k.extra & 0xff; }
    else { c->type = k.type; c->extra = k.extra; }
    return 1;
}
// Engine senders, plus sends already applied for next tick (a mod's send into a managed arrow).
HIDDEN int am_will_receive(int32_t x, int32_t y) {
    if (!cur_map) return 0;
    St *s = st_find(cur_map, x, y);
    if (s && s->push_tick == cur_tick + 1) return 1;
    return inputs_at(cur_map, x, y) > 0;
}
HIDDEN int am_in_bounds(int32_t x, int32_t y) { return cur_map ? in_bounds(cur_map, x, y) : 0; }
static void rp_blocked_read(int32_t x, int32_t y, int yes);
HIDDEN int am_blocked(int32_t x, int32_t y) { int b = cur_map ? g_blocked(cur_map, x, y) != 0 : 0; memo_reset(); if (rp_pass >= 0) rp_blocked_read(x, y, b); return b; }
HIDDEN int am_claimed(int32_t x, int32_t y) { return cur_map ? claimed_at(x, y) : 0; }
HIDDEN int am_locked(int32_t x, int32_t y) { return cur_map && lock_at(x, y) != NULL; }
static void rp_note_lock(int32_t x, int32_t y);
HIDDEN int am_lock(int32_t x, int32_t y) {
    MapSt *m = cur_ms;
    if (!m) return 0;
    if (m->lk_due != cur_tick + 1) { m->lk_due = cur_tick + 1; m->nlkn = 0; }
    if (m->nlkn == m->caplkn) {
        size_t n = m->caplkn ? m->caplkn * 2 : 32;
        Lock *p = realloc(m->lk_next, n * sizeof *p);
        if (!p) return 0;
        m->lk_next = p; m->caplkn = n;
    }
    m->lk_next[m->nlkn++] = (Lock){ x, y, 0, 0 };
    if (rp_pass >= 0) rp_note_lock(x, y);
    return 1;
}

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
static uint64_t now_ns(void);
static uint64_t prof_refresh, prof_inputs, prof_dispatch, prof_apply;   // phase breakdown (debug >= 3)

#include "am_fast.h"
static uint64_t prof_edits, edits_total;
static void apply_edits(void *map, uint32_t tick) {
    MapSt *fm = fast_on ? map_find(map) : NULL;
    uint64_t ap0 = debug >= 3 ? now_ns() : 0;
    if (debug >= 3) prof_edits += eqn;
    edits_total += eqn;
    for (size_t i = 0; i < eqn; i++) {
        Edit *e = &eq[i];
        memo_reset();
        if (fm && fast_edit(fm, e)) continue;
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
        case Q_EXTRA:          // a mod type keeps its variant (high byte); it sets the low byte
            if (is_host(t)) { uint8_t *r = rec_at(map, e->x, e->y); if (r) g_set_extra(map, e->x, e->y, (r[1] << 8) | (e->a & 0xff), 0); }
            else if (t) g_set_extra(map, e->x, e->y, e->a, 0);
            break;
        case Q_SIGNAL: if (t) g_set_sig(map, e->x, e->y, e->a); break;
        case Q_SEND:
            if (managed(t)) { St *s = st_find(map, e->x, e->y); MapSt *m = s ? map_find(map) : NULL; if (m) push(m, s, tick + 1); }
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
    if (debug >= 3) prof_apply += now_ns() - ap0;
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
static int gcb_type[MAX_GCB], ngcb_any;                   // on_tick hooks tied to a mod type (0 = none, counted in ngcb_any)
static uint32_t type_seen[AM_MAXTYPES], seen_stamp;       // last post_tick a type's arrow was reached in
static int any_late_type;           // some defined type has a late callback (set after loading)
#include "am_replay.h"

// Send rules for mod types 44..63 (the game's table stops at 43): target codes per orientation
// (rotation * 2 + flip). A powered arrow of such a type sends into its targets (arriving next tick).
static struct { uint8_t set, n, code[8][4]; } soft_rule[AM_MAXTYPES];

// Nothing to do for this arrow in the tick (late = 0) or late pass, whatever its cell holds. Only game
// types can be told apart by their type byte; hosts (44..63) need the variant from the cell.
static int idle_type(const St *s, int late) {
    if (is_host(s->type)) return 0;
    const TypeDef *d = &tdef[s->type];
    return late ? !has_cb(&d->late) : !d->glow && !has_cb(&d->tick) && !soft_rule[s->type].set;
}

// Before the engine runs tick N: work out which managed arrows receive a signal on tick N (from
// the state the engine is about to send from) and let firing detectors send.
static void pre_tick(void *map) {
    memo_reset();
    if (!rules_ready()) return;
    apply_rule_patches();
    send_tab_update();
    MapSt *m = map_get(map);
    if (m->rules_gen != rules_gen) { *((uint8_t *)map + MAP_REBUILD) = 1; m->rules_gen = rules_gen; }
    uint64_t pr0 = debug >= 3 ? now_ns() : 0;
    refresh(m);
    if (debug >= 3) prof_refresh += now_ns() - pr0;
    uint32_t tk = ++m->tick;
    if (fast_on) fast_begin(m);
    lock_begin(m, tk);
    uint64_t pi0 = debug >= 3 ? now_ns() : 0;
    if (rp_pre(m, tk)) return;
    for (size_t i = 0; i < m->n; i++) {
        Pos p = m->g[i];
        St *s = p.s;
        if (!s) continue;
        if (m->nlk && lock_at(p.x, p.y)) {                    // held: the power it had last tick
            if (s->ptick + 1 != tk) s->inputs = 0;
            s->powered = s->inputs > 0; s->ptick = tk;
            continue;
        }
        s->inputs = (fast_on ? fast_inputs(map, p.x, p.y, p.r) : inputs_rec(map, p.x, p.y, p.r)) + (s->push_tick == tk ? s->pushes : 0);
        if (s->inputs && (!fast_on || fast_may_block(p.x, p.y, p.r))) {
            int b = g_blocked(map, p.x, p.y) != 0;
            if (rp_pass >= 0) rp_note_blocked(0, p.x, p.y, b);
            if (b) s->inputs = 0;
        }
        s->powered = s->inputs > 0;
        s->ptick = tk;
        if (debug >= 2 && s->powered) logf_("t%u map %p powered type %d at (%d,%d)%s\n", tk, map, s->type, p.x, p.y, s->push_tick == tk ? " (sent)" : "");
    }
    rp_pre_done(m);
    if (debug >= 3) prof_inputs += now_ns() - pi0;
}

// watch = "back": may this arrow's late callback be skipped? Only if it is unlit and not locked, and the
// cell behind it was the same in the last two ticks. Mod memory is shared by all maps, so nothing is
// skipped on the first tick after another map was ticked (same_map).
static uint64_t watch_skips;
static int watch_quiet(MapSt *m, St *s, const Pos *p, const uint8_t *r, int L, int same_map) {
    static const int DX[4] = {0,1,0,-1}, DY[4] = {-1,0,1,0};
    if (m->nlk && lock_at(p->x, p->y)) { s->wcell = 0; return 0; }
    int rot = r[R_ROT] & 3; AmCell c;
    uint64_t f = 1ull << 63 | (uint64_t)L << 42 | (uint64_t)rot << 40;      // never 0
    if (am_get(p->x - DX[rot], p->y - DY[rot], &c))
        f |= 1ull << 62 | (uint64_t)c.type << 27 | (uint64_t)(c.rot & 3) << 25 | (uint64_t)(c.flip != 0) << 24 | (uint64_t)(c.signal & 255) << 16 | (uint64_t)(c.extra & 0xffff);
    int is_new = !same_map || s->wtick + 1 != m->tick || s->wcell != f, quiet = !is_new && !s->wnew && !r[R_SIGNAL];
    s->wcell = f; s->wtick = m->tick; s->wnew = (uint8_t)is_new;
    return quiet && rp_pass < 0;                               // a recording needs every call
}

// After the engine ran tick N: glow, soft sends and the tick callbacks (all reading the state as
// the engine left it), then apply their edits, then the late phase.
static void post_tick(void *map) {
    memo_reset();
    MapSt *m = map_find(map);
    if (!m || !rules_ready()) return;
    static uint32_t last_map; int same_map = last_map == m->id; last_map = m->id;
    if (m->nlk) lock_hold(m);
    if (!m->n && !ngcb && !nlcb) return;

    // 1. glow + soft sends + tick callbacks (edits are queued and claim cells)
    size_t ng = m->n;
    cur_tick = m->tick; cur_ms = m;
    int replayed = rp_post(m);
    if (replayed == 2) return;
    if (replayed) goto late;
    cur_map = map;
    claims_reset();
    seen_stamp++;
    uint64_t pd0 = debug >= 3 ? now_ns() : 0;
    for (size_t i = 0; i < ng; i++) {
        Pos p = m->g[i];
        St *s = p.s;
        if (!s || idle_type(s, 0)) continue;
        uint8_t *r = rec_at(map, p.x, p.y);
        if (!r || r[R_TYPE] != s->type || s->ptick != m->tick) continue;
        int L = rec_logical(r);
        type_seen[L] = seen_stamp;
        const TypeDef *d = &tdef[L];
        {
            if (d->kind != K_SCRIPT) continue;
            if (d->glow && r[R_SIGNAL] != (s->powered ? d->glow : 0)) { if (rp_pass >= 0) rp_note_glow(p.x, p.y, s->powered ? d->glow : 0); set_glow(map, p.x, p.y, d->glow, s->powered); r = rec_at(map, p.x, p.y); if (!r) continue; }
            int rot = r[R_ROT] & 3, flip = r[R_FLIP] & 1;
            if (s->powered && soft_rule[L].set) {
                const uint8_t *code = soft_rule[L].code[rot * 2 + flip];
                for (int k = 0; k < soft_rule[L].n; k++)
                    q_push(Q_SEND, p.x + CODE_OFF[code[k]][0], p.y + CODE_OFF[code[k]][1], 0, 0, 0, 0);
            }
            if (has_cb(&d->tick) && !(d->tick_powered && !s->powered)) {
                AmArrow a = { p.x, p.y, L, rot, flip, rec_extra(r), r[R_SIGNAL], s->powered, m->tick, s->hit_tick == m->tick, s->inputs };
                if (!d->replay) rp_impure = 1;
                rp_calls++;
                call_arrow(&d->tick, &a);
                // No memo_reset here: mod edits are queued (apply_edits, after this loop), so the
                // map structure is unchanged during the loop and the chunk cache stays valid.
                // (am_blocked and apply_edits still reset where structure can actually change.)
            }
        }
    }
    if (debug >= 3) prof_dispatch += now_ns() - pd0;
    for (int i = 0; i < ngcb; i++) {
        if (gcb_type[i] && type_seen[gcb_type[i]] != seen_stamp) continue;   // no arrow of its type on this map
        rp_impure = 1;
        call_global(&gcb[i], m->tick); memo_reset();
    }
    cur_map = NULL;

    // 2. apply the mods' edits
    rp_edits(map, 0);
    apply_edits(map, m->tick);
late:

    // 3. late phase: per-arrow late callbacks and on_late, reading the map after this tick's
    //    edits; their edits are applied right after. Arrows moved this tick are reached at their
    //    new cell once the list catches up (next tick), so late runs where the list says.
    int any_late = nlcb > 0 || any_late_type;
    if (any_late) {
        memo_reset();
        cur_map = map; cur_tick = m->tick; rp_late = 1;
        claims_reset();
        for (size_t i = 0; i < m->n; i++) {
            Pos p = m->g[i];
            St *s = p.s;
            if (!s || idle_type(s, 1)) continue;
            uint8_t *r = rec_at(map, p.x, p.y);
            if (!r || r[R_TYPE] != s->type) continue;
            int L = rec_logical(r);
            const TypeDef *d = &tdef[L];
            if (d->kind != K_SCRIPT || !has_cb(&d->late)) continue;
            if (d->watch && watch_quiet(m, s, &p, r, L, same_map)) { if (!d->replay) rp_impure = 1; watch_skips++; continue; }
            AmArrow a = { p.x, p.y, L, r[R_ROT] & 3, r[R_FLIP] & 1, rec_extra(r), r[R_SIGNAL],
                          s->ptick == m->tick ? s->powered : 0, m->tick, s->hit_tick == m->tick,
                          s->ptick == m->tick ? s->inputs : 0 };
            if (!d->replay) rp_impure = 1;
            rp_calls++;
            call_arrow(&d->late, &a);
            // see the tick loop above: queued edits mean the cache stays valid here too
        }
        for (int i = 0; i < nlcb; i++) { call_global(&lcb[i], m->tick); memo_reset(); }
        cur_map = NULL;
        rp_edits(map, 1);
        apply_edits(map, m->tick);
    }
    rp_tick_done(m);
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
#include "am_time.h"

static void *tick(int v, void *map, void *a2, void *a3, void *a4, void *a5, void *a6) {
    int timed = tm_depth && !tm_predicting;
    uint64_t t0 = debug || timed ? now_ns() : 0;
    LOCK();
    pre_tick(map);
    UNLOCK();
    uint64_t t1 = debug || timed ? now_ns() : 0;
    void *ret = orig_ut[v](map, a2, a3, a4, a5, a6);
    uint64_t t2 = debug || timed ? now_ns() : 0;
    LOCK();
    post_tick(map);
    lkt_base = NULL;
    UNLOCK();
    if (timed) { tm_mods += (t1 - t0) + (now_ns() - t2); tm_game += t2 - t1; }
    if (debug) {
        uint64_t t3 = now_ns();
        prof_ns += (t1 - t0) + (t3 - t2); prof_game += t2 - t1; prof_n++;
        if (!prof_t) prof_t = t3;
        if (prof_n == 2000 || t3 - prof_t > 5000000000ull) {
            logf_("mod cost: %.2f us per tick, game tick %.2f us (avg of %llu)\n", prof_ns / 1000.0 / prof_n,
                  prof_game / 1000.0 / prof_n, (unsigned long long)prof_n);
            // Note: at debug >= 2 the per-powered and per-edit logf_/dump_cell calls below run
            // inside these phases, so inputs and apply read far higher than at debug 0. The honest
            // end-to-end figure is the harness AM_BENCH wall-clock, which never logs.
            if (debug >= 3)
                logf_("  phases: refresh %.2f us, inputs %.2f us, dispatch %.2f us, apply %.2f us (%.1f edits/tick)\n",
                      prof_refresh / 1000.0 / prof_n, prof_inputs / 1000.0 / prof_n, prof_dispatch / 1000.0 / prof_n, prof_apply / 1000.0 / prof_n, (double)prof_edits / prof_n);
            prof_ns = prof_game = prof_n = 0; prof_t = t3;
            prof_refresh = prof_inputs = prof_dispatch = prof_apply = prof_edits = 0;
        }
    }
    return ret;
}
static void *hk_ut0(void *m, void *b, void *c, void *d, void *e, void *f) { return tick(0, m, b, c, d, e, f); }
static void *hk_ut1(void *m, void *b, void *c, void *d, void *e, void *f) { return tick(1, m, b, c, d, e, f); }
static void *hk_ut2(void *m, void *b, void *c, void *d, void *e, void *f) { return tick(2, m, b, c, d, e, f); }

// ------------------------------------------------------------- variant types (2.4)
// A cell's type is 6 bits, so mod arrows live on 20 host types (44..63) with the variant in the
// high byte of extra: 5120 logical types in one pool. What the player sees needs a picture per
// type, but the renderer, the toolbar and its icons only know a type byte. So:
//  - every defined variant type (variant >= 1) gets an alias byte 65..254: its atlas cell
//    (byte - 1) holds its picture, and the toolbar uses the byte as its slot. Byte 64 (cell 63,
//    free in the game's atlas) is the grey picture of a variant whose mod is not loaded.
//  - the atlas grows downwards (8 columns kept, 16 or 32 rows) when aliases need it; the shaders
//    and the three UI icon functions that assume 8 rows are patched to match (all or nothing).
//  - the 4 places that turn a cell into a sprite type byte jump to a cave that looks the byte up
//    in sprite_tab[type][extra >> 8].
//  - picking an alias byte (toolbar, number keys) is turned into the real host type + variant in
//    SelectedMap::set_single_arrow_with_payloads, so placing, undo, copy and paste only ever see
//    real cells.
#define B_UNKNOWN 64                         // grey: variant of a mod that is not loaded
#define B_FIRST_ALIAS 65
#define B_LAST_ALIAS 254
static uint16_t alias_L[256];                // alias byte -> logical ID (0 = none)
static uint8_t byte_of_L[AM_MAXTYPES];       // logical ID -> toolbar / sprite byte (0 = none)
static int atlas_rows = 8;                   // rows of 256 px cells in the arrow atlas
static int variants_drawn;                   // the caves are in: variants get their own picture
static int aliases_ok;                       // atlas growth patches are in (or not needed)
static uint8_t sprite_tab[256][256];         // [type byte][extra >> 8] -> sprite type byte

// The byte for a logical ID as shown in the toolbar / atlas (0 = it has none).
static int L_byte(int L) {
    if (L < 1 || L >= AM_MAXTYPES) return 0;
    if (L < AM_NTYPES) return L;
    return byte_of_L[L];
}
// The logical ID a toolbar / sprite byte stands for: -1 for the grey "unknown variant" byte.
static int byte_L(int b) {
    b &= 0xff;
    if (b < B_UNKNOWN) return b;
    if (b == B_UNKNOWN) return -1;
    return alias_L[b] ? alias_L[b] : -1;
}

// ---- caves: "mov $26,OUT; cmp $43,%al; ja GENERIC; mov %eax,OUT; cmp $29,%al; jne GENERIC ..."
// is replaced by a jump to code that, for al > 43, sets OUT from sprite_tab instead of 26.
typedef struct {
    uint32_t va; uint8_t n, b[24];   // overwritten bytes (whole instructions, >= 14)
    uint8_t npre, pre[8];            // instructions inside that range to run first (no flags)
    uint8_t out, src, packed;        // OUT register; record pointer (or packed record) register
    uint32_t generic, cont;          // the ja target; where the type-29 path continues
} Cave;
#ifdef _WIN32
static const Cave CAVES[] = {
    { 0x63cc38, 22, {0x41,0xb0,0x1a,0x3c,0x2b,0x0f,0x87,0x9f,0x00,0x00,0x00,0x41,0x89,0xc0,0x3c,0x1d,0x0f,0x85,0x94,0x00,0x00,0x00}, 0, {0}, 8, 1, 0, 0x63cce2, 0x63cc4e },  /* render_base */
    { 0x63cc84, 22, {0x41,0xb0,0x1a,0x3c,0x2b,0x0f,0x87,0x97,0x00,0x00,0x00,0x41,0x89,0xc0,0x3c,0x1d,0x0f,0x85,0x8c,0x00,0x00,0x00}, 0, {0}, 8, 2, 0, 0x63cd26, 0x63cc9a },  /* render_base */
    { 0x7c34b1, 16, {0x40,0xb5,0x1a,0x3c,0x2b,0x77,0x0e,0x89,0xc5,0x3c,0x1d,0x75,0x08,0x40,0xb5,0x1d}, 0, {0}, 5, 3, 1, 0x7c34c6, 0x7c34c1 },  /* push_signal_highlight_instance */
    { 0x7c39dc, 14, {0xb3,0x1a,0x3c,0x2b,0x77,0x1a,0x89,0xc3,0x3c,0x1d,0x75,0x14,0xb3,0x1d}, 0, {0}, 3, 1, 0, 0x7c39fc, 0x7c39ea },  /* encode_chunk_arrow_instance */
};
#else
static const Cave CAVES[] = {
    { 0x463c0c8, 22, {0x41,0xb2,0x1a,0x3c,0x2b,0x0f,0x87,0x95,0x00,0x00,0x00,0x41,0x89,0xc2,0x3c,0x1d,0x0f,0x85,0x8a,0x00,0x00,0x00}, 0, {0}, 10, 1, 0, 0x463c168, 0x463c0de },
    { 0x463c114, 22, {0x41,0xb2,0x1a,0x3c,0x2b,0x0f,0x87,0x8f,0x00,0x00,0x00,0x41,0x89,0xc2,0x3c,0x1d,0x0f,0x85,0x84,0x00,0x00,0x00}, 0, {0}, 10, 6, 0, 0x463c1ae, 0x463c12a },
    { 0x4761c99, 19, {0x41,0xb6,0x1a,0x3c,0x2b,0x48,0x89,0x54,0x24,0x10,0x77,0x0f,0x41,0x89,0xc6,0x3c,0x1d,0x75,0x08}, 5, {0x48,0x89,0x54,0x24,0x10}, 14, 2, 1, 0x4761cb4, 0x4761cac },
    { 0x47621ba, 14, {0xb3,0x1a,0x3c,0x2b,0x77,0x19,0x89,0xc3,0x3c,0x1d,0x75,0x13,0xb3,0x1d}, 0, {0}, 3, 7, 0, 0x47621d9, 0x47621c8 },
};
#endif
#define NCAVES (sizeof CAVES / sizeof *CAVES)

typedef struct { uint8_t *p; } Asm;
static void a_put(Asm *a, const void *b, size_t n) { memcpy(a->p, b, n); a->p += n; }
static void a_b(Asm *a, int v) { *a->p++ = (uint8_t)v; }
static void a_jabs(Asm *a, uintptr_t to) { a_b(a, 0xff); a_b(a, 0x25); memset(a->p, 0, 4); a->p += 4; memcpy(a->p, &to, 8); a->p += 8; }
static void a_mov_eax_to(Asm *a, int r) { if (r >= 8) a_b(a, 0x41); a_b(a, 0x89); a_b(a, 0xc0 | (r & 7)); }   // mov %eax,%rD
static size_t build_cave(uint8_t *at, const Cave *c) {
    Asm a = { at };
    uint8_t *mod_jmp;
    a_put(&a, c->pre, c->npre);
    a_b(&a, 0x3c); a_b(&a, 0x2b);                       // cmp $43,%al
    a_b(&a, 0x77); mod_jmp = a.p; a_b(&a, 0);           // ja MOD
    a_mov_eax_to(&a, c->out);                            // game type: as the original code
    a_b(&a, 0x3c); a_b(&a, 0x1d);                        // cmp $29,%al
    a_b(&a, 0x75); a_b(&a, 14);                          // jne GENERIC
    a_jabs(&a, base + c->cont);
    a_jabs(&a, base + c->generic);                       // GENERIC
    *mod_jmp = (uint8_t)(a.p - mod_jmp - 1);
    a_b(&a, 0x50); a_b(&a, 0x52);                        // MOD: push %rax; push %rdx
    a_b(&a, 0x0f); a_b(&a, 0xb6); a_b(&a, 0xc0);         // movzbl %al,%eax
    if (!c->packed) {                                    // movzbl 1(%src),%edx  (extra high byte)
        if (c->src >= 8) a_b(&a, 0x41);
        a_b(&a, 0x0f); a_b(&a, 0xb6); a_b(&a, 0x50 | (c->src & 7)); a_b(&a, 1);
    } else {                                             // mov %srcd,%edx; shr $8,%edx; movzbl %dl,%edx
        if (c->src >= 8) a_b(&a, 0x44);
        a_b(&a, 0x89); a_b(&a, 0xc0 | ((c->src & 7) << 3) | 2);
        a_b(&a, 0xc1); a_b(&a, 0xea); a_b(&a, 8);
        a_b(&a, 0x0f); a_b(&a, 0xb6); a_b(&a, 0xd2);
    }
    a_b(&a, 0xc1); a_b(&a, 0xe0); a_b(&a, 8);            // shl $8,%eax
    a_b(&a, 0x09); a_b(&a, 0xd0);                        // or %edx,%eax
    uintptr_t tab = (uintptr_t)sprite_tab;
    a_b(&a, 0x48); a_b(&a, 0xba); memcpy(a.p, &tab, 8); a.p += 8;   // movabs $sprite_tab,%rdx
    a_b(&a, 0x0f); a_b(&a, 0xb6); a_b(&a, 0x04); a_b(&a, 0x02);     // movzbl (%rdx,%rax),%eax
    a_mov_eax_to(&a, c->out);
    a_b(&a, 0x5a); a_b(&a, 0x58);                        // pop %rdx; pop %rax
    a_jabs(&a, base + c->generic);
    return (size_t)(a.p - at);
}
static int caves_match(void) {
    for (size_t i = 0; i < NCAVES; i++) {
        if (CAVES[i].n < 14 || memcmp((void *)(base + CAVES[i].va), CAVES[i].b, CAVES[i].n)) return 0;
        if ((CAVES[i].src & 7) == 4) return 0;          // would need a SIB byte
    }
    return 1;
}

// ---- atlas growth: UI icon code (cell height = height / 8 -> = width / 8; type limit 64 -> rows*8)
typedef struct { uint32_t va; uint8_t n, b[4], to[4]; } UiPatch;   // to[n-1] = 0 means "the limit"
#ifdef _WIN32
static const UiPatch UIP[] = {
    { 0x7131aa, 3, {0xc1,0xe9,0x03}, {0x89,0xf9,0x90} },              /* cached_atlas_glow: ecx = edi */
    { 0x7131b6, 4, {0x40,0x80,0xfe,0x3f}, {0x40,0x80,0xfe,0x00} },
    { 0x715424, 3, {0xc1,0xeb,0x03}, {0x89,0xc3,0x90} },              /* cached_atlas_icon_with_tone */
    { 0x71543b, 4, {0x40,0x80,0xfe,0x3f}, {0x40,0x80,0xfe,0x00} },
    { 0x7162d9, 4, {0x41,0xc1,0xee,0x03}, {0x45,0x89,0xe6,0x90} },    /* cached_atlas_desaturated_icon */
    { 0x7162f0, 4, {0x40,0x80,0xfe,0x3f}, {0x40,0x80,0xfe,0x00} },
};
#else
static const UiPatch UIP[] = {
    { 0x46dfdb3, 3, {0xc1,0xed,0x03}, {0x44,0x89,0xfd} },             /* cached_atlas_icon_with_tone */
    { 0x46dfdca, 3, {0x80,0xfb,0x3f}, {0x80,0xfb,0x00} },
    { 0x46ddc37, 4, {0x41,0xc1,0xef,0x03}, {0x41,0x89,0xdf,0x90} },   /* cached_atlas_glow */
    { 0x46ddc47, 4, {0x41,0x80,0xfc,0x3f}, {0x41,0x80,0xfc,0x00} },
    { 0x46e0b3e, 3, {0xc1,0xe9,0x03}, {0x89,0xd1,0x90} },             /* cached_atlas_desaturated_icon */
    { 0x46e0b54, 4, {0x40,0x80,0xfd,0x3f}, {0x40,0x80,0xfd,0x00} },
};
#endif
// ---- atlas growth: shader source (WGSL in the binary; same length, padded with spaces)
typedef struct { uint32_t va; const char *old; int kind; } ShPatch;
#ifdef _WIN32
static const ShPatch SHP[] = {
    { 0x2642395, "const SPRITE_SIZE: f32 = 1.0 / SPRITE_GRID;", 0 },   /* GameRender Chunk Arrow */
    { 0x264a9aa, "let sprite = f32(arrow_type - 1u);\r\n    out.texcoord = (vec2<f32>(sprite % 8.0, floor(sprite / 8.0)) + input.corner) / 8.0;", 1 },
    { 0x265a068, "let atlas_uv = vec2<f32>(sprite_x, sprite_y) * sprite_size + uv_local_safe * sprite_size;", 2 },   /* menu background */
};
#else
static const ShPatch SHP[] = {
    { 0x13e29ac, "const SPRITE_SIZE: f32 = 1.0 / SPRITE_GRID;", 0 },
    { 0x13eabac, "let sprite = f32(arrow_type - 1u);\n    out.texcoord = (vec2<f32>(sprite % 8.0, floor(sprite / 8.0)) + input.corner) / 8.0;", 1 },
    { 0x13f870e, "let atlas_uv = vec2<f32>(sprite_x, sprite_y) * sprite_size + uv_local_safe * sprite_size;", 2 },
};
#endif
static int shader_text(const ShPatch *p, int rows, char *out, size_t n) {
    const char *y = rows == 16 ? ".0625" : ".03125", *f = rows == 16 ? ".5" : ".25", *r = rows == 16 ? "16." : "32.";
    size_t len = strlen(p->old);
    int w;
    if (p->kind == 0) w = snprintf(out, n, "const SPRITE_SIZE=vec2<f32>(.125,%s);", y);
    else if (p->kind == 1) w = snprintf(out, n, "let sprite=f32(arrow_type-1u);out.texcoord=(vec2<f32>(sprite%%8.,floor(sprite/8.))+input.corner)/vec2<f32>(8.,%s);", r);
    else w = snprintf(out, n, "let atlas_uv=(vec2<f32>(sprite_x,sprite_y)+uv_local_safe)*sprite_size*vec2<f32>(1.,%s);", f);
    if (w < 0 || (size_t)w > len || len >= n) return 0;
    memset(out + w, ' ', len - (size_t)w); out[len] = 0;
    return 1;
}
// Grow the atlas to rows (16 or 32): check every site first, then patch all of them.
static int grow_atlas(int rows) {
    char txt[256];
    for (size_t i = 0; i < sizeof UIP / sizeof *UIP; i++) if (memcmp((void *)(base + UIP[i].va), UIP[i].b, UIP[i].n)) return 0;
    for (size_t i = 0; i < sizeof SHP / sizeof *SHP; i++)
        if (memcmp((void *)(base + SHP[i].va), SHP[i].old, strlen(SHP[i].old)) || !shader_text(&SHP[i], rows, txt, sizeof txt)) return 0;
    int ok = 1;
    for (size_t i = 0; i < sizeof UIP / sizeof *UIP; i++) {
        uint8_t to[4]; memcpy(to, UIP[i].to, 4);
        if (UIP[i].b[UIP[i].n - 1] == 0x3f) to[UIP[i].n - 1] = (uint8_t)(rows * 8 - 1);   // highest cell index
        ok &= write_code((void *)(base + UIP[i].va), to, UIP[i].n);
    }
    for (size_t i = 0; i < sizeof SHP / sizeof *SHP; i++) {
        shader_text(&SHP[i], rows, txt, sizeof txt);
        ok &= write_code((void *)(base + SHP[i].va), txt, strlen(SHP[i].old));
    }
    return ok;
}

// Fill sprite_tab: game types draw as before (cave not reached), unknown bytes as type 26 (the
// game's own fallback), a host cell by its variant's byte.
static void build_sprite_tab(void) {
    for (int t = AM_FIRST_MOD; t < 256; t++) memset(sprite_tab[t], 26, 256);
    for (int h = AM_FIRST_MOD; h < AM_NTYPES; h++) {
        sprite_tab[h][0] = (uint8_t)h;
        for (int v = 1; v < AM_NVAR; v++) {
            int L = h + v * AM_NHOST, b = byte_of_L[L];
            sprite_tab[h][v] = (uint8_t)(b ? b : B_UNKNOWN);
        }
    }
    memset(sprite_tab[B_UNKNOWN], B_UNKNOWN, 256);
    for (int b = B_FIRST_ALIAS; b <= B_LAST_ALIAS; b++) if (alias_L[b]) memset(sprite_tab[b], b, 256);   // a picked alias (paste preview)
}

// Alias bytes for defined variant types, in ID order, as far as the atlas can grow.
static int nvariant_defined, nvariant_unaliased;
static void assign_aliases(int allowed) {
    int b = B_FIRST_ALIAS;
    for (int L = AM_FIRST_MOD + AM_NHOST; L < AM_MAXTYPES; L++) {
        if (tdef[L].kind != K_SCRIPT) continue;
        nvariant_defined++;
        if (!allowed || b > B_LAST_ALIAS) { nvariant_unaliased++; continue; }
        alias_L[b] = (uint16_t)L; byte_of_L[L] = (uint8_t)b; b++;
    }
}

// ---- picking: an alias byte becomes the real host type with its variant in extra.
// packed cell: bits 0..15 extra, 16..23 type, 24..31 rotation, 32.. the rest.
typedef void *(*single_fn)(void *, uint64_t, void *, void *, void *, void *);
static single_fn orig_single;
HIDDEN uint64_t am_unalias_packed(uint64_t packed) {
    int b = (int)((packed >> 16) & 0xff), L = b > B_UNKNOWN ? byte_L(b) : 0;
    if (L < AM_NTYPES) return packed;
    uint64_t extra = ((uint64_t)L_var(L) << 8) | (packed & 0xff);
    return (packed & ~(uint64_t)0xffffff) | ((uint64_t)L_host(L) << 16) | extra;
}
static void *hk_single(void *sel, uint64_t packed, void *a, void *b, void *c, void *d) {
    uint64_t np = am_unalias_packed(packed);
    if (np != packed && debug >= 2) logf_("pick: byte %u -> type %u extra %#x\n", (unsigned)((packed >> 16) & 0xff), (unsigned)((np >> 16) & 0xff), (unsigned)(np & 0xffff));
    return orig_single(sel, np, a, b, c, d);
}

// ---- toolbar pages: page 0 the normal toolbar, pages 1..npages the mod types
typedef void (*layout_fn)(void *);
HIDDEN int am_no_layout;           // harness: a fake toolbar, don't ask it to redraw
static layout_fn orig_layout;
// refresh_layout lays the group list out by the map's saved toolbar configuration when there is
// one (+0x230 != -1 or +0x210 != 0: "Configure toolbar"). That configuration is for page 1: laid
// over a mod page it gives empty rows and rows past F9. So on a mod page it runs as if there
// were none (the default layout: the groups in order), and the configuration is put back after.
#define UI_CFG_A 0x230
#define UI_CFG_B 0x210
static void hk_layout(void *ui) {
    if (page == 0 || ui != ui_toolbar) { orig_layout(ui); return; }
    uint64_t *a = (uint64_t *)((uint8_t *)ui + UI_CFG_A), *b = (uint64_t *)((uint8_t *)ui + UI_CFG_B);
    uint64_t sa = *a, sb = *b;
    *a = (uint64_t)-1; *b = 0;
    orig_layout(ui);
    *a = sa; *b = sb;
    if (debug >= 2) {
        VecVecU8 *d = (VecVecU8 *)((uint8_t *)ui + 0x1d0);
        logf_("layout page %d: %zu rows, selected %llu:", page + 1, d->len, (unsigned long long)*(uint64_t *)((uint8_t *)ui + 0x250));
        for (size_t i = 0; i < d->len && i < 20; i++) { logf_(" ["); for (size_t j = 0; j < d->ptr[i].len; j++) logf_("%s%u", j ? "," : "", d->ptr[i].ptr[j]); logf_("]"); }
        logf_("\n");
    }
}
static void page_groups(int p, VecVecU8 *v) {
    *v = (VecVecU8){ 0, NULL, 0 };
    for (int g = 0; g < nmgroups; g++) if (mgroups[g].page == p) add_row(v, mgroups[g].r.t, mgroups[g].r.n);
}
// Show page p (wrapping round): swap the toolbar's whole group list and let it redraw.
HIDDEN int am_page_set(int p) {
    if (npages < 1) return 0;
    p = ((p % (npages + 1)) + npages + 1) % (npages + 1);
    if (p == page) return 1;
    void *ui = ui_toolbar;
    if (ui && ((VecVecU8 *)((uint8_t *)ui + UI_GROUPS))->ptr != ui_list) {
        static int warned; if (!warned++) logf_("toolbar pages: the toolbar's list changed behind arrowmods; not flipping\n");
        return 0;
    }
    if (ui) {
        VecVecU8 *g = (VecVecU8 *)((uint8_t *)ui + UI_GROUPS);
        if (page == 0) { ui_saved = *g; ui_saved_ok = 1; } else free_groups(g);
        if (p == 0) { *g = ui_saved; ui_saved_ok = 0; } else page_groups(p, g);
        ui_list = g->ptr;
        page = p;                                   // before the layout: hk_layout looks at it
        if (!am_no_layout && orig_layout) hk_layout(ui);
    }
    page = p;
    if (debug) logf_("toolbar page %d of %d%s\n", p + 1, npages + 1, ui ? "" : " (toolbar not seen yet)");
    return 1;
}
// Shift: the first page of the next (dir > 0) or previous mod, page 0 counting as one stop.
HIDDEN int am_page_next_mod(int dir) {
    if (npages < 1) return 0;
    int stops[PAGE_GROUPS * 64 + 1], n = 0;
    stops[n++] = 0;
    for (int g = 0; g < nmgroups && n < (int)(sizeof stops / sizeof *stops); g++)
        if (mgroups[g].mod_first && mgroups[g].page != stops[n - 1]) stops[n++] = mgroups[g].page;
    int cur = 0;
    for (int i = 0; i < n; i++) if (stops[i] <= page) cur = i;
    if (dir > 0) return am_page_set(stops[(cur + 1) % n]);
    // back: to the start of this mod if inside it, else the previous mod
    if (stops[cur] < page) return am_page_set(stops[cur]);
    return am_page_set(stops[(cur + n - 1) % n]);
}
// Keys (Windows build only, while the game window has focus): ] next page, [ previous page,
// Shift+] / Shift+[ next / previous mod.
static void poll_page_keys(void) {
#ifdef _WIN32
    static int was_next, was_prev;
    if (npages < 1) return;
    HWND fg = GetForegroundWindow(); DWORD pid = 0;
    if (!fg) return;
    GetWindowThreadProcessId(fg, &pid);
    if (pid != GetCurrentProcessId()) { was_next = was_prev = 1; return; }
    int next = (GetAsyncKeyState(VK_OEM_6) & 0x8000) != 0, prev = (GetAsyncKeyState(VK_OEM_4) & 0x8000) != 0;
    int shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    if (next && !was_next) { if (shift) am_page_next_mod(1); else am_page_set(page + 1); }
    if (prev && !was_prev) { if (shift) am_page_next_mod(-1); else am_page_set(page - 1); }
    was_next = next; was_prev = prev;
#endif
}

// ------------------------------------------------------------------ sprites
// The arrow atlas (atlas.png, 2048x2048, 8x8 cells of 256x256, cell = type - 1) is decoded by
// process_texture_bytes into premultiplied RGBA; mod sprites are painted into the result. With
// alias bytes (variant types) the image grows to 16 or 32 rows of cells (see grow_atlas).
#define CELL 256
typedef struct { int type; uint8_t *px; } Sprite;     // by logical ID; CELL*CELL premultiplied RGBA
static Sprite *sprites; static int nsprites, sprites_cap;
typedef struct { size_t cap; uint8_t *ptr; size_t len; uint32_t w, h; } ImageBuf;
static const uint8_t *sprite_of(int L) {
    for (int i = 0; i < nsprites; i++) if (sprites[i].type == L) return sprites[i].px;
    return NULL;
}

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
    if (atlas_rows > 8) {                       // grow downwards; the new rows start empty
        size_t n = (size_t)2048 * atlas_rows * CELL * 4;
        uint8_t *g = game_alloc(n);
        if (!g) { logf_("%.*s: out of memory growing the atlas\n", (int)nl, name); return; }
        memcpy(g, im->ptr, (size_t)2048 * 2048 * 4);
        memset(g + (size_t)2048 * 2048 * 4, 0, n - (size_t)2048 * 2048 * 4);
        game_free(im->ptr);
        im->ptr = g; im->cap = im->len = n; im->h = (uint32_t)(atlas_rows * CELL);
    }
    // Cells of mod bytes: hosts 44..63 (variant 0), 64 (variant of a mod not loaded) and the
    // aliases. A type without a sprite gets a grey copy of the normal arrow (cell 0).
    int nph = 0, npaint = 0;
    for (int i = 0; i < nsprites; i++) {        // replaced pictures of game types 1..43
        int idx = sprites[i].type - 1, x0 = (idx % 8) * CELL, y0 = (idx / 8) * CELL;
        if (sprites[i].type >= AM_FIRST_MOD) continue;
        for (int y = 0; y < CELL; y++) memcpy(im->ptr + ((size_t)(y0 + y) * 2048 + x0) * 4, sprites[i].px + (size_t)y * CELL * 4, CELL * 4);
        npaint++;
    }
    for (int b = AM_FIRST_MOD; b < 256 && b <= atlas_rows * 8; b++) {
        int L = byte_L(b);
        if (b > B_UNKNOWN && L < 0) continue;
        const uint8_t *px = L > 0 ? sprite_of(L) : NULL;
        int idx = b - 1, x0 = (idx % 8) * CELL, y0 = (idx / 8) * CELL;
        if (px) {
            for (int y = 0; y < CELL; y++) memcpy(im->ptr + ((size_t)(y0 + y) * 2048 + x0) * 4, px + (size_t)y * CELL * 4, CELL * 4);
            npaint++;
            continue;
        }
        for (int y = 0; y < CELL; y++)
            for (int x = 0; x < CELL; x++) {
                const uint8_t *s = im->ptr + ((size_t)y * 2048 + x) * 4;
                uint8_t *d = im->ptr + ((size_t)(y0 + y) * 2048 + x0 + x) * 4;
                uint8_t g = (uint8_t)((s[0] + s[1] + s[2]) / 3 * 3 / 5 + s[3] / 5);   // premultiplied grey
                d[0] = d[1] = d[2] = g < s[3] ? g : s[3]; d[3] = s[3];
            }
        nph++;
    }
    logf_("painted %d mod sprite(s) and %d placeholder(s) into %.*s (%ux%u)\n", npaint, nph, (int)nl, name, im->w, im->h);
}

static int loading;      // mods may only register while loading

// ------------------------------------------------------------- the colour palette (2.5)
// A signal colour is 4 bits in the game's draw data: 0 is off and the game uses 1..6, capping
// everything above at 6. arrowmods raises the cap to 15 and rewrites the five colour tables in the
// shaders in place, which adds 7..15. The numbers are fixed, so a colour never depends on which
// mods are installed.
#define COL_FIRST 7
#define COL_EXTRA 9
static const uint32_t extra_rgb[COL_EXTRA] = {
    0xffffff, 0x00e5ff, 0xff80b0, 0xa0ff00, 0x800000, 0x1a22b0, 0x8a2be2, 0x8b4513, 0x808080 };
static const char *const col_name[COL_FIRST + COL_EXTRA] = {
    NULL, "red", "blue", "yellow", "green", "orange", "magenta",
    "white", "cyan", "pink", "lime", "maroon", "navy", "purple", "brown", "grey" };
static int colours_ok;

static int same_word(const char *a, const char *b) {          // ignoring case
    for (; *a && *b; a++, b++) if ((*a | 32) != *b) return 0;
    return !*a && !*b;
}
HIDDEN int am_colour(const char *name, char *err, size_t errn) {
    if (name && same_word(name, "gray")) name = "grey";
    if (name && same_word(name, "teal")) name = "cyan";
    for (int i = 1; name && i < COL_FIRST + COL_EXTRA; i++) if (same_word(name, col_name[i])) return i;
    if (err) snprintf(err, errn, "not a colour name (red, orange, yellow, lime, green, maroon, cyan, blue, navy, purple, magenta, pink, white, grey, brown)");
    return 0;
}

// The cap in instance_encoder::encode_chunk_arrow_instance (two paths).
typedef struct { uint32_t va; uint8_t n, from[6], to[6]; } ColCap;
// The WGSL colour functions, each replaced in place (kind: which table and result).
typedef struct { uint32_t va, len; const char *head; int kind; } ColShader;
#ifdef _WIN32
static const ColCap COL_CAP[] = {
    { 0x7c3afb, 4, {0x41,0x83,0xf8,0x06},      {0x41,0x83,0xf8,0x0f} },
    { 0x7c3aff, 5, {0xb8,0x06,0x00,0x00,0x00}, {0xb8,0x0f,0x00,0x00,0x00} },
    { 0x7c3b22, 2, {0x3c,0x06},                {0x3c,0x0f} },
    { 0x7c3b26, 2, {0xb0,0x06},                {0xb0,0x0f} },
};
static const ColShader COL_SH[] = {
    { 0x2644614, 498, "fn signal_color_dark(", 0 },
    { 0x264480a, 499, "fn signal_color_light(", 1 },
    { 0x2646da3, 494, "fn signal_color(", 2 },
    { 0x2646f95, 494, "fn bright_color(", 3 },
    { 0x264aeb3, 615, "fn fs_signal(", 4 },
};
#define COL_CLAMP 0x2647202
#else
static const ColCap COL_CAP[] = {
    { 0x47622e2, 3, {0x83,0xf9,0x06},          {0x83,0xf9,0x0f} },
    { 0x47622e5, 5, {0xb8,0x06,0x00,0x00,0x00}, {0xb8,0x0f,0x00,0x00,0x00} },
    { 0x4762311, 2, {0x3c,0x06},                {0x3c,0x0f} },
    { 0x4762315, 2, {0xb0,0x06},                {0xb0,0x0f} },
};
static const ColShader COL_SH[] = {
    { 0x13e4b28, 488, "fn signal_color_dark(", 0 },
    { 0x13e4d12, 489, "fn signal_color_light(", 1 },
    { 0x13e719b, 484, "fn signal_color(", 2 },
    { 0x13e7381, 484, "fn bright_color(", 3 },
    { 0x13eb097, 602, "fn fs_signal(", 4 },
};
#define COL_CLAMP 0x13e75e0
#endif
#define NCOL_CAP (sizeof COL_CAP / sizeof *COL_CAP)
#define NCOL_SH (sizeof COL_SH / sizeof *COL_SH)

// The replacement for one colour function, padded with spaces to the original's length. Entries 0..6
// are the game's own colours, 7..15 ours. bright_color stores a third of each value.
static int colour_text(const ColShader *p, char *out, size_t n) {
    static const uint32_t game[4][7] = {
        { 0xffffff, 0xff0000, 0x4d80ff, 0xffff00, 0x00cc00, 0xff9900, 0xff33ff },   // tile, dark theme
        { 0x000000, 0xff0000, 0x4d80ff, 0xffff00, 0x00cc00, 0xff9900, 0xff33ff },   // tile, light theme
        { 0x000000, 0xff0000, 0x4d80ff, 0xffff00, 0x00cc00, 0xffb333, 0xff33ff },   // glow and projectiles
        { 0x000000, 0xff3c3c, 0x2b3cff, 0xffff1a, 0x2bff2b, 0xd4661a, 0xff44ff },   // bright glow / 3
    };
    const uint32_t *base_col = game[p->kind == 4 ? 2 : p->kind];
    char tab[200]; size_t t = 0;
    for (int i = 0; i < 16; i++) {
        uint32_t v = i < COL_FIRST ? base_col[i] : extra_rgb[i - COL_FIRST];
        if (p->kind == 3 && i >= COL_FIRST) {          // bright: colour * 2.5 + 0.5, stored / 3
            uint32_t b = 0;
            for (int s = 16; s >= 0; s -= 8) b |= (((v >> s & 255) * 5 + 255) / 6) << s;
            v = b;
        }
        t += (size_t)snprintf(tab + t, sizeof tab - t, "%s0x%06xu", i ? "," : "", v);
    }
    #define SPLIT "let t=vec3<u32>(v>>16u,v>>8u,v)&vec3<u32>(255u);"
    int w;
    if (p->kind == 4)
        w = snprintf(out, n, "fn fs_signal(input:VertexOut)->@location(0) vec4<f32>{var c=array<u32,16>(%s);let v=c[min(input.signal,15u)];" SPLIT
                     "let a=select(input.opacity*input.bloom_fade,0.,input.signal==0u);return vec4<f32>(vec3<f32>(t)/255.*a,a);\n}", tab);
    else
        w = snprintf(out, n, "%si:u32)->vec4<f32>{var c=array<u32,16>(%s);let v=c[min(i,15u)];" SPLIT "return vec4<f32>(%s,%s);\n}",
                     p->head, tab, p->kind == 3 ? "vec3<f32>(t)*(3./255.)" : "vec3<f32>(t)/255.",
                     p->kind >= 2 ? "select(1.,0.,i==0u)" : "1.");
    #undef SPLIT
    if (w < 0 || (size_t)w > p->len || p->len >= n) return 0;
    memset(out + w, ' ', p->len - (size_t)w); out[p->len] = 0;
    return 1;
}
// Check every site first, then patch all of them.
static int patch_colours(void) {
    char txt[640];
    const char *clamp = (const char *)(base + COL_CLAMP);
    if (memcmp(clamp, "0.0, 6.0", 8)) return 0;
    for (size_t i = 0; i < NCOL_CAP; i++) if (memcmp((void *)(base + COL_CAP[i].va), COL_CAP[i].from, COL_CAP[i].n)) return 0;
    for (size_t i = 0; i < NCOL_SH; i++) {
        const char *at = (const char *)(base + COL_SH[i].va);
        if (memcmp(at, COL_SH[i].head, strlen(COL_SH[i].head)) || at[COL_SH[i].len - 1] != '}' || !colour_text(&COL_SH[i], txt, sizeof txt)) return 0;
    }
    int ok = write_code((void *)(base + COL_CLAMP), "0.0,15.0", 8);
    for (size_t i = 0; i < NCOL_CAP; i++) ok &= write_code((void *)(base + COL_CAP[i].va), COL_CAP[i].to, COL_CAP[i].n);
    for (size_t i = 0; i < NCOL_SH; i++) {
        colour_text(&COL_SH[i], txt, sizeof txt);
        ok &= write_code((void *)(base + COL_SH[i].va), txt, COL_SH[i].len);
    }
    return ok;
}

// ------------------------------------------------------------- lamp colours 7..15 (2.5)
// The lamp's centre dot is tinted by the sprite shader, which caps the colour at 6, and the lamp
// menu (lamp_signal_menu) has one button per colour 1..6 in two rows of three. Three more rows are
// added where the second row is pushed onto the column, built with the game's own button, row and
// column functions, and the menu (fixed size, set in three places) is made tall enough for them.
// Walls share the menu code but not the size or these rows.
typedef void (*swatch_fn)(void *button, uint32_t selected, uint32_t colour);    // view::{closure#2}
typedef void (*row3_fn)(void *row, void *elements);                             // Row::with_children::<3>
typedef void (*push_fn)(void *out, void *column, void *element);                // Column::push
#ifdef _WIN32
#define LAMP_SWATCH 0x4b73f0
#define LAMP_ROW3   0x388390
#define LAMP_PUSH   0x38e1a0
#define LAMP_SITE   0x548008          // the push of the second lamp row
#define LAMP_VT     0x150ddd8         // Element vtable of a button
#define LAMP_DOT    0x2644ca4
static const uint32_t LAMP_SIZE[] = { 0x547385, 0x54cf79, 0x79448b };
static const uint8_t LAMP_SWATCH_B[] = { 0x55,0x41,0x57,0x41,0x56,0x56,0x57,0x53,0x48,0x81,0xec,0x38,0x01 };
static const uint8_t LAMP_ROW3_B[]   = { 0x55,0x56,0x48,0x81,0xec,0x48,0x01,0x00,0x00 };
static const uint8_t LAMP_SELECTED[] = { 0x41,0x89,0xd9 };          // mov r9d, ebx (the lamp's colour)
#else
#define LAMP_SWATCH 0x4522540
#define LAMP_ROW3   0x4403d70
#define LAMP_PUSH   0x44086a0
#define LAMP_SITE   0x45882cb
#define LAMP_VT     0x540c898
#define LAMP_DOT    0x13e5190
static const uint32_t LAMP_SIZE[] = { 0x458776c, 0x458b8c4, 0x472fba6 };
static const uint8_t LAMP_SWATCH_B[] = { 0x55,0x41,0x57,0x41,0x56,0x41,0x54,0x53,0x48,0x81,0xec,0x00,0x01 };
static const uint8_t LAMP_ROW3_B[]   = { 0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53 };
static const uint8_t LAMP_SELECTED[] = { 0x89,0xe9 };               // mov ecx, ebp
#endif
#define LAMP_ROWS 3
#define LAMP_HEIGHT (216.0f + LAMP_ROWS * (56 + 14))      // button height + column spacing
#define BUTTON_SIZE 0x60
#define ROW_SIZE    0x40
#define COLUMN_SIZE 0x48
static int lamp_swatches;             // buttons added by the last build of the menu (for the harness)

static void swatch_colour(uint8_t *button, uint32_t colour, int selected) {
    uint32_t rgb = extra_rgb[colour - COL_FIRST];
    float *style;                       // the button's style: fill, border colour (RGBA), selected
    button[0x11] = (uint8_t)colour;     // the colour in its message
    memcpy(&style, button + 0x38, sizeof style);
    for (int i = 0; i < 3; i++) {
        float c = (float)(rgb >> (16 - 8 * i) & 255) / 255.0f;
        style[i] = c * 0.92f + 0.08f; style[4 + i] = c;
    }
    ((uint8_t *)style)[0x20] = (uint8_t)selected;
}
static void lamp_push(void *out, void *column, void *row, uint32_t selected) {
    swatch_fn swatch = (swatch_fn)(base + LAMP_SWATCH);
    row3_fn row3 = (row3_fn)(base + LAMP_ROW3);
    push_fn push = (push_fn)(base + LAMP_PUSH);
    _Alignas(16) uint8_t col[COLUMN_SIZE + 8], next[COLUMN_SIZE + 8];
    uint8_t style[6];                   // spacing and alignment of the game's own row
    memcpy(style, (uint8_t *)row + 0x38, sizeof style);
    push(col, column, row);
    lamp_swatches = 0;
    for (int r = 0; r < LAMP_ROWS; r++) {
        struct { void *data; const void *vtable; } el[3];
        for (int k = 0; k < 3; k++) {
            uint32_t colour = (uint32_t)(COL_FIRST + r * 3 + k);
            _Alignas(16) uint8_t button[BUTTON_SIZE + 8];
            swatch(button, selected, 1);
            swatch_colour(button, colour, (selected & 0xff) == colour);
            void *boxed = game_alloc(BUTTON_SIZE);
            if (!boxed) { memcpy(out, col, COLUMN_SIZE); return; }
            memcpy(boxed, button, BUTTON_SIZE);
            el[k].data = boxed; el[k].vtable = (const void *)(base + LAMP_VT);
        }
        _Alignas(16) uint8_t made[ROW_SIZE + 8];
        row3(made, el);
        memcpy(made + 0x38, style, sizeof style);
        push(next, col, made);
        memcpy(col, next, COLUMN_SIZE);
        lamp_swatches += 3;
    }
    memcpy(out, col, COLUMN_SIZE);
}
// Executable memory within reach of a call rel32 from the game.
static uint8_t *alloc_near(uintptr_t at) {
    for (uintptr_t step = 1; step < 0x4000; step++) {
        uintptr_t want = (at & ~(uintptr_t)0xffff) - step * 0x10000;
#ifdef _WIN32
        uint8_t *p = VirtualAlloc((void *)want, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (p) return p;
#else
        uint8_t *p = mmap((void *)want, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) continue;
        if (at - (uintptr_t)p < 0x40000000u) return p;
        munmap(p, 4096);
#endif
    }
    return NULL;
}
// Check every site first, then patch all of them.
static int patch_lamp_menu(void) {
    uint8_t *site = (uint8_t *)(base + LAMP_SITE), *dot = (uint8_t *)(base + LAMP_DOT);
    static const float size[2] = { 288.0f, 216.0f };
    int32_t rel;
    memcpy(&rel, site + 1, 4);
    if (site[0] != 0xe8 || (uintptr_t)site + 5 + (intptr_t)rel != base + LAMP_PUSH) return 0;
    if (memcmp((void *)(base + LAMP_SWATCH), LAMP_SWATCH_B, sizeof LAMP_SWATCH_B)) return 0;
    if (memcmp((void *)(base + LAMP_ROW3), LAMP_ROW3_B, sizeof LAMP_ROW3_B)) return 0;
    if (memcmp(dot, "min(input.extra & 0xfu, 6u)", 27)) return 0;
    for (int i = 0; i < 3; i++) if (memcmp((void *)(base + LAMP_SIZE[i] + 2), size, sizeof size)) return 0;
    uint8_t *t = alloc_near((uintptr_t)site);
    if (!t) return 0;
    size_t n = sizeof LAMP_SELECTED;
    uint64_t to = (uint64_t)(uintptr_t)lamp_push;
    memcpy(t, LAMP_SELECTED, n);
    t[n] = 0xff; t[n + 1] = 0x25; memset(t + n + 2, 0, 4); memcpy(t + n + 6, &to, 8);    // jmp [rip]
    rel = (int32_t)((intptr_t)t - (intptr_t)(site + 5));
    float h = LAMP_HEIGHT;
    int ok = write_code(dot + 23, "15u", 3);
    for (int i = 0; i < 3; i++) ok &= write_code((void *)(base + LAMP_SIZE[i] + 6), &h, sizeof h);
    ok &= write_code(site + 1, &rel, sizeof rel);
    return ok;
}

// ------------------------------------------------------------- white lamps (2.5)
// A powered lamp's signal is its colour number, and white is colour 0, which also means "off", so
// the game never lights a white lamp. The lamp case of each update_tick copy (load the extra byte,
// keep the low 4 bits, jump on) is moved to a cave that turns a 0 into the white signal, 7. It is a
// patch and not a mod because a mod would have to run for every lamp on every tick.
#ifdef _WIN32
static const uint32_t WHITE_SITE[] = { 0x8a737b, 0x8ac4a3, 0x8b2157 };
static const uint8_t WHITE_LOAD[] = { 0x0f,0xb6,0x04,0x81, 0x24,0x0f };         // movzx eax; and al,15
#define WHITE_JMP 0xeb                // jmp rel8
#define WHITE_MOV 0xb0                // mov al, imm8
#else
static const uint32_t WHITE_SITE[] = { 0x4846f90, 0x484b534, 0x48506e7 };
static const uint8_t WHITE_LOAD[] = { 0x0f,0xb6,0x0c,0x81, 0x80,0xe1,0x0f };    // movzx ecx; and cl,15
#define WHITE_JMP 0xe9                // jmp rel32
#define WHITE_MOV 0xb1                // mov cl, imm8
#endif
#define NWHITE (sizeof WHITE_SITE / sizeof *WHITE_SITE)
// Check every copy first, then patch all of them.
static int patch_white_lamps(void) {
    const size_t load = sizeof WHITE_LOAD, jmp = WHITE_JMP == 0xeb ? 2 : 5;
    uintptr_t back[NWHITE];
    for (size_t i = 0; i < NWHITE; i++) {
        const uint8_t *at = (const uint8_t *)(base + WHITE_SITE[i]);
        if (memcmp(at, WHITE_LOAD, load) || at[load] != WHITE_JMP) return 0;
        int32_t rel;
        if (jmp == 2) rel = (int8_t)at[load + 1]; else memcpy(&rel, at + load + 1, 4);
        back[i] = (uintptr_t)at + load + jmp + (intptr_t)rel;
    }
    uint8_t *cave = alloc_near(base + WHITE_SITE[0]);
    if (!cave) return 0;
    int ok = 1;
    for (size_t i = 0; i < NWHITE; i++, cave += 32) {
        uint8_t *at = (uint8_t *)(base + WHITE_SITE[i]), patch[12];
        memcpy(cave, WHITE_LOAD, load);
        size_t n = load;
        cave[n++] = 0x75; cave[n++] = 0x02;              // jnz +2: a colour other than white
        cave[n++] = WHITE_MOV; cave[n++] = COL_FIRST;    // white
        cave[n++] = 0xe9;
        int32_t rel = (int32_t)((intptr_t)back[i] - (intptr_t)(cave + n + 4));
        memcpy(cave + n, &rel, 4);
        rel = (int32_t)((intptr_t)cave - (intptr_t)(at + 5));
        memset(patch, 0x90, sizeof patch);
        patch[0] = 0xe9; memcpy(patch + 1, &rel, 4);
        ok &= write_code(at, patch, load + jmp);
    }
    return ok;
}

// ------------------------------------------------------------- names and hover text
// The tooltip asks arrow_description_text_opt for "arrow.<type>.<field>" and adds the labels itself:
// "activates" is shown as "Activates:" (a mod's when), "activation" as "On activation:" (its desc).
// Fields: name, activates, activation, always. The game shows no tooltip at all unless both name and
// activates exist. A mod type always gets name and both lines; a taken-over game type keeps the game's
// text for whatever the mod leaves out.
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
// The "On activation" line of a mod type without a desc, from its send rule.
static const char *default_does(int L) {
    if (!soft_rule[L].set || !soft_rule[L].n) return "Not described by its mod.";
    int c = soft_rule[L].code[0][0];
    if (soft_rule[L].n == 1 && CODE_OFF[c][0] == 0 && CODE_OFF[c][1] == -1) return "Sends a signal forwards.";
    return "Sends a signal.";
}
static void *hk_desc(void *out, uint32_t lang, const char *key, size_t klen, uint32_t type) {
    type &= 0xff;
    int L = byte_L((int)type);                     // toolbar bytes: aliases stand for variant types
    if (key && (L < 0 || (L < AM_MAXTYPES && (tdef[L].kind == K_SCRIPT || L >= AM_FIRST_MOD)))) {
        const TypeDef *t = L > 0 ? &tdef[L] : NULL;
        int is_name = klen == 4 && !memcmp(key, "name", 4);
        int is_when = klen == 9 && !memcmp(key, "activates", 9), is_does = klen == 10 && !memcmp(key, "activation", 10);
        char buf[160];
        const char *txt = NULL;
        if (!t || t->kind != K_SCRIPT) {                        // a mod type whose mod isn't loaded
            int i = L > 0 ? reg_owner(L) : -1;
            if (is_name) txt = "Mod arrow (mod not loaded)";
            else if (is_when) txt = "Never: its mod is not installed.";
            else if (is_does && L > 0) { snprintf(buf, sizeof buf, "Nothing until that mod is installed (type %d%s%s).", L, i >= 0 ? ", " : "", i >= 0 ? reg[i].k : ""); txt = buf; }
        } else {
            int mod_type = L >= AM_FIRST_MOD;
            const char *own = is_name ? t->name : is_when ? t->when : is_does ? t->desc : "";
            if (own[0]) txt = own;
            else if (mod_type && is_name) txt = "Mod arrow";
            else if (mod_type && is_when) txt = "On any incoming signal.";
            else if (mod_type && is_does) txt = default_does(L);
            // the game's "always" line goes once a mod has described the type itself
            else if (is_name || is_when || is_does || (!mod_type && !t->when[0] && !t->desc[0]))
                return orig_desc(out, lang, key, klen, type);
        }
        if (txt) put_string(out, txt); else *(uint64_t *)out = (uint64_t)-1;
        return out;
    }
    return orig_desc(out, lang, key, klen, type);
}

// ------------------------------------------------------------- load-time API
static const char *loading_mod = "";
HIDDEN const char *am_mod_name(void) { return loading_mod; }

#define ERR(...) do { if (err && errn) snprintf(err, errn, __VA_ARGS__); return 0; } while (0)

static void rows_add_mod_type(int type) {           // modlist is kept sorted by ID
    for (int i = 0; i < nmodlist; i++) if (modlist[i] == type) return;
    if (nmodlist == modlist_cap) {
        int nc = modlist_cap ? modlist_cap * 2 : 64;
        int *p = realloc(modlist, (size_t)nc * sizeof *p);
        if (!p) return;
        modlist = p; modlist_cap = nc;
    }
    int i = nmodlist++;
    while (i > 0 && modlist[i - 1] > type) { modlist[i] = modlist[i - 1]; i--; }
    modlist[i] = type;
}
// ---- ID registry: mod types by "mod:key", kept in arrowmods.ids next to the library so a type
// keeps its ID (and saved maps keep their arrows) across starts and mod changes. One shared pool
// of IDs 44..5163; a new key takes the lowest free ID. Lines are "mod:key = ID" (any version).
static int nreg, reg_dirty;
static void reg_path(char *out, size_t n) { snprintf(out, n, "%s%carrowmods.ids", libdir, PATHSEP); }
static int reg_find(const char *k) { for (int i = 0; i < nreg; i++) if (!strcmp(reg[i].k, k)) return reg[i].id; return 0; }
static int reg_owner(int id) { return id > 0 && id < AM_MAXTYPES ? reg_of_id[id] - 1 : -1; }
static void reg_add(const char *k, int id) {
    snprintf(reg[nreg].k, sizeof reg[nreg].k, "%s", k); reg[nreg].id = id; reg_of_id[id] = (int16_t)(nreg + 1); nreg++;
}
static void reg_load(void) {
    char p[4200]; reg_path(p, sizeof p);
    FILE *f = fopen(p, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f) && nreg < NREG) {
        char *eq = strchr(line, '=');
        if (line[0] == '#' || !eq) continue;
        char *e = eq; while (e > line && (e[-1] == ' ' || e[-1] == '\t')) e--;
        *e = 0;
        int id = atoi(eq + 1);
        if (!line[0] || !strchr(line, ':') || id < AM_FIRST_MOD || id >= AM_MAXTYPES || reg_owner(id) >= 0 || reg_find(line)) {
            logf_("arrowmods.ids: ignored line for '%s'\n", line); continue;
        }
        reg_add(line, id);
    }
    fclose(f);
}
static void reg_save(void) {
    if (!reg_dirty) return;
    char p[4200]; reg_path(p, sizeof p);
    FILE *f = fopen(p, "w");
    if (!f) { logf_("cannot write %s\n", p); return; }
    fprintf(f, "# arrowmods: arrow type IDs given to mods. Keep this file, or maps using mod arrows lose them.\n");
    for (int id = AM_FIRST_MOD; id < AM_MAXTYPES; id++) { int i = reg_owner(id); if (i >= 0) fprintf(f, "%s = %d\n", reg[i].k, id); }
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
            for (int id = AM_FIRST_MOD; id < AM_MAXTYPES && !type; id++) if (reg_owner(id) < 0) type = id;
            if (!type) ERR("no free arrow type left (all %d mod types are taken, see arrowmods.ids)", AM_MAXTYPES - AM_FIRST_MOD);
            reg_add(full, type);
            reg_dirty = 1;
            logf_("  new type %s gets ID %d\n", full, type);
        }
    } else if (type < 1 || type >= AM_NGAME) ERR("type must be 1..%d (or give a key for a new type)", AM_NGAME - 1);
    if (d->glow < 0 || d->glow > 255) ERR("glow must be true, false or a signal colour 0..255");
    TypeDef *t = &tdef[type];
    if (t->kind == K_SCRIPT) logf_("  note: %s redefines type %d (was defined by %s)\n", loading_mod, type, t->mod);
    else if (type >= AM_FIRST_MOD) host_live[L_host(type)]++;
    t->kind = K_SCRIPT; t->glow = (uint8_t)d->glow; t->toolbar = (uint8_t)!!d->toolbar;
    t->tick_powered = (uint8_t)!!d->tick_powered; t->replay = (uint8_t)!!d->replay; t->watch = (uint8_t)!!d->watch;
    t->tick = d->tick; t->late = d->late;
    snprintf(t->name, sizeof t->name, "%s", d->name ? d->name : "");
    snprintf(t->desc, sizeof t->desc, "%s", d->desc ? d->desc : "");
    snprintf(t->when, sizeof t->when, "%s", d->when ? d->when : "");
    snprintf(t->key, sizeof t->key, "%s", d->key ? d->key : "");
    snprintf(t->mod, sizeof t->mod, "%s", loading_mod);
    if (d->toolbar) rows_add_mod_type(type);
    return type;
}

HIDDEN int am_toolbar_group(const int *types, int n, char *err, size_t errn) {
    if (!loading) ERR("toolbar rows can only be added while the mod loads");
    if (n < 1 || n > MAX_ROW_LEN) ERR("a toolbar row holds 1..%d arrows", MAX_ROW_LEN);
    if (nurows >= MAX_ROWS - 1) ERR("too many toolbar rows (max %d)", MAX_ROWS - 1);
    LRow *r = &urows[nurows];
    r->n = 0;
    for (int i = 0; i < n; i++) {
        if (types[i] < 1 || types[i] >= AM_MAXTYPES) ERR("arrow type %d is not 1..%d", types[i], AM_MAXTYPES - 1);
        r->t[r->n++] = types[i];
    }
    nurows++;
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
    if (type < 1 || type >= AM_MAXTYPES) ERR("type must be 1..%d", AM_MAXTYPES - 1);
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
    if (type < 1 || type >= AM_MAXTYPES) ERR("type must be 1..%d", AM_MAXTYPES - 1);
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
    if (nsprites == sprites_cap) {
        int nc = sprites_cap ? sprites_cap * 2 : 32;
        Sprite *ns = realloc(sprites, (size_t)nc * sizeof *ns);
        if (!ns) { free(px); ERR("out of memory"); }
        sprites = ns; sprites_cap = nc;
    }
    sprites[nsprites++] = (Sprite){ type, px };
    return 1;
}

HIDDEN int am_on_tick(AmCb cb) { return am_on_tick_for(cb, 0); }
HIDDEN int am_on_tick_for(AmCb cb, int type) {
    if (!loading || ngcb >= MAX_GCB || (type && (type < AM_FIRST_MOD || type >= AM_MAXTYPES))) return 0;
    gcb_type[ngcb] = type; ngcb_any += !type;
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
    for (int t = 0; t < AM_MAXTYPES; t++) if (tdef[t].kind == K_SCRIPT) { ndef++; any_late_type |= has_cb(&tdef[t].late); }
    logf_("mods loaded: %d arrow type(s) defined, %d toolbar row(s), %d sprite(s), %d tick / %d late handler(s)%s\n",
          ndef, nurows, nsprites, ngcb, nlcb, rule_patches_pending ? ", send rules changed" : "");
}

// ------------------------------------------------------------------- init
// After loading (and alias bytes): the mods' rows as toolbar bytes, then the mod pages with every
// toolbar = true type the mods' rows don't hold, and Controls' hidden row of host types.
static void finish_rows(void) {
    int skipped = 0;
    nrows = 0;
    for (int r = 0; r < nurows; r++) {
        Row b = { {0}, 0 };
        for (int k = 0; k < urows[r].n; k++) { int x = L_byte(urows[r].t[k]); if (x) b.t[b.n++] = (uint8_t)x; else skipped++; }
        if (b.n) rows[nrows++] = b;
    }
    int keep = 0;
    for (int i = 0; i < nmodlist; i++) {
        int L = modlist[i], dup = !L_byte(L);
        if (L < AM_FIRST_MOD) continue;             // a taken-over game type: already on the normal toolbar
        if (dup) { skipped++; continue; }
        for (int r = 0; r < nurows && !dup; r++) for (int k = 0; k < urows[r].n; k++) if (urows[r].t[k] == L) { dup = 1; break; }
        if (!dup) modlist[keep++] = L;
    }
    nmodlist = keep;
    // group by mod (mods in the order of their first ID), IDs ascending within a mod
    for (int i = 1; i < nmodlist; i++) {          // stable insertion sort on (first ID of mod, ID)
        int L = modlist[i], j = i;
        int first = L; for (int k = 0; k < nmodlist; k++) if (modlist[k] < first && !strcmp(tdef[modlist[k]].mod, tdef[L].mod)) first = modlist[k];
        while (j > 0) {
            int M = modlist[j - 1], fm = M;
            for (int k = 0; k < nmodlist; k++) if (modlist[k] < fm && !strcmp(tdef[modlist[k]].mod, tdef[M].mod)) fm = modlist[k];
            if (fm < first || (fm == first && M < L)) break;
            modlist[j] = M; j--;
        }
        modlist[j] = L;
    }
    // groups of up to 5, a new one for each mod; a mod starts a new page if it would fit on one
    // but not in what is left of the current page
    free(mgroups); mgroups = calloc((size_t)nmodlist + 1, sizeof *mgroups); nmgroups = 0; npages = 0;
    int used = PAGE_GROUPS;                         // groups used on the current page
    for (int i = 0; i < nmodlist && mgroups; ) {
        int j = i; while (j < nmodlist && !strcmp(tdef[modlist[j]].mod, tdef[modlist[i]].mod)) j++;
        int need = (j - i + GROUP_SLOTS - 1) / GROUP_SLOTS;
        if (used + (need <= PAGE_GROUPS ? need : 1) > PAGE_GROUPS) { npages++; used = 0; }
        for (int k = i; k < j; k += GROUP_SLOTS) {
            if (used == PAGE_GROUPS) { npages++; used = 0; }
            MGroup *g = &mgroups[nmgroups++];
            g->page = npages; g->mod_first = k == i; g->r.n = 0;
            for (int m = k; m < j && m < k + GROUP_SLOTS; m++) g->r.t[g->r.n++] = (uint8_t)L_byte(modlist[m]);
            used++;
        }
        i = j;
    }
    page = 0;
    hostrow.n = 0;
    for (int h = AM_FIRST_MOD; h < AM_NTYPES; h++) if (host_live[h]) hostrow.t[hostrow.n++] = (uint8_t)h;
    if (skipped) logf_("%d toolbar slot(s) left out: those variant types have no picture slot (see above)\n", skipped);
#if !defined(_WIN32) && !defined(AM_HARNESS)
    // Native Linux has no page keys yet, so the mod groups go on the normal toolbar instead (as many
    // as fit); without this those types could not be placed at all.
    int left = 0;
    for (int i = 0; i < nmgroups; i++) { if (nrows < MAX_ROWS) rows[nrows++] = mgroups[i].r; else left += mgroups[i].r.n; }
    if (left) logf_("toolbar: no room for %d mod type(s) (native Linux has no mod pages yet)\n", left);
    nmgroups = 0; npages = 0;
#endif
    if (npages) logf_("toolbar: %d mod type(s) in %d group(s) on %d mod page(s) after the normal toolbar (] / [ next / previous page, Shift: next / previous mod; Windows build)\n", nmodlist, nmgroups, npages);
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
    tramp_pool = VirtualAlloc(NULL, 8192, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tramp_pool) { logf_("VirtualAlloc failed; mods disabled\n"); return 0; }
#else
    tramp_pool = mmap(NULL, 8192, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (tramp_pool == MAP_FAILED) { logf_("mmap failed; mods disabled\n"); return 0; }
#endif

    // Tracking hooks first: the tick logic relies on them.
    orig_set_type = hook(F_SET_TYPE, (void *)stub_set_type, "set_arrow_type_and_data");
    orig_snapshot = hook(F_SNAPSHOT, (void *)stub_snapshot, "restore_snapshot");
    orig_cellcfg  = hook(F_CELLCFG,  (void *)stub_cellcfg,  "restore_cell_configuration");
    orig_copyreg  = hook(F_COPYREG,  (void *)stub_copyreg,  "copy_region");
    orig_add_in   = hook(F_ADD_IN,   (void *)stub_add_in,   "add_incoming_signal");
    orig_proj     = hook(F_PROJ,     (void *)stub_proj,     "projectile_incoming");
    if (fast_on && !(orig_set_sig = hook(F_SET_SIG, (void *)stub_set_sig, "set_arrow_signal"))) { fast_on = 0; logf_("fast edits: not available\n"); }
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
    orig_single = (single_fn)hook(F_SINGLE, (void *)hk_single, "pick arrow");
#ifdef _WIN32   // only the mod pages need it
    orig_layout = (layout_fn)hook(F_LAYOUT, (void *)hk_layout, "toolbar layout");
#endif

    tm_install();

    // Variant types (see "variant types"): caves in the 4 sprite sites, alias bytes, atlas growth.
    int cok = caves_match(), want = 0;
    for (int L = AM_FIRST_MOD + AM_NHOST; L < AM_MAXTYPES; L++) want += tdef[L].kind == K_SCRIPT;
    if (want && cok && orig_single) {
        int maxb = B_UNKNOWN + (want < B_LAST_ALIAS - B_UNKNOWN ? want : B_LAST_ALIAS - B_UNKNOWN);
        int rows = maxb <= 64 ? 8 : maxb <= 128 ? 16 : 32;
        aliases_ok = rows == 8 || grow_atlas(rows);
        if (aliases_ok) atlas_rows = rows;
        else logf_("atlas could not grow (game code differs): variant types have no picture or toolbar slot\n");
    }
    assign_aliases(aliases_ok);
    if (nvariant_unaliased) logf_("%d variant type(s) beyond the %d picture slots: drawn grey, not in the toolbar\n", nvariant_unaliased, B_LAST_ALIAS - B_UNKNOWN);
    finish_rows();
    colours_ok = patch_colours();
    if (!colours_ok) logf_("colours 7..15 could not be added (game code differs): they show magenta\n");
    else {
        if (!patch_lamp_menu()) logf_("lamp menu: game code differs, it keeps the original six colours\n");
        if (!patch_white_lamps()) logf_("white lamps: game code differs, they do not light\n");
    }
    build_sprite_tab();
    int rok = 0;
    if (cok) {                       // the caves replace the old "draw 44..63" byte patches
        rok = 1;
        uint8_t *at = tramp_pool + 4096;
        for (size_t i = 0; i < NCAVES && rok; i++) {
            size_t n = build_cave(at, &CAVES[i]);
            uint8_t patch[24]; uintptr_t to = (uintptr_t)at;
            patch[0] = 0xff; patch[1] = 0x25; memset(patch + 2, 0, 4); memcpy(patch + 6, &to, 8);
            memset(patch + 14, 0x90, CAVES[i].n - 14);
            rok &= write_code((void *)(base + CAVES[i].va), patch, CAVES[i].n);
            at += (n + 15) & ~(size_t)15;
        }
        variants_drawn = rok;
    } else {                         // fallback: let types 44..63 be drawn (all four sites checked first)
        rok = 1;
        for (size_t i = 0; i < NRENDER; i++) rok &= memcmp((void *)(base + RENDER[i].va), RENDER[i].b, RENDER[i].n) == 0;
        for (size_t i = 0; i < NRENDER && rok; i++) { uint8_t v = AM_NTYPES - 1; rok &= write_code((uint8_t *)(base + RENDER[i].va) + RENDER[i].at, &v, 1); }
    }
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
    logf_("variant types: %d defined, %d with a picture slot, atlas %d rows, sprite caves %s, picking %s\n", nvariant_defined,
          nvariant_defined - nvariant_unaliased, atlas_rows, variants_drawn ? "ok" : "NO", orig_single ? "ok" : "FAILED");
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

// Loop replay is off with env var ARROWMODS_NOREPLAY, an arrowmods.noreplay file next to the library,
// or full tracing (which logs what the callbacks do).
static void read_replay_setting(void) {
    char f[4200]; snprintf(f, sizeof f, "%s%carrowmods.noreplay", libdir, PATHSEP);
    rp.off = getenv("ARROWMODS_NOREPLAY") != NULL || is_file(f) || debug >= 2;
    if (rp.off) logf_("loop replay is off\n");
}

// Fast edits (am_fast.h) are off with env var ARROWMODS_FAST=0, an arrowmods.nofast file next to the
// library, or full tracing (which logs the edits the game makes).
static void read_fast_setting(void) {
    char f[4200]; snprintf(f, sizeof f, "%s%carrowmods.nofast", libdir, PATHSEP);
    const char *e = getenv("ARROWMODS_FAST");
    fast_on = (e ? strcmp(e, "0") != 0 : !is_file(f)) && debug < 2;
    if (!fast_on) logf_("fast edits are off\n");
}

// Common start-up once base and libdir are known: verify the build, load mods, hook.
static void start(void) {
    snprintf(logpath, sizeof logpath, "%s%carrowmods.log", libdir, PATHSEP);
    read_debug_setting();
    logf_("---- arrowmods " AM_VERSION " loaded\n");
    read_replay_setting();
    read_fast_setting();
    { char f[4200]; snprintf(f, sizeof f, "%s%carrowmods.timing", libdir, PATHSEP); const char *e = getenv("ARROWMODS_TIMING"); tm_on = e ? strcmp(e, "0") != 0 : is_file(f); }
    for (int i = 0; i < F_COUNT; i++)
        if (!code_ok(i)) { logf_("game build not recognised (function %d at %#lx differs); mods disabled\n", i, (unsigned long)FN[i].va); return; }
    load_mods();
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
