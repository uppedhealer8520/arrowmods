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
    static uint8_t ent[4096][16];
    size_t n = collect_chunks(M, ent, 4096);
    static uint8_t out[8192]; memset(out, 0, sizeof out); uint32_t cnt = 0;
    ((build_save_fn)(base + VA_BUILD_SAVE))(out, ent, n, NULL, NULL, NULL, &cnt, (void *)(base + VA_IS_SAVEABLE));
    VecU8 enc = {0};
    ((encode_save_fn)(base + VA_ENCODE_SAVE))(&enc, out);
    printf("saved: %zu chunks, %zu bytes (count field %u)\n", n, enc.len, cnt);
    static uint64_t lo[1024]; memset(lo, 0, sizeof lo);
    ((load_preview_fn)(base + VA_LOAD_PREVIEW))(lo, enc.ptr, enc.len);
    printf("load_preview out:"); for (int i = 0; i < 6; i++) printf(" %#llx", (unsigned long long)lo[i]); printf("\n");
    // lo[0..2] = Vec<(u32 key, Rc<RefCell<Chunk>>)>: the loaded chunks
    uint8_t *e = (uint8_t *)lo[1];
    for (size_t i = 0; i < lo[2]; i++) {
        uint32_t k = *(uint32_t *)(e + i * 16); uint8_t *c = *(uint8_t **)(e + i * 16 + 8);
        int cx = (int16_t)(k >> 16), cy = (int16_t)k;
        for (int idx = 0; idx < 256; idx++) {
            uint8_t *r = c + CH_CELLS + idx * 12;
            if (r[R_TYPE]) printf("loaded: (%d,%d) type %d rot %d\n", cx * 16 + (idx & 15), cy * 16 + (idx >> 4), r[R_TYPE], r[R_ROT] & 3);
        }
    }
    FILE *f = fopen("t50_save.bin", "wb"); if (f) { fwrite(enc.ptr, 1, enc.len, f); fclose(f); }
}
#else
static void t50(void) { printf("t50: Linux only\n"); }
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
        int types[] = { T_NORMAL, relay, pusher, 60 };
        for (int k = 0; k < 4; k++) for (int f = 0; f < 4; f++) {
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

static void extra(void) {
    if (getenv("AM_NAMES")) { names(); return; }
    if (getenv("AM_MENU")) { menu(); return; }
    if (getenv("AM_T50")) { t50(); return; }
    if (getenv("AM_API2")) { api2(); return; }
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
