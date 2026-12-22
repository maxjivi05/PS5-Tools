#include "guard.h"
#include "bootlist.h"
#include "bootlog.h"
#include "payloads.h"
#include "pldmgr.h"
#include "../core/changes.h"
#include "../core/config.h"
#include "../core/i18n.h"
#include "../core/jobs.h"
#include "../core/json.h"
#include "../core/log.h"
#include "../core/sha256.h"
#include "../platform/platform.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define SETTLE_S 300
#define EXTERNAL_UPTIME_S 900
#define READY_POLLS 200
#define READY_POLL_MS 50
#define SHORT_BOOT_S 900
#define LOADS_MAX 4
#define KNOWN_MAX 48
#define REMOVED_MAX 8
#define PLDMGR_TRIES 30
#define PLDMGR_RETRY_S 10
#define VSHLOG "/system_data/priv/vshlog/vshlog.0.txt"
#define VSHLOG_MAX (8u << 20)

typedef struct {
    payload_ident who;
    char via[12];
    int64_t at;
    int64_t boot;
    int64_t mono;
    int awake;
} guard_load;

typedef struct {
    char dir[PS5T_PATH_MAX];
    char line[PS5T_PATH_MAX];
    char *before;
    char after[65];
    int ours;
} guard_removed;

typedef enum { PM_NONE, PM_WANTED, PM_REMOVED } pm_state;

typedef struct {
    char kind[12];
    guard_load load;
    int done;
    int nremoved;
    guard_removed removed[REMOVED_MAX];
    int config;
    int nitems;
    autoload_item items[AUTOLOAD_MAX];
    pm_state pm;
} guard_notice;

typedef struct {
    int n;
    char sha[KNOWN_MAX][65];
} sha_list;

typedef struct {
    char file[64];
    char sha[65];
} pm_file;

static struct {
    int64_t seen;
    int nloads;
    guard_load loads[LOADS_MAX];
    sha_list good;
    sha_list bad;
    sha_list kept;
    int npm;
    pm_file pm[LOADS_MAX];
    guard_notice notice;
} g;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond = PTHREAD_COND_INITIALIZER;
static pthread_t g_thread;
static int g_running;
static int g_ready;
static int g_pm_tries;

static void lock_ready(void)
{
    pthread_mutex_lock(&g_lock);
    for (int i = 0; !g_ready && i < READY_POLLS; i++) {
        pthread_mutex_unlock(&g_lock);
        sleep_ms(READY_POLL_MS);
        pthread_mutex_lock(&g_lock);
    }
}

static int settle_seconds(void)
{
    const char *e = getenv("PS5T_GUARD_SETTLE");
    int n = e ? atoi(e) : 0;
    return n > 0 ? n : SETTLE_S;
}

static int known(const sha_list *l, const char *sha)
{
    for (int i = 0; sha[0] && i < l->n; i++)
        if (strcmp(l->sha[i], sha) == 0)
            return 1;
    return 0;
}

static void forget(sha_list *l, const char *sha)
{
    for (int i = 0; i < l->n; i++)
        if (strcmp(l->sha[i], sha) == 0) {
            memmove(l->sha[i], l->sha[i + 1], (size_t)(l->n - i - 1) * sizeof(l->sha[0]));
            l->n--;
            i--;
        }
}

static void remember(sha_list *l, const char *sha)
{
    if (strlen(sha) != 64)
        return;
    forget(l, sha);
    if (l->n == KNOWN_MAX) {
        memmove(l->sha[0], l->sha[1], (KNOWN_MAX - 1) * sizeof(l->sha[0]));
        l->n--;
    }
    str_copy(l->sha[l->n++], sizeof(l->sha[0]), sha);
}

static void notice_clear_locked(void)
{
    for (int i = 0; i < g.notice.nremoved; i++)
        free(g.notice.removed[i].before);
    memset(&g.notice, 0, sizeof(g.notice));
}

static void state_path(char *out, size_t cap)
{
    config_path(out, cap, "kernel-guard.json");
}

static void put_str(sbuf *b, const char *key, const char *v)
{
    sb_printf(b, "\"%s\":", key);
    sb_json_str(b, v);
}

static void put_load(sbuf *b, const guard_load *l)
{
    sb_putc(b, '{');
    put_str(b, "id", l->who.id);
    sb_putc(b, ',');
    put_str(b, "name", l->who.name);
    sb_putc(b, ',');
    put_str(b, "version", l->who.version);
    sb_putc(b, ',');
    put_str(b, "sha", l->who.sha);
    sb_putc(b, ',');
    put_str(b, "via", l->via);
    sb_printf(b, ",\"at\":%lld,\"boot\":%lld,\"mono\":%lld,\"awake\":%d}", (long long)l->at, (long long)l->boot, (long long)l->mono, l->awake);
}

static void put_list(sbuf *b, const char *key, const sha_list *l)
{
    sb_printf(b, ",\"%s\":[", key);
    for (int i = 0; i < l->n; i++) {
        if (i)
            sb_putc(b, ',');
        sb_json_str(b, l->sha[i]);
    }
    sb_putc(b, ']');
}

static void put_notice(sbuf *b, const guard_notice *n)
{
    sb_putc(b, '{');
    put_str(b, "kind", n->kind);
    sb_puts(b, ",\"load\":");
    put_load(b, &n->load);
    sb_printf(b, ",\"done\":%s,\"config\":%s,\"pm\":%d,\"items\":[", n->done ? "true" : "false", n->config ? "true" : "false", (int)n->pm);
    for (int i = 0; i < n->nitems; i++) {
        sb_puts(b, i ? ",{" : "{");
        put_str(b, "id", n->items[i].id);
        sb_printf(b, ",\"delay_ms\":%d}", n->items[i].delay_ms);
    }
    sb_puts(b, "],\"removed\":[");
    for (int i = 0; i < n->nremoved; i++) {
        const guard_removed *r = &n->removed[i];
        sb_puts(b, i ? ",{" : "{");
        put_str(b, "dir", r->dir);
        sb_putc(b, ',');
        put_str(b, "line", r->line);
        sb_putc(b, ',');
        put_str(b, "before", r->before ? r->before : "");
        sb_putc(b, ',');
        put_str(b, "after", r->after);
        sb_printf(b, ",\"ours\":%s}", r->ours ? "true" : "false");
    }
    sb_puts(b, "]}");
}

static void save_locked(void)
{
    sbuf b;
    sb_init(&b);
    sb_printf(&b, "{\"seen\":%lld,\"loads\":[", (long long)g.seen);
    for (int i = 0; i < g.nloads; i++) {
        if (i)
            sb_putc(&b, ',');
        put_load(&b, &g.loads[i]);
    }
    sb_putc(&b, ']');
    put_list(&b, "good", &g.good);
    put_list(&b, "bad", &g.bad);
    put_list(&b, "kept", &g.kept);
    sb_puts(&b, ",\"pldmgr\":[");
    for (int i = 0; i < g.npm; i++) {
        sb_puts(&b, i ? ",{" : "{");
        put_str(&b, "file", g.pm[i].file);
        sb_putc(&b, ',');
        put_str(&b, "sha", g.pm[i].sha);
        sb_putc(&b, '}');
    }
    sb_puts(&b, "],\"notice\":");
    if (g.notice.kind[0])
        put_notice(&b, &g.notice);
    else
        sb_puts(&b, "null");
    sb_putc(&b, '}');
    char path[PS5T_PATH_MAX];
    state_path(path, sizeof(path));
    if (b.oom || fs_write_atomic(path, b.p, b.len, 0644) != 0)
        log_msg("guard: record not saved");
    sb_free(&b);
}

static void get_load(guard_load *l, const jval *o)
{
    memset(l, 0, sizeof(*l));
    str_copy(l->who.id, sizeof(l->who.id), json_str(o, "id", ""));
    str_copy_utf8(l->who.name, sizeof(l->who.name), json_str(o, "name", ""));
    str_copy_utf8(l->who.version, sizeof(l->who.version), json_str(o, "version", ""));
    str_copy(l->who.sha, sizeof(l->who.sha), json_str(o, "sha", ""));
    str_copy(l->via, sizeof(l->via), json_str(o, "via", ""));
    l->at = json_int(o, "at", 0, 0, INT64_MAX);
    l->boot = json_int(o, "boot", 0, 0, INT64_MAX);
    l->mono = json_int(o, "mono", 0, 0, INT64_MAX);
    l->awake = (int)json_int(o, "awake", 0, 0, SETTLE_S);
}

static const jval *first(const jval *o, const char *key)
{
    const jval *a = json_get(o, key);
    return a && a->t == J_ARR ? a->child : NULL;
}

static void get_list(sha_list *l, const jval *o, const char *key)
{
    for (const jval *it = first(o, key); it; it = it->next)
        if (it->t == J_STR)
            remember(l, it->s);
}

static void get_notice(guard_notice *n, const jval *o)
{
    str_copy(n->kind, sizeof(n->kind), json_str(o, "kind", ""));
    get_load(&n->load, json_get(o, "load"));
    n->done = json_bool(o, "done", 0);
    n->config = json_bool(o, "config", 0);
    n->pm = (pm_state)json_int(o, "pm", 0, PM_NONE, PM_REMOVED);
    for (const jval *it = first(o, "items"); it && n->nitems < AUTOLOAD_MAX; it = it->next) {
        autoload_item *a = &n->items[n->nitems++];
        str_copy(a->id, sizeof(a->id), json_str(it, "id", ""));
        a->delay_ms = (int)json_int(it, "delay_ms", 0, 0, 600000);
    }
    for (const jval *it = first(o, "removed"); it && n->nremoved < REMOVED_MAX; it = it->next) {
        guard_removed *r = &n->removed[n->nremoved++];
        str_copy(r->dir, sizeof(r->dir), json_str(it, "dir", ""));
        str_copy(r->line, sizeof(r->line), json_str(it, "line", ""));
        str_copy(r->after, sizeof(r->after), json_str(it, "after", ""));
        r->before = strdup(json_str(it, "before", ""));
        r->ours = json_bool(it, "ours", 0);
    }
}

static int load_state_locked(void)
{
    char path[PS5T_PATH_MAX], *text = NULL;
    size_t len = 0;
    state_path(path, sizeof(path));
    if (fs_read_all(path, &text, &len, 4u << 20) != 0)
        return 0;
    jval *o = json_parse(text, len);
    free(text);
    if (!o || o->t != J_OBJ) {
        log_msg("guard: record unreadable, starting over");
        json_free(o);
        return 0;
    }
    g.seen = json_int(o, "seen", 0, 0, INT64_MAX);
    for (const jval *it = first(o, "loads"); it && g.nloads < LOADS_MAX; it = it->next) {
        get_load(&g.loads[g.nloads], it);
        if (strlen(g.loads[g.nloads].who.sha) == 64)
            g.nloads++;
    }
    get_list(&g.good, o, "good");
    get_list(&g.bad, o, "bad");
    get_list(&g.kept, o, "kept");
    for (const jval *it = first(o, "pldmgr"); it && g.npm < LOADS_MAX; it = it->next) {
        str_copy(g.pm[g.npm].file, sizeof(g.pm[0].file), json_str(it, "file", ""));
        str_copy(g.pm[g.npm].sha, sizeof(g.pm[0].sha), json_str(it, "sha", ""));
        g.npm++;
    }
    const jval *n = json_get(o, "notice");
    if (n && n->t == J_OBJ)
        get_notice(&g.notice, n);
    json_free(o);
    return 1;
}

static char *read_vshlog(void)
{
    char path[PS5T_PATH_MAX], *text = NULL;
    size_t len = 0;
    ps5t_path(path, sizeof(path), "%s", VSHLOG);
    if (fs_read_all(path, &text, &len, VSHLOG_MAX) != 0)
        return NULL;
    for (size_t i = 0; i < len; i++)
        if (!text[i])
            text[i] = '\n';
    return text;
}

typedef enum { LOAD_SAME_BOOT, LOAD_ENDED_WELL, LOAD_CRASHED } load_verdict;

static load_verdict judge(const guard_load *l, const char *log, int64_t boot, int64_t mono)
{
    if (plat_same_boot(l->boot, boot))
        return LOAD_SAME_BOOT;
    switch (bootlog_after(log, l->at)) {
    case BOOTLOG_CLEAN:
        return LOAD_ENDED_WELL;
    case BOOTLOG_RUNNING:
        return mono >= l->mono ? LOAD_SAME_BOOT : LOAD_CRASHED;
    default:
        return LOAD_CRASHED;
    }
}

static int pm_holds(const payload_ident *w)
{
    char file[64];
    autoload_fname(w->id, file, sizeof(file));
    for (int i = 0; i < g.npm; i++)
        if (strcmp(g.pm[i].file, file) == 0)
            return strcmp(g.pm[i].sha, w->sha) == 0;
    return 0;
}

static void drop_from_config_locked(guard_notice *n)
{
    ps5t_config c;
    config_get(&c);
    autoload_item keep[AUTOLOAD_MAX];
    int k = 0;
    for (int i = 0; i < c.autoload_count; i++)
        if (strcmp(c.autoload[i].id, n->load.who.id) != 0)
            keep[k++] = c.autoload[i];
    char err[64];
    if (k == c.autoload_count || autoload_save_list(keep, k, err, sizeof(err)) != 0)
        return;
    n->config = 1;
    n->nitems = c.autoload_count;
    memcpy(n->items, c.autoload, sizeof(n->items));
}

static void strip_locked(guard_notice *n)
{
    bootlist_entry *e = calloc(BOOTLIST_MAX * 4, sizeof(*e));
    int count = e ? bootlist_entries(e, BOOTLIST_MAX * 4) : 0;
    char file[64], err[64];
    int other_version = 0;
    autoload_fname(n->load.who.id, file, sizeof(file));
    for (int i = 0; i < count; i++) {
        if (strcmp(e[i].sha, n->load.who.sha) != 0) {
            other_version |= strcmp(e[i].line, file) == 0;
            continue;
        }
        if (n->nremoved == REMOVED_MAX)
            break;
        guard_removed *r = &n->removed[n->nremoved];
        memset(r, 0, sizeof(*r));
        char path[PS5T_PATH_MAX];
        size_t len = 0;
        bootlist_path(e[i].dir, path, sizeof(path));
        r->ours = autoload_is_ours(path);
        if (bootlist_read(e[i].dir, &r->before, &len) != 0)
            continue;
        if (bootlist_drop(e[i].dir, e[i].line, err, sizeof(err)) != 0 || sha256_file_hex(path, r->after) != 0) {
            log_msg("guard: %s could not be taken off %s", e[i].line, path);
            free(r->before);
            r->before = NULL;
            continue;
        }
        str_copy(r->dir, sizeof(r->dir), e[i].dir);
        str_copy(r->line, sizeof(r->line), e[i].line);
        n->nremoved++;
        log_msg("guard: %s taken off %s", e[i].line, path);
    }
    free(e);
    if (!other_version)
        drop_from_config_locked(n);
    if (pm_holds(&n->load.who))
        n->pm = PM_WANTED;
}

static void crash_locked(const guard_load *l)
{
    log_msg("guard: the last boot ended without a shutdown after %s %s (%.12s) was loaded", l->who.id, l->who.version, l->who.sha);
    forget(&g.good, l->who.sha);
    remember(&g.bad, l->who.sha);
    notice_clear_locked();
    str_copy(g.notice.kind, sizeof(g.notice.kind), "crash");
    g.notice.load = *l;
    g.nloads = 0;
    save_locked();
    strip_locked(&g.notice);
    g.notice.done = 1;
    save_locked();
    i18n_arg args[] = {{"name", l->who.name}};
    if (g.notice.nremoved || g.notice.config || g.notice.pm)
        i18n_notify("notify.guard_removed", args, 1);
}

static void suspect_locked(const char *log, int64_t boot)
{
    int runs = g.seen ? bootlog_short_boots(log, boot, g.seen, SHORT_BOOT_S) : 0;
    if (!runs || g.notice.kind[0])
        return;
    bootlist_entry *e = calloc(BOOTLIST_MAX * 4, sizeof(*e));
    int n = e ? bootlist_entries(e, BOOTLIST_MAX * 4) : 0;
    for (int i = 0; i < n; i++) {
        if (!e[i].sha[0] || known(&g.kept, e[i].sha) || runs < (known(&g.good, e[i].sha) ? 2 : 1))
            continue;
        str_copy(g.notice.kind, sizeof(g.notice.kind), "suspect");
        g.notice.done = 1;
        payloads_ident(e[i].line, e[i].sha, &g.notice.load.who);
        log_msg("guard: %d short boots before PS5-Tools started, %s is on the boot list", runs, e[i].line);
        break;
    }
    free(e);
}

static void add_load_locked(const payload_ident *who, const char *via, int64_t boot)
{
    for (int i = 0; i < g.nloads; i++)
        if (strcmp(g.loads[i].who.sha, who->sha) == 0) {
            memmove(&g.loads[i], &g.loads[i + 1], (size_t)(g.nloads - i - 1) * sizeof(g.loads[0]));
            g.nloads--;
            i--;
        }
    if (g.nloads == LOADS_MAX) {
        memmove(&g.loads[0], &g.loads[1], (LOADS_MAX - 1) * sizeof(g.loads[0]));
        g.nloads--;
    }
    guard_load *l = &g.loads[g.nloads++];
    memset(l, 0, sizeof(*l));
    l->who = *who;
    str_copy(l->via, sizeof(l->via), via);
    l->at = now_unix();
    l->boot = boot;
    l->mono = now_mono_ms();
}

static void adopt_external_locked(int64_t boot)
{
    if (g.nloads || now_unix() - boot > EXTERNAL_UPTIME_S || plat_kstuff_loaded() != 1 || payloads_kernel_sent("kstuff"))
        return;
    bootlist_entry *e = calloc(BOOTLIST_MAX * 4, sizeof(*e));
    int n = e ? bootlist_entries(e, BOOTLIST_MAX * 4) : 0;
    for (int i = 0; i < n && !g.nloads; i++) {
        payload_ident who;
        if (!e[i].sha[0])
            continue;
        payloads_ident(e[i].line, e[i].sha, &who);
        if (strcmp(who.family, "kstuff") == 0)
            add_load_locked(&who, "autoloader", boot);
    }
    free(e);
}

static int pm_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    (void)j;
    (void)arg;
    (void)res;
    char version[32], file[64], id[32];
    pthread_mutex_lock(&g_lock);
    str_copy(id, sizeof(id), g.notice.load.who.id);
    int wanted = g.notice.pm == PM_WANTED;
    pthread_mutex_unlock(&g_lock);
    int removed = 0;
    if (!wanted || !pldmgr_present(version, sizeof(version)))
        return 0;
    autoload_fname(id, file, sizeof(file));
    if (pldmgr_autoload_drop(file, &removed, err, cap) != 0)
        return -1;
    pthread_mutex_lock(&g_lock);
    if (g.notice.pm == PM_WANTED && strcmp(id, g.notice.load.who.id) == 0) {
        g.notice.pm = removed ? PM_REMOVED : PM_NONE;
        save_locked();
    }
    pthread_mutex_unlock(&g_lock);
    return 0;
}

static int tick_locked(void)
{
    int64_t boot = plat_boot_time();
    int changed = 0, settled = 0;
    for (int i = 0; i < g.nloads; i++) {
        guard_load *l = &g.loads[i];
        if (boot > 0 && !plat_same_boot(l->boot, boot)) {
            l->boot = boot;
            l->at = now_unix();
            changed = 1;
        }
        if (++l->awake < settle_seconds())
            continue;
        log_msg("guard: %s %s stayed up", l->who.id, l->who.version);
        forget(&g.bad, l->who.sha);
        remember(&g.good, l->who.sha);
        memmove(l, l + 1, (size_t)(g.nloads - i - 1) * sizeof(*l));
        g.nloads--;
        i--;
        changed = settled = 1;
    }
    if (boot > 0 && !plat_same_boot(g.seen, boot)) {
        g.seen = boot;
        changed = 1;
    }
    if (changed)
        save_locked();
    if (settled)
        changes_bump(CH_PAYLOADS);
    return settled;
}

static void *guard_thread(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&g_lock);
    for (int n = 0; g_running; n++) {
        cond_wait_ms(&g_cond, &g_lock, 1000);
        if (!g_running)
            break;
        if (tick_locked()) {
            pthread_mutex_unlock(&g_lock);
            autoload_refresh_submit();
            pthread_mutex_lock(&g_lock);
        }
        if (g.notice.pm == PM_WANTED && n % PLDMGR_RETRY_S == 0 && g_pm_tries < PLDMGR_TRIES) {
            g_pm_tries++;
            pthread_mutex_unlock(&g_lock);
            jobs_submit("payloads.guard", LANE_LOCAL, pm_job, NULL, NULL);
            pthread_mutex_lock(&g_lock);
        }
    }
    pthread_mutex_unlock(&g_lock);
    return NULL;
}

void guard_start(int loads_boot_list)
{
    pthread_mutex_lock(&g_lock);
    int had = load_state_locked();
    int64_t boot = plat_boot_time(), mono = now_mono_ms();
    if (boot > 0) {
        char *log = read_vshlog();
        guard_load crashed;
        int crash = 0;
        for (int i = 0; i < g.nloads; i++) {
            load_verdict v = judge(&g.loads[i], log, boot, mono);
            if (v == LOAD_SAME_BOOT) {
                g.loads[i].boot = boot;
                continue;
            }
            if (v == LOAD_CRASHED) {
                crashed = g.loads[i];
                crash = 1;
            }
            memmove(&g.loads[i], &g.loads[i + 1], (size_t)(g.nloads - i - 1) * sizeof(g.loads[0]));
            g.nloads--;
            i--;
        }
        if (crash) {
            crash_locked(&crashed);
        } else if (g.notice.kind[0] && !g.notice.done) {
            strip_locked(&g.notice);
            g.notice.done = 1;
        } else if (had && !plat_same_boot(g.seen, boot)) {
            suspect_locked(log, boot);
        }
        free(log);
        if (!loads_boot_list)
            adopt_external_locked(boot);
        g.seen = boot;
        save_locked();
    }
    cond_init_mono(&g_cond);
    g_running = 1;
    g_ready = 1;
    if (thread_spawn(&g_thread, PS5T_STACK_SMALL, guard_thread, NULL) != 0)
        g_running = 0;
    pthread_mutex_unlock(&g_lock);
}

void guard_stop(int console_stays_up)
{
    pthread_mutex_lock(&g_lock);
    int was = g_running;
    g_running = 0;
    if (!console_stays_up && g.nloads) {
        g.nloads = 0;
        save_locked();
    } else if (g.nloads) {
        save_locked();
    }
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
    if (was)
        pthread_join(g_thread, NULL);
}

void guard_loading(const char *path, const char *via)
{
    char sha[65];
    int64_t boot = plat_boot_time();
    payload_ident who;
    if (boot <= 0 || sha256_file_hex(path, sha) != 0)
        return;
    payloads_ident(path, sha, &who);
    lock_ready();
    add_load_locked(&who, via, boot);
    save_locked();
    pthread_mutex_unlock(&g_lock);
}

void guard_load_failed(const char *path)
{
    char sha[65];
    if (sha256_file_hex(path, sha) != 0)
        return;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g.nloads; i++)
        if (strcmp(g.loads[i].who.sha, sha) == 0) {
            memmove(&g.loads[i], &g.loads[i + 1], (size_t)(g.nloads - i - 1) * sizeof(g.loads[0]));
            g.nloads--;
            save_locked();
            break;
        }
    pthread_mutex_unlock(&g_lock);
}

int guard_proven(const char *sha)
{
    lock_ready();
    int r = known(&g.good, sha);
    pthread_mutex_unlock(&g_lock);
    return r;
}

int guard_crashed(const char *sha)
{
    lock_ready();
    int r = known(&g.bad, sha);
    pthread_mutex_unlock(&g_lock);
    return r;
}

int guard_boot_check(const char *path, char *err, size_t cap)
{
    char sha[65];
    if (sha256_file_hex(path, sha) != 0) {
        str_copy(err, cap, "error.io");
        return -1;
    }
    if (guard_crashed(sha)) {
        str_copy(err, cap, "error.kernel_crashed");
        return -1;
    }
    if (guard_proven(sha) || bootlist_has_sha(sha))
        return 0;
    str_copy(err, cap, "error.kernel_unproven");
    return -1;
}

void guard_pldmgr_note(const char *file, const char *path)
{
    char sha[65];
    if (sha256_file_hex(path, sha) != 0)
        return;
    pthread_mutex_lock(&g_lock);
    int at = 0;
    while (at < g.npm && strcmp(g.pm[at].file, file) != 0)
        at++;
    if (at == LOADS_MAX) {
        memmove(&g.pm[0], &g.pm[1], (LOADS_MAX - 1) * sizeof(g.pm[0]));
        at--;
    }
    if (at >= g.npm)
        g.npm = at + 1;
    str_copy(g.pm[at].file, sizeof(g.pm[at].file), file);
    str_copy(g.pm[at].sha, sizeof(g.pm[at].sha), sha);
    save_locked();
    pthread_mutex_unlock(&g_lock);
}

void guard_json(sbuf *b)
{
    lock_ready();
    const guard_notice *n = &g.notice;
    sb_puts(b, "{\"notice\":");
    if (n->kind[0]) {
        sb_putc(b, '{');
        put_str(b, "kind", n->kind);
        sb_putc(b, ',');
        put_str(b, "id", n->load.who.id);
        sb_putc(b, ',');
        put_str(b, "name", n->load.who.name);
        sb_putc(b, ',');
        put_str(b, "version", n->load.who.version);
        sb_printf(b, ",\"at\":%lld,\"removed\":%s}", (long long)n->load.at,
                  n->nremoved || n->config || n->pm != PM_NONE ? "true" : "false");
    } else {
        sb_puts(b, "null");
    }
    sb_puts(b, ",\"watching\":[");
    for (int i = 0; i < g.nloads; i++) {
        if (i)
            sb_putc(b, ',');
        sb_json_str(b, g.loads[i].who.id);
    }
    sb_puts(b, "]}");
    pthread_mutex_unlock(&g_lock);
}

static int restore_list(const guard_removed *r, char *err, size_t cap)
{
    char path[PS5T_PATH_MAX], src[PS5T_PATH_MAX], sha[65] = "";
    bootlist_path(r->dir, path, sizeof(path));
    if (sha256_file_hex(path, sha) == 0 && strcmp(sha, r->after) == 0 && r->before) {
        if (bootlist_write(r->dir, r->before, strlen(r->before), r->ours) == 0)
            return 0;
        str_copy(err, cap, "error.io");
        return -1;
    }
    if (r->line[0] == '/')
        ps5t_path(src, sizeof(src), "%s", r->line);
    else
        ps5t_path(src, sizeof(src), "%s/%s", r->dir, r->line);
    return autoload_put_front(r->dir, src, r->line, err, cap);
}

static int restore_config(const guard_notice *n, char *err, size_t cap)
{
    ps5t_config c;
    config_get(&c);
    int k = 0, same = 1;
    autoload_item item = {.id = "", .delay_ms = 0};
    for (int i = 0; i < n->nitems; i++) {
        if (strcmp(n->items[i].id, n->load.who.id) == 0) {
            item = n->items[i];
            continue;
        }
        same &= k < c.autoload_count && strcmp(c.autoload[k].id, n->items[i].id) == 0 && c.autoload[k].delay_ms == n->items[i].delay_ms;
        k++;
    }
    if (same && k == c.autoload_count)
        return autoload_save_list(n->items, n->nitems, err, cap);
    for (int i = 0; i < c.autoload_count; i++)
        if (strcmp(c.autoload[i].id, item.id) == 0)
            return 0;
    if (c.autoload_count == AUTOLOAD_MAX) {
        str_copy(err, cap, "error.bad_request");
        return -1;
    }
    memmove(&c.autoload[1], &c.autoload[0], (size_t)c.autoload_count * sizeof(c.autoload[0]));
    c.autoload[0] = item;
    return autoload_save_list(c.autoload, c.autoload_count + 1, err, cap);
}

static int restore_pldmgr(const guard_notice *n, char *err, size_t cap)
{
    char src[PS5T_PATH_MAX], file[64], slot[160], version[32];
    int added = 0;
    if (n->pm != PM_REMOVED)
        return 0;
    if (!pldmgr_present(version, sizeof(version)) || payloads_file(n->load.who.id, src, sizeof(src)) != 0) {
        str_copy(err, cap, "error.pldmgr");
        return -1;
    }
    autoload_fname(n->load.who.id, file, sizeof(file));
    if (pldmgr_install(src, file, slot, sizeof(slot), err, cap) != 0 || pldmgr_autoload_put(slot, 1, &added, err, cap) != 0)
        return -1;
    return 0;
}

static int action_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    (void)res;
    const char *action = arg;
    job_progress(j, 30, "job.writing_autoload", NULL);
    lock_ready();
    guard_notice *n = &g.notice;
    int rc = 0;
    if (!n->kind[0]) {
        pthread_mutex_unlock(&g_lock);
        return 0;
    }
    if (strcmp(action, "restore") == 0) {
        for (int i = 0; i < n->nremoved && rc == 0; i++)
            rc = restore_list(&n->removed[i], err, cap);
        if (rc == 0 && n->config)
            rc = restore_config(n, err, cap);
        guard_notice copy = *n;
        if (rc == 0 && copy.pm == PM_REMOVED) {
            pthread_mutex_unlock(&g_lock);
            rc = restore_pldmgr(&copy, err, cap);
            pthread_mutex_lock(&g_lock);
        }
    } else if (strcmp(action, "remove") == 0 && strcmp(n->kind, "suspect") == 0) {
        strip_locked(n);
        if (n->pm == PM_WANTED) {
            str_copy(n->kind, sizeof(n->kind), "taken");
            save_locked();
            pthread_mutex_unlock(&g_lock);
            rc = pm_job(j, NULL, res, err, cap);
            pthread_mutex_lock(&g_lock);
        }
    }
    if (rc == 0) {
        if (strcmp(action, "remove") != 0)
            remember(&g.kept, n->load.who.sha);
        notice_clear_locked();
    }
    save_locked();
    pthread_mutex_unlock(&g_lock);
    return rc;
}

int guard_action_submit(const char *action)
{
    static const char *const known_actions[] = {"dismiss", "restore", "remove"};
    for (size_t i = 0; i < sizeof(known_actions) / sizeof(known_actions[0]); i++)
        if (strcmp(action, known_actions[i]) == 0)
            return jobs_submit("payloads.guard", LANE_LOCAL, action_job, (void *)known_actions[i], NULL);
    return -2;
}
