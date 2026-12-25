#include "awake.h"
#include "remote.h"
#include "../core/config.h"
#include "../core/jobs.h"
#include "../core/log.h"
#include "../core/util.h"
#include "../platform/platform.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define AWAKE_TICK_MS 60000
#define AWAKE_POLL_MS 2000
#define AWAKE_RESUME_MS 120000
#define AWAKE_SAME_S 15

static pthread_t g_thread;
static int g_started;

static int route_ready(void)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return 0;
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(443);
    a.sin_addr.s_addr = htonl(0x01010101);
    int ok = connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0;
    close(fd);
    return ok;
}

static void *awake_thread(void *arg)
{
    (void)arg;
    int64_t mono = now_mono_ms(), wall = plat_wall_clock(), tick = 0, resume_until = 0, slept = 0, told = 0;
    for (;;) {
        int64_t m = now_mono_ms(), w = plat_wall_clock();
        if (awake_woke(w - wall, m - mono) && w - wall > slept)
            slept = w - wall;
        if (slept) {
            if (!told || w - told > AWAKE_SAME_S)
                log_msg("system: woke from rest mode after %lld s", (long long)slept);
            told = w;
            slept = 0;
            resume_until = m + AWAKE_RESUME_MS;
            tick = 0;
        }
        mono = m;
        wall = w;
        if (resume_until && route_ready() && remote_woke()) {
            resume_until = 0;
        } else if (resume_until && m > resume_until) {
            resume_until = 0;
        }
        if (m >= tick) {
            ps5t_config c;
            config_get(&c);
            if (awake_wanted(c.keep_awake, jobs_active(NULL) != 0))
                plat_power_tick();
            tick = m + AWAKE_TICK_MS;
        }
        int64_t from = now_mono_ms(), at = plat_wall_clock();
        sleep_ms(AWAKE_POLL_MS);
        int64_t ran = now_mono_ms() - from, gap = plat_wall_clock() - at;
        if (awake_frozen(gap, ran))
            slept = gap * 1000 > ran ? gap : ran / 1000;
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
