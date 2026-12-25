#include "moves.h"
#include "backup.h"
#include "games.h"
#include "pkg.h"
#include "../cloud/dests.h"
#include "../core/changes.h"
#include "../core/fspolicy.h"
#include "../core/jobs.h"
#include "../core/json.h"
#include "../core/log.h"
#include "../core/sha256.h"
#include "../platform/platform.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PCS 8
#define PC_GONE_MS 45000
#define PC_SLOW_MS 15000
#define PC_LOST_MS 180000
#define POLL_MS 20000
#define OFFER_MS 4000
#define FILES_MAX 200000
#define DEPTH_MAX 32
#define MANIFEST_MAX (64 * 1024 * 1024)
#define GAME_KEY 96
#define HOMEBREW "/data/homebrew"
#define PART ".ps5t-part"

typedef struct {
    char id[40];
    char name[64];
    char os[16];
    char *games;
    int64_t seen_ms;
    int task;
    int heard;
    int64_t offered_ms;
    char *body;
    int state;
    int64_t done;
    int64_t rate;
    int64_t report_ms;
    char digest[65];
    char error[64];
} pc_entry;

typedef struct {
    char *path;
    char *rel;
    int64_t size;
} move_file;

typedef struct {
    move_file *v;
    int n;
    int cap;
    int64_t bytes;
} file_list;

typedef struct {
    char pc[40];
    char title[16];
    char key[GAME_KEY];
    char folder[64];
    int remove;
} move_arg;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond;
static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static pc_entry g_pcs[PCS];
static int g_task;
static int g_stopping;

enum { T_WORKING, T_DONE, T_FAILED, T_KEEP, T_DROP };

static void cond_setup(void)
{
    cond_init_mono(&g_cond);
}

static void lock(void)
{
    pthread_once(&g_once, cond_setup);
    pthread_mutex_lock(&g_lock);
}

static void unlock(void)
{
    pthread_mutex_unlock(&g_lock);
}

static pc_entry *find_pc(const char *id)
{
    for (int i = 0; i < PCS; i++)
        if (g_pcs[i].id[0] && strcmp(g_pcs[i].id, id) == 0)
            return &g_pcs[i];
    return NULL;
}

static int pc_id_ok(const char *id)
{
    size_t n = strlen(id);
    if (n < 16 || n >= sizeof(g_pcs[0].id))
        return 0;
    for (const char *p = id; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-'))
            return 0;
    return 1;
}

static void json_out(sbuf *b, const jval *v)
{
    if (!v || v->t == J_NULL) {
        sb_puts(b, "null");
    } else if (v->t == J_STR) {
        sb_json_str(b, v->s);
    } else if (v->t == J_NUM) {
        sb_printf(b, "%.0f", v->n);
    } else if (v->t == J_BOOL) {
        sb_puts(b, v->b ? "true" : "false");
    } else {
        int arr = v->t == J_ARR;
        sb_putc(b, arr ? '[' : '{');
        for (jval *c = v->child; c; c = c->next) {
            if (c != v->child)
                sb_putc(b, ',');
            if (!arr) {
                sb_json_str(b, c->key);
                sb_putc(b, ':');
            }
            json_out(b, c);
        }
        sb_putc(b, arr ? ']' : '}');
    }
}

static jval *body(http_ctx *c)
{
    jval *o = json_parse(c->body ? c->body : "", c->body_len);
    if (!o)
        http_error(c, 400, "error.bad_request");
    return o;
}

static void ok(http_ctx *c)
{
    http_send(c, 200, "application/json", "{\"ok\":true}", 11, "Cache-Control: no-store\r\n");
}

void h_pc_hello(http_ctx *c)
{
    jval *o = body(c);
    if (!o)
        return;
    const char *id = json_str(o, "id", "");
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "\"folders\":");
    json_out(&b, json_get(o, "folders"));
    sb_puts(&b, ",\"games\":");
    json_out(&b, json_get(o, "games"));
    if (!pc_id_ok(id) || b.oom) {
        sb_free(&b);
        json_free(o);
        http_error(c, 400, "error.bad_request");
        return;
    }
    int64_t now = now_mono_ms();
    lock();
    pc_entry *p = find_pc(id);
    for (int i = 0; i < PCS && !p; i++)
        if (!g_pcs[i].id[0] || (!g_pcs[i].task && now - g_pcs[i].seen_ms > PC_GONE_MS))
            p = &g_pcs[i];
    int moved = 0;
    if (p) {
        char *text = sb_steal(&b);
        if (strcmp(p->id, id) != 0) {
            free(p->games);
            free(p->body);
            memset(p, 0, sizeof(*p));
        }
        moved = !p->games || strcmp(p->games, text) != 0 || now - p->seen_ms > PC_GONE_MS;
        free(p->games);
        p->games = text;
        str_copy(p->id, sizeof(p->id), id);
        str_copy_utf8(p->name, sizeof(p->name), json_str(o, "name", "PC"));
        str_copy_utf8(p->os, sizeof(p->os), json_str(o, "os", ""));
        p->seen_ms = now;
    }
    unlock();
    json_free(o);
    sb_free(&b);
    if (moved)
        changes_bump(CH_GAMES);
    if (p)
        ok(c);
    else
        http_error(c, 503, "error.busy");
}

void h_pc_poll(http_ctx *c)
{
    char id[40] = "";
    http_query(c, "id", id, sizeof(id));
    int64_t until = now_mono_ms() + POLL_MS;
    sbuf b;
    sb_init(&b);
    lock();
    pc_entry *p = find_pc(id);
    while (p && !g_stopping) {
        int64_t now = now_mono_ms();
        p->seen_ms = now;
        if (p->task && !p->heard && now - p->offered_ms > OFFER_MS) {
            p->offered_ms = now;
            sb_printf(&b, "{\"task\":%d,%s}", p->task, p->body);
            break;
        }
        if (now >= until)
            break;
        cond_wait_ms(&g_cond, &g_lock, until - now < 1000 ? until - now : 1000);
        p = find_pc(id);
    }
    unlock();
    if (!p) {
        sb_free(&b);
        http_error(c, 404, "error.not_found");
        return;
    }
    if (!b.len)
        sb_puts(&b, "{\"wait\":true}");
    http_json(c, 200, &b);
    sb_free(&b);
}

void h_pc_report(http_ctx *c)
{
    jval *o = body(c);
    if (!o)
        return;
    const char *state = json_str(o, "state", "");
    int answer = -1;
    lock();
    pc_entry *p = find_pc(json_str(o, "id", ""));
    if (p && p->task && p->task == (int)json_num(o, "task", 0)) {
        p->heard = 1;
        p->seen_ms = p->report_ms = now_mono_ms();
        p->done = (int64_t)json_num(o, "done", (double)p->done);
        p->rate = (int64_t)json_num(o, "rate", 0);
        if (p->state == T_WORKING && strcmp(state, "done") == 0) {
            str_copy(p->digest, sizeof(p->digest), json_str(o, "digest", ""));
            p->state = T_DONE;
        } else if (p->state == T_WORKING && strcmp(state, "failed") == 0) {
            str_copy(p->error, sizeof(p->error), json_str(o, "error", ""));
            p->state = T_FAILED;
        }
        answer = p->state;
        pthread_cond_broadcast(&g_cond);
    }
    unlock();
    json_free(o);
    const char *text = answer == T_KEEP ? "{\"next\":\"keep\"}" : answer == T_WORKING || answer == T_DONE ? "{\"next\":\"wait\"}" : "{\"next\":\"drop\"}";
    http_send(c, 200, "application/json", text, strlen(text), "Cache-Control: no-store\r\n");
}

void h_pc_list(http_ctx *c)
{
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "{\"pcs\":[");
    int64_t now = now_mono_ms();
    int first = 1;
    lock();
    for (int i = 0; i < PCS; i++) {
        pc_entry *p = &g_pcs[i];
        if (!p->id[0] || now - p->seen_ms > PC_GONE_MS)
            continue;
        if (!first)
            sb_putc(&b, ',');
        first = 0;
        sb_puts(&b, "{\"id\":");
        sb_json_str(&b, p->id);
        sb_puts(&b, ",\"name\":");
        sb_json_str(&b, p->name);
        sb_puts(&b, ",\"os\":");
        sb_json_str(&b, p->os);
        sb_printf(&b, ",\"busy\":%s,%s}", p->task ? "true" : "false", p->games);
    }
    unlock();
    sb_puts(&b, "]}");
    http_json(c, 200, &b);
    sb_free(&b);
}

static int give_task(const char *pc, sbuf *text)
{
    char *own = text->oom ? NULL : sb_steal(text);
    int id = 0;
    lock();
    pc_entry *p = own ? find_pc(pc) : NULL;
    if (p && now_mono_ms() - p->seen_ms < PC_GONE_MS && !p->task) {
        if (!g_task)
            g_task = (int)(now_unix() & 0x3fffffff);
        id = p->task = ++g_task;
        p->heard = 0;
        p->offered_ms = -OFFER_MS - 1;
        free(p->body);
        p->body = own;
        own = NULL;
        p->state = T_WORKING;
        p->done = p->rate = 0;
        p->digest[0] = p->error[0] = 0;
        p->report_ms = now_mono_ms();
        pthread_cond_broadcast(&g_cond);
    }
    unlock();
    free(own);
    return id;
}

static void end_task(const char *pc, int task)
{
    lock();
    pc_entry *p = find_pc(pc);
    if (p && p->task == task) {
        p->task = 0;
        free(p->body);
        p->body = NULL;
    }
    unlock();
}

static void set_task(const char *pc, int task, int state)
{
    lock();
    pc_entry *p = find_pc(pc);
    if (p && p->task == task)
        p->state = state;
    unlock();
}

static const char *pc_error(const char *e)
{
    return strcmp(e, "space") == 0 ? "error.move_pc_space" : strcmp(e, "exists") == 0 ? "error.move_pc_exists" : strcmp(e, "write") == 0 ? "error.move_pc_write" : "error.move_pc_failed";
}

const char *moves_kind_name(int kind)
{
    static const char *const names[] = {"", "package", "folder", "image"};
    return names[kind];
}

static int link_target(const char *app, const char *name, char *out, size_t cap)
{
    char path[PS5T_PATH_MAX], *text = NULL;
    size_t len = 0;
    if (snprintf(path, sizeof(path), "%s/%s", app, name) >= (int)sizeof(path) || fs_read_all(path, &text, &len, PS5T_PATH_MAX - 1) != 0)
        return -1;
    while (len && (text[len - 1] == '\n' || text[len - 1] == '\r' || text[len - 1] == ' '))
        text[--len] = 0;
    int fine = text[0] == '/' && !strstr(text, "/../") && ps5t_path(out, cap, "%s", text) == 0;
    free(text);
    return fine ? 0 : -1;
}

int moves_kind(const char *title, const char *app, char *source, size_t cap)
{
    if (strcmp(title, PLAT_TILE_ID) == 0)
        return MOVE_NONE;
    char path[PS5T_PATH_MAX], root[PS5T_PATH_MAX];
    snprintf(path, sizeof(path), "%s/app.pkg", app);
    if (fs_is_file(path)) {
        str_copy(source, cap, app);
        return MOVE_PACKAGE;
    }
    ps5t_path(root, sizeof(root), HOMEBREW "/");
    if (link_target(app, "mount.lnk", source, cap) == 0 && strncmp(source, root, strlen(root)) == 0 && fs_is_dir(source))
        return MOVE_FOLDER;
    if (link_target(app, "mount_img.lnk", source, cap) == 0 && strncmp(source, root, strlen(root)) == 0 && fs_is_file(source))
        return MOVE_IMAGE;
    return MOVE_NONE;
}

static void files_free(file_list *l)
{
    for (int i = 0; i < l->n; i++) {
        free(l->v[i].path);
        free(l->v[i].rel);
    }
    free(l->v);
    memset(l, 0, sizeof(*l));
}

static int files_add(file_list *l, const char *path, const char *rel, int64_t size)
{
    if (l->n >= FILES_MAX)
        return -1;
    if (l->n == l->cap) {
        int cap = l->cap ? l->cap * 2 : 64;
        move_file *v = realloc(l->v, sizeof(*v) * (size_t)cap);
        if (!v)
            return -1;
        l->v = v;
        l->cap = cap;
    }
    move_file *f = &l->v[l->n];
    f->path = strdup(path);
    f->rel = strdup(rel);
    f->size = size;
    l->n++;
    l->bytes += size;
    return f->path && f->rel ? 0 : -1;
}

static int walk(file_list *l, const char *dir, const char *rel, const char *suffix, int depth)
{
    DIR *d = depth < DEPTH_MAX ? opendir(dir) : NULL;
    if (!d)
        return -1;
    struct dirent *e;
    int rc = 0;
    while (rc == 0 && (e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        char path[PS5T_PATH_MAX], sub[PS5T_PATH_MAX];
        struct stat st;
        if (snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) >= (int)sizeof(path) ||
            snprintf(sub, sizeof(sub), "%s%s%s", rel, rel[0] ? "/" : "", e->d_name) >= (int)sizeof(sub) || lstat(path, &st) != 0)
            rc = -1;
        else if (S_ISDIR(st.st_mode))
            rc = walk(l, path, sub, suffix, depth + 1);
        else if (!S_ISREG(st.st_mode))
            rc = suffix ? 0 : -1;
        else if (!suffix || str_ends_with(e->d_name, suffix))
            rc = files_add(l, path, sub, (int64_t)st.st_size);
    }
    closedir(d);
    return rc;
}

static int collect(int kind, const char *source, const char *title, file_list *l)
{
    if (kind == MOVE_IMAGE) {
        const char *base = strrchr(source, '/') + 1;
        return files_add(l, source, base, fs_size(source));
    }
    if (kind == MOVE_FOLDER)
        return walk(l, source, "", NULL, 0);
    if (walk(l, source, "", ".pkg", 0) != 0)
        return -1;
    static const char *const more[] = {"patch", "addcont"};
    char base[PS5T_PATH_MAX], dir[PS5T_PATH_MAX];
    str_copy(base, sizeof(base), source);
    char *cut = strstr(base, "/user/app/");
    if (!cut)
        return -1;
    *cut = 0;
    for (int i = 0; i < 2; i++) {
        snprintf(dir, sizeof(dir), "%s/user/%s/%s", base, more[i], title);
        if (fs_is_dir(dir) && walk(l, dir, more[i], ".pkg", 0) != 0)
            return -1;
    }
    return 0;
}

static int digest_files(job *j, const file_list *l, char out[65])
{
    sha256_ctx all;
    sha256_init(&all);
    size_t cap = 4 * 1024 * 1024;
    uint8_t *buf = malloc(cap), d[32];
    int64_t done = 0, at = now_mono_ms(), before = 0;
    int rc = buf ? 0 : -1;
    for (int i = 0; i < l->n && rc == 0; i++) {
        int fd = fs_open_regular(l->v[i].path, O_RDONLY | O_NOFOLLOW, 0);
        sha256_ctx one;
        sha256_init(&one);
        int64_t got = 0;
        ssize_t r = fd < 0 ? -1 : 1;
        while (r > 0 && !job_cancelled(j) && (r = read(fd, buf, cap)) > 0) {
            sha256_update(&one, buf, (size_t)r);
            got += r;
            done += r;
            int64_t now = now_mono_ms();
            if (now - at >= 500) {
                job_transfer(j, done, l->bytes, (done - before) * 1000 / (now - at));
                job_progress(j, l->bytes ? (int)(done * 100 / l->bytes) : 0, NULL, NULL);
                before = done;
                at = now;
            }
        }
        if (fd >= 0)
            close(fd);
        if (r < 0 || got != l->v[i].size || job_cancelled(j))
            rc = -1;
        sha256_final(&one, d);
        char hex[66];
        hex_encode(hex, d, 32);
        hex[64] = '\n';
        sha256_update(&all, hex, 65);
    }
    free(buf);
    sha256_final(&all, d);
    hex_encode(out, d, 32);
    return rc;
}

static const char *wait_pc(job *j, const char *pc, int task, int64_t total, const char *name)
{
    for (;;) {
        lock();
        pc_entry *p = find_pc(pc);
        int have = p && p->task == task;
        int state = have ? p->state : T_FAILED;
        int64_t done = have ? p->done : 0, rate = have ? p->rate : 0, quiet = have ? now_mono_ms() - p->report_ms : 0;
        char error[64];
        str_copy(error, sizeof(error), have ? p->error : "");
        if (state == T_WORKING && !g_stopping)
            cond_wait_ms(&g_cond, &g_lock, 500);
        unlock();
        if (g_stopping || job_cancelled(j))
            return "error.cancelled";
        if (state == T_DONE)
            return NULL;
        if (state == T_FAILED)
            return pc_error(error);
        if (quiet > PC_LOST_MS)
            return "error.move_pc_gone";
        job_transfer(j, done, total, quiet > PC_SLOW_MS ? 0 : rate);
        job_progress(j, total ? (int)(done * 100 / total) : 0, quiet > PC_SLOW_MS ? "job.move_waiting" : "job.move_copying", name);
    }
}

static const char *remove_game(int kind, const char *source, const char *title)
{
    if (plat_title_running(title))
        return "error.title_running";
    if (kind != MOVE_PACKAGE) {
        struct stat st;
        if (lstat(source, &st) != 0 || S_ISLNK(st.st_mode))
            return "error.delete_failed";
        if (S_ISDIR(st.st_mode) ? fs_remove_tree(source) != 0 : unlink(source) != 0)
            return "error.delete_failed";
    }
    return games_remove(title);
}

static void send_store(sbuf *b, const move_arg *a, const char *name, const char *version, int ps4, int kind, const char *source, const file_list *l)
{
    const char *base = strrchr(source, '/');
    sb_puts(b, "\"kind\":\"store\",\"folder\":");
    sb_json_str(b, a->folder);
    sb_puts(b, ",\"title\":");
    sb_json_str(b, a->title);
    sb_puts(b, ",\"name\":");
    sb_json_str(b, name);
    sb_puts(b, ",\"version\":");
    sb_json_str(b, version);
    sb_puts(b, ",\"source\":");
    sb_json_str(b, base ? base + 1 : "");
    sb_printf(b, ",\"type\":\"%s\",\"ps4\":%s,\"size\":%lld,\"files\":[", moves_kind_name(kind), ps4 ? "true" : "false", (long long)l->bytes);
    size_t cut = strlen(ps5t_root());
    for (int i = 0; i < l->n; i++) {
        sb_puts(b, i ? ",{\"path\":" : "{\"path\":");
        sb_json_str(b, l->v[i].path + cut);
        sb_puts(b, ",\"rel\":");
        sb_json_str(b, l->v[i].rel);
        sb_printf(b, ",\"size\":%lld}", (long long)l->v[i].size);
    }
    sb_putc(b, ']');
}

static int store_job(job *j, void *argp, sbuf *res, char *err, size_t cap)
{
    move_arg *a = argp;
    char app[PS5T_PATH_MAX], source[PS5T_PATH_MAX], name[128], version[32] = "", mine[65];
    int ps4 = 0, mounted = 0, task = 0;
    file_list l;
    memset(&l, 0, sizeof(l));
    const char *bad = NULL;
    int kind = games_locate(a->title, app, sizeof(app), name, sizeof(name), &ps4, &mounted) == 0 ? moves_kind(a->title, app, source, sizeof(source)) : MOVE_NONE;
    games_version(a->title, version, sizeof(version));
    job_progress(j, 0, "job.move_reading", name);
    if (kind == MOVE_NONE)
        bad = "error.move_unsupported";
    else if (plat_title_running(a->title))
        bad = "error.title_running";
    else if (a->remove && mounted)
        bad = "error.game_mounted";
    else if (collect(kind, source, a->title, &l) != 0 || !l.n || !l.bytes)
        bad = "error.move_unreadable";
    if (!bad) {
        sbuf b;
        sb_init(&b);
        send_store(&b, a, name, version, ps4, kind, source, &l);
        task = give_task(a->pc, &b);
        sb_free(&b);
        bad = task ? wait_pc(j, a->pc, task, l.bytes, name) : "error.move_pc_gone";
    }
    if (!bad) {
        job_progress(j, 0, "job.move_checking", name);
        char theirs[65];
        lock();
        pc_entry *p = find_pc(a->pc);
        str_copy(theirs, sizeof(theirs), p ? p->digest : "");
        unlock();
        if (digest_files(j, &l, mine) != 0)
            bad = job_cancelled(j) ? "error.cancelled" : "error.move_unreadable";
        else if (strcmp(mine, theirs) != 0)
            bad = "error.move_mismatch";
    }
    if (task) {
        set_task(a->pc, task, bad ? T_DROP : T_KEEP);
        int64_t until = now_mono_ms() + PC_GONE_MS;
        int settled = 0;
        while (!bad && !settled && now_mono_ms() < until && !g_stopping) {
            lock();
            pc_entry *p = find_pc(a->pc);
            settled = p && p->task == task && p->state == T_KEEP && p->done < 0;
            if (!settled)
                cond_wait_ms(&g_cond, &g_lock, 500);
            unlock();
        }
        if (!bad && !settled)
            bad = "error.move_pc_gone";
        if (bad)
            sleep_ms(1500);
        end_task(a->pc, task);
    }
    log_msg("store %s: %d files, %lld bytes, %s", a->title, l.n, (long long)l.bytes, bad ? bad : "verified");
    if (!bad && a->remove) {
        job_progress(j, 100, "job.move_freeing", name);
        bad = remove_game(kind, source, a->title);
        log_msg("free %s: %s", a->title, bad ? bad : "removed");
    }
    int64_t bytes = l.bytes;
    files_free(&l);
    if (bad) {
        str_copy(err, cap, bad);
        return -1;
    }
    job_transfer(j, bytes, bytes, 0);
    sb_printf(res, "{\"ok\":true,\"bytes\":%lld,\"removed\":%s,\"name\":", (long long)bytes, a->remove ? "true" : "false");
    sb_json_str(res, name);
    sb_putc(res, '}');
    return 0;
}

static pkg_session *serve(const char *pc, const char *key, const char *what, const char *rel, int64_t size, int *task)
{
    pkg_session *s = pkg_relay_open(rel, size);
    if (!s)
        return NULL;
    sbuf b;
    sb_init(&b);
    sb_printf(&b, "\"kind\":\"serve\",\"session\":%d,\"what\":\"%s\",\"key\":", pkg_relay_id(s), what);
    sb_json_str(&b, key);
    sb_puts(&b, ",\"file\":");
    sb_json_str(&b, rel);
    *task = give_task(pc, &b);
    sb_free(&b);
    if (!*task) {
        pkg_relay_close(s);
        return NULL;
    }
    return s;
}

static void unserve(const char *pc, pkg_session *s, int task)
{
    if (!s)
        return;
    pkg_relay_close(s);
    end_task(pc, task);
}

static int rel_ok(const char *rel)
{
    if (!rel[0] || rel[0] == '/' || strlen(rel) > 900 || strchr(rel, '\\'))
        return 0;
    for (const char *p = rel; *p;) {
        size_t n = strcspn(p, "/");
        if (!n || (n == 1 && p[0] == '.') || (n == 2 && p[0] == '.' && p[1] == '.'))
            return 0;
        p += n;
        if (*p == '/' && !*++p)
            return 0;
    }
    return 1;
}

static int make_parent(const char *root, const char *path)
{
    char dir[PS5T_PATH_MAX];
    str_copy(dir, sizeof(dir), path);
    *strrchr(dir, '/') = 0;
    return strlen(dir) >= strlen(root) ? fs_mkdirs(dir, 0777) : -1;
}

static const char *save_files(job *j, pkg_session *s, const jval *files, const char *part, int single, int64_t total, const char *name)
{
    size_t cap = 1024 * 1024;
    char *buf = malloc(cap);
    if (!buf)
        return "error.out_of_memory";
    const char *bad = NULL;
    int64_t at = 0, mark = now_mono_ms(), before = 0;
    for (const jval *f = files->child; f && !bad; f = f->next) {
        const char *rel = json_str(f, "rel", "");
        int64_t size = (int64_t)json_num(f, "size", -1), left = size;
        char path[PS5T_PATH_MAX];
        if (!rel_ok(rel) || size < 0 || at + size > total || (single ? snprintf(path, sizeof(path), "%s", part) : snprintf(path, sizeof(path), "%s/%s", part, rel)) >= (int)sizeof(path)) {
            bad = "error.move_manifest";
            break;
        }
        int fd = single || make_parent(part, path) == 0 ? open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0777) : -1;
        if (fd < 0)
            bad = "error.write_failed";
        sha256_ctx h;
        sha256_init(&h);
        while (!bad && left > 0) {
            size_t n = left < (int64_t)cap ? (size_t)left : cap;
            if (job_cancelled(j))
                bad = "error.cancelled";
            else if (pkg_relay_read(s, at, buf, n) != 0)
                bad = "error.move_pc_gone";
            else if (write(fd, buf, n) != (ssize_t)n)
                bad = errno == ENOSPC ? "error.no_space" : "error.write_failed";
            if (bad)
                break;
            sha256_update(&h, buf, n);
            at += (int64_t)n;
            left -= (int64_t)n;
            int64_t now = now_mono_ms();
            if (now - mark >= 1000) {
                job_transfer(j, at, total, (at - before) * 1000 / (now - mark));
                job_progress(j, (int)(at * 100 / total), "job.move_returning", name);
                before = at;
                mark = now;
            }
        }
        if (fd >= 0 && (fsync(fd) != 0) + (close(fd) != 0) && !bad)
            bad = "error.write_failed";
        uint8_t d[32];
        char hex[65];
        sha256_final(&h, d);
        hex_encode(hex, d, 32);
        if (!bad && strcmp(hex, json_str(f, "sha256", "")) != 0)
            bad = "error.move_mismatch";
    }
    free(buf);
    return bad;
}

static const char *fetch_files(job *j, const move_arg *a, const jval *m, int64_t total, const char *name)
{
    const char *source = json_str(m, "source", "");
    const jval *files = json_get(m, "files");
    int single = strcmp(json_str(m, "type", ""), "image") == 0;
    char dst[PS5T_PATH_MAX], part[PS5T_PATH_MAX], home[PS5T_PATH_MAX];
    if (!is_file_name(source) || source[0] == '.' || (single && files->child->next))
        return "error.move_manifest";
    ps5t_path(home, sizeof(home), HOMEBREW);
    ps5t_path(dst, sizeof(dst), HOMEBREW "/%s", source);
    ps5t_path(part, sizeof(part), HOMEBREW "/%s" PART, source);
    struct stat st;
    if (lstat(dst, &st) == 0)
        return "error.exists";
    if (!fs_space_ok(home, (uint64_t)total, fsp_space_margin(HOMEBREW)))
        return "error.no_space";
    if (lstat(part, &st) == 0 && (S_ISDIR(st.st_mode) ? fs_remove_tree(part) : unlink(part)) != 0)
        return "error.write_failed";
    if (!single && mkdir(part, 0777) != 0)
        return "error.write_failed";
    int task = 0;
    pkg_session *s = serve(a->pc, a->key, "all", "", total, &task);
    const char *bad = s ? save_files(j, s, files, part, single, total, name) : "error.move_pc_gone";
    unserve(a->pc, s, task);
    if (!bad && rename(part, dst) != 0)
        bad = "error.write_failed";
    if (bad && (single ? unlink(part) : fs_remove_tree(part)) != 0)
        log_msg("could not clean up %s", part);
    if (!bad)
        fs_sync_parent(dst);
    return bad;
}

static int package_rank(const char *rel)
{
    return strncmp(rel, "patch/", 6) == 0 ? 1 : strncmp(rel, "addcont/", 8) == 0 ? 2 : 0;
}

static const char *fetch_packages(job *j, const move_arg *a, const jval *files, int64_t total)
{
    int64_t before = 0;
    const char *bad = NULL;
    for (int rank = 0; rank < 3; rank++)
        for (const jval *f = files->child; f && !bad; f = f->next) {
            const char *rel = json_str(f, "rel", "");
            int64_t size = (int64_t)json_num(f, "size", -1);
            if (!rel_ok(rel) || size <= 0)
                return "error.move_manifest";
            if (package_rank(rel) != rank)
                continue;
            int task = 0;
            pkg_session *s = serve(a->pc, a->key, "file", rel, size, &task);
            bad = s ? pkg_relay_install(j, s, before, total) : "error.move_pc_gone";
            unserve(a->pc, s, task);
            before += size;
        }
    return bad;
}

static int fetch_job(job *j, void *argp, sbuf *res, char *err, size_t cap)
{
    move_arg *a = argp;
    const char *bad = NULL;
    char name[128] = "";
    int64_t length = 0, size = 0;
    int loose = 0, tile = 1;
    lock();
    pc_entry *p = find_pc(a->pc);
    if (p) {
        sbuf b;
        sb_init(&b);
        sb_printf(&b, "{%s}", p->games);
        jval *o = json_parse(b.p ? b.p : "", b.len);
        const jval *games = json_get(o, "games");
        for (const jval *g = games ? games->child : NULL; g; g = g->next)
            if (strcmp(json_str(g, "key", ""), a->key) == 0) {
                length = (int64_t)json_num(g, "manifest", 0);
                size = (int64_t)json_num(g, "size", 0);
                loose = strcmp(json_str(g, "type", ""), "file") == 0;
                str_copy_utf8(name, sizeof(name), json_str(g, "name", ""));
            }
        json_free(o);
        sb_free(&b);
    }
    unlock();
    job_progress(j, 0, "job.move_reading", name);
    if (!name[0] || size <= 0 || length < 0 || length > MANIFEST_MAX) {
        bad = p ? "error.not_found" : "error.move_pc_gone";
    } else if (loose) {
        int task = 0;
        pkg_session *s = serve(a->pc, a->key, "file", "", size, &task);
        bad = s ? pkg_relay_install(j, s, 0, size) : "error.move_pc_gone";
        unserve(a->pc, s, task);
    } else {
        int task = 0;
        char *text = malloc((size_t)length + 1);
        pkg_session *s = text ? serve(a->pc, a->key, "manifest", "", length, &task) : NULL;
        if (!s || pkg_relay_read(s, 0, text, (size_t)length) != 0)
            bad = "error.move_pc_gone";
        unserve(a->pc, s, task);
        jval *m = bad ? NULL : json_parse(text, (size_t)length);
        free(text);
        const jval *files = json_get(m, "files");
        const char *title = json_str(m, "title", ""), *type = json_str(m, "type", "");
        int64_t total = 0;
        for (const jval *f = files && files->t == J_ARR ? files->child : NULL; f; f = f->next)
            total += (int64_t)json_num(f, "size", 0);
        if (!bad && (!m || !files || files->t != J_ARR || !files->child || !is_title_id(title) || total <= 0))
            bad = "error.move_manifest";
        if (!bad && plat_title_running(title))
            bad = "error.title_running";
        if (!bad)
            bad = strcmp(type, "package") == 0 ? fetch_packages(j, a, files, total)
                  : strcmp(type, "folder") == 0 || strcmp(type, "image") == 0 ? fetch_files(j, a, m, total, name)
                                                                              : "error.move_manifest";
        if (!bad) {
            char app[PS5T_PATH_MAX];
            ps5t_path(app, sizeof(app), "/user/app/%s", title);
            tile = fs_is_dir(app);
        }
        size = total;
        log_msg("fetch %s (%s): %s", title, type, bad ? bad : "done");
        json_free(m);
    }
    if (bad) {
        str_copy(err, cap, job_cancelled(j) ? "error.cancelled" : bad);
        return -1;
    }
    job_transfer(j, size, size, 0);
    sb_printf(res, "{\"ok\":true,\"tile\":%s,\"name\":", tile ? "true" : "false");
    sb_json_str(res, name);
    sb_putc(res, '}');
    return 0;
}

static void submit(http_ctx *c, int store)
{
    jval *o = body(c);
    if (!o)
        return;
    move_arg *a = calloc(1, sizeof(*a));
    int id = -1;
    if (a) {
        str_copy(a->pc, sizeof(a->pc), json_str(o, "pc", ""));
        str_copy(a->title, sizeof(a->title), json_str(o, "title", ""));
        str_copy(a->key, sizeof(a->key), json_str(o, "key", ""));
        str_copy_utf8(a->folder, sizeof(a->folder), json_str(o, "folder", ""));
        a->remove = json_bool(o, "remove", 0);
        if (!pc_id_ok(a->pc) || (store ? !is_title_id(a->title) : !a->key[0])) {
            free(a);
            id = -2;
        } else {
            cloud_dest dests[DEST_MAX];
            if (store && a->remove && dests_enabled(dests, DEST_MAX) > 0)
                backup_submit(NULL, a->title, 0);
            id = jobs_submit_key(store ? "games.store" : "games.fetch", store ? a->title : a->key, LANE_MOVE, store ? store_job : fetch_job, a, free);
        }
    }
    json_free(o);
    if (id < 0) {
        http_error(c, id == -2 ? 400 : 503, id == -2 ? "error.bad_request" : "error.busy");
        return;
    }
    sbuf b;
    sb_init(&b);
    sb_printf(&b, "{\"ok\":true,\"job\":%d}", id);
    http_json(c, 202, &b);
    sb_free(&b);
}

void h_move_store(http_ctx *c)
{
    submit(c, 1);
}

void h_move_fetch(http_ctx *c)
{
    submit(c, 0);
}

void moves_stop(void)
{
    lock();
    g_stopping = 1;
    pthread_cond_broadcast(&g_cond);
    unlock();
}
