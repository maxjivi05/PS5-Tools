#include "../src/ingame/ig_inject.h"
#include "../src/ingame/ig_stub.h"

#include <fcntl.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern const unsigned char ps5t_ingame[];
extern const size_t ps5t_ingame_len;
extern const unsigned char ps5t_ingame_stub[];
extern const size_t ps5t_ingame_stub_len;

#define CODE_AT 0x400000000ull
#define CODE_BYTES 0x8000u
#define CODE_USED 0x5a07u
#define IMPORTS_AT 0x400010000ull
#define IMPORTS_BYTES 0x8000u
#define DATA_AT 0x400020000ull
#define DATA_BYTES (80ull << 20)
#define THREADS 4
#define FIRST_PLACE 0x6d40000000ull
#define SECOND_PLACE 0x8740000000ull

static int fails;
static int checks;
static char g_case[96];

#define CHECK(cond)                                                                     \
    do {                                                                                \
        checks++;                                                                       \
        if (!(cond)) {                                                                  \
            fprintf(stderr, "%s:%d: %s [%s]\n", __FILE__, __LINE__, #cond, g_case); \
            fails++;                                                                    \
        }                                                                               \
    } while (0)

typedef struct {
    int registers;
    int no_pad_read;
    int no_pad;
    int no_flip;
    int rate;
    int many;
    int in_data;
    int full;
    int hole;
    int plain_code;
    int busy_place;
    int never_registers;
    int no_memory;
    int flexible;
    int map_fails_at;
    int elsewhere;
    int nap_us;
} game_kind;

static struct {
    int ready;
    int quit;
    uint64_t calls[THREADS];
    uint64_t registered;
    uint64_t flips;
    uint64_t pads;
    uint64_t rates;
    uint64_t wrong;
    int64_t taken;
    int maps;
    int allocs;
    uint64_t flex_at[64];
} *g_seen;

static game_kind g_kind;

static void add(uint64_t *v)
{
    __atomic_add_fetch(v, 1, __ATOMIC_SEQ_CST);
}

static uint64_t get(uint64_t *v)
{
    return __atomic_load_n(v, __ATOMIC_SEQ_CST);
}

static uint64_t fake_register(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g, uint64_t h)
{
    if (b != a + 1 || c != a + 2 || d != 0 || e != a + 4 || f != a + 5 || g != a + 6 || h != a + 7)
        add(&g_seen->wrong);
    add(&g_seen->registered);
    return a * 3 & 0x7fffffff;
}

static uint64_t fake_flip(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f)
{
    if (b != a + 1 || c != a + 2 || d != a + 3 || e != a + 4 || f != a + 5)
        add(&g_seen->wrong);
    add(&g_seen->flips);
    return a * 5;
}

static int32_t fake_pad_read(int32_t handle, void *data, int32_t count)
{
    (void)data;
    (void)count;
    add(&g_seen->pads);
    return -handle;
}

static int32_t fake_pad_state(int32_t handle, void *data)
{
    (void)data;
    add(&g_seen->pads);
    return -handle;
}

static int32_t fake_rate(uint64_t a)
{
    add(&g_seen->rates);
    return (int32_t)a + 9;
}

static int32_t fake_pending(int32_t handle)
{
    return -handle;
}

static int32_t fake_status(int32_t handle, uint64_t *v)
{
    v[0] = 77;
    return -handle;
}

static int32_t fake_alloc(int64_t from, int64_t to, uint64_t bytes, uint64_t align, int32_t type, int64_t *phys)
{
    if (g_kind.no_memory || from || to != 1ll << 33 || bytes % IG_PAGE || align != IG_REGION_ALIGN || type)
        return -1;
    __atomic_add_fetch(&g_seen->taken, (int64_t)bytes, __ATOMIC_SEQ_CST);
    *phys = 0x1000000ll * __atomic_add_fetch(&g_seen->allocs, 1, __ATOMIC_SEQ_CST);
    return 0;
}

static int32_t fake_map(void **at, uint64_t bytes, int32_t prot, int32_t flags, int64_t phys, uint64_t align)
{
    int n = __atomic_add_fetch(&g_seen->maps, 1, __ATOMIC_SEQ_CST);
    if (n == g_kind.map_fails_at || prot != 3 || flags || phys % IG_PAGE || align != IG_PAGE || bytes % IG_PAGE)
        return -1;
    void *want = g_kind.elsewhere ? NULL : *at;
    void *got = mmap(want, bytes, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (got == MAP_FAILED)
        return -1;
    memset(got, 0xee, bytes);
    *at = got;
    return 0;
}

static int32_t fake_flex(void **at, uint64_t bytes, int32_t prot, int32_t flags)
{
    if (!g_kind.flexible || (g_kind.flexible == 1 && *at != (void *)FIRST_PLACE) || prot != 3 || flags || bytes % IG_PAGE)
        return -1;
    void *got = mmap(*at, bytes, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (got == MAP_FAILED)
        return -1;
    __atomic_add_fetch(&g_seen->taken, (int64_t)bytes, __ATOMIC_SEQ_CST);
    for (int i = 0;; i = (i + 1) % 64) {
        uint64_t none = 0;
        if (__atomic_compare_exchange_n(&g_seen->flex_at[i], &none, (uint64_t)got, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
            break;
    }
    *at = got;
    return 0;
}

static int32_t fake_unmap(void *at, uint64_t bytes)
{
    for (int i = 0; i < 64; i++)
        if (__atomic_load_n(&g_seen->flex_at[i], __ATOMIC_SEQ_CST) == (uint64_t)at) {
            __atomic_store_n(&g_seen->flex_at[i], 0, __ATOMIC_SEQ_CST);
            __atomic_sub_fetch(&g_seen->taken, (int64_t)bytes, __ATOMIC_SEQ_CST);
        }
    return munmap(at, bytes);
}

static int32_t fake_release(int64_t phys, uint64_t bytes)
{
    __atomic_sub_fetch(&g_seen->taken, (int64_t)bytes, __ATOMIC_SEQ_CST);
    return phys > 0 ? 0 : -1;
}

static uint64_t fake_size(void)
{
    return 1ull << 33;
}

static int32_t fake_sleep(uint32_t us)
{
    return us == IG_STUB_NAP_US ? usleep((useconds_t)(g_kind.nap_us ? g_kind.nap_us : 20)) : -1;
}

static int32_t fake_other(void)
{
    return -1;
}

static const struct {
    const char *name;
    void *at;
} g_symbols[] = {
    {"sceAgcDcbSetFlip", fake_flip},
    {"sceVideoOutRegisterBuffers2", fake_register},
    {"scePadRead", fake_pad_read},
    {"scePadReadState", fake_pad_state},
    {"sceVideoOutSetFlipRate", fake_rate},
    {"sceVideoOutIsFlipPending", fake_pending},
    {"sceVideoOutGetFlipStatus", fake_status},
    {"sceAgcCbNop", fake_other},
    {"sceKernelAllocateDirectMemory", fake_alloc},
    {"sceKernelMapDirectMemory", fake_map},
    {"sceKernelReleaseDirectMemory", fake_release},
    {"sceKernelAvailableDirectMemorySize", fake_other},
    {"sceKernelGetDirectMemorySize", fake_size},
    {"sceKernelMunmap", fake_unmap},
    {"sceKernelUsleep", fake_sleep},
    {"sceKernelMapFlexibleMemory", fake_flex},
};

enum { SLOT_FLIP, SLOT_REGISTER, SLOT_REGISTER_TWO, SLOT_PAD_READ, SLOT_PAD_STATE, SLOT_RATE, SLOT_PENDING, SLOT_STATUS, SLOTS };

static uint64_t slot_at(int i)
{
    uint64_t base = i == SLOT_REGISTER && g_kind.in_data ? DATA_AT + DATA_BYTES - 0x3000 : IMPORTS_AT;
    return base + 0x18 + (uint64_t)i * 0x1230;
}

static uint64_t original(int i)
{
    static void *const from[SLOTS] = {fake_flip, fake_register, fake_register, fake_pad_read, fake_pad_state, fake_rate, fake_pending, fake_status};
    int gone = (i == SLOT_FLIP && g_kind.no_flip) || (i == SLOT_PAD_READ && (g_kind.no_pad_read || g_kind.no_pad)) || (i == SLOT_PAD_STATE && g_kind.no_pad) ||
               (i == SLOT_RATE && g_kind.rate < 2) || (i == SLOT_REGISTER_TWO && g_kind.in_data);
    return gone ? 0 : (uint64_t)from[i];
}

static uint64_t through(int i)
{
    return __atomic_load_n((uint64_t *)slot_at(i), __ATOMIC_SEQ_CST);
}

typedef uint64_t (*register_fn)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
typedef uint64_t (*flip_fn)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
typedef int32_t (*state_fn)(int32_t, void *);
typedef int32_t (*rate_fn)(uint64_t);
typedef int32_t (*pending_fn)(int32_t);
typedef int32_t (*status_fn)(int32_t, uint64_t *);

static void *player(void *arg)
{
    int me = (int)(intptr_t)arg;
    uint8_t pad[256] = {0};
    for (uint64_t n = 1; !__atomic_load_n(&g_seen->quit, __ATOMIC_SEQ_CST); n++) {
        uint64_t a = n * THREADS + (uint64_t)me;
        if (!g_kind.never_registers) {
            int slot = n % 2 && !g_kind.in_data ? SLOT_REGISTER_TWO : SLOT_REGISTER;
            if (((register_fn)through(slot))(a, a + 1, a + 2, 0, a + 4, a + 5, a + 6, a + 7) != (a * 3 & 0x7fffffff))
                add(&g_seen->wrong);
        }
        if (through(SLOT_FLIP) && ((flip_fn)through(SLOT_FLIP))(a, a + 1, a + 2, a + 3, a + 4, a + 5) != a * 5)
            add(&g_seen->wrong);
        if (through(SLOT_PAD_STATE) && ((state_fn)through(SLOT_PAD_STATE))(7, pad) != -7)
            add(&g_seen->wrong);
        if (through(SLOT_RATE) && ((rate_fn)through(SLOT_RATE))(a & 0xffff) != (int32_t)(a & 0xffff) + 9)
            add(&g_seen->wrong);
        uint64_t status[16] = {0};
        if (((pending_fn)through(SLOT_PENDING))(7) != -7 || ((status_fn)through(SLOT_STATUS))(7, status) != -7 || status[0] != 77)
            add(&g_seen->wrong);
        add(&g_seen->calls[me]);
        usleep(50);
    }
    return NULL;
}

static void *section(uint64_t at, uint64_t bytes)
{
    void *p = mmap((void *)at, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED)
        _exit(9);
    return p;
}

static void game(void)
{
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    uint8_t *code = section(CODE_AT, CODE_BYTES);
    memset(code, 0xc3, g_kind.full ? CODE_BYTES - 700 : CODE_USED);
    if (g_kind.hole)
        memset(code + CODE_BYTES - 0x1000, 0xc3, 0x1000);
    mprotect(code, CODE_BYTES, g_kind.plain_code ? PROT_READ : PROT_EXEC);
    section(IMPORTS_AT, IMPORTS_BYTES);
    section(DATA_AT, DATA_BYTES);
    if (g_kind.busy_place && mmap((void *)(FIRST_PLACE + 0x20000), IG_PAGE, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == MAP_FAILED)
        _exit(9);
    for (int i = 0; i < SLOTS; i++) {
        uint64_t v = original(i);
        memcpy((void *)slot_at(i), &v, 8);
    }
    for (int i = 0; i < g_kind.many; i++)
        *(uint64_t *)(IMPORTS_AT + 0x7000 + (uint64_t)i * 8) = (uint64_t)fake_flip;
    pthread_t t[THREADS];
    for (int i = 0; i < THREADS; i++)
        if (pthread_create(&t[i], NULL, player, (void *)(intptr_t)i) != 0)
            _exit(9);
    __atomic_store_n(&g_seen->ready, 1, __ATOMIC_SEQ_CST);
    for (int i = 0; i < THREADS; i++)
        pthread_join(t[i], NULL);
    _exit(0);
}

enum { FAIL_NEVER, FAIL_BEFORE, FAIL_AFTER, FAIL_DIES, FAIL_SLOW };

static struct {
    int pid;
    int mem;
    int held;
    int holds;
    int runnable;
    uint64_t code_at;
    int op;
    int fail_at;
    int burst;
    int how;
    int writes;
    int allowed;
    int speed;
    int rate_symbol;
    int surveys;
    int symbols_after;
    int64_t slow_us;
    char said[4096];
    jmp_buf dead;
} g;

static void nap(int us)
{
    usleep((useconds_t)us);
}

static int trip(void)
{
    if (++g.op < g.fail_at || g.op > g.fail_at + g.burst)
        return FAIL_NEVER;
    if (g.how == FAIL_DIES) {
        if (g.held)
            kill(g.pid, SIGCONT);
        longjmp(g.dead, 1);
    }
    if (g.how == FAIL_SLOW)
        nap((int)g.slow_us);
    return g.how;
}

static int box_survey(void *ctx, ig_target *out, ig_wish *wishes, int count)
{
    (void)ctx;
    CHECK(g.held);
    g.surveys++;
    int t = trip();
    if (t == FAIL_BEFORE)
        return -1;
    *out = (ig_target){CODE_AT, CODE_BYTES, IMPORTS_AT, IMPORTS_BYTES, DATA_AT, DATA_BYTES};
    for (int w = 0; w < count; w++) {
        wishes[w].at = 0;
        for (size_t i = 0; i < sizeof(g_symbols) / sizeof(g_symbols[0]); i++)
            if (strcmp(g_symbols[i].name, wishes[w].name) == 0 && g.surveys > g.symbols_after &&
                (g.rate_symbol || strcmp(wishes[w].name, "sceVideoOutSetFlipRate") != 0))
                wishes[w].at = (uint64_t)g_symbols[i].at;
    }
    return t == FAIL_AFTER ? -1 : 0;
}

static int raw_read(uint64_t at, void *buf, size_t bytes)
{
    return pread(g.mem, buf, bytes, (off_t)at) == (ssize_t)bytes ? 0 : -1;
}

static int box_read(void *ctx, uint64_t at, void *buf, size_t bytes)
{
    (void)ctx;
    int t = trip();
    if (t == FAIL_BEFORE)
        return -1;
    int rc = raw_read(at, buf, bytes);
    return t == FAIL_AFTER ? -1 : rc;
}

static int box_write(void *ctx, uint64_t at, const void *buf, size_t bytes)
{
    (void)ctx;
    int t = trip();
    if (t == FAIL_BEFORE)
        return -1;
    g.writes++;
    int ok = pwrite(g.mem, buf, bytes, (off_t)at) == (ssize_t)bytes;
    return ok && t != FAIL_AFTER ? 0 : -1;
}

static int box_hold(void *ctx)
{
    int st = 0;
    (void)ctx;
    if (trip() == FAIL_BEFORE)
        return 1;
    if (kill(g.pid, SIGSTOP) != 0 || waitpid(g.pid, &st, WUNTRACED) != g.pid || !WIFSTOPPED(st))
        return -1;
    g.held = 1;
    g.holds++;
    return 0;
}

static int box_ready(void *ctx)
{
    (void)ctx;
    return trip() != FAIL_BEFORE && g.held;
}

static void box_release(void *ctx)
{
    (void)ctx;
    CHECK(g.held);
    g.held = 0;
    kill(g.pid, SIGCONT);
}

static int entry_of(uint64_t at, uint64_t *start, uint64_t *end, int *prot)
{
    char path[64], line[256], flags[8];
    int found = -1;
    snprintf(path, sizeof(path), "/proc/%d/maps", g.pid);
    FILE *f = fopen(path, "r");
    while (f && found != 0 && fgets(line, sizeof(line), f)) {
        unsigned long a, b;
        if (sscanf(line, "%lx-%lx %7s", &a, &b, flags) == 3 && at >= a && at < b) {
            *start = a;
            *end = b;
            *prot = (flags[0] == 'r') | (flags[1] == 'w') << 1 | (flags[2] == 'x') << 2;
            found = 0;
        }
    }
    if (f)
        fclose(f);
    return found;
}

static int box_protection(void *ctx, uint64_t at, size_t bytes)
{
    uint64_t start, end;
    int prot;
    (void)ctx;
    if (trip() == FAIL_BEFORE || !bytes || entry_of(at, &start, &end, &prot) != 0)
        return -1;
    return prot != 7 ? prot : at == g.code_at && g.runnable ? 7 : 3;
}

static int box_protect(void *ctx, uint64_t at, size_t bytes, int prot)
{
    (void)ctx;
    uint64_t start, end;
    int old;
    CHECK(g.held && bytes % IG_PAGE == 0);
    int t = trip();
    if (t == FAIL_BEFORE || entry_of(at, &start, &end, &old) != 0 || start != at || end != at + bytes)
        return -1;
    g.code_at = at;
    g.runnable = prot == 7;
    return t == FAIL_AFTER ? -1 : 0;
}

static uint64_t box_vacant(void *ctx, uint64_t from, uint64_t limit, size_t bytes)
{
    (void)ctx;
    CHECK(g.held && from + bytes <= limit);
    if (trip() == FAIL_BEFORE)
        return 0;
    for (uint64_t at = from, end = from + bytes; at < end; at += IG_PAGE) {
        uint64_t start, stop;
        int prot;
        if (entry_of(at, &start, &stop, &prot) == 0)
            return 0;
    }
    return from;
}

static int64_t box_now(void *ctx)
{
    struct timespec ts;
    (void)ctx;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ((int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000) * g.speed;
}

static void box_nap(void *ctx, int us)
{
    (void)ctx;
    nap(us / 50);
}

static void box_say(void *ctx, const char *text)
{
    (void)ctx;
    size_t n = strlen(g.said);
    CHECK(!g.held && strlen(text) < 220);
    snprintf(g.said + n, sizeof(g.said) - n, "%s\n", text);
}

static int box_allowed(void *asker)
{
    (void)asker;
    return g.allowed;
}

static const ig_ops g_ops = {
    .allowed = box_allowed,
    .survey = box_survey,
    .read = box_read,
    .write = box_write,
    .hold = box_hold,
    .ready = box_ready,
    .release = box_release,
    .protection = box_protection,
    .vacant = box_vacant,
    .protect = box_protect,
    .now_us = box_now,
    .nap = box_nap,
    .say = box_say,
};

static uint8_t *g_module;
static ig_load g_load;

static void game_start(const game_kind *kind)
{
    static const game_kind plain = {0};
    g_kind = kind ? *kind : plain;
    memset(g_seen, 0, sizeof(*g_seen));
    memset(&g, 0, offsetof(__typeof__(g), dead));
    memset(&g_load, 0, sizeof(g_load));
    g.allowed = g.speed = g.rate_symbol = 1;
    fflush(NULL);
    g.pid = fork();
    if (g.pid == 0)
        game();
    g.fail_at = 1 << 30;
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/mem", g.pid);
    g.mem = open(path, O_RDWR);
    for (int i = 0; i < 5000 && !__atomic_load_n(&g_seen->ready, __ATOMIC_SEQ_CST); i++)
        nap(200);
    CHECK(g.mem >= 0 && g_seen->ready);
}

static ig_inbox g_inbox;

static ig_inject_state step(ig_inject_result *r)
{
    const ig_images images = {g_module, ps5t_ingame_len, ps5t_ingame_stub, ps5t_ingame_stub_len, 1000000000};
    return ig_inject(&g_load, &g_ops, &images, &g_inbox, r);
}

static ig_inject_state load(ig_inject_result *r)
{
    ig_inject_state state = IG_INJECT_LATER;
    for (int i = 0; i < 4000 && (state == IG_INJECT_ARMED || (state == IG_INJECT_LATER && i < 40)); i++) {
        if (i)
            nap(300);
        state = step(r);
    }
    return state;
}

static int plays_on(void)
{
    uint64_t want[THREADS];
    for (int i = 0; i < THREADS; i++)
        want[i] = get(&g_seen->calls[i]) + 5;
    for (int n = 0; n < 4000; n++) {
        int done = 0;
        for (int i = 0; i < THREADS; i++)
            done += get(&g_seen->calls[i]) >= want[i];
        if (done == THREADS)
            return get(&g_seen->wrong) == 0;
        nap(500);
    }
    return 0;
}

static int untouched(void)
{
    int same = 1;
    for (int i = 0; i < SLOTS; i++) {
        uint64_t v = 1;
        same &= raw_read(slot_at(i), &v, 8) == 0 && v == original(i);
    }
    return same;
}

static int code_clean(void)
{
    uint8_t code[CODE_BYTES];
    if (raw_read(CODE_AT, code, sizeof(code)) != 0)
        return 0;
    for (size_t i = 0; i < CODE_BYTES; i++)
        if (code[i] != (i < CODE_USED ? 0xc3 : 0))
            return 0;
    return 1;
}

static int wired(void)
{
    ig_head h;
    memcpy(&h, g_module, sizeof(h));
    const uint32_t to[SLOTS] = {h.flip_at, h.register_at, h.register_at, h.pad_read_at, h.pad_state_at, h.flip_rate_at, h.flip_pending_at, h.flip_status_at};
    int good = 1;
    for (int i = 0; i < SLOTS; i++) {
        uint64_t v = 1, want = original(i) && to[i] ? g_load.base + to[i] : original(i);
        good &= raw_read(slot_at(i), &v, 8) == 0 && v == want;
    }
    return good;
}

static int nothing_kept(void)
{
    for (int i = 0; i < 400; i++) {
        if (__atomic_load_n(&g_seen->taken, __ATOMIC_SEQ_CST) == 0)
            return 1;
        nap(500);
    }
    return 0;
}

static void game_end(void)
{
    int st = 0;
    CHECK(plays_on());
    __atomic_store_n(&g_seen->quit, 1, __ATOMIC_SEQ_CST);
    CHECK(waitpid(g.pid, &st, 0) == g.pid && WIFEXITED(st) && WEXITSTATUS(st) == 0);
    CHECK(get(&g_seen->wrong) == 0);
    close(g.mem);
}

static void test_loads(void)
{
    static const game_kind kinds[] = {{0}, {.no_pad_read = 1}, {.in_data = 1}, {.hole = 1}, {.busy_place = 1}, {.rate = 2}, {.flexible = 2}, {.flexible = 1}, {.flexible = 2, .no_memory = 1}};
    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
        ig_inject_result r;
        snprintf(g_case, sizeof(g_case), "loads %zu", i);
        game_start(&kinds[i]);
        ig_inject_state state = load(&r);
        CHECK(state == IG_INJECT_DONE && !g_load.armed);
        CHECK(r.base == (kinds[i].busy_place ? SECOND_PLACE : FIRST_PLACE) && wired());
        CHECK(!strstr(g.said, "(flexible)") == (kinds[i].flexible != 2));
        CHECK(plays_on());
        ig_shared s;
        CHECK(raw_read(r.shared, &s, sizeof(s)) == 0 && s.magic == IG_MAGIC && s.bytes == sizeof(s) && s.tsc_hz == 1000000000);
        CHECK(memcmp(&s.inbox, &g_inbox, sizeof(g_inbox)) == 0 && s.calls.flip == (uint64_t)fake_flip && s.outbox.flips > 0 && ig_outbox_ok(&s.outbox));
        CHECK(g.holds == 3 && g.surveys == 1 && strstr(g.said, "imports found") && strstr(g.said, "longest free run") && strstr(g.said, "in after"));
        CHECK(g_load.stub % 16 == 0 && g_load.stub > CODE_AT + CODE_USED && g_load.stub + ps5t_ingame_stub_len + 64 <= CODE_AT + CODE_BYTES - (kinds[i].hole ? 0x1000 : 0));
        game_end();
    }
}

static void test_optional(void)
{
    ig_inject_result r;
    ig_head h;
    uint32_t none = 0;
    memcpy(&h, g_module, sizeof(h));
    memcpy(g_module + offsetof(ig_head, flip_rate_at), &h.flip_at, 4);
    for (int i = 0; i < 3; i++) {
        game_kind kind = {.rate = i, .never_registers = 0};
        snprintf(g_case, sizeof(g_case), "optional %d", i);
        game_start(&kind);
        g.rate_symbol = i > 0;
        if (i == 2)
            memcpy(g_module + offsetof(ig_head, flip_rate_at), &h.pad_state_at, 4);
        CHECK(load(&r) == IG_INJECT_DONE && wired());
        if (i == 2)
            __atomic_store_n(&g_seen->wrong, 0, __ATOMIC_SEQ_CST);
        else
            CHECK(plays_on());
        kill(g.pid, SIGKILL);
        waitpid(g.pid, NULL, 0);
        close(g.mem);
    }
    memcpy(g_module + offsetof(ig_head, flip_rate_at), &none, 4);
}

static void refused(const char *name, const game_kind *kind, ig_inject_state want, ig_why why, const char *detail, int speed, int allowed)
{
    ig_inject_result r;
    snprintf(g_case, sizeof(g_case), "refused %s", name);
    game_start(kind);
    g.speed = speed;
    g.allowed = allowed;
    ig_inject_state state = load(&r);
    CHECK(state == want && r.why == why && strcmp(r.detail, detail) == 0);
    if (state != want || r.why != why || strcmp(r.detail, detail) != 0)
        fprintf(stderr, "  got %d %d \"%s\"\n%s", state, r.why, r.detail, g.said);
    CHECK(untouched() && nothing_kept() && !g_load.armed);
    game_end();
}

static void test_refuses(void)
{
    refused("no flip", &(game_kind){.no_flip = 1}, IG_INJECT_LATER, IG_WHY_NO_FLIP, "", 1, 1);
    refused("no pad", &(game_kind){.no_pad = 1}, IG_INJECT_LATER, IG_WHY_NO_PAD, "", 1, 1);
    refused("many", &(game_kind){.many = 4}, IG_INJECT_LATER, IG_WHY_SYMBOLS, "sceAgcDcbSetFlip", 1, 1);
    refused("late", NULL, IG_INJECT_LATER, IG_WHY_LATE, "", 1, 0);
    refused("full", &(game_kind){.full = 1}, IG_INJECT_REFUSED, IG_WHY_ACCESS, "no free code space", 1, 1);
    refused("not code", &(game_kind){.plain_code = 1}, IG_INJECT_REFUSED, IG_WHY_ACCESS, "code", 1, 1);
    refused("never registers", &(game_kind){.never_registers = 1}, IG_INJECT_REFUSED, IG_WHY_LATE, "buffers", 1000, 1);
    refused("no memory", &(game_kind){.no_memory = 1}, IG_INJECT_REFUSED, IG_WHY_LATE, "buffers", 1000, 1);
    refused("elsewhere", &(game_kind){.elsewhere = 1}, IG_INJECT_REFUSED, IG_WHY_LATE, "buffers", 1000, 1);
}

static void test_map_fails(void)
{
    for (int at = 1; at <= 2; at++) {
        ig_inject_result r;
        snprintf(g_case, sizeof(g_case), "map %d fails", at);
        game_start(&(game_kind){.map_fails_at = at});
        CHECK(load(&r) == IG_INJECT_DONE && wired());
        game_end();
    }
}

static void test_stages(void)
{
    for (int stage = IG_STAGE_STOP; stage <= IG_STAGE_HOOKS; stage++) {
        ig_inject_result r;
        snprintf(g_case, sizeof(g_case), "stage %d", stage);
        game_start(stage % 2 ? NULL : &(game_kind){.flexible = 2});
        g_load.stage = stage;
        g.speed = stage == IG_STAGE_PASS ? 300 : 1;
        ig_inject_state state = load(&r);
        if (stage == IG_STAGE_HOOKS) {
            CHECK(state == IG_INJECT_DONE && wired());
        } else {
            CHECK(state == IG_INJECT_TRIED && strcmp(r.detail, "test build, passed") == 0 && untouched() && nothing_kept());
            CHECK(stage > IG_STAGE_SPACE || (g.writes == 0 && code_clean() && g.holds == 2 && g.surveys == 1));
            CHECK(stage != IG_STAGE_PASS || (g_seen->allocs == 0 && strstr(g.said, "import put back")));
            CHECK(stage != IG_STAGE_MEET || (strstr(g.said, "buffers are being registered") && strstr(g.said, "memory ")));
        }
        game_end();
    }
}

static int ops_of(int how, int fail_at, int burst, int *kept)
{
    ig_inject_result r;
    volatile ig_inject_state state = IG_INJECT_TRIED;
    snprintf(g_case, sizeof(g_case), "how %d at %d+%d", how, fail_at, burst);
    game_start(NULL);
    g.how = how;
    g.fail_at = how ? fail_at : 1 << 30;
    g.burst = burst;
    g.slow_us = 60000;
    if (setjmp(g.dead) == 0) {
        state = load(&r);
        CHECK(!g.held && !g_load.armed);
        CHECK(state == IG_INJECT_DONE ? wired() : (state == IG_INJECT_REFUSED && untouched()));
        if (state == IG_INJECT_REFUSED) {
            int clean = nothing_kept();
            CHECK(clean || how == FAIL_SLOW || burst);
            *kept += !clean;
        }
    }
    int ops = g.op;
    CHECK(plays_on());
    game_end();
    return ops;
}

static void test_failures(void)
{
    int kept = 0, ops = ops_of(FAIL_NEVER, 0, 0, &kept);
    CHECK(ops > 40 && ops < 1500);
    for (int how = FAIL_BEFORE; how <= FAIL_SLOW; how++)
        for (int at = 1; at <= ops + 5; at++)
            for (int burst = 0; burst <= (how <= FAIL_AFTER ? 4 : 0); burst += 2)
                ops_of(how, at, burst, &kept);
    printf("test_ingame_load: %d operations, each failed, half done, last and late; memory stayed %d times when the loader was late\n", ops, kept);
}

static void test_undo(void)
{
    ig_inject_result r;
    snprintf(g_case, sizeof(g_case), "undo");
    game_start(&(game_kind){.never_registers = 1});
    CHECK(step(&r) == IG_INJECT_ARMED && g_load.armed && !untouched());
    CHECK(ig_inject_undo(&g_load, &g_ops) == 0 && untouched() && !g_load.armed);
    CHECK(ig_inject_undo(&g_load, &g_ops) == 0);
    game_end();
    snprintf(g_case, sizeof(g_case), "closed");
    game_start(&(game_kind){.never_registers = 1});
    CHECK(step(&r) == IG_INJECT_ARMED);
    kill(g.pid, SIGKILL);
    waitpid(g.pid, NULL, 0);
    CHECK(ig_inject_undo(&g_load, &g_ops) == -1 && !g_load.armed);
    close(g.mem);
}

static void test_races(void)
{
    int done = 0;
    for (int i = 0; i < 60; i++) {
        ig_inject_result r;
        snprintf(g_case, sizeof(g_case), "race %d", i);
        game_start(&(game_kind){.nap_us = 1 + i % 7 * 10});
        nap(i * 37 % 900);
        ig_inject_state state = load(&r);
        CHECK(state == IG_INJECT_DONE ? wired() : (state == IG_INJECT_REFUSED && untouched()));
        done += state == IG_INJECT_DONE;
        game_end();
    }
    CHECK(done > 30);
}

static uint64_t g_regs[8 + 16];

__asm__(".text\n"
        "record:\n"
        "    movq %r10, record_r10(%rip)\n"
        "    movups %xmm0, record_x0(%rip)\n"
        "    movups %xmm7, record_x7(%rip)\n"
        "    movq 8(%rsp), %rax\n"
        "    addq 16(%rsp), %rax\n"
        "    ret\n"
        "call_it:\n"
        "    movq %rdi, %r11\n"
        "    movups (%rsi), %xmm0\n"
        "    movups (%rsi), %xmm7\n"
        "    movq $0x1234, %r10\n"
        "    pushq $40\n"
        "    pushq $2\n"
        "    movq $1, %rdi\n"
        "    call *%r11\n"
        "    addq $16, %rsp\n"
        "    ret\n"
        ".bss\n"
        ".balign 16\n"
        "record_x0: .zero 16\n"
        "record_x7: .zero 16\n"
        "record_r10: .zero 8\n"
        ".text\n");
extern uint64_t record(void);
extern uint64_t call_it(void *entry, const void *xmm);
extern uint64_t record_r10, record_x0[2], record_x7[2];

static void test_registers(void)
{
    snprintf(g_case, sizeof(g_case), "registers");
    uint8_t *code = mmap(NULL, IG_PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    memcpy(code, ps5t_ingame_stub, ps5t_ingame_stub_len);
    int holes = 0;
    for (size_t i = 0; i + 8 <= ps5t_ingame_stub_len; i++) {
        uint64_t v;
        memcpy(&v, code + i, 8);
        if (v - IG_STUB_MARK >= IG_STUB_VALUES)
            continue;
        v = v - IG_STUB_MARK == IG_STUB_ORIGINAL ? (uint64_t)record : 0;
        memcpy(code + i, &v, 8);
        holes++;
    }
    CHECK(holes >= IG_STUB_VALUES && mprotect(code, IG_PAGE, PROT_EXEC) == 0);
    g_regs[0] = 0x1111222233334444ull;
    g_regs[1] = 0x5555666677778888ull;
    CHECK(call_it(code, g_regs) == 42);
    CHECK(record_r10 == 0x1234 && memcmp(record_x0, g_regs, 16) == 0 && memcmp(record_x7, g_regs, 16) == 0);
    munmap(code, IG_PAGE);
}

static void test_survey_once(void)
{
    ig_inject_result r;
    snprintf(g_case, sizeof(g_case), "survey once");
    game_start(&(game_kind){.no_flip = 1});
    g.symbols_after = 2;
    for (int i = 0; i < 2; i++)
        CHECK(step(&r) == IG_INJECT_LATER && r.held && r.why == IG_WHY_SYMBOLS && !g_load.surveyed);
    for (int i = 0; i < 20; i++)
        CHECK(step(&r) == IG_INJECT_LATER && !r.held && r.why == IG_WHY_NO_FLIP);
    CHECK(g.surveys == 3 && g.holds == 3 && g_load.wish_count == 16 && untouched());
    for (int i = 0; i < IG_WISHES_MAX - 16; i++) {
        static char names[IG_WISHES_MAX][8];
        snprintf(names[i], sizeof(names[i]), "n%d", i);
        CHECK(ig_inject_wish(&g_load, "x", names[i]) == 16 + i);
    }
    CHECK(ig_inject_wish(&g_load, "x", "one more") == -1 && ig_inject_wish(&g_load, "x", "n0") == 16);
    game_end();
}

static void test_images(void)
{
    ig_inject_result r;
    snprintf(g_case, sizeof(g_case), "images");
    game_start(NULL);
    g_module[0] ^= 1;
    CHECK(step(&r) == IG_INJECT_REFUSED && r.why == IG_WHY_ACCESS && strcmp(r.detail, "module") == 0 && g.holds == 0 && untouched());
    g_module[0] ^= 1;
    game_end();
}

int main(void)
{
    g_seen = mmap(NULL, 1 << 16, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    g_module = malloc(ps5t_ingame_len);
    memcpy(g_module, ps5t_ingame, ps5t_ingame_len);
    ig_settings_defaults(&g_inbox.settings);
    g_inbox.seq = 1;
    g_inbox.sum = ig_sum(&g_inbox, offsetof(ig_inbox, sum));
    test_registers();
    test_images();
    test_survey_once();
    test_loads();
    test_optional();
    test_refuses();
    test_map_fails();
    test_stages();
    test_undo();
    test_races();
    test_failures();
    printf("test_ingame_load: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
