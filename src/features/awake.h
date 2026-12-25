#ifndef PS5T_AWAKE_H
#define PS5T_AWAKE_H

enum { AWAKE_OFF = 0, AWAKE_JOBS = 1, AWAKE_ALWAYS = 2 };

static inline int awake_wanted(int mode, int busy)
{
    return mode == AWAKE_ALWAYS || (mode == AWAKE_JOBS && busy);
}

#define AWAKE_JUMP_MS 20000

static inline int awake_woke(long long wall_delta_s, long long mono_delta_ms)
{
    return wall_delta_s * 1000 - mono_delta_ms > AWAKE_JUMP_MS;
}

#define AWAKE_FROZEN_MS 8000

static inline int awake_frozen(long long wall_delta_s, long long mono_delta_ms)
{
    return wall_delta_s * 1000 > AWAKE_FROZEN_MS || mono_delta_ms > AWAKE_FROZEN_MS;
}

int awake_start(void);

#endif
