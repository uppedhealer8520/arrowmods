// Extra scenarios (AM_EXTRA=1): wireless sender/receiver, one-tick block next to movers.
static void row(const char *name, int y, int ticks, const int *pulse, int np, int sx, const int (*c)[2], int n) {
    printf("== %s\n", name);
    for (int t = 0; t < ticks; t++) {
        for (int k = 0; k < np; k++) if (pulse[k] == t) g_add_in(M, sx, y, 0);
        step(); show(t, c, n);
    }
}
// ---- types 44..63: place, tick, save, load back (AM_T50=1). Linux build only.
#ifndef _WIN32
#define VA_BUILD_SAVE  0x4892550
#define VA_ENCODE_SAVE 0x4893eb0
#define VA_IS_SAVEABLE 0x4894520
#define VA_LOAD_PREVIEW 0x488f600
typedef void (*build_save_fn)(void *out, void *chunks, size_t n, void *codes, void *a5, void *a6, uint32_t *cnt, void *filter);
typedef void (*encode_save_fn)(void *out, void *payload);
typedef void (*load_preview_fn)(void *out, const uint8_t *bytes, size_t len);
static size_t collect_chunks(void *map, uint8_t (*ent)[16], size_t max) {
    uint8_t *mp = map; size_t n = 0;
    if (!*(size_t *)(mp + MAP_ITEMS)) return 0;
    uint8_t *ctrl = *(uint8_t **)(mp + MAP_CTRL); size_t mask = *(size_t *)(mp + MAP_MASK);
    for (size_t i = 0; i <= mask && n < max; i++) if (!(ctrl[i] & 0x80)) memcpy(ent[n++], ctrl - (i + 1) * 16, 16);
    return n;
}
// Save the map with the game's own encoder, load it back with load_preview and print the
// loaded arrows (logical = 1: mod types as logical ID and the extra a mod sees).
static VecU8 save_reload(int raw) {
    static uint8_t ent[4096][16];
    size_t n = collect_chunks(M, ent, 4096);
    static uint8_t out[1 << 16]; memset(out, 0, sizeof out); uint32_t cnt = 0;
    ((build_save_fn)(base + VA_BUILD_SAVE))(out, ent, n, NULL, NULL, NULL, &cnt, (void *)(base + VA_IS_SAVEABLE));
    VecU8 enc = {0};
    ((encode_save_fn)(base + VA_ENCODE_SAVE))(&enc, out);
    printf("saved: %zu chunks, %zu bytes (count field %u)\n", n, enc.len, cnt);
    static uint64_t lo[1024]; memset(lo, 0, sizeof lo);
    ((load_preview_fn)(base + VA_LOAD_PREVIEW))(lo, enc.ptr, enc.len);
    if (raw) { printf("load_preview out:"); for (int i = 0; i < 6; i++) printf(" %#llx", (unsigned long long)lo[i]); printf("\n"); }
    // lo[0..2] = Vec<(u32 key, Rc<RefCell<Chunk>>)>: the loaded chunks
    uint8_t *e = (uint8_t *)lo[1];
    for (size_t i = 0; i < lo[2]; i++) {
        uint32_t k = *(uint32_t *)(e + i * 16); uint8_t *c = *(uint8_t **)(e + i * 16 + 8);
        int cx = (int16_t)(k >> 16), cy = (int16_t)k;
        for (int idx = 0; idx < 256; idx++) {
            uint8_t *r = c + CH_CELLS + idx * 12;
            if (!r[R_TYPE]) continue;
            if (raw) printf("loaded: (%d,%d) type %d rot %d\n", cx * 16 + (idx & 15), cy * 16 + (idx >> 4), r[R_TYPE], r[R_ROT] & 3);
            else if (is_host(r[R_TYPE])) printf("loaded: (%d,%d) L%d e%d rot %d\n", cx * 16 + (idx & 15), cy * 16 + (idx >> 4), rec_logical(r), rec_extra(r), r[R_ROT] & 3);
        }
    }
    return enc;
}
static void t50(void) {
    for (int i = 0; i < 3; i++) step();
    int types[] = { 44, 50, 63 };
    for (int k = 0; k < 3; k++) put(k * 2, 0, types[k], 1);
    put(-1, 0, T_NORMAL, 1);                       // a normal arrow pointing into the type-44 cell
    for (int t = 0; t < 5; t++) {
        if (t == 1) g_add_in(M, -1, 0, 0);
        step();
        printf("t%d:", t);
        for (int k = 0; k < 3; k++) { uint8_t *r = rec_at(M, k * 2, 0); printf("  (%d,0) type %d rot %d sig %d", k * 2, r ? r[R_TYPE] : -1, r ? r[R_ROT] & 3 : -1, r ? r[R_SIGNAL] : -1); }
        printf("\n");
    }
    VecU8 enc = save_reload(1);
    FILE *f = fopen("t50_save.bin", "wb"); if (f) { fwrite(enc.ptr, 1, enc.len, f); fclose(f); }
}
#else
static void t50(void) { printf("t50: Linux only\n"); }
static VecU8 save_reload(int raw) { (void)raw; printf("save/load: Linux only\n"); return (VecU8){0}; }
#endif

// ---- API 2 scenarios (AM_API2=1) with the mods in src/tests/mods.
// AM_MENU=1 (Linux): run the main menu's label formatting exactly as MainMenuPageUi::view does
// (format(template, [&slot as Display])) after arrowmods patched it, and print the result
#ifndef _WIN32
static void menu(void) {
    typedef void (*fmt_fn)(VecU8 *out, const void *tmpl, const void *args);
    fmt_fn f = *(fmt_fn *)(base + 0x54b7460);
    struct { const void *val; uintptr_t fn; } arg = { (void *)(base + MENU_SLOT), base + 0x47c3770 };
    VecU8 out = {0};
    f(&out, (void *)(base + MENU_TMPL), &arg);
    printf("menu_ok %d label: [%.*s]\n", menu_ok, (int)out.len, (const char *)out.ptr);
}
#else
static void menu(void) { printf("menu_ok %d\n", menu_ok); }
#endif
// AM_NAMES=1: print the game's name for every type (handy for finding type numbers)
static void names(void) {
    for (int t = 1; t < 44; t++) {
        uint64_t o[3] = {0};
        ((desc_fn)(base + FN[F_DESC].va))(o, 0, "name", 4, (uint32_t)t);
        if (o[0] != (uint64_t)-1) printf("type %d: %.*s\n", t, (int)o[2], (const char *)(uintptr_t)o[1]);
    }
}
static void api2(void) {
    int relay = am_type_lookup("a_relay:relay"), pusher = am_type_lookup("b_pusher:pusher");
    int watch = am_type_lookup("c_watch:watch"), pulse = am_type_lookup("d_jsmod:pulse"), twin = am_type_lookup("e_native:twin");
    printf("ids: relay %d pusher %d watch %d pulse %d twin %d\n", relay, pusher, watch, pulse, twin);
    // names and hover text, through the game's own lookup (hooked)
    {
        static const char *keys[] = { "name", "activates", "activation", "always" };
        int types[] = { T_NORMAL, L_byte(relay), L_byte(pusher), L_byte(twin), 60 };   // the game asks with toolbar bytes
        for (int k = 0; k < 5; k++) for (int f = 0; f < 4; f++) {
            uint64_t o[3] = {0};
            ((desc_fn)(base + FN[F_DESC].va))(o, 0, keys[f], strlen(keys[f]), (uint32_t)types[k]);
            if (o[0] == (uint64_t)-1) printf("text type %d %s: (none)\n", types[k], keys[f]);
            else printf("text type %d %s: %.*s\n", types[k], keys[f], (int)(o[2] > 120 ? 120 : o[2]), (const char *)(uintptr_t)o[1]);
        }
    }
    for (int i = 0; i < 3; i++) step();
    int p1[] = { 1 };
    // S1: relay (new type, soft send rule) vs a normal arrow: same timing
    put(0, 0, T_NORMAL, 1); put(1, 0, relay, 1); put(2, 0, T_NORMAL, 1);
    put(0, 2, T_NORMAL, 1); put(1, 2, T_NORMAL, 1); put(2, 2, T_NORMAL, 1);
    // S2: two pushers aim at the same empty cell (2,10): only one move may win
    put(0, 11, T_NORMAL, 0); put(0, 10, pusher, 1); put(1, 10, T_NORMAL, 0);
    put(4, 11, T_NORMAL, 0); put(4, 10, pusher, 3); put(3, 10, T_NORMAL, 2);
    // S3: pusher moves a spent one-tick block (type 9): it must stay spent (signal 2)
    put(0, 31, T_NORMAL, 0); put(0, 30, pusher, 1); put(1, 30, 9, 1);
    // S4: late phase: a pusher moves an arrow behind a watcher; the watcher sees it the same tick
    put(7, 41, T_NORMAL, 0); put(7, 40, pusher, 1); put(8, 40, T_NORMAL, 2); put(10, 40, watch, 1); put(11, 40, T_NORMAL, 0);
    // S5: JS pulse counter, fed 3 ticks
    put(0, 50, T_NORMAL, 1); put(1, 50, pulse, 1);
    // S6: native twin: sends forward and backward, rotates the arrow on its right
    put(1, 61, T_NORMAL, 0); put(1, 60, twin, 1); put(2, 60, T_NORMAL, 1); put(0, 60, T_NORMAL, 3);
    // S7: a twin and a built-in rotator act on the same arrow in one tick: one turn, not two
    put(20, 61, T_NORMAL, 0); put(20, 60, twin, 0); put(21, 60, T_NORMAL, 0); put(22, 60, T_ROTATOR, 3); put(23, 60, T_NORMAL, 3);
    for (int i = 0; i < 3; i++) step();
    // let the arrow placed in S3 settle (type 9 fires once when placed)
    static const int A[][2] = { {0,0},{1,0},{2,0} }, N[][2] = { {0,2},{1,2},{2,2} };
    static const int C[][2] = { {0,10},{1,10},{2,10},{3,10},{4,10} };
    static const int K[][2] = { {0,30},{1,30},{2,30} };
    static const int W[][2] = { {7,40},{8,40},{9,40},{10,40},{11,40} };
    static const int P[][2] = { {0,50},{1,50} };
    static const int TW[][2] = { {1,61},{1,60},{2,60},{0,60},{1,59} };
    static const int R2[][2] = { {20,60},{21,60},{22,60},{23,60} };
    printf("== S1 relay (new type 44+, send rule only), then a normal-arrow control row\n");
    for (int t = 0; t < 5; t++) { if (t == 1) { g_add_in(M, 0, 0, 0); g_add_in(M, 0, 2, 0); } step(); show(t, A, 3); show(t, N, 3); }
    printf("== S2 two pushers, same target cell (2,10)\n");
    for (int t = 0; t < 4; t++) { if (t == 1) { g_add_in(M, 0, 11, 0); g_add_in(M, 4, 11, 0); } step(); show(t, C, 5); }
    printf("== S3 pusher moves a spent one-tick block\n");
    for (int t = 0; t < 4; t++) { if (t == 1) g_add_in(M, 0, 31, 0); step(); show(t, K, 3); }
    printf("== S4 late: watcher at (10,40) sees the arrow pushed to (9,40), (11,40) lights next tick\n");
    for (int t = 0; t < 5; t++) { if (t == 1) g_add_in(M, 7, 41, 0); step(); show(t, W, 5); }
    printf("== S5 JS pulse counter fed 3 ticks\n");
    { int pz[] = { 1, 2, 3 }; row("", 50, 6, pz, 3, 0, P, 2); }
    printf("== S6 native twin\n");
    for (int t = 0; t < 5; t++) { if (t == 1) g_add_in(M, 1, 61, 0); step(); show(t, TW, 5); }
    printf("== S7 twin (up, turns (21,60)) and built-in rotator (left, turns (21,60)) in the same tick\n");
    put(22, 61, T_NORMAL, 0);
    for (int t = 0; t < 5; t++) { if (t == 1) { g_add_in(M, 20, 61, 0); g_add_in(M, 22, 61, 0); } step(); show(t, R2, 4); }
    // S8: a projectile hits a mod arrow (relay): it relays like a normal arrow and sees hit = true
    put(0, 70, T_NORMAL, 1); put(1, 70, 30, 1); put(4, 70, relay, 1); put(5, 70, T_NORMAL, 1);
    for (int i = 0; i < 3; i++) step();
    static const int S8[][2] = { {2,70},{3,70},{4,70},{5,70} };
    printf("== S8 projectile hits a relay\n");
    for (int t = 0; t < 8; t++) { if (t == 1) g_add_in(M, 0, 70, 0); step(); show(t, S8, 4); }
    // S9: glow colours: violet (glow = 7), green (glow = true) and dark (glow = false) fed by normal arrows
    {
        int violet = am_type_lookup("g_glow:violet"), green = am_type_lookup("g_glow:green"), dark = am_type_lookup("g_glow:dark");
        put(0, 80, T_NORMAL, 1); put(1, 80, violet, 1);
        put(0, 82, T_NORMAL, 1); put(1, 82, green, 1);
        put(0, 84, T_NORMAL, 1); put(1, 84, dark, 1);
        for (int i = 0; i < 3; i++) step();
        static const int G[][2] = { {1,80},{1,82},{1,84} };
        printf("== S9 glow colours: violet 7, green 4, dark 0 (signal of the three arrows)\n");
        for (int t = 0; t < 5; t++) { if (t == 1) { g_add_in(M, 0, 80, 0); g_add_in(M, 0, 82, 0); g_add_in(M, 0, 84, 0); } step(); show(t, G, 3); }
    }
}

// ---- 2.4 variant types (AM_MANY=1) with the mods in src/tests/many: more than 20 mod types.
typedef uint64_t (*encode_fn)(const uint8_t *rec, uint32_t cell, const void *info);
#ifdef _WIN32
#define VA_ENCODE 0x7c39b0
#else
#define VA_ENCODE 0x47621a0
#endif
static void put_L(int x, int y, int L, int rot) {     // a logical type: host cell + variant in extra
    put(x, y, L, rot);
}
static void show_L(int t, const int (*c)[2], int n) {
    printf("t%-3d", t);
    for (int i = 0; i < n; i++) {
        uint8_t *r = rec_at(M, c[i][0], c[i][1]);
        if (!r || !r[R_TYPE]) { printf(" | (%d,%d) --", c[i][0], c[i][1]); continue; }
        printf(" | (%d,%d) L%d s%d e%d", c[i][0], c[i][1], rec_logical(r), r[R_SIGNAL], rec_extra(r));
    }
    printf("\n");
}
static uint8_t *fake_ui;
static void fake_layout(void *ui) {               // stands in for refresh_layout: what does it see?
    printf("layout on page %d: configuration %s\n", page + 1,
           *(uint64_t *)((uint8_t *)ui + UI_CFG_A) == (uint64_t)-1 && *(uint64_t *)((uint8_t *)ui + UI_CFG_B) == 0 ? "hidden" : "used");
}
static void many(void) {
    {   // the game's own default toolbar (through the hook, so the mods' rows come after it)
        VecVecU8 d = {0};
        ((fn6)(base + FN[F_TOOLBAR].va))(&d, 0, 0, 0, 0, 0);
        printf("default toolbar (%zu groups):", d.len);
        for (size_t i = 0; i < d.len; i++) { printf(" ["); for (size_t j = 0; j < d.ptr[i].len; j++) printf("%s%d", j ? "," : "", d.ptr[i].ptr[j]); printf("]"); }
        printf("\n");
    }
    static const char *keys[] = { "m_bulk:t1", "m_bulk:t19", "m_bulk:t20", "m_bulk:t21", "m_bulk:t22", "m_bulk:t25",
                                  "m_bulk:t26", "m_bulk:t45", "n_js:first", "n_js:second", "n_js:third", "old:gone" };
    for (int i = 0; i < 12; i++) {
        int L = am_type_lookup(keys[i]);
        printf("%-12s L %-3d host %-3d variant %d byte %d\n", keys[i], L, L ? L_host(L) : 0, L ? L_var(L) : 0, L ? L_byte(L) : 0);
    }
    printf("atlas rows %d, variants drawn %d, aliases ok %d, mod pages %d, groups:", atlas_rows, variants_drawn, aliases_ok, npages);
    for (int g = 0; g < nmgroups; g++) { printf(" p%d%s[", mgroups[g].page, mgroups[g].mod_first ? "*" : ""); for (int i = 0; i < mgroups[g].r.n; i++) printf("%s%d", i ? "," : "", mgroups[g].r.t[i]); printf("]"); }
    printf("\nhost row:");
    for (int i = 0; i < hostrow.n; i++) printf(" %d", hostrow.t[i]);
    printf("\n");
    // hover text for toolbar bytes: a host (variant 0), aliases, the "unknown variant" byte
    {
        int bytes[] = { 44, 65, 67, 93, 94, B_UNKNOWN };
        for (int k = 0; k < 6; k++) for (int f = 0; f < 2; f++) {
            static const char *fk[] = { "name", "activation" };
            uint64_t o[3] = {0};
            ((desc_fn)(base + FN[F_DESC].va))(o, 0, fk[f], strlen(fk[f]), (uint32_t)bytes[k]);
            if (o[0] == (uint64_t)-1) printf("text byte %d %s: (none)\n", bytes[k], fk[f]);
            else printf("text byte %d %s: %.*s\n", bytes[k], fk[f], (int)o[2], (const char *)(uintptr_t)o[1]);
        }
    }
    // the sprite byte the renderer gets for a cell (encode_chunk_arrow_instance, through the cave)
    {
        int Ls[] = { 1, 44, 63, 64, 67, 90, 92 };
        uint8_t info[64] = {0};
        printf("encoded sprite byte:");
        for (int k = 0; k < 7; k++) {
            uint8_t rec[12] = {0};
            int L = Ls[k];
            rec[R_TYPE] = (uint8_t)L_host(L); rec[1] = (uint8_t)L_var(L); rec[0] = 5;
            uint64_t o = ((encode_fn)(base + VA_ENCODE))(rec, 3, info);
            printf(" L%d->%d", L, (int)((o >> 16) & 0xff));
        }
        uint8_t rec[12] = {0}; rec[R_TYPE] = 45; rec[1] = 200;    // a variant nobody defined
        uint64_t o = ((encode_fn)(base + VA_ENCODE))(rec, 3, info);
        printf(" undefined->%d\n", (int)((o >> 16) & 0xff));
    }
    // picking a toolbar byte: what SelectedMap gets
    {
        int bytes[] = { 1, 44, 65, 67, 93 };
        printf("picked:");
        for (int k = 0; k < 5; k++) {
            uint64_t pk = am_unalias_packed(((uint64_t)bytes[k] << 16) | (1ull << 24));
            printf(" byte %d -> type %d extra %#x rot %d;", bytes[k], (int)((pk >> 16) & 0xff), (unsigned)(pk & 0xffff), (int)((pk >> 24) & 0xff));
        }
        printf("\n");
    }
    // the atlas: grown, mod pictures in their cells
    if (orig_tex) {
        uint64_t out[5] = {0};
#ifdef _WIN32
        const uint8_t *atlas = (const uint8_t *)(base + 0x2571583);
#else
        const uint8_t *atlas = (const uint8_t *)(base + 0x131a3e4);
#endif
        ((tex_fn)(base + FN[F_TEX].va))(out, atlas, 0x1ed1b, "atlas.png", 9);
        ImageBuf *im = (ImageBuf *)out;
        printf("atlas %ux%u:", im->w, im->h);
        int bytes[] = { 44, 45, 64, 65, 67, 91, 93, 94 };
        for (int k = 0; k < 8; k++) {
            int idx = bytes[k] - 1, x0 = (idx % 8) * CELL, y0 = (idx / 8) * CELL;
            unsigned a = 0, r = 0, g = 0, b = 0;
            if ((uint32_t)(y0 + CELL) <= im->h)
                for (int y = 0; y < CELL; y += 4) for (int x = 0; x < CELL; x += 4) {
                    const uint8_t *p = im->ptr + ((size_t)(y0 + y) * 2048 + x0 + x) * 4;
                    r += p[0]; g += p[1]; b += p[2]; a += p[3];
                }
            const char *what = !a ? "empty" : (r == g && g == b) ? "grey" : g > r / 2 && r > b ? "gold" : r > g && r > b ? "red" : "blue";
            printf(" %d:%s", bytes[k], what);
        }
        printf("\n");
    }
    // toolbar pages: a fake game object with Controls and the toolbar at their offsets
    {
#define PRINT_ROWS(tag, vv) do { printf("%s:", tag); for (size_t i = 0; i < (vv)->len; i++) { printf(" ["); for (size_t j = 0; j < (vv)->ptr[i].len; j++) printf("%s%d", j ? "," : "", (vv)->ptr[i].ptr[j]); printf("]"); } printf("\n"); } while (0)
        static uint8_t obj[0x8000]; memset(obj, 0, sizeof obj);
        uint8_t *ctl = obj + 0x1000, *ui = obj + 0x6000;
        VecVecU8 *cv = ctl_groups(ctl), *uv = (VecVecU8 *)(ui + UI_GROUPS);
        VecVecU8 rights = { 0, NULL, 0 }; uint8_t g0[] = { 1, 2 }; add_row(&rights, g0, 2);
        void *saved_ui = ui_toolbar, *saved_ctl = ui_controls;
        note_rights(ui, &rights); *uv = rights;          // what set_player_rights does
        VecVecU8 crights = { 0, NULL, 0 }; add_row(&crights, g0, 2);
        note_crights(ctl, &crights); *cv = crights;
        note_controls(ctl);
        am_no_layout = 1;
        PRINT_ROWS("page 1 (normal toolbar)", uv);
        PRINT_ROWS("controls (always)", cv);
        for (int i = 0; i < npages + 1; i++) { am_page_set(page + 1); printf("] -> page %d: ", page + 1); PRINT_ROWS("toolbar", uv); }
        am_page_set(page - 1); printf("[ -> page %d: ", page + 1); PRINT_ROWS("toolbar", uv);
        PRINT_ROWS("controls after flips", cv);
        am_page_set(0);
        for (int i = 0; i < 3; i++) { am_page_next_mod(1); printf("Shift+] -> page %d\n", page + 1); }
        for (int i = 0; i < 3; i++) { am_page_next_mod(-1); printf("Shift+[ -> page %d\n", page + 1); }
        am_page_set(2);
        VecVecU8 r2 = { 0, NULL, 0 }; add_row(&r2, g0, 2);
        free_groups(uv); note_rights(ui, &r2); *uv = r2;   // new rights while on a mod page
        printf("new rights on a mod page -> page %d: ", page + 1); PRINT_ROWS("toolbar", uv);
        am_page_set(1); am_page_set(0); PRINT_ROWS("and back", uv);
        VecVecU8 keep = *uv; uv->ptr = (VecU8 *)obj;      // the toolbar's list replaced by the game
        printf("flip after the list changed: %d (page %d)\n", am_page_set(1), page + 1);
        *uv = keep;
        // a map with a saved toolbar layout ("Configure toolbar"): mod pages are laid out without it
        {
            uint64_t *cfa = (uint64_t *)(ui + UI_CFG_A), *cfb = (uint64_t *)(ui + UI_CFG_B);
            *cfa = 9; *cfb = 3;                             // "a configuration is present"
            layout_fn keep_layout = orig_layout; orig_layout = fake_layout; fake_ui = ui;
            am_no_layout = 0;
            am_page_set(0); am_page_set(1); am_page_set(2); am_page_set(0);
            printf("after the flips the configuration is %s\n", *cfa == 9 && *cfb == 3 ? "unchanged" : "CHANGED");
            orig_layout = keep_layout; *cfa = 0; *cfb = 0;
        }
        am_no_layout = 0; ui_toolbar = saved_ui; ui_controls = saved_ctl;
    }
    // behaviour per variant: same host 44, three variants with different rules; fed from the left
    for (int i = 0; i < 3; i++) step();
    int t1 = am_type_lookup("m_bulk:t1"), t20 = am_type_lookup("m_bulk:t20"), t21 = am_type_lookup("m_bulk:t21");
    int t25 = am_type_lookup("m_bulk:t25"), t26 = am_type_lookup("m_bulk:t26"), second = am_type_lookup("n_js:second");
    int Ls[3] = { t1, t20, t21 };           // hosts 44, 44+? (printed above), forward / right / forward
    for (int k = 0; k < 3; k++) {
        int y = k * 4;
        put(0, y, T_NORMAL, 1); put_L(1, y, Ls[k], 1); put(2, y, T_NORMAL, 1); put(1, y + 1, T_NORMAL, 2);
    }
    // t25 counts powered ticks in extra (variant kept); t26 places n_js:third in front of it
    put(0, 20, T_NORMAL, 1); put_L(1, 20, t25, 1);
    put(0, 24, T_NORMAL, 1); put_L(1, 24, t26, 1);
    // the JS "second" (late) next to a t25 cell, to see get() from JS: logical type and low extra
    put(0, 28, T_NORMAL, 1); put_L(1, 28, t25, 1); g_set_extra(M, 1, 28, (L_var(t25) << 8) | 9, 0); put_L(2, 28, second, 1); put(3, 28, T_NORMAL, 1);
    for (int i = 0; i < 3; i++) step();
    static const int C[][2] = { {1,0},{2,0},{1,1}, {1,4},{2,4},{1,5}, {1,8},{2,8},{1,9} };
    static const int D[][2] = { {1,20}, {1,24}, {2,24}, {1,28}, {2,28} };
    printf("== variants of one pool: t1 (forward), t20 (right), t21 (forward)\n");
    for (int t = 0; t < 4; t++) { if (t == 1) for (int k = 0; k < 3; k++) g_add_in(M, 0, k * 4, 0); step(); show_L(t, C, 9); }
    printf("== t25 counts in extra, t26 places a JS type, JS late reads a variant\n");
    for (int t = 0; t < 6; t++) { if (t >= 1 && t <= 3) { g_add_in(M, 0, 20, 0); g_add_in(M, 0, 24, 0); g_add_in(M, 0, 28, 0); } step(); show_L(t, D, 5); }
    if (getenv("AM_MANYSAVE")) { printf("== save and load back (variants are kept)\n"); save_reload(0); }
}

// ---- a.inputs and the only_one mod (AM_INPUTS=1) with tests/compat/only_one and the probes in tests/inputs.
// A target at (1,y) faces right; feeders point into it from the left, below and above.
static void feeders(int y, int target) {
    put(1, y, target, 1); put(2, y, T_NORMAL, 1);
    put(0, y, T_NORMAL, 1); put(1, y + 1, T_NORMAL, 0); put(1, y - 1, T_NORMAL, 2);
}
static void feed(int y, int n) {
    if (n > 0) g_add_in(M, 0, y, 0);
    if (n > 1) g_add_in(M, 1, y + 1, 0);
    if (n > 2) g_add_in(M, 1, y - 1, 0);
}
static void inputs(void) {
    int one = am_type_lookup("only_one:only_one");
    int probe[3] = { am_type_lookup("probe_js:p"), am_type_lookup("probe_lua:p"), am_type_lookup("probe_py:p") };
    static const char *lang[3] = { "js", "lua", "py" };
    printf("ids found: %d\n", one && probe[0] && probe[1] && probe[2]);
    for (int i = 0; i < 3; i++) step();
    for (int n = 0; n <= 3; n++) feeders(n * 5, one);
    for (int k = 0; k < 3; k++) for (int n = 0; n <= 3; n++) feeders(100 + k * 30 + n * 5, probe[k]);
    // gates feeding a gate: C at (21,0) faces right, fed by gate A on its left and gate B below it
    for (int n = 1; n <= 2; n++) {
        int y = n * 10;
        put(21, y, one, 1); put(22, y, T_NORMAL, 1);
        put(20, y, one, 1); put(19, y, T_NORMAL, 1);
        put(21, y + 1, one, 0); put(21, y + 2, T_NORMAL, 0);
    }
    put(40, 0, one, 1); put(41, 0, T_NORMAL, 1);       // player input straight into the gate
    for (int i = 0; i < 3; i++) step();
    for (int n = 0; n <= 3; n++) {
        int y = n * 5;
        const int c[][2] = { { 1, y }, { 2, y } };
        printf("== only_one with %d input(s)\n", n);
        for (int t = 0; t < 5; t++) { if (t == 1) feed(y, n); step(); show(t, c, 2); }
    }
    for (int k = 0; k < 3; k++) for (int n = 0; n <= 3; n++) {
        int y = 100 + k * 30 + n * 5, most = 0;
        for (int t = 0; t < 5; t++) {
            if (t == 1) feed(y, n);
            step();
            uint8_t *r = rec_at(M, 1, y);
            if (r && rec_extra(r) > most) most = rec_extra(r);
        }
        printf("%s probe, %d fed: a.inputs peaked at %d\n", lang[k], n, most);
    }
    for (int n = 1; n <= 2; n++) {
        int y = n * 10;
        const int c[][2] = { { 20, y }, { 21, y + 1 }, { 21, y }, { 22, y } };
        printf("== %d gate(s) feeding a gate\n", n);
        for (int t = 0; t < 7; t++) {
            if (t == 1) { g_add_in(M, 19, y, 0); if (n == 2) g_add_in(M, 21, y + 2, 0); }
            step(); show(t, c, 4);
        }
    }
    static const int D[][2] = { { 40, 0 }, { 41, 0 } };
    printf("== player input straight into the gate\n");
    for (int t = 0; t < 4; t++) { if (t == 1) g_add_in(M, 40, 0, 0); step(); show(t, D, 2); }
}


// ---- notgates and spreader mods (AM_NOTGATES=1) with src/mods/notgates and src/mods/spreader.
// Gates: same layout as the only_one test (target at (1,y), feeders left, below, above).
// Spreaders: nets of spreader arrows fed by a normal arrow; checks same-tick lighting, the
// 16-step limit, a source in the middle, no feedback into the feeding arrow, no diagonal links.
static void notgates(void) {
    int nand = am_type_lookup("notgates:nand"), xnor = am_type_lookup("notgates:xnor");
    int spr = am_type_lookup("spreader:spreader");
    printf("ids found: %d\n", nand && xnor && spr);
    for (int i = 0; i < 3; i++) step();
    for (int n = 0; n <= 3; n++) { feeders(n * 5, nand); feeders(20 + n * 5, xnor); }
    for (int i = 0; i < 3; i++) step();
    for (int k = 0; k < 2; k++) for (int n = 0; n <= 3; n++) {
        int y = (k ? 20 : 0) + n * 5;
        const int c[][2] = { { 1, y }, { 2, y } };
        printf("== %s with %d input(s)\n", k ? "xnor" : "nand", n);
        for (int t = 0; t < 5; t++) { if (t == 1) feed(y, n); step(); show(t, c, 2); }
    }
    // S1: five spreaders in a row fed from the left; an output arrow above the last one
    for (int x = 0; x < 5; x++) put(x, 50, spr, 0);
    put(-1, 50, T_NORMAL, 1); put(4, 49, T_NORMAL, 0); put(2, 51, T_NORMAL, 0);
    // S2: twenty spreaders in a row, fed at one end: cells 0..16 light, 17.. stay off
    for (int x = 0; x < 20; x++) put(x, 60, spr, 0);
    put(-1, 60, T_NORMAL, 1);
    // S3: forty-one in a row, fed in the middle from below: 20 +- 16
    for (int x = 0; x <= 40; x++) put(x, 70, spr, 0);
    put(20, 71, T_NORMAL, 0);
    // S4: a gap breaks the net
    for (int x = 0; x < 3; x++) put(x, 80, spr, 0);
    for (int x = 4; x < 7; x++) put(x, 80, spr, 0);
    put(-1, 80, T_NORMAL, 1);
    // S5: a diagonal neighbour is not connected
    put(0, 90, spr, 0); put(1, 91, spr, 0); put(-1, 90, T_NORMAL, 1);
    for (int i = 0; i < 3; i++) step();
    {
        const int c[][2] = { { -1, 50 }, { 0, 50 }, { 2, 50 }, { 4, 50 }, { 4, 49 }, { 2, 51 } };
        printf("== spreader row of 5 (the feeding arrow at -1 must light once)\n");
        for (int t = 0; t < 8; t++) { if (t == 1) g_add_in(M, -1, 50, 0); step(); show(t, c, 6); }
    }
    {
        const int c[][2] = { { 0, 60 }, { 8, 60 }, { 16, 60 }, { 17, 60 }, { 19, 60 } };
        printf("== spreader row of 20, fed at the end\n");
        for (int t = 0; t < 5; t++) { if (t == 1) g_add_in(M, -1, 60, 0); step(); show(t, c, 5); }
    }
    {
        const int c[][2] = { { 3, 70 }, { 4, 70 }, { 20, 70 }, { 36, 70 }, { 37, 70 } };
        printf("== spreader row of 41, fed in the middle\n");
        for (int t = 0; t < 5; t++) { if (t == 1) g_add_in(M, 20, 71, 0); step(); show(t, c, 5); }
    }
    {
        const int c[][2] = { { 0, 80 }, { 2, 80 }, { 4, 80 }, { 6, 80 } };
        printf("== spreader row with a gap\n");
        for (int t = 0; t < 5; t++) { if (t == 1) g_add_in(M, -1, 80, 0); step(); show(t, c, 4); }
    }
    {
        const int c[][2] = { { 0, 90 }, { 1, 91 } };
        printf("== spreaders touching only at a corner\n");
        for (int t = 0; t < 5; t++) { if (t == 1) g_add_in(M, -1, 90, 0); step(); show(t, c, 2); }
    }
}

// ---- toolbar tooltips (AM_TOOLTIP=1, Linux build only): the game's own arrow_tooltip::text_for_arrow,
// which returns None (no tooltip at all) unless the type has both a name and an "activates" line.
#define VA_TEXT_FOR_ARROW 0x4754df0
static void tooltip(void) {
#ifndef _WIN32
    typedef void (*text_fn)(uint64_t *out, uint32_t type);
    static const char *mods[] = { "only_one:only_one", "probe_py:p", "probe_js:p", "probe_lua:p" };
    int ids[] = { T_NORMAL, am_type_lookup(mods[0]), am_type_lookup(mods[1]), am_type_lookup(mods[2]), am_type_lookup(mods[3]),
                  T_ROTATOR, T_DETECTOR, T_RECEIVER, T_SENDER, 36, 37, 39 };   // the rest are taken over
    for (int i = 0; i < 12; i++) {
        static uint64_t out[64];
        int byte = L_byte(ids[i]);
        ((text_fn)(base + VA_TEXT_FOR_ARROW))(out, (uint32_t)byte);
        printf("type %d: toolbar tooltip %s\n", ids[i], out[0] == (uint64_t)-1 ? "MISSING" : "shown");
        static const char *keys[] = { "name", "activates", "activation" };
        for (int f = 0; f < 3; f++) {
            uint64_t o[3] = {0};
            ((desc_fn)(base + FN[F_DESC].va))(o, 0, keys[f], strlen(keys[f]), (uint32_t)byte);
            if (o[0] == (uint64_t)-1) printf("  %s: (none)\n", keys[f]);
            else printf("  %s: %.*s\n", keys[f], (int)o[2], (const char *)(uintptr_t)o[1]);
        }
    }
#endif
}

// ---- custom colours (AM_COLOURS=1) with the mods in tests/colours. Dumps the colour functions as they
// are in memory (colour_<n>.wgsl) so they can be checked with a shader compiler.
static void colours(void) {
    printf("colours patched %d\n", colours_ok);
#ifndef _WIN32
    typedef uint64_t (*enc_fn)(const uint8_t *rec, uint32_t cell, const uint8_t *params);
    static const uint8_t params[64];
    printf("signal as the shader gets it:");
    for (int v = 0; v <= 15; v++) {
        uint8_t rec[12] = {0};
        rec[R_TYPE] = 1; rec[R_SIGNAL] = (uint8_t)v;
        printf(" %d>%d", v, (int)(((enc_fn)(base + 0x47621a0))(rec, 0, params) >> 27 & 15));
    }
    printf("\n");
#endif
    printf("clamp: %.8s\n", (const char *)(base + COL_CLAMP));
    printf("lamp dot cap: %.27s\n", (const char *)(base + LAMP_DOT));
    // lamps: a white one (colour 0) lights with signal 7, a coloured one keeps its colour. The patch is
    // in each of the three update_tick copies, so each one is run.
    static const int extra_v[] = { 0, 16, 1, 7, 15 };
    for (int v = 0; v < 3; v++) {
        int y0 = v * 20;
        for (int k = 0; k < 5; k++) {
            put(0, y0 + k * 2, T_NORMAL, 1); put(1, y0 + k * 2, 27 + (k & 1), 1); g_set_extra(M, 1, y0 + k * 2, extra_v[k], 0);
        }
        for (int i = 0; i < 3; i++) step();
        for (int t = 0; t < 6; t++) {
            if (t >= 1 && t <= 3) for (int k = 0; k < 5; k++) g_add_in(M, 0, y0 + k * 2, 0);
            struct { size_t cap; void *ptr; size_t len; } stats = { 0, (void *)4, 0 };
            ((fn6)(base + FN[F_UT0 + v].va))(M, &stats, 0, 0, 0, 0);
            printf("lamps ut%d t%d:", v, t);
            for (int k = 0; k < 5; k++) { uint8_t *r = rec_at(M, 1, y0 + k * 2); printf(" %d=%d", extra_v[k], r[R_SIGNAL]); }
            printf("\n");
        }
    }
    typedef uint64_t (*view_fn)(uint64_t pos, uint64_t size, uint32_t colour, uint32_t x, uint32_t lamp, uint32_t y);
#ifdef _WIN32
    view_fn view = (view_fn)(base + 0x547470);
#else
    view_fn view = (view_fn)(base + 0x45877f0);
#endif
    const float wh[2] = { 288.0f, LAMP_HEIGHT };
    uint64_t size; memcpy(&size, wh, sizeof size);
    for (int lamp = 1; lamp >= 0; lamp--) {
        lamp_swatches = 0;
        uint64_t element = view(0, size, lamp ? 9 : 1, 0, (uint32_t)lamp, 0);
        printf("%s menu: built %d, %d buttons added\n", lamp ? "lamp" : "wall", element != 0, lamp_swatches);
    }
    for (size_t i = 0; i < NCOL_SH; i++) {
        char name[32]; snprintf(name, sizeof name, "colour_%d.wgsl", (int)i);
        FILE *f = fopen(name, "wb");
        if (f) { fwrite((const void *)(base + COL_SH[i].va), 1, COL_SH[i].len, f); fclose(f); }
    }
}

// AM_BENCH=1: place a dense NxN grid of a managed script type (default greenarrows rotator) and
// tick it many times under a timer. This stresses exactly the per-managed-arrow overhead arrowmods
// adds every tick (refresh, inputs_at, the rec_at passes, memo_reset and the binding dispatch).
//   AM_BENCH_N      grid side (default 100 -> 10000 arrows)
//   AM_BENCH_TICKS  ticks to time (default 2000)
//   AM_BENCH_TYPE   logical type to place (default 38 = rotator)
//   AM_BENCH_FEED   if set, feed a signal into one column each tick so some arrows are powered
#include <time.h>
static uint64_t bench_ns(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
}
static void bench(void) {
    int N = getenv("AM_BENCH_N") ? atoi(getenv("AM_BENCH_N")) : 100;
    int ticks = getenv("AM_BENCH_TICKS") ? atoi(getenv("AM_BENCH_TICKS")) : 2000;
    int type = getenv("AM_BENCH_TYPE") ? atoi(getenv("AM_BENCH_TYPE")) : 38;
    int feed = getenv("AM_BENCH_FEED") != NULL;
    for (int i = 0; i < 3; i++) step();
    for (int gx = 0; gx < N; gx++)
        for (int gy = 0; gy < N; gy++)
            put(gx, gy, type, gy & 3);
    for (int i = 0; i < 3; i++) step();   // let the managed list settle
    MapSt *m = map_find(M);
    printf("== bench: %dx%d grid of type %d, %d managed arrows, %d ticks%s\n",
           N, N, type, m ? (int)m->n : -1, ticks, feed ? ", fed" : "");
    uint64_t t0 = bench_ns();
    for (int t = 0; t < ticks; t++) {
        if (feed) for (int gy = 0; gy < N; gy++) g_add_in(M, 0, gy, 0);
        step();
    }
    uint64_t dt = bench_ns() - t0;
    double per_tick_us = (double)dt / ticks / 1000.0;
    double per_arrowtick_ns = (double)dt / ((double)ticks * (m ? (double)m->n : 1));
    printf("== bench: %.3f ms total, %.2f us/tick, %.2f ns/arrow-tick\n",
           dt / 1e6, per_tick_us, per_arrowtick_ns);
}

// AM_MAP=file: place a real map into M. The file is a flat list of six little-endian int32 per arrow
// (x, y, type, rotation, flip, extra), made from a copy of a saved map by tests/map_cells.py.
static int32_t (*map_cells)[6]; static size_t map_ncells;
static size_t load_map(const char *file, int *hist) {
    FILE *f = fopen(file, "rb"); if (!f) { printf("cannot open %s\n", file); return 0; }
    fseek(f, 0, SEEK_END); long len = ftell(f); rewind(f);
    map_cells = malloc(len + 1); map_ncells = fread(map_cells, 24, len / 24, f); fclose(f);
    for (size_t i = 0; i < map_ncells; i++) {
        int32_t *q = map_cells[i];
        Cell c = { 1, (uint8_t)q[2], (uint8_t)q[3], (uint8_t)q[4], (uint16_t)q[5], 0 };
        place(M, q[0], q[1], &c); hist[q[2] & 255]++;
    }
    return map_ncells;
}
static void press_buttons(void) {
    for (size_t i = 0; i < map_ncells; i++) if (map_cells[i][2] == 21 || map_cells[i][2] == 24) g_add_in(M, map_cells[i][0], map_cells[i][1], 0);
}
// Checksum of every arrow (type, rotation, flip, extra, signal), independent of chunk order.
static uint64_t map_hash(int *lit) {
    uint8_t *mp = (uint8_t *)M, *ctrl = *(uint8_t **)(mp + MAP_CTRL); size_t mask = *(size_t *)(mp + MAP_MASK);
    uint64_t sum = 0; int n = 0;
    if (*(size_t *)(mp + MAP_ITEMS)) for (size_t i = 0; i <= mask; i++) {
        if (ctrl[i] & 0x80) continue;
        uint8_t *c = *(uint8_t **)(ctrl - (i + 1) * 16 + 8);
        uint32_t cx = *(uint32_t *)(c + CH_CX), cy = *(uint32_t *)(c + CH_CY);
        for (uint32_t idx = 0; idx < 256; idx++) {
            uint8_t *r = c + CH_CELLS + idx * 12;
            if (!r[R_TYPE]) continue;
            uint64_t h = ((uint64_t)(cx * 65537u + cy) << 32) ^ (idx << 20) ^ ((uint32_t)r[R_TYPE] << 12) ^ ((r[R_ROT] & 3u) << 8) ^ ((r[R_FLIP] & 1u) << 10) ^ r[R_SIGNAL] ^ ((uint64_t)*(uint16_t *)r << 40);
            h = (h ^ (h >> 30)) * 0xbf58476d1ce4e5b9ull; h = (h ^ (h >> 27)) * 0x94d049bb133111ebull; sum += h ^ (h >> 31);
            n += r[R_SIGNAL] != 0;
        }
    }
    if (lit) *lit = n;
    return sum;
}
// AM_MAPBENCH=1: tick a real map (AM_MAP) for about AM_BENCH_MS milliseconds after a warm-up and
// split the time between the game's tick and arrowmods.
// AM_PROF=file (Linux): sample the call stack every CPU millisecond while the map bench is timed;
// tests/prof.py turns the file into a per-function report.
#ifndef _WIN32
#include <errno.h>
#include <execinfo.h>
#include <signal.h>
#include <sys/time.h>
#define PROF_DEPTH 16
static void *prof_s[20000][PROF_DEPTH]; static int prof_cnt;
static void prof_hit(int sig) { (void)sig; int e = errno; if (prof_cnt < 20000) backtrace(prof_s[prof_cnt++], PROF_DEPTH); errno = e; }
static void prof_run(int on) {
    if (!getenv("AM_PROF")) return;
    void *warm[4]; backtrace(warm, 4);          // loads the unwinder outside the signal handler
    signal(SIGPROF, prof_hit);
    struct itimerval it = { { 0, on ? 1000 : 0 }, { 0, on ? 1000 : 0 } }; setitimer(ITIMER_PROF, &it, NULL);
    if (on) return;
    FILE *f = fopen(getenv("AM_PROF"), "w"); if (!f) return;
    for (int i = 0; i < prof_cnt; i++) {
        for (int k = 2; k < PROF_DEPTH && prof_s[i][k]; k++) {   // 0, 1: the handler and the signal frame
            Dl_info d; if (!dladdr(prof_s[i][k], &d)) continue;
            fprintf(f, "%s+%lx ", strrchr(d.dli_fname, '/') ? strrchr(d.dli_fname, '/') + 1 : d.dli_fname, (long)((char *)prof_s[i][k] - (char *)d.dli_fbase));
        }
        fputc('\n', f);
    }
    fclose(f);
}
#else
static void prof_run(int on) { (void)on; }
#endif
// AM_TRACE=n: instead of timing, print the map's checksum after each of n ticks (buttons are pressed
// every 50 ticks). Two builds that behave the same print the same lines.
// AM_EDITS=n: also change the map about every n ticks, the same way in every run: place, remove, turn,
// mirror or relabel an arrow, click one, or put one back. Loop replay must notice each of them.
static uint32_t me_seed = 12345;
static uint32_t me_rand(uint32_t n) { me_seed = me_seed * 1664525u + 1013904223u; return (me_seed >> 12) % n; }
// AM_EDIT_LOCKS=1: every other edit is about locks instead. It puts a lock behind a random arrow with a
// source (type 2) feeding it, or takes such a source away or puts it back, so locks last many ticks.
static void lock_edit(void) {
    static int32_t src[256][3]; static uint32_t n;   // x, y, rotation of the sources
    static const int D[4][2] = { {0,-1},{1,0},{0,1},{-1,0} };
    int id = am_type_lookup("lock:lock");
    if (n && (n == 256 || me_rand(2))) {
        int32_t *q = src[me_rand(n)]; uint8_t *r = rec_at(M, q[0], q[1]);
        if (r && r[R_TYPE] == 2) g_remove(M, q[0], q[1], 0); else if (!r || !r[R_TYPE]) put(q[0], q[1], 2, q[2]);
        return;
    }
    int32_t *c = map_cells[me_rand((uint32_t)map_ncells)], d = (int32_t)me_rand(4), x = c[0] - D[d][0], y = c[1] - D[d][1];
    put(x, y, id, d); put(x - D[d][0], y - D[d][1], 2, d);
    src[n][0] = x - D[d][0]; src[n][1] = y - D[d][1]; src[n++][2] = d;
}
static void map_edit(void) {
    if (getenv("AM_EDIT_LOCKS") && me_rand(2)) { lock_edit(); return; }
    int32_t *q = map_cells[me_rand((uint32_t)map_ncells)], x = q[0] + (int32_t)me_rand(3) - 1, y = q[1] + (int32_t)me_rand(3) - 1;
    uint8_t *r = rec_at(M, x, y); int there = r && r[R_TYPE];
    static const uint8_t T[] = { 1, 2, 5, 8, 32, 36, 37, 38, 39, 40, 41 };
    switch (me_rand(7)) {
    case 0: if (!there) put(x, y, T[me_rand(sizeof T)], me_rand(4)); break;
    case 1: if (there) g_remove(M, x, y, 0); break;
    case 2: if (there) g_set_rot(M, x, y, me_rand(4), 0); break;
    case 3: if (there) g_set_flip(M, x, y, me_rand(2), 0); break;
    case 4: if (there) g_set_sig(M, x, y, me_rand(2)); break;
    default: if (there) g_add_in(M, x, y, 0); break;
    }
}
// AM_PLAYER=1 (Linux addresses only): what a player does, on top of AM_EDITS: undo and redo an edit, paste
// a block, restart (N), step back over a few ticks, and put arrows out or light them by hand.
#ifndef _WIN32
static uint64_t cell_cfg(int32_t x, int32_t y) { return ((uint64_t (*)(void *, uint64_t))(base + 0x4879310))(M, (uint64_t)(uint32_t)y << 32 | (uint32_t)x); }
static void cell_cfg_set(int32_t x, int32_t y, uint64_t v) { ((void (*)(void *, uint64_t, uint64_t))(base + FN[F_CELLCFG].va))(M, (uint64_t)(uint32_t)y << 32 | (uint32_t)x, v); }
static int back_asked, back_done;
static void player(void) {
    static struct { int32_t x, y; uint64_t v; } undo[64]; static int nu;
    int32_t *q = map_cells[me_rand((uint32_t)map_ncells)], x = q[0] + (int32_t)me_rand(3) - 1, y = q[1] + (int32_t)me_rand(3) - 1;
    uint8_t *r = rec_at(M, x, y); int there = r && r[R_TYPE];
    static int only = -1; if (only < 0) only = getenv("AM_PLAYER_ONLY") ? atoi(getenv("AM_PLAYER_ONLY")) : 99;
    switch (only < 99 ? (uint32_t)only : me_rand(12)) {
    case 0: case 1:                                            // an edit that can be undone
        if (nu == 64 || !there) break;
        undo[nu].x = x; undo[nu].y = y; undo[nu++].v = cell_cfg(x, y);
        if (me_rand(2)) g_set_rot(M, x, y, me_rand(4), 0); else g_remove(M, x, y, 0);
        break;
    case 2: case 3: case 4:                                    // undo; swapping the values makes the next one a redo
        if (nu) { int i = (int)me_rand(nu); uint64_t now = cell_cfg(undo[i].x, undo[i].y); cell_cfg_set(undo[i].x, undo[i].y, undo[i].v); undo[i].v = now; if (me_rand(2)) undo[i] = undo[--nu]; }
        break;
    case 5: case 6: {                                          // paste a block copied from elsewhere
        int32_t *f = map_cells[me_rand((uint32_t)map_ncells)]; int w = 2 + (int)me_rand(9), h = 2 + (int)me_rand(9);
        for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) { memo_reset(); Cell c = read_cell(M, f[0] + i, f[1] + j); if (c.present) { c.sig = 0; place(M, x + i, y + j, &c); } }
        break;
    }
    case 7: if (!me_rand(4)) ((void (*)(void *))(base + 0x487ddf0))(M); break;
    case 8: {
        uint64_t snap[16] = {0}; ((void (*)(void *, void *))(base + 0x4876990))(snap, M);
        for (int i = (int)me_rand(3); i > 0; i--) step();
        if (me_rand(2)) ((void (*)(void *, void *))(base + 0x4876990))((uint64_t[16]){0}, M);
        back_asked++; back_done += ((int (*)(void *, void *))(base + FN[F_SNAPSHOT].va))(M, snap) & 1;
        break;
    }
    default:                                                   // a handful of cells put out or lit
        for (int k = 0; k < 12; k++) { int32_t *c = map_cells[me_rand((uint32_t)map_ncells)]; memo_reset(); if (type_at(M, c[0], c[1])) { int v = me_rand(3) ? 0 : 5; if (getenv("AM_DUMP")) fprintf(stderr, "set (%d,%d) %d was %d\n", c[0], c[1], v, rec_at(M, c[0], c[1])[4]); g_set_sig(M, c[0], c[1], v); } }
    }
}
#else
static void player(void) {}
static int back_asked, back_done;
#endif
// What would be drawn again this frame: the chunks queued since the last call, which empties the queue.
static uint64_t redraw_hash(void) {
    uint8_t *mp = (uint8_t *)M, *ctrl = *(uint8_t **)(mp + MAP_CTRL); size_t mask = *(size_t *)(mp + MAP_MASK); uint64_t sum = 0;
    if (*(size_t *)(mp + MAP_ITEMS)) for (size_t i = 0; i <= mask; i++) {
        if (ctrl[i] & 0x80) continue;
        uint8_t *c = *(uint8_t **)(ctrl - (i + 1) * 16 + 8); uint64_t at = (uint64_t)*(uint32_t *)(c + CH_CX) << 32 | *(uint32_t *)(c + CH_CY);
        if (c[CF_REDRAW]) sum += mix64(at * 3 + (c[CF_INDRAW] != 0));
        if (c[CF_INDRAW]) F64(c, 0)--;                         // the queue's reference
        c[CF_REDRAW] = c[CF_INDRAW] = 0;
    }
    F64(mp, MF_REDRAW + 16) = 0;
    return sum;
}
static void maptrace(int n) {
    int acts = getenv("AM_PLAYER") != NULL, frame = getenv("AM_FRAME") ? atoi(getenv("AM_FRAME")) : 0;
    int hist[256] = {0}, lit, edits = getenv("AM_EDITS") ? atoi(getenv("AM_EDITS")) : 0, next = edits;
    if (getenv("AM_SEED")) me_seed = (uint32_t)atoi(getenv("AM_SEED"));
    for (int i = 0; i < 3; i++) step();
    load_map(getenv("AM_MAP"), hist);
    for (int t = 0; t < n; t++) {
        if (t % 50 == 1) press_buttons();
        if (edits && t == next) { map_edit(); next = t + 1 + (int)me_rand(3 * edits) / (me_rand(4) ? 1 : 8); }
        if (acts && !me_rand(6)) player();
        if (frame && t % frame == 0) printf("tdraw %016llx\n", (unsigned long long)redraw_hash());
        step();
        if (getenv("AM_DUMP") && t >= atoi(getenv("AM_DUMP")) && t <= atoi(getenv("AM_DUMP")) + 1)   // where two runs differ: diff their stderr
            for (size_t i = 0; i < map_ncells; i++) { uint8_t *r = rec_at(M, map_cells[i][0], map_cells[i][1]); int k = (map_cells[i][1] & 15) * 16 + (map_cells[i][0] & 15); uint8_t *c = r ? r - CH_CELLS - k * 12 : NULL;
                if (r) fprintf(stderr, "t%d (%d,%d) type %d rot %d flip %d signal %d in %d sent %d\n", t, map_cells[i][0], map_cells[i][1], r[2], r[3], r[8], r[4], c[CF_COUNT + k], F16(c, CF_SEND_P + k * 2) != 0xffff); }
        uint64_t h = map_hash(&lit); printf("t%d %016llx lit %d\n", t, (unsigned long long)h, lit);
        if (rec_changes) printf("tundo %016llx\n", (unsigned long long)rec_hash);
    }
    printf("replayed %llu of %d ticks, fast edits %llu, left to the game %llu, steps back %d of %d, recorded changes %llu, late calls skipped %llu\n", (unsigned long long)rp_total, n,
            (unsigned long long)fast_done, (unsigned long long)fast_slow, back_done, back_asked, (unsigned long long)rec_changes, (unsigned long long)watch_skips);
}
// AM_SIGDUMP=file (may be a pipe): tick AM_MAP AM_TRACE times and write what changed, for comparing with
// another engine. Per tick: number of buttons pressed before it, their indexes (+ 1<<30: held, not clicked), number of arrows whose
// signal changed, then index and signal of each (all int32; indexes count arrows in the map file).
// Buttons: all at tick 3 and every 50 ticks after, and one in 8 at random every 7 ticks.
static void sigdump(int n) {
    int hist[256] = {0};
    for (int i = 0; i < 3; i++) step();
    load_map(getenv("AM_MAP"), hist);
    FILE *f = fopen(getenv("AM_SIGDUMP"), "wb"); if (!f) return;
    uint8_t **r = malloc((map_ncells + 1) * sizeof *r), *was = calloc(map_ncells + 1, 1);
    int32_t *out = malloc((map_ncells * 3 + 2) * sizeof *out);
    for (size_t i = 0; i < map_ncells; i++) r[i] = rec_at(M, map_cells[i][0], map_cells[i][1]);   // nothing is edited: they stay valid
    for (int t = 0; t < n; t++) {
        int32_t k = 1, np = 0, nc = 0;
        if (t % 50 == 3 || t % 7 == 5) for (size_t i = 0; i < map_ncells; i++) {
            if ((map_cells[i][2] != 21 && map_cells[i][2] != 24) || (t % 50 != 3 && me_rand(8))) continue;
            int hold = map_cells[i][2] == 24 && me_rand(2);   // held down: gets a signal; clicked: lights at once
            if (hold) g_add_in(M, map_cells[i][0], map_cells[i][1], 0); else g_set_sig(M, map_cells[i][0], map_cells[i][1], 5);
            out[k++] = (int32_t)i | hold << 30; np++;
        }
        out[0] = np; int32_t at = k++;
        step();
        for (size_t i = 0; i < map_ncells; i++) if (r[i][R_SIGNAL] != was[i]) { was[i] = r[i][R_SIGNAL]; out[k++] = (int32_t)i; out[k++] = was[i]; nc++; }
        out[at] = nc;
        if (fwrite(out, 4, (size_t)k, f) != (size_t)k) break;
    }
    fclose(f);
}
// AM_LOCK=1: the lock mod (modpack/lock) with every game arrow type and with mod arrows.
static int lk_id;
static int sig_at(int x, int y) { uint8_t *r = rec_at(M, x, y); return r && r[R_TYPE] ? r[R_SIGNAL] : -1; }
static void trace_cell(const char *what, int x, int y, int n, int lx, int ly, int from, int to, int px, int py, int pf, int pt) {
    printf("  %s:", what);                        // lock (lx,ly) powered in from..to, (px,py) fed in pf..pt
    for (int t = 0; t < n; t++) {
        if (t >= from && t <= to) g_add_in(M, lx, ly, 0);
        if (t >= pf && t <= pt) g_add_in(M, px, py, 0);
        step(); printf(" %d/%d", sig_at(x, y), sig_at(x + 1, y));
    }
    printf("\n");
}
// a lock (from below) and a blocker (from above) on the same cell: X at (0,y) sends right into a plain
// arrow. Each input is powered in its from..to ticks; printed as X/plain arrow, lock, blocker
static void lock_vs_blocker(int y, const char *what, int k0, int k1, int b0, int b1, int x0, int x1) {
    put(0, y, T_NORMAL, 1); put(1, y, T_NORMAL, 1); put(0, y + 1, lk_id, 0); put(0, y - 1, 3, 2);
    for (int i = 0; i < 3; i++) step();
    printf("== %s\n  X:", what);
    for (int t = 0; t < 12; t++) {
        if (t >= k0 && t <= k1) g_add_in(M, 0, y + 1, 0);
        if (t >= b0 && t <= b1) g_add_in(M, 0, y - 1, 0);
        if (t >= x0 && t <= x1) g_add_in(M, 0, y, 0);
        step(); printf(" %d/%d%s%s", sig_at(0, y), sig_at(1, y), sig_at(0, y + 1) ? "L" : "-", sig_at(0, y - 1) ? "B" : "-");
    }
    printf("\n");
}
static void locktest(void) {
    lk_id = am_type_lookup("lock:lock");
    printf("lock found: %d\n", lk_id != 0);
    for (int i = 0; i < 3; i++) step();
    // every game type at (0,y), facing right, with the lock on a side the type does not send to (an arrow
    // that feeds its own lock keeps it on). Shown as signal / signal of the plain arrow in front
    static const int SIDE[4][2] = { {0,1},{-1,0},{0,-1},{1,0} };
    for (int t = 1; t < AM_FIRST_MOD; t++) {
        if (t == T_SCRIPT || t == T_PROJECTILE || t == T_MESSAGE || t == T_FLASH || t == 20) continue;   // 20 is random
        int y = t * 6, k = 0;
        for (; k < 3; k++) {
            int into = 0;
            for (int c = 0; c < 12; c++) if (send_tab[t].to[2] >> c & 1 && CODE_OFF[c][0] == SIDE[k][0] && CODE_OFF[c][1] == SIDE[k][1]) into = 1;
            if (!into) break;
        }
        int lx = SIDE[k][0], ly = y + SIDE[k][1];
        put(0, y, t, 1); put(lx, ly, lk_id, k); put(100, y, t, 1);
        if (k < 3) put(1, y, T_NORMAL, 1);
        put(101, y, T_NORMAL, 1);
        for (int i = 0; i < 4; i++) step();
        printf("== type %d, lock on side %d\n", t, k);
        trace_cell("unlocked, fed 2-4        ", 100, y, 12, 0, 0, 1, 0, 100, y, 2, 4);
        trace_cell("unlocked, fed 0-3        ", 100, y, 14, 0, 0, 1, 0, 100, y, 0, 3);
        trace_cell("locked 0-8, fed 2-4      ", 0, y, 12, lx, ly, 0, 8, 0, y, 2, 4);
        trace_cell("fed 0-3, locked 2-8      ", 0, y, 14, lx, ly, 2, 8, 0, y, 0, 3);
        trace_cell("fed 1, locked 1-6        ", 0, y, 14, lx, ly, 1, 6, 0, y, 1, 1);
    }
    // mod arrows: P acts on X at (1,y); X is locked from below while P is powered, then released
    static const struct { const char *n; int p; } A[] = { {"rotator", T_ROTATOR}, {"mirror", T_MIRROR}, {"swap", T_SWAP}, {"piston", T_PISTON} };
    for (int k = 0; k < 4; k++) {
        int y = 400 + k * 6;
        put(0, y, A[k].p, 1); put(1, y, T_NORMAL, 0); put(1, y + 1, lk_id, 0);
        for (int i = 0; i < 3; i++) step();
        printf("== %s against a locked arrow (locked ticks 1-5)\n", A[k].n);
        const int c[][2] = { {-1,y},{0,y},{1,y},{2,y},{1,y+1} };
        for (int t = 0; t < 9; t++) { if (t < 5) g_add_in(M, 1, y + 1, 0); if (t >= 2 && t <= 6) g_add_in(M, 0, y, 0); step(); show(t, c, 5); }
    }
    // a locked mod arrow keeps the power it had: a lit rotator keeps turning, an unlit one does nothing
    for (int lit = 0; lit < 2; lit++) {
        int y = 440 + lit * 6;
        put(0, y, T_ROTATOR, 1); put(1, y, T_NORMAL, 0); put(0, y + 1, lk_id, 0);
        for (int i = 0; i < 3; i++) step();
        printf("== rotator locked while %s\n", lit ? "lit" : "unlit");
        const int c[][2] = { {0,y},{1,y},{0,y+1} };
        for (int t = 0; t < 9; t++) { if (t >= 1 && t <= 4) g_add_in(M, 0, y + 1, 0); if (lit ? t == 1 || t == 2 : t == 3) g_add_in(M, 0, y, 0); step(); show(t, c, 3); }
    }
    // two locks facing each other, one powered; and an empty cell in front of a lock
    put(0, 460, lk_id, 1); put(1, 460, lk_id, 3); put(0, 466, lk_id, 1);
    for (int i = 0; i < 3; i++) step();
    { const int c[][2] = { {0,460},{1,460},{0,466},{1,466} }; printf("== locks facing each other; lock on an empty cell\n");
      for (int t = 0; t < 7; t++) { if (t == 1 || t == 2) { g_add_in(M, 0, 460, 0); g_add_in(M, 0, 466, 0); } if (t == 3) g_add_in(M, 1, 460, 0); step(); show(t, c, 4); } }
    lock_vs_blocker(480, "lit, locked, then blocked: stays lit until the lock ends", 1, 7, 4, 7, 0, 1);
    lock_vs_blocker(488, "blocked, then locked: stays off though fed, also when only the blocker ends", 3, 8, 0, 5, 1, 9);
    lock_vs_blocker(496, "lit and locked, released while still blocked: goes off", 1, 4, 3, 10, 0, 10);
    // the blocker faces the Lock itself: the Lock goes out and X is released
    put(0, 504, T_NORMAL, 1); put(1, 504, T_NORMAL, 1); put(0, 505, lk_id, 0); put(1, 505, 3, 3);
    // a locked Blocker: lit, it goes on blocking without power; unlit, power does not make it block
    for (int i = 0; i < 2; i++) { int y = 512 + i * 8; put(0, y, T_NORMAL, 1); put(0, y - 1, 3, 2); put(-1, y - 1, lk_id, 1); }
    for (int i = 0; i < 3; i++) step();
    { const int c[][2] = { {0,504},{1,504},{0,505},{1,505} }; printf("== a blocker on the Lock itself (ticks 4-8) releases what it locked\n");
      for (int t = 0; t < 12; t++) { if (t < 2) g_add_in(M, 0, 504, 0); if (t >= 1 && t <= 9) g_add_in(M, 0, 505, 0); if (t >= 4 && t <= 8) g_add_in(M, 1, 505, 0); step(); show(t, c, 4); } }
    for (int i = 0; i < 2; i++) {
        int y = 512 + i * 8; const int c[][2] = { {0,y},{0,y-1},{-1,y-1} };
        printf("== a Blocker locked while %s (lock powered 1-5), the arrow it faces is always fed\n", i ? "unlit" : "lit");
        for (int t = 0; t < 10; t++) { g_add_in(M, 0, y, 0); if (t >= 1 && t <= 5) g_add_in(M, -1, y - 1, 0); if (i ? t >= 3 && t <= 4 : t <= 1) g_add_in(M, 0, y - 1, 0); step(); show(t, c, 3); }
    }
}
// AM_REPLAY=1: twelve small machines that loop (a signal going round four arrows, watched by detectors
// that drive a rotator, a swap and a sender -> receiver -> mirror), traced for 1500 ticks with edits.
// tests/run.sh runs it with loop replay on and off: both must print the same.
static void replaytest(void) {
    static const int U[][4] = { {0,0,1,1},{1,0,1,2},{1,1,1,3},{0,1,1,0}, {2,0,T_DETECTOR,1},{3,0,T_ROTATOR,1},{4,0,1,0},{5,0,T_DETECTOR,1},
        {6,0,T_SENDER,1},{9,0,T_RECEIVER,1},{10,0,T_MIRROR,1},{11,0,1,1}, {0,2,T_DETECTOR,2},{0,3,T_SWAP,1},{1,3,1,0},{-1,3,2,2} };
    enum { NU = sizeof U / sizeof *U };
    // four more: an XNOR gate feeding itself round a ring, a rotator, and a lock on the arrow it turns
    int xnor = am_type_lookup("notgates:xnor"), lock = am_type_lookup("lock:lock");
    const int V[][4] = { {0,0,xnor,1},{1,0,1,2},{1,1,1,3},{0,1,1,0}, {2,0,T_DETECTOR,1},{3,0,T_ROTATOR,1},{4,0,1,0}, {2,1,T_DETECTOR,1},{3,1,1,1},{4,1,lock,0} };
    enum { NV = sizeof V / sizeof *V };
    int hard = atoi(getenv("AM_REPLAY")) > 1, restored = 0, asked = 0;
    for (int i = 0; i < 3; i++) step();
    map_cells = malloc((12 * NU + 4 * NV) * sizeof *map_cells);
    for (int u = 0; u < 12; u++) for (int k = 0; k < NU; k++) {
        int x = (u % 4) * 15 - 20 + U[k][0], y = (u / 4) * 7 - 9 + U[k][1];
        put(x, y, U[k][2], U[k][3]);
        int32_t *q = map_cells[map_ncells++]; q[0] = x; q[1] = y; q[2] = U[k][2];
    }
    if (xnor && lock) for (int u = 0; u < 4; u++) for (int k = 0; k < NV; k++) {
        int x = u * 15 - 20 + V[k][0], y = 20 + V[k][1];
        put(x, y, V[k][2], V[k][3]);
        int32_t *q = map_cells[map_ncells++]; q[0] = x; q[1] = y; q[2] = V[k][2];
    }
    for (int i = 0; i < 3; i++) step();
    for (int u = 0; u < 12; u++) g_add_in(M, map_cells[u * NU][0], map_cells[u * NU][1], 0);
    int next = 300;
    int T = hard ? 4000 : 1500;
    for (int t = 0; t < T; t++) {
        if (t == next) { map_edit(); next += 1 + (int)me_rand(me_rand(3) ? 150 : 4); }
#ifndef _WIN32
        // hard (Linux addresses only): restart (N), a step back, saving, and a second map ticking meanwhile
        if (hard && t % 160 == 159) switch (t / 160 % 4) {
        case 0: ((void (*)(void *))(base + 0x487ddf0))(M); break;
        case 1: {
            uint64_t snap[16] = {0}; ((void (*)(void *, void *))(base + 0x4876990))(snap, M);
            for (int i = 0; i < (t / 640 % 2 ? 0 : 3); i++) step();
            asked++; restored += ((int (*)(void *, void *))(base + FN[F_SNAPSHOT].va))(M, snap) & 1; break;
        }
        case 2: {
            static uint8_t ent[4096][16], out[1 << 16]; memset(out, 0, sizeof out); uint32_t cnt = 0; VecU8 enc = {0};
            ((build_save_fn)(base + VA_BUILD_SAVE))(out, ent, collect_chunks(M, ent, 4096), NULL, NULL, NULL, &cnt, (void *)(base + VA_IS_SAVEABLE));
            ((encode_save_fn)(base + VA_ENCODE_SAVE))(&enc, out);
            uint64_t h = 1; for (size_t i = 0; i < enc.len; i++) h = (h ^ enc.ptr[i]) * 0x100000001b3ull;
            printf("tsave %zu %016llx\n", enc.len, (unsigned long long)h); break;
        }
        case 3: {
            void *was = M; M = calloc(1, 1 << 20); ((map_new_fn)(base + VA_MAP_NEW))(M);
            for (int k = 0; k < NU; k++) put(U[k][0], U[k][1], U[k][2], U[k][3]);
            for (int i = 0; i < 40; i++) { if (i == 3) g_add_in(M, 0, 0, 0); step(); if (i > 20) { void *o = M; M = was; step(); M = o; } }
            printf("tmap %016llx\n", (unsigned long long)map_hash(NULL)); M = was; break;
        }
        }
#endif
        step(); printf("t%d %016llx\n", t, (unsigned long long)map_hash(NULL));
    }
    if (hard) printf("step back: %d of %d restored\n", restored, asked);
    printf("replayed %llu\n", (unsigned long long)rp_total);
}
static uint64_t mb_game;
static fn6 mb_orig;
static void *mb_ut(void *a, void *b, void *c, void *d, void *e, void *f) {
    uint64_t t = now_ns(); void *r = mb_orig(a, b, c, d, e, f); mb_game += now_ns() - t; return r;
}
static void *time_step(void *a, void *b, void *c, void *d, void *e, void *f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; step(); return NULL; }
static void mapbench(void) {
    if (getenv("AM_TIME")) {                       // the timing log: the harness's step in place of the game's, for 6 seconds
        int h[256] = {0}; load_map(getenv("AM_MAP"), h); tm_orig[TM_STEP] = time_step;
        for (uint64_t t0 = now_ns(); now_ns() - t0 < 5500000000ull;) tm_step(0, 0, 0, 0, 0, 0);
        return;
    }
    if (getenv("AM_SIGDUMP")) { sigdump(atoi(getenv("AM_TRACE"))); return; }
    if (getenv("AM_TRACE")) { maptrace(atoi(getenv("AM_TRACE"))); return; }
    int hist[256] = {0};
    for (int i = 0; i < 3; i++) step();
    size_t cells = load_map(getenv("AM_MAP"), hist);
    int warm = getenv("AM_WARM") ? atoi(getenv("AM_WARM")) : 100, ms = getenv("AM_BENCH_MS") ? atoi(getenv("AM_BENCH_MS")) : 1500, mods = 0, lit = 0;
    for (int t = 36; t < 256; t++) if (managed(t)) mods += hist[t];
    step(); press_buttons();
    for (int i = 0; i < warm; i++) step();
    mb_orig = orig_ut[0]; orig_ut[0] = mb_ut;
    prof_run(1);
    uint64_t t0 = now_ns(), n = 0;
    while (now_ns() - t0 < (uint64_t)ms * 1000000ull || n < 20) { step(); n++; }
    double us = (now_ns() - t0) / 1e3 / n, game = mb_game / 1e3 / n;
    prof_run(0);
    map_hash(&lit);
    printf("cells %zu mod %d lit %d | tick %.1f us: game %.1f (%.0f%%) mods %.1f | %.0f TPS\n", cells, mods, lit, us, game, 100 * game / us, us - game, 1e6 / us);
    printf("fast edits %llu, left to the game %llu, recorded changes %llu, ticks replayed %llu\n", (unsigned long long)fast_done, (unsigned long long)fast_slow, (unsigned long long)rec_changes, (unsigned long long)rp_total);
    printf("types:"); for (int t = 1; t < 256; t++) if (hist[t] && (t > 34 || (t >= 22 && t <= 33))) printf(" %d:%d", t, hist[t]); printf("\n");
}

#ifndef _WIN32
static void fmtcheck(void) {   // AM_FMT=1: save a few known arrows, to check a map file parser
    for (int i = 0; i < 3; i++) step();
    put(3, 5, 1, 1); put(-2, 9, 7, 2); g_set_flip(M, -2, 9, 1, 0); put(-20, -33, 28, 3); g_set_extra(M, -20, -33, 9, 0);
    VecU8 e = save_reload(0); FILE *f = fopen("fmt.bin", "wb"); fwrite(e.ptr, 1, e.len, f); fclose(f);
}
#endif
static void extra(void) {
#ifndef _WIN32
    if (getenv("AM_FMT")) { fmtcheck(); return; }
#endif
    if (getenv("AM_MAPBENCH")) { mapbench(); return; }
    if (getenv("AM_REPLAY")) { replaytest(); return; }
    if (getenv("AM_LOCK")) { locktest(); return; }
    if (getenv("AM_BENCH")) { bench(); return; }
    if (getenv("AM_NAMES")) { names(); return; }
    if (getenv("AM_MENU")) { menu(); return; }
    if (getenv("AM_T50")) { t50(); return; }
    if (getenv("AM_API2")) { api2(); return; }
    if (getenv("AM_MANY")) { many(); return; }
    if (getenv("AM_INPUTS")) { inputs(); return; }
    if (getenv("AM_NOTGATES")) { notgates(); return; }
    if (getenv("AM_TOOLTIP")) { tooltip(); return; }
    if (getenv("AM_COLOURS")) { colours(); return; }
    for (int i = 0; i < 3; i++) step();
    int p1[] = { 1 }, held[] = { 1, 2, 3 };
    // A: feed -> sender (facing right) -> junk -> receiver 6 ahead (facing up) -> plain arrow above
    for (int k = 0; k < 2; k++) {
        int y = k * 10;
        put(0, y, T_NORMAL, 1); put(1, y, T_SENDER, 1); put(3, y, T_NORMAL, 3); put(4, y, 3, 0); put(7, y, T_RECEIVER, 0); put(7, y - 1, T_NORMAL, 0);
    }
    // B: two receivers in line: only the nearer one lights
    put(0, 20, T_NORMAL, 1); put(1, 20, T_SENDER, 1); put(4, 20, T_RECEIVER, 1); put(8, 20, T_RECEIVER, 1); put(5, 20, T_NORMAL, 1); put(9, 20, T_NORMAL, 1);
    // C: range: receiver exactly 16 ahead, and one 17 ahead
    put(0, 30, T_NORMAL, 1); put(1, 30, T_SENDER, 1); put(17, 30, T_RECEIVER, 1); put(18, 30, T_NORMAL, 1);
    put(0, 40, T_NORMAL, 1); put(1, 40, T_SENDER, 1); put(18, 40, T_RECEIVER, 1); put(19, 40, T_NORMAL, 1);
    // D: sender powered from its side (feed below pointing up), receiver output into a rotator
    put(1, 51, T_NORMAL, 0); put(1, 50, T_SENDER, 1); put(5, 50, T_RECEIVER, 1); put(6, 50, T_ROTATOR, 1); put(7, 50, T_NORMAL, 0);
    // E: receiver right in front of the sender
    put(0, 60, T_NORMAL, 1); put(1, 60, T_SENDER, 1); put(2, 60, T_RECEIVER, 1); put(3, 60, T_NORMAL, 1);
    for (int i = 0; i < 3; i++) step();

    static const int A[][2] = { {0,0},{1,0},{7,0},{7,-1} };
    row("A one pulse: sender -> receiver 6 ahead past junk", 0, 6, p1, 1, 0, A, 4);
    static const int A2[][2] = { {0,10},{1,10},{7,10},{7,9} };
    row("A held 3 ticks", 10, 8, held, 3, 0, A2, 4);
    static const int B[][2] = { {1,20},{4,20},{5,20},{8,20},{9,20} };
    row("B two receivers: only the nearer", 20, 6, p1, 1, 0, B, 5);
    static const int C1[][2] = { {1,30},{17,30},{18,30} };
    row("C range 16 (reaches)", 30, 5, p1, 1, 0, C1, 3);
    static const int C2[][2] = { {1,40},{18,40},{19,40} };
    row("C range 17 (out of range)", 40, 5, p1, 1, 0, C2, 3);
    static const int D[][2] = { {1,51},{1,50},{5,50},{6,50},{7,50} };
    printf("== D side-powered sender -> receiver -> rotator\n");
    for (int t = 0; t < 7; t++) { if (t == 1) g_add_in(M, 1, 51, 0); step(); show(t, D, 5); }
    static const int E[][2] = { {1,60},{2,60},{3,60} };
    row("E receiver directly in front", 60, 6, p1, 1, 0, E, 3);
    // F: type 9 placed behind a sender
    put(1, 70, T_SENDER, 1); put(4, 70, T_RECEIVER, 1); put(5, 70, T_NORMAL, 1);
    for (int i = 0; i < 3; i++) step();
    static const int F[][2] = { {0,70},{1,70},{4,70},{5,70} };
    printf("== F one-tick block placed behind a sender\n");
    put(0, 70, 9, 1);
    for (int t = 0; t < 6; t++) { step(); show(t, F, 4); }
    // G: piston pushes a type 9 (must not re-fire), swap regression
    put(1, 80, T_PISTON, 1); put(2, 80, 9, 1); put(2, 81, T_NORMAL, 2); put(2, 79, T_NORMAL, 0);
    for (int i = 0; i < 3; i++) step();
    static const int G[][2] = { {1,80},{2,80},{3,80},{3,81} };
    printf("== G piston pushes a spent one-tick block (it must stay spent)\n");
    put(3, 81, T_NORMAL, 2);
    for (int t = 0; t < 5; t++) { if (t == 1) g_add_in(M, 0, 80, 0); step(); show(t, G, 4); }
    // H: detector watching a cell a piston pushes into; detector output feeds a rotator
    put(0, 91, T_NORMAL, 0); put(0, 90, T_PISTON, 1); put(1, 90, T_NORMAL, 0);   // pushes (1,90) -> (2,90)
    put(3, 90, T_DETECTOR, 1); put(4, 90, T_ROTATOR, 1); put(5, 90, T_NORMAL, 0);
    // I: detector watching a rotating arrow, output into a normal arrow chain
    put(10, 91, T_NORMAL, 0); put(10, 90, T_ROTATOR, 1); put(11, 90, T_NORMAL, 0); put(12, 90, T_DETECTOR, 1); put(13, 90, T_NORMAL, 1); put(14, 90, T_NORMAL, 1);
    // J: mirror facing up, arrow in front facing right; held 2 ticks
    put(20, 92, T_NORMAL, 0); put(20, 91, T_MIRROR, 0); put(20, 90, T_NORMAL, 1);
    // K: two pistons aiming at the same empty cell (contention)
    put(30, 91, T_NORMAL, 0); put(30, 90, T_PISTON, 1); put(31, 90, T_NORMAL, 0);
    put(34, 91, T_NORMAL, 0); put(34, 90, T_PISTON, 3); put(33, 90, T_NORMAL, 2);
    // L: swap with one side empty, then a sender powering a receiver that feeds a piston
    put(40, 91, T_NORMAL, 0); put(40, 90, T_SWAP, 1); put(41, 90, T_NORMAL, 2);
    put(50, 91, T_NORMAL, 0); put(50, 90, T_SENDER, 1); put(53, 90, T_RECEIVER, 1); put(54, 90, T_PISTON, 1); put(55, 90, T_NORMAL, 0);
    for (int i = 0; i < 4; i++) step();
    static const int H[][2] = { {0,90},{1,90},{2,90},{3,90},{4,90},{5,90} };
    static const int I[][2] = { {10,90},{11,90},{12,90},{13,90},{14,90} };
    static const int J[][2] = { {20,91},{20,90} };
    static const int K[][2] = { {30,90},{31,90},{32,90},{33,90},{34,90} };
    static const int L1[][2] = { {40,90},{41,90},{39,90} };
    static const int L2[][2] = { {50,90},{53,90},{54,90},{55,90},{56,90} };
    printf("== H detector sees a pushed-in arrow, feeds a rotator\n");
    for (int t = 0; t < 7; t++) { if (t == 1) g_add_in(M, 0, 91, 0); step(); show(t, H, 6); }
    printf("== I detector sees a rotation, feeds a normal chain\n");
    for (int t = 0; t < 7; t++) { if (t == 1) g_add_in(M, 10, 91, 0); step(); show(t, I, 5); }
    printf("== J mirror held 2 ticks\n");
    for (int t = 0; t < 6; t++) { if (t == 1 || t == 2) g_add_in(M, 20, 92, 0); step(); show(t, J, 2); }
    printf("== K two pistons, same target\n");
    for (int t = 0; t < 5; t++) { if (t == 1) { g_add_in(M, 30, 91, 0); g_add_in(M, 34, 91, 0); } step(); show(t, K, 5); }
    printf("== L1 swap with one side empty\n");
    for (int t = 0; t < 5; t++) { if (t == 1) g_add_in(M, 40, 91, 0); step(); show(t, L1, 3); }
    printf("== L2 sender -> receiver -> piston\n");
    for (int t = 0; t < 7; t++) { if (t == 1) g_add_in(M, 50, 91, 0); step(); show(t, L2, 5); }
    // M: a one-tick signal put straight into the mover's own cell (what clicking an arrow or a
    // key binding does in the game), not into an arrow behind it
    put(60, 100, T_ROTATOR, 1); put(61, 100, T_NORMAL, 0);
    put(60, 102, T_SWAP, 1);    put(61, 102, T_NORMAL, 0);
    put(60, 104, T_MIRROR, 0);  put(60, 103, T_NORMAL, 1);
    put(60, 106, T_PISTON, 1);  put(61, 106, T_NORMAL, 0);
    for (int i = 0; i < 3; i++) step();
    static const int MC[][2] = { {60,100},{61,100},{59,102},{61,102},{60,104},{60,103},{60,106},{61,106},{62,106} };
    printf("== M one-tick input straight into rotator, swap, mirror, piston\n");
    for (int t = 0; t < 5; t++) {
        if (t == 1) { g_add_in(M, 60, 100, 0); g_add_in(M, 60, 102, 0); g_add_in(M, 60, 104, 0); g_add_in(M, 60, 106, 0); }
        step(); show(t, MC, 9);
    }
    // O: a flipped rotator turns the arrow in front counter-clockwise; unflipped, clockwise
    put(80, 100, T_ROTATOR, 0); g_set_flip(M, 80, 100, 1, 0); put(80, 99, T_NORMAL, 0);
    put(82, 100, T_ROTATOR, 0); put(82, 99, T_NORMAL, 0);
    for (int i = 0; i < 3; i++) step();
    static const int OC[][2] = { {80,100},{80,99},{82,100},{82,99} };
    printf("== O flipped rotator turns counter-clockwise\n");
    for (int t = 0; t < 4; t++) {
        if (t == 1) { g_add_in(M, 80, 100, 0); g_add_in(M, 82, 100, 0); }
        step(); show(t, OC, 4);
    }
    // P: a transmitter (30) fires a projectile at a rotator three cells away
    put(89, 100, T_NORMAL, 1); put(90, 100, 30, 1); put(93, 100, T_ROTATOR, 0); put(93, 99, T_NORMAL, 0);
    put(89, 102, T_NORMAL, 1); put(90, 102, 30, 1); put(93, 102, T_NORMAL, 0);   // same, hitting a normal arrow
    for (int i = 0; i < 3; i++) step();
    static const int PC[][2] = { {90,100},{91,100},{92,100},{93,100},{93,99},{93,102} };
    printf("== P projectile hits a rotator\n");
    for (int t = 0; t < 8; t++) {
        if (t == 1) { g_add_in(M, 89, 100, 0); g_add_in(M, 89, 102, 0); }
        step(); show(t, PC, 6);
    }
}
