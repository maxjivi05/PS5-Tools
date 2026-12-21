#ifndef PS5T_FRAMEGEN_MODS_H
#define PS5T_FRAMEGEN_MODS_H

#include "framegen.h"

#define FRAMEGEN_MOD_GAMES 4
#define FRAMEGEN_MOD_VERSIONS 4
#define FRAMEGEN_MOD_NEEDS 8

typedef struct {
    const char *title;
    const char *versions[FRAMEGEN_MOD_VERSIONS + 1];
} framegen_mod_game;

typedef struct {
    const char *id;
    const char *name;
    const char *author;
    const char *repo;
    const char *url;
    const char *asset;
    const char *release;
    const char *proc;
    int base;
    int pro;
    int lossless;
    int preferred;
    framegen_mod_game games[FRAMEGEN_MOD_GAMES + 1];
    const char *needs[FRAMEGEN_MOD_NEEDS + 1];
} framegen_mod;

extern const framegen_provider framegen_mods_provider;

const framegen_mod *framegen_mods(int *count);
int framegen_mods_owns(const char *id, const char *proc);
int framegen_mods_gate(const char *id, char *err, size_t cap);
void framegen_mods_started(const char *id);

#endif
