// am_replay.h - loop replay (included by arrowmods.c).
//
// Many machines repeat: after some ticks the map is exactly where it was before. Once the mods' work
// repeats, one lap is recorded: per tick, what the mod callbacks could see and what they did. While
// the machine keeps going round, that tick's edits are queued from the recording instead of being
// worked out again. The game's own tick always runs, and the edits go through apply_edits as usual.
//
// A recorded tick is only used when everything its callbacks read is the same as when it was recorded:
// every chunk they looked at, the arrow list and its order, signals sent or clicked in, locked
// cells, projectile hits, blocked cells, and the mods' memory (arrows.memory). That is checked on every tick, by a
// 128-bit checksum. Anything else (an edit, a click, another signal) runs the callbacks as usual.
//
// Only types defined with replay = true take part: one callback of any other type, any
// on_tick/on_late hook (unless tied to a type that is not on the map), a.tick, arrows.tick or arrows.log, and the tick is never recorded.
#include <emmintrin.h>

typedef struct { void *p; size_t n, cap; } Vec;
static size_t rp_bytes; static int rp_bad;           // rp_bad: this recording cannot be used
static void *vec_add(Vec *v, size_t k, size_t sz) {  // room for k more elements, or NULL
    if (v->n + k > v->cap) {
        size_t cap = v->cap ? v->cap * 2 : 16; while (cap < v->n + k) cap *= 2;
        void *p = realloc(v->p, cap * sz);
        if (!p) { rp_bad = 1; return NULL; }
        rp_bytes += (cap - v->cap) * sz; v->p = p; v->cap = cap;
    }
    void *r = (char *)v->p + v->n * sz; v->n += k; return r;
}
#define VADD(v, T) ((T *)vec_add(&(v), 1, sizeof(T)))
#define VAT(v, T) ((T *)(v).p)

// ---- checksum of one chunk's 256 cell records (3072 bytes)
#define CELL_BYTES 3072
static uint64_t rp_key[CELL_BYTES / 8];
static H2 chunk_sum(void *map, int32_t cx, int32_t cy) {
    const uint8_t *c = chunk_at(map, cx, cy);
    uint64_t at = ((uint64_t)(uint32_t)cx << 32) | (uint32_t)cy;
    if (!c || *(const int64_t *)(c + CH_BORROW) != 0) return h2_of(at, 1, 0);   // reads as empty
    if (!rp_key[0]) for (size_t i = 0; i < CELL_BYTES / 8; i++) rp_key[i] = mix64((i + 1) * 0x9E3779B97F4A7C15ull);
    const __m128i *d = (const __m128i *)(c + CH_CELLS), *k = (const __m128i *)rp_key;
    __m128i s[4] = { _mm_setzero_si128(), _mm_setzero_si128(), _mm_setzero_si128(), _mm_setzero_si128() };
    for (size_t i = 0; i < CELL_BYTES / 16; i += 4)
        for (int j = 0; j < 4; j++) {
            __m128i v = _mm_loadu_si128(d + i + j), x = _mm_xor_si128(v, _mm_loadu_si128(k + i + j));
            s[j] = _mm_add_epi64(s[j], _mm_add_epi64(_mm_shuffle_epi32(v, 0x4e), _mm_mul_epu32(x, _mm_shuffle_epi32(x, 0xb1))));
        }
    uint64_t o[8]; memcpy(o, s, sizeof o);
    H2 h = h2_of(at, 2, 0);
    for (int i = 0; i < 8; i++) h = h2_of(h.a, o[i], h.b);
    return h;
}

// ---- the recording
typedef struct { int32_t x, y; uint8_t v; } RGlow;            // v: the glow set / the blocked answer
typedef struct { int32_t cx, cy; } RChunk;                      // also a locked cell
typedef struct { int store; uint8_t has; int64_t k, v; } RMem;
typedef struct {
    H2 list, cells[2], hits, sent, mem, pulse;                // what the callbacks saw
    Vec chunks[2], inputs, glow, mem_w[2], locks[2], edits[2];   // chunks: power and tick pass; others: tick and late pass
    Vec blocked[3];                                           // power, tick and late pass
    size_t n; int calls, late;
} RSlot;
enum { RP_WATCH, RP_REC, RP_PLAY };
#define RP_HIST 2048
#define RP_MAXLOOP 1024
#define RP_MAXBYTES ((size_t)96 << 20)
static struct {
    uint32_t owner; int off, mode;                            // owner: MapSt.id this is about
    uint64_t hist[RP_HIST]; uint32_t t, len, run, need;       // the edits of past ticks, as checksums
    struct { uint64_t sig; uint32_t t; } last[RP_HIST * 2];   // when a checksum was last seen
    RSlot *slot; size_t nslot, at; int pre_ok;
    uint64_t played;                                          // ticks replayed since the last start
} rp = { .need = 16 };
static uint64_t rp_total;                                     // ticks replayed since the start (tests, log)
static size_t rp_slot_cap;
static int rp_late;                                           // the pass now running: 0 tick, 1 late
static int rp_pass = -1;                                      // while recording: which chunk list reads go to
static void *rp_map;
static struct { int32_t cx, cy; uint32_t gen; } rp_seen[4096]; static uint32_t rp_seen_gen = 1;

static void rp_begin(void *map, int pass) { rp_pass = pass; rp_map = map; if (++rp_seen_gen == 0) { memset(rp_seen, 0, sizeof rp_seen); rp_seen_gen = 1; } }
static void rp_track(void *map, int32_t cx, int32_t cy) {     // first look at a chunk in this pass
    if (map != rp_map) return;
    size_t h = ((uint32_t)cx * 73u + (uint32_t)cy) & 4095;
    for (int i = 0; i < 4096; i++, h = (h + 1) & 4095) {
        if (rp_seen[h].gen != rp_seen_gen) {
            rp_seen[h].cx = cx; rp_seen[h].cy = cy; rp_seen[h].gen = rp_seen_gen;
            RSlot *s = &rp.slot[rp.at]; int pass = rp_pass;
            RChunk *c = VADD(s->chunks[pass], RChunk);
            if (c) *c = (RChunk){ cx, cy };
            rp_pass = -1; h2_add(&s->cells[pass], chunk_sum(map, cx, cy)); rp_pass = pass;
            return;
        }
        if (rp_seen[h].cx == cx && rp_seen[h].cy == cy) return;
    }
    rp_bad = 1;                                               // over 4096 chunks: not worth it
}
static int rp_cells_same(void *map, const RSlot *s, int pass) {
    H2 h = {0};
    const RChunk *c = VAT(s->chunks[pass], RChunk);
    for (size_t i = 0; i < s->chunks[pass].n; i++) h2_add(&h, chunk_sum(map, c[i].cx, c[i].cy));
    return h2_eq(h, s->cells[pass]);
}
static int rp_blocked_same(void *map, const RSlot *s, int pass) {
    const RGlow *b = VAT(s->blocked[pass], RGlow);
    for (size_t i = 0; i < s->blocked[pass].n; i++) if ((g_blocked(map, b[i].x, b[i].y) != 0) != b[i].v) return 0;
    return 1;
}
static void rp_note_blocked(int pass, int32_t x, int32_t y, int yes) {
    RGlow *b = VADD(rp.slot[rp.at].blocked[pass], RGlow);
    if (b) *b = (RGlow){ x, y, (uint8_t)yes };
}

static int rp_impure, rp_calls;
static void rp_blocked_read(int32_t x, int32_t y, int yes) {   // arrows.blocked in a callback
    for (int i = 0; i < 4; i++) rp_track(cur_map, (x + (i & 1 ? 2 : -2)) >> 4, (y + (i & 2 ? 2 : -2)) >> 4);
    rp_note_blocked(1 + rp_late, x, y, yes);
}
static void rp_note_lock(int32_t x, int32_t y) {
    RChunk *c = VADD(rp.slot[rp.at].locks[rp_late], RChunk);
    if (c) *c = (RChunk){ x, y };
}
static void rp_note_glow(int32_t x, int32_t y, int v) {
    RGlow *g = VADD(rp.slot[rp.at].glow, RGlow);
    if (g) *g = (RGlow){ x, y, (uint8_t)v };
}

// Something a recording cannot repeat happened in this tick.
HIDDEN void am_no_replay(void) { rp_impure = 1; }

// ---- mods' memory (arrows.memory). A plain store keeps a value until it is changed; a "next" store
// shows a value only during the tick after the one that set it. Both are part of what is checked.
typedef struct { int64_t k, v; uint32_t due, owner; uint8_t used, has; } MemEnt;
typedef struct { MemEnt *e; size_t cap, n; int next; } MemStore;
static MemStore *mems; static int nmems;
static H2 mem_sum;                                            // all values in plain stores
HIDDEN int am_mem_new(int next) {
    MemStore *p = realloc(mems, (nmems + 1) * sizeof *p);
    if (!p) return -1;
    mems = p; mems[nmems] = (MemStore){ NULL, 0, 0, next };
    return nmems++;
}
static MemEnt *mem_find(MemStore *s, int64_t k) {
    if (!s->cap) return NULL;
    size_t h = (size_t)mix64((uint64_t)k) & (s->cap - 1);
    while (s->e[h].used && s->e[h].k != k) h = (h + 1) & (s->cap - 1);
    return &s->e[h];
}
static H2 mem_h(int store, int64_t k, int64_t v) { return h2_of((uint64_t)store + 1, (uint64_t)k, (uint64_t)v); }
// Both return whether there was a value (and give it in *v).
HIDDEN int am_mem_get(int store, int64_t k, int64_t *v) {
    MemStore *s = &mems[store];
    MemEnt *e = mem_find(s, k);
    if (!e || !e->used || !e->has || (s->next && (e->due != cur_tick || e->owner != cur_ms->id))) return 0;
    *v = e->v;
    return 1;
}
HIDDEN int am_mem_set(int store, int64_t k, int has, int64_t v, int64_t *old) {
    MemStore *s = &mems[store];
    int had = am_mem_get(store, k, old);
    if ((s->n + 1) * 2 > s->cap) {
        size_t cap = s->cap ? s->cap * 2 : 64, ocap = s->cap;
        MemEnt *o = s->e, *n = calloc(cap, sizeof *n);
        if (!n) return had;
        s->e = n; s->cap = cap;
        for (size_t i = 0; i < ocap; i++) if (o[i].used) *mem_find(s, o[i].k) = o[i];
        free(o);
    }
    MemEnt *e = mem_find(s, k);
    if (!e->used) { memset(e, 0, sizeof *e); e->used = 1; e->k = k; s->n++; }
    H2 *sum = &mem_sum; int live = e->has;                    // live: e's value is counted in *sum
    if (s->next) {
        if (cur_ms->pulse_due != cur_tick + 1) { cur_ms->pulse_due = cur_tick + 1; cur_ms->pulse_sum = (H2){0}; }
        sum = &cur_ms->pulse_sum;
        live = e->has && e->due == cur_tick + 1 && e->owner == cur_ms->id;
        if (!has && !live) return had;                        // nothing was set for the next tick
    }
    if (live == (has != 0) && (!has || e->v == v)) return had;   // no change
    if (live) h2_sub(sum, mem_h(store, k, e->v));
    if (has) h2_add(sum, mem_h(store, k, v));
    e->has = has != 0; e->v = v; e->due = cur_tick + 1; e->owner = cur_ms->id;
    if (rp_pass >= 0) {
        RMem *w = VADD(rp.slot[rp.at].mem_w[rp_late], RMem);
        if (w) *w = (RMem){ store, (uint8_t)(has != 0), k, v };
    }
    return had;
}
static void rp_mem_apply(const RSlot *s, int late) {          // memory and lock requests
    const RChunk *k = s->locks[late].p;
    for (size_t i = 0; i < s->locks[late].n; i++) am_lock(k[i].cx, k[i].cy);
    const RMem *w = VAT(s->mem_w[late], RMem); int64_t old;
    for (size_t i = 0; i < s->mem_w[late].n; i++) am_mem_set(w[i].store, w[i].k, w[i].has, w[i].v, &old);
}

// ---- steps of a tick
// Back to normal ticks. After a loop that did hold, look for the next one straight away; after one
// that did not, wait longer each time.
static void rp_stop(void) {
    if (rp.mode == RP_PLAY && rp.played >= rp.nslot) {
        rp.need = 16;
        if (debug) logf_("replay: loop of %zu ticks ended after %llu replayed ticks\n", rp.nslot, (unsigned long long)rp.played);
    } else if (rp.mode != RP_WATCH && rp.need < 4096) rp.need *= 2;
    rp.mode = RP_WATCH; rp.pre_ok = 0; rp.run = 0; rp.len = 0; rp.played = 0; rp_pass = -1;
}
static H2 rp_list(MapSt *m, uint32_t tk) {                    // arrows, their order, signals put into them
    uint64_t a = 0x9E3779B97F4A7C15ull, b = 0xC2B2AE3D27D4EB4Full;
    for (size_t i = 0; i < m->n; i++) {
        const Pos *p = &m->g[i]; const St *s = p->s;
        uint64_t x = ((uint64_t)(uint32_t)p->x << 32 | (uint32_t)p->y) ^ ((uint64_t)(s ? s->type : 255) << 24);
        uint64_t y = s && s->push_tick == tk ? (uint64_t)s->pushes : 0;
        a = (a ^ x) * 0xbf58476d1ce4e5b9ull; a ^= a >> 29; a += y;
        b = (b + x) * 0x94d049bb133111ebull; b ^= b >> 31; b += y;
    }
    const int32_t *mp = (const int32_t *)((uint8_t *)m->map + MAP_BOUNDED);   // bounded, size
    H2 h = h2_of(a, (uint64_t)(uint32_t)mp[0] << 32 | (uint32_t)mp[1], rules_gen), g = h2_of(b, m->n, 0);
    H2 r = { h.a, g.b };
    h2_add(&r, m->lk_sum);
    return r;
}
static void rp_slot_clear(RSlot *s) {
    s->list = s->cells[0] = s->cells[1] = s->hits = s->sent = s->mem = s->pulse = (H2){0};
    for (int i = 0; i < 2; i++) s->chunks[i].n = s->locks[i].n = s->mem_w[i].n = s->edits[i].n = 0;
    s->blocked[0].n = s->blocked[1].n = s->blocked[2].n = 0;
    s->inputs.n = s->glow.n = s->n = 0; s->calls = s->late = 0;
}
// Before the power pass. 1: every arrow's power was filled in from the recording.
static int rp_pre(MapSt *m, uint32_t tk) {
    rp.pre_ok = 0;
    if (rp.off || ngcb_any || nlcb || !m->n) return 0;
    if (rp.owner != m->id) { rp_stop(); rp.owner = m->id; rp.need = 16; }
    if (rp.mode == RP_WATCH) return 0;
    RSlot *s = &rp.slot[rp.at];
    H2 list = rp_list(m, tk);
    if (rp.mode == RP_REC) {
        rp_slot_clear(s); s->list = list; s->n = m->n;
        rp_begin(m->map, 0);
        for (size_t i = 0; i < m->n; i++) rp_track(m->map, m->g[i].x >> 4, m->g[i].y >> 4);
        return 0;
    }
    if (s->n != m->n || !h2_eq(list, s->list) || !rp_cells_same(m->map, s, 0) || !rp_blocked_same(m->map, s, 0)) { rp_stop(); return 0; }
    const int *in = s->inputs.p;
    for (size_t i = 0; i < m->n; i++) {
        St *a = m->g[i].s; if (!a) continue;
        a->inputs = in[i]; a->powered = in[i] > 0; a->ptick = tk;
    }
    rp.pre_ok = 1;
    return 1;
}
static void rp_pre_done(MapSt *m) {
    if (rp_pass < 0) return;
    int *in = vec_add(&rp.slot[rp.at].inputs, m->n, sizeof *in);
    if (in) for (size_t i = 0; i < m->n; i++) in[i] = m->g[i].s ? m->g[i].s->inputs : 0;
    rp_pass = -1;
}
static H2 rp_due(uint32_t due, uint32_t tick, H2 sum) { return due == tick ? sum : (H2){0}; }

static void rp_queue(const RSlot *s, int late) {              // the recorded edits, as if just made
    const Edit *e = s->edits[late].p;
    for (size_t i = 0; i < s->edits[late].n; i++) q_push(e[i].op, e[i].x, e[i].y, e[i].a, e[i].b, e[i].c, e[i].d);
}
// After the game's tick. 0: run the callbacks. 1: the tick pass is done, 2: the late pass as well.
static int rp_post(MapSt *m) {
    rp_impure = 0; rp_late = 0; rp_calls = 0;
    if (rp.mode == RP_WATCH || rp.owner != m->id) return 0;
    RSlot *s = &rp.slot[rp.at];
    H2 hits = rp_due(m->hit_due, m->tick, m->hit_sum), sent = rp_due(m->sent_due, m->tick + 1, m->sent_sum), pulse = rp_due(m->pulse_due, m->tick, m->pulse_sum);
    if (rp.mode == RP_REC) {
        s->hits = hits; s->sent = sent; s->mem = mem_sum; s->pulse = pulse;
        rp_begin(m->map, 1);
        return 0;
    }
    if (!rp.pre_ok) return 0;
    if (!h2_eq(hits, s->hits) || !h2_eq(sent, s->sent) || !h2_eq(mem_sum, s->mem) || !h2_eq(pulse, s->pulse) || !rp_cells_same(m->map, s, 1) || !rp_blocked_same(m->map, s, 1)) { rp_stop(); return 0; }
    const RGlow *g = s->glow.p;
    for (size_t i = 0; i < s->glow.n; i++) g_set_sig(m->map, g[i].x, g[i].y, g[i].v);
    rp_mem_apply(s, 0);
    rp_queue(s, 0); apply_edits(m->map, m->tick);
    if (s->late) {
        if (!rp_blocked_same(m->map, s, 2)) { rp_stop(); return 1; }
        memo_reset();
        rp_mem_apply(s, 1);
        rp_queue(s, 1); apply_edits(m->map, m->tick);
    }
    rp.at = (rp.at + 1) % rp.nslot; rp.played++; rp_total++;
    return 2;
}
// The queued edits of a pass that ran normally, just before they are applied.
static uint64_t rp_sig;
static void rp_edits(void *map, int late) {
    if (rp.off || rp.mode == RP_PLAY) return;
    if (!late) rp_sig = 1;
    uint64_t h = rp_sig + (uint64_t)late;
    for (size_t i = 0; i < eqn; i++) {
        const Edit *e = &eq[i];
        h = (h ^ ((uint64_t)(uint32_t)e->x << 32 | (uint32_t)e->y)) * 0xbf58476d1ce4e5b9ull; h ^= h >> 29;
        h = (h ^ ((uint64_t)(uint32_t)e->a << 32 | (uint32_t)e->b) ^ ((uint64_t)e->op << 24) ^ ((uint64_t)(uint32_t)(e->c * 65536 + e->d) << 16)) * 0x94d049bb133111ebull; h ^= h >> 31;
    }
    rp_sig = h;
    if (rp_pass < 0) return;
    RSlot *s = &rp.slot[rp.at];
    Edit *w = vec_add(&s->edits[late], eqn, sizeof *w);
    if (w && eqn) memcpy(w, eq, eqn * sizeof *w);
    if (late) s->late = 1;
    // the late pass reads the map after these edits: take the chunks they change as they are now
    for (size_t i = 0; i < eqn; i++) {
        rp_track(map, eq[i].x >> 4, eq[i].y >> 4);
        if (eq[i].op == Q_MOVE || eq[i].op == Q_SWAP) rp_track(map, eq[i].a >> 4, eq[i].b >> 4);
    }
}
// End of a tick whose callbacks ran.
static void rp_tick_done(MapSt *m) {
    if (rp.off || rp.owner != m->id || rp.mode == RP_PLAY) return;
    if (rp.mode == RP_REC) {
        RSlot *s = &rp.slot[rp.at];
        rp_pass = -1; s->calls = rp_calls;
        if (rp_impure || rp_bad || rp_bytes > RP_MAXBYTES) {
            if (rp_bytes > RP_MAXBYTES) rp.need = 4096;
            rp_stop(); return;
        }
        if (++rp.at == rp.nslot) {
            // checking a chunk costs about as much as half a callback: a loop has to save more than it costs
            size_t calls = 0, chunks = 0;
            for (size_t i = 0; i < rp.nslot; i++) { calls += rp.slot[i].calls; chunks += rp.slot[i].chunks[0].n + rp.slot[i].chunks[1].n; }
            if (calls * 2 < chunks) { rp_stop(); return; }
            rp.at = 0; rp.mode = RP_PLAY; rp.played = 0; if (debug) logf_("replay: loop of %zu ticks recorded\n", rp.nslot);
        }
        return;
    }
    if (rp_impure) { rp.run = rp.len = 0; return; }
    // look for a loop: the same edits as `len` ticks ago, for at least one lap
    uint32_t t = rp.t++; uint64_t sig = rp_sig ? rp_sig : 1;
    size_t h = sig & (RP_HIST * 2 - 1);
    if (rp.len && rp.hist[(t - rp.len) % RP_HIST] == sig) rp.run++;
    else {
        rp.run = 0; rp.len = 0;
        if (rp.last[h].sig == sig && t - rp.last[h].t <= RP_MAXLOOP) rp.len = t - rp.last[h].t;
    }
    rp.hist[t % RP_HIST] = sig; rp.last[h].sig = sig; rp.last[h].t = t;
    if (!rp.len || rp.run < rp.need || rp.run < rp.len) return;
    // slots are kept for the next loop; the ones not needed now give their memory back
    if (rp_bytes > RP_MAXBYTES / 2) {
        for (size_t i = 0; i < rp_slot_cap; i++) {
            RSlot *s = &rp.slot[i]; Vec *v[] = { &s->locks[0], &s->locks[1], &s->blocked[2], &s->chunks[0], &s->chunks[1], &s->blocked[0], &s->blocked[1], &s->inputs, &s->glow, &s->mem_w[0], &s->mem_w[1], &s->edits[0], &s->edits[1] };
            for (int k = 0; k < 13; k++) { free(v[k]->p); *v[k] = (Vec){0}; }
        }
        rp_bytes = 0;
    }
    if (rp.len > rp_slot_cap) {
        RSlot *p = realloc(rp.slot, rp.len * sizeof *p);
        if (!p) return;
        memset(p + rp_slot_cap, 0, (rp.len - rp_slot_cap) * sizeof *p);
        rp.slot = p; rp_slot_cap = rp.len;
    }
    rp.nslot = rp.len; rp.at = 0; rp_bad = 0; rp.mode = RP_REC;
}
