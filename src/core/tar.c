#include "tar.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <stdint.h>
#include <unistd.h>

#define BLK 512

static void octal(char *dst, size_t width, uint64_t v)
{
    uint64_t limit = width - 1 >= 22 ? UINT64_MAX : ((uint64_t)1 << (3 * (width - 1))) - 1;
    if (v > limit) {
        memset(dst, 0, width);
        dst[0] = (char)0x80;
        for (size_t i = width - 1; i > 0 && v; i--) {
            dst[i] = (char)(v & 0xff);
            v >>= 8;
        }
        return;
    }
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%0*llo", (int)(width - 1), (unsigned long long)v);
    memcpy(dst, tmp, width - 1);
    dst[width - 1] = 0;
}

static uint64_t parse_octal(const char *p, size_t n)
{
    uint64_t v = 0;
    size_t i = 0;
    if (n > 0 && ((unsigned char)p[0] & 0x80)) {
        if ((unsigned char)p[0] != 0x80)
            return UINT64_MAX;
        for (i = 1; i < n; i++) {
            if (v >> 56)
                return UINT64_MAX;
            v = (v << 8) | (unsigned char)p[i];
        }
        return v;
    }
    while (i < n && (p[i] == ' ' || p[i] == 0))
        i++;
    for (; i < n && p[i] >= '0' && p[i] <= '7'; i++)
        v = v * 8 + (uint64_t)(p[i] - '0');
    return v;
}

static int wr(tar_writer *w, const void *p, size_t n)
{
    if (w->err)
        return -1;
    if (fwrite(p, 1, n, w->f) != n) {
        w->err = 1;
        return -1;
    }
    w->bytes += n;
    return 0;
}

static int pad(tar_writer *w, uint64_t size)
{
    static const char zero[BLK];
    size_t r = (size_t)(size % BLK);
    return r ? wr(w, zero, BLK - r) : 0;
}

static int header(tar_writer *w, const char *name, char type, uint64_t size, unsigned mode, int64_t mtime)
{
    char h[BLK];
    size_t nl = strlen(name);
    if (nl > 99) {
        if (header(w, "././@LongLink", 'L', nl + 1, 0644, 0) != 0)
            return -1;
        if (wr(w, name, nl + 1) != 0 || pad(w, nl + 1) != 0)
            return -1;
    }
    memset(h, 0, sizeof(h));
    memcpy(h, name, nl > 99 ? 99 : nl);
    octal(h + 100, 8, mode & 07777);
    octal(h + 108, 8, 0);
    octal(h + 116, 8, 0);
    octal(h + 124, 12, size);
    octal(h + 136, 12, mtime > 0 ? (uint64_t)mtime : 0);
    memset(h + 148, ' ', 8);
    h[156] = type;
    memcpy(h + 257, "ustar", 6);
    memcpy(h + 263, "00", 2);
    unsigned sum = 0;
    for (int i = 0; i < BLK; i++)
        sum += (unsigned char)h[i];
    snprintf(h + 148, 8, "%06o", sum);
    h[155] = ' ';
    return wr(w, h, BLK);
}

int tar_open_write(tar_writer *w, const char *path)
{
    memset(w, 0, sizeof(*w));
    w->f = fopen(path, "wb");
    return w->f ? 0 : -1;
}

int tar_add_bytes(tar_writer *w, const char *name, const void *data, size_t len, int64_t mtime)
{
    if (header(w, name, '0', len, 0644, mtime) != 0)
        return -1;
    if (wr(w, data, len) != 0)
        return -1;
    return pad(w, len);
}

static int add_file(tar_writer *w, const char *full, const char *rel, const struct stat *st)
{
    int fd = fs_open_regular(full, O_RDONLY | O_NOFOLLOW, 0);
    if (fd < 0)
        return -1;
    if (header(w, rel, '0', (uint64_t)st->st_size, st->st_mode, st->st_mtime) != 0) {
        close(fd);
        return -1;
    }
    uint64_t left = (uint64_t)st->st_size;
    char buf[65536];
    while (left > 0) {
        size_t want = left > sizeof(buf) ? sizeof(buf) : (size_t)left;
        ssize_t r = read(fd, buf, want);
        if (r <= 0) {
            if (r < 0 && errno == EINTR)
                continue;
            memset(buf, 0, want);
            r = (ssize_t)want;
            w->err = 1;
        }
        if (wr(w, buf, (size_t)r) != 0)
            break;
        left -= (uint64_t)r;
    }
    close(fd);
    if (w->err)
        return -1;
    return pad(w, (uint64_t)st->st_size);
}

int tar_add_tree(tar_writer *w, const char *base, const char *rel)
{
    char full[PS5T_PATH_MAX];
    if (snprintf(full, sizeof(full), "%s/%s", base, rel) >= (int)sizeof(full))
        return -1;
    struct stat st;
    if (lstat(full, &st) != 0)
        return -1;
    if (S_ISREG(st.st_mode))
        return add_file(w, full, rel, &st);
    if (!S_ISDIR(st.st_mode))
        return 0;
    int depth = 0;
    for (const char *c = rel; *c; c++)
        depth += *c == '/';
    if (depth > 64)
        return -1;
    char dname[PS5T_PATH_MAX];
    snprintf(dname, sizeof(dname), "%s/", rel);
    if (header(w, dname, '5', 0, st.st_mode, st.st_mtime) != 0)
        return -1;
    DIR *d = opendir(full);
    if (!d)
        return -1;
    int rc = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && rc == 0) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        char child[PS5T_PATH_MAX];
        if (snprintf(child, sizeof(child), "%s/%s", rel, e->d_name) >= (int)sizeof(child)) {
            rc = -1;
            break;
        }
        rc = tar_add_tree(w, base, child);
    }
    closedir(d);
    return rc;
}

int tar_close(tar_writer *w)
{
    static const char zero[BLK * 2];
    wr(w, zero, sizeof(zero));
    int rc = w->err ? -1 : 0;
    if (w->f && fclose(w->f) != 0)
        rc = -1;
    w->f = NULL;
    return rc;
}

static int path_ok(const char *p)
{
    if (!p[0] || p[0] == '/')
        return 0;
    const char *s = p;
    while (*s) {
        const char *slash = strchr(s, '/');
        size_t n = slash ? (size_t)(slash - s) : strlen(s);
        if ((n == 2 && s[0] == '.' && s[1] == '.') || (n == 1 && s[0] == '.'))
            return 0;
        for (size_t i = 0; i < n; i++)
            if (s[i] == '\\' || (unsigned char)s[i] < 0x20)
                return 0;
        if (!slash)
            break;
        s = slash + 1;
    }
    return 1;
}

typedef struct {
    char name[PS5T_PATH_MAX];
    char type;
    uint64_t size;
    unsigned mode;
} tar_entry;

static int next_entry(FILE *f, tar_entry *e)
{
    char h[BLK];
    char longname[PS5T_PATH_MAX];
    longname[0] = 0;
    for (;;) {
        if (fread(h, 1, BLK, f) != BLK)
            return -1;
        int empty = 1;
        for (int i = 0; i < BLK; i++)
            if (h[i]) {
                empty = 0;
                break;
            }
        if (empty)
            return 1;
        unsigned sum = 0;
        for (int i = 0; i < BLK; i++)
            sum += (i >= 148 && i < 156) ? ' ' : (unsigned char)h[i];
        if (sum != (unsigned)parse_octal(h + 148, 8))
            return -1;
        e->type = h[156] ? h[156] : '0';
        e->size = parse_octal(h + 124, 12);
        if (e->size == UINT64_MAX || e->size > (uint64_t)INT64_MAX / 2)
            return -1;
        e->mode = (unsigned)parse_octal(h + 100, 8);
        if (e->type == 'L') {
            if (e->size >= sizeof(longname))
                return -1;
            if (fread(longname, 1, (size_t)e->size, f) != e->size)
                return -1;
            longname[e->size] = 0;
            uint64_t r = e->size % BLK;
            if (r && fseek(f, (long)(BLK - r), SEEK_CUR) != 0)
                return -1;
            continue;
        }
        if (longname[0]) {
            str_copy(e->name, sizeof(e->name), longname);
        } else {
            char nm[101], pre[156];
            memcpy(nm, h, 100);
            nm[100] = 0;
            memcpy(pre, h + 345, 155);
            pre[155] = 0;
            if (pre[0])
                snprintf(e->name, sizeof(e->name), "%s/%s", pre, nm);
            else
                str_copy(e->name, sizeof(e->name), nm);
        }
        size_t n = strlen(e->name);
        while (n > 0 && e->name[n - 1] == '/') {
            e->name[--n] = 0;
            e->type = '5';
        }
        return 0;
    }
}

static int skip_data(FILE *f, uint64_t size)
{
    uint64_t total = (size + BLK - 1) / BLK * BLK;
    return fseeko(f, (off_t)total, SEEK_CUR);
}

int tar_list(const char *archive, int (*cb)(const char *, uint64_t, int, void *), void *ctx)
{
    FILE *f = fopen(archive, "rb");
    if (!f)
        return -1;
    tar_entry e;
    int rc;
    while ((rc = next_entry(f, &e)) == 0) {
        if (cb(e.name, e.size, e.type == '5', ctx) != 0)
            break;
        if (skip_data(f, e.size) != 0) {
            rc = -1;
            break;
        }
    }
    fclose(f);
    return rc < 0 ? -1 : 0;
}

int tar_read_member(const char *archive, const char *name, char **out, size_t *len, size_t max)
{
    *out = NULL;
    FILE *f = fopen(archive, "rb");
    if (!f)
        return -1;
    tar_entry e;
    int rc;
    while ((rc = next_entry(f, &e)) == 0) {
        if (e.type != '5' && strcmp(e.name, name) == 0) {
            if (e.size > max)
                break;
            char *buf = malloc((size_t)e.size + 1);
            if (!buf)
                break;
            if (fread(buf, 1, (size_t)e.size, f) != e.size) {
                free(buf);
                break;
            }
            buf[e.size] = 0;
            *out = buf;
            if (len)
                *len = (size_t)e.size;
            fclose(f);
            return 0;
        }
        if (skip_data(f, e.size) != 0)
            break;
    }
    fclose(f);
    return -1;
}

static void apply_owner(int fd, const char *path, int64_t uid, int64_t gid)
{
    if (uid < 0 || gid < 0)
        return;
    int rc = fd >= 0 ? fchown(fd, (uid_t)uid, (gid_t)gid) : lchown(path, (uid_t)uid, (gid_t)gid);
    (void)rc;
}

int tar_extract(const char *archive, const char *dest_base, tar_filter_fn allow, void *ctx, uint64_t *out_files)
{
    return tar_extract_as(archive, dest_base, allow, ctx, out_files, -1, -1);
}

int tar_extract_as(const char *archive, const char *dest_base, tar_filter_fn allow, void *ctx, uint64_t *out_files,
                   int64_t uid, int64_t gid)
{
    FILE *f = fopen(archive, "rb");
    if (!f)
        return -1;
    if (out_files)
        *out_files = 0;
    tar_entry e;
    int rc;
    char buf[65536];
    while ((rc = next_entry(f, &e)) == 0) {
        int keep = path_ok(e.name) && (e.type == '0' || e.type == '5') && (!allow || allow(e.name, ctx));
        if (!keep) {
            if (skip_data(f, e.size) != 0) {
                rc = -1;
                break;
            }
            continue;
        }
        char full[PS5T_PATH_MAX];
        if (snprintf(full, sizeof(full), "%s/%s", dest_base, e.name) >= (int)sizeof(full)) {
            rc = -1;
            break;
        }
        if (e.type == '5') {
            if (fs_mkdirs(full, 0777) != 0) {
                rc = -1;
                break;
            }
            if (e.mode & 0777)
                chmod(full, (e.mode & 0777) | 0700);
            apply_owner(-1, full, uid, gid);
            continue;
        }
        char parent[PS5T_PATH_MAX];
        str_copy(parent, sizeof(parent), full);
        char *slash = strrchr(parent, '/');
        if (slash) {
            *slash = 0;
            if (fs_mkdirs(parent, 0777) != 0) {
                rc = -1;
                break;
            }
        }
        struct stat st;
        if (lstat(full, &st) == 0 && !S_ISREG(st.st_mode)) {
            rc = -1;
            break;
        }
        int fd = open(full, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0666);
        if (fd < 0) {
            rc = -1;
            break;
        }
        uint64_t left = e.size;
        while (left > 0 && rc == 0) {
            size_t want = left > sizeof(buf) ? sizeof(buf) : (size_t)left;
            if (fread(buf, 1, want, f) != want)
                rc = -1;
            else if (write(fd, buf, want) != (ssize_t)want)
                rc = -1;
            left -= want;
        }
        if (rc == 0 && (e.mode & 0777)) {
            int mrc = fchmod(fd, e.mode & 0777);
            (void)mrc;
        }
        if (rc == 0)
            apply_owner(fd, full, uid, gid);
        if (rc == 0 && fsync(fd) != 0)
            rc = -1;
        if (close(fd) != 0)
            rc = -1;
        if (rc != 0)
            break;
        uint64_t r = e.size % BLK;
        if (r && fseeko(f, (off_t)(BLK - r), SEEK_CUR) != 0) {
            rc = -1;
            break;
        }
        if (out_files)
            (*out_files)++;
    }
    fclose(f);
    return rc < 0 ? -1 : 0;
}
