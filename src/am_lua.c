// am_lua.c - Lua 5.4 bindings for arrowmods. One Lua state; each mod runs in its own environment
// (globals it creates stay in the mod; standard library and `arrows` are shared).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "am_api.h"
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"

static lua_State *L;
static char cur_dir[4096];          // folder of the mod being loaded (sprite paths are relative to it)
static int arrow_ref = LUA_NOREF;   // the table passed to tick callbacks (reused)
static const AmArrow *cur_arrow;    // the arrow the running tick/late callback is for (lazy fields)

#define MAX_ERRORS 10
static int errors[4096];            // per callback ref: errors so far (disabled after MAX_ERRORS)

static int checkint(lua_State *s, int i) { return (int)luaL_checkinteger(s, i); }
static int optint(lua_State *s, int i, int d) { return (int)luaL_optinteger(s, i, d); }

static void resolve(char *out, size_t n, const char *p) { am_mod_path(out, n, cur_dir, p); }

// ---------------------------------------------------------------- load time
static int read_targets(lua_State *s, int idx, int (*tg)[2]);
// { colour = 0, targets = { {dx,dy}, ... } } at idx
static int rules_from_table(lua_State *s, int type, int idx, char *err, size_t errn) {
    lua_getfield(s, idx, "colour"); if (lua_isnil(s, -1)) { lua_pop(s, 1); lua_getfield(s, idx, "color"); }
    int colour = (int)luaL_optinteger(s, -1, 0); lua_pop(s, 1);
    lua_getfield(s, idx, "targets"); luaL_checktype(s, -1, LUA_TTABLE);
    int tg[4][2]; int n = read_targets(s, lua_gettop(s), tg); lua_pop(s, 1);
    return am_rules_set(type, colour, (const int (*)[2])tg, n, err, errn);
}

static AmCb fn_field(lua_State *s, int idx, const char *k) {
    lua_getfield(s, idx, k);
    if (lua_isfunction(s, -1)) return (AmCb){ AM_LUA, luaL_ref(s, LUA_REGISTRYINDEX), NULL, NULL };
    lua_pop(s, 1);
    return AM_NOCB;
}
// Strings read from the table stay alive in it while define runs (am_define copies them).
static const char *str_field(lua_State *s, int idx, const char *k) {
    lua_getfield(s, idx, k); const char *v = lua_isstring(s, -1) ? lua_tostring(s, -1) : NULL; lua_pop(s, 1); return v;
}
// arrows.define{ key = "name" | type = 1..43, name, desc, glow, toolbar, sprite, rules, tick, late } -> id
static int l_define(lua_State *s) {
    luaL_checktype(s, 1, LUA_TTABLE);
    AmDef d = { 0, NULL, NULL, NULL, AM_GLOW_GREEN, 1, 0, AM_NOCB, AM_NOCB };
    lua_getfield(s, 1, "type");    d.type = (int)luaL_optinteger(s, -1, 0); lua_pop(s, 1);
    d.key = str_field(s, 1, "key"); d.name = str_field(s, 1, "name"); d.desc = str_field(s, 1, "desc");
    d.when = str_field(s, 1, "when");
    lua_getfield(s, 1, "glow");    if (lua_isnumber(s, -1)) d.glow = (int)lua_tointeger(s, -1);
                                   else if (!lua_isnil(s, -1)) d.glow = lua_toboolean(s, -1) ? AM_GLOW_GREEN : 0;
    lua_pop(s, 1);
    lua_getfield(s, 1, "toolbar"); if (!lua_isnil(s, -1)) d.toolbar = lua_toboolean(s, -1); lua_pop(s, 1);
    lua_getfield(s, 1, "tick_powered"); d.tick_powered = lua_toboolean(s, -1); lua_pop(s, 1);
    lua_getfield(s, 1, "replay"); d.replay = lua_toboolean(s, -1); lua_pop(s, 1);
    lua_getfield(s, 1, "watch");
    if (!lua_isnil(s, -1)) {
        if (!lua_isstring(s, -1) || strcmp(lua_tostring(s, -1), "back")) return luaL_error(s, "arrows.define: watch must be \"back\"");
        d.watch = 1;
    }
    lua_pop(s, 1);
    d.tick = fn_field(s, 1, "tick");
    d.late = fn_field(s, 1, "late");
    char err[256];
    int id = am_define(&d, err, sizeof err);
    if (!id) return luaL_error(s, "arrows.define: %s", err);
    lua_getfield(s, 1, "sprite");
    if (lua_isstring(s, -1)) {
        char path[4096]; resolve(path, sizeof path, lua_tostring(s, -1));
        if (!am_sprite(id, path, err, sizeof err)) return luaL_error(s, "arrows.define: sprite: %s", err);
    }
    lua_pop(s, 1);
    lua_getfield(s, 1, "rules");
    if (lua_istable(s, -1) && !rules_from_table(s, id, lua_gettop(s), err, sizeof err))
        return luaL_error(s, "arrows.define: rules: %s", err);
    lua_pop(s, 1);
    lua_pushinteger(s, id);
    return 1;
}

static int read_targets(lua_State *s, int idx, int (*tg)[2]) {
    int n = (int)lua_rawlen(s, idx);
    if (n > 4) luaL_error(s, "a send rule has at most 4 targets");
    for (int i = 0; i < n; i++) {
        lua_rawgeti(s, idx, i + 1);
        luaL_checktype(s, -1, LUA_TTABLE);
        lua_rawgeti(s, -1, 1); tg[i][0] = (int)luaL_checkinteger(s, -1); lua_pop(s, 1);
        lua_rawgeti(s, -1, 2); tg[i][1] = (int)luaL_checkinteger(s, -1); lua_pop(s, 1);
        lua_pop(s, 1);
    }
    return n;
}
// arrows.rules(type, { colour = 0, targets = { {0,-1}, ... } })   or arrows.rules(type, nil) to stop sending
static int l_rules(lua_State *s) {
    int type = checkint(s, 1);
    char err[256];
    if (lua_isnoneornil(s, 2)) { if (!am_rules_clear(type, err, sizeof err)) return luaL_error(s, "arrows.rules: %s", err); return 0; }
    luaL_checktype(s, 2, LUA_TTABLE);
    if (!rules_from_table(s, type, 2, err, sizeof err)) return luaL_error(s, "arrows.rules: %s", err);
    return 0;
}
static int l_toolbar(lua_State *s) {
    luaL_checktype(s, 1, LUA_TTABLE);
    int n = (int)lua_rawlen(s, 1), t[16];
    if (n < 1 || n > 16) return luaL_error(s, "arrows.toolbar: a row holds 1..16 arrows");
    for (int i = 0; i < n; i++) { lua_rawgeti(s, 1, i + 1); t[i] = (int)luaL_checkinteger(s, -1); lua_pop(s, 1); }
    char err[256];
    if (!am_toolbar_group(t, n, err, sizeof err)) return luaL_error(s, "arrows.toolbar: %s", err);
    return 0;
}
static int l_sprite(lua_State *s) {
    int type = checkint(s, 1);
    char path[4096], err[256]; resolve(path, sizeof path, luaL_checkstring(s, 2));
    if (!am_sprite(type, path, err, sizeof err)) return luaL_error(s, "arrows.sprite: %s", err);
    return 0;
}
static int l_colour(lua_State *s) {
    char err[256];
    int n = am_colour(luaL_checkstring(s, 1), err, sizeof err);
    if (!n) return luaL_error(s, "arrows.colour: %s", err);
    lua_pushinteger(s, n);
    return 1;
}
static int l_on_tick(lua_State *s) {
    luaL_checktype(s, 1, LUA_TFUNCTION);
    int type = optint(s, 2, 0);                         // 2.7: only while an arrow of this type is on the map
    if (type && (type < AM_FIRST_MOD || type >= AM_MAXTYPES)) return luaL_error(s, "arrows.on_tick: type must be a mod type (%d and up)", AM_FIRST_MOD);
    lua_pushvalue(s, 1);
    int ref = luaL_ref(s, LUA_REGISTRYINDEX);
    if (!am_on_tick_for((AmCb){ AM_LUA, ref, NULL, NULL }, type)) return luaL_error(s, "arrows.on_tick: only while the mod loads (max 64)");
    return 0;
}
static int l_on_late(lua_State *s) {
    luaL_checktype(s, 1, LUA_TFUNCTION);
    lua_pushvalue(s, 1);
    int ref = luaL_ref(s, LUA_REGISTRYINDEX);
    if (!am_on_late((AmCb){ AM_LUA, ref, NULL, NULL })) return luaL_error(s, "arrows.on_late: only while the mod loads (max 64)");
    return 0;
}
// arrows.type("mod:key") -> id or nil
static int l_type(lua_State *s) {
    int id = am_type_lookup(luaL_checkstring(s, 1));
    if (id) lua_pushinteger(s, id); else lua_pushnil(s);
    return 1;
}

// ---------------------------------------------------------------- map access
static void need_cb(lua_State *s, const char *fn) {
    if (!am_in_callback()) luaL_error(s, "arrows.%s: only inside a tick callback", fn);
}
// l_get carries the five field names as upvalues (GET_KEYS), so they are not looked up on each call.
static const char *const GET_KEYS[5] = { "type", "rot", "flip", "signal", "extra" };
static void push_cell(lua_State *s, const AmCell *c) {
    lua_createtable(s, 0, 5);
    #define FIELD(i, push, v) lua_pushvalue(s, lua_upvalueindex(i)); push(s, v); lua_rawset(s, -3)
    FIELD(1, lua_pushinteger, c->type);
    FIELD(2, lua_pushinteger, c->rot);
    FIELD(3, lua_pushboolean, c->flip);
    FIELD(4, lua_pushinteger, c->signal);
    FIELD(5, lua_pushinteger, c->extra);
    #undef FIELD
}
static int l_get(lua_State *s) {
    need_cb(s, "get");
    AmCell c;
    if (!am_get(checkint(s, 1), checkint(s, 2), &c)) { lua_pushnil(s); return 1; }
    push_cell(s, &c);
    return 1;
}
// arrows.cell(x, y) -> type, rot, flip, signal, extra (nil when empty): get without making a table
static int l_cell(lua_State *s) {
    need_cb(s, "cell");
    AmCell c;
    if (!am_get(checkint(s, 1), checkint(s, 2), &c)) { lua_pushnil(s); return 1; }
    lua_pushinteger(s, c.type); lua_pushinteger(s, c.rot); lua_pushboolean(s, c.flip);
    lua_pushinteger(s, c.signal); lua_pushinteger(s, c.extra);
    return 5;
}
#define RET(v) do { lua_pushboolean(s, (v)); return 1; } while (0)
static int l_set(lua_State *s) {
    need_cb(s, "set");
    RET(am_q_set(checkint(s, 1), checkint(s, 2), checkint(s, 3), optint(s, 4, 0), lua_toboolean(s, 5), optint(s, 6, 0)));
}
static int l_remove(lua_State *s) { need_cb(s, "remove"); RET(am_q_remove(checkint(s, 1), checkint(s, 2))); }
static int l_move(lua_State *s)   { need_cb(s, "move");   RET(am_q_move(checkint(s, 1), checkint(s, 2), checkint(s, 3), checkint(s, 4))); }
static int l_swap(lua_State *s)   { need_cb(s, "swap");   RET(am_q_swap(checkint(s, 1), checkint(s, 2), checkint(s, 3), checkint(s, 4))); }
static int l_rotate(lua_State *s) { need_cb(s, "rotate"); RET(am_q_rot(checkint(s, 1), checkint(s, 2), checkint(s, 3))); }
static int l_flip(lua_State *s)   { need_cb(s, "flip");   RET(am_q_flip(checkint(s, 1), checkint(s, 2), lua_toboolean(s, 3))); }
static int l_extra(lua_State *s)  { need_cb(s, "extra");  RET(am_q_extra(checkint(s, 1), checkint(s, 2), checkint(s, 3))); }
static int l_signal(lua_State *s) { need_cb(s, "signal"); RET(am_q_signal(checkint(s, 1), checkint(s, 2), checkint(s, 3))); }
static int l_send(lua_State *s)   { need_cb(s, "send");   RET(am_q_send(checkint(s, 1), checkint(s, 2))); }
static int l_will_receive(lua_State *s) { need_cb(s, "will_receive"); RET(am_will_receive(checkint(s, 1), checkint(s, 2))); }
static int l_in_bounds(lua_State *s)    { need_cb(s, "in_bounds"); RET(am_in_bounds(checkint(s, 1), checkint(s, 2))); }
static int l_blocked(lua_State *s)      { need_cb(s, "blocked"); RET(am_blocked(checkint(s, 1), checkint(s, 2))); }
static int l_lock(lua_State *s)         { need_cb(s, "lock"); RET(am_lock(checkint(s, 1), checkint(s, 2))); }
static int l_locked(lua_State *s)       { need_cb(s, "locked"); RET(am_locked(checkint(s, 1), checkint(s, 2))); }
static int l_claimed(lua_State *s)      { need_cb(s, "claimed"); RET(am_claimed(checkint(s, 1), checkint(s, 2))); }
static int l_tick(lua_State *s) { am_no_replay(); lua_pushinteger(s, am_tick()); return 1; }

static const int DIRS[4][2] = { {0,-1}, {1,0}, {0,1}, {-1,0} };
// arrows.front(x, y, rot [, dist]) -> x, y
static int l_front(lua_State *s) {
    int x = checkint(s, 1), y = checkint(s, 2), r = checkint(s, 3) & 3, d = optint(s, 4, 1);
    lua_pushinteger(s, x + DIRS[r][0] * d); lua_pushinteger(s, y + DIRS[r][1] * d);
    return 2;
}
// a:front([dist]) / a:back([dist]) on the arrow passed to tick. The arrow's x/y/rot come straight
// from the current AmArrow (the arrow table carries no fields of its own any more; see am_lua_tick).
static int l_arrow_front(lua_State *s) {
    const AmArrow *a = cur_arrow; if (!a) return luaL_error(s, "arrow:front: no current arrow");
    int r = a->rot & 3, d = optint(s, 2, 1);
    lua_pushinteger(s, a->x + DIRS[r][0] * d); lua_pushinteger(s, a->y + DIRS[r][1] * d);
    return 2;
}
static int l_arrow_back(lua_State *s) {
    const AmArrow *a = cur_arrow; if (!a) return luaL_error(s, "arrow:back: no current arrow");
    int r = a->rot & 3, d = optint(s, 2, 1);
    lua_pushinteger(s, a->x - DIRS[r][0] * d); lua_pushinteger(s, a->y - DIRS[r][1] * d);
    return 2;
}
// __index for the reused arrow table: resolve a.x / a.powered / ... lazily from cur_arrow (so the
// common "read one field and return" callback costs one C call instead of eleven setfields a tick),
// and hand back the front/back methods. Unknown keys are nil, as a plain field read would be.
static int l_arrow_index(lua_State *s) {
    const AmArrow *a = cur_arrow;
    size_t n; const char *k = lua_tolstring(s, 2, &n);
    if (!k || !a) { lua_pushnil(s); return 1; }
    switch (n) {
    case 1:
        if (k[0] == 'x') { lua_pushinteger(s, a->x); return 1; }
        if (k[0] == 'y') { lua_pushinteger(s, a->y); return 1; }
        break;
    case 3:
        if (!memcmp(k, "rot", 3)) { lua_pushinteger(s, a->rot); return 1; }
        if (!memcmp(k, "hit", 3)) { lua_pushboolean(s, a->hit); return 1; }
        break;
    case 4:
        if (!memcmp(k, "type", 4)) { lua_pushinteger(s, a->type); return 1; }
        if (!memcmp(k, "flip", 4)) { lua_pushboolean(s, a->flip); return 1; }
        if (!memcmp(k, "tick", 4)) { am_no_replay(); lua_pushinteger(s, a->tick); return 1; }
        if (!memcmp(k, "back", 4)) { lua_pushcfunction(s, l_arrow_back); return 1; }
        break;
    case 5:
        if (!memcmp(k, "extra", 5)) { lua_pushinteger(s, a->extra); return 1; }
        if (!memcmp(k, "front", 5)) { lua_pushcfunction(s, l_arrow_front); return 1; }
        break;
    case 6:
        if (!memcmp(k, "signal", 6)) { lua_pushinteger(s, a->signal); return 1; }
        if (!memcmp(k, "locked", 6)) { lua_pushboolean(s, am_locked(a->x, a->y)); return 1; }
        if (!memcmp(k, "inputs", 6)) { lua_pushinteger(s, a->inputs); return 1; }
        break;
    case 7:
        if (!memcmp(k, "powered", 7)) { lua_pushboolean(s, a->powered); return 1; }
        break;
    }
    lua_pushnil(s);
    return 1;
}

static int l_log(lua_State *s) {
    am_no_replay();
    int n = lua_gettop(s);              // before buffinit: it may push a placeholder
    luaL_Buffer b; luaL_buffinit(s, &b);
    for (int i = 1; i <= n; i++) { if (i > 1) luaL_addchar(&b, ' '); luaL_tolstring(s, i, NULL); luaL_addvalue(&b); }
    luaL_pushresult(&b);
    am_log("[%s] %s", am_mod_name()[0] ? am_mod_name() : "lua", lua_tostring(s, -1));
    return 0;
}

// arrows.memory([ "next" ]) -> { get = f(key), set = f(key, value or nil) }: whole numbers kept by
// arrowmods, so loop replay can check them. set returns the value that was there.
static int l_mem_get(lua_State *s) {
    need_cb(s, "memory: get");
    int64_t v;
    if (am_mem_get((int)lua_tointeger(s, lua_upvalueindex(1)), luaL_checkinteger(s, 1), &v)) lua_pushinteger(s, v); else lua_pushnil(s);
    return 1;
}
static int l_mem_set(lua_State *s) {
    need_cb(s, "memory: set");
    int64_t old; int has = !lua_isnoneornil(s, 2);
    lua_Integer k = luaL_checkinteger(s, 1), v = has ? luaL_checkinteger(s, 2) : 0;
    if (am_mem_set((int)lua_tointeger(s, lua_upvalueindex(1)), k, has, v, &old)) lua_pushinteger(s, old); else lua_pushnil(s);
    return 1;
}
static int l_memory(lua_State *s) {
    static const char *const KIND[] = { "keep", "next", NULL };
    int id = am_mem_new(luaL_checkoption(s, 1, "keep", KIND));
    if (id < 0) return luaL_error(s, "arrows.memory: out of memory");
    lua_createtable(s, 0, 2);
    lua_pushinteger(s, id); lua_pushcclosure(s, l_mem_get, 1); lua_setfield(s, -2, "get");
    lua_pushinteger(s, id); lua_pushcclosure(s, l_mem_set, 1); lua_setfield(s, -2, "set");
    return 1;
}

static const luaL_Reg API[] = {
    {"define", l_define}, {"rules", l_rules}, {"toolbar", l_toolbar}, {"sprite", l_sprite}, {"colour", l_colour}, {"on_tick", l_on_tick},
    {"on_late", l_on_late}, {"type", l_type},
    {"set", l_set}, {"remove", l_remove}, {"move", l_move}, {"swap", l_swap}, {"rotate", l_rotate},
    {"flip", l_flip}, {"extra", l_extra}, {"signal", l_signal}, {"send", l_send}, {"will_receive", l_will_receive},
    {"in_bounds", l_in_bounds}, {"blocked", l_blocked}, {"claimed", l_claimed}, {"lock", l_lock}, {"locked", l_locked},
    {"memory", l_memory}, {"cell", l_cell}, {"tick", l_tick}, {"front", l_front}, {"log", l_log},
    {NULL, NULL}
};

static const struct { const char *n; int v; } TYPES[] = {
    {"NORMAL", 1}, {"DETECTOR", 32}, {"PISTON", 36}, {"SWAP", 37}, {"ROTATOR", 38}, {"MIRROR", 39},
    {"RECEIVER", 40}, {"SENDER", 41}, {"FREE_1", 42}, {"FREE_2", 43}, {NULL, 0}
};

// ---------------------------------------------------------------- sandbox
// Mods get only pure-computation libraries. No io, os, package (require / loadlib load native
// code), debug (breaks every other guarantee) or file loaders. load() is replaced by a text-only
// version: precompiled bytecode is never accepted, as malformed bytecode can corrupt memory.
static int l_safe_load(lua_State *s) {
    size_t n;
    const char *src = luaL_checklstring(s, 1, &n);      // string chunks only (no reader functions)
    const char *chunkname = luaL_optstring(s, 2, "=(load)");
    int env = !lua_isnone(s, 4);
    if (luaL_loadbufferx(s, src, n, chunkname, "t") != LUA_OK) { luaL_pushfail(s); lua_insert(s, -2); return 2; }
    if (env) { lua_pushvalue(s, 4); if (!lua_setupvalue(s, -2, 1)) lua_pop(s, 1); }
    return 1;
}

static void open_safe_libs(lua_State *s) {
    static const luaL_Reg LIBS[] = {
        {LUA_GNAME, luaopen_base}, {LUA_TABLIBNAME, luaopen_table}, {LUA_STRLIBNAME, luaopen_string},
        {LUA_MATHLIBNAME, luaopen_math}, {LUA_UTF8LIBNAME, luaopen_utf8}, {LUA_COLIBNAME, luaopen_coroutine},
        {NULL, NULL}
    };
    for (const luaL_Reg *l = LIBS; l->func; l++) { luaL_requiref(s, l->name, l->func, 1); lua_pop(s, 1); }
    static const char *const DROP[] = { "dofile", "loadfile", NULL };
    for (int i = 0; DROP[i]; i++) { lua_pushnil(s); lua_setglobal(s, DROP[i]); }
    lua_pushcfunction(s, l_safe_load); lua_setglobal(s, "load");
    lua_getglobal(s, "string"); lua_pushnil(s); lua_setfield(s, -2, "dump"); lua_pop(s, 1);
}

// Allocator for the Lua state: mods make many small, short-lived tables (arrows.get), so blocks up
// to 256 bytes come from free lists per 16-byte size class. Everything else is malloc. The state is
// only ever used by the thread that holds the arrowmods lock.
#define POOL_MAX 256
static void *pool_free[POOL_MAX / 16 + 1];
static void *pool_alloc(size_t n) {
    size_t c = (n + 15) / 16;
    void *p = pool_free[c];
    if (p) { pool_free[c] = *(void **)p; return p; }
    size_t sz = c * 16, k = 16384 / sz;
    char *b = malloc(k * sz);
    if (!b) return NULL;
    for (size_t i = 1; i < k; i++) { *(void **)(b + i * sz) = pool_free[c]; pool_free[c] = b + i * sz; }
    return b;
}
static void pool_release(void *p, size_t n) { size_t c = (n + 15) / 16; *(void **)p = pool_free[c]; pool_free[c] = p; }
static void *lua_mem(void *ud, void *p, size_t osize, size_t nsize) {
    (void)ud;
    if (!p) return !nsize ? NULL : nsize <= POOL_MAX ? pool_alloc(nsize) : malloc(nsize);
    int was = osize <= POOL_MAX;               // osize is exact when p is not NULL
    if (!nsize) { if (was) pool_release(p, osize); else free(p); return NULL; }
    if (was && nsize <= POOL_MAX && (osize + 15) / 16 == (nsize + 15) / 16) return p;
    if (!was && nsize > POOL_MAX) return realloc(p, nsize);
    void *q = nsize <= POOL_MAX ? pool_alloc(nsize) : malloc(nsize);
    if (!q) return NULL;
    memcpy(q, p, osize < nsize ? osize : nsize);
    if (was) pool_release(p, osize); else free(p);
    return q;
}
static int lua_panic(lua_State *s) { am_log("lua panic: %s", lua_tostring(s, -1)); return 0; }

static void init_state(void) {
    L = lua_newstate(lua_mem, NULL);
    if (L) lua_atpanic(L, lua_panic);
    open_safe_libs(L);
    luaL_newlib(L, API);
    for (int i = 0; i < 5; i++) lua_pushstring(L, GET_KEYS[i]);
    lua_pushcclosure(L, l_get, 5); lua_setfield(L, -2, "get");
    lua_newtable(L);                                   // arrows.types
    for (int i = 0; TYPES[i].n; i++) { lua_pushinteger(L, TYPES[i].v); lua_setfield(L, -2, TYPES[i].n); }
    lua_setfield(L, -2, "types");
    lua_newtable(L);                                   // arrows.dir[0..3] = {dx, dy}
    for (int r = 0; r < 4; r++) {
        lua_createtable(L, 2, 0);
        lua_pushinteger(L, DIRS[r][0]); lua_rawseti(L, -2, 1);
        lua_pushinteger(L, DIRS[r][1]); lua_rawseti(L, -2, 2);
        lua_rawseti(L, -2, r);
    }
    lua_setfield(L, -2, "dir");
    lua_pushinteger(L, 4); lua_setfield(L, -2, "GLOW");
    lua_pushinteger(L, AM_API_VERSION); lua_setfield(L, -2, "API");
    lua_setglobal(L, "arrows");

    // the reused arrow table: it carries no data fields; its metatable __index resolves a.x / a.powered
    // / ... and the front/back methods lazily from cur_arrow (see l_arrow_index and am_lua_tick).
    // front and back are plain fields, so calling them skips the __index call.
    lua_newtable(L);
    lua_pushcfunction(L, l_arrow_front); lua_setfield(L, -2, "front");
    lua_pushcfunction(L, l_arrow_back); lua_setfield(L, -2, "back");
    lua_newtable(L);
    lua_pushcfunction(L, l_arrow_index); lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    arrow_ref = luaL_ref(L, LUA_REGISTRYINDEX);
}

static int traceback(lua_State *s) {
    const char *m = lua_tostring(s, 1);
    luaL_traceback(s, s, m ? m : "(error object is not a string)", 1);
    return 1;
}

AM_HIDDEN void am_lua_load(const char *path, const char *dir, const char *name) {
    (void)name;
    if (!L) init_state();
    snprintf(cur_dir, sizeof cur_dir, "%s", dir);
    lua_pushcfunction(L, traceback);
    int h = lua_gettop(L);
    if (luaL_loadfilex(L, path, "t") != LUA_OK) { am_log("  error: %s", lua_tostring(L, -1)); lua_settop(L, h - 1); return; }
    // own environment: new table whose missing names come from the shared globals
    lua_newtable(L);
    lua_newtable(L);
    lua_pushglobaltable(L); lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_getglobal(L, "arrows"); lua_setfield(L, -2, "arrows");   // found without going through __index
    lua_setupvalue(L, -2, 1);
    if (lua_pcall(L, 0, 0, h) != LUA_OK) am_log("  error: %s", lua_tostring(L, -1));
    lua_settop(L, h - 1);
}

static void report(int ref, const char *what) {
    am_no_replay();
    const char *m = lua_tostring(L, -1);
    if (ref >= 0 && ref < (int)(sizeof errors / sizeof *errors)) {
        if (++errors[ref] == MAX_ERRORS) { am_log("lua %s error (disabled after %d errors): %s", what, MAX_ERRORS, m); return; }
        if (errors[ref] > MAX_ERRORS) return;
    }
    am_log("lua %s error: %s", what, m);
}
static int disabled(int ref) { return ref >= 0 && ref < (int)(sizeof errors / sizeof *errors) && errors[ref] >= MAX_ERRORS; }

AM_HIDDEN void am_lua_tick(int ref, const AmArrow *a) {
    if (!L || disabled(ref)) return;
    int top = lua_gettop(L);
    lua_pushcfunction(L, traceback);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    lua_rawgeti(L, LUA_REGISTRYINDEX, arrow_ref);
    const AmArrow *saved = cur_arrow;   // nested calls (a callback that itself ticks) restore it
    cur_arrow = a;
    if (lua_pcall(L, 1, 0, top + 1) != LUA_OK) report(ref, "tick");
    cur_arrow = saved;
    lua_settop(L, top);
}

AM_HIDDEN void am_lua_global(int ref, uint32_t tick) {
    if (!L || disabled(ref)) return;
    int top = lua_gettop(L);
    lua_pushcfunction(L, traceback);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    lua_pushinteger(L, tick);
    if (lua_pcall(L, 1, 0, top + 1) != LUA_OK) report(ref, "on_tick");
    lua_settop(L, top);
}
