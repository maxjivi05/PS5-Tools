#ifndef PS5T_GAMEFIX_H
#define PS5T_GAMEFIX_H

#include "../ingame/ig_inject.h"

#define GAMEFIX_WINDOW 16

typedef struct {
    const char *title;
    uint64_t at;
    uint32_t spot;
    uint8_t now;
    uint8_t code[GAMEFIX_WINDOW];
} gamefix;

typedef enum { GAMEFIX_DONE, GAMEFIX_THERE, GAMEFIX_OTHER_CODE, GAMEFIX_FAILED } gamefix_result;

const gamefix *gamefix_at(size_t i);
const gamefix *gamefix_find(const char *title);
gamefix_result gamefix_apply(const gamefix *f, const ig_target *game, const ig_ops *ops, uint8_t seen[GAMEFIX_WINDOW]);

#endif
