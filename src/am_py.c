// am_py.c - Python bindings for arrowmods, using pocketpy (a small embeddable Python 3 in C).
// One interpreter; each mod's file runs in its own module (its globals stay in the mod).
// The `arrows` module mirrors the Lua one; its Python-side helpers live in PRELUDE below.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "am_api.h"
#include "pocketpy/pocketpy.h"

static int inited;
static char cur_dir[4096];          // folder of the mod being loaded (sprite paths are relative to it)

#define MAX_ERRORS 10
static int errors[4096];            // per callback ref: errors so far (disabled after MAX_ERRORS)

static void resolve(char *out, size_t n, const char *p) { am_mod_path(out, n, cur_dir, p); }

// ---------------------------------------------------------------- argument helpers
static int geti(py_Ref r, int *out) {
    if (py_isbool(r)) { *out = py_tobool(r); return 1; }
    if (py_isint(r)) { *out = (int)py_toint(r); return 1; }
    if (py_isfloat(r)) { *out = (int)py_tofloat(r); return 1; }
    TypeError("expected an integer, got '%t'", py_typeof(r));
    return 0;
}
static int truthy(py_Ref r) {
    if (py_isbool(r)) return py_tobool(r);
    if (py_isnone(r)) return 0;
    if (py_isint(r)) return py_toint(r) != 0;
    return 1;
}
#define ARGI(i, v) int v; if (!geti(py_arg(i), &v)) return false
#define OPTI(i, v, d) int v = (d); if (argc > (i) && !py_isnone(py_arg(i)) && !geti(py_arg(i), &v)) return false
#define NEED_CB(fn) do { if (!am_in_callback()) return RuntimeError("arrows." fn ": only inside a tick callback"); } while (0)
#define RETB(v) do { py_newbool(py_retval(), (v) ? true : false); return true; } while (0)

static py_GlobalRef arrows_mod(void) { return py_getmodule("arrows"); }

// item i of a list or tuple, or NULL
static py_Ref seq_item(py_Ref s, int i) {
    if (py_islist(s)) return i < py_list_len(s) ? py_list_getitem(s, i) : NULL;
    if (py_istuple(s)) return i < py_tuple_len(s) ? py_tuple_getitem(s, i) : NULL;
    return NULL;
}
static int seq_len(py_Ref s) { return py_islist(s) ? py_list_len(s) : py_istuple(s) ? py_tuple_len(s) : -1; }

// ---------------------------------------------------------------- load time
// { "colour": 0, "targets": [[dx,dy], ...] } -> am_rules_set
static bool rules_from_dict(int type, py_Ref d, const char *who) {
    char err[256];
    if (!py_isdict(d)) return TypeError("arrows.%s: rules must be a dict", who);
    int colour = 0;
    int r = py_dict_getitem_by_str(d, "colour");
    if (r == 0) r = py_dict_getitem_by_str(d, "color");
    if (r < 0) return false;
    if (r > 0 && !geti(py_retval(), &colour)) return false;
    r = py_dict_getitem_by_str(d, "targets");
    if (r < 0) return false;
    if (r == 0) return TypeError("arrows.%s: rules needs 'targets'", who);
    py_Ref ts = py_pushtmp(); py_assign(ts, py_retval());
    int n = seq_len(ts), tg[4][2];
    if (n < 0) { py_pop(); return TypeError("arrows.%s: targets must be a list", who); }
    if (n > 4) { py_pop(); return ValueError("a send rule has at most 4 targets"); }
    for (int i = 0; i < n; i++) {
        py_Ref t = seq_item(ts, i), a = t ? seq_item(t, 0) : NULL, b = t ? seq_item(t, 1) : NULL;
        if (!a || !b) { py_pop(); return TypeError("arrows.%s: each target is [dx, dy]", who); }
        if (!geti(a, &tg[i][0]) || !geti(b, &tg[i][1])) { py_pop(); return false; }
    }
    py_pop();
    if (!am_rules_set(type, colour, (const int (*)[2])tg, n, err, sizeof err)) return RuntimeError("arrows.%s: %s", who, err);
    return true;
}

// keep a callable alive in arrows._cbs; returns its index (the ref)
static int keep_cb(py_Ref f) {
    py_GlobalRef m = arrows_mod();
    py_ItemRef l = py_getdict(m, py_name("_cbs"));
    py_list_append(l, f);
    return py_list_len(l) - 1;
}
// callable?  pocketpy has no direct macro; accept function/nativefunc/boundmethod/type-with-__call__
static int is_callable(py_Ref f) { return !py_isnone(f) && py_callable(f); }

static bool dict_get(py_Ref d, const char *k, py_Ref *out) {   // *out = value or NULL
    int r = py_dict_getitem_by_str(d, k);
    if (r < 0) return false;
    *out = NULL;
    if (r > 0) { py_Ref t = py_pushtmp(); py_assign(t, py_retval()); *out = t; }
    return true;
}

// _define(dict) -> id. The Python wrapper arrows.define accepts keywords or one dict.
static bool f_define(int argc, py_Ref argv) {
    PY_CHECK_ARGC(1);
    py_Ref d = py_arg(0);
    if (!py_isdict(d)) return TypeError("arrows.define: expects keyword arguments or a dict");
    AmDef def = { 0, NULL, NULL, NULL, AM_GLOW_GREEN, 1, 0, AM_NOCB, AM_NOCB };
    py_Ref v, sprite = NULL, rules = NULL, tick = NULL, late = NULL;
    int base = 0;   // temporaries pushed by dict_get, popped at the end
#define GET(k, var) if (!dict_get(d, k, &var)) { py_shrink(base); return false; } if (var) base++
    GET("type", v);  if (v && !py_isnone(v) && !geti(v, &def.type)) { py_shrink(base); return false; }
    GET("key", v);   if (v && py_isstr(v)) def.key = py_tostr(v);
    GET("name", v);  if (v && py_isstr(v)) def.name = py_tostr(v);
    GET("desc", v);  if (v && py_isstr(v)) def.desc = py_tostr(v);
    GET("when", v);  if (v && py_isstr(v)) def.when = py_tostr(v);
    GET("glow", v);  if (v && !py_isnone(v)) def.glow = (py_isint(v) && !py_isbool(v)) ? (int)py_toint(v) : truthy(v) ? AM_GLOW_GREEN : 0;
    GET("toolbar", v); if (v && !py_isnone(v)) def.toolbar = truthy(v);
    GET("tick_powered", v); if (v && !py_isnone(v)) def.tick_powered = truthy(v);
    GET("sprite", sprite); GET("rules", rules); GET("tick", tick); GET("late", late);
#undef GET
    if (tick && is_callable(tick)) def.tick = (AmCb){ AM_PY, keep_cb(tick), NULL, NULL };
    if (late && is_callable(late)) def.late = (AmCb){ AM_PY, keep_cb(late), NULL, NULL };
    char err[256];
    int id = am_define(&def, err, sizeof err);
    if (!id) { py_shrink(base); return RuntimeError("arrows.define: %s", err); }
    if (sprite && py_isstr(sprite)) {
        char path[4096]; resolve(path, sizeof path, py_tostr(sprite));
        if (!am_sprite(id, path, err, sizeof err)) { py_shrink(base); return RuntimeError("arrows.define: sprite: %s", err); }
    }
    if (rules && py_isdict(rules) && !rules_from_dict(id, rules, "define")) { py_shrink(base); return false; }
    py_shrink(base);
    py_newint(py_retval(), id);
    return true;
}
static bool f_rules(int argc, py_Ref argv) {
    if (argc < 1 || argc > 2) return TypeError("arrows.rules(type, rules_or_None)");
    ARGI(0, type);
    char err[256];
    if (argc < 2 || py_isnone(py_arg(1))) {
        if (!am_rules_clear(type, err, sizeof err)) return RuntimeError("arrows.rules: %s", err);
    } else if (!rules_from_dict(type, py_arg(1), "rules")) return false;
    py_newnone(py_retval());
    return true;
}
static bool f_toolbar(int argc, py_Ref argv) {
    PY_CHECK_ARGC(1);
    int n = seq_len(py_arg(0)), t[16];
    if (n < 1 || n > 16) return RuntimeError("arrows.toolbar: a row holds 1..16 arrows");
    for (int i = 0; i < n; i++) if (!geti(seq_item(py_arg(0), i), &t[i])) return false;
    char err[256];
    if (!am_toolbar_group(t, n, err, sizeof err)) return RuntimeError("arrows.toolbar: %s", err);
    py_newnone(py_retval());
    return true;
}
static bool f_sprite(int argc, py_Ref argv) {
    PY_CHECK_ARGC(2);
    ARGI(0, type);
    if (!py_checkstr(py_arg(1))) return false;
    char path[4096], err[256]; resolve(path, sizeof path, py_tostr(py_arg(1)));
    if (!am_sprite(type, path, err, sizeof err)) return RuntimeError("arrows.sprite: %s", err);
    py_newnone(py_retval());
    return true;
}
static bool f_colour(int argc, py_Ref argv) {
    PY_CHECK_ARGC(1);
    if (!py_checkstr(py_arg(0))) return false;
    char err[256];
    int n = am_colour(py_tostr(py_arg(0)), err, sizeof err);
    if (!n) return RuntimeError("arrows.colour: %s", err);
    py_newint(py_retval(), n);
    return true;
}
static bool f_on_tick(int argc, py_Ref argv) {
    PY_CHECK_ARGC(1);
    if (!is_callable(py_arg(0))) return TypeError("arrows.on_tick: expects a function");
    if (!am_on_tick((AmCb){ AM_PY, keep_cb(py_arg(0)), NULL, NULL })) return RuntimeError("arrows.on_tick: only while the mod loads (max 64)");
    py_newnone(py_retval());
    return true;
}
static bool f_on_late(int argc, py_Ref argv) {
    PY_CHECK_ARGC(1);
    if (!is_callable(py_arg(0))) return TypeError("arrows.on_late: expects a function");
    if (!am_on_late((AmCb){ AM_PY, keep_cb(py_arg(0)), NULL, NULL })) return RuntimeError("arrows.on_late: only while the mod loads (max 64)");
    py_newnone(py_retval());
    return true;
}
static bool f_type(int argc, py_Ref argv) {
    PY_CHECK_ARGC(1);
    if (!py_checkstr(py_arg(0))) return false;
    int id = am_type_lookup(py_tostr(py_arg(0)));
    if (id) py_newint(py_retval(), id); else py_newnone(py_retval());
    return true;
}

// ---------------------------------------------------------------- map access
// _get(x, y) -> None or (type, rot, flip, signal, extra); arrows.get wraps it in a Cell
static bool f_get(int argc, py_Ref argv) {
    PY_CHECK_ARGC(2); NEED_CB("get");
    ARGI(0, x); ARGI(1, y);
    AmCell c;
    if (!am_get(x, y, &c)) { py_newnone(py_retval()); return true; }
    py_Ref t = py_newtuple(py_retval(), 5);
    py_newint(&t[0], c.type); py_newint(&t[1], c.rot); py_newbool(&t[2], c.flip ? true : false);
    py_newint(&t[3], c.signal); py_newint(&t[4], c.extra);
    return true;
}
static bool f_set(int argc, py_Ref argv) {
    if (argc < 3 || argc > 6) return TypeError("arrows.set(x, y, type, rot=0, flip=False, extra=0)");
    NEED_CB("set");
    ARGI(0, x); ARGI(1, y); ARGI(2, type); OPTI(3, rot, 0); OPTI(5, extra, 0);
    int flip = argc > 4 ? truthy(py_arg(4)) : 0;
    RETB(am_q_set(x, y, type, rot, flip, extra));
}
#define POS2(name, call) static bool f_##name(int argc, py_Ref argv) { PY_CHECK_ARGC(2); NEED_CB(#name); ARGI(0, x); ARGI(1, y); RETB(call); }
POS2(remove, am_q_remove(x, y))
POS2(send, am_q_send(x, y))
POS2(will_receive, am_will_receive(x, y))
POS2(in_bounds, am_in_bounds(x, y))
POS2(blocked, am_blocked(x, y))
POS2(claimed, am_claimed(x, y))
#define POS3(name, call) static bool f_##name(int argc, py_Ref argv) { PY_CHECK_ARGC(3); NEED_CB(#name); ARGI(0, x); ARGI(1, y); ARGI(2, v); RETB(call); }
POS3(rotate, am_q_rot(x, y, v))
POS3(extra, am_q_extra(x, y, v))
POS3(signal, am_q_signal(x, y, v))
static bool f_flip(int argc, py_Ref argv) {
    if (argc < 2 || argc > 3) return TypeError("arrows.flip(x, y, flipped=False)");
    NEED_CB("flip"); ARGI(0, x); ARGI(1, y);
    RETB(am_q_flip(x, y, argc > 2 ? truthy(py_arg(2)) : 0));
}
#define POS4(name, call) static bool f_##name(int argc, py_Ref argv) { PY_CHECK_ARGC(4); NEED_CB(#name); ARGI(0, x1); ARGI(1, y1); ARGI(2, x2); ARGI(3, y2); RETB(call); }
POS4(move, am_q_move(x1, y1, x2, y2))
POS4(swap, am_q_swap(x1, y1, x2, y2))
static bool f_tick(int argc, py_Ref argv) { (void)argc; (void)argv; py_newint(py_retval(), am_tick()); return true; }
static bool f_log(int argc, py_Ref argv) {
    PY_CHECK_ARGC(1);
    if (!py_checkstr(py_arg(0))) return false;
    am_log("[%s] %s", am_mod_name()[0] ? am_mod_name() : "py", py_tostr(py_arg(0)));
    py_newnone(py_retval());
    return true;
}

// print() goes to the log too (line buffered; pocketpy hands over pieces)
static char pbuf[2048]; static size_t plen;
static void pflush(void) { if (plen) { pbuf[plen] = 0; am_log("[%s] %s", am_mod_name()[0] ? am_mod_name() : "py", pbuf); plen = 0; } }
static void py_print_cb(const char *s) {
    for (; *s; s++) {
        if (*s == '\n') pflush();
        else if (plen < sizeof pbuf - 1) pbuf[plen++] = *s;
    }
}
static void py_flush_cb(void) {}

static const char PRELUDE[] =
"DIR = [(0, -1), (1, 0), (0, 1), (-1, 0)]\n"
"dir = DIR\n"
"GLOW = 4\n"
"API = 2\n"
"class _NS:\n"
"    pass\n"
"types = _NS()\n"
"types.NORMAL = 1\ntypes.DETECTOR = 32\ntypes.PISTON = 36\ntypes.SWAP = 37\ntypes.ROTATOR = 38\n"
"types.MIRROR = 39\ntypes.RECEIVER = 40\ntypes.SENDER = 41\ntypes.FREE_1 = 42\ntypes.FREE_2 = 43\n"
"class Cell:\n"
"    def __init__(self, t):\n"
"        self.type = t[0]\n        self.rot = t[1]\n        self.flip = t[2]\n        self.signal = t[3]\n        self.extra = t[4]\n"
"    def __repr__(self):\n"
"        return 'Cell(type=%d, rot=%d, flip=%s, signal=%d, extra=%d)' % (self.type, self.rot, self.flip, self.signal, self.extra)\n"
"class Arrow:\n"
"    def front(self, d=1):\n"
"        v = DIR[self.rot & 3]\n"
"        return (self.x + v[0] * d, self.y + v[1] * d)\n"
"    def back(self, d=1):\n"
"        v = DIR[self.rot & 3]\n"
"        return (self.x - v[0] * d, self.y - v[1] * d)\n"
"_arrow = Arrow()\n"
"_cbs = []\n"
"def front(x, y, rot, d=1):\n"
"    v = DIR[rot & 3]\n"
"    return (x + v[0] * d, y + v[1] * d)\n"
"def define(d=None, **kw):\n"
"    t = {}\n"
"    if d is not None:\n"
"        for k in d:\n"
"            t[k] = d[k]\n"
"    for k in kw:\n"
"        t[k] = kw[k]\n"
"    return _define(t)\n"
"def get(x, y):\n"
"    t = _get(x, y)\n"
"    if t is None:\n"
"        return None\n"
"    return Cell(t)\n"
"def rules(t, r=None):\n"
"    _rules(t, r)\n"
"def toolbar(row):\n"
"    _toolbar(list(row))\n"
"def type(key):\n"
"    return _type(key)\n"
"def log(*args):\n"
"    _log(' '.join([str(a) for a in args]))\n";

// ---------------------------------------------------------------- sandbox
// pocketpy is built with PK_ENABLE_OS=0 (no os.system, open, file imports, DLLs), but some modules
// are still compiled in that reach outside Python: stdc (malloc / memcpy / read and write at any
// address, i.e. arbitrary code), pickle, pkpy, importlib, and os / io if the build flag is ever
// lost. Their attributes are deleted at start-up, and so are those of every type stdc defines:
// object.__subclasses__() could otherwise still reach its pointer types' read / write methods.
// File imports are refused whatever the build flags.
typedef struct { py_Name n[512]; int count; } NameList;
static bool collect_name(py_Name name, py_Ref val, void *ctx) {
    (void)val; NameList *l = ctx;
    if (l->count < (int)(sizeof l->n / sizeof *l->n)) l->n[l->count++] = name;
    return true;
}
static int keep_name(py_Name n) {
    return n == py_name("__name__") || n == py_name("__package__") || n == py_name("__path__");
}
static int strip(py_Ref obj, int types_too) {
    NameList *l = calloc(1, sizeof *l);
    if (!l) return 0;
    if (!py_applydict(obj, collect_name, l)) { py_clearexc(NULL); free(l); return 0; }
    int ok = l->count < (int)(sizeof l->n / sizeof *l->n);
    for (int i = 0; i < l->count; i++) {
        py_Ref v = py_getdict(obj, l->n[i]);
        if (types_too && v && py_istype(v, tp_type)) ok &= strip(v, 0);
        if (!keep_name(l->n[i])) py_deldict(obj, l->n[i]);
    }
    free(l);
    return ok;
}
static char *deny_importfile(const char *path, int *size) { (void)path; if (size) *size = 0; return NULL; }
static int sandbox(void) {
    py_callbacks()->importfile = deny_importfile;
    py_callbacks()->lazyimport = NULL;
    static const char *const DENY[] = { "stdc", "os", "io", "pickle", "pkpy", "importlib", "periphery", NULL };
    int ok = 1;
    for (int i = 0; DENY[i]; i++) {
        py_GlobalRef m = py_getmodule(DENY[i]);
        if (m) ok &= strip(m, !strcmp(DENY[i], "stdc"));
    }
    if (py_getdict(py_getmodule("builtins"), py_name("open"))) { py_deldict(py_getmodule("builtins"), py_name("open")); }
    return ok;
}

static int sandbox_ok;
static void init_vm(void) {
    py_initialize();
    sandbox_ok = sandbox();
    if (!sandbox_ok) am_log("python: sandbox setup failed, Python mods are disabled");
    py_Callbacks *cb = py_callbacks();
    cb->print = py_print_cb;
    cb->flush = py_flush_cb;
    py_GlobalRef m = py_newmodule("arrows");
    py_bindfunc(m, "_define", f_define); py_bindfunc(m, "_rules", f_rules); py_bindfunc(m, "_toolbar", f_toolbar);
    py_bindfunc(m, "_get", f_get); py_bindfunc(m, "_type", f_type); py_bindfunc(m, "_log", f_log);
    py_bindfunc(m, "sprite", f_sprite); py_bindfunc(m, "colour", f_colour); py_bindfunc(m, "on_tick", f_on_tick); py_bindfunc(m, "on_late", f_on_late);
    py_bindfunc(m, "set", f_set); py_bindfunc(m, "remove", f_remove); py_bindfunc(m, "move", f_move);
    py_bindfunc(m, "swap", f_swap); py_bindfunc(m, "rotate", f_rotate); py_bindfunc(m, "flip", f_flip);
    py_bindfunc(m, "extra", f_extra); py_bindfunc(m, "signal", f_signal); py_bindfunc(m, "send", f_send);
    py_bindfunc(m, "will_receive", f_will_receive); py_bindfunc(m, "in_bounds", f_in_bounds);
    py_bindfunc(m, "blocked", f_blocked); py_bindfunc(m, "claimed", f_claimed); py_bindfunc(m, "tick", f_tick);
    if (!py_exec(PRELUDE, "<arrows>", EXEC_MODE, m)) { char *e = py_formatexc(); am_log("python prelude error: %s", e ? e : "?"); free(e); py_clearexc(NULL); }
    inited = 1;
}

// ---------------------------------------------------------------- loading and callbacks
static void log_exc(const char *prefix) {
    char *e = py_formatexc();
    am_log("%s%s", prefix, e ? e : "(unknown error)");
    free(e);
    py_clearexc(NULL);
}

AM_HIDDEN void am_py_load(const char *path, const char *dir, const char *name) {
    if (!inited) init_vm();
    if (!sandbox_ok) { am_log("  error: Python mods are disabled (sandbox setup failed)"); return; }
    snprintf(cur_dir, sizeof cur_dir, "%s", dir);
    FILE *f = fopen(path, "rb");
    if (!f) { am_log("  error: cannot open %s", path); return; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char *src = malloc((size_t)n + 1);
    if (!src || fread(src, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(src); am_log("  error: cannot read %s", path); return; }
    fclose(f); src[n] = 0;
    char modname[160] = "mod_";
    size_t k = 4;
    for (const char *p = name; *p && k < sizeof modname - 1; p++) modname[k++] = ((*p >= '0' && *p <= '9') || ((*p | 32) >= 'a' && (*p | 32) <= 'z')) ? *p : '_';
    modname[k] = 0;
    py_GlobalRef mod = py_newmodule(modname);
    py_setdict(mod, py_name("arrows"), arrows_mod());
    if (!py_exec(src, path, EXEC_MODE, mod)) log_exc("  error: ");
    pflush();
    free(src);
}

static int disabled(int ref) { return ref >= 0 && ref < (int)(sizeof errors / sizeof *errors) && errors[ref] >= MAX_ERRORS; }
static void report(int ref, const char *what) {
    char *e = py_formatexc();
    const char *m = e ? e : "(unknown error)";
    if (ref >= 0 && ref < (int)(sizeof errors / sizeof *errors)) {
        if (++errors[ref] == MAX_ERRORS) am_log("python %s error (disabled after %d errors): %s", what, MAX_ERRORS, m);
        else if (errors[ref] < MAX_ERRORS) am_log("python %s error: %s", what, m);
    } else am_log("python %s error: %s", what, m);
    free(e);
    py_clearexc(NULL);
}

static py_Ref get_cb(int ref) {
    py_GlobalRef m = arrows_mod();
    py_ItemRef l = m ? py_getdict(m, py_name("_cbs")) : NULL;
    if (!l || ref < 0 || ref >= py_list_len(l)) return NULL;
    return py_list_getitem(l, ref);
}

#define SETI(o, k, v) do { py_newint(py_r1(), (v)); py_setdict((o), py_name(k), py_r1()); } while (0)
AM_HIDDEN void am_py_tick(int ref, const AmArrow *a) {
    if (!inited || disabled(ref)) return;
    py_Ref f = get_cb(ref);
    py_ItemRef o = py_getdict(arrows_mod(), py_name("_arrow"));
    if (!f || !o) return;
    py_assign(py_r0(), o);
    SETI(py_r0(), "x", a->x); SETI(py_r0(), "y", a->y); SETI(py_r0(), "type", a->type); SETI(py_r0(), "rot", a->rot);
    SETI(py_r0(), "extra", a->extra); SETI(py_r0(), "signal", a->signal); SETI(py_r0(), "tick", a->tick); SETI(py_r0(), "inputs", a->inputs);
    py_newbool(py_r1(), a->flip ? true : false); py_setdict(py_r0(), py_name("flip"), py_r1());
    py_newbool(py_r1(), a->powered ? true : false); py_setdict(py_r0(), py_name("powered"), py_r1());
    py_newbool(py_r1(), a->hit ? true : false); py_setdict(py_r0(), py_name("hit"), py_r1());
    if (!py_call(f, 1, py_r0())) report(ref, "tick");
    pflush();
}

AM_HIDDEN void am_py_global(int ref, uint32_t tick) {
    if (!inited || disabled(ref)) return;
    py_Ref f = get_cb(ref);
    if (!f) return;
    py_newint(py_r0(), tick);
    if (!py_call(f, 1, py_r0())) report(ref, "on_tick");
    pflush();
}
