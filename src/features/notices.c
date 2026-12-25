#include "notices.h"
#include "../core/i18n.h"
#include "../core/jobs.h"
#include "../core/log.h"
#include "../platform/platform.h"

#include <stdlib.h>
#include <string.h>

#define FOLLOW_MAX 8
#define FIRST_MS 4000
#define FILES_MS 10000
#define APART_MS 20000
#define LAST_PCT 95
#define STEP_PCT 25
#define PLAY_POLL_MS 3000

typedef struct {
    int id;
    int step;
    int shown;
    int64_t from_bytes;
    int64_t from_ms;
    int64_t said_ms;
    int64_t top_bytes;
    int64_t top_ms;
    int copied;
} follow;

static const struct {
    const char *type;
    const char *done_key;
    int wait_ms;
    int always;
} g_types[] = {
    {"games.install", "transfer.installed", FIRST_MS, 1},
    {"games.store", "moves.copied", FIRST_MS, 1},
    {"games.fetch", "notify.back_on_console", FIRST_MS, 1},
    {"fs.copy", "notify.files_done", FILES_MS, 0},
    {"fs.move", "notify.files_done", FILES_MS, 0},
    {"fs.extract", "notify.files_done", FILES_MS, 0},
    {"fs.compress", "notify.files_done", FILES_MS, 0},
};

static follow g_follow[FOLLOW_MAX];
static int g_playing = -1;
static int g_play_seen = -1;
static int64_t g_play_from;
static int64_t g_play_next;

static void size_text(int64_t n, char *out, size_t cap)
{
    static const char *const keys[] = {"common.bytes", "common.kb", "common.mb", "common.gb"};
    double v = (double)n;
    int i = 0;
    for (; v >= 1024 && i < 3; i++)
        v /= 1024;
    char num[32];
    snprintf(num, sizeof(num), i ? "%.1f" : "%.0f", v);
    i18n_arg a[] = {{"n", num}};
    i18n_format(keys[i], a, 1, out, cap);
}

static void append(char *out, size_t cap, const char *text)
{
    size_t used = strlen(out);
    snprintf(out + used, cap - used, "%s%s", used ? " \xc2\xb7 " : "", text);
}

static void append_format(char *out, size_t cap, const char *key, const i18n_arg *args, int n)
{
    char text[128];
    i18n_format(key, args, n, text, sizeof(text));
    append(out, cap, text);
}

static void time_text(int64_t s, char *out, size_t cap)
{
    char num[32];
    const char *key = "transfer.left_s";
    if (s < 90) {
        snprintf(num, sizeof(num), "%lld", (long long)(s < 1 ? 1 : s));
    } else if (s < 5400) {
        key = "transfer.left_min";
        snprintf(num, sizeof(num), "%lld", (long long)((s + 30) / 60));
    } else {
        key = "transfer.left_h";
        snprintf(num, sizeof(num), "%.1f", (double)s / 3600);
    }
    i18n_arg a[] = {{"n", num}};
    i18n_format(key, a, 1, out, cap);
}

static void send_two(const char *head, const char *facts)
{
    char msg[640];
    snprintf(msg, sizeof(msg), "%s%s%s", head, facts[0] ? "\n" : "", facts);
    note_send(NOTE_TRANSFERS, msg);
}

static void say_progress(const job_view *j)
{
    char head[256], facts[256], done[48], total[48], rate[48];
    i18n_arg name[] = {{"detail", j->detail}};
    i18n_format(j->msg_key, name, 1, head, sizeof(head));
    snprintf(facts, sizeof(facts), "%d%%", j->pct > 99 ? 99 : j->pct);
    if (j->total > 0) {
        size_text(j->done, done, sizeof(done));
        size_text(j->total, total, sizeof(total));
        i18n_arg of[] = {{"done", done}, {"total", total}};
        append_format(facts, sizeof(facts), "files.progress_of", of, 2);
    }
    if (j->total > j->done && j->rate > 0) {
        size_text(j->rate, rate, sizeof(rate));
        i18n_arg sp[] = {{"speed", rate}};
        append_format(facts, sizeof(facts), "files.speed", sp, 1);
        time_text((j->total - j->done) / j->rate, done, sizeof(done));
        append(facts, sizeof(facts), done);
    }
    send_two(head, facts);
}

static void say_end(const job_view *j, const follow *f, const char *done_key)
{
    char head[384], facts[256] = "", text[256];
    if (j->state == JS_DONE) {
        i18n_arg a[] = {{"name", j->detail}};
        i18n_format(done_key, a, 1, head, sizeof(head));
        int64_t ms = f->top_ms - f->from_ms, moved = f->top_bytes - f->from_bytes;
        if (j->total > 0) {
            size_text(j->total, text, sizeof(text));
            append(facts, sizeof(facts), text);
        }
        if (j->total > 0 && moved > 0 && ms >= 1000) {
            size_text(moved * 1000 / ms, text, sizeof(text));
            i18n_arg sp[] = {{"speed", text}};
            append_format(facts, sizeof(facts), "notify.average", sp, 1);
        }
    } else {
        i18n_text(j->err_key, text, sizeof(text));
        i18n_arg a[] = {{"name", j->detail}, {"error", text}};
        i18n_format("notify.transfer_failed", a, 2, head, sizeof(head));
    }
    send_two(head, facts);
}

static follow *find(int id, int make)
{
    follow *spare = NULL;
    for (int i = 0; i < FOLLOW_MAX; i++) {
        if (g_follow[i].id == id)
            return &g_follow[i];
        if (!g_follow[i].id && !spare)
            spare = &g_follow[i];
    }
    if (!make || !spare)
        return NULL;
    memset(spare, 0, sizeof(*spare));
    spare->id = id;
    return spare;
}

static void look(const job_view *j)
{
    size_t t = 0;
    while (t < sizeof(g_types) / sizeof(g_types[0]) && strcmp(g_types[t].type, j->type) != 0)
        t++;
    if (t == sizeof(g_types) / sizeof(g_types[0]))
        return;
    int64_t now = now_mono_ms();
    if (j->state == JS_RUNNING) {
        follow *f = find(j->id, 1);
        if (!f)
            return;
        if (!f->from_ms) {
            f->from_ms = now;
            f->from_bytes = j->done;
        }
        f->copied |= j->done < f->top_bytes;
        if (!f->copied && j->done > f->top_bytes) {
            f->top_bytes = j->done;
            f->top_ms = now;
        }
        int step = j->pct / STEP_PCT, first = !f->shown;
        if (now - f->from_ms < g_types[t].wait_ms || j->pct <= 0 || j->pct > LAST_PCT || (j->total > 0 && j->rate <= 0))
            return;
        if (!first && (step <= f->step || now - f->said_ms < APART_MS))
            return;
        f->step = step;
        f->shown = 1;
        f->said_ms = now;
        say_progress(j);
        return;
    }
    follow *f = find(j->id, 0);
    if (!f || j->state == JS_QUEUED)
        return;
    if (j->state != JS_CANCELLED && (g_types[t].always || f->shown))
        say_end(j, f, g_types[t].done_key);
    f->id = 0;
}

static void play_tick(void)
{
    int64_t now = now_mono_ms();
    if (now < g_play_next)
        return;
    g_play_next = now + PLAY_POLL_MS;
    int on = plat_rp_connected();
    int steady = on == g_play_seen;
    g_play_seen = on;
    if (!steady || on < 0 || on == g_playing)
        return;
    int was = g_playing;
    g_playing = on;
    if (on) {
        g_play_from = now;
        log_msg("remote play: connected");
    } else if (was == 1) {
        char num[32];
        int64_t min = (now - g_play_from + 30000) / 60000;
        snprintf(num, sizeof(num), "%lld", (long long)min);
        i18n_arg a[] = {{"n", num}};
        log_msg("remote play: ended after %s min", num);
        i18n_notify(NOTE_REMOTE_PLAY, min ? "notify.play_ended_min" : "notify.play_ended", a, 1);
    }
}

void notices_tick(void)
{
    static job_view v[JOB_SLOTS];
    int n = jobs_view(v, JOB_SLOTS);
    for (int i = 0; i < n; i++)
        look(&v[i]);
    for (int k = 0; k < FOLLOW_MAX; k++) {
        int alive = 0;
        for (int i = 0; i < n; i++)
            alive |= v[i].id == g_follow[k].id;
        if (!alive)
            g_follow[k].id = 0;
    }
    play_tick();
}
