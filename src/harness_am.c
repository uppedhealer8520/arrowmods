// harness_am.c - headless tests of arrowmods against the game's own engine.
// Linux: LD_PRELOAD into a copy of the game binary named "la". Windows: built as dwmapi.dll and
// run under Wine. Output goes to stdout (Linux) or harness_out.txt (Windows); the mod log to
// arrowmods.log next to the library. AM_MODS overrides the folder holding "mods".
#define AM_HARNESS
#include "arrowmods.c"

#ifdef _WIN32
#define VA_MAP_NEW 0x8d5cd0
#else
#define VA_MAP_NEW 0x48733a0
#endif
typedef void (*map_new_fn)(void *sret);

static void *M;
static void put(int x, int y, int type, int rot) {   // type may be a logical ID above 63
    g_set_type(M, x, y, L_host(type), 0, 0x200000000ull, 0);
    g_set_rot(M, x, y, rot, 0);
    if (type >= AM_NTYPES) g_set_extra(M, x, y, L_var(type) << 8, 0);
}
static uint64_t rec_changes, rec_hash;   // changes recorded in total; checksum of the last tick's
static void step(void) {
    struct { size_t cap; void *ptr; size_t len; } stats = { 0, (void *)4, 0 };
    static int ut = -1;                         // AM_UT=1, 2: the game's other two copies of update_tick
    if (ut < 0) ut = getenv("AM_UT") ? atoi(getenv("AM_UT")) % 3 : 0;
    static int rec = -1;                        // AM_RECORD=1: record changes for undo during the tick, as the game always does
    static uint8_t none[16] __attribute__((aligned(16)));   // an empty hash table
    if (rec < 0) { rec = getenv("AM_RECORD") != NULL; memset(none, 0xff, 16); }
    if (rec) { memset((uint8_t *)M + MF_HIST2, 0, 32); *(void **)((uint8_t *)M + MF_HIST2) = none; }   // GameScene::begin_construction_recording
    ((fn6)(base + FN[F_UT0 + ut].va))(M, &stats, 0, 0, 0, 0);
    if (rec) {                                  // what M would undo
        struct { size_t cap; uint8_t *ptr; size_t len; } ch = {0};
        ((void (*)(void *, void *))(base + FN[F_CHANGES].va))(&ch, M);
        rec_changes += ch.len; rec_hash = 0;
        for (size_t i = 0; i < ch.len; i++) {   // x, y, the cell before and after; two padding bytes left out
            uint64_t q[3]; memcpy(q, ch.ptr + i * 24, 24);
            rec_hash += mix64(mix64(mix64(q[0]) + (q[1] & 0x00ff00ffffffffffull)) + q[2]);
        }
#ifdef _WIN32
        if (ch.cap) HeapFree(GetProcessHeap(), 0, ch.ptr);
#else
        if (ch.cap) free(ch.ptr);
#endif
    }
}
static void show(int t, const int (*c)[2], int n) {
    printf("t%-3d", t);
    for (int i = 0; i < n; i++) {
        uint8_t *r = rec_at(M, c[i][0], c[i][1]);
        if (!r || !r[R_TYPE]) { printf(" | (%d,%d) --            ", c[i][0], c[i][1]); continue; }
        printf(" | (%d,%d) t%-2d r%d s%d e%-3d", c[i][0], c[i][1], rec_logical(r), r[R_ROT] & 3, r[R_SIGNAL], rec_extra(r));
    }
    printf("\n");
}
static void run(const char *name, int sx, int sy, const int *pulse, int np, const int (*c)[2], int n, int ticks) {
    printf("== %s\n", name);
    for (int t = 0; t < ticks; t++) {
        for (int k = 0; k < np; k++) if (pulse[k] == t) g_add_in(M, sx, sy, 0);
        step();
        show(t, c, n);
    }
}

static void extra(void);
static void tests(void) {
    M = calloc(1, 1 << 20);
    ((map_new_fn)(base + VA_MAP_NEW))(M);
    if (getenv("AM_EXTRA")) { extra(); return; }
    // placed before the first tick: their network is built from the game's original rules, so
    // the mod's rule change must trigger a rebuild to reach them
    put(120, 1, T_NORMAL, 0); put(120, 0, T_NORMAL, 0); put(120, -1, T_NORMAL, 3); put(121, 0, T_NORMAL, 1);
    for (int i = 0; i < 3; i++) step();

    // green regression
    put(0, 0, T_NORMAL, 1); put(1, 0, T_ROTATOR, 1); put(2, 0, T_NORMAL, 0);
    put(21, -1, T_NORMAL, 2); put(21, 0, T_SWAP, 1); put(22, 0, T_NORMAL, 0);
    // Lua splitter (42) facing up, fed from below; plain arrows left and right of it point away
    put(40, 1, T_NORMAL, 0); put(40, 0, 42, 0); put(39, 0, T_NORMAL, 3); put(41, 0, T_NORMAL, 1);
    // JS counter (43) facing right, fed continuously from the left; plain arrow in front
    put(60, 0, T_NORMAL, 1); put(61, 0, 43, 1); put(62, 0, T_NORMAL, 1);
    // splitter feeding a rotator: a mod's send powers a built-in green arrow
    put(80, 1, T_NORMAL, 0); put(80, 0, 42, 0); put(81, 0, T_ROTATOR, 1); put(82, 0, T_NORMAL, 0);
    for (int i = 0; i < 2; i++) step();

    static const int A[][2] = { {0,0}, {1,0}, {2,0} };
    static const int B[][2] = { {21,-1}, {21,0}, {20,0}, {22,0} };
    static const int S[][2] = { {40,1}, {40,0}, {39,0}, {41,0} };
    static const int C[][2] = { {60,0}, {61,0}, {62,0} };
    static const int R[][2] = { {80,1}, {80,0}, {81,0}, {82,0} };
    int p1[] = { 2 }, cont[] = { 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
    run("green rotator, 1-tick pulse", 0, 0, p1, 1, A, 3, 6);
    run("green swapper, 1-tick pulse", 21, -1, p1, 1, B, 4, 6);
    run("lua splitter, 1-tick pulse (sides should light one tick after it glows)", 40, 1, p1, 1, S, 4, 7);
    run("js counter, powered ticks 3..12 (pulse forward every 4th)", 60, 0, cont, 10, C, 3, 15);
    run("splitter -> rotator (rotator powered the tick after the splitter)", 80, 1, p1, 1, R, 4, 7);

    // one-tick block (9) feeding green arrows: it fires once when placed, then stays spent
    {
        int none[] = { 0 };
        put(200, 200, 9, 1); put(201, 200, T_ROTATOR, 1); put(202, 200, T_NORMAL, 0);
        static const int RT9[][2] = { {200,200}, {201,200}, {202,200} };
        run("type 9 -> rotator", 0, 0, none, 0, RT9, 3, 6);
        put(210, 200, 9, 1); put(211, 200, T_MIRROR, 1); put(212, 200, T_NORMAL, 0);
        static const int MR9[][2] = { {210,200}, {211,200}, {212,200} };
        run("type 9 -> mirror (mirror facing right, arrow in front facing up)", 0, 0, none, 0, MR9, 3, 6);
        put(231, 199, 9, 2); put(231, 200, T_SWAP, 1); put(232, 200, T_NORMAL, 0); put(230, 200, T_NORMAL, 1);
        static const int SW9[][2] = { {231,199}, {231,200}, {232,200}, {230,200} };
        run("type 9 -> swap", 0, 0, none, 0, SW9, 4, 6);
    }

    if (rule_patch[T_NORMAL].set) {
        // rules test mod: the normal arrow sends forward and to its right
        put(100, 1, T_NORMAL, 0); put(100, 0, T_NORMAL, 0); put(100, -1, T_NORMAL, 3); put(101, 0, T_NORMAL, 1);
        step();
        static const int RR[][2] = { {100,1}, {100,0}, {100,-1}, {101,0} };
        run("rules: normal arrow sends forward + right", 100, 1, p1, 1, RR, 4, 6);
        static const int RE[][2] = { {120,1}, {120,0}, {120,-1}, {121,0} };
        run("rules: same, arrows placed before the rule change", 120, 1, p1, 1, RE, 4, 6);
    }

    // sprites: decode the atlas through the hooked loader and check the type-40 cell
    if (orig_tex) {
        uint64_t out[5] = {0};
#ifdef _WIN32
        const uint8_t *atlas = (const uint8_t *)(base + 0x2571583);
#else
        const uint8_t *atlas = (const uint8_t *)(base + 0x131a3e4);
#endif
        ((tex_fn)(base + FN[F_TEX].va))(out, atlas, 0x1ed1b, "atlas.png", 9);
        ImageBuf *im = (ImageBuf *)out;
        int same = 0;
        for (int i = 0; i < nsprites; i++) {
            int idx = sprites[i].type - 1, x0 = (idx % 8) * CELL, y0 = (idx / 8) * CELL, ok = 1;
            for (int y = 0; y < CELL && ok; y++)
                ok = memcmp(im->ptr + ((size_t)(y0 + y) * 2048 + x0) * 4, sprites[i].px + (size_t)y * CELL * 4, CELL * 4) == 0;
            same += ok;
        }
        printf("== sprites: atlas %ux%u, %d of %d mod sprites present\n", im->w, im->h, same, nsprites);
        int filled = 0;
        for (int t = AM_FIRST_MOD; t < AM_NTYPES; t++) {
            int idx = t - 1, x0 = (idx % 8) * CELL, y0 = (idx / 8) * CELL; unsigned a = 0;
            for (int y = 0; y < CELL; y += 4) for (int x = 0; x < CELL; x += 4) a += im->ptr[((size_t)(y0 + y) * 2048 + x0 + x) * 4 + 3];
            filled += a > 0;
        }
        printf("== atlas cells 44..63 with a picture: %d of 20; renderer patched: %s\n", filled, render_ok ? "yes" : "no");
        FILE *f = fopen("atlas_out.raw", "wb"); if (f) { fwrite(im->ptr, 1, (size_t)2048 * 2048 * 4, f); fclose(f); }
    }

    // toolbar rows: feed a fake group list through add_rows
    VecU8 g0 = { 2, game_alloc(2), 2 }; g0.ptr[0] = 1; g0.ptr[1] = 2;
    VecVecU8 v = { 1, game_alloc(sizeof(VecU8)), 1 }; v.ptr[0] = g0;
    add_rows(&v); add_rows(&v);
    printf("== toolbar rows after adding twice:");
    for (size_t i = 0; i < v.len; i++) { printf(" ["); for (size_t j = 0; j < v.ptr[i].len; j++) printf("%s%d", j ? "," : "", v.ptr[i].ptr[j]); printf("]"); }
    printf("\n");
}

#include "harness_extra.c"

#ifdef _WIN32
BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    load_real_dwmapi();
    char out[MAX_PATH]; GetModuleFileNameA(self, out, MAX_PATH);
    strcpy(strrchr(out, 92) + 1, "harness_out.txt");
    freopen(out, "w", stdout);
    setvbuf(stdout, NULL, _IONBF, 0);
    if (!init_mod(self)) { printf("init_mod failed\n"); ExitProcess(1); }
    if (getenv("AM_MODS")) snprintf(libdir, sizeof libdir, "%s", getenv("AM_MODS"));
    start();
    if (!g_set_type) { printf("install failed\n"); ExitProcess(1); }
    tests();
    fflush(stdout);
    ExitProcess(0);
    return TRUE;
}
#else
__attribute__((constructor)) static void harness(void) {
    char exe[4096]; ssize_t en = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (en <= 0) return;
    exe[en] = 0;
    if (strcmp(strrchr(exe, '/'), "/la") != 0) return;
    setvbuf(stdout, NULL, _IONBF, 0);
    dl_iterate_phdr(find_base, NULL);
    Dl_info di; dladdr((void *)harness, &di);
    snprintf(libdir, sizeof libdir, "%s", di.dli_fname); *strrchr(libdir, '/') = 0;
    if (getenv("AM_MODS")) snprintf(libdir, sizeof libdir, "%s", getenv("AM_MODS"));
    start();
    if (!g_set_type) { printf("install failed\n"); _exit(1); }
    tests();
    fflush(stdout);
    _exit(0);
}
#endif
