// am_js.c - JavaScript (QuickJS-ng) bindings for arrowmods. Same API as the Lua side:
// a global `arrows` object. Each mod file runs inside its own function scope.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "am_api.h"
#include "quickjs.h"

static JSRuntime *rt;
static JSContext *ctx;
static char cur_dir[4096];
static JSValue arrow_obj;                 // reused object passed to tick callbacks

#define MAX_CBS 1024
#define MAX_ERRORS 10
static JSValue cbs[MAX_CBS]; static int ncbs; static int errors[MAX_CBS];

static int add_cb(JSValueConst f) {
    if (ncbs >= MAX_CBS) return -1;
    cbs[ncbs] = JS_DupValue(ctx, f);
    return ncbs++;
}

static void resolve(char *out, size_t n, const char *p) { am_mod_path(out, n, cur_dir, p); }

static int argi(JSContext *c, int argc, JSValueConst *argv, int i, int def, int *out) {
    if (i >= argc || JS_IsUndefined(argv[i])) { *out = def; return 0; }
    int32_t v;
    if (JS_ToInt32(c, &v, argv[i])) return -1;
    *out = v;
    return 0;
}
static int argb(JSContext *c, int argc, JSValueConst *argv, int i) {
    return i < argc && JS_ToBool(c, argv[i]) > 0;
}
#define INT(i, def, var) int var; if (argi(c, argc, argv, i, def, &var)) return JS_EXCEPTION
#define NEED_CB(fn) if (!am_in_callback()) return JS_ThrowTypeError(c, "arrows." fn ": only inside a tick callback")

// ---------------------------------------------------------------- load time
static int get_int_prop(JSContext *c, JSValueConst o, const char *k, int def, int *out) {
    JSValue v = JS_GetPropertyStr(c, o, k);
    int r = 0;
    if (JS_IsUndefined(v) || JS_IsNull(v)) *out = def;
    else { int32_t x; r = JS_ToInt32(c, &x, v); *out = x; }
    JS_FreeValue(c, v);
    return r;
}
static int get_bool_prop(JSContext *c, JSValueConst o, const char *k, int def) {
    JSValue v = JS_GetPropertyStr(c, o, k);
    int r = (JS_IsUndefined(v) || JS_IsNull(v)) ? def : JS_ToBool(c, v) > 0;
    JS_FreeValue(c, v);
    return r;
}

static const char *str_prop(JSContext *c, JSValueConst o, const char *k) {   // free with JS_FreeCString
    JSValue v = JS_GetPropertyStr(c, o, k);
    const char *s = JS_IsString(v) ? JS_ToCString(c, v) : NULL;
    JS_FreeValue(c, v);
    return s;
}
static AmCb fn_prop(JSContext *c, JSValueConst o, const char *k) {
    JSValue v = JS_GetPropertyStr(c, o, k);
    AmCb cb = AM_NOCB;
    if (JS_IsFunction(c, v)) { int ref = add_cb(v); if (ref >= 0) cb = (AmCb){ AM_JS, ref, NULL, NULL }; }
    JS_FreeValue(c, v);
    return cb;
}
// { colour: 0, targets: [[dx,dy], ...] }
static int rules_from_obj(JSContext *c, int type, JSValueConst o, char *err, size_t errn) {
    int colour;
    JSValue cv = JS_GetPropertyStr(c, o, "colour");
    if (JS_IsUndefined(cv)) { JS_FreeValue(c, cv); cv = JS_GetPropertyStr(c, o, "color"); }
    int32_t x = 0; if (!JS_IsUndefined(cv)) JS_ToInt32(c, &x, cv);
    colour = x; JS_FreeValue(c, cv);
    JSValue t = JS_GetPropertyStr(c, o, "targets");
    int64_t n = 0;
    if (!JS_IsArray(t) || JS_GetLength(c, t, &n) || n > 4) { JS_FreeValue(c, t); snprintf(err, errn, "targets must be an array of up to 4 [dx, dy] pairs"); return 0; }
    int tg[4][2];
    for (int i = 0; i < n; i++) {
        JSValue p = JS_GetPropertyUint32(c, t, (uint32_t)i);
        JSValue a = JS_GetPropertyUint32(c, p, 0), b = JS_GetPropertyUint32(c, p, 1);
        int32_t dx = 0, dy = 0; JS_ToInt32(c, &dx, a); JS_ToInt32(c, &dy, b);
        tg[i][0] = dx; tg[i][1] = dy;
        JS_FreeValue(c, a); JS_FreeValue(c, b); JS_FreeValue(c, p);
    }
    JS_FreeValue(c, t);
    return am_rules_set(type, colour, (const int (*)[2])tg, (int)n, err, errn);
}

static JSValue j_define(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !JS_IsObject(argv[0])) return JS_ThrowTypeError(c, "arrows.define: expects an object");
    JSValueConst o = argv[0];
    AmDef d = { 0, NULL, NULL, NULL, AM_GLOW_GREEN, 1, 0, AM_NOCB, AM_NOCB };
    if (get_int_prop(c, o, "type", 0, &d.type)) return JS_EXCEPTION;
    const char *key = str_prop(c, o, "key"), *name = str_prop(c, o, "name"), *desc = str_prop(c, o, "desc");
    const char *when = str_prop(c, o, "when");
    d.key = key; d.name = name; d.desc = desc; d.when = when;
    {
        JSValue gv = JS_GetPropertyStr(c, o, "glow");
        if (JS_IsNumber(gv)) { int32_t g = 0; JS_ToInt32(c, &g, gv); d.glow = g; }
        else if (!JS_IsUndefined(gv)) d.glow = JS_ToBool(c, gv) ? AM_GLOW_GREEN : 0;
        JS_FreeValue(c, gv);
    }
    d.toolbar = get_bool_prop(c, o, "toolbar", 1);
    d.tick_powered = get_bool_prop(c, o, "tick_powered", 0);
    d.tick = fn_prop(c, o, "tick");
    d.late = fn_prop(c, o, "late");
    char err[256];
    int id = am_define(&d, err, sizeof err);
    if (key) JS_FreeCString(c, key);
    if (name) JS_FreeCString(c, name);
    if (desc) JS_FreeCString(c, desc);
    if (when) JS_FreeCString(c, when);
    if (!id) return JS_ThrowTypeError(c, "arrows.define: %s", err);
    d.type = id;
    JSValue sp = JS_GetPropertyStr(c, o, "sprite");
    if (JS_IsString(sp)) {
        const char *s = JS_ToCString(c, sp);
        char path[4096]; resolve(path, sizeof path, s);
        JS_FreeCString(c, s);
        if (!am_sprite(d.type, path, err, sizeof err)) { JS_FreeValue(c, sp); return JS_ThrowTypeError(c, "arrows.define: sprite: %s", err); }
    }
    JS_FreeValue(c, sp);
    JSValue ru = JS_GetPropertyStr(c, o, "rules");
    if (JS_IsObject(ru) && !rules_from_obj(c, d.type, ru, err, sizeof err)) { JS_FreeValue(c, ru); return JS_ThrowTypeError(c, "arrows.define: rules: %s", err); }
    JS_FreeValue(c, ru);
    return JS_NewInt32(c, id);
}
static JSValue j_rules(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    INT(0, 0, type);
    char err[256];
    if (argc < 2 || JS_IsNull(argv[1]) || JS_IsUndefined(argv[1])) {
        if (!am_rules_clear(type, err, sizeof err)) return JS_ThrowTypeError(c, "arrows.rules: %s", err);
        return JS_UNDEFINED;
    }
    if (!rules_from_obj(c, type, argv[1], err, sizeof err)) return JS_ThrowTypeError(c, "arrows.rules: %s", err);
    return JS_UNDEFINED;
}
static JSValue j_toolbar(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int64_t n = 0;
    if (argc < 1 || !JS_IsArray(argv[0]) || JS_GetLength(c, argv[0], &n) || n < 1 || n > 16)
        return JS_ThrowTypeError(c, "arrows.toolbar: expects an array of 1..16 arrow types");
    int t[16];
    for (int i = 0; i < n; i++) {
        JSValue v = JS_GetPropertyUint32(c, argv[0], (uint32_t)i);
        int32_t x = 0; JS_ToInt32(c, &x, v); JS_FreeValue(c, v); t[i] = x;
    }
    char err[256];
    if (!am_toolbar_group(t, (int)n, err, sizeof err)) return JS_ThrowTypeError(c, "arrows.toolbar: %s", err);
    return JS_UNDEFINED;
}
static JSValue j_sprite(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    INT(0, 0, type);
    if (argc < 2 || !JS_IsString(argv[1])) return JS_ThrowTypeError(c, "arrows.sprite(type, file)");
    const char *s = JS_ToCString(c, argv[1]);
    char path[4096], err[256]; resolve(path, sizeof path, s);
    JS_FreeCString(c, s);
    if (!am_sprite(type, path, err, sizeof err)) return JS_ThrowTypeError(c, "arrows.sprite: %s", err);
    return JS_UNDEFINED;
}
static JSValue j_colour(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !JS_IsString(argv[0])) return JS_ThrowTypeError(c, "arrows.colour(name)");
    const char *s = JS_ToCString(c, argv[0]);
    char err[256];
    int n = am_colour(s, err, sizeof err);
    JS_FreeCString(c, s);
    if (!n) return JS_ThrowTypeError(c, "arrows.colour: %s", err);
    return JS_NewInt32(c, n);
}
static JSValue j_on_tick(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !JS_IsFunction(c, argv[0])) return JS_ThrowTypeError(c, "arrows.onTick: expects a function");
    int ref = add_cb(argv[0]);
    if (ref < 0 || !am_on_tick((AmCb){ AM_JS, ref, NULL, NULL })) return JS_ThrowTypeError(c, "arrows.onTick: only while the mod loads (max 64)");
    return JS_UNDEFINED;
}
static JSValue j_on_late(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !JS_IsFunction(c, argv[0])) return JS_ThrowTypeError(c, "arrows.onLate: expects a function");
    int ref = add_cb(argv[0]);
    if (ref < 0 || !am_on_late((AmCb){ AM_JS, ref, NULL, NULL })) return JS_ThrowTypeError(c, "arrows.onLate: only while the mod loads (max 64)");
    return JS_UNDEFINED;
}
static JSValue j_type(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !JS_IsString(argv[0])) return JS_ThrowTypeError(c, "arrows.type(\"mod:key\")");
    const char *k = JS_ToCString(c, argv[0]);
    int id = am_type_lookup(k);
    JS_FreeCString(c, k);
    return id ? JS_NewInt32(c, id) : JS_NULL;
}

// ---------------------------------------------------------------- map access
static JSValue j_get(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; NEED_CB("get");
    INT(0, 0, x); INT(1, 0, y);
    AmCell k;
    if (!am_get(x, y, &k)) return JS_NULL;
    JSValue o = JS_NewObject(c);
    JS_SetPropertyStr(c, o, "type", JS_NewInt32(c, k.type));
    JS_SetPropertyStr(c, o, "rot", JS_NewInt32(c, k.rot));
    JS_SetPropertyStr(c, o, "flip", JS_NewBool(c, k.flip));
    JS_SetPropertyStr(c, o, "signal", JS_NewInt32(c, k.signal));
    JS_SetPropertyStr(c, o, "extra", JS_NewInt32(c, k.extra));
    return o;
}
static JSValue j_set(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; NEED_CB("set");
    INT(0, 0, x); INT(1, 0, y); INT(2, 0, type); INT(3, 0, rot); INT(5, 0, extra);
    return JS_NewBool(c, am_q_set(x, y, type, rot, argb(c, argc, argv, 4), extra));
}
static JSValue j_remove(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; NEED_CB("remove"); INT(0, 0, x); INT(1, 0, y); return JS_NewBool(c, am_q_remove(x, y));
}
static JSValue j_move(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; NEED_CB("move"); INT(0, 0, x1); INT(1, 0, y1); INT(2, 0, x2); INT(3, 0, y2); return JS_NewBool(c, am_q_move(x1, y1, x2, y2));
}
static JSValue j_swap(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; NEED_CB("swap"); INT(0, 0, x1); INT(1, 0, y1); INT(2, 0, x2); INT(3, 0, y2); return JS_NewBool(c, am_q_swap(x1, y1, x2, y2));
}
static JSValue j_rotate(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; NEED_CB("rotate"); INT(0, 0, x); INT(1, 0, y); INT(2, 0, r); return JS_NewBool(c, am_q_rot(x, y, r));
}
static JSValue j_flip(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; NEED_CB("flip"); INT(0, 0, x); INT(1, 0, y); return JS_NewBool(c, am_q_flip(x, y, argb(c, argc, argv, 2)));
}
static JSValue j_extra(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; NEED_CB("extra"); INT(0, 0, x); INT(1, 0, y); INT(2, 0, v); return JS_NewBool(c, am_q_extra(x, y, v));
}
static JSValue j_signal(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; NEED_CB("signal"); INT(0, 0, x); INT(1, 0, y); INT(2, 0, v); return JS_NewBool(c, am_q_signal(x, y, v));
}
static JSValue j_send(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; NEED_CB("send"); INT(0, 0, x); INT(1, 0, y); return JS_NewBool(c, am_q_send(x, y));
}
static JSValue j_blocked(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; NEED_CB("blocked"); INT(0, 0, x); INT(1, 0, y); return JS_NewBool(c, am_blocked(x, y));
}
static JSValue j_claimed(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; NEED_CB("claimed"); INT(0, 0, x); INT(1, 0, y); return JS_NewBool(c, am_claimed(x, y));
}
static JSValue j_will_receive(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; NEED_CB("willReceive"); INT(0, 0, x); INT(1, 0, y); return JS_NewBool(c, am_will_receive(x, y));
}
static JSValue j_in_bounds(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; NEED_CB("inBounds"); INT(0, 0, x); INT(1, 0, y); return JS_NewBool(c, am_in_bounds(x, y));
}
static JSValue j_tick(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv; return JS_NewInt64(c, am_tick());
}
static const int DIRS[4][2] = { {0,-1}, {1,0}, {0,1}, {-1,0} };
static JSValue pair(JSContext *c, int x, int y) {
    JSValue a = JS_NewArray(c);
    JS_SetPropertyUint32(c, a, 0, JS_NewInt32(c, x));
    JS_SetPropertyUint32(c, a, 1, JS_NewInt32(c, y));
    return a;
}
// arrows.front(x, y, rot, dist = 1) -> [x, y]
static JSValue j_front(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; INT(0, 0, x); INT(1, 0, y); INT(2, 0, r); INT(3, 1, d);
    r &= 3; return pair(c, x + DIRS[r][0] * d, y + DIRS[r][1] * d);
}
// a.front(dist = 1) / a.back(dist = 1) on the arrow object
static JSValue arrow_step(JSContext *c, JSValueConst self, int argc, JSValueConst *argv, int sign) {
    int32_t x = 0, y = 0, r = 0;
    JSValue vx = JS_GetPropertyStr(c, self, "x"), vy = JS_GetPropertyStr(c, self, "y"), vr = JS_GetPropertyStr(c, self, "rot");
    JS_ToInt32(c, &x, vx); JS_ToInt32(c, &y, vy); JS_ToInt32(c, &r, vr);
    JS_FreeValue(c, vx); JS_FreeValue(c, vy); JS_FreeValue(c, vr);
    INT(0, 1, d);
    r &= 3; return pair(c, x + sign * DIRS[r][0] * d, y + sign * DIRS[r][1] * d);
}
static JSValue j_arrow_front(JSContext *c, JSValueConst self, int argc, JSValueConst *argv) { return arrow_step(c, self, argc, argv, 1); }
static JSValue j_arrow_back(JSContext *c, JSValueConst self, int argc, JSValueConst *argv) { return arrow_step(c, self, argc, argv, -1); }

static JSValue j_log(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    char buf[1024]; size_t len = 0; buf[0] = 0;
    for (int i = 0; i < argc && len < sizeof buf - 2; i++) {
        const char *s = JS_ToCString(c, argv[i]);
        if (!s) return JS_EXCEPTION;
        len += (size_t)snprintf(buf + len, sizeof buf - len, "%s%s", i ? " " : "", s);
        JS_FreeCString(c, s);
    }
    am_log("[%s] %s", am_mod_name()[0] ? am_mod_name() : "js", buf);
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry API[] = {
    JS_CFUNC_DEF("define", 1, j_define), JS_CFUNC_DEF("rules", 2, j_rules), JS_CFUNC_DEF("toolbar", 1, j_toolbar),
    JS_CFUNC_DEF("sprite", 2, j_sprite), JS_CFUNC_DEF("colour", 1, j_colour), JS_CFUNC_DEF("onTick", 1, j_on_tick), JS_CFUNC_DEF("on_tick", 1, j_on_tick),
    JS_CFUNC_DEF("onLate", 1, j_on_late), JS_CFUNC_DEF("on_late", 1, j_on_late), JS_CFUNC_DEF("type", 1, j_type),
    JS_CFUNC_DEF("move", 4, j_move), JS_CFUNC_DEF("swap", 4, j_swap),
    JS_CFUNC_DEF("blocked", 2, j_blocked), JS_CFUNC_DEF("claimed", 2, j_claimed),
    JS_CFUNC_DEF("get", 2, j_get), JS_CFUNC_DEF("set", 6, j_set), JS_CFUNC_DEF("remove", 2, j_remove),
    JS_CFUNC_DEF("rotate", 3, j_rotate), JS_CFUNC_DEF("flip", 3, j_flip), JS_CFUNC_DEF("extra", 3, j_extra),
    JS_CFUNC_DEF("signal", 3, j_signal), JS_CFUNC_DEF("send", 2, j_send),
    JS_CFUNC_DEF("willReceive", 2, j_will_receive), JS_CFUNC_DEF("will_receive", 2, j_will_receive),
    JS_CFUNC_DEF("inBounds", 2, j_in_bounds), JS_CFUNC_DEF("in_bounds", 2, j_in_bounds),
    JS_CFUNC_DEF("tick", 0, j_tick), JS_CFUNC_DEF("front", 4, j_front), JS_CFUNC_DEF("log", 1, j_log),
};

static void init_ctx(void) {
    rt = JS_NewRuntime();
    JS_SetMemoryLimit(rt, 256u << 20);
    JS_SetMaxStackSize(rt, 1u << 20);
    ctx = JS_NewContext(rt);
    JSValue g = JS_GetGlobalObject(ctx);
    JSValue a = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, a, API, (int)(sizeof API / sizeof *API));
    JSValue types = JS_NewObject(ctx);
    static const struct { const char *n; int v; } T[] = {
        {"NORMAL", 1}, {"DETECTOR", 32}, {"PISTON", 36}, {"SWAP", 37}, {"ROTATOR", 38}, {"MIRROR", 39},
        {"RECEIVER", 40}, {"SENDER", 41}, {"FREE_1", 42}, {"FREE_2", 43}, {NULL, 0} };
    for (int i = 0; T[i].n; i++) JS_SetPropertyStr(ctx, types, T[i].n, JS_NewInt32(ctx, T[i].v));
    JS_SetPropertyStr(ctx, a, "types", types);
    JSValue dir = JS_NewArray(ctx);
    for (int r = 0; r < 4; r++) JS_SetPropertyUint32(ctx, dir, (uint32_t)r, pair(ctx, DIRS[r][0], DIRS[r][1]));
    JS_SetPropertyStr(ctx, a, "dir", dir);
    JS_SetPropertyStr(ctx, a, "GLOW", JS_NewInt32(ctx, 4));
    JS_SetPropertyStr(ctx, a, "API", JS_NewInt32(ctx, AM_API_VERSION));
    JS_SetPropertyStr(ctx, g, "arrows", a);
    // console.log -> arrows.log
    JSValue con = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, con, "log", JS_NewCFunction(ctx, j_log, "log", 1));
    JS_SetPropertyStr(ctx, g, "console", con);
    JS_FreeValue(ctx, g);

    arrow_obj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, arrow_obj, "front", JS_NewCFunction(ctx, j_arrow_front, "front", 1));
    JS_SetPropertyStr(ctx, arrow_obj, "back", JS_NewCFunction(ctx, j_arrow_back, "back", 1));
}

static void log_exception(const char *what, int ref) {
    JSValue e = JS_GetException(ctx);
    const char *m = JS_ToCString(ctx, e);
    const char *stack = NULL;
    JSValue st = JS_UNDEFINED;
    if (JS_IsError(e)) { st = JS_GetPropertyStr(ctx, e, "stack"); if (JS_IsString(st)) stack = JS_ToCString(ctx, st); }
    if (ref >= 0 && ref < MAX_CBS) {
        errors[ref]++;
        if (errors[ref] <= MAX_ERRORS)
            am_log("js %s error%s: %s%s%s", what, errors[ref] == MAX_ERRORS ? " (disabled after 10 errors)" : "",
                   m ? m : "?", stack ? "\n" : "", stack ? stack : "");
    } else am_log("js %s error: %s%s%s", what, m ? m : "?", stack ? "\n" : "", stack ? stack : "");
    if (stack) JS_FreeCString(ctx, stack);
    JS_FreeValue(ctx, st);
    if (m) JS_FreeCString(ctx, m);
    JS_FreeValue(ctx, e);
}

AM_HIDDEN void am_js_load(const char *path, const char *dir, const char *name) {
    (void)name;
    if (!ctx) init_ctx();
    snprintf(cur_dir, sizeof cur_dir, "%s", dir);
    FILE *f = fopen(path, "rb");
    if (!f) { am_log("  error: cannot open %s", path); return; }
    fseek(f, 0, SEEK_END); long len = ftell(f); fseek(f, 0, SEEK_SET);
    static const char pre[] = "(function(){\"use strict\";", post[] = "\n})();";
    char *src = malloc((size_t)len + sizeof pre + sizeof post);
    if (!src) { fclose(f); return; }
    memcpy(src, pre, sizeof pre - 1);
    size_t got = fread(src + sizeof pre - 1, 1, (size_t)len, f);
    fclose(f);
    memcpy(src + sizeof pre - 1 + got, post, sizeof post);
    JSValue r = JS_Eval(ctx, src, strlen(src), path, JS_EVAL_TYPE_GLOBAL);
    free(src);
    if (JS_IsException(r)) log_exception("load", -1);
    JS_FreeValue(ctx, r);
}

static void call(int ref, JSValueConst arg, const char *what) {
    if (!ctx || ref < 0 || ref >= ncbs || errors[ref] >= MAX_ERRORS) return;
    JSValue r = JS_Call(ctx, cbs[ref], JS_UNDEFINED, 1, &arg);
    if (JS_IsException(r)) log_exception(what, ref);
    JS_FreeValue(ctx, r);
}

AM_HIDDEN void am_js_tick(int ref, const AmArrow *a) {
    if (!ctx) return;
    JSValue o = arrow_obj;
    JS_SetPropertyStr(ctx, o, "x", JS_NewInt32(ctx, a->x));
    JS_SetPropertyStr(ctx, o, "y", JS_NewInt32(ctx, a->y));
    JS_SetPropertyStr(ctx, o, "type", JS_NewInt32(ctx, a->type));
    JS_SetPropertyStr(ctx, o, "rot", JS_NewInt32(ctx, a->rot));
    JS_SetPropertyStr(ctx, o, "flip", JS_NewBool(ctx, a->flip));
    JS_SetPropertyStr(ctx, o, "extra", JS_NewInt32(ctx, a->extra));
    JS_SetPropertyStr(ctx, o, "signal", JS_NewInt32(ctx, a->signal));
    JS_SetPropertyStr(ctx, o, "powered", JS_NewBool(ctx, a->powered));
    JS_SetPropertyStr(ctx, o, "hit", JS_NewBool(ctx, a->hit));
    JS_SetPropertyStr(ctx, o, "inputs", JS_NewInt32(ctx, a->inputs));
    JS_SetPropertyStr(ctx, o, "tick", JS_NewInt64(ctx, a->tick));
    call(ref, o, "tick");
}

AM_HIDDEN void am_js_global(int ref, uint32_t tick) {
    if (!ctx) return;
    JSValue t = JS_NewInt64(ctx, tick);
    call(ref, t, "onTick");
}
