#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

static char g_root[PS5T_PATH_MAX];
static char g_data_dir[PS5T_PATH_MAX];

static void sb_grow(sbuf *b, size_t need)
{
    if (b->oom)
        return;
    if (b->len + need + 1 <= b->cap)
        return;
    size_t cap = b->cap ? b->cap : 256;
    while (cap < b->len + need + 1)
        cap *= 2;
    char *p = realloc(b->p, cap);
    if (!p) {
        b->oom = 1;
        return;
    }
    b->p = p;
    b->cap = cap;
}

void sb_init(sbuf *b)
{
    memset(b, 0, sizeof(*b));
}

void sb_free(sbuf *b)
{
    free(b->p);
    memset(b, 0, sizeof(*b));
}

void sb_reset(sbuf *b)
{
    b->len = 0;
    if (b->p)
        b->p[0] = 0;
}

void sb_putn(sbuf *b, const char *s, size_t n)
{
    sb_grow(b, n);
    if (b->oom)
        return;
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}

void sb_puts(sbuf *b, const char *s)
{
    sb_putn(b, s, strlen(s));
}

void sb_putc(sbuf *b, char c)
{
    sb_putn(b, &c, 1);
}

void sb_vprintf(sbuf *b, const char *fmt, va_list ap)
{
    va_list cp;
    va_copy(cp, ap);
    int n = vsnprintf(NULL, 0, fmt, cp);
    va_end(cp);
    if (n < 0)
        return;
    sb_grow(b, (size_t)n);
    if (b->oom)
        return;
    vsnprintf(b->p + b->len, (size_t)n + 1, fmt, ap);
    b->len += (size_t)n;
}

void sb_printf(sbuf *b, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    sb_vprintf(b, fmt, ap);
    va_end(ap);
}

void sb_json_str(sbuf *b, const char *s)
{
    sb_putc(b, '"');
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
            switch (*p) {
            case '"': sb_puts(b, "\\\""); break;
            case '\\': sb_puts(b, "\\\\"); break;
            case '\n': sb_puts(b, "\\n"); break;
            case '\r': sb_puts(b, "\\r"); break;
            case '\t': sb_puts(b, "\\t"); break;
            default:
                if (*p < 0x20)
                    sb_printf(b, "\\u%04x", *p);
                else
                    sb_putc(b, (char)*p);
            }
        }
    }
    sb_putc(b, '"');
}

char *sb_steal(sbuf *b)
{
    char *p = b->p;
    if (!p)
        p = calloc(1, 1);
    memset(b, 0, sizeof(*b));
    return p;
}

void url_encode(sbuf *b, const char *s)
{
    static const char hex[] = "0123456789ABCDEF";
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') ||
            *p == '-' || *p == '_' || *p == '.' || *p == '~') {
            sb_putc(b, (char)*p);
        } else {
            char t[3] = {'%', hex[*p >> 4], hex[*p & 15]};
            sb_putn(b, t, 3);
        }
    }
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

size_t url_decode(char *dst, size_t cap, const char *src, size_t n)
{
    size_t o = 0;
    for (size_t i = 0; i < n && o + 1 < cap; i++) {
        if (src[i] == '%' && i + 2 < n && hexval(src[i + 1]) >= 0 && hexval(src[i + 2]) >= 0) {
            dst[o++] = (char)(hexval(src[i + 1]) * 16 + hexval(src[i + 2]));
            i += 2;
        } else if (src[i] == '+') {
            dst[o++] = ' ';
        } else {
            dst[o++] = src[i];
        }
    }
    if (cap)
        dst[o] = 0;
    return o;
}

int form_get(const char *body, const char *key, char *out, size_t cap)
{
    size_t kl = strlen(key);
    const char *p = body;
    while (p && *p) {
        const char *amp = strchr(p, '&');
        size_t seg = amp ? (size_t)(amp - p) : strlen(p);
        if (seg > kl && p[kl] == '=' && strncmp(p, key, kl) == 0) {
            const char *v = p + kl + 1;
            size_t vl = seg - kl - 1, need = 0;
            for (size_t i = 0; i < vl; i++, need++)
                if (v[i] == '%' && i + 2 < vl && hexval(v[i + 1]) >= 0 && hexval(v[i + 2]) >= 0)
                    i += 2;
            if (need >= cap || url_decode(out, cap, v, vl) != strlen(out)) {
                if (cap)
                    out[0] = 0;
                return -1;
            }
            return 0;
        }
        p = amp ? amp + 1 : NULL;
    }
    return -1;
}

const char *ps5t_root(void)
{
    return g_root;
}

void ps5t_set_root(const char *root)
{
    str_copy(g_root, sizeof(g_root), root ? root : "");
    size_t n = strlen(g_root);
    while (n > 0 && g_root[n - 1] == '/')
        g_root[--n] = 0;
    snprintf(g_data_dir, sizeof(g_data_dir), "%s/data/ps5-tools", g_root);
}

int ps5t_path(char *out, size_t cap, const char *fmt, ...)
{
    char tmp[PS5T_PATH_MAX];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sizeof(tmp))
        return -1;
    n = snprintf(out, cap, "%s%s", g_root, tmp);
    return (n < 0 || (size_t)n >= cap) ? -1 : 0;
}

const char *ps5t_data_dir(void)
{
    if (!g_data_dir[0])
        ps5t_set_root(g_root);
    return g_data_dir;
}

int fs_mkdirs(const char *path, mode_t mode)
{
    char tmp[PS5T_PATH_MAX];
    str_copy(tmp, sizeof(tmp), path);
    size_t n = strlen(tmp);
    if (n == 0)
        return -1;
    for (size_t i = 1; i <= n; i++) {
        if (tmp[i] == '/' || tmp[i] == 0) {
            char c = tmp[i];
            tmp[i] = 0;
            if (mkdir(tmp, mode) != 0 && errno != EEXIST)
                return -1;
            tmp[i] = c;
        }
    }
    return fs_is_dir(path) ? 0 : -1;
}

int fs_is_dir(const char *path)
{
    struct stat st;
    return lstat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

int fs_is_file(const char *path)
{
    struct stat st;
    return lstat(path, &st) == 0 && S_ISREG(st.st_mode);
}

int64_t fs_size(const char *path)
{
    struct stat st;
    if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode))
        return -1;
    return (int64_t)st.st_size;
}

int fs_open_regular(const char *path, int flags, mode_t mode)
{
    struct stat before;
    int writes = (flags & (O_WRONLY | O_RDWR | O_CREAT | O_TRUNC | O_APPEND)) != 0;
    if (writes)
        flags |= O_NOFOLLOW;
    int exists = (writes ? lstat(path, &before) : stat(path, &before)) == 0;
    if (exists && !S_ISREG(before.st_mode)) {
        errno = S_ISDIR(before.st_mode) ? EISDIR : EPERM;
        return -1;
    }
    if (!exists && (errno != ENOENT || !(flags & O_CREAT)))
        return -1;
    int fd = open(path, (flags & ~O_TRUNC) | O_NONBLOCK, mode);
    if (fd < 0)
        return -1;
    struct stat now;
    if (fstat(fd, &now) != 0 || !S_ISREG(now.st_mode) ||
        (exists && (now.st_dev != before.st_dev || now.st_ino != before.st_ino))) {
        close(fd);
        errno = EPERM;
        return -1;
    }
    int fl = fcntl(fd, F_GETFL);
    if (fl < 0 || fcntl(fd, F_SETFL, fl & ~O_NONBLOCK) != 0 || ((flags & O_TRUNC) && ftruncate(fd, 0) != 0)) {
        int e = errno;
        close(fd);
        errno = e;
        return -1;
    }
    return fd;
}

int fs_read_all(const char *path, char **out, size_t *len, size_t max)
{
    *out = NULL;
    if (len)
        *len = 0;
    int fd = fs_open_regular(path, O_RDONLY, 0);
    if (fd < 0)
        return -1;
    sbuf b;
    sb_init(&b);
    char buf[8192];
    ssize_t r;
    while ((r = read(fd, buf, sizeof(buf))) > 0) {
        if (b.len + (size_t)r > max) {
            close(fd);
            sb_free(&b);
            return -1;
        }
        sb_putn(&b, buf, (size_t)r);
    }
    close(fd);
    if (r < 0 || b.oom) {
        sb_free(&b);
        return -1;
    }
    if (len)
        *len = b.len;
    *out = sb_steal(&b);
    return 0;
}

static int write_full(int fd, const void *data, size_t len)
{
    const char *p = data;
    while (len > 0) {
        ssize_t w = write(fd, p, len);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        p += w;
        len -= (size_t)w;
    }
    return 0;
}

void fs_sync_parent(const char *path)
{
    char dir[PS5T_PATH_MAX];
    str_copy(dir, sizeof(dir), path);
    char *sl = strrchr(dir, '/');
    if (!sl)
        str_copy(dir, sizeof(dir), ".");
    else if (sl == dir)
        dir[1] = 0;
    else
        *sl = 0;
    int fd = open(dir, O_RDONLY | O_DIRECTORY);
    if (fd < 0)
        return;
    fsync(fd);
    close(fd);
}

int fs_write_atomic(const char *path, const void *data, size_t len, mode_t mode)
{
    char tmp[PS5T_PATH_MAX];
    if (fs_tmp_name(path, tmp, sizeof(tmp)) != 0)
        return -1;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, mode);
    if (fd < 0)
        return -1;
    int rc = write_full(fd, data, len);
    if (rc == 0)
        rc = fsync(fd);
    if (close(fd) != 0)
        rc = -1;
    if (rc == 0)
        rc = chmod(tmp, mode);
    if (rc == 0)
        rc = rename(tmp, path);
    if (rc != 0)
        unlink(tmp);
    else
        fs_sync_parent(path);
    return rc;
}

int fs_copy(const char *src, const char *dst, mode_t mode)
{
    int in = fs_open_regular(src, O_RDONLY | O_NOFOLLOW, 0);
    if (in < 0)
        return -1;
    char tmp[PS5T_PATH_MAX];
    if (fs_tmp_name(dst, tmp, sizeof(tmp)) != 0) {
        close(in);
        return -1;
    }
    int out = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, mode);
    if (out < 0) {
        close(in);
        return -1;
    }
    char *buf = malloc(65536);
    ssize_t r = 0;
    int rc = buf ? 0 : -1;
    while (rc == 0 && (r = read(in, buf, 65536)) > 0) {
        if (write_full(out, buf, (size_t)r) != 0)
            rc = -1;
    }
    free(buf);
    if (r < 0)
        rc = -1;
    if (rc == 0)
        rc = fsync(out);
    close(in);
    if (close(out) != 0)
        rc = -1;
    if (rc == 0)
        rc = rename(tmp, dst);
    if (rc != 0)
        unlink(tmp);
    else
        fs_sync_parent(dst);
    return rc;
}

#define FS_TREE_DEPTH 512

static int remove_tree_at(char *path, size_t len, int depth, dev_t dev)
{
    struct stat st;
    if (lstat(path, &st) != 0)
        return errno == ENOENT ? 0 : -1;
    if (!S_ISDIR(st.st_mode))
        return unlink(path);
    if (depth >= FS_TREE_DEPTH || (depth > 0 && st.st_dev != dev))
        return -1;
    int rc = 0;
    for (int pass = 0; pass < 4; pass++) {
        int fd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
        if (fd < 0)
            return -1;
        DIR *d = fdopendir(fd);
        if (!d) {
            close(fd);
            return -1;
        }
        rc = 0;
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
                continue;
            size_t nl = strlen(e->d_name);
            if (len + 1 + nl >= PS5T_PATH_MAX) {
                rc = -1;
                continue;
            }
            path[len] = '/';
            memcpy(path + len + 1, e->d_name, nl + 1);
            if (remove_tree_at(path, len + 1 + nl, depth + 1, st.st_dev) != 0)
                rc = -1;
            path[len] = 0;
        }
        closedir(d);
        if (rc != 0)
            return -1;
        if (rmdir(path) == 0)
            return 0;
        if (errno != ENOTEMPTY && errno != EEXIST)
            return -1;
    }
    return -1;
}

int fs_remove_tree(const char *path)
{
    if (!path || !path[0] || strcmp(path, "/") == 0)
        return -1;
    size_t len = strlen(path);
    if (len >= PS5T_PATH_MAX)
        return -1;
    char *buf = malloc(PS5T_PATH_MAX);
    if (!buf)
        return -1;
    memcpy(buf, path, len + 1);
    while (len > 1 && buf[len - 1] == '/')
        buf[--len] = 0;
    int rc = strcmp(buf, "/") == 0 || fs_is_mount_point(buf) ? -1 : remove_tree_at(buf, len, 0, 0);
    free(buf);
    return rc;
}

static int parent_dev(const char *path, dev_t *dev)
{
    char dir[PS5T_PATH_MAX];
    if (strlen(path) >= sizeof(dir))
        return -1;
    str_copy(dir, sizeof(dir), path);
    size_t n = strlen(dir);
    while (n > 1 && dir[n - 1] == '/')
        dir[--n] = 0;
    char *sl = strrchr(dir, '/');
    if (!sl)
        str_copy(dir, sizeof(dir), ".");
    else if (sl == dir)
        dir[1] = 0;
    else
        *sl = 0;
    struct stat st;
    if (stat(dir, &st) != 0)
        return -1;
    *dev = st.st_dev;
    return 0;
}

int fs_same_device(const char *src, const char *dst)
{
    struct stat a, b;
    dev_t pa, pb;
    if (lstat(src, &a) != 0 || parent_dev(src, &pa) != 0 || parent_dev(dst, &pb) != 0)
        return 0;
    if (a.st_dev != pa || a.st_dev != pb)
        return 0;
    if (lstat(dst, &b) == 0 && b.st_dev != a.st_dev)
        return 0;
    if (lstat(dst, &b) != 0 && errno != ENOENT)
        return 0;
    return 1;
}

int fs_tmp_name(const char *dst, char *out, size_t cap)
{
    uint8_t rnd[8];
    char hex[17];
    arc4random_buf(rnd, sizeof(rnd));
    hex_encode(hex, rnd, sizeof(rnd));
    const char *sl = strrchr(dst, '/');
    int n = sl ? (int)(sl - dst) : 0;
    int w = sl ? snprintf(out, cap, "%.*s/.ps5t-%s.tmp", n, dst, hex) : snprintf(out, cap, ".ps5t-%s.tmp", hex);
    return w < 0 || (size_t)w >= cap ? -1 : 0;
}

int64_t fs_avail_bytes(const char *path)
{
    struct statvfs sv;
    if (statvfs(path, &sv) != 0)
        return -1;
    int64_t blocks = (int64_t)sv.f_bavail;
    uint64_t unit = sv.f_frsize ? sv.f_frsize : sv.f_bsize;
    if (blocks <= 0)
        return 0;
    if ((uint64_t)blocks > (uint64_t)INT64_MAX / (unit ? unit : 1))
        return INT64_MAX;
    return blocks * (int64_t)unit;
}

int64_t fs_total_bytes(const char *path)
{
    struct statvfs sv;
    if (statvfs(path, &sv) != 0)
        return -1;
    uint64_t unit = sv.f_frsize ? sv.f_frsize : sv.f_bsize;
    if (unit && (uint64_t)sv.f_blocks > (uint64_t)INT64_MAX / unit)
        return INT64_MAX;
    return (int64_t)((uint64_t)sv.f_blocks * unit);
}

int fs_space_ok(const char *dir, uint64_t need, uint64_t margin)
{
    int64_t avail = fs_avail_bytes(dir);
    if (avail < 0)
        return 1;
    return need <= (uint64_t)avail && (uint64_t)avail - need >= margin;
}

static uint64_t tree_bytes_at(char *path, size_t len, int depth, dev_t dev)
{
    struct stat st;
    if (lstat(path, &st) != 0)
        return 0;
    if (S_ISREG(st.st_mode))
        return (uint64_t)st.st_size;
    if (!S_ISDIR(st.st_mode) || depth >= 512 || (depth > 0 && st.st_dev != dev))
        return 0;
    int fd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (fd < 0)
        return 0;
    DIR *d = fdopendir(fd);
    if (!d) {
        close(fd);
        return 0;
    }
    uint64_t total = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        size_t nl = strlen(e->d_name);
        if (len + 1 + nl >= PS5T_PATH_MAX)
            continue;
        path[len] = '/';
        memcpy(path + len + 1, e->d_name, nl + 1);
        total += tree_bytes_at(path, len + 1 + nl, depth + 1, st.st_dev);
        path[len] = 0;
    }
    closedir(d);
    return total;
}

uint64_t fs_tree_bytes(const char *path)
{
    size_t len = strlen(path);
    if (len >= PS5T_PATH_MAX)
        return 0;
    char *buf = malloc(PS5T_PATH_MAX);
    if (!buf)
        return 0;
    memcpy(buf, path, len + 1);
    uint64_t n = tree_bytes_at(buf, len, 0, 0);
    free(buf);
    return n;
}

int fs_is_mount_point(const char *path)
{
    struct stat a;
    dev_t p;
    if (lstat(path, &a) != 0 || !S_ISDIR(a.st_mode) || parent_dev(path, &p) != 0)
        return 0;
    return a.st_dev != p;
}

int fs_rename(const char *src, const char *dst)
{
    if (!fs_same_device(src, dst)) {
        errno = EXDEV;
        return -1;
    }
    return rename(src, dst);
}

int64_t now_unix(void)
{
    return (int64_t)time(NULL);
}

int64_t now_mono_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return (int64_t)time(NULL) * 1000;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int64_t now_mono(void)
{
    return now_mono_ms() / 1000;
}

void time_stamp(char *out, size_t cap, int64_t t)
{
    time_t tt = (time_t)t;
    struct tm tm;
    gmtime_r(&tt, &tm);
    strftime(out, cap, "%Y%m%d-%H%M%S", &tm);
}

void time_iso(char *out, size_t cap, int64_t t)
{
    time_t tt = (time_t)t;
    struct tm tm;
    gmtime_r(&tt, &tm);
    strftime(out, cap, "%Y-%m-%dT%H:%M:%SZ", &tm);
}

void sleep_ms(unsigned ms)
{
    struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

int thread_spawn(pthread_t *out, size_t stack, void *(*fn)(void *), void *arg)
{
    pthread_attr_t at;
    if (pthread_attr_init(&at) != 0)
        return -1;
    pthread_attr_setstacksize(&at, stack);
    pthread_t t;
    if (!out)
        pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(out ? out : &t, &at, fn, arg);
    pthread_attr_destroy(&at);
    return rc;
}

static clockid_t g_cond_clock = CLOCK_REALTIME;

int cond_init_mono(pthread_cond_t *c)
{
    pthread_condattr_t ca;
    if (pthread_condattr_init(&ca) != 0)
        return pthread_cond_init(c, NULL);
    clockid_t clk = pthread_condattr_setclock(&ca, CLOCK_MONOTONIC) == 0 ? CLOCK_MONOTONIC : CLOCK_REALTIME;
    int rc = pthread_cond_init(c, &ca);
    pthread_condattr_destroy(&ca);
    if (rc == 0)
        __atomic_store_n(&g_cond_clock, clk, __ATOMIC_SEQ_CST);
    return rc;
}

int cond_wait_ms(pthread_cond_t *c, pthread_mutex_t *m, int64_t ms)
{
    if (ms < 0)
        ms = 0;
    if (ms > 3600 * 1000)
        ms = 3600 * 1000;
    struct timespec ts;
    clock_gettime(__atomic_load_n(&g_cond_clock, __ATOMIC_SEQ_CST), &ts);
    ts.tv_sec += (time_t)(ms / 1000);
    ts.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000L;
    }
    return pthread_cond_timedwait(c, m, &ts);
}

int is_title_id(const char *s)
{
    if (!s || strlen(s) != 9)
        return 0;
    for (int i = 0; i < 4; i++)
        if (s[i] < 'A' || s[i] > 'Z')
            return 0;
    for (int i = 4; i < 9; i++)
        if (s[i] < '0' || s[i] > '9')
            return 0;
    return 1;
}

int is_file_name(const char *s)
{
    if (!s || !s[0] || strlen(s) > 255 || strcmp(s, ".") == 0 || strcmp(s, "..") == 0)
        return 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++)
        if (*p < 0x20 || *p == '/' || *p == '\\')
            return 0;
    return 1;
}

int is_safe_name(const char *s)
{
    if (!s || !s[0] || strlen(s) > 128)
        return 0;
    if (strcmp(s, ".") == 0 || strcmp(s, "..") == 0)
        return 0;
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20 || c == '/' || c == '\\' || c == '"' || c == '\'')
            return 0;
    }
    return 1;
}

int str_ends_with(const char *s, const char *suffix)
{
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && strcmp(s + a - b, suffix) == 0;
}

void str_copy(char *dst, size_t cap, const char *src)
{
    if (!cap)
        return;
    size_t n = src ? strlen(src) : 0;
    if (n >= cap)
        n = cap - 1;
    if (n)
        memcpy(dst, src, n);
    dst[n] = 0;
}

static size_t utf8_seq(const unsigned char *p)
{
    unsigned char c = p[0];
    size_t n = c < 0x80 ? 1 : (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : (c & 0xf8) == 0xf0 ? 4 : 0;
    if (n == 0 || (n == 2 && c < 0xc2) || (n == 4 && c > 0xf4))
        return 0;
    for (size_t i = 1; i < n; i++)
        if ((p[i] & 0xc0) != 0x80)
            return 0;
    if (n == 3 && ((c == 0xe0 && p[1] < 0xa0) || (c == 0xed && p[1] > 0x9f)))
        return 0;
    if (n == 4 && ((c == 0xf0 && p[1] < 0x90) || (c == 0xf4 && p[1] > 0x8f)))
        return 0;
    return n;
}

void str_copy_utf8(char *dst, size_t cap, const char *src)
{
    if (!cap)
        return;
    size_t o = 0;
    const unsigned char *p = (const unsigned char *)(src ? src : "");
    while (*p) {
        size_t n = utf8_seq(p);
        if (n == 0 || (n == 1 && *p < 0x20 && *p != '\n')) {
            if (o + 1 >= cap)
                break;
            dst[o++] = '?';
            p++;
            continue;
        }
        if (o + n >= cap)
            break;
        memcpy(dst + o, p, n);
        o += n;
        p += n;
    }
    dst[o] = 0;
}

int glob_match(const char *p, const char *s)
{
    const char *star = NULL, *resume = NULL;
    while (*s) {
        if (*p == '*') {
            star = p++;
            resume = s;
        } else if (*p && (*p == '?' || *p == *s)) {
            p++;
            s++;
        } else if (star) {
            p = star + 1;
            s = ++resume;
        } else {
            return 0;
        }
    }
    while (*p == '*')
        p++;
    return *p == 0;
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

int hex_decode(const char *in, uint8_t *out, size_t cap)
{
    size_t n = 0;
    while (in[0] && in[1]) {
        int hi = hex_nibble(in[0]), lo = hex_nibble(in[1]);
        if (hi < 0 || lo < 0 || n >= cap)
            return -1;
        out[n++] = (uint8_t)(hi << 4 | lo);
        in += 2;
    }
    return in[0] ? -1 : (int)n;
}

void b64_encode(char *out, const uint8_t *in, size_t n)
{
    static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t j = 0;
    for (size_t i = 0; i < n; i += 3) {
        size_t rem = n - i;
        uint32_t v = (uint32_t)in[i] << 16 | (rem > 1 ? (uint32_t)in[i + 1] << 8 : 0) | (rem > 2 ? in[i + 2] : 0);
        out[j++] = t[v >> 18 & 63];
        out[j++] = t[v >> 12 & 63];
        out[j++] = rem > 1 ? t[v >> 6 & 63] : '=';
        out[j++] = rem > 2 ? t[v & 63] : '=';
    }
    out[j] = 0;
}

void hex_encode(char *out, const uint8_t *in, size_t n)
{
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2] = hex[in[i] >> 4];
        out[i * 2 + 1] = hex[in[i] & 15];
    }
    out[n * 2] = 0;
}
