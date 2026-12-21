#include "live.h"
#include "backup.h"
#include "files.h"
#include "github.h"
#include "ingame.h"
#include "payloads.h"
#include "remote.h"
#include "../core/auth.h"
#include "../core/changes.h"
#include "../platform/platform.h"
#include "../toolbox/toolbox.h"

#include <pthread.h>
#include <string.h>

#define LIVE_TICK_MS 2000
#define LIVE_GAP_MS 300

typedef void (*live_probe)(sbuf *b);

static void probe_running(sbuf *b)
{
    char ids[PLAT_MAX_TITLES][16];
    int n = plat_running_titles(ids, PLAT_MAX_TITLES);
    for (int i = 0; i < n; i++) {
        sb_puts(b, ids[i]);
        sb_putc(b, ',');
    }
}

static void probe_payloads(sbuf *b)
{
    payloads_json(b);
    payloads_processes_json(b);
}

static void probe_places(sbuf *b)
{
    files_places_json(b, 0);
}

static void probe_auth(sbuf *b)
{
    char user[64];
    auth_username(user, sizeof(user));
    sb_puts(b, user);
}

static const struct {
    ch_topic topic;
    live_probe fn;
} g_probes[] = {
    {CH_SAVES, probe_running},
    {CH_TOOLBOX, toolbox_status_json},
    {CH_REMOTE, remote_state_json},
    {CH_PLACES, probe_places},
    {CH_PAYLOADS, probe_payloads},
    {CH_GITHUB, github_status_json},
    {CH_AUTH, probe_auth},
    {CH_CLOUD, cloud_status_json},
    {CH_INGAME, ingame_json},
};

#define NPROBES (sizeof(g_probes) / sizeof(g_probes[0]))

static pthread_t g_thread;
static int g_started;
static uint64_t g_hash[NPROBES];
static int g_known;

static uint64_t fnv(const sbuf *b)
{
    uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; i < b->len; i++) {
        h ^= (unsigned char)b->p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static void sample(void)
{
    for (size_t i = 0; i < NPROBES; i++) {
        sbuf b;
        sb_init(&b);
        g_probes[i].fn(&b);
        uint64_t h = b.oom ? g_hash[i] : fnv(&b);
        sb_free(&b);
        if (g_known && h != g_hash[i])
            changes_bump_quiet(g_probes[i].topic);
        g_hash[i] = h;
    }
    g_known = 1;
}

static void *live_thread(void *arg)
{
    (void)arg;
    int64_t last = 0;
    while (changes_sample_wait(LIVE_TICK_MS)) {
        if (!changes_watched()) {
            g_known = 0;
            continue;
        }
        int64_t gap = now_mono_ms() - last;
        if (gap < LIVE_GAP_MS)
            sleep_ms((unsigned)(LIVE_GAP_MS - gap));
        sample();
        last = now_mono_ms();
    }
    return NULL;
}

int live_start(void)
{
    if (g_started)
        return 0;
    if (thread_spawn(&g_thread, PS5T_STACK_SMALL, live_thread, NULL) != 0)
        return -1;
    g_started = 1;
    return 0;
}

void live_stop(void)
{
    changes_stop();
    if (g_started)
        pthread_join(g_thread, NULL);
    g_started = 0;
}
