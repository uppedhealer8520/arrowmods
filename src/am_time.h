// am_time.h - timing the real game (included by arrowmods.c). Off unless there is an arrowmods.timing
// file next to the library or env var ARROWMODS_TIMING=1; nothing below is hooked otherwise.
//
// Every 5 seconds the log gets one line with where a simulation step's time went. A step is the game's
// update_simulation_once_with_history: the tick (with the mods' work), and what the game keeps for undo
// and stepping back. The time between two steps is drawing, input and waiting.
enum { TM_STEP, TM_SNAP, TM_PREDICT, TM_BACK, TM_UNDO, TM_COLLECT, TM_MERGE, TM_COUNT };
static const struct { int fn; const char *name; } TM[TM_COUNT] = {
    { F_SIMSTEP, "simulation step" }, { F_MAPSNAP, "map snapshot" }, { F_PREDICT, "signal prediction" }, { F_BACKHIST, "step back history" },
    { F_UNDOHIST, "undo history" }, { F_CHANGES, "undo history: changes" }, { F_UNDOREC, "undo history: record" },
};
static int tm_on;
static fn6 tm_orig[TM_COUNT];
static uint64_t tm_ns[TM_COUNT], tm_game, tm_mods, tm_edits, tm_fast, tm_steps, tm_t0, tm_gap, tm_end;
static int tm_depth, tm_predicting;            // inside a step; inside the prediction, which may tick a copy of the map

static void tm_report(uint64_t now) {
    double s = (now - tm_t0) / 1e9, n = tm_steps * 1000.0;
    #define US(v) ((v) / n)
    uint64_t known = tm_game + tm_mods + tm_ns[TM_SNAP] + tm_ns[TM_PREDICT] + tm_ns[TM_BACK] + tm_ns[TM_UNDO];
    logf_("timing: %.0f steps/s, %.0f frames/s, %.0f mod edits per step (%.0f fast) | us per step: total %.0f = game tick %.0f + mods %.0f + map snapshot %.0f + "
          "prediction %.0f + step back history %.0f + undo history %.0f (changes %.0f, record %.0f) + rest %.0f | between steps %.0f\n",
          tm_steps / s, tm_frames / s, (double)tm_edits / tm_steps, (double)tm_fast / tm_steps, US(tm_ns[TM_STEP]), US(tm_game), US(tm_mods), US(tm_ns[TM_SNAP]),
          US(tm_ns[TM_PREDICT]), US(tm_ns[TM_BACK]), US(tm_ns[TM_UNDO]), US(tm_ns[TM_COLLECT]), US(tm_ns[TM_MERGE]),
          US(tm_ns[TM_STEP] > known ? tm_ns[TM_STEP] - known : 0), US(tm_gap));
    #undef US
    memset(tm_ns, 0, sizeof tm_ns);
    tm_game = tm_mods = tm_edits = tm_fast = tm_steps = tm_frames = tm_gap = 0; tm_t0 = now;
}
static void *tm_step(void *a, void *b, void *c, void *d, void *e, void *f) {
    uint64_t t = now_ns();
    if (!tm_t0 || t - tm_end > 1000000000ull) {            // the first step, or the first after a pause: start over
        memset(tm_ns, 0, sizeof tm_ns);
        tm_game = tm_mods = tm_edits = tm_fast = tm_steps = tm_frames = tm_gap = 0; tm_t0 = t;
    } else tm_gap += t - tm_end;
    tm_depth++;
    uint64_t ed = edits_total, fa = fast_done;
    void *r = tm_orig[TM_STEP](a, b, c, d, e, f);
    tm_depth--;
    tm_end = now_ns(); tm_ns[TM_STEP] += tm_end - t; tm_steps++; tm_edits += edits_total - ed; tm_fast += fast_done - fa;
    if (tm_end - tm_t0 > 5000000000ull) tm_report(tm_end);
    return r;
}
static void *tm_part(int i, void *a, void *b, void *c, void *d, void *e, void *f) {
    if (!tm_depth) return tm_orig[i](a, b, c, d, e, f);    // also used outside a step (saving, tools)
    uint64_t t = now_ns();
    tm_predicting += i == TM_PREDICT;
    void *r = tm_orig[i](a, b, c, d, e, f);
    tm_predicting -= i == TM_PREDICT;
    tm_ns[i] += now_ns() - t;
    return r;
}
#define TM_PART(i) static void *tm_hk##i(void *a, void *b, void *c, void *d, void *e, void *f) { return tm_part(i, a, b, c, d, e, f); }
TM_PART(1) TM_PART(2) TM_PART(3) TM_PART(4) TM_PART(5) TM_PART(6)
static void tm_install(void) {
    if (!tm_on) return;
    void *const hk[TM_COUNT] = { (void *)tm_step, (void *)tm_hk1, (void *)tm_hk2, (void *)tm_hk3, (void *)tm_hk4, (void *)tm_hk5, (void *)tm_hk6 };
    int ok = 1;
    // the step last: the others only count inside it
    for (int i = TM_COUNT - 1; i >= 0; i--) ok &= (tm_orig[i] = (fn6)hook(TM[i].fn, hk[i], TM[i].name)) != NULL;
    logf_(ok ? "timing is on\n" : "timing: not all parts could be hooked\n");
}
