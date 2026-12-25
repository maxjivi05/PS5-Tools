#include "savedata.h"
#include "../core/config.h"
#include "../core/json.h"
#include "../core/log.h"
#include "../core/sha256.h"
#include "../core/tar.h"
#include "games.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *const ROOTS[] = {"savedata_prospero", "savedata_prospero_meta", "savedata"};
#define NROOTS 3
#define PS4_ROOT 2
#define SAVE_SPACE_MARGIN (512ull << 20)
#define SAFETY_KEEP 5
#define SAVE_MAX_DEPTH 64

static pthread_mutex_t g_state_lock = PTHREAD_MUTEX_INITIALIZER;

static save_title *find_or_add(save_title *out, int *n, int max, const char *tid)
{
    for (int i = 0; i < *n; i++)
        if (strcmp(out[i].title, tid) == 0)
            return &out[i];
    if (*n >= max)
        return NULL;
    save_title *t = &out[(*n)++];
    memset(t, 0, sizeof(*t));
    str_copy(t->title, sizeof(t->title), tid);
    return t;
}

static int save_rename(const char *from, const char *to)
{
    for (int i = 0;; i++) {
        if (fs_rename(from, to) == 0)
            return 0;
        if (i >= 10 || (errno != EBUSY && errno != EPERM && errno != EAGAIN))
            return -1;
        sleep_ms(300);
    }
}

typedef struct {
    sha256_ctx sha;
    int64_t size;
    int64_t files;
    int64_t mtime;
    int content;
    int failed;
    unsigned char *buf;
} walk_acc;

static int file_digest(const char *path, unsigned char *buf, char *hex)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    sha256_ctx c;
    sha256_init(&c);
    ssize_t r;
    while ((r = read(fd, buf, 65536)) > 0)
        sha256_update(&c, buf, (size_t)r);
    close(fd);
    if (r < 0)
        return -1;
    uint8_t dg[32];
    sha256_final(&c, dg);
    hex_encode(hex, dg, 32);
    return 0;
}

static void walk_files(const char *base, const char *rel, walk_acc *acc, int depth)
{
    if (depth > SAVE_MAX_DEPTH)
        return;
    char full[PS5T_PATH_MAX];
    if (snprintf(full, sizeof(full), "%s/%s", base, rel) >= (int)sizeof(full))
        return;
    DIR *d = opendir(full);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        char crel[PS5T_PATH_MAX], cfull[PS5T_PATH_MAX];
        if (snprintf(crel, sizeof(crel), "%s/%s", rel, e->d_name) >= (int)sizeof(crel))
            continue;
        snprintf(cfull, sizeof(cfull), "%s/%s", base, crel);
        struct stat st;
        if (lstat(cfull, &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode)) {
            walk_files(base, crel, acc, depth + 1);
        } else if (S_ISREG(st.st_mode)) {
            char line[PS5T_PATH_MAX + 96], hex[65];
            int n;
            if (acc->content) {
                if (file_digest(cfull, acc->buf, hex) != 0)
                    acc->failed = 1;
                n = snprintf(line, sizeof(line), "%s|%lld|%s\n", crel, (long long)st.st_size, hex);
            } else {
                n = snprintf(line, sizeof(line), "%s|%lld|%lld\n", crel, (long long)st.st_size, (long long)st.st_mtime);
            }
            if (n > 0)
                sha256_update(&acc->sha, line, (size_t)n);
            acc->size += st.st_size;
            acc->files++;
            if (st.st_mtime > acc->mtime)
                acc->mtime = st.st_mtime;
        }
    }
    closedir(d);
}

static void find_titles(const char *base, const char *rel, int depth, int root_idx, save_title *out, int *n, int max)
{
    char full[PS5T_PATH_MAX];
    if (snprintf(full, sizeof(full), "%s/%s", base, rel) >= (int)sizeof(full))
        return;
    DIR *d = opendir(full);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.')
            continue;
        char crel[PS5T_PATH_MAX], cfull[PS5T_PATH_MAX];
        if (snprintf(crel, sizeof(crel), "%s/%s", rel, e->d_name) >= (int)sizeof(crel))
            continue;
        snprintf(cfull, sizeof(cfull), "%s/%s", base, crel);
        if (!fs_is_dir(cfull))
            continue;
        if (is_title_id(e->d_name)) {
            save_title *t = find_or_add(out, n, max, e->d_name);
            if (t && t->nrels < SAVE_MAX_RELS && strlen(crel) < sizeof(t->rels[0])) {
                str_copy(t->rels[t->nrels++], sizeof(t->rels[0]), crel);
                if (root_idx == PS4_ROOT)
                    t->ps4 = 1;
            }
        } else if (depth < 2) {
            find_titles(base, crel, depth + 1, root_idx, out, n, max);
        }
    }
    closedir(d);
}

static int cmp_title(const void *a, const void *b)
{
    return strcmp(((const save_title *)a)->title, ((const save_title *)b)->title);
}

int saves_is_homebrew_hex(const char *hex)
{
    return hex && strcmp(hex, SAVE_HOMEBREW_USER) == 0;
}

int saves_is_homebrew(const plat_user *u)
{
    return u && saves_is_homebrew_hex(u->hex);
}

void saves_homebrew_user(plat_user *u)
{
    memset(u, 0, sizeof(*u));
    str_copy(u->hex, sizeof(u->hex), SAVE_HOMEBREW_USER);
    str_copy(u->name, sizeof(u->name), SAVE_HOMEBREW_NAME);
}

int saves_homebrew_name_ok(const char *name)
{
    size_t n = name ? strlen(name) : 0;
    if (n == 0 || n >= SAVE_TITLE_MAX || name[0] == '.')
        return 0;
    for (const unsigned char *p = (const unsigned char *)name; *p; p++)
        if (*p < 0x20 || *p == 0x7f || *p == '/' || *p == '\\')
            return 0;
    return 1;
}

static void homebrew_root(char *out, size_t cap)
{
    ps5t_path(out, cap, "/data/homebrew");
}

static void user_home(const plat_user *u, char *out, size_t cap)
{
    if (saves_is_homebrew(u))
        homebrew_root(out, cap);
    else
        ps5t_path(out, cap, "/user/home/%s", u->hex);
}

static int retail_dump(const char *dir)
{
    char path[PS5T_PATH_MAX];
    if (snprintf(path, sizeof(path), "%s/sce_sys/param.json", dir) >= (int)sizeof(path))
        return 0;
    char *text = NULL;
    size_t len = 0;
    if (fs_read_all(path, &text, &len, 4 << 20) != 0)
        return 0;
    jval *o = json_parse(text, len);
    free(text);
    const char *drm = json_str(o, "applicationDrmType", "");
    int retail = drm[0] && strcmp(drm, "free") != 0;
    json_free(o);
    return retail;
}

static int scan_homebrew(const char *root, save_title *out, int max)
{
    int n = 0;
    DIR *d = opendir(root);
    if (!d)
        return 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && n < max) {
        if (!saves_homebrew_name_ok(e->d_name))
            continue;
        char full[PS5T_PATH_MAX];
        if (snprintf(full, sizeof(full), "%s/%s", root, e->d_name) >= (int)sizeof(full))
            continue;
        struct stat st;
        if (lstat(full, &st) != 0 || !S_ISDIR(st.st_mode) || retail_dump(full))
            continue;
        save_title *t = &out[n++];
        memset(t, 0, sizeof(*t));
        str_copy(t->title, sizeof(t->title), e->d_name);
        str_copy(t->rels[0], sizeof(t->rels[0]), e->d_name);
        t->nrels = 1;
    }
    closedir(d);
    return n;
}

static void measure(const char *home, save_title *t)
{
    walk_acc acc;
    memset(&acc, 0, sizeof(acc));
    sha256_init(&acc.sha);
    for (int k = 0; k < t->nrels; k++) {
        sha256_update(&acc.sha, t->rels[k], strlen(t->rels[k]));
        walk_files(home, t->rels[k], &acc, 0);
    }
    uint8_t dg[32];
    sha256_final(&acc.sha, dg);
    hex_encode(t->fingerprint, dg, 32);
    t->size = acc.size;
    t->files = acc.files;
    t->mtime = acc.mtime;
}

int saves_scan_user(const plat_user *u, int include_ps4, save_title *out, int max)
{
    char home[PS5T_PATH_MAX];
    user_home(u, home, sizeof(home));
    int n = 0;
    int hb = saves_is_homebrew(u);
    if (hb) {
        n = scan_homebrew(home, out, max);
    } else {
        for (int r = 0; r < NROOTS; r++) {
            if (r == PS4_ROOT && !include_ps4)
                continue;
            find_titles(home, ROOTS[r], 0, r, out, &n, max);
        }
    }
    qsort(out, (size_t)n, sizeof(save_title), cmp_title);
    for (int i = 0; i < n; i++) {
        measure(home, &out[i]);
        if (hb) {
            char param[PS5T_PATH_MAX];
            str_copy(out[i].name, sizeof(out[i].name), out[i].title);
            if (snprintf(param, sizeof(param), "%s/%s/sce_sys/param.json", home, out[i].title) < (int)sizeof(param))
                titles_name_at(param, out[i].name, sizeof(out[i].name));
        } else {
            titles_name(out[i].title, out[i].name, sizeof(out[i].name));
        }
    }
    return n;
}

void saves_measure(const plat_user *u, save_title *t)
{
    char home[PS5T_PATH_MAX];
    user_home(u, home, sizeof(home));
    measure(home, t);
}

#define DIGEST_CACHE 64

typedef struct {
    char key[96];
    char fingerprint[65];
    char content[65];
} digest_entry;

static digest_entry g_digests[DIGEST_CACHE];
static int g_digest_next;
static pthread_mutex_t g_digest_lock = PTHREAD_MUTEX_INITIALIZER;

int saves_content_digest(const plat_user *u, const save_title *t, char *out, size_t cap)
{
    char key[96];
    snprintf(key, sizeof(key), "%s/%s", u->hex, t->title);
    pthread_mutex_lock(&g_digest_lock);
    for (int i = 0; i < DIGEST_CACHE; i++)
        if (strcmp(g_digests[i].key, key) == 0 && strcmp(g_digests[i].fingerprint, t->fingerprint) == 0) {
            str_copy(out, cap, g_digests[i].content);
            pthread_mutex_unlock(&g_digest_lock);
            return 0;
        }
    pthread_mutex_unlock(&g_digest_lock);
    char home[PS5T_PATH_MAX];
    user_home(u, home, sizeof(home));
    walk_acc acc;
    memset(&acc, 0, sizeof(acc));
    acc.content = 1;
    acc.buf = malloc(65536);
    if (!acc.buf)
        return -1;
    sha256_init(&acc.sha);
    for (int k = 0; k < t->nrels; k++) {
        sha256_update(&acc.sha, t->rels[k], strlen(t->rels[k]));
        walk_files(home, t->rels[k], &acc, 0);
    }
    free(acc.buf);
    if (acc.failed)
        return -1;
    uint8_t dg[32];
    char hex[65];
    sha256_final(&acc.sha, dg);
    hex_encode(hex, dg, 32);
    pthread_mutex_lock(&g_digest_lock);
    digest_entry *e = &g_digests[g_digest_next];
    g_digest_next = (g_digest_next + 1) % DIGEST_CACHE;
    str_copy(e->key, sizeof(e->key), key);
    str_copy(e->fingerprint, sizeof(e->fingerprint), t->fingerprint);
    str_copy(e->content, sizeof(e->content), hex);
    pthread_mutex_unlock(&g_digest_lock);
    str_copy(out, cap, hex);
    return 0;
}

static int parent_space_ok(const char *path, uint64_t need)
{
    char parent[PS5T_PATH_MAX];
    str_copy(parent, sizeof(parent), path);
    char *slash = strrchr(parent, '/');
    if (slash && slash != parent)
        *slash = 0;
    return fs_space_ok(parent, need, SAVE_SPACE_MARGIN);
}

static int write_archive(tar_writer *w, const plat_user *u, const save_title *t)
{
    char home[PS5T_PATH_MAX];
    user_home(u, home, sizeof(home));
    sbuf m;
    sb_init(&m);
    sb_puts(&m, "{\"format\":1,\"tool\":\"PS5-Tools\",");
    if (saves_is_homebrew(u))
        sb_puts(&m, "\"kind\":\"homebrew\",");
    sb_puts(&m, "\"title\":");
    sb_json_str(&m, t->title);
    sb_puts(&m, ",\"name\":");
    sb_json_str(&m, t->name);
    sb_puts(&m, ",\"user\":");
    sb_json_str(&m, u->name);
    sb_puts(&m, ",\"uid\":");
    sb_json_str(&m, u->hex);
    sb_printf(&m, ",\"created\":%lld,\"files\":%lld,\"size\":%lld,\"fingerprint\":", (long long)now_unix(),
              (long long)t->files, (long long)t->size);
    sb_json_str(&m, t->fingerprint);
    sb_puts(&m, ",\"paths\":[");
    for (int k = 0; k < t->nrels; k++) {
        if (k)
            sb_putc(&m, ',');
        sb_json_str(&m, t->rels[k]);
    }
    sb_puts(&m, "]}");
    int rc = m.oom ? -1 : tar_add_bytes(w, "ps5-tools-manifest.json", m.p, m.len, now_unix());
    sb_free(&m);
    for (int k = 0; k < t->nrels && rc == 0; k++)
        rc = tar_add_tree(w, home, t->rels[k]);
    if (tar_close(w) != 0)
        rc = -1;
    return rc;
}

int saves_archive(const plat_user *u, const save_title *t, const char *out_path)
{
    uint64_t need = (uint64_t)(t->size > 0 ? t->size : 0) + (uint64_t)(t->files > 0 ? t->files : 0) * 2048 + (1u << 20);
    if (!parent_space_ok(out_path, need))
        return SAVE_ERR_SPACE;
    tar_writer w;
    if (tar_open_write(&w, out_path) != 0)
        return errno == ENOSPC ? SAVE_ERR_SPACE : -1;
    int rc = write_archive(&w, u, t);
    if (rc != 0) {
        unlink(out_path);
        return w.full ? SAVE_ERR_SPACE : rc;
    }
    return 0;
}

int saves_plan(const plat_user *u, const save_title *t, tar_plan *plan)
{
    tar_writer w;
    tar_open_plan(&w, plan);
    int rc = write_archive(&w, u, t);
    if (rc != 0)
        tar_plan_free(plan);
    return rc;
}

typedef struct {
    const char *title;
} restore_filter;

static int allow_member(const char *rel, void *ctx)
{
    restore_filter *f = ctx;
    int root_ok = 0;
    for (int r = 0; r < NROOTS; r++) {
        size_t n = strlen(ROOTS[r]);
        if (strncmp(rel, ROOTS[r], n) == 0 && rel[n] == '/')
            root_ok = 1;
    }
    if (!root_ok)
        return 0;
    char needle[24];
    snprintf(needle, sizeof(needle), "/%s", f->title);
    const char *p = strstr(rel, needle);
    return p && (p[strlen(needle)] == 0 || p[strlen(needle)] == '/');
}

static int cmp_str_desc(const void *a, const void *b)
{
    return strcmp(*(char *const *)b, *(char *const *)a);
}

static void prune_safety(const char *dir, const plat_user *u, const char *title, const char *keep)
{
    char prefix[64];
    snprintf(prefix, sizeof(prefix), "%s_%s_", u->hex, title);
    size_t pl = strlen(prefix);
    const char *kb = strrchr(keep, '/');
    kb = kb ? kb + 1 : keep;
    DIR *d = opendir(dir);
    if (!d)
        return;
    char **names = NULL;
    int n = 0, cap = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strncmp(e->d_name, prefix, pl) != 0 || !str_ends_with(e->d_name, ".tar") || strcmp(e->d_name, kb) == 0)
            continue;
        if (n == cap) {
            int nc = cap ? cap * 2 : 16;
            char **nn = realloc(names, sizeof(*nn) * (size_t)nc);
            if (!nn)
                break;
            names = nn;
            cap = nc;
        }
        names[n] = strdup(e->d_name);
        if (names[n])
            n++;
    }
    closedir(d);
    if (n > 0)
        qsort(names, (size_t)n, sizeof(*names), cmp_str_desc);
    for (int i = 0; i < n; i++) {
        if (i >= SAFETY_KEEP - 1) {
            char path[PS5T_PATH_MAX];
            if (snprintf(path, sizeof(path), "%s/%s", dir, names[i]) < (int)sizeof(path) && unlink(path) == 0)
                log_msg("restore: pruned safety copy %s", names[i]);
        }
        free(names[i]);
    }
    free(names);
}

int saves_safety_copy(const plat_user *u, const char *title, char *out_path, size_t cap)
{
    save_title *all = malloc(sizeof(save_title) * SAVE_MAX_TITLES);
    if (!all)
        return -1;
    int n = saves_scan_user(u, 1, all, SAVE_MAX_TITLES);
    const save_title *t = NULL;
    for (int i = 0; i < n; i++)
        if (strcmp(all[i].title, title) == 0)
            t = &all[i];
    int rc = 0;
    out_path[0] = 0;
    if (t) {
        char dir[PS5T_PATH_MAX], stamp[32];
        snprintf(dir, sizeof(dir), "%s/restore-backups", ps5t_data_dir());
        fs_mkdirs(dir, 0700);
        time_stamp(stamp, sizeof(stamp), now_unix());
        snprintf(out_path, cap, "%s/%s_%s_%s.tar", dir, u->hex, title, stamp);
        rc = saves_archive(u, t, out_path);
        if (rc == 0)
            prune_safety(dir, u, title, out_path);
    }
    free(all);
    return rc;
}

static int root_of(const char *rel)
{
    for (int r = 0; r < NROOTS; r++) {
        size_t n = strlen(ROOTS[r]);
        if (strncmp(rel, ROOTS[r], n) == 0 && rel[n] == '/')
            return r;
    }
    return -1;
}

typedef struct {
    const char *title;
    int root;
} root_filter;

static int allow_root_member(const char *rel, void *ctx)
{
    root_filter *f = ctx;
    if (root_of(rel) != f->root)
        return 0;
    restore_filter rf = {f->title};
    return allow_member(rel, &rf);
}

static void work_dir(const char *home, int root, const char *kind, const char *title, char *out, size_t cap)
{
    snprintf(out, cap, "%s/%s/.ps5t-%s-%s", home, ROOTS[root], kind, title);
}

static void work_path(const char *home, const char *rel, const char *kind, const char *title, char *out, size_t cap)
{
    char dir[PS5T_PATH_MAX];
    work_dir(home, root_of(rel), kind, title, dir, sizeof(dir));
    snprintf(out, cap, "%s/%s", dir, rel);
}

static int ensure_parent(const char *path)
{
    char parent[PS5T_PATH_MAX];
    str_copy(parent, sizeof(parent), path);
    char *slash = strrchr(parent, '/');
    if (!slash)
        return 0;
    *slash = 0;
    return fs_mkdirs(parent, 0777);
}

static void clear_work(const char *home, const char *title)
{
    for (int r = 0; r < NROOTS; r++) {
        char dir[PS5T_PATH_MAX];
        work_dir(home, r, "restore", title, dir, sizeof(dir));
        fs_remove_tree(dir);
        work_dir(home, r, "old", title, dir, sizeof(dir));
        fs_remove_tree(dir);
    }
}

static int collect_rels_kind(const char *home, const char *title, const char *kind, char rels[][192], int max)
{
    save_title *found = malloc(sizeof(save_title) * SAVE_MAX_TITLES);
    if (!found)
        return -1;
    int n = 0;
    for (int r = 0; r < NROOTS; r++) {
        char base[PS5T_PATH_MAX];
        if (kind)
            work_dir(home, r, kind, title, base, sizeof(base));
        else
            str_copy(base, sizeof(base), home);
        find_titles(base, ROOTS[r], 0, r, found, &n, SAVE_MAX_TITLES);
    }
    int out = 0;
    for (int i = 0; i < n; i++)
        if (strcmp(found[i].title, title) == 0)
            for (int k = 0; k < found[i].nrels && out < max; k++)
                str_copy(rels[out++], 192, found[i].rels[k]);
    free(found);
    return out;
}

static int collect_rels(const char *home, const char *title, int staged, char rels[][192], int max)
{
    return collect_rels_kind(home, title, staged ? "restore" : NULL, rels, max);
}

static void journal_path(const char *home, const char *title, char *out, size_t cap)
{
    snprintf(out, cap, "%s/.ps5t-journal-%s", home, title);
}

static int journal_write(const char *home, const char *title, const char *phase)
{
    char path[PS5T_PATH_MAX];
    journal_path(home, title, path, sizeof(path));
    int rc = fs_write_atomic(path, phase, strlen(phase), 0600);
    if (rc == 0)
        fs_sync_parent(path);
    return rc;
}

static int journal_committed(const char *home, const char *title)
{
    char path[PS5T_PATH_MAX];
    journal_path(home, title, path, sizeof(path));
    char *text = NULL;
    size_t len = 0;
    if (fs_read_all(path, &text, &len, 64) != 0)
        return 0;
    int ok = len >= 6 && memcmp(text, "commit", 6) == 0;
    free(text);
    return ok;
}

static void journal_clear(const char *home, const char *title)
{
    char path[PS5T_PATH_MAX];
    journal_path(home, title, path, sizeof(path));
    if (unlink(path) == 0)
        fs_sync_parent(path);
}

static int work_exists(const char *home, const char *title, const char *kind)
{
    for (int r = 0; r < NROOTS; r++) {
        char dir[PS5T_PATH_MAX];
        work_dir(home, r, kind, title, dir, sizeof(dir));
        struct stat st;
        if (lstat(dir, &st) == 0)
            return 1;
    }
    return 0;
}

static int recover_title(const char *home, const char *title)
{
    char jp[PS5T_PATH_MAX];
    journal_path(home, title, jp, sizeof(jp));
    int has_old = work_exists(home, title, "old");
    if (!has_old && !work_exists(home, title, "restore") && !fs_is_file(jp))
        return 0;
    int bad = 0, back = 0;
    if (has_old && !journal_committed(home, title)) {
        char (*old)[192] = malloc(sizeof(*old) * SAVE_MAX_RELS * 2);
        int no = old ? collect_rels_kind(home, title, "old", old, SAVE_MAX_RELS * 2) : -1;
        if (no < 0)
            bad = 1;
        for (int i = 0; i < no; i++) {
            char from[PS5T_PATH_MAX], to[PS5T_PATH_MAX];
            work_path(home, old[i], "old", title, from, sizeof(from));
            snprintf(to, sizeof(to), "%s/%s", home, old[i]);
            struct stat st;
            if (lstat(to, &st) == 0) {
                char aside[PS5T_PATH_MAX];
                work_path(home, old[i], "restore", title, aside, sizeof(aside));
                if (lstat(aside, &st) == 0 && fs_remove_tree(aside) != 0) {
                    bad = 1;
                    continue;
                }
                if (ensure_parent(aside) != 0 || save_rename(to, aside) != 0) {
                    bad = 1;
                    continue;
                }
            }
            if (ensure_parent(to) != 0 || save_rename(from, to) != 0) {
                bad = 1;
                continue;
            }
            fs_sync_parent(to);
            back++;
        }
        free(old);
    }
    if (bad) {
        log_msg("restore: recovery of %s in %s incomplete, originals kept in .ps5t-old-%s", title, home, title);
        return -1;
    }
    clear_work(home, title);
    journal_clear(home, title);
    if (back)
        log_msg("restore: interrupted restore of %s rolled back, %d folders returned", title, back);
    return 0;
}

static void recover_home(const char *home)
{
    char titles[64][16];
    int nt = 0;
    for (int r = -1; r < NROOTS; r++) {
        char dir[PS5T_PATH_MAX];
        if (r < 0)
            str_copy(dir, sizeof(dir), home);
        else
            snprintf(dir, sizeof(dir), "%s/%s", home, ROOTS[r]);
        DIR *d = opendir(dir);
        if (!d)
            continue;
        struct dirent *e;
        while ((e = readdir(d)) != NULL && nt < 64) {
            const char *tid = NULL;
            if (r < 0 && strncmp(e->d_name, ".ps5t-journal-", 14) == 0)
                tid = e->d_name + 14;
            else if (r >= 0 && strncmp(e->d_name, ".ps5t-old-", 10) == 0)
                tid = e->d_name + 10;
            else if (r >= 0 && strncmp(e->d_name, ".ps5t-restore-", 14) == 0)
                tid = e->d_name + 14;
            if (!tid || !is_title_id(tid))
                continue;
            int dup = 0;
            for (int k = 0; k < nt; k++)
                dup |= strcmp(titles[k], tid) == 0;
            if (!dup)
                str_copy(titles[nt++], sizeof(titles[0]), tid);
        }
        closedir(d);
    }
    for (int i = 0; i < nt; i++) {
        if (saves_title_busy(titles[i])) {
            log_msg("restore: %s is running, recovery postponed", titles[i]);
            continue;
        }
        recover_title(home, titles[i]);
    }
}

void saves_recover(void)
{
    char base[PS5T_PATH_MAX];
    ps5t_path(base, sizeof(base), "/user/home");
    DIR *d = opendir(base);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.')
            continue;
        char home[PS5T_PATH_MAX];
        if (snprintf(home, sizeof(home), "%s/%s", base, e->d_name) >= (int)sizeof(home) || !fs_is_dir(home))
            continue;
        recover_home(home);
    }
    closedir(d);
}

static void owner_for(const char *home, int root, char live[][192], int nl, int64_t *uid, int64_t *gid)
{
    struct stat st;
    char path[PS5T_PATH_MAX];
    *uid = -1;
    *gid = -1;
    for (int i = 0; i < nl; i++)
        if (root_of(live[i]) == root) {
            snprintf(path, sizeof(path), "%s/%s", home, live[i]);
            if (lstat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
                *uid = st.st_uid;
                *gid = st.st_gid;
                return;
            }
        }
    snprintf(path, sizeof(path), "%s/%s", home, ROOTS[root]);
    if (lstat(path, &st) != 0 || !S_ISDIR(st.st_mode)) {
        if (lstat(home, &st) != 0 || !S_ISDIR(st.st_mode))
            return;
    }
    *uid = st.st_uid;
    *gid = st.st_gid;
}

static int read_manifest(const char *archive, const char *title, double *files, char *uid, size_t ucap)
{
    char *mtext = NULL;
    size_t mlen = 0;
    if (tar_read_member(archive, "ps5-tools-manifest.json", &mtext, &mlen, 1 << 20) != 0)
        return -1;
    jval *m = json_parse(mtext, mlen);
    free(mtext);
    int ok = m && strcmp(json_str(m, "title", ""), title) == 0 && !json_str(m, "kind", "")[0];
    if (ok) {
        *files = json_num(m, "files", -1);
        str_copy(uid, ucap, json_str(m, "uid", ""));
    }
    json_free(m);
    return ok ? 0 : -1;
}

int saves_archive_check(const plat_user *u, const char *title, const char *archive, int other_user, char *err, size_t cap)
{
    double files;
    char uid[32];
    if (read_manifest(archive, title, &files, uid, sizeof(uid)) != 0) {
        str_copy(err, cap, "error.bad_archive");
        return -1;
    }
    if (uid[0] && strcasecmp(uid, u->hex) != 0 && !other_user) {
        str_copy(err, cap, "error.save_other_user");
        return -1;
    }
    return 0;
}

static int parse_user_id(const char *hex, uint32_t *out)
{
    size_t n = strlen(hex);
    if (n == 0 || n > 8 || strspn(hex, "0123456789abcdefABCDEF") != n)
        return -1;
    *out = (uint32_t)strtoul(hex, NULL, 16);
    return 0;
}

static int sfo_set_user(const char *path, uint32_t from, uint32_t to)
{
    char *data = NULL;
    size_t len = 0, vo, vlen;
    if (fs_read_all(path, &data, &len, 1 << 20) != 0)
        return 0;
    int rc = 0;
    if (games_sfo_find(data, len, "PARAMS", &vo, &vlen) == 0 && vlen >= 8) {
        const unsigned char *p = (const unsigned char *)data + vo + 4;
        uint32_t cur = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        if (cur == from) {
            unsigned char w[4] = {(unsigned char)to, (unsigned char)(to >> 8), (unsigned char)(to >> 16), (unsigned char)(to >> 24)};
            int fd = open(path, O_WRONLY);
            rc = fd >= 0 && pwrite(fd, w, 4, (off_t)(vo + 4)) == 4 && fsync(fd) == 0 ? 1 : -1;
            if (fd >= 0)
                close(fd);
        }
    }
    free(data);
    return rc;
}

static int stage_set_user(const char *dir, uint32_t from, uint32_t to, int depth)
{
    DIR *d = opendir(dir);
    if (!d)
        return 0;
    int n = 0;
    struct dirent *e;
    while (n >= 0 && (e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        char path[PS5T_PATH_MAX];
        struct stat st;
        if (snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) >= (int)sizeof(path) || lstat(path, &st) != 0)
            continue;
        int r = 0;
        if (S_ISDIR(st.st_mode) && depth < 8)
            r = stage_set_user(path, from, to, depth + 1);
        else if (S_ISREG(st.st_mode) && st.st_size >= 20 && st.st_size <= (1 << 20))
            r = sfo_set_user(path, from, to);
        n = r < 0 ? -1 : n + r;
    }
    closedir(d);
    return n;
}

int saves_restore(const plat_user *u, const char *title, const char *archive, int other_user, int *touched, int *relinked,
                  char *err, size_t cap)
{
    if (touched)
        *touched = 0;
    if (relinked)
        *relinked = 0;
    double expected;
    char muid[32];
    if (read_manifest(archive, title, &expected, muid, sizeof(muid)) != 0) {
        str_copy(err, cap, "error.bad_archive");
        return -1;
    }
    int foreign = muid[0] && strcasecmp(muid, u->hex) != 0;
    if (foreign && !other_user) {
        str_copy(err, cap, "error.save_other_user");
        return -1;
    }
    char home[PS5T_PATH_MAX];
    user_home(u, home, sizeof(home));
    int64_t asize = fs_size(archive);
    if (!fs_space_ok(home, (uint64_t)(asize > 0 ? asize : 0), SAVE_SPACE_MARGIN)) {
        str_copy(err, cap, "error.no_space_console");
        return -1;
    }
    if (recover_title(home, title) != 0) {
        str_copy(err, cap, "error.io");
        return -1;
    }
    char (*live)[192] = malloc(sizeof(*live) * SAVE_MAX_RELS * 2);
    char (*staged)[192] = malloc(sizeof(*staged) * SAVE_MAX_RELS * 2);
    int nl = live ? collect_rels(home, title, 0, live, SAVE_MAX_RELS * 2) : -1;
    if (nl < 0 || !staged) {
        free(live);
        free(staged);
        str_copy(err, cap, "error.out_of_memory");
        return -1;
    }
    uint64_t files = 0;
    for (int r = 0; r < NROOTS; r++) {
        char stage[PS5T_PATH_MAX];
        work_dir(home, r, "restore", title, stage, sizeof(stage));
        root_filter f = {title, r};
        uint64_t n = 0;
        int64_t uid, gid;
        owner_for(home, r, live, nl, &uid, &gid);
        if (tar_extract_as(archive, stage, allow_root_member, &f, &n, uid, gid) != 0) {
            clear_work(home, title);
            free(live);
            free(staged);
            str_copy(err, cap, "error.bad_archive");
            return -1;
        }
        files += n;
    }
    uint32_t from;
    if (foreign && !saves_is_homebrew(u) && parse_user_id(muid, &from) == 0 && from != u->id) {
        int fixed = 0;
        for (int r = 0; r < NROOTS && fixed >= 0; r++) {
            if (r == PS4_ROOT)
                continue;
            char stage[PS5T_PATH_MAX];
            work_dir(home, r, "restore", title, stage, sizeof(stage));
            int k = stage_set_user(stage, from, u->id, 0);
            fixed = k < 0 ? -1 : fixed + k;
        }
        if (fixed < 0) {
            free(live);
            free(staged);
            clear_work(home, title);
            str_copy(err, cap, "error.io");
            return -1;
        }
        log_msg("restore: %s moved from user %s to %s (%d save files updated)", title, muid, u->hex, fixed);
        if (relinked)
            *relinked = fixed;
    }
    int ns = collect_rels(home, title, 1, staged, SAVE_MAX_RELS * 2);
    if ((expected >= 0 && (double)files < expected) || ns <= 0) {
        free(live);
        free(staged);
        clear_work(home, title);
        str_copy(err, cap, ns < 0 ? "error.out_of_memory" : "error.bad_archive");
        return -1;
    }
    if (saves_title_busy(title)) {
        free(live);
        free(staged);
        clear_work(home, title);
        str_copy(err, cap, "error.title_running");
        return -1;
    }
    if (journal_write(home, title, "swap") != 0) {
        free(live);
        free(staged);
        clear_work(home, title);
        str_copy(err, cap, "error.io");
        return -1;
    }
    int moved = 0, placed = 0, rc = 0;
    for (; moved < nl && rc == 0; moved++) {
        char from[PS5T_PATH_MAX], to[PS5T_PATH_MAX];
        snprintf(from, sizeof(from), "%s/%s", home, live[moved]);
        work_path(home, live[moved], "old", title, to, sizeof(to));
        if (ensure_parent(to) != 0 || save_rename(from, to) != 0)
            break;
        if (touched)
            *touched = 1;
    }
    if (moved < nl)
        rc = -1;
    for (; rc == 0 && placed < ns; placed++) {
        char from[PS5T_PATH_MAX], to[PS5T_PATH_MAX];
        work_path(home, staged[placed], "restore", title, from, sizeof(from));
        snprintf(to, sizeof(to), "%s/%s", home, staged[placed]);
        if (ensure_parent(to) != 0 || save_rename(from, to) != 0) {
            rc = -1;
            break;
        }
        fs_sync_parent(to);
        if (touched)
            *touched = 1;
    }
    if (rc == 0 && journal_write(home, title, "commit") != 0)
        rc = -1;
    if (rc != 0) {
        int undone = 1;
        for (int i = placed - 1; i >= 0; i--) {
            char a[PS5T_PATH_MAX], b[PS5T_PATH_MAX];
            snprintf(a, sizeof(a), "%s/%s", home, staged[i]);
            work_path(home, staged[i], "restore", title, b, sizeof(b));
            if (save_rename(a, b) != 0)
                undone = 0;
        }
        for (int i = moved - 1; i >= 0; i--) {
            char a[PS5T_PATH_MAX], b[PS5T_PATH_MAX];
            work_path(home, live[i], "old", title, a, sizeof(a));
            snprintf(b, sizeof(b), "%s/%s", home, live[i]);
            if (save_rename(a, b) != 0)
                undone = 0;
            else
                fs_sync_parent(b);
        }
        if (undone) {
            if (touched)
                *touched = 0;
            clear_work(home, title);
            journal_clear(home, title);
        } else {
            log_msg("restore: %s rollback incomplete, originals kept for recovery", title);
        }
        free(live);
        free(staged);
        str_copy(err, cap, "error.io");
        return -1;
    }
    clear_work(home, title);
    journal_clear(home, title);
    free(live);
    free(staged);
    log_msg("restore: %s for user %s, %llu files", title, u->hex, (unsigned long long)files);
    return 0;
}

int titles_name_from(const char *text, size_t len, char *out, size_t cap)
{
    int rc = -1;
    jval *o = json_parse(text, len);
    jval *lp = json_get(o, "localizedParameters");
    if (lp) {
        const char *def = json_str(lp, "defaultLanguage", "en-US");
        jval *loc = json_get(lp, def);
        if (!loc)
            loc = json_get(lp, "en-US");
        const char *name = json_str(loc, "titleName", NULL);
        if (name && name[0]) {
            str_copy(out, cap, name);
            rc = 0;
        }
    }
    json_free(o);
    return rc;
}

int titles_name_at(const char *path, char *out, size_t cap)
{
    char *text = NULL;
    size_t len = 0;
    if (fs_read_all(path, &text, &len, 4 << 20) != 0)
        return -1;
    int rc = titles_name_from(text, len, out, cap);
    free(text);
    return rc;
}

static void add_save_id(char (*ids)[16], int *n, int max, const char *id)
{
    if (*n >= max || !is_title_id(id))
        return;
    for (int i = 0; i < *n; i++)
        if (strcmp(ids[i], id) == 0)
            return;
    str_copy(ids[(*n)++], 16, id);
}

static int app_save_ids(const char *app, char (*ids)[16], int max)
{
    int n = 0;
    add_save_id(ids, &n, max, app);
    char path[PS5T_PATH_MAX], *text = NULL, dir[16];
    size_t len = 0;
    ps5t_path(path, sizeof(path), "/system_data/priv/appmeta/%s/param.json", app);
    if (fs_read_all(path, &text, &len, 4 << 20) == 0) {
        jval *o = json_parse(text, len);
        free(text);
        add_save_id(ids, &n, max, json_str(json_get(o, "savedata"), "titleIdForSharing", ""));
        json_free(o);
    }
    ps5t_path(path, sizeof(path), "/system_data/priv/appmeta/%s/param.sfo", app);
    if (games_sfo_string(path, "INSTALL_DIR_SAVEDATA", dir, sizeof(dir)) == 0)
        add_save_id(ids, &n, max, dir);
    return n;
}

int saves_title_busy(const char *save)
{
    char run[PLAT_MAX_TITLES][16];
    int n = plat_running_titles(run, PLAT_MAX_TITLES);
    if (n < 0 || n >= PLAT_MAX_TITLES)
        return 1;
    for (int i = 0; i < n; i++) {
        char ids[3][16];
        int k = app_save_ids(run[i], ids, 3);
        for (int j = 0; j < k; j++)
            if (strcmp(ids[j], save) == 0)
                return 1;
    }
    return 0;
}

static int save_owner_app(const char *save, char *app, size_t cap)
{
    if (!is_title_id(save))
        return -1;
    char dir[PS5T_PATH_MAX];
    ps5t_path(dir, sizeof(dir), "/system_data/priv/appmeta");
    DIR *d = opendir(dir);
    if (!d)
        return -1;
    int rc = -1;
    struct dirent *e;
    while (rc != 0 && (e = readdir(d)) != NULL) {
        if (!is_title_id(e->d_name) || strcmp(e->d_name, save) == 0)
            continue;
        char ids[3][16];
        int k = app_save_ids(e->d_name, ids, 3);
        for (int j = 1; j < k && rc != 0; j++)
            if (strcmp(ids[j], save) == 0) {
                str_copy(app, cap, e->d_name);
                rc = 0;
            }
    }
    closedir(d);
    return rc;
}

static int name_from_appmeta(const char *app, char *out, size_t cap)
{
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), "/system_data/priv/appmeta/%s/param.json", app);
    if (titles_name_at(path, out, cap) == 0)
        return 0;
    ps5t_path(path, sizeof(path), "/system_data/priv/appmeta/%s/param.sfo", app);
    return games_sfo_title(path, out, cap);
}

void titles_name(const char *title, char *out, size_t cap)
{
    str_copy(out, cap, title);
    char app[16];
    if (name_from_appmeta(title, out, cap) != 0 && save_owner_app(title, app, sizeof(app)) == 0)
        name_from_appmeta(app, out, cap);
}

static int icon_installed(const char *id, char *out, size_t cap)
{
    static const char *const places[] = {
        "/user/appmeta/%s/icon0.png",
        "/system_data/priv/appmeta/%s/icon0.png",
        "/user/app/%s/sce_sys/icon0.png",
    };
    for (size_t i = 0; i < sizeof(places) / sizeof(places[0]); i++) {
        ps5t_path(out, cap, places[i], id);
        if (fs_is_file(out))
            return 0;
    }
    return -1;
}

static void icon_cache_path(const char *title, char *out, size_t cap)
{
    char name[SAVE_TITLE_MAX + 16];
    snprintf(name, sizeof(name), "icons/%s.png", title);
    config_path(out, cap, name);
}

static int icon_remember(const char *title, const char *src, char *out, size_t cap)
{
    char cached[PS5T_PATH_MAX];
    icon_cache_path(title, cached, sizeof(cached));
    if (!fs_is_file(cached)) {
        char dir[PS5T_PATH_MAX];
        config_path(dir, sizeof(dir), "icons");
        if (fs_mkdirs(dir, 0755) == 0)
            fs_copy(src, cached, 0644);
    }
    str_copy(out, cap, src);
    return 0;
}

int titles_icon_path(const char *title, char *out, size_t cap)
{
    char found[PS5T_PATH_MAX];
    if (is_title_id(title)) {
        if (icon_installed(title, found, sizeof(found)) == 0)
            return icon_remember(title, found, out, cap);
        char app[16];
        if (save_owner_app(title, app, sizeof(app)) == 0 && icon_installed(app, found, sizeof(found)) == 0)
            return icon_remember(title, found, out, cap);
    } else if (saves_homebrew_name_ok(title)) {
        ps5t_path(found, sizeof(found), "/data/homebrew/%s/sce_sys/icon0.png", title);
        if (fs_is_file(found))
            return icon_remember(title, found, out, cap);
    } else {
        return -1;
    }
    icon_cache_path(title, out, cap);
    return fs_is_file(out) ? 0 : -1;
}

static int path_exists(const char *path)
{
    struct stat st;
    return lstat(path, &st) == 0;
}

typedef struct {
    const char *folder;
    size_t len;
} homebrew_filter;

static int allow_homebrew_member(const char *rel, void *ctx)
{
    homebrew_filter *f = ctx;
    return strncmp(rel, f->folder, f->len) == 0 && (rel[f->len] == 0 || rel[f->len] == '/');
}

int saves_restore_homebrew(const char *folder, const char *archive, char *safety, size_t scap, char *err, size_t cap)
{
    safety[0] = 0;
    if (!saves_homebrew_name_ok(folder)) {
        str_copy(err, cap, "error.bad_request");
        return -1;
    }
    char *mtext = NULL;
    size_t mlen = 0;
    if (tar_read_member(archive, "ps5-tools-manifest.json", &mtext, &mlen, 1 << 20) != 0) {
        str_copy(err, cap, "error.bad_archive");
        return -1;
    }
    jval *m = json_parse(mtext, mlen);
    free(mtext);
    int ok = m && strcmp(json_str(m, "kind", ""), "homebrew") == 0 && strcmp(json_str(m, "title", ""), folder) == 0;
    double expected = json_num(m, "files", -1);
    json_free(m);
    if (!ok) {
        str_copy(err, cap, "error.bad_archive");
        return -1;
    }
    char root[PS5T_PATH_MAX], stage[PS5T_PATH_MAX], staged[PS5T_PATH_MAX], live[PS5T_PATH_MAX];
    char keep_dir[PS5T_PATH_MAX], keep[PS5T_PATH_MAX];
    homebrew_root(root, sizeof(root));
    if (snprintf(stage, sizeof(stage), "%s/.ps5t-restore", root) >= (int)sizeof(stage) ||
        snprintf(staged, sizeof(staged), "%s/%s", stage, folder) >= (int)sizeof(staged) ||
        snprintf(live, sizeof(live), "%s/%s", root, folder) >= (int)sizeof(live) ||
        snprintf(keep_dir, sizeof(keep_dir), "%s/.ps5t-safety", root) >= (int)sizeof(keep_dir) ||
        snprintf(keep, sizeof(keep), "%s/%s", keep_dir, folder) >= (int)sizeof(keep)) {
        str_copy(err, cap, "error.bad_request");
        return -1;
    }
    if (fs_mkdirs(root, 0777) != 0) {
        str_copy(err, cap, "error.io");
        return -1;
    }
    int64_t asize = fs_size(archive);
    if (!fs_space_ok(root, (uint64_t)(asize > 0 ? asize : 0), SAVE_SPACE_MARGIN)) {
        str_copy(err, cap, "error.no_space_console");
        return -1;
    }
    if (path_exists(stage))
        fs_remove_tree(stage);
    if (fs_mkdirs(stage, 0700) != 0) {
        str_copy(err, cap, "error.io");
        return -1;
    }
    homebrew_filter f = {folder, strlen(folder)};
    uint64_t files = 0;
    int rc = tar_extract(archive, stage, allow_homebrew_member, &f, &files);
    if (rc != 0 || !fs_is_dir(staged) || (expected >= 0 && (double)files != expected)) {
        fs_remove_tree(stage);
        str_copy(err, cap, "error.bad_archive");
        return -1;
    }
    int had = path_exists(live);
    if (had) {
        fs_mkdirs(keep_dir, 0700);
        if (path_exists(keep))
            fs_remove_tree(keep);
        if (save_rename(live, keep) != 0) {
            fs_remove_tree(stage);
            str_copy(err, cap, "error.safety_copy_failed");
            return -1;
        }
    }
    if (save_rename(staged, live) != 0) {
        if (had && save_rename(keep, live) != 0)
            log_msg("restore: could not put %s back", folder);
        fs_remove_tree(stage);
        str_copy(err, cap, "error.io");
        return -1;
    }
    fs_remove_tree(stage);
    if (had)
        str_copy(safety, scap, keep);
    log_msg("restore: homebrew %s restored (%llu files)", folder, (unsigned long long)files);
    return 0;
}

static void state_path(const plat_user *u, const char *title, char *out, size_t cap)
{
    char dir[PS5T_PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/state", ps5t_data_dir());
    fs_mkdirs(dir, 0700);
    snprintf(out, cap, "%s/%s_%s.json", dir, u->hex, title);
}

static void state_read(const plat_user *u, const char *title, char *fp, char *content, int64_t *when)
{
    fp[0] = 0;
    content[0] = 0;
    *when = 0;
    char path[PS5T_PATH_MAX];
    pthread_mutex_lock(&g_state_lock);
    state_path(u, title, path, sizeof(path));
    char *text = NULL;
    size_t len = 0;
    if (fs_read_all(path, &text, &len, 4096) == 0) {
        jval *o = json_parse(text, len);
        str_copy(fp, 65, json_str(o, "fingerprint", ""));
        str_copy(content, 65, json_str(o, "content", ""));
        *when = (int64_t)json_int(o, "uploaded", 0, 0, INT64_MAX);
        json_free(o);
        free(text);
    }
    pthread_mutex_unlock(&g_state_lock);
}

static void state_write(const plat_user *u, const char *title, const char *fp, const char *content, int64_t when)
{
    char path[PS5T_PATH_MAX];
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "{\"fingerprint\":");
    sb_json_str(&b, fp);
    sb_puts(&b, ",\"content\":");
    sb_json_str(&b, content);
    sb_printf(&b, ",\"uploaded\":%lld}", (long long)when);
    pthread_mutex_lock(&g_state_lock);
    state_path(u, title, path, sizeof(path));
    if (!b.oom)
        fs_write_atomic(path, b.p, b.len, 0600);
    pthread_mutex_unlock(&g_state_lock);
    sb_free(&b);
}

void saves_state_set(const plat_user *u, const char *key, const save_title *t)
{
    char content[65] = "";
    saves_content_digest(u, t, content, sizeof(content));
    state_write(u, key, t->fingerprint, content, now_unix());
}

static const char *state_dest(const char *file)
{
    const char *at = strrchr(file, '@');
    if (!at || strlen(at) != 15 || at[1] != 'd')
        return "gdrive";
    return at + 1;
}

void saves_state_forget(const char *dest)
{
    char dir[PS5T_PATH_MAX], path[PS5T_PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/state", ps5t_data_dir());
    pthread_mutex_lock(&g_state_lock);
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d)) != NULL) {
        if (!strchr(e->d_name, '_') || !str_ends_with(e->d_name, ".json"))
            continue;
        const char *owner = state_dest(e->d_name);
        if (strncmp(owner, dest, strlen(dest)) == 0 && snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) < (int)sizeof(path))
            unlink(path);
    }
    if (d)
        closedir(d);
    pthread_mutex_unlock(&g_state_lock);
}

int saves_state_check(const plat_user *u, const char *key, const save_title *t, int64_t *when)
{
    char fp[65], stored[65], content[65];
    state_read(u, key, fp, stored, when);
    if (strcmp(fp, t->fingerprint) == 0)
        return 1;
    if (!stored[0] || saves_content_digest(u, t, content, sizeof(content)) != 0 || strcmp(content, stored) != 0)
        return 0;
    state_write(u, key, t->fingerprint, stored, *when);
    return 1;
}

void saves_title_json(sbuf *b, const save_title *t)
{
    sb_puts(b, "{\"title\":");
    sb_json_str(b, t->title);
    sb_puts(b, ",\"name\":");
    sb_json_str(b, t->name);
    sb_printf(b, ",\"ps4\":%s,\"size\":%lld,\"files\":%lld,\"mtime\":%lld,\"fingerprint\":", t->ps4 ? "true" : "false",
              (long long)t->size, (long long)t->files, (long long)t->mtime);
    sb_json_str(b, t->fingerprint);
    sb_putc(b, '}');
}
