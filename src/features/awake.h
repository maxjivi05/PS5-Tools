#ifndef PS5T_AWAKE_H
#define PS5T_AWAKE_H

enum { AWAKE_OFF = 0, AWAKE_JOBS = 1, AWAKE_ALWAYS = 2 };

static inline int awake_wanted(int mode, int busy)
{
    return mode == AWAKE_ALWAYS || (mode == AWAKE_JOBS && busy);
}

int awake_start(void);

#endif
