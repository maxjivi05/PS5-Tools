#include "awake.h"
#include "../core/config.h"
#include "../core/jobs.h"
#include "../platform/platform.h"

#include <pthread.h>

#define AWAKE_TICK_MS 60000

static pthread_t g_thread;
static int g_started;

static void *awake_thread(void *arg)
{
    (void)arg;
    for (;;) {
        ps5t_config c;
        config_get(&c);
        if (awake_wanted(c.keep_awake, jobs_active(NULL) != 0))
            plat_power_tick();
        sleep_ms(AWAKE_TICK_MS);
    }
    return NULL;
}

int awake_start(void)
{
    if (g_started)
        return 0;
    if (thread_spawn(&g_thread, PS5T_STACK_SMALL, awake_thread, NULL) != 0)
        return -1;
    g_started = 1;
    return 0;
}
