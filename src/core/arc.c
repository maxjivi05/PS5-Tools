#include "arc.h"
#include "log.h"

#include <archive.h>
#include <archive_entry.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define ARC_BLOCK (256 * 1024)

static struct archive *open_reader(const char *path)
{
    struct archive *a = archive_read_new();
    if (!a)
        return NULL;
    archive_read_support_filter_all(a);
    archive_read_support_format_all(a);
    if (archive_read_open_filename(a, path, ARC_BLOCK) != ARCHIVE_OK) {
        archive_read_free(a);
        return NULL;
    }
    return a;
}

int arc_detect(const char *path, char *fmt, size_t cap)
{
    struct archive *a = open_reader(path);
    if (!a)
        return -1;
    struct archive_entry *e;
    int r = archive_read_next_header(a, &e);
    if (r != ARCHIVE_OK && r != ARCHIVE_WARN) {
        archive_read_free(a);
        return -1;
    }
    const char *name = archive_format_name(a);
    const char *filter = archive_filter_count(a) > 1 ? archive_filter_name(a, 0) : NULL;
    if (filter && strcmp(filter, "none") != 0)
        snprintf(fmt, cap, "%s+%s", name ? name : "?", filter);
    else
        str_copy(fmt, cap, name ? name : "?");
    archive_read_free(a);
    return 0;
}

int arc_is_archive(const char *path)
{
    char f[64];
    return fs_is_file(path) && arc_detect(path, f, sizeof(f)) == 0;
}

int arc_safe_rel(const char *name, char *out, size_t cap)
{
    if (!name || !name[0])
        return -1;
    while (name[0] == '.' && name[1] == '/')
        name += 2;
    if (name[0] == '/' || name[0] == '\\' || strchr(name, '\\') || (name[0] && name[1] == ':'))
        return -1;
    size_t o = 0;
    const char *p = name;
    while (*p) {
        const char *s = strchr(p, '/');
        size_t l = s ? (size_t)(s - p) : strlen(p);
        if (l == 2 && p[0] == '.' && p[1] == '.')
            return -1;
        if (l > 0 && !(l == 1 && p[0] == '.')) {
            for (size_t i = 0; i < l; i++)
                if ((unsigned char)p[i] < 0x20)
                    return -1;
            if (o + l + 2 > cap)
                return -1;
            if (o)
                out[o++] = '/';
            memcpy(out + o, p, l);
            o += l;
        }
        p = s ? s + 1 : p + l;
    }
    if (!o)
        return -1;
    out[o] = 0;
    return 0;
}

int arc_list(const char *path, arc_entry_fn cb, void *ctx)
{
    struct archive *a = open_reader(path);
    if (!a)
        return -1;
    struct archive_entry *e;
    int r, rc = 0;
    while ((r = archive_read_next_header(a, &e)) == ARCHIVE_OK || r == ARCHIVE_WARN) {
        const char *n = archive_entry_pathname_utf8(e);
        if (!n)
            n = archive_entry_pathname(e);
        int dir = archive_entry_filetype(e) == AE_IFDIR;
        if (n && cb(n, (uint64_t)archive_entry_size(e), dir, ctx) != 0)
            break;
        archive_read_data_skip(a);
    }
    if (r == ARCHIVE_FATAL || r == ARCHIVE_FAILED)
        rc = -1;
    archive_read_free(a);
    return rc;
}

typedef struct {
    sbuf *out;
    int n;
    int limit;
} list_ctx;

static int list_cb(const char *name, uint64_t size, int is_dir, void *ctx)
{
    list_ctx *c = ctx;
    if (c->n >= c->limit)
        return 1;
    if (c->n++)
        sb_putc(c->out, ',');
    sb_puts(c->out, "{\"name\":");
    sb_json_str(c->out, name);
    sb_printf(c->out, ",\"size\":%llu,\"dir\":%s}", (unsigned long long)size, is_dir ? "true" : "false");
    return 0;
}

int arc_list_json(const char *path, sbuf *out, int limit)
{
    char fmt[64] = "";
    if (arc_detect(path, fmt, sizeof(fmt)) != 0)
        return -1;
    sb_puts(out, "{\"format\":");
    sb_json_str(out, fmt);
    sb_puts(out, ",\"entries\":[");
    list_ctx c = {out, 0, limit > 0 ? limit : 2000};
    int rc = arc_list(path, list_cb, &c);
    sb_printf(out, "],\"truncated\":%s}", c.n >= c.limit ? "true" : "false");
    return rc;
}

static int copy_data(struct archive *a, int fd, const arc_opts *o, uint64_t *done, uint64_t total)
{
    const void *buf;
    size_t len;
    la_int64_t off;
    int64_t pos = 0;
    for (;;) {
        if (o && o->cancel && *o->cancel)
            return -2;
        off = pos;
        int r = archive_read_data_block(a, &buf, &len, &off);
        if (r == ARCHIVE_EOF) {
            if (off <= pos)
                return 0;
            if (o && o->max_bytes && (uint64_t)off > o->max_bytes)
                return -3;
            return ftruncate(fd, off) == 0 ? 0 : -1;
        }
        if (r != ARCHIVE_OK && r != ARCHIVE_WARN)
            return -1;
        if (off != pos) {
            if (o && o->max_bytes && (uint64_t)off > o->max_bytes)
                return -3;
            if (lseek(fd, off, SEEK_SET) < 0)
                return -1;
            pos = off;
        }
        const char *p = buf;
        size_t left = len;
        while (left) {
            ssize_t w = write(fd, p, left);
            if (w < 0) {
                if (errno == EINTR)
                    continue;
                return -1;
            }
            p += w;
            left -= (size_t)w;
        }
        pos += (int64_t)len;
        *done += len;
        if (o && o->max_bytes && *done > o->max_bytes)
            return -3;
        if (o && o->progress)
            o->progress(o->progress_ctx, *done, total);
    }
}

static int mkparents(const char *dest, const char *rel)
{
    char path[PS5T_PATH_MAX];
    if (snprintf(path, sizeof(path), "%s/%s", dest, rel) >= (int)sizeof(path))
        return -1;
    char *slash = strrchr(path, '/');
    if (!slash)
        return 0;
    *slash = 0;
    for (char *p = path + strlen(dest) + 1; p < slash; p++) {
        if (*p != '/')
            continue;
        *p = 0;
        struct stat st;
        if (lstat(path, &st) == 0) {
            if (!S_ISDIR(st.st_mode)) {
                *p = '/';
                return -1;
            }
        } else if (mkdir(path, 0755) != 0 && errno != EEXIST) {
            *p = '/';
            return -1;
        }
        *p = '/';
    }
    struct stat st;
    if (lstat(path, &st) == 0)
        return S_ISDIR(st.st_mode) ? 0 : -1;
    return mkdir(path, 0755) == 0 || errno == EEXIST ? 0 : -1;
}

static uint64_t total_size(const char *path)
{
    uint64_t t = 0;
    struct archive *a = open_reader(path);
    if (!a)
        return 0;
    struct archive_entry *e;
    int r;
    while ((r = archive_read_next_header(a, &e)) == ARCHIVE_OK || r == ARCHIVE_WARN) {
        if (archive_entry_size_is_set(e))
            t += (uint64_t)archive_entry_size(e);
        archive_read_data_skip(a);
    }
    archive_read_free(a);
    return t;
}

typedef struct {
    char **names;
    size_t n;
    size_t cap;
} name_set;

static int name_set_add(name_set *s, const char *name)
{
    for (size_t i = 0; i < s->n; i++)
        if (strcmp(s->names[i], name) == 0)
            return -1;
    if (s->n == s->cap) {
        size_t nc = s->cap ? s->cap * 2 : 16;
        char **nn = realloc(s->names, nc * sizeof(*nn));
        if (!nn)
            return -1;
        s->names = nn;
        s->cap = nc;
    }
    s->names[s->n] = strdup(name);
    if (!s->names[s->n])
        return -1;
    s->n++;
    return 0;
}

static void name_set_free(name_set *s)
{
    for (size_t i = 0; i < s->n; i++)
        free(s->names[i]);
    free(s->names);
    memset(s, 0, sizeof(*s));
}

int arc_extract(const char *path, const char *dest, arc_filter_fn allow, void *ctx, const arc_opts *o,
                uint64_t *files, char *err, size_t cap)
{
    if (files)
        *files = 0;
    if (fs_mkdirs(dest, 0755) != 0) {
        str_copy(err, cap, "error.write_failed");
        return -1;
    }
    uint64_t total = o && o->progress ? total_size(path) : 0;
    struct archive *a = open_reader(path);
    if (!a) {
        str_copy(err, cap, "error.not_archive");
        return -1;
    }
    struct archive_entry *e;
    int r, rc = 0;
    uint64_t done = 0, entries = 0;
    name_set seen = {0};
    while ((r = archive_read_next_header(a, &e)) == ARCHIVE_OK || r == ARCHIVE_WARN) {
        if (o && o->cancel && *o->cancel) {
            rc = -2;
            str_copy(err, cap, "error.cancelled");
            break;
        }
        if (o && o->max_entries && ++entries > o->max_entries) {
            rc = -1;
            str_copy(err, cap, "error.too_large");
            break;
        }
        const char *n = archive_entry_pathname_utf8(e);
        if (!n)
            n = archive_entry_pathname(e);
        char rel[PS5T_PATH_MAX];
        int type = archive_entry_filetype(e);
        if (archive_entry_is_encrypted(e)) {
            rc = -1;
            str_copy(err, cap, "error.archive_encrypted");
            break;
        }
        int flat = o && o->flatten;
        if (n && flat && type == AE_IFDIR) {
            archive_read_data_skip(a);
            continue;
        }
        if (!n || arc_safe_rel(n, rel, sizeof(rel)) != 0 || (type != AE_IFREG && type != AE_IFDIR) ||
            archive_entry_hardlink(e) || (allow && !allow(rel, ctx))) {
            if (n && type != AE_IFREG && type != AE_IFDIR)
                log_msg("archive: skipped link or special entry %s", n);
            archive_read_data_skip(a);
            continue;
        }
        if (flat) {
            char *b = strrchr(rel, '/');
            if (b)
                memmove(rel, b + 1, strlen(b + 1) + 1);
            if (type == AE_IFREG && name_set_add(&seen, rel) != 0) {
                rc = -1;
                str_copy(err, cap, "error.exists");
                break;
            }
        }
        if (mkparents(dest, rel) != 0) {
            rc = -1;
            str_copy(err, cap, "error.write_failed");
            break;
        }
        char out[PS5T_PATH_MAX];
        snprintf(out, sizeof(out), "%s/%s", dest, rel);
        if (type == AE_IFDIR) {
            struct stat st;
            if (lstat(out, &st) == 0 ? !S_ISDIR(st.st_mode) : mkdir(out, 0755) != 0) {
                rc = -1;
                str_copy(err, cap, "error.write_failed");
                break;
            }
            continue;
        }
        struct stat st;
        if (lstat(out, &st) == 0 && !S_ISREG(st.st_mode)) {
            rc = -1;
            str_copy(err, cap, "error.write_failed");
            break;
        }
        char stage[PS5T_PATH_MAX];
        int fd = fs_tmp_name(out, stage, sizeof(stage)) == 0 ? open(stage, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644) : -1;
        if (fd < 0) {
            rc = -1;
            str_copy(err, cap, "error.write_failed");
            break;
        }
        int cr = copy_data(a, fd, o, &done, total);
        if (cr == 0 && fsync(fd) != 0)
            cr = -1;
        if (close(fd) != 0 && cr == 0)
            cr = -1;
        if (cr == 0 && rename(stage, out) != 0)
            cr = -1;
        if (cr != 0) {
            unlink(stage);
            rc = cr == -2 ? -2 : -1;
            str_copy(err, cap, cr == -2 ? "error.cancelled" : cr == -3 ? "error.too_large" : "error.archive_corrupt");
            break;
        }
        if (files)
            (*files)++;
    }
    if (rc == 0 && r != ARCHIVE_EOF) {
        rc = -1;
        const char *es = archive_error_string(a);
        str_copy(err, cap, es && strstr(es, "assphrase") ? "error.archive_encrypted" : "error.archive_corrupt");
    }
    if (rc == -1)
        log_msg("archive: %s: %s", path, archive_error_string(a) ? archive_error_string(a) : "write error");
    archive_read_free(a);
    name_set_free(&seen);
    return rc;
}

static int has_glob(const char *s)
{
    return strpbrk(s, "*?[") != NULL;
}

static int contains_ci(const char *s, const char *needle)
{
    size_t nl = strlen(needle);
    for (; *s; s++)
        if (strncasecmp(s, needle, nl) == 0)
            return 1;
    return 0;
}

static int member_better(const char *pattern, const char *rel, const char *best)
{
    const char *b1 = strrchr(rel, '/');
    const char *b2 = strrchr(best, '/');
    b1 = b1 ? b1 + 1 : rel;
    b2 = b2 ? b2 + 1 : best;
    int e1 = !has_glob(pattern) && (strcmp(pattern, b1) == 0 || strcmp(pattern, rel) == 0);
    int e2 = !has_glob(pattern) && (strcmp(pattern, b2) == 0 || strcmp(pattern, best) == 0);
    if (e1 != e2)
        return e1;
    int d1 = contains_ci(rel, "debug"), d2 = contains_ci(best, "debug");
    if (d1 != d2)
        return d2;
    size_t l1 = strlen(b1), l2 = strlen(b2);
    if (l1 != l2)
        return l1 < l2;
    size_t r1 = strlen(rel), r2 = strlen(best);
    if (r1 != r2)
        return r1 < r2;
    return strcmp(rel, best) < 0;
}

static int member_rel(struct archive_entry *e, char *rel, size_t cap)
{
    const char *n = archive_entry_pathname_utf8(e);
    if (!n)
        n = archive_entry_pathname(e);
    if (!n || archive_entry_filetype(e) != AE_IFREG || arc_safe_rel(n, rel, cap) != 0)
        return -1;
    return 0;
}

static int member_match(const char *pattern, const char *rel)
{
    const char *base = strrchr(rel, '/');
    base = base ? base + 1 : rel;
    return glob_match(pattern, base) || glob_match(pattern, rel);
}

int arc_extract_member(const char *path, const char *pattern, const char *dest_file, char *matched, size_t mcap,
                       uint64_t max_bytes)
{
    struct archive *a = open_reader(path);
    if (!a)
        return -1;
    struct archive_entry *e;
    int r;
    char best[PS5T_PATH_MAX] = "";
    while ((r = archive_read_next_header(a, &e)) == ARCHIVE_OK || r == ARCHIVE_WARN) {
        char rel[PS5T_PATH_MAX];
        if (member_rel(e, rel, sizeof(rel)) == 0 && member_match(pattern, rel) &&
            (!best[0] || member_better(pattern, rel, best)))
            str_copy(best, sizeof(best), rel);
        archive_read_data_skip(a);
    }
    archive_read_free(a);
    if (!best[0])
        return -1;
    a = open_reader(path);
    if (!a)
        return -1;
    int rc = -1;
    while ((r = archive_read_next_header(a, &e)) == ARCHIVE_OK || r == ARCHIVE_WARN) {
        char rel[PS5T_PATH_MAX];
        if (member_rel(e, rel, sizeof(rel)) != 0 || strcmp(rel, best) != 0) {
            archive_read_data_skip(a);
            continue;
        }
        char tmp[PS5T_PATH_MAX];
        snprintf(tmp, sizeof(tmp), "%s.part", dest_file);
        int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
        if (fd < 0)
            break;
        uint64_t done = 0;
        arc_opts lim;
        memset(&lim, 0, sizeof(lim));
        lim.max_bytes = max_bytes;
        int cr = copy_data(a, fd, &lim, &done, 0);
        if (close(fd) != 0)
            cr = -1;
        if (cr == 0 && rename(tmp, dest_file) == 0) {
            if (matched)
                str_copy(matched, mcap, rel);
            rc = 0;
        } else {
            unlink(tmp);
        }
        break;
    }
    archive_read_free(a);
    return rc;
}

static int add_file(struct archive *w, const char *full, const char *name, const struct stat *st, const arc_opts *o)
{
    struct archive_entry *e = archive_entry_new();
    archive_entry_set_pathname_utf8(e, name);
    archive_entry_set_size(e, S_ISREG(st->st_mode) ? st->st_size : 0);
    archive_entry_set_filetype(e, S_ISDIR(st->st_mode) ? AE_IFDIR : AE_IFREG);
    archive_entry_set_perm(e, S_ISDIR(st->st_mode) ? 0755 : 0644);
    archive_entry_set_mtime(e, st->st_mtime, 0);
    int rc = archive_write_header(w, e) == ARCHIVE_OK ? 0 : -1;
    archive_entry_free(e);
    if (rc || !S_ISREG(st->st_mode))
        return rc;
    int fd = fs_open_regular(full, O_RDONLY | O_NOFOLLOW, 0);
    if (fd < 0)
        return -1;
    char *buf = malloc(ARC_BLOCK);
    if (!buf) {
        close(fd);
        return -1;
    }
    ssize_t n;
    while ((n = read(fd, buf, ARC_BLOCK)) > 0) {
        if (o && o->cancel && *o->cancel) {
            rc = -2;
            break;
        }
        if (archive_write_data(w, buf, (size_t)n) != n) {
            rc = -1;
            break;
        }
    }
    if (n < 0)
        rc = -1;
    free(buf);
    close(fd);
    return rc;
}

static int add_tree(struct archive *w, const char *base, const char *rel, const arc_opts *o, int depth, dev_t dev)
{
    char full[PS5T_PATH_MAX];
    if (snprintf(full, sizeof(full), "%s/%s", base, rel) >= (int)sizeof(full))
        return -1;
    struct stat st;
    if (lstat(full, &st) != 0)
        return -1;
    if (S_ISLNK(st.st_mode))
        return 0;
    if (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode))
        return 0;
    if (depth == 0)
        dev = st.st_dev;
    else if (S_ISDIR(st.st_mode) && st.st_dev != dev)
        return 0;
    int rc = add_file(w, full, rel, &st, o);
    if (rc || !S_ISDIR(st.st_mode) || depth > 64)
        return rc;
    DIR *d = opendir(full);
    if (!d)
        return -1;
    struct dirent *de;
    while (rc == 0 && (de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
            continue;
        char sub[PS5T_PATH_MAX];
        if (snprintf(sub, sizeof(sub), "%s/%s", rel, de->d_name) >= (int)sizeof(sub)) {
            rc = -1;
            break;
        }
        rc = add_tree(w, base, sub, o, depth + 1, dev);
    }
    closedir(d);
    return rc;
}

int arc_create(const char *out, const char *fmt, const char *base, const char *const *rels, int n,
               const arc_opts *o, char *err, size_t cap)
{
    struct archive *w = archive_write_new();
    if (!w) {
        str_copy(err, cap, "error.out_of_memory");
        return -1;
    }
    int ok;
    if (!strcmp(fmt, "zip"))
        ok = archive_write_set_format_zip(w);
    else if (!strcmp(fmt, "7z"))
        ok = archive_write_set_format_7zip(w);
    else if (!strcmp(fmt, "tar.gz"))
        ok = archive_write_set_format_pax_restricted(w) | archive_write_add_filter_gzip(w);
    else if (!strcmp(fmt, "tar.xz"))
        ok = archive_write_set_format_pax_restricted(w) | archive_write_add_filter_xz(w);
    else if (!strcmp(fmt, "tar"))
        ok = archive_write_set_format_pax_restricted(w);
    else
        ok = ARCHIVE_FATAL;
    char tmp[PS5T_PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s.part", out);
    if (ok != ARCHIVE_OK || archive_write_open_filename(w, tmp) != ARCHIVE_OK) {
        archive_write_free(w);
        str_copy(err, cap, ok != ARCHIVE_OK ? "error.bad_request" : "error.write_failed");
        return -1;
    }
    int rc = 0;
    for (int i = 0; i < n && rc == 0; i++) {
        char rel[PS5T_PATH_MAX];
        if (arc_safe_rel(rels[i], rel, sizeof(rel)) != 0) {
            rc = -1;
            break;
        }
        rc = add_tree(w, base, rel, o, 0, 0);
    }
    if (archive_write_close(w) != ARCHIVE_OK && rc == 0)
        rc = -1;
    archive_write_free(w);
    if (rc == 0 && rename(tmp, out) != 0)
        rc = -1;
    if (rc != 0) {
        unlink(tmp);
        str_copy(err, cap, rc == -2 ? "error.cancelled" : "error.write_failed");
    }
    return rc;
}
