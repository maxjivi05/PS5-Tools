#include "gamefix.h"

#include <string.h>

#define HOLD_TRIES 10
#define HOLD_PAUSE_US 2000

static const gamefix g_fixes[] = {
    {"PPSA38500", 0x65743aa, 8, 0x01, {0x18, 0xff, 0xff, 0xff, 0xff, 0xc7, 0x43, 0x20, 0x20, 0x00, 0x00, 0x00, 0x44, 0x89, 0x73, 0x28}},
};

static const gameroom g_rooms[] = {
    {"PPSA38500",
     {0x00c7a3e1, 0x00c7a627, 0x0148f3b7, 0x064a230e, 0x067a2cf2, 0x08480de4, 0x084811d7, 0x085443a4, 0x08b032ec, 0x08b03968},
     0x185c00000ull,
     0x145c00000ull},
};

const gamefix *gamefix_at(size_t i)
{
    return i < sizeof(g_fixes) / sizeof(g_fixes[0]) ? &g_fixes[i] : NULL;
}

const gamefix *gamefix_find(const char *title)
{
    const gamefix *f;
    for (size_t i = 0; (f = gamefix_at(i)); i++)
        if (strcmp(f->title, title) == 0)
            return f;
    return NULL;
}

static gamefix_result change(const gamefix *f, uint64_t at, const ig_ops *ops, uint8_t seen[GAMEFIX_WINDOW])
{
    uint8_t want[GAMEFIX_WINDOW];
    if (!ops->ready(ops->ctx) || ops->read(ops->ctx, at, seen, GAMEFIX_WINDOW) != 0)
        return GAMEFIX_FAILED;
    if (memcmp(seen, f->code, GAMEFIX_WINDOW) == 0)
        return ops->write(ops->ctx, at + f->spot, &f->now, 1) == 0 ? GAMEFIX_DONE : GAMEFIX_FAILED;
    memcpy(want, f->code, sizeof(want));
    want[f->spot] = f->now;
    return memcmp(seen, want, GAMEFIX_WINDOW) == 0 ? GAMEFIX_THERE : GAMEFIX_OTHER_CODE;
}

static int hold(const ig_ops *ops)
{
    int held = 1;
    for (int i = 0; i < HOLD_TRIES && held > 0; i++) {
        if (i)
            ops->nap(ops->ctx, HOLD_PAUSE_US);
        held = ops->hold(ops->ctx);
    }
    return held;
}

gamefix_result gamefix_apply(const gamefix *f, const ig_target *game, const ig_ops *ops, uint8_t seen[GAMEFIX_WINDOW])
{
    memset(seen, 0, GAMEFIX_WINDOW);
    if (game->code_bytes < GAMEFIX_WINDOW || f->at > game->code_bytes - GAMEFIX_WINDOW)
        return GAMEFIX_OTHER_CODE;
    if (hold(ops) != 0)
        return GAMEFIX_FAILED;
    gamefix_result r = change(f, game->code + f->at, ops, seen);
    ops->release(ops->ctx);
    return r;
}

const gameroom *gameroom_at(size_t i)
{
    return i < sizeof(g_rooms) / sizeof(g_rooms[0]) ? &g_rooms[i] : NULL;
}

const gameroom *gameroom_find(const char *title)
{
    const gameroom *r;
    for (size_t i = 0; (r = gameroom_at(i)); i++)
        if (strcmp(r->title, title) == 0)
            return r;
    return NULL;
}

static int all_hold(const gameroom *r, uint64_t code, const ig_ops *ops, uint64_t value)
{
    for (int i = 0; i < GAMEROOM_PLACES; i++) {
        uint64_t seen = 0;
        if (ops->read(ops->ctx, code + r->at[i], &seen, sizeof(seen)) != 0)
            return -1;
        if (seen != value)
            return 0;
    }
    return 1;
}

static gamefix_result swap(const gameroom *r, uint64_t code, const ig_ops *ops, uint64_t from, uint64_t to)
{
    if (!ops->ready(ops->ctx))
        return GAMEFIX_FAILED;
    int there = all_hold(r, code, ops, to), plain = all_hold(r, code, ops, from);
    if (there < 0 || plain < 0)
        return GAMEFIX_FAILED;
    if (there)
        return GAMEFIX_THERE;
    if (!plain)
        return GAMEFIX_OTHER_CODE;
    for (int i = 0; i < GAMEROOM_PLACES; i++)
        if (ops->write(ops->ctx, code + r->at[i], &to, sizeof(to)) != 0) {
            for (; i >= 0; i--)
                ops->write(ops->ctx, code + r->at[i], &from, sizeof(from));
            return GAMEFIX_FAILED;
        }
    return GAMEFIX_DONE;
}

gamefix_result gameroom_set(const gameroom *r, const ig_target *game, const ig_ops *ops, int make)
{
    for (int i = 0; i < GAMEROOM_PLACES; i++)
        if (game->code_bytes < sizeof(uint64_t) || r->at[i] > game->code_bytes - sizeof(uint64_t))
            return GAMEFIX_OTHER_CODE;
    if (hold(ops) != 0)
        return GAMEFIX_FAILED;
    gamefix_result got = swap(r, game->code, ops, make ? r->was : r->now, make ? r->now : r->was);
    ops->release(ops->ctx);
    return got;
}
