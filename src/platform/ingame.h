#ifndef PS5T_PLATFORM_INGAME_H
#define PS5T_PLATFORM_INGAME_H

#include "../ingame/ig_inject.h"

typedef struct {
    int pid;
    int64_t started;
} plat_game;

int plat_game_find(const char *title_id, plat_game *out);
int plat_game_alive(const plat_game *g);
int plat_game_halted(const plat_game *g);
int64_t plat_game_age_ms(const plat_game *g);
void plat_game_ops(plat_game *g, ig_ops *out);
int plat_game_wake(const plat_game *g);
void plat_game_pulse(const plat_game *g, char *out, size_t cap);
int plat_game_write(const plat_game *g, uint64_t at, const void *buf, size_t bytes);
uint64_t plat_tsc_hz(void);
void plat_sensors(ig_sensors *out);

#endif
