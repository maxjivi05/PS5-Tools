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

int main(void)
{
    const gamefix *f;
    for (size_t i = 0; (f = gamefix_at(i)); i++)
        test_fix(f);
    CHECK(gamefix_find("PPSA01234") == NULL && gamefix_find("") == NULL);
    printf("test_gamefix: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
