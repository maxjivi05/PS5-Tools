#include "../src/features/gamefix.h"

#include <stdio.h>
#include <string.h>

static int fails;
static int checks;

#define CHECK(cond)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(cond)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); \
            fails++;                                                   \
        }                                                              \
    } while (0)

static struct {
    uint64_t at;
    uint8_t code[64];
    int later;
    int gone;
    int no_read;
    int no_write;
    int held;
    int holds;
    int naps;
    int writes;
    int unheld;
} g;

static const gamefix *g_fix;

static int hold(void *ctx)
{
    (void)ctx;
    g.holds++;
    if (g.gone)
        return -1;
    if (g.later) {
        g.later--;
        return 1;
    }
    g.held++;
    return 0;
}

static int ready(void *ctx)
{
    (void)ctx;
    return g.held == 1;
}

static void release(void *ctx)
{
    (void)ctx;
    g.held--;
}

static void nap(void *ctx, int us)
{
    (void)ctx;
    (void)us;
    g.naps++;
}

static int touch(uint64_t at, size_t bytes)
{
    g.unheld += g.held != 1;
    return at >= g.at && bytes <= sizeof(g.code) && at - g.at <= sizeof(g.code) - bytes;
}

static int from_game(void *ctx, uint64_t at, void *buf, size_t bytes)
{
    (void)ctx;
    if (!touch(at, bytes) || g.no_read)
        return -1;
    memcpy(buf, g.code + (at - g.at), bytes);
    return 0;
}

static int to_game(void *ctx, uint64_t at, const void *buf, size_t bytes)
{
    (void)ctx;
    if (!touch(at, bytes) || g.no_write)
        return -1;
    g.writes++;
    memcpy(g.code + (at - g.at), buf, bytes);
    return 0;
}

static const ig_ops g_ops = {.hold = hold, .ready = ready, .release = release, .nap = nap, .read = from_game, .write = to_game};
static ig_target g_game;
static uint8_t g_seen[GAMEFIX_WINDOW];

static void fresh(void)
{
    memset(&g, 0, sizeof(g));
    memset(g.code, 0xcc, sizeof(g.code));
    g_game = (ig_target){.code = 0x400000, .code_bytes = g_fix->at + GAMEFIX_WINDOW};
    g.at = g_game.code + g_fix->at - 16;
    memcpy(g.code + 16, g_fix->code, GAMEFIX_WINDOW);
}

static gamefix_result apply(void)
{
    gamefix_result r = gamefix_apply(g_fix, &g_game, &g_ops, g_seen);
    CHECK(g.held == 0 && g.unheld == 0);
    return r;
}

static void test_fix(const gamefix *f)
{
    uint8_t before[sizeof(g.code)];
    g_fix = f;
    CHECK(gamefix_find(f->title) == f && f->spot < GAMEFIX_WINDOW && f->code[f->spot] != f->now);

    fresh();
    memcpy(before, g.code, sizeof(before));
    CHECK(apply() == GAMEFIX_DONE && g.writes == 1 && memcmp(g_seen, f->code, sizeof(g_seen)) == 0);
    CHECK(g.code[16 + f->spot] == f->now);
    before[16 + f->spot] = f->now;
    CHECK(memcmp(before, g.code, sizeof(before)) == 0);
    CHECK(apply() == GAMEFIX_THERE && g.writes == 1);

    for (int i = 0; i < GAMEFIX_WINDOW; i++) {
        fresh();
        g.code[16 + i] ^= 0x42;
        CHECK(apply() == GAMEFIX_OTHER_CODE && g.writes == 0);
    }

    fresh();
    g_game.code_bytes--;
    CHECK(apply() == GAMEFIX_OTHER_CODE && g.holds == 0);
    g_game.code_bytes = 0;
    CHECK(apply() == GAMEFIX_OTHER_CODE && g.holds == 0);

    fresh();
    g.later = 3;
    CHECK(apply() == GAMEFIX_DONE && g.holds == 4 && g.naps == 3);
    fresh();
    g.later = 1000;
    CHECK(apply() == GAMEFIX_FAILED && g.writes == 0 && g.holds < 20);
    fresh();
    g.gone = 1;
    CHECK(apply() == GAMEFIX_FAILED && g.holds == 1);
    fresh();
    g.no_read = 1;
    CHECK(apply() == GAMEFIX_FAILED && g.writes == 0);
    fresh();
    g.no_write = 1;
    CHECK(apply() == GAMEFIX_FAILED);
}

static struct {
    uint64_t value[GAMEROOM_PLACES];
    int writes;
    int bad_write;
    int held;
    int unheld;
} m;
static const gameroom *g_room;

static uint64_t *spot(uint64_t at, size_t bytes)
{
    m.unheld += m.held != 1;
    for (int i = 0; i < GAMEROOM_PLACES; i++)
        if (at == g_game.code + g_room->at[i] && bytes == 8)
            return &m.value[i];
    return NULL;
}

static int room_hold(void *ctx)
{
    (void)ctx;
    m.held++;
    return 0;
}

static int room_ready(void *ctx)
{
    (void)ctx;
    return m.held == 1;
}

static void room_release(void *ctx)
{
    (void)ctx;
    m.held--;
}

static int room_read(void *ctx, uint64_t at, void *buf, size_t bytes)
{
    (void)ctx;
    uint64_t *v = spot(at, bytes);
    if (!v)
        return -1;
    memcpy(buf, v, 8);
    return 0;
}

static int room_write(void *ctx, uint64_t at, const void *buf, size_t bytes)
{
    (void)ctx;
    uint64_t *v = spot(at, bytes);
    if (!v || ++m.writes == m.bad_write)
        return -1;
    memcpy(v, buf, 8);
    return 0;
}

static int all_are(uint64_t value)
{
    int n = 0;
    for (int i = 0; i < GAMEROOM_PLACES; i++)
        n += m.value[i] == value;
    return n == GAMEROOM_PLACES;
}

static void room_fresh(void)
{
    memset(&m, 0, sizeof(m));
    for (int i = 0; i < GAMEROOM_PLACES; i++)
        m.value[i] = g_room->was;
    g_game = (ig_target){.code = 0x400000, .code_bytes = 0x10000000};
}

static gamefix_result room(int make)
{
    static const ig_ops ops = {.hold = room_hold, .ready = room_ready, .release = room_release, .nap = nap, .read = room_read, .write = room_write};
    gamefix_result r = gameroom_set(g_room, &g_game, &ops, make);
    CHECK(m.held == 0 && m.unheld == 0);
    return r;
}

static void test_room(const gameroom *r)
{
    g_room = r;
    CHECK(gameroom_find(r->title) == r && r->now < r->was);
    room_fresh();
    CHECK(room(1) == GAMEFIX_DONE && all_are(r->now) && m.writes == GAMEROOM_PLACES);
    CHECK(room(1) == GAMEFIX_THERE && m.writes == GAMEROOM_PLACES);
    CHECK(room(0) == GAMEFIX_DONE && all_are(r->was));
    for (int i = 0; i < GAMEROOM_PLACES; i++) {
        room_fresh();
        m.value[i] ^= 1;
        CHECK(room(1) == GAMEFIX_OTHER_CODE && m.writes == 0);
        room_fresh();
        m.bad_write = i + 1;
        CHECK(room(1) == GAMEFIX_FAILED && all_are(r->was));
        room_fresh();
        g_game.code_bytes = r->at[i] + 7;
        CHECK(room(1) == GAMEFIX_OTHER_CODE && m.writes == 0);
    }
}

int main(void)
{
    const gamefix *f;
    for (size_t i = 0; (f = gamefix_at(i)); i++)
        test_fix(f);
    const gameroom *r;
    for (size_t i = 0; (r = gameroom_at(i)); i++)
        test_room(r);
    CHECK(gameroom_find("PPSA01234") == NULL && gameroom_find("") == NULL);
    CHECK(gamefix_find("PPSA01234") == NULL && gamefix_find("") == NULL);
    printf("test_gamefix: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
