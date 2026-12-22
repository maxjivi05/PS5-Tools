#include "lossless.h"
#include "lossless_convert.h"
#include "lossless_file.h"
#include "../core/changes.h"
#include "../core/fspolicy.h"
#include "../core/json.h"
#include "../core/log.h"
#include "../core/sha256.h"
#include "../core/vfs.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    int known;
    struct stat st;
    int valid;
    lossless_dll dll;
    char sha256[65];
} dll_state;

typedef struct {
    const dll_state *files[LOSSLESS_KINDS];
    int n;
    int lsfg3;
    int lsfg4;
    unsigned models;
    const char *reason;
} lossless_all;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static dll_state g_dll[LOSSLESS_KINDS];

static int same_file(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_size == b->st_size && a->st_mtim.tv_sec == b->st_mtim.tv_sec &&
           a->st_mtim.tv_nsec == b->st_mtim.tv_nsec;
}

static void dll_path(int kind, char *out, size_t cap)
{
    ps5t_path(out, cap, "%s/%s", LOSSLESS_DIR, lossless_name(kind));
}

static const dll_state *dll_locked(int kind)
{
    dll_state *d = &g_dll[kind];
    char path[PS5T_PATH_MAX];
    dll_path(kind, path, sizeof(path));
    struct stat st;
    int fd = fs_open_regular(path, O_RDONLY | O_NOFOLLOW, 0);
    if (fd < 0 || fstat(fd, &st) != 0) {
        if (fd >= 0)
            close(fd);
        memset(d, 0, sizeof(*d));
        return NULL;
    }
    if (!d->known || !same_file(&d->st, &st)) {
        memset(d, 0, sizeof(*d));
        d->st = st;
        d->known = 1;
        d->valid = lossless_dll_read(fd, &d->dll) == NULL && d->dll.kind == kind && sha256_file_hex(path, d->sha256) == 0;
    }
    close(fd);
    return d->valid ? d : NULL;
}

static void all_locked(lossless_all *a)
{
    memset(a, 0, sizeof(*a));
    for (int i = 0; i < LOSSLESS_KINDS; i++) {
        const dll_state *d = dll_locked(i);
        if (!d)
            continue;
        a->files[a->n++] = d;
        a->lsfg3 |= d->dll.lsfg3;
        a->lsfg4 |= d->dll.lsfg4;
        a->models |= (d->dll.convert3 ? 1u << LSFG_31_FAST | 1u << LSFG_31 : 0) | (d->dll.convert4 ? 1u << LSFG_4 : 0);
    }
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), LOSSLESS_PACK);
    int fd = fs_open_regular(path, O_RDONLY | O_NOFOLLOW, 0);
    if (fd < 0) {
        a->reason = errno != ENOENT && errno != ENOTDIR ? "lossless.reason_pack" : a->models ? lossless_convert_reason()
                    : a->n ? "lossless.reason_convert" : "lossless.reason_missing";
        return;
    }
    a->reason = lossless_pack_ok(fd) ? NULL : "lossless.reason_pack";
    close(fd);
}

const char *lossless_blocked(void)
{
    lossless_all a;
    pthread_mutex_lock(&g_lock);
    all_locked(&a);
    pthread_mutex_unlock(&g_lock);
    int shown = !a.reason || strcmp(a.reason, "lossless.reason_pack") == 0 || strcmp(a.reason, "lossless.reason_converting") == 0;
    return shown ? a.reason : "lossless.reason_no_pack";
}

unsigned lossless_models(void)
{
    lossless_all a;
    pthread_mutex_lock(&g_lock);
    all_locked(&a);
    pthread_mutex_unlock(&g_lock);
    return a.models;
}

const char *lossless_source(int model, char sha[65])
{
    const char *name = NULL;
    sha[0] = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = LOSSLESS_KINDS - 1; i >= 0 && !name; i--) {
        const dll_state *d = dll_locked(i);
        if (!d || !(model == LSFG_4 ? d->dll.convert4 : d->dll.convert3))
            continue;
        name = lossless_name(i);
        str_copy(sha, 65, d->sha256);
    }
    pthread_mutex_unlock(&g_lock);
    return name;
}

int lossless_pack_sha(char sha[65])
{
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), LOSSLESS_PACK);
    sha[0] = 0;
    int fd = fs_open_regular(path, O_RDONLY | O_NOFOLLOW, 0);
    if (fd < 0)
        return 0;
    int ok = lossless_pack_ok(fd) && sha256_file_hex(path, sha) == 0;
    close(fd);
    if (!ok)
        sha[0] = 0;
    return ok;
}

static void file_json(sbuf *b, const dll_state *d)
{
    sb_printf(b, "\"size\":%llu,\"version\":", d ? (unsigned long long)d->dll.size : 0);
    sb_json_str(b, d ? d->dll.version : "");
    sb_puts(b, ",\"sha256\":");
    sb_json_str(b, d ? d->sha256 : "");
}

static void reply(http_ctx *c)
{
    lossless_all a;
    sbuf b;
    char pack[65] = "";
    sb_init(&b);
    pthread_mutex_lock(&g_lock);
    all_locked(&a);
    sb_printf(&b, "{\"imported\":%s,", a.n ? "true" : "false");
    file_json(&b, a.files[0]);
    sb_printf(&b, ",\"lsfg3\":%s,\"lsfg4\":%s,\"console_ready\":%s,\"reason\":", a.lsfg3 ? "true" : "false", a.lsfg4 ? "true" : "false",
              a.reason ? "false" : "true");
    sb_json_str(&b, a.reason ? a.reason : "");
    sb_puts(&b, ",\"files\":[");
    for (int i = 0; i < a.n; i++) {
        sb_puts(&b, i ? ",{\"name\":" : "{\"name\":");
        sb_json_str(&b, lossless_name(a.files[i]->dll.kind));
        sb_putc(&b, ',');
        file_json(&b, a.files[i]);
        sb_putc(&b, '}');
    }
    sb_puts(&b, "],\"convert\":");
    if (!a.reason)
        lossless_pack_sha(pack);
    lossless_convert_json(&b, a.models, pack);
    sb_putc(&b, '}');
    pthread_mutex_unlock(&g_lock);
    http_json(c, 200, &b);
    sb_free(&b);
}

static void refuse(http_ctx *c, const char *key)
{
    int status = strcmp(key, "lossless.too_large") == 0 ? 413 : strcmp(key, "lossless.no_space") == 0 ? 507
                 : strcmp(key, "lossless.write_failed") == 0 ? 500 : 400;
    http_error(c, status, key);
}

static const char *write_error(int e)
{
    return e == ENOSPC || e == EDQUOT ? "lossless.no_space" : "lossless.write_failed";
}

static const char *prepare(uint64_t size, char *tmp, size_t cap)
{
    if (size > LOSSLESS_DLL_MAX)
        return "lossless.too_large";
    char dir[PS5T_PATH_MAX], dll[PS5T_PATH_MAX];
    ps5t_path(dir, sizeof(dir), LOSSLESS_DIR);
    dll_path(LOSSLESS_MAIN, dll, sizeof(dll));
    if (fs_mkdirs(dir, 0700) != 0 || chmod(dir, 0700) != 0 || fs_tmp_name(dll, tmp, cap) != 0)
        return write_error(errno);
    return fs_space_ok(dir, size, fsp_space_margin(LOSSLESS_DIR)) ? NULL : "lossless.no_space";
}

static int pack_dir(void)
{
    char dir[PS5T_PATH_MAX];
    ps5t_path(dir, sizeof(dir), LOSSLESS_PACK_DIR);
    if (mkdir(dir, 0777) == 0)
        return chmod(dir, 0777);
    return fs_is_dir(dir) ? 0 : -1;
}

static const char *place(const char *tmp, const char *dst, mode_t mode)
{
    if (chmod(tmp, mode) != 0 || rename(tmp, dst) != 0)
        return write_error(errno);
    fs_sync_parent(dst);
    return NULL;
}

static const char *place_pack(const char *tmp)
{
    char dst[PS5T_PATH_MAX];
    ps5t_path(dst, sizeof(dst), LOSSLESS_PACK);
    return pack_dir() != 0 ? "lossless.write_failed" : place(tmp, dst, 0644);
}

const char *lossless_take_pack(const char *tmp, unsigned order, char sha[65])
{
    int fd = fs_open_regular(tmp, O_RDONLY | O_NOFOLLOW, 0);
    int ok = fd >= 0 && lossless_pack_ok(fd) && lossless_pack_sized(fd, LOSSLESS_PACK_W, LOSSLESS_PACK_H) && sha256_file_hex(tmp, sha) == 0;
    if (fd >= 0)
        close(fd);
    if (!ok)
        return "lossless.convert_bad";
    pthread_mutex_lock(&g_lock);
    const char *why = lossless_convert_wanted(order) ? place_pack(tmp) : "error.cancelled";
    pthread_mutex_unlock(&g_lock);
    return why;
}

const char *lossless_take_size(const char *tmp, const char *model, int width, int height)
{
    char dst[PS5T_PATH_MAX];
    int fd = fs_open_regular(tmp, O_RDONLY | O_NOFOLLOW, 0);
    int ok = fd >= 0 && lossless_pack_ok(fd) && lossless_pack_sized(fd, width, height);
    if (fd >= 0)
        close(fd);
    if (!ok)
        return "lossless.convert_bad";
    ps5t_path(dst, sizeof(dst), "%s/%dx%d-%s.ngp", LOSSLESS_DIR, width, height, model);
    pthread_mutex_lock(&g_lock);
    const char *why = place(tmp, dst, 0600);
    pthread_mutex_unlock(&g_lock);
    return why;
}

static const char *accept_file(const char *tmp)
{
    int fd = fs_open_regular(tmp, O_RDONLY | O_NOFOLLOW, 0);
    if (fd < 0)
        return "lossless.write_failed";
    lossless_dll dll;
    int pack = lossless_is_pack(fd);
    const char *why = pack ? (lossless_pack_ok(fd) ? NULL : "lossless.bad_pack") : lossless_dll_read(fd, &dll);
    close(fd);
    if (why)
        return why;
    if (pack)
        lossless_convert_forget(0);
    pthread_mutex_lock(&g_lock);
    if (pack) {
        why = place_pack(tmp);
    } else {
        char dst[PS5T_PATH_MAX];
        dll_path(dll.kind, dst, sizeof(dst));
        why = place(tmp, dst, 0600);
    }
    pthread_mutex_unlock(&g_lock);
    if (!why && !pack)
        lossless_convert_imported(lossless_models());
    return why;
}

static void finish(http_ctx *c, const char *tmp, const char *why)
{
    if (!why)
        why = accept_file(tmp);
    if (why) {
        unlink(tmp);
        refuse(c, why);
        return;
    }
    changes_bump(CH_PAYLOADS);
    reply(c);
}

void h_lossless_get(http_ctx *c)
{
    reply(c);
}

void h_lossless_put(http_ctx *c)
{
    char tmp[PS5T_PATH_MAX];
    const char *why = prepare((uint64_t)c->content_length, tmp, sizeof(tmp));
    if (why) {
        refuse(c, why);
        return;
    }
    int e = http_save_body(c, tmp, 0600);
    if (e == HTTP_BODY_CUT)
        return;
    finish(c, tmp, e ? write_error(e) : NULL);
}

void h_lossless_import(http_ctx *c)
{
    char norm[PS5T_PATH_MAX], src[PS5T_PATH_MAX], tmp[PS5T_PATH_MAX];
    jval *o = json_parse(c->body ? c->body : "", c->body_len);
    const char *path = json_str(o, "path", "");
    int ok = path[0] && vfs_resolve("/", path, norm, sizeof(norm), src, sizeof(src)) == 0 && !vfs_is_private(norm) && fs_is_file(src);
    json_free(o);
    if (!ok) {
        http_error(c, 400, "error.invalid_path");
        return;
    }
    const char *why = prepare((uint64_t)fs_size(src), tmp, sizeof(tmp));
    if (why) {
        refuse(c, why);
        return;
    }
    finish(c, tmp, fs_copy(src, tmp, 0600) != 0 ? write_error(errno) : NULL);
}

void h_lossless_delete(http_ctx *c)
{
    char dir[PS5T_PATH_MAX], pack[PS5T_PATH_MAX];
    ps5t_path(dir, sizeof(dir), LOSSLESS_DIR);
    ps5t_path(pack, sizeof(pack), LOSSLESS_PACK);
    lossless_convert_forget(1);
    pthread_mutex_lock(&g_lock);
    struct stat st;
    int failed = lstat(dir, &st) == 0 && fs_remove_tree(dir) != 0 && fs_remove_tree(dir) != 0;
    if (unlink(pack) != 0 && errno != ENOENT && errno != ENOTDIR)
        failed = 1;
    pthread_mutex_unlock(&g_lock);
    changes_bump(CH_PAYLOADS);
    if (failed)
        refuse(c, "lossless.write_failed");
    else
        reply(c);
}

void lossless_init(void)
{
    char dir[PS5T_PATH_MAX], path[PS5T_PATH_MAX];
    ps5t_path(dir, sizeof(dir), LOSSLESS_DIR);
    DIR *d = opendir(dir);
    if (!d)
        return;
    for (struct dirent *e; (e = readdir(d));)
        if (glob_match(".ps5t-*.tmp", e->d_name) && snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) < (int)sizeof(path) && unlink(path) == 0)
            log_msg("lossless: unfinished import removed");
    closedir(d);
}
