#include "gamefix.h"

#include <string.h>

#define HOLD_TRIES 10
#define HOLD_PAUSE_US 2000

static const gamefix g_fixes[] = {
    {"PPSA38500", 0x65743aa, 8, 0x01, {0x18, 0xff, 0xff, 0xff, 0xff, 0xc7, 0x43, 0x20, 0x20, 0x00, 0x00, 0x00, 0x44, 0x89, 0x73, 0x28}},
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

gamefix_result gamefix_apply(const gamefix *f, const ig_target *game, const ig_ops *ops, uint8_t seen[GAMEFIX_WINDOW])
{
    memset(seen, 0, GAMEFIX_WINDOW);
    if (game->code_bytes < GAMEFIX_WINDOW || f->at > game->code_bytes - GAMEFIX_WINDOW)
        return GAMEFIX_OTHER_CODE;
    int held = 1;
    for (int i = 0; i < HOLD_TRIES && held > 0; i++) {
        if (i)
            ops->nap(ops->ctx, HOLD_PAUSE_US);
        held = ops->hold(ops->ctx);
    }
    if (held != 0)
        return GAMEFIX_FAILED;
    gamefix_result r = change(f, game->code + f->at, ops, seen);
    ops->release(ops->ctx);
    return r;
}
