// am_fast.h - fast edits (included by arrowmods.c). On unless switched off, see read_fast_setting.
//
// When a mod turns an arrow, the game's setter marks the whole 16x16 chunk, and its next tick wires that
// chunk and every neighbour sending into it again. A map full of movers does that everywhere on every
// tick. Here the same edit (turn, mirror, swap) is made directly in the game's data, for just the cell:
//   1. take back what the cell is sending       2. change the cell record and its cached copies
//   3. work out its targets again               4. queue the cell, so the next tick looks at it
// Only plain cases are handled: normal and source arrows, with only ordinary types in reach and no step-back
// history being recorded. Everything else goes through the game's own functions as before.
//
// The game records what every tick changes, for "Undo mechanism changes" (M). Its setters tell that
// recorder about a cell before changing it, and so does fast_edit.
//
// One side effect of the game's rebuild has to be kept: it looks at every cell of the chunk, and of the 8
// chunks around it, again. That only matters for cells put out from outside (a click, a mod, a step back), which the game otherwise
// does not look at again. Those are remembered, and queued when the game would have looked.

#ifdef _WIN32
#define VA_MAPREV 0x564b8c8       // the game's counter behind GameMap's structure number (MF_STRUCT)
#else
#define VA_MAPREV 0x5708d88
#endif
static int fast_on;
static uint64_t fast_done, fast_slow;   // edits made here / left to the game

#define F64(b, o) (*(uint64_t *)((uint8_t *)(b) + (o)))
#define F32(b, o) (*(uint32_t *)((uint8_t *)(b) + (o)))
#define F16(b, o) (*(uint16_t *)((uint8_t *)(b) + (o)))
#define F8(b, o)  (*((uint8_t *)(b) + (o)))
// GameMap fields
#define MF_AWAKE   0x18           // Vec<Rc<Chunk>>: chunks the next tick visits
#define MF_REDRAW  0x48           // Vec<Rc<Chunk>>: chunks to draw again
#define MF_EDITS   0x3e8          // u64, counts edits
#define MF_STRUCT  0x3f0          // u64, a new number from the game's counter for each change: snapshots compare it
#define MF_HIST1   0x3f8          // recorder for stepping back: nonzero while recording
#define MF_HIST2   0x428          // recorder for undo: the game has it on during every tick
#define MF_NETREV  0x458
#define MF_ROUND   0x478          // u32, which MF_AWAKE list is being filled
#define MF_NOREV   0x481          // bool: MF_STRUCT is being kept (inside restore_snapshot)
// Chunk fields. A cell list is a Vec<usize> plus a u16 per cell with its place in it (0xffff: not in it)
#define CF_LIT_V   0x48
#define CF_SEND_V  0x60           // cells whose signal has been sent to their targets
#define CF_SEND_P  0x2b28
#define CF_CHG_V   0x78           // cells changed since the last tick
#define CF_CHG_P   0x2d28
#define CF_LOOK_V  0xa8           // cells the next tick looks at
#define CF_LOOK_P  0x3128
#define CF_OUT_PTR 0x170          // u16 list: direction << 8 | cell, signals sent to other chunks
#define CF_OUT_LEN 0x178
#define CF_NAV     0xd80          // tables: target code -> cell and chunk direction
#define CF_NEAR    0xd88          // the 8 neighbour chunks (0 or -1: none)
#define CF_COUNT   0x16c8         // u8 per cell: signals coming in
#define CF_HELD    0x17c8
#define CF_META    0x24c8         // u16 per cell: type | rotation << 6 | flip << 8
#define CF_TYPES   0x28c8         // u64: which types the chunk holds
#define CF_NTYPE   0x28d0         // u16 per type: how many
#define CF_P1      0x2f28         // u16 per cell: used by special types only
#define CF_P2      0x3328
#define CF_PLAN    0x3a68         // 10 bytes per cell: 4 targets, count, flags
#define CF_PLANNED 0x4468         // u16 per cell: the meta its plan was made for
#define CF_ROUND   0x5170
#define CF_AWAKE   0x5174
#define CF_NOUTIN  0x5184
#define CF_REDRAW  0x5186
#define CF_INDRAW  0x5187
#define CF_REWIRE  0x518a         // bool: the game will wire this chunk again
#define CF_HASPLAN 0x518b

// What fast edits remember per map. Chunk pointers are only compared, never followed.
typedef struct Fast {
    struct { int32_t x, y; uint8_t used; } *out; size_t nout, capout;    // cells put out from outside
    struct { void *chunk; uint32_t gen; uint8_t rebuilt, edited; } *mark; size_t nmark, capmark; uint32_t gen;
} Fast;
static void fast_free(Fast *f) { if (f) { free(f->out); free(f->mark); free(f); } }
static Fast *fast_of(MapSt *m) { if (!m->fast) { m->fast = calloc(1, sizeof(Fast)); if (m->fast) m->fast->gen = 1; } return m->fast; }

static size_t fast_slot(const Fast *f, int32_t x, int32_t y) {
    size_t h = (size_t)mix64((uint64_t)(uint32_t)x << 32 | (uint32_t)y) & (f->capout - 1);
    while (f->out[h].used && (f->out[h].x != x || f->out[h].y != y)) h = (h + 1) & (f->capout - 1);
    return h;
}
static void fast_put_out(Fast *f, int32_t x, int32_t y) {
    if ((f->nout + 1) * 2 > f->capout) {
        Fast n = { .capout = f->capout ? f->capout * 2 : 64 };
        n.out = calloc(n.capout, sizeof *n.out);
        if (!n.out) return;
        for (size_t i = 0; i < f->capout; i++) if (f->out[i].used) n.out[fast_slot(&n, f->out[i].x, f->out[i].y)] = f->out[i];
        free(f->out); f->out = n.out; f->capout = n.capout;
    }
    size_t h = fast_slot(f, x, y);
    if (f->out[h].used) return;
    f->out[h].x = x; f->out[h].y = y; f->out[h].used = 1; f->nout++;
}
// Types that react to signals coming in (the game's own test)
static int fast_takes(unsigned t) { return t && t < AM_NGAME && t != 21 && t != 31 && t != 32 && !(t >= 35 && t <= 41); }

static int fast_mark(Fast *f, void *chunk, int set) {   // set 1: rebuilt, 2: edited, 0: only ask. Returns the old marks
    if (set && (f->nmark + 1) * 2 > f->capmark) {
        size_t cap = f->capmark ? f->capmark * 2 : 256, ocap = f->capmark;
        void *p = calloc(cap, sizeof *f->mark);
        if (!p) return 3;
        __typeof__(f->mark) old = f->mark; f->mark = p; f->capmark = cap;
        for (size_t i = 0; i < ocap; i++) if (old[i].gen == f->gen) {
            size_t h = (size_t)mix64((uintptr_t)old[i].chunk) & (cap - 1);
            while (f->mark[h].gen == f->gen) h = (h + 1) & (cap - 1);
            f->mark[h] = old[i];
        }
        free(old);
    }
    if (!f->capmark) return 0;
    size_t h = (size_t)mix64((uintptr_t)chunk) & (f->capmark - 1);
    while (f->mark[h].gen == f->gen && f->mark[h].chunk != chunk) h = (h + 1) & (f->capmark - 1);
    int found = f->mark[h].gen == f->gen, was = found ? f->mark[h].rebuilt | f->mark[h].edited << 1 : 0;
    if (set) {
        if (!found) { f->mark[h].chunk = chunk; f->mark[h].gen = f->gen; f->mark[h].rebuilt = f->mark[h].edited = 0; f->nmark++; }
        f->mark[h].rebuilt = 1; if (set == 2) f->mark[h].edited = 1;
    }
    return was;
}

// Room for one more element in a Rust Vec { cap, ptr, len } of 8-byte values
static int fast_room(uint8_t *v) {
    if (F64(v, 16) < F64(v, 0)) return 1;
    size_t cap = F64(v, 0) ? F64(v, 0) * 2 : 8;
    void *p = F64(v, 0) ? game_realloc((void *)F64(v, 8), cap * 8) : game_alloc(cap * 8);
    if (!p) return 0;
    F64(v, 0) = cap; F64(v, 8) = (uint64_t)(uintptr_t)p;
    return 1;
}
static void fast_push(uint8_t *v, uint64_t x) { ((uint64_t *)F64(v, 8))[F64(v, 16)++] = x; }
static void cells_add(uint8_t *c, int vec, int pos, int i) {
    if (F16(c, pos + i * 2) != 0xffff || !fast_room(c + vec)) return;
    F16(c, pos + i * 2) = (uint16_t)F64(c, vec + 16);
    fast_push(c + vec, (uint64_t)i);
}
static void cells_del(uint8_t *c, int vec, int pos, int i) {   // the last one takes its place
    unsigned at = F16(c, pos + i * 2);
    if (at == 0xffff) return;
    uint64_t *d = (uint64_t *)F64(c, vec + 8), last = d[--F64(c, vec + 16)];
    d[at] = last; F16(c, pos + last * 2) = (uint16_t)at; F16(c, pos + i * 2) = 0xffff;
}
static uint8_t *fast_near(uint8_t *c, int d) { uint64_t n = F64(c, CF_NEAR + d * 8); return n - 1 >= 0xfffffffffffffffeull ? NULL : (uint8_t *)(uintptr_t)n; }
static void fast_look(uint8_t *mp, uint8_t *c, int i) {        // the next tick looks at this cell
    cells_add(c, CF_LOOK_V, CF_LOOK_P, i);
    F64(c, CF_AWAKE) = 0x200000002ull;
    if (F32(c, CF_ROUND) == F32(mp, MF_ROUND) || !fast_room(mp + MF_AWAKE)) return;
    F32(c, CF_ROUND) = F32(mp, MF_ROUND);
    F64(c, 0)++;                                               // the list holds a reference
    fast_push(mp + MF_AWAKE, (uint64_t)(uintptr_t)c);
}

// The game's signal setter was called (by the game for a click, or by a mod's edit): stub_set_sig.
HIDDEN void note_set_sig(void *map, int32_t x, int32_t y, uint32_t sig) {
    if (sig & 0xff) return;
    LOCK();
    MapSt *m = map_find(map);
    memo_reset();
    const uint8_t *r = m ? rec_at(map, x, y) : NULL;
    if (r && fast_takes(r[R_TYPE]) && fast_of(m)) fast_put_out(m->fast, x, y);
    UNLOCK();
}
NOTIFY_STUB(stub_set_sig, note_set_sig, orig_set_sig)
// A step back may put out any lit cell.
HIDDEN void note_restore(void *map) {
    note_bulk(map);
    if (!fast_on) return;
    LOCK();
    MapSt *m = map_find(map);
    uint8_t *mp = map, *ctrl = *(uint8_t **)(mp + MAP_CTRL);
    if (m && fast_of(m) && *(size_t *)(mp + MAP_ITEMS)) for (size_t i = 0, mask = *(size_t *)(mp + MAP_MASK); i <= mask; i++) {
        if (ctrl[i] & 0x80) continue;
        uint8_t *c = *(uint8_t **)(ctrl - (i + 1) * 16 + 8);
        const uint64_t *lit = (const uint64_t *)F64(c, CF_LIT_V + 8);
        for (size_t k = 0, n = F64(c, CF_LIT_V + 16); k < n; k++)
            if (lit[k] < 256 && fast_takes(c[CH_CELLS + lit[k] * 12 + R_TYPE]))
                fast_put_out(m->fast, *(int32_t *)(c + CH_CX) * 16 + (int32_t)(lit[k] & 15), *(int32_t *)(c + CH_CY) * 16 + (int32_t)(lit[k] >> 4));
    }
    UNLOCK();
}
// Would the game look at every cell of this chunk now? Yes if it wires it or one of the 8 around it again.
static int fast_woken(Fast *f, uint8_t *c) {
    if (fast_mark(f, c, 0)) return 1;
    for (int d = 0; d < 8; d++) { uint8_t *o = fast_near(c, d); if (o && fast_mark(f, o, 0)) return 1; }
    return 0;
}
// Before the game's tick: look at the put-out cells the game would now look at.
static void fast_begin(MapSt *m) {
    Fast *f = m->fast;
    if (!f || !f->nmark) return;
    if (f->nout) {
        size_t cap = f->capout; __typeof__(f->out) old = f->out;
        f->out = calloc(cap, sizeof *f->out); f->nout = 0;
        if (!f->out) { f->out = old; return; }
        for (size_t i = 0; i < cap; i++) if (old[i].used) {
            int32_t x = old[i].x, y = old[i].y;
            uint8_t *r = rec_at(m->map, x, y);
            if (!r || r[R_SIGNAL] || !fast_takes(r[R_TYPE])) continue;
            int idx = (y & 15) * 16 + (x & 15); uint8_t *c = r - CH_CELLS - idx * 12;
            if (fast_woken(f, c)) fast_look(m->map, c, idx); else fast_put_out(f, x, y);
        }
        free(old);
    }
    f->nmark = 0;
    if (++f->gen == 0) { memset(f->mark, 0, f->capmark * sizeof *f->mark); f->gen = 1; }
}

// Can this cell be edited here? Its chunk and index, or NULL.
#define FAST_TYPES (1ull << 1 | 1ull << 2 | 1ull << 32 | 0x3full << 36)   // normal, source, the green arrows
static uint8_t *fast_cell(uint8_t *mp, int32_t x, int32_t y, int *idx) {
    if (F8(mp, MAP_REBUILD) || F64(mp, MF_HIST1) || F8(mp, MF_NOREV)) return NULL;
    uint8_t *r = rec_at(mp, x, y);
    if (!r || (r[R_TYPE] != 1 && r[R_TYPE] != 2) || r[10] != 1) return NULL;
    int lx = x & 15, ly = y & 15, i = ly * 16 + lx;
    uint8_t *c = r - CH_CELLS - i * 12;
    if (F64(c, CH_BORROW) || F64(c, CF_TYPES) & ~FAST_TYPES || F16(c, CF_P1 + i * 2) != 0xffff || F16(c, CF_P2 + i * 2) != 0xffff) return NULL;
    if (F8(c, CF_REWIRE) || !F8(c, CF_HASPLAN)) return NULL;   // about to be wired again anyway, or never was
    if (lx < 2 || lx > 13 || ly < 2 || ly > 13)
        for (int d = 0; d < 8; d++) { uint8_t *o = fast_near(c, d); if (o && (F64(o, CF_TYPES) & ~FAST_TYPES || F64(o, CH_BORROW))) return NULL; }
    *idx = i;
    return c;
}
static void fast_unsend(uint8_t *mp, uint8_t *c, int i) {      // 1. take back what cell i is sending
    if (F16(c, CF_SEND_P + i * 2) == 0xffff) return;
    const uint8_t *plan = c + CF_PLAN + i * 10;
    for (int k = 0; k < plan[8]; k++) {
        unsigned w = F16(plan, k * 2), ti = w & 255, d = w >> 8;
        if (w == 0xffff) continue;
        if (d == 8) { if (F8(c, CF_COUNT + ti)) F8(c, CF_COUNT + ti)--; fast_look(mp, c, (int)ti); continue; }
        if (d > 8) continue;
        uint16_t *out = (uint16_t *)F64(c, CF_OUT_PTR); size_t n = F64(c, CF_OUT_LEN);
        for (size_t j = 0; j < n; j++) if (out[j] == w) { out[j] = out[n - 1]; F64(c, CF_OUT_LEN) = n - 1; break; }
        uint8_t *o = fast_near(c, (int)d);
        if (!o || !fast_takes(F16(o, CF_META + ti * 2) & 63)) continue;
        if (F8(o, CF_COUNT + ti)) F8(o, CF_COUNT + ti)--;
        if (F16(o, CF_NOUTIN)) F16(o, CF_NOUTIN)--;
        fast_look(mp, o, (int)ti);
    }
    cells_del(c, CF_SEND_V, CF_SEND_P, i);
}
static void fast_plan(uint8_t *c, int i) {                     // 3. its targets, from the game's rule table
    unsigned meta = F16(c, CF_META + i * 2), o = (meta >> 6 & 3) * 2 + (meta >> 8 & 1);
    const uint8_t *ru = rule(meta & 63), *nav = (const uint8_t *)F64(c, CF_NAV);
    uint8_t *plan = c + CF_PLAN + i * 10;
    plan[8] = ru[2 + o]; plan[9] = 0;
    for (int k = 0; k < plan[8] && k < 4; k++) {
        int code = ru[10 + o * 4 + k]; uint16_t w = 0xffff;
        int16_t ti = *(const int16_t *)(nav + code * 512 + i * 2);
        int8_t d = ti >= 0 ? *(const int8_t *)(nav + 0x1800 + code * 256 + i) : -1;
        if (d == 8) {
            unsigned tt = F16(c, CF_META + ti * 2) & 63;
            if (fast_takes(tt)) { w = (uint16_t)(0x800 | ti); if (tt != 16 && tt != 18) plan[9] |= (uint8_t)(1 << k); }
        } else if (d >= 0) w = (uint16_t)(d << 8 | ti);
        F16(plan, k * 2) = w;
    }
    F16(c, CF_PLANNED + i * 2) = (uint16_t)meta;
}
static void fast_write(MapSt *m, uint8_t *c, int i, int32_t x, int32_t y, const Cell *v) {
    uint8_t *mp = m->map, *r = c + CH_CELLS + i * 12;
    fast_unsend(mp, c, i);
    if (r[R_TYPE] != v->type) {
        if (!--F16(c, CF_NTYPE + r[R_TYPE] * 2)) F64(c, CF_TYPES) &= ~(1ull << r[R_TYPE]);
        F16(c, CF_NTYPE + v->type * 2)++; F64(c, CF_TYPES) |= 1ull << v->type;
        r[R_TYPE] = v->type;
    }
    r[R_ROT] = r[6] = v->rot; r[R_FLIP] = r[9] = v->flip; *(uint16_t *)r = v->extra;
    F16(c, CF_META + i * 2) = (uint16_t)(v->type | v->rot << 6 | v->flip << 8);
    if (r[R_SIGNAL] != v->sig) g_set_sig(mp, x, y, v->sig);
    fast_plan(c, i);
    // which chunks the game would have wired again: this one and those sending into it
    if (!(fast_mark(m->fast, c, 2) & 2)) for (int d = 0; d < 8; d++) {
        uint8_t *o = fast_near(c, d);
        if (!o || fast_mark(m->fast, o, 0)) continue;
        const uint16_t *out = (const uint16_t *)F64(o, CF_OUT_PTR);
        for (size_t j = 0, n = F64(o, CF_OUT_LEN); j < n; j++) if (out[j] >> 8 == (d ^ 4)) { fast_mark(m->fast, o, 1); break; }
    }
    cells_add(c, CF_CHG_V, CF_CHG_P, i);
    fast_look(mp, c, i);
    F8(c, CF_REDRAW) = 1;
    F64(mp, MF_EDITS)++; F64(mp, MF_NETREV)++;
    F64(mp, MF_STRUCT) = __atomic_fetch_add((uint64_t *)(base + VA_MAPREV), 1, __ATOMIC_SEQ_CST);   // as the game does; steps back compare it and MF_EDITS
    if (!F8(c, CF_INDRAW) && fast_room(mp + MF_REDRAW)) { F8(c, CF_INDRAW) = 1; F64(c, 0)++; fast_push(mp + MF_REDRAW, (uint64_t)(uintptr_t)c); }
}
static void fast_record(uint8_t *mp, uint8_t *c, int i) {      // tell the undo recorder, before the change
    if (F64(mp, MF_HIST2)) ((void (*)(void *, void *, uint64_t))(base + FN[F_RECORD].va))(mp + MF_HIST2, c, (uint64_t)i);
}
// Make a queued edit here if possible. 0: the game has to do it.
static int fast_edit(MapSt *m, const Edit *e) {
    int i, j; uint8_t *mp = m->map, *a, *b;
    if (e->op != Q_ROT && e->op != Q_FLIP && e->op != Q_SWAP) return 0;
    if (!(a = fast_cell(mp, e->x, e->y, &i)) || !fast_of(m)) { fast_slow++; return 0; }
    Cell p = read_cell(mp, e->x, e->y);
    if (e->op == Q_SWAP) {
        if (!(b = fast_cell(mp, e->a, e->b, &j))) { fast_slow++; return 0; }
        Cell q = read_cell(mp, e->a, e->b);
        fast_record(mp, a, i); fast_record(mp, b, j);
        F8(a, CF_HELD + i) = 0; F8(b, CF_HELD + j) = 0;
        fast_write(m, b, j, e->a, e->b, &p);
        fast_write(m, a, i, e->x, e->y, &q);
    } else {
        Cell n = p;
        if (e->op == Q_ROT) n.rot = (uint8_t)(e->a & 3); else n.flip = e->a != 0;
        if (n.rot != p.rot || n.flip != p.flip) { fast_record(mp, a, i); fast_write(m, a, i, e->x, e->y, &n); }
    }
    fast_done++;
    return 1;
}

// How many arrows are sending into a cell (inputs_rec without early outs: quicker when most are lit).
static int fast_inputs(void *map, int32_t x, int32_t y, const uint8_t *own) {
    int lx = x & 15, ly = y & 15, n = 0;
    if (!own || lx < 2 || lx > 13 || ly < 2 || ly > 13) return inputs_rec(map, x, y, own);
    for (int code = 0; code < 12; code++) {
        const uint8_t *r = own - (CODE_OFF[code][1] * 16 + CODE_OFF[code][0]) * 12;
        uint8_t s = r[R_SIGNAL], col = send_tab[r[R_TYPE]].colour;
        n += (s != 0) & ((col == 0) | (col == s)) & (send_tab[r[R_TYPE]].to[(r[R_ROT] & 3) * 2 + (r[R_FLIP] & 1)] >> code);
    }
    return n;
}
// Only a blocker (type 3) right next to a cell can block it: 0 = no need to ask the game.
static int fast_may_block(int32_t x, int32_t y, const uint8_t *own) {
    int lx = x & 15, ly = y & 15;
    if (!own || lx < 1 || lx > 14 || ly < 1 || ly > 14) return 1;
    return own[-12 + R_TYPE] == 3 || own[12 + R_TYPE] == 3 || own[-192 + R_TYPE] == 3 || own[192 + R_TYPE] == 3;
}
