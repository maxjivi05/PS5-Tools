#include "backup.h"
#include "savedata.h"
#include "../cloud/cloud.h"
#include "../cloud/dests.h"
#include "../core/changes.h"
#include "../core/config.h"
#include "../core/i18n.h"
#include "../core/jobs.h"
#include "../core/log.h"
#include "../platform/platform.h"

#include <dirent.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MAX_PENDING 32
#define MAX_VERSIONS 200
#define MAX_RECENT 40
#define SETTLE_SECS 180
#define CATCH_UP_RETRY_SECS 900
#define ALERT_EVERY_SECS (24 * 3600)
#define CHECK_EVERY_SECS (12 * 3600)
#define UPLOAD_SKIPPED 1
#define UPLOAD_LOCAL_FAILED -2
#define SAVE_CHANGED "save_changed"

typedef struct {
    char user_hex[16];
    char user[64];
    char title[SAVE_TITLE_MAX];
    char name[128];
    char file[64];
    char error[48];
    char dest[64];
    int64_t size;
    int64_t when;
    int live;
} recent_item;

static recent_item g_recent[MAX_RECENT];
static int g_nrecent = -1;

typedef struct {
    char user_hex[16];
    char title[SAVE_TITLE_MAX];
    char file_id[CLOUD_ID_MAX];
    char dest[DEST_ID_MAX];
    int force;
    int scheduled;
    int other_user;
} backup_arg;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond = PTHREAD_COND_INITIALIZER;
static pthread_t g_sched;
static int g_sched_running;
static int64_t g_next_due;
static int64_t g_next_due_wall;
static int64_t g_catch_up_after;
static int64_t g_last_run;
static char g_last_error[64];
static int64_t g_failing_since;
static int64_t g_alerted;
static int64_t g_checked;
static char g_pending[MAX_PENDING][32];
static int g_npending;
static link_state g_link = LINK_STATE_INIT;
static char g_link_code[513];

static void due_in_locked(int64_t secs)
{
    g_next_due = now_mono() + secs;
    g_next_due_wall = now_unix() + secs;
    changes_bump(CH_CLOUD);
}

static const cloud_provider *dest_provider(const cloud_dest *d, char *err, size_t cap)
{
    const cloud_provider *p = cloud_get(d->type);
    if (!p) {
        str_copy(err, cap, "error.no_provider");
        return NULL;
    }
    if (p->needs_link && !p->is_linked()) {
        str_copy(err, cap, "error.not_linked");
        return NULL;
    }
    return p;
}

static int drop_unlinked(cloud_dest *ds, int n)
{
    int live = 0;
    for (int i = 0; i < n; i++) {
        const cloud_provider *p = cloud_get(ds[i].type);
        live += p && (!p->needs_link || p->is_linked());
    }
    if (!live)
        return n;
    int k = 0;
    for (int i = 0; i < n; i++) {
        const cloud_provider *p = cloud_get(ds[i].type);
        if (!p || !p->needs_link || p->is_linked())
            ds[k++] = ds[i];
    }
    return k;
}

static int pick_dest(const char *id, cloud_dest *d, const cloud_provider **p, char *err, size_t cap)
{
    if (id && id[0]) {
        if (dests_get(id, d, 1) != 0) {
            str_copy(err, cap, "error.no_destination");
            return -1;
        }
    } else {
        cloud_dest e[DEST_MAX];
        int n = dests_enabled(e, DEST_MAX);
        if (n <= 0) {
            str_copy(err, cap, "error.no_destination");
            return -1;
        }
        drop_unlinked(e, n);
        *d = e[0];
    }
    *p = dest_provider(d, err, cap);
    return *p ? 0 : -1;
}

static void state_key(const cloud_dest *d, const char *title, char *out, size_t cap)
{
    if (strcmp(d->id, "gdrive") == 0)
        str_copy(out, cap, title);
    else
        snprintf(out, cap, "%s@%s", title, d->id);
}

static int dest_current(const cloud_dest *d, const plat_user *u, const save_title *t, int64_t *when)
{
    char key[SAVE_TITLE_MAX + DEST_ID_MAX + 2];
    state_key(d, t->title, key, sizeof(key));
    if (!saves_state_check(u, key, t, when))
        return 0;
    if (strcmp(d->type, "usb") != 0)
        return 1;
    const char *parts[] = {CLOUD_ROOT, u->name, t->title};
    char folder[CLOUD_ID_MAX], err[64] = "";
    if (cloud_get(d->type)->find_folder(d, parts, 3, folder, sizeof(folder), err, sizeof(err)) == 0 ||
        strcmp(err, "error.not_found") != 0)
        return 1;
    *when = 0;
    return 0;
}

static const char *dest_label(const cloud_dest *d)
{
    if (d->name[0])
        return d->name;
    if (d->host[0])
        return d->host;
    return d->type;
}

static int dest_fatal(const char *e)
{
    static const char *const keys[] = {"error.relink_required", "error.not_linked", "error.login_failed",
                                       "error.server_unreachable", "error.share_not_found", "error.host_key_changed",
                                       "error.no_provider", "error.no_client_id", "error.invalid_client"};
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
        if (strcmp(e, keys[i]) == 0)
            return 1;
    return 0;
}

static int find_user(const char *hex, plat_user *out)
{
    if (saves_is_homebrew_hex(hex)) {
        saves_homebrew_user(out);
        return 0;
    }
    plat_user users[PLAT_MAX_USERS];
    int n = plat_list_users(users, PLAT_MAX_USERS);
    for (int i = 0; i < n; i++)
        if (strcmp(users[i].hex, hex) == 0) {
            *out = users[i];
            return 0;
        }
    return -1;
}

static void pending_set(const char *hex, const char *title, int add)
{
    char key[32];
    snprintf(key, sizeof(key), "%s/%s", hex, title);
    pthread_mutex_lock(&g_lock);
    int idx = -1;
    for (int i = 0; i < g_npending; i++)
        if (strcmp(g_pending[i], key) == 0)
            idx = i;
    if (add && idx < 0 && g_npending < MAX_PENDING)
        str_copy(g_pending[g_npending++], sizeof(g_pending[0]), key);
    int before = g_npending;
    if (!add && idx >= 0) {
        g_npending--;
        memmove(g_pending[idx], g_pending[idx + 1], sizeof(g_pending[0]) * (size_t)(g_npending - idx));
    }
    int moved = before != g_npending || (add && idx < 0);
    pthread_mutex_unlock(&g_lock);
    if (moved)
        changes_bump(CH_CLOUD);
}

static void pending_prune(const char *hex, const save_title *titles, int nt)
{
    size_t hl = strlen(hex);
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_npending;) {
        int keep = 1;
        if (strncmp(g_pending[i], hex, hl) == 0 && g_pending[i][hl] == '/') {
            keep = 0;
            for (int t = 0; t < nt && !keep; t++)
                keep = strcmp(g_pending[i] + hl + 1, titles[t].title) == 0;
        }
        if (keep) {
            i++;
            continue;
        }
        g_npending--;
        memmove(g_pending[i], g_pending[i + 1], sizeof(g_pending[0]) * (size_t)(g_npending - i));
    }
    pthread_mutex_unlock(&g_lock);
}

static void pending_keep_users(const plat_user *users, int nu)
{
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_npending;) {
        int keep = 0;
        for (int u = 0; u < nu && !keep; u++) {
            size_t hl = strlen(users[u].hex);
            keep = strncmp(g_pending[i], users[u].hex, hl) == 0 && g_pending[i][hl] == '/';
        }
        if (keep) {
            i++;
            continue;
        }
        g_npending--;
        memmove(g_pending[i], g_pending[i + 1], sizeof(g_pending[0]) * (size_t)(g_npending - i));
    }
    pthread_mutex_unlock(&g_lock);
}

static int cmp_name_desc(const void *a, const void *b)
{
    return strcmp(((const cloud_file *)b)->name, ((const cloud_file *)a)->name);
}

static void prune(const cloud_provider *p, const cloud_dest *d, const char *folder, const char *title, int keep)
{
    cloud_file *files = malloc(sizeof(cloud_file) * MAX_VERSIONS);
    if (!files)
        return;
    char err[64] = "";
    int n = p->list(d, folder, files, MAX_VERSIONS, err, sizeof(err));
    if (n > 0) {
        qsort(files, (size_t)n, sizeof(cloud_file), cmp_name_desc);
        int kept = 0;
        size_t tl = strlen(title);
        for (int i = 0; i < n; i++) {
            if (files[i].is_folder || strncmp(files[i].name, title, tl) != 0 || !str_ends_with(files[i].name, ".tar"))
                continue;
            if (++kept > keep && p->remove(d, files[i].id, err, sizeof(err)) != 0)
                log_msg("backup: could not remove old version %s", files[i].name);
        }
    }
    free(files);
}

static void recent_path(char *out, size_t cap)
{
    snprintf(out, cap, "%s/state/recent.json", ps5t_data_dir());
}

static void last_run_path(char *out, size_t cap)
{
    snprintf(out, cap, "%s/state/last-backup", ps5t_data_dir());
}

static void last_run_load_locked(void)
{
    char path[PS5T_PATH_MAX], *text = NULL;
    size_t len = 0;
    last_run_path(path, sizeof(path));
    if (fs_read_all(path, &text, &len, 64) != 0)
        return;
    long long when = strtoll(text, NULL, 10);
    free(text);
    if (when > g_last_run && when <= now_unix())
        g_last_run = when;
}

static void last_run_save(int64_t when)
{
    char path[PS5T_PATH_MAX], dir[PS5T_PATH_MAX], num[32];
    snprintf(dir, sizeof(dir), "%s/state", ps5t_data_dir());
    fs_mkdirs(dir, 0755);
    last_run_path(path, sizeof(path));
    int n = snprintf(num, sizeof(num), "%lld\n", (long long)when);
    fs_write_atomic(path, num, (size_t)n, 0644);
}

static void failing_path(char *out, size_t cap)
{
    snprintf(out, cap, "%s/state/backup-failing.json", ps5t_data_dir());
}

static void failing_load_locked(void)
{
    char path[PS5T_PATH_MAX], *text = NULL;
    size_t len = 0;
    failing_path(path, sizeof(path));
    if (fs_read_all(path, &text, &len, 4096) != 0)
        return;
    jval *o = json_parse(text, len);
    free(text);
    g_failing_since = (int64_t)json_int(o, "since", 0, 0, INT64_MAX);
    g_alerted = (int64_t)json_int(o, "alerted", 0, 0, INT64_MAX);
    str_copy(g_last_error, sizeof(g_last_error), json_str(o, "error", ""));
    json_free(o);
}

static void failing_save(int64_t since, int64_t alerted, const char *error)
{
    char path[PS5T_PATH_MAX], dir[PS5T_PATH_MAX];
    failing_path(path, sizeof(path));
    if (!since) {
        unlink(path);
        return;
    }
    snprintf(dir, sizeof(dir), "%s/state", ps5t_data_dir());
    fs_mkdirs(dir, 0755);
    sbuf b;
    sb_init(&b);
    sb_printf(&b, "{\"since\":%lld,\"alerted\":%lld,\"error\":", (long long)since, (long long)alerted);
    sb_json_str(&b, error);
    sb_putc(&b, '}');
    if (!b.oom)
        fs_write_atomic(path, b.p, b.len, 0644);
    sb_free(&b);
}

static void backup_outcome(const char *error, int scheduled)
{
    int64_t now = now_unix();
    pthread_mutex_lock(&g_lock);
    int64_t was_alerted = g_alerted;
    int was_failing = g_failing_since != 0;
    int alert = 0;
    str_copy(g_last_error, sizeof(g_last_error), error);
    if (!error[0]) {
        g_failing_since = 0;
        g_alerted = 0;
    } else {
        if (!g_failing_since || g_failing_since > now)
            g_failing_since = now;
        alert = !scheduled || !g_alerted || g_alerted > now || now - g_alerted >= ALERT_EVERY_SECS;
        if (alert)
            g_alerted = now;
    }
    int64_t since = g_failing_since, alerted = g_alerted;
    pthread_mutex_unlock(&g_lock);
    if (since || was_failing)
        failing_save(since, alerted, error);
    changes_bump(CH_CLOUD);
    if (alert) {
        char why[256];
        i18n_text(error, why, sizeof(why));
        i18n_arg args[] = {{"error", why}};
        log_msg("backup: failing since %lld: %s", (long long)since, error);
        i18n_notify(NOTE_BACKUPS, "notify.backup_failed", args, 1);
    } else if (!error[0] && was_alerted) {
        log_msg("backup: working again");
        i18n_notify(NOTE_BACKUPS, "notify.backup_works", NULL, 0);
    }
}

static int sign_in_lost(void)
{
    cloud_dest ds[DEST_MAX];
    int n = dests_enabled(ds, DEST_MAX);
    for (int i = 0; i < n; i++) {
        const cloud_provider *p = cloud_get(ds[i].type);
        if (p && p->needs_relink && p->needs_relink())
            return 1;
    }
    return 0;
}

static void recent_load_locked(void)
{
    if (g_nrecent >= 0)
        return;
    g_nrecent = 0;
    last_run_load_locked();
    failing_load_locked();
    char path[PS5T_PATH_MAX];
    recent_path(path, sizeof(path));
    char *text = NULL;
    size_t len = 0;
    if (fs_read_all(path, &text, &len, 1 << 20) != 0)
        return;
    jval *arr = json_parse(text, len);
    free(text);
    for (jval *it = arr && arr->t == J_ARR ? arr->child : NULL; it && g_nrecent < MAX_RECENT; it = it->next) {
        recent_item *r = &g_recent[g_nrecent++];
        str_copy(r->user_hex, sizeof(r->user_hex), json_str(it, "user_hex", ""));
        str_copy(r->user, sizeof(r->user), json_str(it, "user", ""));
        str_copy(r->title, sizeof(r->title), json_str(it, "title", ""));
        str_copy(r->name, sizeof(r->name), json_str(it, "name", ""));
        str_copy(r->file, sizeof(r->file), json_str(it, "file", ""));
        r->size = (int64_t)json_int(it, "size", 0, 0, INT64_MAX);
        r->when = (int64_t)json_int(it, "when", 0, 0, INT64_MAX);
        str_copy(r->error, sizeof(r->error), json_str(it, "error", ""));
        str_copy(r->dest, sizeof(r->dest), json_str(it, "dest", ""));
        r->live = json_bool(it, "live", 0);
    }
    json_free(arr);
}

static void recent_item_json(sbuf *b, const recent_item *r)
{
    sb_puts(b, "{\"user_hex\":");
    sb_json_str(b, r->user_hex);
    sb_puts(b, ",\"user\":");
    sb_json_str(b, r->user);
    sb_puts(b, ",\"title\":");
    sb_json_str(b, r->title);
    sb_puts(b, ",\"name\":");
    sb_json_str(b, r->name);
    sb_puts(b, ",\"file\":");
    sb_json_str(b, r->file);
    sb_puts(b, ",\"error\":");
    sb_json_str(b, r->error);
    sb_puts(b, ",\"dest\":");
    sb_json_str(b, r->dest);
    sb_printf(b, ",\"size\":%lld,\"when\":%lld,\"live\":%s}", (long long)r->size, (long long)r->when,
              r->live ? "true" : "false");
}

static void recent_add(const plat_user *u, const save_title *t, const char *dest, const char *file, int64_t size, int live,
                       const char *error)
{
    pthread_mutex_lock(&g_lock);
    recent_load_locked();
    for (int i = 0; error[0] && i < g_nrecent; i++) {
        if (g_recent[i].error[0] && strcmp(g_recent[i].user_hex, u->hex) == 0 && strcmp(g_recent[i].title, t->title) == 0 &&
            strcmp(g_recent[i].dest, dest) == 0) {
            g_nrecent--;
            memmove(&g_recent[i], &g_recent[i + 1], sizeof(recent_item) * (size_t)(g_nrecent - i));
            break;
        }
    }
    int n = g_nrecent < MAX_RECENT ? g_nrecent : MAX_RECENT - 1;
    memmove(&g_recent[1], &g_recent[0], sizeof(recent_item) * (size_t)n);
    recent_item *r = &g_recent[0];
    memset(r, 0, sizeof(*r));
    str_copy(r->user_hex, sizeof(r->user_hex), u->hex);
    str_copy(r->user, sizeof(r->user), u->name);
    str_copy(r->title, sizeof(r->title), t->title);
    str_copy(r->name, sizeof(r->name), t->name[0] ? t->name : t->title);
    str_copy(r->file, sizeof(r->file), file);
    str_copy(r->error, sizeof(r->error), error);
    str_copy(r->dest, sizeof(r->dest), dest);
    r->size = size;
    r->live = live;
    r->when = now_unix();
    g_nrecent = n + 1;
    sbuf b;
    sb_init(&b);
    sb_putc(&b, '[');
    for (int i = 0; i < g_nrecent; i++) {
        if (i)
            sb_putc(&b, ',');
        recent_item_json(&b, &g_recent[i]);
    }
    sb_putc(&b, ']');
    char path[PS5T_PATH_MAX], dir[PS5T_PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/state", ps5t_data_dir());
    fs_mkdirs(dir, 0755);
    recent_path(path, sizeof(path));
    if (!b.oom)
        fs_write_atomic(path, b.p, b.len, 0644);
    sb_free(&b);
    pthread_mutex_unlock(&g_lock);
    changes_bump(CH_CLOUD);
}

void backup_recent_json(sbuf *b, int limit)
{
    recent_item *items = calloc(MAX_RECENT, sizeof(recent_item));
    if (!items) {
        sb_puts(b, "{\"recent\":[]}");
        return;
    }
    pthread_mutex_lock(&g_lock);
    recent_load_locked();
    int n = g_nrecent < limit ? g_nrecent : limit;
    if (n > MAX_RECENT)
        n = MAX_RECENT;
    memcpy(items, g_recent, sizeof(recent_item) * (size_t)n);
    pthread_mutex_unlock(&g_lock);
    sb_puts(b, "{\"recent\":[");
    for (int i = 0; i < n; i++) {
        if (strcmp(items[i].name, items[i].title) == 0)
            titles_name(items[i].title, items[i].name, sizeof(items[i].name));
        if (i)
            sb_putc(b, ',');
        recent_item_json(b, &items[i]);
    }
    sb_puts(b, "]}");
    free(items);
}

typedef struct {
    cloud_dest d;
    const cloud_provider *p;
    char dead[64];
    int need;
} dest_run;

static int upload_one(dest_run *r, const plat_user *u, save_title *t, const char *name, cloud_src *src, int keep, job *j,
                      char *err, size_t cap)
{
    const char *parts[] = {CLOUD_ROOT, u->name, t->title};
    char folder[CLOUD_ID_MAX];
    int rc = r->p->ensure_folder(&r->d, parts, 3, folder, sizeof(folder), err, cap);
    if (rc == 0)
        rc = r->p->upload(&r->d, folder, name, src, j, err, cap);
    if (rc != 0 && !dest_fatal(err) && strcmp(err, "error.cancelled") != 0 && strcmp(err, "error.dest_full") != 0 &&
        !src->error && !job_cancelled(j)) {
        err[0] = 0;
        rc = r->p->ensure_folder(&r->d, parts, 3, folder, sizeof(folder), err, cap);
        if (rc == 0)
            rc = r->p->upload(&r->d, folder, name, src, j, err, cap);
    }
    if (rc == 0)
        prune(r->p, &r->d, folder, t->title, keep);
    return rc;
}

typedef struct {
    const plat_user *u;
    const save_title *t;
    tar_plan plan;
} direct_ctx;

static int64_t direct_read(cloud_src *s, int64_t off, void *buf, size_t n)
{
    direct_ctx *c = s->ctx;
    int64_t r = tar_plan_read(&c->plan, (uint64_t)off, buf, n);
    int last = r > 0 && off + r >= s->size;
    if (last) {
        save_title *now = malloc(sizeof(*now));
        if (!now) {
            s->error = "error.out_of_memory";
            return -1;
        }
        *now = *c->t;
        saves_measure(c->u, now);
        if (strcmp(now->fingerprint, c->t->fingerprint) != 0)
            r = -1;
        free(now);
    }
    if (r < 0)
        s->error = SAVE_CHANGED;
    return r;
}

static int upload_title(dest_run *runs, int nr, const plat_user *u, save_title *t, int keep, int live, job *j, char *err,
                        size_t cap)
{
    int alive = 0;
    for (int i = 0; i < nr; i++)
        if (runs[i].need && !runs[i].dead[0])
            alive++;
    if (!alive) {
        for (int i = 0; i < nr; i++)
            if (runs[i].need) {
                str_copy(err, cap, runs[i].dead);
                break;
            }
        return -1;
    }
    char tmpdir[PS5T_PATH_MAX], tmp[PS5T_PATH_MAX], stamp[32], name[SAVE_TITLE_MAX + 40];
    snprintf(tmpdir, sizeof(tmpdir), "%s/tmp", ps5t_data_dir());
    fs_mkdirs(tmpdir, 0700);
    time_stamp(stamp, sizeof(stamp), now_unix());
    snprintf(name, sizeof(name), "%s_%s.tar", t->title, stamp);
    snprintf(tmp, sizeof(tmp), "%s/%s_%s", tmpdir, u->hex, name);
    saves_measure(u, t);
    cloud_src src;
    direct_ctx direct = {.u = u, .t = t};
    int arc = saves_archive(u, t, tmp);
    if (arc == SAVE_ERR_SPACE) {
        if (saves_plan(u, t, &direct.plan) != 0) {
            str_copy(err, cap, "error.archive_failed");
            return UPLOAD_LOCAL_FAILED;
        }
        log_msg("backup: no room on the console for a copy of %s, sending it directly", t->title);
        src = (cloud_src){.size = (int64_t)direct.plan.size, .read = direct_read, .ctx = &direct, .fd = -1};
    } else if (arc != 0) {
        str_copy(err, cap, "error.archive_failed");
        return UPLOAD_LOCAL_FAILED;
    } else {
        save_title after = *t;
        saves_measure(u, &after);
        if (live ? strcmp(after.fingerprint, t->fingerprint) != 0 : after.files != t->files) {
            unlink(tmp);
            return UPLOAD_SKIPPED;
        }
        if (cloud_src_open(&src, tmp) != 0) {
            unlink(tmp);
            str_copy(err, cap, "error.archive_failed");
            return UPLOAD_LOCAL_FAILED;
        }
    }
    int64_t size = src.size;
    int failed = 0, changed = 0;
    for (int i = 0; i < nr && !changed && !job_cancelled(j); i++) {
        dest_run *r = &runs[i];
        if (!r->need)
            continue;
        char e[64] = "";
        if (r->dead[0]) {
            str_copy(e, sizeof(e), r->dead);
        } else {
            job_progress(j, 0, "job.uploading", t->name[0] ? t->name : t->title);
            if (upload_one(r, u, t, name, &src, keep, j, e, sizeof(e)) == 0) {
                char key[SAVE_TITLE_MAX + DEST_ID_MAX + 2];
                state_key(&r->d, t->title, key, sizeof(key));
                saves_state_set(u, key, t);
                recent_add(u, t, dest_label(&r->d), name, size, live, "");
                continue;
            }
            changed = src.error && strcmp(src.error, SAVE_CHANGED) == 0;
            if (changed)
                break;
            if (dest_fatal(e))
                str_copy(r->dead, sizeof(r->dead), e);
        }
        failed++;
        if (!err[0] || strcmp(err, "error.cancelled") != 0)
            str_copy(err, cap, e[0] ? e : "error.unknown");
        if (strcmp(e, "error.cancelled") != 0)
            recent_add(u, t, dest_label(&r->d), "", 0, live, e[0] ? e : "error.unknown");
    }
    cloud_src_close(&src);
    if (arc == SAVE_ERR_SPACE)
        tar_plan_free(&direct.plan);
    else
        unlink(tmp);
    if (job_cancelled(j)) {
        str_copy(err, cap, "error.cancelled");
        return -1;
    }
    return failed ? -1 : changed ? UPLOAD_SKIPPED : 0;
}

static void list_append(sbuf *b, int *first, const char *hex, const char *title)
{
    if (!*first)
        sb_putc(b, ',');
    *first = 0;
    sb_puts(b, "{\"user\":");
    sb_json_str(b, hex);
    sb_puts(b, ",\"title\":");
    sb_json_str(b, title);
    sb_putc(b, '}');
}

static int run_backup(job *j, void *argp, sbuf *res, char *err, size_t cap)
{
    backup_arg *a = argp;
    cloud_dest enabled[DEST_MAX];
    int nd = drop_unlinked(enabled, dests_enabled(enabled, DEST_MAX));
    if (nd <= 0) {
        str_copy(err, cap, "error.no_destination");
        return -1;
    }
    dest_run runs[DEST_MAX];
    memset(runs, 0, sizeof(runs));
    for (int i = 0; i < nd; i++) {
        runs[i].d = enabled[i];
        char e[64] = "";
        runs[i].p = dest_provider(&enabled[i], e, sizeof(e));
        if (!runs[i].p)
            str_copy(runs[i].dead, sizeof(runs[i].dead), e);
    }
    int usable = 0;
    for (int i = 0; i < nd; i++)
        usable += !runs[i].dead[0];
    if (!usable) {
        str_copy(err, cap, sign_in_lost() ? "error.relink_required" : runs[0].dead);
        backup_outcome(err, a->scheduled);
        return -1;
    }
    ps5t_config c;
    config_get(&c);
    plat_user users[PLAT_MAX_USERS + 1];
    int nu = plat_list_users(users, PLAT_MAX_USERS);
    save_title *titles = malloc(sizeof(save_title) * SAVE_MAX_TITLES);
    if (!titles) {
        str_copy(err, cap, "error.out_of_memory");
        return -1;
    }
    if (nu >= 0)
        pending_keep_users(users, nu);
    if (nu < 0)
        nu = 0;
    if (c.backup_homebrew || saves_is_homebrew_hex(a->user_hex))
        saves_homebrew_user(&users[nu++]);
    sbuf up, skip, fail;
    sb_init(&up);
    sb_init(&skip);
    sb_init(&fail);
    int fu = 1, fs = 1, ff = 1, nup = 0, nunchanged = 0, nfail = 0;
    char last_err[64] = "";
    for (int ui = 0; ui < nu && !job_cancelled(j); ui++) {
        if (a->user_hex[0] && strcmp(a->user_hex, users[ui].hex) != 0)
            continue;
        job_progress(j, -1, "job.scanning", users[ui].name);
        int hb = saves_is_homebrew(&users[ui]);
        int nt = saves_scan_user(&users[ui], c.include_ps4, titles, SAVE_MAX_TITLES);
        if (!hb)
            pending_prune(users[ui].hex, titles, nt);
        for (int ti = 0; ti < nt && !job_cancelled(j); ti++) {
            save_title *t = &titles[ti];
            if (a->title[0] && strcmp(a->title, t->title) != 0)
                continue;
            int live = !hb && saves_title_busy(t->title);
            if (live) {
                pending_set(users[ui].hex, t->title, 1);
                if (!c.backup_while_playing || t->mtime <= 0 || now_unix() - t->mtime < SETTLE_SECS) {
                    list_append(&skip, &fs, users[ui].hex, t->title);
                    continue;
                }
            } else if (!hb) {
                pending_set(users[ui].hex, t->title, 0);
            }
            int needed = 0;
            for (int i = 0; i < nd; i++) {
                int64_t when;
                runs[i].need = a->force || !dest_current(&runs[i].d, &users[ui], t, &when);
                needed += runs[i].need;
            }
            if (!needed) {
                nunchanged++;
                continue;
            }
            job_progress(j, 0, "job.uploading", t->name);
            char e[64] = "";
            int rc = upload_title(runs, nd, &users[ui], t, c.keep_versions, live, j, e, sizeof(e));
            if (rc == 0) {
                nup++;
                list_append(&up, &fu, users[ui].hex, t->title);
            } else if (rc == UPLOAD_SKIPPED) {
                list_append(&skip, &fs, users[ui].hex, t->title);
            } else {
                nfail++;
                str_copy(last_err, sizeof(last_err), e);
                if (rc == UPLOAD_LOCAL_FAILED)
                    recent_add(&users[ui], t, "", "", 0, live, e);
                list_append(&fail, &ff, users[ui].hex, t->title);
            }
        }
    }
    free(titles);
    sb_printf(res, "{\"uploaded\":[%s],\"skipped_running\":[%s],\"failed\":[%s],\"unchanged\":%d,\"destinations\":[",
              up.p ? up.p : "", skip.p ? skip.p : "", fail.p ? fail.p : "", nunchanged);
    for (int i = 0; i < nd; i++) {
        if (i)
            sb_putc(res, ',');
        sb_puts(res, "{\"id\":");
        sb_json_str(res, runs[i].d.id);
        sb_puts(res, ",\"error\":");
        sb_json_str(res, runs[i].dead);
        sb_putc(res, '}');
    }
    sb_puts(res, "]}");
    sb_free(&up);
    sb_free(&skip);
    sb_free(&fail);
    pthread_mutex_lock(&g_lock);
    g_last_run = now_unix();
    int64_t ran = g_last_run;
    int check = a->scheduled && !nup && !nfail && ran - g_checked >= CHECK_EVERY_SECS;
    if (check || nup)
        g_checked = ran;
    pthread_mutex_unlock(&g_lock);
    last_run_save(ran);
    int checked = 0;
    for (int i = 0; check && i < nd && !job_cancelled(j); i++) {
        char e[64] = "";
        if (runs[i].dead[0] || !runs[i].p->check)
            continue;
        checked = 1;
        if (runs[i].p->check(&runs[i].d, e, sizeof(e)) != 0 && !last_err[0])
            str_copy(last_err, sizeof(last_err), e[0] ? e : "error.unknown");
    }
    if (!last_err[0] && sign_in_lost())
        str_copy(last_err, sizeof(last_err), "error.relink_required");
    changes_bump(CH_CLOUD);
    char num[16];
    snprintf(num, sizeof(num), "%d", nup);
    i18n_arg args[] = {{"n", num}};
    if (job_cancelled(j)) {
        str_copy(err, cap, "error.cancelled");
        return -1;
    }
    if (nfail && !last_err[0])
        str_copy(last_err, sizeof(last_err), "error.unknown");
    if (last_err[0] || nup || checked || (fs && !a->user_hex[0] && !a->title[0]))
        backup_outcome(last_err, a->scheduled);
    if (last_err[0]) {
        str_copy(err, cap, last_err);
        return -1;
    }
    if (nup || !a->scheduled)
        i18n_notify(NOTE_BACKUPS, "notify.backup_done", args, 1);
    return 0;
}

static int backup_job(job *j, void *argp, sbuf *res, char *err, size_t cap)
{
    int rc = run_backup(j, argp, res, err, cap);
    pthread_mutex_lock(&g_lock);
    g_catch_up_after = rc == 0 ? 0 : now_mono() + CATCH_UP_RETRY_SECS;
    pthread_mutex_unlock(&g_lock);
    return rc;
}

static int restore_job(job *j, void *argp, sbuf *res, char *err, size_t cap)
{
    backup_arg *a = argp;
    cloud_dest d;
    const cloud_provider *p;
    if (pick_dest(a->dest, &d, &p, err, cap) != 0)
        return -1;
    plat_user u;
    if (find_user(a->user_hex, &u) != 0) {
        str_copy(err, cap, "error.no_user");
        return -1;
    }
    int hb = saves_is_homebrew(&u);
    if (!hb && saves_title_busy(a->title)) {
        str_copy(err, cap, "error.title_running");
        return -1;
    }
    char tmpdir[PS5T_PATH_MAX], tmp[PS5T_PATH_MAX];
    snprintf(tmpdir, sizeof(tmpdir), "%s/tmp", ps5t_data_dir());
    fs_mkdirs(tmpdir, 0700);
    snprintf(tmp, sizeof(tmp), "%s/restore_%s_%s.tar", tmpdir, u.hex, a->title);
    char file_id[CLOUD_ID_MAX];
    str_copy(file_id, sizeof(file_id), a->file_id);
    if (!file_id[0]) {
        const char *parts[] = {CLOUD_ROOT, u.name, a->title};
        char folder[CLOUD_ID_MAX];
        if (p->find_folder(&d, parts, 3, folder, sizeof(folder), err, cap) != 0)
            return -1;
        cloud_file *files = malloc(sizeof(cloud_file) * MAX_VERSIONS);
        if (!files) {
            str_copy(err, cap, "error.out_of_memory");
            return -1;
        }
        int n = p->list(&d, folder, files, MAX_VERSIONS, err, cap);
        if (n > 0)
            qsort(files, (size_t)n, sizeof(cloud_file), cmp_name_desc);
        for (int i = 0; i < n && !file_id[0]; i++)
            if (!files[i].is_folder && str_ends_with(files[i].name, ".tar"))
                str_copy(file_id, sizeof(file_id), files[i].id);
        free(files);
        if (!file_id[0]) {
            if (!err[0])
                str_copy(err, cap, "error.no_backups");
            return -1;
        }
    }
    job_progress(j, 10, "job.downloading", a->title);
    if (p->download(&d, file_id, tmp, j, err, cap) != 0) {
        unlink(tmp);
        return -1;
    }
    if (hb) {
        job_progress(j, 80, "job.restoring", a->title);
        char kept[PS5T_PATH_MAX];
        int rc = saves_restore_homebrew(a->title, tmp, kept, sizeof(kept), err, cap);
        unlink(tmp);
        if (rc == 0) {
            sb_puts(res, "{\"safety_copy\":");
            sb_json_str(res, kept);
            sb_putc(res, '}');
            i18n_arg args[] = {{"title", a->title}};
            i18n_notify(NOTE_BACKUPS, "notify.restore_done", args, 1);
        }
        return rc;
    }
    if (saves_archive_check(&u, a->title, tmp, a->other_user, err, cap) != 0) {
        unlink(tmp);
        return -1;
    }
    if (saves_title_busy(a->title)) {
        unlink(tmp);
        str_copy(err, cap, "error.title_running");
        return -1;
    }
    job_progress(j, 60, "job.safety_copy", a->title);
    char safety[PS5T_PATH_MAX];
    int sc = saves_safety_copy(&u, a->title, safety, sizeof(safety));
    if (sc != 0) {
        unlink(tmp);
        str_copy(err, cap, sc == SAVE_ERR_SPACE ? "error.no_space_console" : "error.safety_copy_failed");
        return -1;
    }
    job_progress(j, 80, "job.restoring", a->title);
    int touched = 0, relinked = 0;
    int rc = saves_restore(&u, a->title, tmp, a->other_user, &touched, &relinked, err, cap);
    unlink(tmp);
    if (rc != 0 && touched && safety[0]) {
        char e2[64];
        int t2 = 0;
        if (saves_restore(&u, a->title, safety, 0, &t2, NULL, e2, sizeof(e2)) != 0)
            log_msg("restore: rollback from %s failed", safety);
    }
    if (rc == 0) {
        sb_puts(res, "{\"safety_copy\":");
        sb_json_str(res, safety);
        sb_printf(res, ",\"relinked\":%d}", relinked);
        i18n_arg args[] = {{"title", a->title}};
        i18n_notify(NOTE_BACKUPS, "notify.restore_done", args, 1);
    }
    return rc;
}

static int list_job(job *j, void *argp, sbuf *res, char *err, size_t cap)
{
    (void)j;
    backup_arg *a = argp;
    cloud_dest d;
    const cloud_provider *p;
    if (pick_dest(a->dest, &d, &p, err, cap) != 0)
        return -1;
    plat_user u;
    if (find_user(a->user_hex, &u) != 0) {
        str_copy(err, cap, "error.no_user");
        return -1;
    }
    const char *parts[] = {CLOUD_ROOT, u.name, a->title};
    int np = a->title[0] ? 3 : 2;
    char folder[CLOUD_ID_MAX];
    if (p->find_folder(&d, parts, np, folder, sizeof(folder), err, cap) != 0) {
        if (strcmp(err, "error.not_found") == 0) {
            err[0] = 0;
            sb_puts(res, "{\"dest\":");
            sb_json_str(res, d.id);
            sb_puts(res, ",\"items\":[]}");
            return 0;
        }
        return -1;
    }
    cloud_file *files = malloc(sizeof(cloud_file) * MAX_VERSIONS);
    if (!files) {
        str_copy(err, cap, "error.out_of_memory");
        return -1;
    }
    int n = p->list(&d, folder, files, MAX_VERSIONS, err, cap);
    if (n < 0) {
        free(files);
        return -1;
    }
    qsort(files, (size_t)n, sizeof(cloud_file), cmp_name_desc);
    sb_puts(res, "{\"dest\":");
    sb_json_str(res, d.id);
    sb_puts(res, ",\"items\":[");
    int first = 1;
    for (int i = 0; i < n; i++) {
        if (!first)
            sb_putc(res, ',');
        first = 0;
        sb_puts(res, "{\"id\":");
        sb_json_str(res, files[i].id);
        sb_puts(res, ",\"name\":");
        sb_json_str(res, files[i].name);
        sb_printf(res, ",\"size\":%lld,\"folder\":%s,\"created\":", (long long)files[i].size,
                  files[i].is_folder ? "true" : "false");
        sb_json_str(res, files[i].created);
        sb_putc(res, '}');
    }
    sb_puts(res, "]}");
    free(files);
    return 0;
}

static int delete_job(job *j, void *argp, sbuf *res, char *err, size_t cap)
{
    (void)j;
    (void)res;
    backup_arg *a = argp;
    cloud_dest d;
    const cloud_provider *p;
    if (pick_dest(a->dest, &d, &p, err, cap) != 0)
        return -1;
    return p->remove(&d, a->file_id, err, cap);
}

static void linked_now(void)
{
    dests_use_gdrive();
    pthread_mutex_lock(&g_lock);
    due_in_locked(60);
    pthread_mutex_unlock(&g_lock);
    i18n_notify(NOTE_BACKUPS, "notify.linked", NULL, 0);
}

static int link_job(job *j, void *argp, sbuf *res, char *err, size_t cap)
{
    (void)argp;
    (void)res;
    const cloud_provider *p = cloud_get("gdrive");
    if (!p || !p->needs_link) {
        str_copy(err, cap, "error.no_provider");
        return -1;
    }
    if (oauth_device_run(j, &g_link, p->link_begin, p->link_poll, err, cap) != 0)
        return -1;
    linked_now();
    return 0;
}

static int link_code_job(job *j, void *argp, sbuf *res, char *err, size_t cap)
{
    (void)res;
    const cloud_provider *p = cloud_get("gdrive");
    if (!p || !p->link_code) {
        str_copy(err, cap, "error.no_provider");
        return -1;
    }
    job_progress(j, 40, "job.linking", NULL);
    if (p->link_code((const char *)argp, err, cap) != 0)
        return -1;
    linked_now();
    return 0;
}

static int unlink_job(job *j, void *argp, sbuf *res, char *err, size_t cap)
{
    (void)j;
    (void)argp;
    (void)res;
    const cloud_provider *p = cloud_get("gdrive");
    if (!p) {
        str_copy(err, cap, "error.no_provider");
        return -1;
    }
    if (p->unlink && p->unlink() != 0) {
        str_copy(err, cap, "error.io");
        return -1;
    }
    saves_state_forget("gdrive");
    return 0;
}

static int scan_job(job *j, void *argp, sbuf *res, char *err, size_t cap)
{
    (void)argp;
    ps5t_config c;
    config_get(&c);
    plat_user users[PLAT_MAX_USERS + 1];
    int nu = plat_list_users(users, PLAT_MAX_USERS);
    if (nu < 0)
        nu = 0;
    if (c.backup_homebrew)
        saves_homebrew_user(&users[nu++]);
    save_title *titles = malloc(sizeof(save_title) * SAVE_MAX_TITLES);
    if (!titles) {
        str_copy(err, cap, "error.out_of_memory");
        return -1;
    }
    cloud_dest ds[DEST_MAX];
    int nd = dests_load(ds, DEST_MAX, 0), keep = 0;
    for (int i = 0; i < nd; i++)
        if (ds[i].enabled)
            ds[keep++] = ds[i];
    nd = drop_unlinked(ds, keep);
    char running[PLAT_MAX_TITLES][16];
    int nr = plat_running_titles(running, PLAT_MAX_TITLES);
    sb_puts(res, "{\"running\":[");
    for (int i = 0; i < nr; i++) {
        if (i)
            sb_putc(res, ',');
        sb_json_str(res, running[i]);
    }
    sb_puts(res, "],\"users\":[");
    for (int ui = 0; ui < nu; ui++) {
        if (job_cancelled(j)) {
            free(titles);
            str_copy(err, cap, "error.cancelled");
            return -1;
        }
        job_progress(j, ui * 100 / (nu ? nu : 1), "job.scanning", users[ui].name);
        if (ui)
            sb_putc(res, ',');
        sb_puts(res, "{\"id\":");
        sb_json_str(res, users[ui].hex);
        sb_puts(res, ",\"name\":");
        sb_json_str(res, users[ui].name);
        int hb = saves_is_homebrew(&users[ui]);
        sb_printf(res, ",\"homebrew\":%s,\"titles\":[", hb ? "true" : "false");
        int nt = saves_scan_user(&users[ui], c.include_ps4, titles, SAVE_MAX_TITLES);
        for (int ti = 0; ti < nt; ti++) {
            if (ti)
                sb_putc(res, ',');
            saves_title_json(res, &titles[ti]);
            int64_t newest = 0;
            int changed = nd == 0;
            for (int di = 0; di < nd; di++) {
                int64_t when;
                if (!dest_current(&ds[di], &users[ui], &titles[ti], &when))
                    changed = 1;
                if (when > newest)
                    newest = when;
            }
            res->len--;
            sb_printf(res, ",\"backed_up\":%lld,\"changed\":%s,\"running\":%s}", (long long)newest,
                      changed ? "true" : "false",
                      !hb && saves_title_busy(titles[ti].title) ? "true" : "false");
        }
        sb_puts(res, "]}");
    }
    sb_puts(res, "]}");
    free(titles);
    return 0;
}

static backup_arg *mkarg(const char *hex, const char *title, const char *file_id, int force, int scheduled)
{
    backup_arg *a = calloc(1, sizeof(backup_arg));
    if (!a)
        return NULL;
    str_copy(a->user_hex, sizeof(a->user_hex), hex);
    str_copy(a->title, sizeof(a->title), title);
    str_copy(a->file_id, sizeof(a->file_id), file_id);
    a->force = force;
    a->scheduled = scheduled;
    return a;
}

static int valid_hex(const char *s)
{
    if (!s || !s[0] || saves_is_homebrew_hex(s))
        return 1;
    if (strlen(s) > 8)
        return 0;
    for (const char *p = s; *p; p++)
        if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F')))
            return 0;
    return 1;
}

static int title_len_ok(const char *title)
{
    return !title || strlen(title) < SAVE_TITLE_MAX;
}

static int title_ok(const char *hex, const char *title)
{
    return saves_is_homebrew_hex(hex) ? saves_homebrew_name_ok(title) : is_title_id(title);
}

static int submit_on(const char *type, int lane, int keyed, job_fn fn, backup_arg *a)
{
    if (!a)
        return -1;
    if (!valid_hex(a->user_hex) || (a->title[0] && !title_ok(a->user_hex, a->title))) {
        free(a);
        return -2;
    }
    char key[16 + SAVE_TITLE_MAX + CLOUD_ID_MAX + DEST_ID_MAX + 8] = "";
    if (keyed && (a->user_hex[0] || a->title[0] || a->file_id[0] || a->force || a->other_user || a->dest[0]))
        snprintf(key, sizeof(key), "%s/%s/%s/%s/%d", a->user_hex, a->title, a->file_id, a->dest,
                 a->force | (a->other_user << 1));
    return jobs_submit_key(type, key, lane, fn, a, free);
}

static int submit(const char *type, job_fn fn, backup_arg *a)
{
    return submit_on(type, LANE_CLOUD, 1, fn, a);
}

int backup_submit(const char *user_hex, const char *title, int force)
{
    if (!title_len_ok(title))
        return -2;
    return submit("backup", backup_job, mkarg(user_hex, title, "", force, 0));
}

static int dest_ok(const char *dest)
{
    if (!dest || !dest[0])
        return 1;
    cloud_dest d;
    return strlen(dest) < DEST_ID_MAX && dests_get(dest, &d, 0) == 0;
}

static backup_arg *with_dest(backup_arg *a, const char *dest)
{
    if (a && dest)
        str_copy(a->dest, sizeof(a->dest), dest);
    return a;
}

int restore_submit(const char *user_hex, const char *title, const char *file_id)
{
    return restore_submit_ex(user_hex, title, file_id, 0, "");
}

int restore_submit_ex(const char *user_hex, const char *title, const char *file_id, int other_user, const char *dest)
{
    if (!user_hex || !user_hex[0] || !title || !title_len_ok(title) || !title_ok(user_hex, title) || !dest_ok(dest))
        return -2;
    if (file_id && strlen(file_id) >= CLOUD_ID_MAX)
        return -2;
    backup_arg *a = with_dest(mkarg(user_hex, title, file_id, 0, 0), dest);
    if (a)
        a->other_user = other_user != 0;
    return submit("restore", restore_job, a);
}

int cloud_list_submit(const char *user_hex, const char *title, const char *dest)
{
    if (!user_hex || !user_hex[0] || !title_len_ok(title) || !dest_ok(dest))
        return -2;
    return submit("cloud.list", list_job, with_dest(mkarg(user_hex, title, "", 0, 0), dest));
}

int cloud_delete_submit(const char *file_id, const char *dest)
{
    if (!file_id || !file_id[0] || strlen(file_id) >= CLOUD_ID_MAX || !dest_ok(dest))
        return -2;
    return submit("cloud.delete", delete_job, with_dest(mkarg("", "", file_id, 0, 0), dest));
}

static int test_job(job *j, void *argp, sbuf *res, char *err, size_t cap)
{
    cloud_dest *d = argp;
    const cloud_provider *p = dest_provider(d, err, cap);
    if (!p)
        return -1;
    if (!p->check) {
        str_copy(err, cap, "error.no_provider");
        return -1;
    }
    job_progress(j, -1, "job.testing", dest_label(d));
    int rc = p->check(d, err, cap);
    memset(d->password, 0, sizeof(d->password));
    if (rc == 0)
        sb_puts(res, "{\"ok\":true}");
    return rc;
}

static void free_dest(void *p)
{
    if (p)
        memset(p, 0, sizeof(cloud_dest));
    free(p);
}

int dest_test_submit(const jval *o, char *err, size_t cap)
{
    cloud_dest *d = calloc(1, sizeof(cloud_dest));
    if (!d)
        return -1;
    if (dests_from_json(o, d, err, cap) != 0) {
        free_dest(d);
        return -2;
    }
    return jobs_submit_key("cloud.test", NULL, LANE_CLOUD, test_job, d, free_dest);
}

int dests_save(const jval *arr, char *err, size_t cap)
{
    cloud_dest old[DEST_MAX], now;
    int n = dests_load(old, DEST_MAX, 0);
    if (dests_replace(arr, err, cap) != 0)
        return -1;
    for (int i = 0; i < n; i++)
        if (strcmp(old[i].id, "gdrive") != 0 &&
            (dests_get(old[i].id, &now, 0) != 0 || strcmp(old[i].host, now.host) != 0 || old[i].port != now.port ||
             strcmp(old[i].share, now.share) != 0 || strcmp(old[i].path, now.path) != 0))
            saves_state_forget(old[i].id);
    return 0;
}

int link_submit(void)
{
    return submit_on("cloud.link", LANE_LINK, 0, link_job, mkarg("", "", "", 0, 0));
}

static void cancel_link(void)
{
    int id = jobs_active("cloud.link");
    if (id)
        jobs_cancel(id);
}

int link_code_submit(const char *code)
{
    size_t n = code ? strlen(code) : 0;
    if (n == 0 || n > 512)
        return -2;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)code[i] <= 0x20 || (unsigned char)code[i] >= 0x7f)
            return -2;
    char *arg = strdup(code);
    if (!arg)
        return -1;
    pthread_mutex_lock(&g_lock);
    int fresh = strcmp(g_link_code, code) != 0;
    str_copy(g_link_code, sizeof(g_link_code), code);
    pthread_mutex_unlock(&g_lock);
    if (fresh)
        cancel_link();
    return jobs_submit_key("cloud.link", n < 200 ? code : code + n - 200, LANE_LINK, link_code_job, arg, free);
}

int unlink_submit(void)
{
    cancel_link();
    return submit_on("cloud.unlink", LANE_CLOUD, 0, unlink_job, mkarg("", "", "", 0, 0));
}

int saves_scan_submit(void)
{
    return jobs_submit("saves.scan", LANE_LOCAL, scan_job, NULL, NULL);
}

void cloud_status_json(sbuf *b)
{
    ps5t_config c;
    config_get(&c);
    const cloud_provider *p = cloud_get("gdrive");
    int configured = p && p->is_configured();
    int linked = p && p->is_linked();
    int relink = p && p->needs_relink && p->needs_relink();
    int phone = p && p->phone_link && p->phone_link();
    pthread_mutex_lock(&g_lock);
    recent_load_locked();
    int64_t last = g_last_run;
    if (g_nrecent > 0 && g_recent[0].when > last)
        last = g_recent[0].when;
    sb_puts(b, "{\"provider\":");
    sb_json_str(b, p ? p->id : "");
    sb_printf(b, ",\"phone_signin\":%s", phone ? "true" : "false");
    sb_printf(b, ",\"configured\":%s,\"linked\":%s,\"relink\":%s,\"enabled\":%s,\"interval_min\":%d,\"keep_versions\":%d",
              configured ? "true" : "false", linked ? "true" : "false", relink ? "true" : "false",
              c.backup_enabled ? "true" : "false", c.backup_interval_min, c.keep_versions);
    sb_printf(b, ",\"next_due\":%lld,\"last_run\":%lld,\"last_error\":", (long long)(c.backup_enabled ? g_next_due_wall : 0),
              (long long)last);
    sb_json_str(b, g_last_error);
    sb_printf(b, ",\"failing_since\":%lld,\"pending\":%d,\"link\":", (long long)g_failing_since, g_npending);
    link_state_json(&g_link, b);
    sb_puts(b, ",\"providers\":[");
    for (int i = 0; i < cloud_count(); i++) {
        if (i)
            sb_putc(b, ',');
        sb_puts(b, "{\"id\":");
        sb_json_str(b, cloud_at(i)->id);
        sb_puts(b, ",\"name\":");
        sb_json_str(b, cloud_at(i)->name_key);
        sb_printf(b, ",\"port\":%d}", cloud_at(i)->default_port);
    }
    sb_puts(b, "],\"destinations\":");
    pthread_mutex_unlock(&g_lock);
    dests_json(b);
    sb_puts(b, "}");
}

static int pending_ready(void)
{
    char keys[MAX_PENDING][32];
    pthread_mutex_lock(&g_lock);
    int n = g_npending;
    memcpy(keys, g_pending, sizeof(keys));
    pthread_mutex_unlock(&g_lock);
    for (int i = 0; i < n; i++) {
        const char *slash = strchr(keys[i], '/');
        if (slash && !saves_title_busy(slash + 1))
            return 1;
    }
    return 0;
}

static void *sched_thread(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&g_lock);
    recent_load_locked();
    due_in_locked(120);
    while (g_sched_running) {
        cond_wait_ms(&g_cond, &g_lock, 30000);
        if (!g_sched_running)
            break;
        pthread_mutex_unlock(&g_lock);
        ps5t_config c;
        config_get(&c);
        cloud_dest ds[DEST_MAX];
        int ready = c.backup_enabled && dests_load(ds, DEST_MAX, 0) > 0;
        int64_t now = now_mono();
        pthread_mutex_lock(&g_lock);
        int due = ready && now >= g_next_due;
        int rested = now >= g_catch_up_after;
        int interval = c.backup_interval_min;
        if (due)
            due_in_locked((int64_t)interval * 60);
        pthread_mutex_unlock(&g_lock);
        int catch_up = ready && rested && !due && pending_ready();
        if ((due || catch_up) && !jobs_active("backup"))
            submit("backup", backup_job, mkarg("", "", "", 0, 1));
        pthread_mutex_lock(&g_lock);
    }
    pthread_mutex_unlock(&g_lock);
    return NULL;
}

void backup_clean_temp(void)
{
    char dir[PS5T_PATH_MAX], path[PS5T_PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/tmp", ps5t_data_dir());
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d)) != NULL)
        if (str_ends_with(e->d_name, ".tar") && snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) < (int)sizeof(path))
            unlink(path);
    if (d)
        closedir(d);
}

int backup_start_scheduler(void)
{
    pthread_mutex_lock(&g_lock);
    int rc = 0;
    if (!g_sched_running) {
        g_sched_running = 1;
        cond_init_mono(&g_cond);
        rc = thread_spawn(&g_sched, PS5T_STACK_SMALL, sched_thread, NULL);
        if (rc != 0)
            g_sched_running = 0;
    }
    pthread_mutex_unlock(&g_lock);
    return rc;
}

void backup_stop_scheduler(void)
{
    pthread_mutex_lock(&g_lock);
    int was = g_sched_running;
    g_sched_running = 0;
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
    if (was)
        pthread_join(g_sched, NULL);
}
