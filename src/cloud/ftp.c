#include "cloud.h"
#include "netio.h"
#include "../core/util.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define FTP_CHUNK (64 * 1024)
#define FTP_LINE 1024
#define FTP_LIST_MAX (8u << 20)
#define FTP_PROBE ".ps5-tools-probe"

typedef struct {
    int fd;
    char buf[4096];
    size_t have;
    size_t pos;
    char line[FTP_LINE];
    char home[512];
    char *err;
    size_t cap;
} ftp_conn;

typedef struct {
    int fd;
    const char *mem;
    size_t len;
} ftp_src;

enum { FTP_PATH_OTHER, FTP_PATH_LOOKUP };

static int set_err(ftp_conn *c, const char *key)
{
    str_copy(c->err, c->cap, key);
    return -1;
}

static int fail(ftp_conn *c, int code, int kind)
{
    if (code < 0)
        return -1;
    if (code == 530)
        return set_err(c, "error.login_failed");
    if (code == 552 || code == 452)
        return set_err(c, "error.no_space");
    if (code == 550)
        return set_err(c, kind == FTP_PATH_LOOKUP ? "error.not_found" : "error.permission_denied");
    if (code >= 400 && code < 500)
        return set_err(c, "error.network");
    return set_err(c, "error.permission_denied");
}

static int read_line(ftp_conn *c)
{
    size_t n = 0;
    for (;;) {
        if (c->pos == c->have) {
            ssize_t k = netio_recv(c->fd, c->buf, sizeof(c->buf), c->err, c->cap);
            if (k <= 0) {
                if (k == 0)
                    set_err(c, "error.network");
                return -1;
            }
            c->have = (size_t)k;
            c->pos = 0;
        }
        char ch = c->buf[c->pos++];
        if (ch == '\n')
            break;
        if (ch != '\r' && n + 1 < sizeof(c->line))
            c->line[n++] = ch;
    }
    c->line[n] = 0;
    return 0;
}

static int line_code(const char *s)
{
    if (s[0] < '1' || s[0] > '5' || s[1] < '0' || s[1] > '9' || s[2] < '0' || s[2] > '9')
        return -1;
    return (s[0] - '0') * 100 + (s[1] - '0') * 10 + (s[2] - '0');
}

static int reply(ftp_conn *c)
{
    if (read_line(c) != 0)
        return -1;
    int code = line_code(c->line);
    if (code < 0)
        return set_err(c, "error.network");
    if (c->line[3] != '-')
        return code;
    char first[FTP_LINE];
    str_copy(first, sizeof(first), c->line);
    for (;;) {
        if (read_line(c) != 0)
            return -1;
        if (line_code(c->line) == code && c->line[3] != '-')
            break;
    }
    str_copy(c->line, sizeof(c->line), first);
    return code;
}

static int cmd(ftp_conn *c, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static int cmd(ftp_conn *c, const char *fmt, ...)
{
    char out[FTP_LINE + 8];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out, sizeof(out) - 2, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sizeof(out) - 2 || strpbrk(out, "\r\n"))
        return set_err(c, "error.permission_denied");
    memcpy(out + n, "\r\n", 2);
    if (netio_send_all(c->fd, out, (size_t)n + 2, c->err, c->cap) != 0)
        return -1;
    return reply(c);
}

static void ftp_close(ftp_conn *c)
{
    if (c->fd < 0)
        return;
    netio_timeouts(c->fd, 2000);
    char scratch[64];
    char *err = c->err;
    size_t cap = c->cap;
    c->err = scratch;
    c->cap = sizeof(scratch);
    cmd(c, "QUIT");
    c->err = err;
    c->cap = cap;
    netio_close(c->fd);
    c->fd = -1;
}

static void parse_pwd(ftp_conn *c)
{
    str_copy(c->home, sizeof(c->home), "/");
    const char *q = strchr(c->line + 4, '"');
    if (!q)
        return;
    size_t n = 0;
    char tmp[sizeof(c->home)];
    for (q++; *q && n + 1 < sizeof(tmp); q++) {
        if (*q == '"') {
            if (q[1] != '"')
                break;
            q++;
        }
        tmp[n++] = *q;
    }
    tmp[n] = 0;
    if (tmp[0] == '/')
        str_copy(c->home, sizeof(c->home), tmp);
}

static int ftp_open(ftp_conn *c, const cloud_dest *d, char *err, size_t cap)
{
    memset(c, 0, sizeof(*c));
    c->err = err;
    c->cap = cap;
    c->fd = netio_connect(d->host, d->port > 0 ? d->port : 21, NETIO_CONNECT_MS, err, cap);
    if (c->fd < 0)
        return -1;
    int code = reply(c);
    if (code != 220) {
        if (code > 0)
            set_err(c, code == 421 ? "error.network" : "error.server_unreachable");
        netio_close(c->fd);
        c->fd = -1;
        return -1;
    }
    code = cmd(c, "USER %s", d->user[0] ? d->user : "anonymous");
    if (code == 331 || code == 332)
        code = cmd(c, "PASS %s", d->password);
    if (code != 230 && code != 202) {
        if (code > 0)
            set_err(c, code == 421 ? "error.network" : "error.login_failed");
        ftp_close(c);
        return -1;
    }
    cmd(c, "OPTS UTF8 ON");
    code = cmd(c, "TYPE I");
    if (code != 200) {
        fail(c, code, FTP_PATH_OTHER);
        ftp_close(c);
        return -1;
    }
    if (cmd(c, "PWD") == 257)
        parse_pwd(c);
    else
        str_copy(c->home, sizeof(c->home), "/");
    return 0;
}

static int join(char *out, size_t cap, const char *a, const char *b)
{
    if (!b[0])
        return snprintf(out, cap, "%s", a) >= (int)cap ? -1 : 0;
    if (!a[0])
        return snprintf(out, cap, "%s", b) >= (int)cap ? -1 : 0;
    size_t al = strlen(a);
    return snprintf(out, cap, "%s%s%s", a, a[al - 1] == '/' ? "" : "/", b) >= (int)cap ? -1 : 0;
}

static int full_path(ftp_conn *c, const cloud_dest *d, const char *rel, char *out, size_t cap)
{
    char base[PS5T_PATH_MAX];
    str_copy(base, sizeof(base), d->path);
    size_t n = strlen(base);
    while (n > 1 && base[n - 1] == '/')
        base[--n] = 0;
    char root[PS5T_PATH_MAX];
    if (base[0] == '/')
        str_copy(root, sizeof(root), base);
    else if (join(root, sizeof(root), c->home, base) != 0)
        return set_err(c, "error.permission_denied");
    if (join(out, cap, root, rel) != 0)
        return set_err(c, "error.permission_denied");
    return 0;
}

static int valid_part(const char *s)
{
    return s && s[0] && strcmp(s, ".") != 0 && strcmp(s, "..") != 0 && !strpbrk(s, "/\r\n");
}

static int join_parts(const char *const *parts, int nparts, char *out, size_t cap)
{
    out[0] = 0;
    for (int i = 0; i < nparts; i++) {
        if (!valid_part(parts[i]))
            return -1;
        char tmp[CLOUD_ID_MAX];
        if (join(tmp, sizeof(tmp), out, parts[i]) != 0 || strlen(tmp) >= cap)
            return -1;
        str_copy(out, cap, tmp);
    }
    return 0;
}

static int mkpath(ftp_conn *c, const char *path, int create)
{
    int code = cmd(c, "CWD %s", path);
    if (code == 250)
        return 0;
    if (code != 550)
        return fail(c, code, FTP_PATH_LOOKUP);
    if (!create)
        return set_err(c, "error.not_found");
    char pre[PS5T_PATH_MAX];
    size_t len = strlen(path);
    for (size_t i = 1; i <= len; i++) {
        if (i < len && path[i] != '/')
            continue;
        if (path[i - 1] == '/')
            continue;
        memcpy(pre, path, i);
        pre[i] = 0;
        code = cmd(c, "CWD %s", pre);
        if (code == 250)
            continue;
        if (code != 550)
            return fail(c, code, FTP_PATH_LOOKUP);
        int mk = cmd(c, "MKD %s", pre);
        if (mk == 257 || mk == 250)
            continue;
        code = cmd(c, "CWD %s", pre);
        if (code != 250)
            return fail(c, mk, FTP_PATH_OTHER);
    }
    return 0;
}

static int is_private(const char *ip)
{
    int a, b, x, y;
    if (sscanf(ip, "%d.%d.%d.%d", &a, &b, &x, &y) != 4)
        return 1;
    return a == 0 || a == 10 || a == 127 || a >= 224 || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168) ||
           (a == 169 && b == 254) || (a == 100 && b >= 64 && b <= 127);
}

static int open_data(ftp_conn *c)
{
    char ip[64];
    int port = -1;
    int code = cmd(c, "PASV");
    if (code == 227) {
        int h[6];
        const char *p = c->line + 4;
        while (*p && (*p < '0' || *p > '9'))
            p++;
        if (sscanf(p, "%d,%d,%d,%d,%d,%d", &h[0], &h[1], &h[2], &h[3], &h[4], &h[5]) == 6 && h[4] >= 0 && h[4] < 256 &&
            h[5] >= 0 && h[5] < 256) {
            snprintf(ip, sizeof(ip), "%d.%d.%d.%d", h[0], h[1], h[2], h[3]);
            port = h[4] * 256 + h[5];
            if (is_private(ip) && netio_peer_ip(c->fd, ip, sizeof(ip)) != 0)
                port = -1;
        }
    } else if (code > 0) {
        code = cmd(c, "EPSV");
        const char *p = code == 229 ? strchr(c->line, '(') : NULL;
        if (p && p[1] && p[2] == p[1] && p[3] == p[1]) {
            char delim = p[1];
            char *end = NULL;
            long v = strtol(p + 4, &end, 10);
            if (end && *end == delim && v > 0 && v < 65536 && netio_peer_ip(c->fd, ip, sizeof(ip)) == 0)
                port = (int)v;
        }
    }
    if (code < 0)
        return -1;
    if (port <= 0 || port > 65535) {
        if (code != 227 && code != 229)
            fail(c, code, FTP_PATH_OTHER);
        else
            set_err(c, "error.network");
        return -1;
    }
    int fd = netio_connect(ip, port, NETIO_CONNECT_MS, c->err, c->cap);
    if (fd < 0)
        set_err(c, "error.network");
    return fd;
}

static int begin_xfer(ftp_conn *c, int kind, int *code, const char *verb, const char *arg)
{
    int dfd = open_data(c);
    if (dfd < 0)
        return -1;
    *code = arg ? cmd(c, "%s %s", verb, arg) : cmd(c, "%s", verb);
    if (*code == 150 || *code == 125)
        return dfd;
    netio_close(dfd);
    if (*code >= 0)
        fail(c, *code, kind);
    return -1;
}

static void progress(job *j, int64_t done, int64_t total, int *last)
{
    if (!j || total <= 0)
        return;
    int pct = (int)(done * 100 / total);
    if (pct != *last) {
        *last = pct;
        job_progress(j, pct, NULL, NULL);
    }
}

static void quiet_cmd_dele(ftp_conn *c, const char *path)
{
    char scratch[64];
    char *err = c->err;
    size_t cap = c->cap;
    c->err = scratch;
    c->cap = sizeof(scratch);
    cmd(c, "DELE %s", path);
    c->err = err;
    c->cap = cap;
}

static int store(ftp_conn *c, const char *path, const ftp_src *src, int64_t total, job *j)
{
    int code = 0;
    int dfd = begin_xfer(c, FTP_PATH_OTHER, &code, "STOR", path);
    if (dfd < 0)
        return -1;
    char *buf = src->fd >= 0 ? malloc(FTP_CHUNK) : NULL;
    if (src->fd >= 0 && !buf) {
        netio_close(dfd);
        reply(c);
        quiet_cmd_dele(c, path);
        return set_err(c, "error.io");
    }
    int64_t sent = 0;
    int last = -1;
    int rc = 0;
    int cancelled = 0;
    for (;;) {
        if (j && job_cancelled(j)) {
            cancelled = 1;
            break;
        }
        const char *p;
        ssize_t n;
        if (src->fd >= 0) {
            n = read(src->fd, buf, FTP_CHUNK);
            if (n < 0 && errno == EINTR)
                continue;
            if (n < 0) {
                rc = set_err(c, "error.io");
                break;
            }
            p = buf;
        } else {
            n = (ssize_t)(src->len - (size_t)sent);
            p = src->mem + sent;
        }
        if (n == 0)
            break;
        if (netio_send_all(dfd, p, (size_t)n, c->err, c->cap) != 0) {
            rc = -1;
            break;
        }
        sent += n;
        progress(j, sent, total, &last);
    }
    free(buf);
    netio_close(dfd);
    char saved[64];
    str_copy(saved, sizeof(saved), c->err);
    code = reply(c);
    if (cancelled) {
        quiet_cmd_dele(c, path);
        return set_err(c, "error.cancelled");
    }
    if (code == 552 || code == 452)
        rc = set_err(c, "error.no_space");
    else if (rc == 0 && code != 226 && code != 250)
        rc = code < 0 ? -1 : fail(c, code, FTP_PATH_OTHER);
    else if (rc != 0)
        str_copy(c->err, c->cap, saved);
    if (rc != 0)
        quiet_cmd_dele(c, path);
    return rc;
}

static int rename_over(ftp_conn *c, const char *from, const char *to)
{
    int code = cmd(c, "RNFR %s", from);
    if (code != 350)
        return fail(c, code, FTP_PATH_LOOKUP);
    code = cmd(c, "RNTO %s", to);
    if (code == 250)
        return 0;
    if (code < 500)
        return fail(c, code, FTP_PATH_OTHER);
    quiet_cmd_dele(c, to);
    code = cmd(c, "RNFR %s", from);
    if (code != 350)
        return fail(c, code, FTP_PATH_LOOKUP);
    code = cmd(c, "RNTO %s", to);
    return code == 250 ? 0 : fail(c, code, FTP_PATH_OTHER);
}

static int ftp_ensure_common(const cloud_dest *d, const char *const *parts, int nparts, char *folder_id, size_t cap,
                             char *err, size_t ecap, int create)
{
    char rel[CLOUD_ID_MAX];
    if (join_parts(parts, nparts, rel, sizeof(rel)) != 0 || strlen(rel) >= cap) {
        str_copy(err, ecap, "error.permission_denied");
        return -1;
    }
    ftp_conn c;
    if (ftp_open(&c, d, err, ecap) != 0)
        return -1;
    char path[PS5T_PATH_MAX];
    int rc = full_path(&c, d, rel, path, sizeof(path));
    if (rc == 0)
        rc = mkpath(&c, path, create);
    ftp_close(&c);
    if (rc == 0)
        str_copy(folder_id, cap, rel);
    return rc;
}

static int ftp_ensure_folder(const cloud_dest *d, const char *const *parts, int nparts, char *folder_id, size_t cap,
                             char *err, size_t ecap)
{
    return ftp_ensure_common(d, parts, nparts, folder_id, cap, err, ecap, 1);
}

static int ftp_find_folder(const cloud_dest *d, const char *const *parts, int nparts, char *folder_id, size_t cap,
                           char *err, size_t ecap)
{
    return ftp_ensure_common(d, parts, nparts, folder_id, cap, err, ecap, 0);
}

static int ftp_check(const cloud_dest *d, char *err, size_t cap)
{
    ftp_conn c;
    if (ftp_open(&c, d, err, cap) != 0)
        return -1;
    char base[PS5T_PATH_MAX], probe[PS5T_PATH_MAX], name[64];
    snprintf(name, sizeof(name), "%s-%s", FTP_PROBE, d->id);
    int rc = full_path(&c, d, "", base, sizeof(base));
    if (rc == 0)
        rc = mkpath(&c, base, 1);
    if (rc == 0 && join(probe, sizeof(probe), base, name) != 0)
        rc = set_err(&c, "error.permission_denied");
    if (rc == 0) {
        static const char data[] = "ps5-tools\n";
        ftp_src src = {-1, data, sizeof(data) - 1};
        rc = store(&c, probe, &src, (int64_t)src.len, NULL);
    }
    if (rc == 0) {
        int code = cmd(&c, "DELE %s", probe);
        if (code != 250)
            rc = fail(&c, code, FTP_PATH_OTHER);
    }
    ftp_close(&c);
    return rc;
}

static int ftp_upload(const cloud_dest *d, const char *folder_id, const char *name, const char *local_path, job *j,
                      char *err, size_t cap)
{
    if (!valid_part(name)) {
        str_copy(err, cap, "error.permission_denied");
        return -1;
    }
    int lfd = fs_open_regular(local_path, O_RDONLY, 0);
    struct stat st;
    if (lfd < 0 || fstat(lfd, &st) != 0) {
        if (lfd >= 0)
            close(lfd);
        str_copy(err, cap, "error.io");
        return -1;
    }
    ftp_conn c;
    if (ftp_open(&c, d, err, cap) != 0) {
        close(lfd);
        return -1;
    }
    char dir[PS5T_PATH_MAX], final[PS5T_PATH_MAX], part[PS5T_PATH_MAX + 8];
    int rc = full_path(&c, d, folder_id, dir, sizeof(dir));
    if (rc == 0 && join(final, sizeof(final), dir, name) != 0)
        rc = set_err(&c, "error.permission_denied");
    if (rc == 0) {
        snprintf(part, sizeof(part), "%s.part", final);
        ftp_src src = {lfd, NULL, 0};
        rc = store(&c, part, &src, (int64_t)st.st_size, j);
    }
    if (rc == 0) {
        rc = rename_over(&c, part, final);
        if (rc != 0)
            quiet_cmd_dele(&c, part);
    }
    close(lfd);
    ftp_close(&c);
    return rc;
}

static int local_room(const char *local_path, int64_t need)
{
    if (need <= 0)
        return 1;
    char dir[PS5T_PATH_MAX];
    str_copy(dir, sizeof(dir), local_path);
    char *slash = strrchr(dir, '/');
    if (!slash)
        str_copy(dir, sizeof(dir), ".");
    else if (slash == dir)
        dir[1] = 0;
    else
        *slash = 0;
    int64_t avail = fs_avail_bytes(dir);
    return avail < 0 || avail >= need;
}

static int ftp_download(const cloud_dest *d, const char *file_id, const char *local_path, job *j, char *err, size_t cap)
{
    ftp_conn c;
    if (ftp_open(&c, d, err, cap) != 0)
        return -1;
    char path[PS5T_PATH_MAX];
    if (full_path(&c, d, file_id, path, sizeof(path)) != 0) {
        ftp_close(&c);
        return -1;
    }
    int64_t total = -1;
    int code = cmd(&c, "SIZE %s", path);
    if (code == 213) {
        char *end = NULL;
        long long v = strtoll(c.line + 4, &end, 10);
        if (end != c.line + 4 && v >= 0)
            total = v;
    } else if (code == 550) {
        set_err(&c, "error.not_found");
        ftp_close(&c);
        return -1;
    } else if (code < 0) {
        ftp_close(&c);
        return -1;
    }
    if (!local_room(local_path, total)) {
        set_err(&c, "error.no_space");
        ftp_close(&c);
        return -1;
    }
    int dfd = begin_xfer(&c, FTP_PATH_LOOKUP, &code, "RETR", path);
    if (dfd < 0) {
        ftp_close(&c);
        return -1;
    }
    int lfd = fs_open_regular(local_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    char *buf = lfd >= 0 ? malloc(FTP_CHUNK) : NULL;
    int rc = 0;
    int cancelled = 0;
    if (!buf) {
        rc = set_err(&c, "error.io");
    } else {
        int64_t got = 0;
        int last = -1;
        for (;;) {
            if (j && job_cancelled(j)) {
                cancelled = 1;
                break;
            }
            ssize_t n = netio_recv(dfd, buf, FTP_CHUNK, c.err, c.cap);
            if (n < 0) {
                rc = -1;
                break;
            }
            if (n == 0)
                break;
            ssize_t off = 0;
            while (off < n) {
                ssize_t w = write(lfd, buf + off, (size_t)(n - off));
                if (w < 0 && errno == EINTR)
                    continue;
                if (w <= 0)
                    break;
                off += w;
            }
            if (off < n) {
                rc = set_err(&c, errno == ENOSPC ? "error.no_space" : "error.io");
                break;
            }
            got += n;
            progress(j, got, total, &last);
        }
    }
    free(buf);
    netio_close(dfd);
    char saved[64];
    str_copy(saved, sizeof(saved), c.err);
    code = reply(&c);
    if (cancelled)
        rc = set_err(&c, "error.cancelled");
    else if (rc == 0 && code != 226 && code != 250)
        rc = code < 0 ? -1 : fail(&c, code, FTP_PATH_LOOKUP);
    else if (rc != 0)
        str_copy(c.err, c.cap, saved);
    if (lfd >= 0 && close(lfd) != 0 && rc == 0)
        rc = set_err(&c, "error.io");
    if (rc != 0 && lfd >= 0)
        unlink(local_path);
    ftp_close(&c);
    return rc;
}

static void mlsd_time(char *out, size_t cap, const char *v)
{
    out[0] = 0;
    for (int i = 0; i < 14; i++)
        if (v[i] < '0' || v[i] > '9')
            return;
    snprintf(out, cap, "%.4s-%.2s-%.2sT%.2s:%.2s:%.2sZ", v, v + 4, v + 6, v + 8, v + 10, v + 12);
}

static int parse_mlsd(char *line, cloud_file *f)
{
    char *sp = strchr(line, ' ');
    if (!sp || !sp[1])
        return -1;
    *sp = 0;
    const char *name = sp + 1;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return -1;
    memset(f, 0, sizeof(*f));
    str_copy(f->name, sizeof(f->name), name);
    char modify[40] = "", create[40] = "";
    char *save = NULL;
    for (char *fact = strtok_r(line, ";", &save); fact; fact = strtok_r(NULL, ";", &save)) {
        char *eq = strchr(fact, '=');
        if (!eq)
            continue;
        *eq = 0;
        const char *v = eq + 1;
        if (strcasecmp(fact, "type") == 0) {
            if (strcasecmp(v, "cdir") == 0 || strcasecmp(v, "pdir") == 0)
                return -1;
            f->is_folder = strcasecmp(v, "dir") == 0;
        } else if (strcasecmp(fact, "size") == 0 || strcasecmp(fact, "sizd") == 0) {
            f->size = strtoll(v, NULL, 10);
        } else if (strcasecmp(fact, "modify") == 0) {
            mlsd_time(modify, sizeof(modify), v);
        } else if (strcasecmp(fact, "create") == 0) {
            mlsd_time(create, sizeof(create), v);
        }
    }
    str_copy(f->created, sizeof(f->created), create[0] ? create : modify);
    return 0;
}

static int month_index(const char *s)
{
    static const char names[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    if (strlen(s) != 3)
        return -1;
    for (int i = 0; i < 12; i++)
        if (strncasecmp(names + i * 3, s, 3) == 0)
            return i;
    return -1;
}

static int parse_list(const char *line, cloud_file *f)
{
    if (!strchr("-dl", line[0]))
        return -1;
    size_t at[9], len[9];
    int nt = 0;
    const char *p = line;
    while (nt < 9) {
        while (*p == ' ')
            p++;
        if (!*p)
            break;
        at[nt] = (size_t)(p - line);
        while (*p && *p != ' ')
            p++;
        len[nt] = (size_t)(p - line) - at[nt];
        nt++;
    }
    char tok[9][32];
    for (int i = 0; i < nt; i++)
        snprintf(tok[i], sizeof(tok[i]), "%.*s", (int)(len[i] < 31 ? len[i] : 31), line + at[i]);
    int m = -1;
    for (int i = 3; i + 3 < nt && m < 0; i++)
        if (month_index(tok[i]) >= 0 && tok[i - 1][0] >= '0' && tok[i - 1][0] <= '9')
            m = i;
    if (m < 0)
        return -1;
    const char *name = line + at[m + 2] + len[m + 2];
    if (*name == ' ')
        name++;
    char full[256];
    str_copy(full, sizeof(full), name);
    if (line[0] == 'l') {
        char *arrow = strstr(full, " -> ");
        if (arrow)
            *arrow = 0;
    }
    if (!full[0] || strcmp(full, ".") == 0 || strcmp(full, "..") == 0)
        return -1;
    memset(f, 0, sizeof(*f));
    str_copy(f->name, sizeof(f->name), full);
    f->size = strtoll(tok[m - 1], NULL, 10);
    f->is_folder = line[0] == 'd';
    int mon = month_index(tok[m]);
    int day = atoi(tok[m + 1]);
    int hh = 0, mm = 0, year = 0;
    time_t now = (time_t)now_unix();
    struct tm tm;
    gmtime_r(&now, &tm);
    if (sscanf(tok[m + 2], "%d:%d", &hh, &mm) == 2) {
        year = tm.tm_year + 1900;
        if (mon > tm.tm_mon + 1 || (mon == tm.tm_mon + 1 && day > tm.tm_mday + 1))
            year--;
    } else {
        hh = mm = 0;
        year = atoi(tok[m + 2]);
    }
    if (year > 1900 && day >= 1 && day <= 31 && hh >= 0 && hh < 24 && mm >= 0 && mm < 60)
        snprintf(f->created, sizeof(f->created), "%04d-%02d-%02dT%02d:%02d:00Z", year, mon + 1, day, hh, mm);
    return 0;
}

static int read_listing(ftp_conn *c, int dfd, sbuf *out)
{
    char buf[8192];
    for (;;) {
        ssize_t n = netio_recv(dfd, buf, sizeof(buf), c->err, c->cap);
        if (n < 0)
            return -1;
        if (n == 0)
            return 0;
        if (out->len + (size_t)n > FTP_LIST_MAX)
            return set_err(c, "error.network");
        sb_putn(out, buf, (size_t)n);
        if (out->oom)
            return set_err(c, "error.io");
    }
}

static int ftp_list(const cloud_dest *d, const char *folder_id, cloud_file *out, int max, char *err, size_t cap)
{
    ftp_conn c;
    if (ftp_open(&c, d, err, cap) != 0)
        return -1;
    char dir[PS5T_PATH_MAX];
    int code = 0;
    int rc = full_path(&c, d, folder_id, dir, sizeof(dir));
    if (rc == 0) {
        code = cmd(&c, "CWD %s", dir);
        if (code != 250)
            rc = fail(&c, code, FTP_PATH_LOOKUP);
    }
    int mlsd = 1;
    int dfd = -1;
    if (rc == 0) {
        dfd = begin_xfer(&c, FTP_PATH_LOOKUP, &code, "MLSD", NULL);
        if (dfd < 0 && code >= 500 && code != 550 && code != 530) {
            mlsd = 0;
            dfd = begin_xfer(&c, FTP_PATH_LOOKUP, &code, "LIST", NULL);
        }
        if (dfd < 0)
            rc = -1;
    }
    sbuf text;
    sb_init(&text);
    if (rc == 0) {
        rc = read_listing(&c, dfd, &text);
        netio_close(dfd);
        char saved[64];
        str_copy(saved, sizeof(saved), c.err);
        code = reply(&c);
        if (rc == 0 && code != 226 && code != 250)
            rc = code < 0 ? -1 : fail(&c, code, FTP_PATH_LOOKUP);
        else if (rc != 0)
            str_copy(c.err, c.cap, saved);
    }
    ftp_close(&c);
    int n = 0;
    if (rc == 0 && text.len) {
        sb_putc(&text, 0);
        char *save = NULL;
        for (char *line = strtok_r(text.p, "\r\n", &save); line && n < max; line = strtok_r(NULL, "\r\n", &save)) {
            cloud_file *f = &out[n];
            if ((mlsd ? parse_mlsd(line, f) : parse_list(line, f)) != 0)
                continue;
            if (join(f->id, sizeof(f->id), folder_id, f->name) != 0)
                continue;
            n++;
        }
    }
    sb_free(&text);
    return rc == 0 ? n : -1;
}

static int ftp_remove(const cloud_dest *d, const char *file_id, char *err, size_t cap)
{
    ftp_conn c;
    if (ftp_open(&c, d, err, cap) != 0)
        return -1;
    char path[PS5T_PATH_MAX];
    int rc = full_path(&c, d, file_id, path, sizeof(path));
    if (rc == 0) {
        int code = cmd(&c, "DELE %s", path);
        if (code != 250)
            rc = fail(&c, code, FTP_PATH_OTHER);
    }
    ftp_close(&c);
    return rc;
}

const cloud_provider cloud_ftp = {
    .id = "ftp",
    .name_key = "provider.ftp",
    .needs_link = 0,
    .default_port = 21,
    .check = ftp_check,
    .ensure_folder = ftp_ensure_folder,
    .find_folder = ftp_find_folder,
    .upload = ftp_upload,
    .list = ftp_list,
    .download = ftp_download,
    .remove = ftp_remove,
};
