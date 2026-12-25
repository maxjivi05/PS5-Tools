#include "changes.h"
#include "auth.h"

#include <poll.h>
#include <string.h>

static const char *const g_names[CH_COUNT] = {"jobs", "config", "cloud", "saves", "games", "payloads",
                                              "fs", "places", "toolbox", "remote", "github", "auth", "ingame"};

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static pthread_cond_t g_cond;
static uint64_t g_seq = 1;
static uint64_t g_topic[CH_COUNT];
static char g_boot[17];
static int g_waiters;
static int g_stopping;
static int g_sample_req;
static int64_t g_watched_until;

#define WATCH_KEEP_MS 60000
#define WAIT_SLICE_MS 1000

static void init_once(void)
{
    cond_init_mono(&g_cond);
    uint8_t raw[8];
    auth_random(raw, sizeof(raw));
    hex_encode(g_boot, raw, sizeof(raw));
}

static void bump(ch_topic t, int sample)
{
    if ((unsigned)t >= CH_COUNT)
        return;
    pthread_once(&g_once, init_once);
    pthread_mutex_lock(&g_lock);
    g_topic[t] = ++g_seq;
    if (sample)
        g_sample_req = 1;
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
}

void changes_bump(ch_topic t)
{
    bump(t, 1);
}

void changes_bump_quiet(ch_topic t)
{
    bump(t, 0);
}

static int prefixed(const char *s, const char *p)
{
    return strncmp(s, p, strlen(p)) == 0;
}

void changes_job_done(const char *type)
{
    if (!type)
        return;
    if (strcmp(type, "backup") == 0 || strcmp(type, "restore") == 0) {
        changes_bump(CH_CLOUD);
        changes_bump(CH_SAVES);
    } else if (prefixed(type, "cloud.") && strcmp(type, "cloud.list") != 0 && strcmp(type, "cloud.test") != 0) {
        changes_bump(CH_CLOUD);
    } else if (strcmp(type, "games.uninstall") == 0 || strcmp(type, "games.install") == 0 || strcmp(type, "games.store") == 0 || strcmp(type, "games.fetch") == 0) {
        changes_bump(CH_GAMES);
        changes_bump(CH_SAVES);
    } else if ((prefixed(type, "payloads.") && strcmp(type, "payloads.versions") != 0) || prefixed(type, "autoload.") || prefixed(type, "framegen.") ||
               prefixed(type, "lossless.") ||
               prefixed(type, "tile.") || strcmp(type, "boot.autoload") == 0) {
        changes_bump(CH_PAYLOADS);
    } else if (prefixed(type, "fs.")) {
        changes_bump(CH_FS);
    } else if (prefixed(type, "github.")) {
        changes_bump(CH_GITHUB);
    }
}

uint64_t changes_seq(void)
{
    pthread_mutex_lock(&g_lock);
    uint64_t s = g_seq;
    pthread_mutex_unlock(&g_lock);
    return s;
}

const char *changes_boot(void)
{
    pthread_once(&g_once, init_once);
    return g_boot;
}

int changes_enter(void)
{
    pthread_once(&g_once, init_once);
    pthread_mutex_lock(&g_lock);
    g_watched_until = now_mono_ms() + WATCH_KEEP_MS;
    int ok = !g_stopping && g_waiters < CHANGES_MAX_WAITERS;
    if (ok)
        g_waiters++;
    pthread_mutex_unlock(&g_lock);
    return ok;
}

void changes_leave(void)
{
    pthread_mutex_lock(&g_lock);
    if (g_waiters > 0)
        g_waiters--;
    g_watched_until = now_mono_ms() + WATCH_KEEP_MS;
    pthread_mutex_unlock(&g_lock);
}

static int peer_broken(int fd)
{
    struct pollfd p = {fd, POLLIN, 0};
    return poll(&p, 1, 0) == 1 && (p.revents & (POLLERR | POLLHUP | POLLNVAL));
}

int changes_wait(uint64_t since, int64_t ms, int fd)
{
    pthread_once(&g_once, init_once);
    int64_t end = now_mono_ms() + ms;
    int rc = 0;
    pthread_mutex_lock(&g_lock);
    while (!g_stopping && g_seq <= since) {
        int64_t left = end - now_mono_ms();
        if (left <= 0)
            break;
        cond_wait_ms(&g_cond, &g_lock, left > WAIT_SLICE_MS ? WAIT_SLICE_MS : left);
        if (g_seq > since || g_stopping)
            break;
        if (fd >= 0 && peer_broken(fd)) {
            rc = -1;
            break;
        }
    }
    if (rc == 0)
        rc = g_seq > since;
    pthread_mutex_unlock(&g_lock);
    return rc;
}

void changes_topics_json(sbuf *b, uint64_t since, int *jobs_moved)
{
    uint64_t t[CH_COUNT];
    pthread_mutex_lock(&g_lock);
    uint64_t seq = g_seq;
    memcpy(t, g_topic, sizeof(t));
    pthread_mutex_unlock(&g_lock);
    sb_puts(b, "{\"boot\":");
    sb_json_str(b, changes_boot());
    sb_printf(b, ",\"seq\":%llu,\"topics\":{", (unsigned long long)seq);
    for (int i = 0; i < CH_COUNT; i++)
        sb_printf(b, "%s\"%s\":%llu", i ? "," : "", g_names[i], (unsigned long long)t[i]);
    sb_putc(b, '}');
    if (jobs_moved)
        *jobs_moved = t[CH_JOBS] > since || since == 0;
}

int changes_watched(void)
{
    pthread_mutex_lock(&g_lock);
    int w = g_waiters > 0 || now_mono_ms() < g_watched_until;
    pthread_mutex_unlock(&g_lock);
    return w;
}

int changes_sample_wait(int64_t ms)
{
    pthread_once(&g_once, init_once);
    int64_t end = now_mono_ms() + ms;
    pthread_mutex_lock(&g_lock);
    while (!g_stopping && !g_sample_req) {
        int64_t left = end - now_mono_ms();
        if (left <= 0)
            break;
        cond_wait_ms(&g_cond, &g_lock, left);
    }
    g_sample_req = 0;
    int run = !g_stopping;
    pthread_mutex_unlock(&g_lock);
    return run;
}

void changes_stop(void)
{
    pthread_once(&g_once, init_once);
    pthread_mutex_lock(&g_lock);
    g_stopping = 1;
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
}
