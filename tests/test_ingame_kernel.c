#include "../src/ingame/ig_abi.h"
#include "../src/ingame/ig_kernel.h"

#include <stdio.h>
#include <string.h>

#define KERNEL 0xffff900000000000ull
#define ARENA_BYTES (1u << 20)
#define ALLPROC (KERNEL + 0x100)
#define PROCS (KERNEL + 0x1000)
#define PROC_BYTES 0x800
#define SPACE (KERNEL + 0x10000)
#define LIST (KERNEL + 0x18000)
#define MODULES (KERNEL + 0x20000)
#define MODULE_BYTES 0x400
#define SECTIONS (KERNEL + 0x30000)
#define PATHS (KERNEL + 0x31f00)
#define PATH_STEP 0x800
#define DYNAMIC (KERNEL + 0x40000)
#define SYMBOLS (KERNEL + 0x41000)
#define STRINGS (KERNEL + 0x42001)
#define TREE (KERNEL + 0x50000)
#define TABLES (KERNEL + 0x80000)
#define ROOT 0x3000ull
#define PID_AT 0xbc
#define SPACE_AT 0x200
#define ROOT_AT 0x1c8
#define PMAP_AT 0x2e0
#define GAME_PID 77
#define GAME_BASE 0x400000ull
#define LIBRARY_BASE 0x800000000ull
#define LIBRARIES 6

static int fails;
static int checks;
static uint8_t g_arena[ARENA_BYTES];
static int g_reads;
static int g_wild;
static int g_change_at;
static uint64_t g_change_where;
static uint64_t g_change_to;

#define CHECK(cond)                                                       \
    do {                                                                  \
        checks++;                                                         \
        if (!(cond)) {                                                    \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); \
            fails++;                                                      \
        }                                                                 \
    } while (0)

static void put(uint64_t at, uint64_t v)
{
    memcpy(g_arena + (at - KERNEL), &v, 8);
}

static uint64_t peek(uint64_t at)
{
    uint64_t v;
    memcpy(&v, g_arena + (at - KERNEL), 8);
    return v;
}

static int read_kernel(void *ctx, uint64_t at, void *buf, size_t bytes)
{
    (void)ctx;
    if (++g_reads == g_change_at)
        put(g_change_where, g_change_to);
    if (at < 0xffff800000000000ull || at + bytes < at || !bytes)
        g_wild++;
    if (at < KERNEL || at - KERNEL > ARENA_BYTES || bytes > ARENA_BYTES - (at - KERNEL))
        return -1;
    memcpy(buf, g_arena + (at - KERNEL), bytes);
    return 0;
}

static const ig_kernel K = {NULL, read_kernel, PID_AT, SPACE_AT, ROOT_AT, PMAP_AT};
static const char *const g_names[LIBRARIES] = {"/app0/eboot.bin", "/system/common/lib/libkernel.sprx", "/system/common/lib/libSceAgc.sprx",
                                               "/system/common/lib/notlibSceAgc.sprx", "/app0/sce_module/other.prx", "/app0/last.prx"};

static uint64_t proc_at(int i)
{
    return PROCS + (uint64_t)i * PROC_BYTES;
}

static uint64_t module_at(int i)
{
    return MODULES + (uint64_t)i * MODULE_BYTES;
}

static uint64_t node_at(int i)
{
    return TREE + (uint64_t)i * 0x80;
}

static void build(void)
{
    memset(g_arena, 0, sizeof(g_arena));
    g_reads = g_wild = g_change_at = 0;
    put(ALLPROC, proc_at(0));
    for (int i = 0; i < 5; i++) {
        put(proc_at(i), i < 4 ? proc_at(i + 1) : 0);
        put(proc_at(i) + PID_AT, (uint64_t)(75 + i));
        put(proc_at(i) + SPACE_AT, SPACE);
        put(proc_at(i) + 0x3e8, LIST);
    }
    put(LIST, module_at(0));
    for (int i = 0; i < LIBRARIES; i++) {
        uint64_t m = module_at(i), base = i ? LIBRARY_BASE * (uint64_t)i : GAME_BASE;
        put(m, i < LIBRARIES - 1 ? module_at(i + 1) : 0);
        put(m + 8, PATHS + (uint64_t)i * PATH_STEP);
        put(m + 0x28, (uint64_t)i);
        put(m + 0x30, base);
        put(m + 0x38, 0x100000);
        put(m + 0x148, DYNAMIC);
        strcpy((char *)g_arena + (PATHS - KERNEL) + i * PATH_STEP, g_names[i]);
    }
    put(module_at(0) + 0x40, SECTIONS);
    put(module_at(0) + 0x48, 0xabcd00000004ull);
    for (int i = 0; i < 4; i++) {
        put(SECTIONS + (uint64_t)i * 24 + 8, GAME_BASE + (uint64_t)i * 0x10000);
        put(SECTIONS + (uint64_t)i * 24 + 16, 0x8000);
    }
    memset(g_arena + (PATHS - KERNEL) + 4 * PATH_STEP, 'x', 900);
    memcpy(g_arena + (PATHS - KERNEL) + 4 * PATH_STEP + 900, "/a.prx", 7);
    put(DYNAMIC + 0x28, SYMBOLS);
    put(DYNAMIC + 0x30, 24 * 4);
    put(DYNAMIC + 0x38, STRINGS);
    put(DYNAMIC + 0x40, 60);
    memcpy(g_arena + (STRINGS - KERNEL), "\0AAAAAAAAAAA#B\0BBBBBBBBBBB#C\0CCCCCCCCCCC#D\0", 44);
    for (int i = 0; i < 4; i++) {
        put(SYMBOLS + (uint64_t)i * 24, i == 3 ? 55 : 1 + (uint64_t)i * 14);
        put(SYMBOLS + (uint64_t)i * 24 + 8, i == 2 ? 0 : 0x1000 * (uint64_t)(i + 1));
    }
    put(SPACE + ROOT_AT, node_at(0));
    for (int i = 0; i < 3; i++) {
        static const uint64_t start[3] = {0x500000, 0x400000, 0x600000};
        put(node_at(i) + 0x20, start[i]);
        put(node_at(i) + 0x28, start[i] + 0x8000);
        put(node_at(i) + 0x64, 0xff00 | (uint64_t)(3 + i));
    }
    put(node_at(0) + 0x10, node_at(1));
    put(node_at(0) + 0x18, node_at(2));
    put(SPACE + PMAP_AT + 0x20, TABLES + ROOT);
    put(SPACE + PMAP_AT + 0x28, ROOT);
    put(TABLES + ROOT, 0x4000 | 0x67);
    put(TABLES + 0x4000, 0x5000 | 0x67);
    put(TABLES + 0x4008, 0x40000000ull | 0xe7);
    put(TABLES + 0x5000, 0x6000 | 0x67);
    put(TABLES + 0x5008, 0xa00000ull | 0xe7);
    put(TABLES + 0x6000 + 5 * 8, 0x800000000009000ull | 0x67);
}

static int survey(ig_section *s, ig_symbol *w)
{
    static const ig_symbol want[3] = {{"libkernel.sprx", "AAAAAAAAAAA", 5}, {"libSceAgc.sprx", "BBBBBBBBBBB", 5}, {"libSceAgc.sprx", "CCCCCCCCCCC", 5}};
    memcpy(w, want, sizeof(want));
    return ig_kernel_survey(&K, proc_at(2), s, w, 3);
}

static const uint64_t g_bad[] = {1, 0x1234, 0x400000, 0x7ffffffffff8ull, 0x800000000000ull, 0x1234567812345678ull, 0xffff7ffffffffff8ull, 0xfffffffffffff000ull, ~0ull};
#define BADS (sizeof(g_bad) / sizeof(g_bad[0]))

static void test_survey(void)
{
    ig_section s[IG_SECTIONS];
    ig_symbol w[3];
    build();
    CHECK(survey(s, w) == 0 && !g_wild && g_reads < 60);
    for (int i = 0; i < 4; i++)
        CHECK(s[i].start == GAME_BASE + (uint64_t)i * 0x10000 && s[i].bytes == 0x8000);
    CHECK(w[0].at == LIBRARY_BASE + 0x1000 && w[1].at == LIBRARY_BASE * 2 + 0x2000 && w[2].at == 0);

    const uint64_t pointers[] = {proc_at(2) + 0x3e8, LIST, module_at(0), module_at(3), module_at(1) + 8, module_at(4) + 8, module_at(0) + 0x40,
                                 module_at(1) + 0x148, DYNAMIC + 0x28, DYNAMIC + 0x38};
    for (size_t p = 0; p < sizeof(pointers) / sizeof(pointers[0]); p++)
        for (size_t i = 0; i < BADS; i++) {
            build();
            put(pointers[p], g_bad[i]);
            CHECK(survey(s, w) == -1 && !g_wild);
            build();
            put(pointers[p], p == 4 || p == 5 || p > 7 ? 7 : KERNEL + 0x1001);
            CHECK(survey(s, w) == -1 && !g_wild);
        }
    for (size_t p = 0; p < sizeof(pointers) / sizeof(pointers[0]); p++) {
        build();
        put(pointers[p], 0);
        CHECK((survey(s, w) == 0) == (pointers[p] == module_at(0) || pointers[p] == module_at(3)) && !g_wild);
    }
    CHECK(ig_kernel_survey(&K, 0, s, w, 3) == -1 && ig_kernel_survey(&K, 8, s, w, 3) == -1 && !g_wild);
}

static void test_survey_bounds(void)
{
    ig_section s[IG_SECTIONS];
    ig_symbol w[3];
    for (int from = 0; from < LIBRARIES; from++)
        for (int to = 0; to <= from; to++) {
            build();
            put(module_at(from), module_at(to));
            CHECK(survey(s, w) == -1 && !g_wild && g_reads <= IG_MODULES_MAX * 12);
        }
    static const struct {
        uint64_t at;
        uint64_t value;
    } wrong[] = {{MODULES + 0x48, 3},           {MODULES + 0x48, 5},      {MODULES + 0x30, 0},        {MODULES + 0x38, 0},
                 {MODULES + 0x38, ~0ull},       {SECTIONS + 8, 0x1000},   {SECTIONS + 8, 0x400008},   {SECTIONS + 16, 0},
                 {SECTIONS + 16, ~0ull},        {SECTIONS + 32, 0x400000}, {MODULES + 0x28, 9},       {DYNAMIC + 0x30, IG_SYMBOLS_MAX + 1},
                 {DYNAMIC + 0x40, ~0ull},       {DYNAMIC + 0x30, 0},      {DYNAMIC + 0x40, 0}};
    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
        build();
        put(wrong[i].at, wrong[i].value);
        CHECK(survey(s, w) == -1 && !g_wild);
    }
    build();
    memset(g_arena + (PATHS - KERNEL) + 5 * PATH_STEP, 'y', 1100);
    CHECK(survey(s, w) == -1 && !g_wild);
}

static void test_survey_changes(void)
{
    ig_section s[IG_SECTIONS];
    ig_symbol w[3];
    build();
    CHECK(survey(s, w) == 0);
    int all = g_reads, seen = 0;
    for (int at = 2; at <= all; at++) {
        build();
        g_change_at = at;
        g_change_where = LIST;
        g_change_to = module_at(1);
        CHECK(survey(s, w) == -1 && !g_wild);
        build();
        g_change_at = at;
        g_change_where = module_at(2) + 0x30;
        g_change_to = LIBRARY_BASE * 9;
        int rc = survey(s, w);
        CHECK(!g_wild && (rc == -1 || w[1].at == LIBRARY_BASE * 2 + 0x2000 || w[1].at == LIBRARY_BASE * 9 + 0x2000));
        seen += rc == -1;
        build();
        g_change_at = at;
        g_change_where = module_at(3);
        g_change_to = 0x4141414141414141ull;
        survey(s, w);
        CHECK(!g_wild);
    }
    CHECK(seen > 0);
}

static void test_procs(void)
{
    uint64_t at = 0;
    build();
    CHECK(ig_kernel_proc(&K, ALLPROC, GAME_PID, &at) == 0 && at == proc_at(2) && !g_wild);
    CHECK(ig_kernel_proc(&K, ALLPROC, 1, &at) == -1 && ig_kernel_proc(&K, 0, GAME_PID, &at) == -1 && !g_wild);
    for (size_t i = 0; i < BADS; i++) {
        build();
        put(proc_at(1), g_bad[i]);
        CHECK(ig_kernel_proc(&K, ALLPROC, GAME_PID, &at) == -1 && !g_wild);
        build();
        put(ALLPROC, g_bad[i]);
        CHECK(ig_kernel_proc(&K, ALLPROC, GAME_PID, &at) == -1 && !g_wild);
    }
    build();
    put(proc_at(1), proc_at(0));
    CHECK(ig_kernel_proc(&K, ALLPROC, GAME_PID, &at) == -1 && g_reads <= 2 * IG_PROCS_MAX + 1);
}

static void test_entries(void)
{
    ig_entry e;
    build();
    CHECK(ig_kernel_entry(&K, proc_at(2), 0x401000, 1, &e) == 1 && e.entry == node_at(1) && e.start == 0x400000 && e.end == 0x408000 && e.prot == 4);
    CHECK(ig_kernel_entry(&K, proc_at(2), 0x500000, 0x8000, &e) == 1 && e.prot == 3);
    CHECK(ig_kernel_entry(&K, proc_at(2), 0x607fff, 1, &e) == 1 && e.prot == 5);
    CHECK(ig_kernel_entry(&K, proc_at(2), 0x408000, 0xf8000, &e) == 0);
    CHECK(ig_kernel_entry(&K, proc_at(2), 0x408000, 0xf8001, &e) == 1 && e.start == 0x500000);
    CHECK(ig_kernel_entry(&K, proc_at(2), 0x700000, 0x8000, &e) == 0 && ig_kernel_entry(&K, proc_at(2), 0x100000, 0x8000, &e) == 0);
    CHECK(ig_kernel_entry(&K, proc_at(2), ~0ull, 0x8000, &e) == -1 && ig_kernel_entry(&K, 0, 0x400000, 1, &e) == -1 && !g_wild);
    CHECK(ig_kernel_gap(&K, proc_at(2), 0x100000, 0x10000000, 0x8000) == 0x100000);
    CHECK(ig_kernel_gap(&K, proc_at(2), 0x400000, 0x10000000, 0x8000) == 0x600000 + 0x200000);
    CHECK(ig_kernel_gap(&K, proc_at(2), 0x408000, 0x10000000, 0xf8000) == 0x408000);
    CHECK(ig_kernel_gap(&K, proc_at(2), 0x400000, 0x607000, 0x8000) == 0 && ig_kernel_gap(&K, proc_at(2), 0x100000, 0x104000, 0x8000) == 0);
    CHECK(ig_kernel_gap(&K, proc_at(2), 0, 0x10000000, 0x8000) == 0 && ig_kernel_gap(&K, 0, 0x400000, 0x10000000, 0x8000) == 0 && !g_wild);
    const uint64_t pointers[] = {proc_at(2) + SPACE_AT, SPACE + ROOT_AT, node_at(0) + 0x10};
    for (size_t p = 0; p < 3; p++)
        for (size_t i = 0; i < BADS; i++) {
            build();
            put(pointers[p], g_bad[i]);
            CHECK(ig_kernel_entry(&K, proc_at(2), 0x400000, 1, &e) == -1 && !g_wild);
        }
    build();
    put(node_at(1) + 0x10, node_at(0));
    CHECK(ig_kernel_entry(&K, proc_at(2), 0x100000, 1, &e) == -1 && g_reads <= IG_DEPTH_MAX + 2);
}

static void test_pages(void)
{
    ig_pages p;
    uint64_t at = 0;
    size_t room = 0;
    build();
    CHECK(ig_kernel_pages(&K, proc_at(2), &p) == 0 && p.tables == TABLES && p.root == ROOT);
    CHECK(ig_kernel_translate(&K, &p, 0x5123, &at, &room) == 0 && at == TABLES + 0x9123 && room == 0xedd);
    CHECK(ig_kernel_translate(&K, &p, 0x212345, &at, &room) == 0 && at == TABLES + 0xa12345 && room == 0x200000 - 0x12345);
    CHECK(ig_kernel_translate(&K, &p, 0x40000010, &at, &room) == 0 && at == TABLES + 0x40000010 && room == 0x40000000 - 0x10);
    CHECK(ig_kernel_translate(&K, &p, 0x6000, &at, &room) == -1 && ig_kernel_translate(&K, &p, 0x600000, &at, &room) == -1);
    CHECK(ig_kernel_translate(&K, &p, 0xffff800000005000ull, &at, &room) == -1 && !g_wild);
    for (int level = 0; level < 4; level++) {
        static const uint64_t entries[4] = {TABLES + ROOT, TABLES + 0x4000, TABLES + 0x5000, TABLES + 0x6000 + 40};
        build();
        put(entries[level], 0x800000000ull | 0x67);
        CHECK(ig_kernel_translate(&K, &p, 0x5123, &at, &room) == -1 && !g_wild);
        build();
        put(entries[level], peek(entries[level]) & ~1ull);
        CHECK(ig_kernel_translate(&K, &p, 0x5123, &at, &room) == -1 && !g_wild);
    }
    for (size_t i = 0; i < BADS; i++) {
        build();
        put(SPACE + PMAP_AT + 0x20, g_bad[i]);
        CHECK(ig_kernel_pages(&K, proc_at(2), &p) == -1 && !g_wild);
    }
    build();
    put(SPACE + PMAP_AT + 0x28, 0);
    CHECK(ig_kernel_pages(&K, proc_at(2), &p) == -1);
    ig_kernel none = K;
    none.pmap_at = 0;
    build();
    CHECK(ig_kernel_pages(&none, proc_at(2), &p) == -1 && g_reads == 0);
}

int main(void)
{
    test_survey();
    test_survey_bounds();
    test_survey_changes();
    test_procs();
    test_entries();
    test_pages();
    printf("test_ingame_kernel: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
