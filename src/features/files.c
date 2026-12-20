#include "files.h"
#include "payloads.h"
#include "../core/arc.h"
#include "../core/changes.h"
#include "../core/fspolicy.h"
#include "../core/jobs.h"
#include "../core/json.h"
#include "../core/log.h"
#include "../core/vfs.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#define FS_MAX_ENTRIES 5000
#define FS_TEXT_MAX (512 * 1024)
#define FS_IO_BLOCK (256 * 1024)
#define FS_MAX_PATHS 64

typedef struct {
    char norm[PS5T_PATH_MAX];
    char real[PS5T_PATH_MAX];
} fs_path;

static int resolve(const char *in, fs_path *p)
{
    if (!in || !in[0])
        return -1;
    if (vfs_resolve("/", in, p->norm, sizeof(p->norm), p->real, sizeof(p->real)) != 0)
        return -1;
    return vfs_is_private(p->norm) ? -1 : 0;
}

static int protected_path(const char *norm)
{
    if (strcmp(norm, "/") == 0)
        return 1;
    return strchr(norm + 1, '/') == NULL;
}

static int parent_writable(const char *norm)
{
    char dir[PS5T_PATH_MAX];
    str_copy(dir, sizeof(dir), norm);
    char *sl = strrchr(dir, '/');
    if (sl && sl != dir)
        *sl = 0;
    else
        str_copy(dir, sizeof(dir), "/");
    return fsp_may_write(dir) && fsp_may_write(norm);
}

static int query_path(http_ctx *c, const char *key, fs_path *p)
{
    char raw[PS5T_PATH_MAX];
    if (http_query(c, key, raw, sizeof(raw)) != 0 || resolve(raw, p) != 0) {
        http_error(c, 400, "error.invalid_path");
        return -1;
    }
    return 0;
}

static jval *body(http_ctx *c)
{
    jval *o = json_parse(c->body ? c->body : "", c->body_len);
    if (!o)
        http_error(c, 400, "error.bad_request");
    return o;
}

static void reply_ok(http_ctx *c)
{
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "{\"ok\":true}");
    http_json(c, 200, &b);
    sb_free(&b);
}

static void fs_changed(http_ctx *c)
{
    changes_bump(CH_FS);
    reply_ok(c);
}

static void reply_job(http_ctx *c, int id)
{
    if (id == -2) {
        http_error(c, 400, "error.bad_request");
        return;
    }
    if (id < 0) {
        http_error(c, 503, "error.busy");
        return;
    }
    sbuf b;
    sb_init(&b);
    sb_printf(&b, "{\"ok\":true,\"job\":%d}", id);
    http_json(c, 202, &b);
    sb_free(&b);
}

static void errno_error(http_ctx *c, int e)
{
    if (e == ENOENT)
        http_error(c, 404, "error.not_found");
    else if (e == EEXIST || e == ENOTEMPTY)
        http_error(c, 409, e == EEXIST ? "error.exists" : "error.not_empty");
    else if (e == EACCES || e == EPERM || e == EROFS)
        http_error(c, 403, "error.permission_denied");
    else if (e == ENOSPC)
        http_error(c, 507, "error.no_space");
    else if (e == EXDEV)
        http_error(c, 409, "error.cross_device");
    else
        http_error(c, 500, "error.io");
}

static void place(sbuf *b, int *n, const char *path, const char *key, int space)
{
    char real[PS5T_PATH_MAX];
    if (vfs_real(path, real, sizeof(real)) != 0 || !fs_is_dir(real) || !fsp_drive_mounted(path))
        return;
    if ((*n)++)
        sb_putc(b, ',');
    sb_puts(b, "{\"path\":");
    sb_json_str(b, path);
    sb_puts(b, ",\"key\":");
    sb_json_str(b, key);
    int64_t avail = space ? fs_avail_bytes(real) : -1, total = space ? fs_total_bytes(real) : -1;
    if (avail >= 0 && total >= 0)
        sb_printf(b, ",\"free\":%lld,\"total\":%lld", (long long)avail, (long long)total);
    sb_putc(b, '}');
}

void files_places_json(sbuf *b, int space)
{
    int n = 0;
    sb_puts(b, "{\"places\":[");
    place(b, &n, "/data", "places.data", space);
    place(b, &n, "/user/home", "places.users", space);
    place(b, &n, "/data/homebrew", "places.homebrew", space);
    place(b, &n, "/data/ps5_autoloader", "places.autoloader", space);
    place(b, &n, "/user/download", "places.downloads", space);
    place(b, &n, "/mnt/ext0", "places.extended", space);
    for (int i = 0; i < 8; i++) {
        char p[24];
        snprintf(p, sizeof(p), "/mnt/usb%d", i);
        place(b, &n, p, "places.usb", space);
    }
    place(b, &n, "/", "places.root", space);
    sb_puts(b, "]}");
}

void h_fs_places(http_ctx *c)
{
    sbuf b;
    sb_init(&b);
    files_places_json(&b, 1);
    http_json(c, 200, &b);
    sb_free(&b);
}

typedef struct {
    char *name;
    int dir;
    int link;
    int64_t size;
    int64_t mtime;
} entry;

static int entry_cmp(const void *a, const void *b)
{
    const entry *x = a, *y = b;
    if (x->dir != y->dir)
        return y->dir - x->dir;
    return strcasecmp(x->name, y->name);
}

void h_fs_list(http_ctx *c)
{
    fs_path p;
    if (query_path(c, "path", &p) != 0)
        return;
    DIR *d = opendir(p.real);
    if (!d) {
        errno_error(c, errno);
        return;
    }
    entry *list = calloc(FS_MAX_ENTRIES, sizeof(entry));
    if (!list) {
        closedir(d);
        http_error(c, 500, "error.out_of_memory");
        return;
    }
    int n = 0, truncated = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
            continue;
        if (n >= FS_MAX_ENTRIES) {
            truncated = 1;
            break;
        }
        char full[PS5T_PATH_MAX], norm[PS5T_PATH_MAX];
        snprintf(norm, sizeof(norm), "%s/%s", strcmp(p.norm, "/") ? p.norm : "", de->d_name);
        if (vfs_is_private(norm))
            continue;
        snprintf(full, sizeof(full), "%s/%s", strcmp(p.real, "/") ? p.real : "", de->d_name);
        struct stat st;
        if (lstat(full, &st) != 0)
            continue;
        entry *e = &list[n];
        e->link = S_ISLNK(st.st_mode);
        if (e->link) {
            struct stat t;
            if (stat(full, &t) == 0)
                st = t;
        }
        e->name = strdup(de->d_name);
        if (!e->name)
            break;
        e->dir = S_ISDIR(st.st_mode);
        e->size = S_ISREG(st.st_mode) ? (int64_t)st.st_size : 0;
        e->mtime = (int64_t)st.st_mtime;
        n++;
    }
    closedir(d);
    qsort(list, (size_t)n, sizeof(entry), entry_cmp);
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "{\"path\":");
    sb_json_str(&b, p.norm);
    sb_puts(&b, ",\"entries\":[");
    for (int i = 0; i < n; i++) {
        if (i)
            sb_putc(&b, ',');
        sb_puts(&b, "{\"name\":");
        sb_json_str(&b, list[i].name);
        sb_printf(&b, ",\"dir\":%s,\"link\":%s,\"size\":%lld,\"mtime\":%lld}", list[i].dir ? "true" : "false",
                  list[i].link ? "true" : "false", (long long)list[i].size, (long long)list[i].mtime);
        free(list[i].name);
    }
    free(list);
    sb_printf(&b, "],\"truncated\":%s}", truncated ? "true" : "false");
    http_json(c, 200, &b);
    sb_free(&b);
}

void h_fs_stat(http_ctx *c)
{
    fs_path p;
    if (query_path(c, "path", &p) != 0)
        return;
    struct stat st;
    if (lstat(p.real, &st) != 0) {
        errno_error(c, errno);
        return;
    }
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "{\"path\":");
    sb_json_str(&b, p.norm);
    sb_printf(&b, ",\"dir\":%s,\"link\":%s,\"size\":%lld,\"mtime\":%lld,\"mode\":%u,\"uid\":%u,\"gid\":%u", S_ISDIR(st.st_mode) ? "true" : "false",
              S_ISLNK(st.st_mode) ? "true" : "false", (long long)st.st_size, (long long)st.st_mtime,
              (unsigned)(st.st_mode & 07777), (unsigned)st.st_uid, (unsigned)st.st_gid);
    char fmt[64] = "";
    if (S_ISREG(st.st_mode) && arc_detect(p.real, fmt, sizeof(fmt)) == 0) {
        sb_puts(&b, ",\"archive\":");
        sb_json_str(&b, fmt);
    }
    int64_t avail = fs_avail_bytes(p.real), total = fs_total_bytes(p.real);
    if (avail >= 0 && total >= 0)
        sb_printf(&b, ",\"free\":%lld,\"total\":%lld", (long long)avail, (long long)total);
    sb_putc(&b, '}');
    http_json(c, 200, &b);
    sb_free(&b);
}

void h_fs_read(http_ctx *c)
{
    fs_path p;
    if (query_path(c, "path", &p) != 0)
        return;
    if (!fs_is_file(p.real)) {
        http_error(c, 404, "error.not_found");
        return;
    }
    if (fs_size(p.real) > FS_TEXT_MAX) {
        http_error(c, 413, "error.too_large");
        return;
    }
    char *text = NULL;
    size_t len = 0;
    if (fs_read_all(p.real, &text, &len, FS_TEXT_MAX) != 0) {
        errno_error(c, errno);
        return;
    }
    int binary = memchr(text, 0, len) != NULL;
    sbuf b;
    sb_init(&b);
    sb_printf(&b, "{\"binary\":%s,\"text\":", binary ? "true" : "false");
    sb_json_str(&b, binary ? "" : text);
    sb_putc(&b, '}');
    free(text);
    http_json(c, 200, &b);
    sb_free(&b);
}

void h_fs_write(http_ctx *c)
{
    jval *o = body(c);
    if (!o)
        return;
    fs_path p;
    const jval *t = json_get(o, "text");
    if (resolve(json_str(o, "path", ""), &p) != 0 || !t || t->t != J_STR || fs_is_dir(p.real) || !parent_writable(p.norm) ||
        !fsp_may_write(p.norm)) {
        json_free(o);
        http_error(c, 400, "error.invalid_path");
        return;
    }
    size_t len = strlen(t->s);
    struct stat old;
    mode_t mode = lstat(p.real, &old) == 0 && S_ISREG(old.st_mode) ? (old.st_mode & 0777) : 0644;
    int rc = len > FS_TEXT_MAX ? -1 : fs_write_atomic(p.real, t->s, len, mode);
    int e = errno;
    json_free(o);
    if (rc != 0)
        errno_error(c, len > FS_TEXT_MAX ? EFBIG : e);
    else
        fs_changed(c);
}

void h_fs_mkdir(http_ctx *c)
{
    jval *o = body(c);
    if (!o)
        return;
    fs_path p;
    int ok = resolve(json_str(o, "path", ""), &p) == 0 && parent_writable(p.norm);
    json_free(o);
    if (!ok) {
        http_error(c, 400, "error.invalid_path");
        return;
    }
    if (mkdir(p.real, 0777) != 0)
        errno_error(c, errno);
    else
        fs_changed(c);
}

void h_fs_rename(http_ctx *c)
{
    jval *o = body(c);
    if (!o)
        return;
    fs_path a, b;
    int ok = resolve(json_str(o, "from", ""), &a) == 0 && resolve(json_str(o, "to", ""), &b) == 0 &&
             !protected_path(a.norm) && fsp_may_remove(a.norm) && fsp_may_remove(b.norm) && parent_writable(b.norm);
    json_free(o);
    if (!ok) {
        http_error(c, 400, "error.invalid_path");
        return;
    }
    struct stat st, sa;
    if (lstat(b.real, &st) == 0 &&
        !(strcasecmp(a.real, b.real) == 0 && lstat(a.real, &sa) == 0 && sa.st_dev == st.st_dev && sa.st_ino == st.st_ino)) {
        http_error(c, 409, "error.exists");
        return;
    }
    if (fs_rename(a.real, b.real) != 0)
        errno_error(c, errno);
    else
        fs_changed(c);
}

typedef struct {
    int op;
    int n;
    char fmt[16];
    fs_path dest;
    fs_path src[FS_MAX_PATHS];
} fs_op;

enum { OP_DELETE, OP_COPY, OP_MOVE, OP_EXTRACT, OP_COMPRESS };

static int copy_file(const char *src, const char *dst, volatile int *cancel, uint64_t *bytes)
{
    int in = fs_open_regular(src, O_RDONLY | O_NOFOLLOW, 0);
    if (in < 0)
        return -1;
    char tmp[PS5T_PATH_MAX];
    struct stat before;
    if (fstat(in, &before) != 0 || fs_tmp_name(dst, tmp, sizeof(tmp)) != 0) {
        close(in);
        return -1;
    }
    int out = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644);
    if (out < 0) {
        close(in);
        return -1;
    }
    char *buf = malloc(FS_IO_BLOCK);
    int rc = buf ? 0 : -1;
    ssize_t r;
    while (rc == 0 && (r = read(in, buf, FS_IO_BLOCK)) != 0) {
        if (r < 0 || (cancel && *cancel)) {
            rc = -1;
            break;
        }
        for (ssize_t off = 0; off < r;) {
            ssize_t w = write(out, buf + off, (size_t)(r - off));
            if (w < 0) {
                if (errno == EINTR)
                    continue;
                rc = -1;
                break;
            }
            off += w;
        }
        if (bytes)
            *bytes += (uint64_t)r;
    }
    free(buf);
    struct stat after;
    if (rc == 0 && (fstat(in, &after) != 0 || after.st_size != before.st_size || after.st_mtime != before.st_mtime)) {
        errno = EBUSY;
        rc = -1;
    }
    close(in);
    if (rc == 0 && fsync(out) != 0)
        rc = -1;
    if (close(out) != 0)
        rc = -1;
    if (rc == 0 && rename(tmp, dst) != 0)
        rc = -1;
    if (rc != 0) {
        int e = errno;
        unlink(tmp);
        errno = e;
    } else {
        fs_sync_parent(dst);
    }
    return rc;
}

static int copy_tree_depth(const char *src, const char *dst, volatile int *cancel, uint64_t *bytes, unsigned *skipped,
                           int depth, dev_t dev)
{
    struct stat st;
    if (lstat(src, &st) != 0)
        return -1;
    if (S_ISREG(st.st_mode))
        return copy_file(src, dst, cancel, bytes);
    if (depth == 0)
        dev = st.st_dev;
    if (!fsp_descend(&st, dev) || depth > 64) {
        if (skipped)
            (*skipped)++;
        return 0;
    }
    if (mkdir(dst, 0777) != 0 && errno != EEXIST)
        return -1;
    DIR *d = opendir(src);
    if (!d)
        return -1;
    int rc = 0;
    struct dirent *de;
    while (rc == 0 && (de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
            continue;
        if (cancel && *cancel) {
            rc = -1;
            break;
        }
        char a[PS5T_PATH_MAX], b[PS5T_PATH_MAX];
        if (snprintf(a, sizeof(a), "%s/%s", src, de->d_name) >= (int)sizeof(a) ||
            snprintf(b, sizeof(b), "%s/%s", dst, de->d_name) >= (int)sizeof(b)) {
            rc = -1;
            break;
        }
        rc = copy_tree_depth(a, b, cancel, bytes, skipped, depth + 1, dev);
    }
    closedir(d);
    return rc;
}

int fs_copy_tree(const char *src, const char *dst, volatile int *cancel, uint64_t *bytes, unsigned *skipped)
{
    return copy_tree_depth(src, dst, cancel, bytes, skipped, 0, 0);
}

static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

static int extract_allow(const char *rel, void *ctx)
{
    const char *dest = ctx;
    char norm[PS5T_PATH_MAX];
    return vfs_normalize(dest, rel, norm, sizeof(norm)) == 0 && fsp_may_write(norm);
}

static void arc_progress(void *ctx, uint64_t done, uint64_t total)
{
    if (total)
        job_progress(ctx, (int)(done * 100 / total), "job.extracting", NULL);
}

static int op_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    fs_op *op = arg;
    volatile int *cancel = job_cancel_flag(j);
    uint64_t bytes = 0, files = 0;
    unsigned skipped = 0;
    int rc = 0;
    if (op->op == OP_COMPRESS) {
        const char *rels[FS_MAX_PATHS];
        char parent[PS5T_PATH_MAX];
        str_copy(parent, sizeof(parent), op->src[0].real);
        char *sl = strrchr(parent, '/');
        if (sl)
            *sl = 0;
        for (int i = 0; i < op->n; i++)
            rels[i] = base_name(op->src[i].real);
        job_progress(j, -1, "job.compressing", base_name(op->dest.norm));
        uint64_t need = 0;
        for (int i = 0; i < op->n; i++)
            need += fs_tree_bytes(op->src[i].real);
        char ddir[PS5T_PATH_MAX];
        str_copy(ddir, sizeof(ddir), op->dest.real);
        char *dsl = strrchr(ddir, '/');
        if (dsl && dsl != ddir)
            *dsl = 0;
        if (!fs_space_ok(ddir, need / 2, fsp_space_margin(op->dest.norm))) {
            str_copy(err, cap, "error.no_space");
            return -1;
        }
        arc_opts o;
        memset(&o, 0, sizeof(o));
        o.cancel = cancel;
        return arc_create(op->dest.real, op->fmt, parent[0] ? parent : "/", rels, op->n, &o, err, cap);
    }
    if (op->op == OP_COPY || op->op == OP_MOVE) {
        uint64_t need = 0;
        for (int i = 0; i < op->n; i++) {
            char probe[PS5T_PATH_MAX];
            snprintf(probe, sizeof(probe), "%s/%s", op->dest.real, base_name(op->src[i].real));
            if (op->op == OP_COPY || !fs_same_device(op->src[i].real, probe))
                need += fs_tree_bytes(op->src[i].real);
        }
        if (need && !fs_space_ok(op->dest.real, need, fsp_space_margin(op->dest.norm))) {
            str_copy(err, cap, "error.no_space");
            return -1;
        }
    }
    for (int i = 0; i < op->n && rc == 0; i++) {
        if (*cancel) {
            rc = -1;
            str_copy(err, cap, "error.cancelled");
            break;
        }
        const fs_path *s = &op->src[i];
        job_progress(j, i * 100 / op->n, op->op == OP_DELETE ? "job.deleting" : op->op == OP_EXTRACT ? "job.extracting" : "job.copying",
                     base_name(s->norm));
        if (op->op == OP_DELETE) {
            if (fs_remove_tree(s->real) != 0) {
                rc = -1;
                str_copy(err, cap, "error.delete_failed");
            }
            continue;
        }
        if (op->op == OP_EXTRACT) {
            arc_opts o;
            memset(&o, 0, sizeof(o));
            o.cancel = cancel;
            int64_t avail = fs_avail_bytes(op->dest.real);
            uint64_t margin = fsp_space_margin(op->dest.norm);
            if (avail >= 0) {
                if ((uint64_t)avail <= margin) {
                    rc = -1;
                    str_copy(err, cap, "error.no_space");
                    break;
                }
                o.max_bytes = (uint64_t)avail - margin;
            }
            o.progress = arc_progress;
            o.progress_ctx = j;
            uint64_t n = 0;
            rc = arc_extract(s->real, op->dest.real, extract_allow, op->dest.norm, &o, &n, err, cap);
            if (rc != 0 && o.max_bytes && strcmp(err, "error.too_large") == 0)
                str_copy(err, cap, "error.no_space");
            files += n;
            continue;
        }
        char dst[PS5T_PATH_MAX], dnorm[PS5T_PATH_MAX];
        snprintf(dst, sizeof(dst), "%s/%s", op->dest.real, base_name(s->real));
        snprintf(dnorm, sizeof(dnorm), "%s/%s", strcmp(op->dest.norm, "/") ? op->dest.norm : "", base_name(s->norm));
        if (fsp_within(op->dest.norm, s->norm) || strcmp(s->norm, dnorm) == 0 || vfs_covers_private(dnorm) || !fsp_may_write(dnorm)) {
            rc = -1;
            str_copy(err, cap, "error.invalid_path");
            break;
        }
        struct stat st;
        if (lstat(dst, &st) == 0) {
            rc = -1;
            str_copy(err, cap, "error.exists");
            break;
        }
        if (op->op == OP_MOVE) {
            if (fs_rename(s->real, dst) == 0) {
                files++;
                continue;
            }
            if (errno != EXDEV) {
                rc = -1;
                str_copy(err, cap, errno == ENOSPC ? "error.no_space" : "error.io");
                break;
            }
        }
        unsigned skip = 0;
        if (fs_copy_tree(s->real, dst, cancel, &bytes, &skip) != 0) {
            rc = -1;
            str_copy(err, cap, *cancel ? "error.cancelled" : errno == ENOSPC ? "error.no_space" : "error.copy_failed");
            break;
        }
        skipped += skip;
        if (op->op == OP_MOVE && skip) {
            fs_remove_tree(dst);
            rc = -1;
            str_copy(err, cap, "error.move_skipped");
            break;
        }
        if (op->op == OP_MOVE && fs_remove_tree(s->real) != 0) {
            rc = -1;
            str_copy(err, cap, "error.delete_failed");
            break;
        }
        files++;
    }
    sb_printf(res, "{\"files\":%llu,\"bytes\":%llu,\"skipped\":%u}", (unsigned long long)files, (unsigned long long)bytes,
              skipped);
    return rc;
}

static void submit_op(http_ctx *c, int kind)
{
    jval *o = body(c);
    if (!o)
        return;
    fs_op *op = calloc(1, sizeof(*op));
    if (!op) {
        json_free(o);
        http_error(c, 500, "error.out_of_memory");
        return;
    }
    op->op = kind;
    int bad = 0;
    const jval *arr = json_get(o, "paths");
    if (arr && arr->t == J_ARR) {
        for (jval *it = arr->child; it && !bad; it = it->next) {
            if (it->t != J_STR || op->n >= FS_MAX_PATHS || resolve(it->s, &op->src[op->n]) != 0)
                bad = 1;
            else if (kind != OP_EXTRACT && kind != OP_COMPRESS && protected_path(op->src[op->n].norm))
                bad = 1;
            else if (kind != OP_EXTRACT && vfs_covers_private(op->src[op->n].norm))
                bad = 1;
            else if ((kind == OP_DELETE || kind == OP_MOVE) && !fsp_may_remove(op->src[op->n].norm))
                bad = 1;
            else if (kind == OP_EXTRACT && !fs_is_file(op->src[op->n].real))
                bad = 1;
            else
                op->n++;
        }
    } else if (json_str(o, "path", NULL)) {
        bad = resolve(json_str(o, "path", ""), &op->src[0]) != 0;
        op->n = bad ? 0 : 1;
        if (!bad && kind != OP_EXTRACT && kind != OP_COMPRESS && protected_path(op->src[0].norm))
            bad = 1;
        if (!bad && kind != OP_EXTRACT && vfs_covers_private(op->src[0].norm))
            bad = 1;
        if (!bad && (kind == OP_DELETE || kind == OP_MOVE) && !fsp_may_remove(op->src[0].norm))
            bad = 1;
        if (!bad && kind == OP_EXTRACT && !fs_is_file(op->src[0].real))
            bad = 1;
    }
    if (op->n == 0)
        bad = 1;
    if (!bad && kind != OP_DELETE) {
        if (resolve(json_str(o, "to", ""), &op->dest) != 0 || (kind == OP_COMPRESS && vfs_covers_private(op->dest.norm)) ||
            (kind == OP_COMPRESS ? !parent_writable(op->dest.norm) : !fsp_may_write(op->dest.norm)))
            bad = 1;
        else if (kind == OP_COMPRESS) {
            const char *f = json_str(o, "format", "zip");
            str_copy(op->fmt, sizeof(op->fmt), f);
            struct stat st;
            if (lstat(op->dest.real, &st) == 0)
                bad = 2;
            for (int i = 1; i < op->n && !bad; i++) {
                char a[PS5T_PATH_MAX], b[PS5T_PATH_MAX];
                str_copy(a, sizeof(a), op->src[0].norm);
                str_copy(b, sizeof(b), op->src[i].norm);
                *strrchr(a, '/') = 0;
                *strrchr(b, '/') = 0;
                if (strcmp(a, b) != 0)
                    bad = 1;
            }
        } else if (!fs_is_dir(op->dest.real) && kind != OP_EXTRACT) {
            bad = 1;
        }
    }
    json_free(o);
    if (bad) {
        free(op);
        http_error(c, bad == 2 ? 409 : 400, bad == 2 ? "error.exists" : "error.invalid_path");
        return;
    }
    static const char *const types[] = {"fs.delete", "fs.copy", "fs.move", "fs.extract", "fs.compress"};
    reply_job(c, jobs_submit_key(types[kind], NULL, LANE_LOCAL, op_job, op, free));
}

void h_fs_delete(http_ctx *c)
{
    submit_op(c, OP_DELETE);
}

void h_fs_copy(http_ctx *c)
{
    submit_op(c, OP_COPY);
}

void h_fs_move(http_ctx *c)
{
    submit_op(c, OP_MOVE);
}

void h_fs_extract(http_ctx *c)
{
    submit_op(c, OP_EXTRACT);
}

void h_fs_compress(http_ctx *c)
{
    submit_op(c, OP_COMPRESS);
}

void h_fs_archive(http_ctx *c)
{
    fs_path p;
    if (query_path(c, "path", &p) != 0)
        return;
    if (!fs_is_file(p.real)) {
        http_error(c, 415, "error.not_archive");
        return;
    }
    sbuf b;
    sb_init(&b);
    if (arc_list_json(p.real, &b, 2000) != 0 && b.len == 0) {
        sb_free(&b);
        http_error(c, 415, "error.not_archive");
        return;
    }
    http_json(c, 200, &b);
    sb_free(&b);
}

void h_fs_sendelf(http_ctx *c)
{
    jval *o = body(c);
    if (!o)
        return;
    fs_path p;
    int ok = resolve(json_str(o, "path", ""), &p) == 0;
    int force = json_bool(o, "force", 0);
    json_free(o);
    if (!ok) {
        http_error(c, 400, "error.invalid_path");
        return;
    }
    reply_job(c, payloads_send_path_submit_ex(p.real, force));
}

static void header_name(char *out, size_t cap, const char *name)
{
    size_t o = 0;
    for (const char *s = name; *s && o + 2 < cap; s++)
        out[o++] = (*s == '"' || *s == '\\' || (unsigned char)*s < 0x20 || (unsigned char)*s >= 0x7f) ? '_' : *s;
    out[o] = 0;
}

void h_fs_download(http_ctx *c)
{
    fs_path p;
    if (query_path(c, "path", &p) != 0)
        return;
    int fd = fs_open_regular(p.real, O_RDONLY | O_NOFOLLOW, 0);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) != 0) {
        int e = errno;
        if (fd >= 0)
            close(fd);
        errno_error(c, e == EISDIR || e == EPERM || e == ELOOP ? ENOENT : e);
        return;
    }
    long long size = (long long)st.st_size, start = 0, end = size - 1;
    int partial = 0;
    if (strncmp(c->range, "bytes=", 6) == 0 && size > 0) {
        long long a = -1, b = -1;
        const char *r = c->range + 6;
        if (*r == '-') {
            b = strtoll(r + 1, NULL, 10);
            if (b > 0) {
                start = size > b ? size - b : 0;
                partial = 1;
            }
        } else {
            char *e = NULL;
            a = strtoll(r, &e, 10);
            if (e && *e == '-') {
                if (e[1])
                    b = strtoll(e + 1, NULL, 10);
                if (a >= 0 && a < size && (!e[1] || b >= a)) {
                    start = a;
                    if (b >= a && b < size)
                        end = b;
                    partial = 1;
                }
            }
        }
        if (!partial) {
            close(fd);
            char extra[64];
            snprintf(extra, sizeof(extra), "Content-Range: bytes */%lld\r\n", size);
            http_send(c, 416, "text/plain", "", 0, extra);
            return;
        }
    }
    char name[256], extra[512];
    header_name(name, sizeof(name), base_name(p.norm));
    int n = snprintf(extra, sizeof(extra), "Content-Disposition: attachment; filename=\"%s\"\r\nAccept-Ranges: bytes\r\n", name);
    if (partial && n > 0 && (size_t)n < sizeof(extra))
        snprintf(extra + n, sizeof(extra) - (size_t)n, "Content-Range: bytes %lld-%lld/%lld\r\n", start, end, size);
    long long len = size ? end - start + 1 : 0;
    if (http_send_head(c, partial ? 206 : 200, "application/octet-stream", len, extra) != 0 ||
        (start && lseek(fd, (off_t)start, SEEK_SET) < 0)) {
        close(fd);
        return;
    }
    char *buf = malloc(FS_IO_BLOCK);
    while (buf && len > 0) {
        ssize_t r = read(fd, buf, len < FS_IO_BLOCK ? (size_t)len : FS_IO_BLOCK);
        if (r <= 0 || http_write(c, buf, (size_t)r) != 0)
            break;
        len -= r;
    }
    free(buf);
    close(fd);
}

void h_fs_upload(http_ctx *c)
{
    fs_path dir;
    char name[256] = "", ow[8] = "";
    if (query_path(c, "dir", &dir) != 0)
        return;
    http_query(c, "name", name, sizeof(name));
    http_query(c, "overwrite", ow, sizeof(ow));
    if (!is_safe_name(name) || !fs_is_dir(dir.real) || !fsp_may_write(dir.norm)) {
        http_error(c, 400, "error.invalid_path");
        return;
    }
    char dst[PS5T_PATH_MAX], norm[PS5T_PATH_MAX], tmp[PS5T_PATH_MAX];
    snprintf(norm, sizeof(norm), "%s/%s", strcmp(dir.norm, "/") ? dir.norm : "", name);
    if (vfs_is_private(norm) || snprintf(dst, sizeof(dst), "%s/%s", dir.real, name) >= (int)sizeof(dst)) {
        http_error(c, 400, "error.invalid_path");
        return;
    }
    struct stat st;
    if (lstat(dst, &st) == 0 && (strcmp(ow, "1") != 0 || !S_ISREG(st.st_mode))) {
        http_error(c, 409, "error.exists");
        return;
    }
    if (!fs_space_ok(dir.real, (uint64_t)c->content_length, fsp_space_margin(dir.norm))) {
        http_error(c, 507, "error.no_space");
        return;
    }
    if (fs_tmp_name(dst, tmp, sizeof(tmp)) != 0) {
        http_error(c, 400, "error.invalid_path");
        return;
    }
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644);
    if (fd < 0) {
        errno_error(c, errno);
        return;
    }
    char *buf = malloc(FS_IO_BLOCK);
    int rc = buf ? 0 : -1, e = 0;
    while (rc == 0 && c->consumed < c->content_length) {
        long r = http_read_body(c, buf, FS_IO_BLOCK);
        if (r <= 0) {
            rc = -1;
            e = EIO;
            break;
        }
        for (long off = 0; off < r;) {
            ssize_t w = write(fd, buf + off, (size_t)(r - off));
            if (w < 0) {
                if (errno == EINTR)
                    continue;
                rc = -1;
                e = errno;
                break;
            }
            off += w;
        }
    }
    free(buf);
    if (rc == 0 && fsync(fd) != 0) {
        rc = -1;
        e = errno;
    }
    if (close(fd) != 0 && rc == 0) {
        rc = -1;
        e = errno;
    }
    if (rc == 0 && rename(tmp, dst) != 0) {
        rc = -1;
        e = errno;
    }
    if (rc == 0)
        fs_sync_parent(dst);
    if (rc != 0) {
        unlink(tmp);
        if (e == EIO)
            return;
        errno_error(c, e);
        return;
    }
    sbuf b;
    sb_init(&b);
    changes_bump(CH_FS);
    sb_puts(&b, "{\"ok\":true,\"path\":");
    sb_json_str(&b, norm);
    sb_printf(&b, ",\"size\":%llu}", (unsigned long long)c->content_length);
    http_json(c, 200, &b);
    sb_free(&b);
}
