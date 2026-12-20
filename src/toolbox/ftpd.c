#include "ftpd.h"
#include "../core/auth.h"
#include "../core/changes.h"
#include "../core/log.h"
#include "../core/fspolicy.h"
#include "../core/vfs.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define FTP_BUF (512 * 1024)
#define FTP_LINE 4096
#define FTP_DATA_TIMEOUT 60
#define FTP_MAX_FAILS 3
#define FTP_LOGIN_IDLE_SEC 30
#define FTP_LOGIN_SEC 120

typedef struct {
    tb_client *c;
    int fd;
    char rbuf[FTP_LINE];
    size_t rlen;
    char cwd[PS5T_PATH_MAX];
    char user[64];
    int user_set;
    int logged;
    int fails;
    int64_t rest;
    char rnfr[PS5T_PATH_MAX];
    int have_rnfr;
    int pasv_fd;
    int have_port;
    struct sockaddr_in port_addr;
    struct sockaddr_in local;
    struct sockaddr_in peer;
    char *buf;
    int aborted;
    int64_t login_until;
    char peer_name[AUTH_PEER_LEN];
} ftp_sess;

typedef int (*ftp_fn)(ftp_sess *s, char *arg);

static void ftp_session(tb_client *c);

static tb_server g_srv = {
    .name = "ftp",
    .busy = "421 Too many connections, try again later\r\n",
    .max_clients = 8,
    .fn = ftp_session,
    .lock = PTHREAD_MUTEX_INITIALIZER,
    .cond = PTHREAD_COND_INITIALIZER,
    .listen_fd = -1,
    .wake = {-1, -1},
};

tb_server *ftpd_server(void)
{
    return &g_srv;
}

static int reply(ftp_sess *s, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static int reply(ftp_sess *s, const char *fmt, ...)
{
    char line[PS5T_PATH_MAX * 2 + 64];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line) - 2, fmt, ap);
    va_end(ap);
    if (n < 0)
        return -1;
    if ((size_t)n > sizeof(line) - 3)
        n = (int)sizeof(line) - 3;
    line[n++] = '\r';
    line[n++] = '\n';
    return tb_send_all(s->fd, line, (size_t)n);
}

static void quote_path(char *out, size_t cap, const char *in)
{
    size_t o = 0;
    for (const char *p = in; *p && o + 3 < cap; p++) {
        if (*p == '"')
            out[o++] = '"';
        out[o++] = *p;
    }
    out[o] = 0;
}

static void clean_line(char *line)
{
    size_t o = 0;
    for (size_t i = 0; line[i]; i++) {
        unsigned char ch = (unsigned char)line[i];
        if (ch == 0xff) {
            unsigned char nx = (unsigned char)line[i + 1];
            if (nx == 0xff) {
                line[o++] = (char)0xff;
                i++;
            } else if (nx >= 251 && nx <= 254 && line[i + 2]) {
                i += 2;
            } else if (nx) {
                i++;
            }
            continue;
        }
        if (ch == '\r')
            continue;
        line[o++] = (char)ch;
    }
    line[o] = 0;
}

static int take_line(ftp_sess *s, char *line, size_t cap)
{
    char *nl = memchr(s->rbuf, '\n', s->rlen);
    if (!nl) {
        if (s->rlen >= sizeof(s->rbuf)) {
            s->rlen = 0;
            str_copy(line, cap, "\x01");
            return 1;
        }
        return 0;
    }
    size_t n = (size_t)(nl - s->rbuf);
    size_t take = n < cap - 1 ? n : cap - 1;
    memcpy(line, s->rbuf, take);
    line[take] = 0;
    memmove(s->rbuf, nl + 1, s->rlen - n - 1);
    s->rlen -= n + 1;
    clean_line(line);
    return 1;
}

static int read_line(ftp_sess *s, char *line, size_t cap)
{
    int64_t idle_until = now_mono() + (s->logged ? TB_IDLE_SEC : FTP_LOGIN_IDLE_SEC);
    for (;;) {
        if (!s->logged && now_mono() > s->login_until) {
            reply(s, "421 Login timeout, closing control connection");
            return -1;
        }
        if (take_line(s, line, cap))
            return 0;
        if (tb_server_stopping(s->c))
            return -1;
        struct pollfd p;
        p.fd = s->fd;
        p.events = POLLIN;
        p.revents = 0;
        int r = poll(&p, 1, 1000);
        if (r < 0 && errno == EINTR)
            continue;
        if (r < 0)
            return -1;
        if (r == 0) {
            if (now_mono() > idle_until) {
                reply(s, "421 Idle timeout, closing control connection");
                return -1;
            }
            continue;
        }
        ssize_t got = recv(s->fd, s->rbuf + s->rlen, sizeof(s->rbuf) - s->rlen, 0);
        if (got < 0 && (errno == EINTR || errno == EAGAIN))
            continue;
        if (got <= 0)
            return -1;
        s->rlen += (size_t)got;
    }
}

static int check_abort(ftp_sess *s)
{
    struct pollfd p;
    p.fd = s->fd;
    p.events = POLLIN;
    p.revents = 0;
    if (poll(&p, 1, 0) > 0 && (p.revents & POLLIN) && s->rlen < sizeof(s->rbuf)) {
        ssize_t got = recv(s->fd, s->rbuf + s->rlen, sizeof(s->rbuf) - s->rlen, 0);
        if (got > 0)
            s->rlen += (size_t)got;
    }
    char *nl = memchr(s->rbuf, '\n', s->rlen);
    if (!nl)
        return 0;
    char tmp[64];
    size_t n = (size_t)(nl - s->rbuf);
    if (n >= sizeof(tmp))
        return 0;
    memcpy(tmp, s->rbuf, n);
    tmp[n] = 0;
    clean_line(tmp);
    char *t = tmp;
    while (*t == ' ' || (unsigned char)*t < 0x20)
        t++;
    if (strncasecmp(t, "ABOR", 4) != 0 || (t[4] && t[4] != ' '))
        return 0;
    memmove(s->rbuf, nl + 1, s->rlen - n - 1);
    s->rlen -= n + 1;
    s->aborted = 1;
    return 1;
}

static int resolve(ftp_sess *s, const char *arg, char *norm, char *real)
{
    if (vfs_resolve(s->cwd, arg, norm, PS5T_PATH_MAX, real, PS5T_PATH_MAX) != 0)
        return -1;
    if (vfs_is_private(norm))
        return -2;
    return 0;
}

static int resolve_or_reply(ftp_sess *s, const char *arg, char *norm, char *real)
{
    int r = resolve(s, arg, norm, real);
    if (r == -2)
        reply(s, "550 Permission denied");
    else if (r != 0)
        reply(s, "550 Invalid path");
    return r;
}

static void close_pasv(ftp_sess *s)
{
    if (s->pasv_fd >= 0) {
        tb_client_set_aux(s->c, -1);
        close(s->pasv_fd);
        s->pasv_fd = -1;
    }
}

static void big_buffers(int fd)
{
    int sz = 1024 * 1024;
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sz, sizeof(sz));
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &sz, sizeof(sz));
}

static int data_open(ftp_sess *s)
{
    int fd = -1;
    if (s->pasv_fd >= 0) {
        int lfd = s->pasv_fd;
        int waited = 0;
        for (;;) {
            if (tb_server_stopping(s->c) || waited >= 30)
                break;
            struct pollfd p;
            p.fd = lfd;
            p.events = POLLIN;
            p.revents = 0;
            int r = poll(&p, 1, 1000);
            if (r < 0 && errno == EINTR)
                continue;
            if (r < 0)
                break;
            if (r == 0) {
                waited++;
                continue;
            }
            struct sockaddr_in a;
            socklen_t al = sizeof(a);
            fd = accept(lfd, (struct sockaddr *)&a, &al);
            if (fd >= 0 && a.sin_addr.s_addr != s->peer.sin_addr.s_addr) {
                close(fd);
                fd = -1;
                continue;
            }
            break;
        }
        close_pasv(s);
    } else if (s->have_port) {
        fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd >= 0) {
            tb_client_set_aux(s->c, fd);
            tb_sock_timeout(fd, FTP_DATA_TIMEOUT);
            big_buffers(fd);
            if (connect(fd, (struct sockaddr *)&s->port_addr, sizeof(s->port_addr)) != 0) {
                tb_client_set_aux(s->c, -1);
                close(fd);
                fd = -1;
            }
        }
        s->have_port = 0;
    }
    if (fd < 0)
        return -1;
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    tb_sock_timeout(fd, FTP_DATA_TIMEOUT);
    big_buffers(fd);
    tb_client_set_aux(s->c, fd);
    return fd;
}

static void data_close(ftp_sess *s, int fd)
{
    tb_client_set_aux(s->c, -1);
    close(fd);
}

static int need_data(ftp_sess *s)
{
    if (s->pasv_fd < 0 && !s->have_port) {
        reply(s, "425 Use PORT or PASV first");
        return -1;
    }
    return 0;
}

static int open_data_or_reply(ftp_sess *s, const char *what)
{
    reply(s, "150 Opening BINARY mode data connection for %s", what);
    int fd = data_open(s);
    if (fd < 0)
        reply(s, "425 Cannot open data connection");
    return fd;
}

static int send_buf_data(ftp_sess *s, const char *what, const char *data, size_t len)
{
    int fd = open_data_or_reply(s, what);
    if (fd < 0)
        return 0;
    int rc = tb_send_all(fd, data, len);
    data_close(s, fd);
    if (rc != 0)
        reply(s, "426 Connection closed, transfer aborted");
    else
        reply(s, "226 Transfer complete");
    return 0;
}

static int alloc_buf(ftp_sess *s)
{
    if (!s->buf)
        s->buf = malloc(FTP_BUF);
    if (!s->buf) {
        reply(s, "451 Out of memory");
        return -1;
    }
    return 0;
}

static void fmt_time(char *out, size_t cap, time_t t)
{
    struct tm tm;
    gmtime_r(&t, &tm);
    strftime(out, cap, "%Y%m%d%H%M%S", &tm);
}

static void mlsx_facts(sbuf *b, const struct stat *st, const char *name)
{
    char mt[32];
    fmt_time(mt, sizeof(mt), st->st_mtime);
    if (S_ISDIR(st->st_mode))
        sb_printf(b, "type=dir;modify=%s;perm=elcmfd;unix.mode=0%o; %s", mt, (unsigned)(st->st_mode & 07777), name);
    else
        sb_printf(b, "type=file;size=%lld;modify=%s;perm=adfrw;unix.mode=0%o; %s", (long long)st->st_size, mt,
                  (unsigned)(st->st_mode & 07777), name);
}

enum { LIST_LONG, LIST_NAMES, LIST_MLSD };

static int build_list(ftp_sess *s, const char *norm, const char *real, int kind, sbuf *b)
{
    struct stat st;
    if (stat(real, &st) != 0)
        return -1;
    int64_t now = now_unix();
    if (!S_ISDIR(st.st_mode)) {
        if (kind == LIST_MLSD)
            return -2;
        const char *base = strrchr(norm, '/');
        base = base ? base + 1 : norm;
        if (kind == LIST_LONG)
            tb_ls_line(b, base, &st, now);
        else
            sb_puts(b, base);
        sb_puts(b, "\r\n");
        return 0;
    }
    DIR *d = opendir(real);
    if (!d)
        return -1;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        char cn[PS5T_PATH_MAX], cr[PS5T_PATH_MAX];
        if (vfs_resolve(norm, e->d_name, cn, sizeof(cn), cr, sizeof(cr)) != 0 || vfs_is_private(cn))
            continue;
        if (kind == LIST_NAMES) {
            sb_puts(b, e->d_name);
            sb_puts(b, "\r\n");
            continue;
        }
        struct stat cs;
        if (kind == LIST_LONG ? lstat(cr, &cs) != 0 : stat(cr, &cs) != 0)
            continue;
        if (kind == LIST_LONG)
            tb_ls_line(b, e->d_name, &cs, now);
        else
            mlsx_facts(b, &cs, e->d_name);
        sb_puts(b, "\r\n");
    }
    closedir(d);
    return 0;
}

static const char *skip_list_opts(const char *arg)
{
    while (arg && *arg == '-') {
        while (*arg && *arg != ' ')
            arg++;
        while (*arg == ' ')
            arg++;
    }
    return arg ? arg : "";
}

static int do_list(ftp_sess *s, char *arg, int kind)
{
    const char *path = kind == LIST_MLSD ? arg : skip_list_opts(arg);
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    if (resolve_or_reply(s, path, norm, real) != 0)
        return 0;
    if (need_data(s) != 0)
        return 0;
    sbuf b;
    sb_init(&b);
    int r = build_list(s, norm, real, kind, &b);
    if (r == -2) {
        reply(s, "501 Not a directory");
    } else if (r != 0 || b.oom) {
        close_pasv(s);
        s->have_port = 0;
        reply(s, "550 Cannot list directory");
    } else {
        send_buf_data(s, "file list", b.p ? b.p : "", b.len);
    }
    sb_free(&b);
    return 0;
}

static int h_list(ftp_sess *s, char *arg)
{
    return do_list(s, arg, LIST_LONG);
}

static int h_nlst(ftp_sess *s, char *arg)
{
    return do_list(s, arg, LIST_NAMES);
}

static int h_mlsd(ftp_sess *s, char *arg)
{
    return do_list(s, arg, LIST_MLSD);
}

static int h_mlst(ftp_sess *s, char *arg)
{
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    if (resolve_or_reply(s, arg, norm, real) != 0)
        return 0;
    struct stat st;
    if (stat(real, &st) != 0) {
        reply(s, "550 No such file or directory");
        return 0;
    }
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "250-Listing\r\n ");
    mlsx_facts(&b, &st, norm);
    sb_puts(&b, "\r\n250 End\r\n");
    if (!b.oom)
        tb_send_all(s->fd, b.p, b.len);
    sb_free(&b);
    return 0;
}

static int h_user(ftp_sess *s, char *arg)
{
    str_copy(s->user, sizeof(s->user), arg);
    s->user_set = 1;
    s->logged = 0;
    reply(s, "331 Password required for %s", s->user);
    return 0;
}

static int h_pass(ftp_sess *s, char *arg)
{
    if (s->logged) {
        reply(s, "230 Already logged in");
        return 0;
    }
    if (!s->user_set) {
        reply(s, "503 Login with USER first");
        return 0;
    }
    if (auth_check_peer(s->user, arg, s->peer_name)) {
        s->logged = 1;
        s->fails = 0;
        str_copy(s->cwd, sizeof(s->cwd), "/");
        log_msg("ftp: %s logged in", s->user);
        reply(s, "230 Login successful");
        return 0;
    }
    s->user_set = 0;
    s->fails++;
    for (int i = 0; i < 10 && !tb_server_stopping(s->c); i++)
        sleep_ms(100);
    log_msg("ftp: failed login");
    reply(s, "530 Login incorrect");
    if (s->fails >= FTP_MAX_FAILS) {
        reply(s, "421 Too many failed logins");
        return 1;
    }
    return 0;
}

static int h_quit(ftp_sess *s, char *arg)
{
    reply(s, "221 Goodbye");
    return 1;
}

static int h_syst(ftp_sess *s, char *arg)
{
    reply(s, "215 UNIX Type: L8");
    return 0;
}

static int h_feat(ftp_sess *s, char *arg)
{
    static const char feat[] = "211-Features:\r\n EPRT\r\n EPSV\r\n MDTM\r\n MLST type*;size*;modify*;perm*;unix.mode*;\r\n"
                               " PASV\r\n REST STREAM\r\n SIZE\r\n TVFS\r\n UTF8\r\n211 End\r\n";
    tb_send_all(s->fd, feat, sizeof(feat) - 1);
    return 0;
}

static int h_opts(ftp_sess *s, char *arg)
{
    if (strncasecmp(arg, "UTF8", 4) == 0)
        reply(s, "200 Always in UTF8 mode");
    else if (strncasecmp(arg, "MLST", 4) == 0)
        reply(s, "200 MLST OPTS type;size;modify;perm;unix.mode;");
    else
        reply(s, "501 Option not understood");
    return 0;
}

static int h_noop(ftp_sess *s, char *arg)
{
    reply(s, "200 NOOP ok");
    return 0;
}

static int h_auth(ftp_sess *s, char *arg)
{
    reply(s, "502 TLS is not supported");
    return 0;
}

static int h_pwd(ftp_sess *s, char *arg)
{
    char q[PS5T_PATH_MAX * 2];
    quote_path(q, sizeof(q), s->cwd);
    reply(s, "257 \"%s\" is the current directory", q);
    return 0;
}

static int h_cwd(ftp_sess *s, char *arg)
{
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    if (resolve_or_reply(s, arg[0] ? arg : "/", norm, real) != 0)
        return 0;
    struct stat st;
    if (stat(real, &st) != 0 || !S_ISDIR(st.st_mode)) {
        reply(s, "550 No such directory");
        return 0;
    }
    str_copy(s->cwd, sizeof(s->cwd), norm);
    reply(s, "250 Directory changed to %s", norm);
    return 0;
}

static int h_cdup(ftp_sess *s, char *arg)
{
    char up[] = "..";
    return h_cwd(s, up);
}

static int h_type(ftp_sess *s, char *arg)
{
    char t = (char)(arg[0] & ~0x20);
    if (t == 'I' || t == 'A' || t == 'L')
        reply(s, "200 Type set to %c", t == 'A' ? 'A' : 'I');
    else
        reply(s, "504 Type not supported");
    return 0;
}

static int h_mode(ftp_sess *s, char *arg)
{
    if ((arg[0] & ~0x20) == 'S')
        reply(s, "200 Mode set to S");
    else
        reply(s, "504 Only stream mode is supported");
    return 0;
}

static int h_stru(ftp_sess *s, char *arg)
{
    if ((arg[0] & ~0x20) == 'F')
        reply(s, "200 Structure set to F");
    else
        reply(s, "504 Only file structure is supported");
    return 0;
}

static int open_pasv(ftp_sess *s)
{
    close_pasv(s);
    s->have_port = 0;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    big_buffers(fd);
    struct sockaddr_in a = s->local;
    a.sin_port = 0;
    socklen_t al = sizeof(a);
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(fd, 1) != 0 ||
        getsockname(fd, (struct sockaddr *)&a, &al) != 0) {
        close(fd);
        return -1;
    }
    s->pasv_fd = fd;
    tb_client_set_aux(s->c, fd);
    return ntohs(a.sin_port);
}

static int h_pasv(ftp_sess *s, char *arg)
{
    int port = open_pasv(s);
    if (port < 0) {
        reply(s, "425 Cannot open passive connection");
        return 0;
    }
    uint32_t ip = ntohl(s->local.sin_addr.s_addr);
    reply(s, "227 Entering Passive Mode (%u,%u,%u,%u,%d,%d)", (ip >> 24) & 255, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255,
          port >> 8, port & 255);
    return 0;
}

static int h_epsv(ftp_sess *s, char *arg)
{
    if (strncasecmp(arg, "ALL", 3) == 0) {
        reply(s, "200 EPSV ALL ok");
        return 0;
    }
    if (arg[0] && strcmp(arg, "1") != 0) {
        reply(s, "522 Network protocol not supported, use (1)");
        return 0;
    }
    int port = open_pasv(s);
    if (port < 0) {
        reply(s, "425 Cannot open passive connection");
        return 0;
    }
    reply(s, "229 Entering Extended Passive Mode (|||%d|)", port);
    return 0;
}

static int set_port(ftp_sess *s, uint32_t ip_host, int port)
{
    if (port <= 0 || port > 65535 || htonl(ip_host) != s->peer.sin_addr.s_addr) {
        reply(s, "504 Address must be the client's own");
        return 0;
    }
    close_pasv(s);
    memset(&s->port_addr, 0, sizeof(s->port_addr));
    s->port_addr.sin_family = AF_INET;
    s->port_addr.sin_addr.s_addr = htonl(ip_host);
    s->port_addr.sin_port = htons((uint16_t)port);
    s->have_port = 1;
    reply(s, "200 PORT command successful");
    return 0;
}

static int h_port(ftp_sess *s, char *arg)
{
    unsigned v[6];
    if (sscanf(arg, "%u,%u,%u,%u,%u,%u", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) {
        reply(s, "501 Syntax error in PORT");
        return 0;
    }
    for (int i = 0; i < 6; i++)
        if (v[i] > 255) {
            reply(s, "501 Syntax error in PORT");
            return 0;
        }
    return set_port(s, (v[0] << 24) | (v[1] << 16) | (v[2] << 8) | v[3], (int)(v[4] * 256 + v[5]));
}

static int h_eprt(ftp_sess *s, char *arg)
{
    char d = arg[0];
    char f[3][64];
    if (d < 0x21 || d > 0x7e || (d >= '0' && d <= '9')) {
        reply(s, "501 Syntax error in EPRT");
        return 0;
    }
    const char *p = arg + 1;
    for (int i = 0; i < 3; i++) {
        const char *e = strchr(p, d);
        if (!e || (size_t)(e - p) >= sizeof(f[i])) {
            reply(s, "501 Syntax error in EPRT");
            return 0;
        }
        memcpy(f[i], p, (size_t)(e - p));
        f[i][e - p] = 0;
        p = e + 1;
    }
    char *end = NULL;
    long port = strtol(f[2], &end, 10);
    if (*p || !f[2][0] || !end || *end) {
        reply(s, "501 Syntax error in EPRT");
        return 0;
    }
    if (strcmp(f[0], "1") != 0) {
        reply(s, "522 Network protocol not supported, use (1)");
        return 0;
    }
    struct in_addr ia;
    if (inet_pton(AF_INET, f[1], &ia) != 1) {
        reply(s, "501 Bad address in EPRT");
        return 0;
    }
    return set_port(s, ntohl(ia.s_addr), port < 0 || port > 65535 ? 0 : (int)port);
}

static int h_rest(ftp_sess *s, char *arg)
{
    char *end = NULL;
    long long v = strtoll(arg, &end, 10);
    if (!arg[0] || (end && *end) || v < 0) {
        reply(s, "501 Invalid restart offset");
        return 0;
    }
    s->rest = v;
    reply(s, "350 Restarting at %lld, send STORE or RETRIEVE", v);
    return 0;
}

static int h_size(ftp_sess *s, char *arg)
{
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    if (resolve_or_reply(s, arg, norm, real) != 0)
        return 0;
    struct stat st;
    if (stat(real, &st) != 0 || !S_ISREG(st.st_mode))
        reply(s, "550 Not a regular file");
    else
        reply(s, "213 %lld", (long long)st.st_size);
    return 0;
}

static int h_mdtm(ftp_sess *s, char *arg)
{
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    if (resolve_or_reply(s, arg, norm, real) != 0)
        return 0;
    struct stat st;
    if (stat(real, &st) != 0) {
        reply(s, "550 No such file");
        return 0;
    }
    char mt[32];
    fmt_time(mt, sizeof(mt), st.st_mtime);
    reply(s, "213 %s", mt);
    return 0;
}

static int transfer_end(ftp_sess *s, int fd, int rc)
{
    data_close(s, fd);
    if (s->aborted) {
        s->aborted = 0;
        reply(s, "426 Transfer aborted");
        reply(s, "226 ABOR command successful");
    } else if (rc != 0) {
        reply(s, "426 Connection closed, transfer aborted");
    } else {
        reply(s, "226 Transfer complete");
    }
    return 0;
}

static int h_retr(ftp_sess *s, char *arg)
{
    int64_t rest = s->rest;
    s->rest = 0;
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    if (resolve_or_reply(s, arg, norm, real) != 0)
        return 0;
    int in = fs_open_regular(real, O_RDONLY, 0);
    struct stat st;
    if (in < 0 || fstat(in, &st) != 0) {
        if (in >= 0)
            close(in);
        reply(s, "550 Cannot open file");
        return 0;
    }
    if (rest > 0 && lseek(in, (off_t)rest, SEEK_SET) < 0) {
        close(in);
        reply(s, "554 Invalid restart offset");
        return 0;
    }
    if (need_data(s) != 0 || alloc_buf(s) != 0) {
        close(in);
        return 0;
    }
    int fd = open_data_or_reply(s, norm);
    if (fd < 0) {
        close(in);
        return 0;
    }
    int rc = 0;
    for (;;) {
        ssize_t r = read(in, s->buf, FTP_BUF);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0) {
            rc = r < 0 ? -1 : 0;
            break;
        }
        if (tb_send_all(fd, s->buf, (size_t)r) != 0 || tb_server_stopping(s->c)) {
            rc = -1;
            break;
        }
        if (check_abort(s))
            break;
    }
    close(in);
    return transfer_end(s, fd, rc);
}

static int write_full(int fd, const char *p, size_t n)
{
    while (n > 0) {
        ssize_t w = write(fd, p, n);
        if (w < 0 && errno == EINTR)
            continue;
        if (w <= 0)
            return -1;
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

static void parent_of(const char *path, char *out, size_t cap)
{
    str_copy(out, cap, path);
    char *sl = strrchr(out, '/');
    if (sl && sl != out)
        *sl = 0;
    else if (sl)
        sl[1] = 0;
}

#define FTP_SPACE_EVERY (64ull << 20)

static int store(ftp_sess *s, char *arg, int append)
{
    int64_t rest = s->rest;
    s->rest = 0;
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX], dir[PS5T_PATH_MAX], tmp[PS5T_PATH_MAX];
    if (resolve_or_reply(s, arg, norm, real) != 0)
        return 0;
    struct stat st;
    if (!fsp_may_write(norm)) {
        reply(s, "550 Permission denied");
        return 0;
    }
    if (lstat(real, &st) == 0 && !S_ISREG(st.st_mode)) {
        reply(s, "550 Not a regular file");
        return 0;
    }
    parent_of(real, dir, sizeof(dir));
    uint64_t margin = fsp_space_margin(norm);
    if (!fs_space_ok(dir, 0, margin)) {
        reply(s, "552 Not enough free space");
        return 0;
    }
    int staged = !append && rest <= 0;
    int out;
    if (staged) {
        if (fs_tmp_name(real, tmp, sizeof(tmp)) != 0) {
            reply(s, "550 Cannot create file");
            return 0;
        }
        out = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0666);
    } else {
        out = fs_open_regular(real, O_WRONLY | O_CREAT | (append ? O_APPEND : 0), 0666);
    }
    if (out < 0 || fstat(out, &st) != 0) {
        if (out >= 0)
            close(out);
        if (staged && out >= 0)
            unlink(tmp);
        reply(s, "550 Cannot create file");
        return 0;
    }
    if (!staged && !append && (rest > st.st_size || lseek(out, (off_t)rest, SEEK_SET) < 0 || ftruncate(out, (off_t)rest) != 0)) {
        close(out);
        reply(s, "554 Invalid restart offset");
        return 0;
    }
    if (need_data(s) != 0 || alloc_buf(s) != 0) {
        close(out);
        if (staged)
            unlink(tmp);
        return 0;
    }
    int fd = open_data_or_reply(s, norm);
    if (fd < 0) {
        close(out);
        if (staged)
            unlink(tmp);
        return 0;
    }
    int rc = 0;
    uint64_t since = 0;
    for (;;) {
        ssize_t r = recv(fd, s->buf, FTP_BUF, 0);
        if (r < 0 && errno == EINTR)
            continue;
        if (r < 0) {
            rc = -1;
            break;
        }
        if (r == 0)
            break;
        since += (uint64_t)r;
        if (since >= FTP_SPACE_EVERY) {
            since = 0;
            if (!fs_space_ok(dir, 0, margin)) {
                rc = -1;
                break;
            }
        }
        if (write_full(out, s->buf, (size_t)r) != 0 || tb_server_stopping(s->c)) {
            rc = -1;
            break;
        }
        if (check_abort(s)) {
            if (staged)
                rc = -1;
            break;
        }
    }
    if (rc == 0 && fsync(out) != 0)
        rc = -1;
    if (close(out) != 0)
        rc = -1;
    if (staged) {
        if (rc == 0 && rename(tmp, real) != 0)
            rc = -1;
        if (rc != 0)
            unlink(tmp);
    }
    if (rc == 0)
        fs_sync_parent(real);
    return transfer_end(s, fd, rc);
}

static int h_stor(ftp_sess *s, char *arg)
{
    return store(s, arg, 0);
}

static int h_appe(ftp_sess *s, char *arg)
{
    return store(s, arg, 1);
}

static int h_dele(ftp_sess *s, char *arg)
{
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    if (resolve_or_reply(s, arg, norm, real) != 0)
        return 0;
    struct stat st;
    if (lstat(real, &st) != 0)
        reply(s, "550 No such file");
    else if (S_ISDIR(st.st_mode))
        reply(s, "550 Is a directory");
    else if (!fsp_may_remove(norm))
        reply(s, "550 Permission denied");
    else if (unlink(real) != 0)
        reply(s, "550 Delete failed");
    else
        reply(s, "250 File deleted");
    return 0;
}

static int h_mkd(ftp_sess *s, char *arg)
{
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    if (resolve_or_reply(s, arg, norm, real) != 0)
        return 0;
    if (!fsp_may_write(norm) || mkdir(real, 0777) != 0) {
        reply(s, "550 Cannot create directory");
        return 0;
    }
    char q[PS5T_PATH_MAX * 2];
    quote_path(q, sizeof(q), norm);
    reply(s, "257 \"%s\" created", q);
    return 0;
}

static int h_rmd(ftp_sess *s, char *arg)
{
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    if (resolve_or_reply(s, arg, norm, real) != 0)
        return 0;
    if (!fsp_may_remove(norm))
        reply(s, "550 Permission denied");
    else if (rmdir(real) != 0)
        reply(s, errno == ENOTEMPTY || errno == EEXIST ? "550 Directory not empty" : "550 Remove directory failed");
    else
        reply(s, "250 Directory removed");
    return 0;
}

static int h_rnfr(ftp_sess *s, char *arg)
{
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    s->have_rnfr = 0;
    if (resolve_or_reply(s, arg, norm, real) != 0)
        return 0;
    struct stat st;
    if (!fsp_may_remove(norm)) {
        reply(s, "550 Permission denied");
        return 0;
    }
    if (lstat(real, &st) != 0) {
        reply(s, "550 No such file or directory");
        return 0;
    }
    str_copy(s->rnfr, sizeof(s->rnfr), real);
    s->have_rnfr = 1;
    reply(s, "350 Ready for RNTO");
    return 0;
}

static int h_rnto(ftp_sess *s, char *arg)
{
    if (!s->have_rnfr) {
        reply(s, "503 RNFR required first");
        return 0;
    }
    s->have_rnfr = 0;
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    if (resolve_or_reply(s, arg, norm, real) != 0)
        return 0;
    if (!fsp_may_remove(norm))
        reply(s, "550 Permission denied");
    else if (fs_rename(s->rnfr, real) != 0)
        reply(s, errno == EXDEV ? "550 Cannot rename across drives" : "550 Rename failed");
    else
        reply(s, "250 Rename successful");
    return 0;
}

static int h_abor(ftp_sess *s, char *arg)
{
    close_pasv(s);
    s->have_port = 0;
    reply(s, "225 No transfer to abort");
    return 0;
}

static int h_allo(ftp_sess *s, char *arg)
{
    reply(s, "202 No storage allocation necessary");
    return 0;
}

static int h_stat(ftp_sess *s, char *arg)
{
    if (!arg[0]) {
        reply(s, "211-PS5-Tools FTP server status");
        reply(s, " Logged in as %s", s->user);
        reply(s, "211 End of status");
        return 0;
    }
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    if (resolve_or_reply(s, skip_list_opts(arg), norm, real) != 0)
        return 0;
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "213-Status follows:\r\n");
    if (build_list(s, norm, real, LIST_LONG, &b) != 0) {
        sb_free(&b);
        reply(s, "550 No such file or directory");
        return 0;
    }
    sb_puts(&b, "213 End of status\r\n");
    if (!b.oom)
        tb_send_all(s->fd, b.p, b.len);
    sb_free(&b);
    return 0;
}

static int h_help(ftp_sess *s, char *arg)
{
    static const char help[] = "214-The following commands are recognized:\r\n"
                               " USER PASS SYST FEAT OPTS PWD XPWD CWD XCWD CDUP TYPE MODE STRU NOOP PASV EPSV PORT EPRT\r\n"
                               " LIST NLST MLSD MLST SIZE MDTM RETR STOR APPE REST DELE MKD XMKD RMD XRMD RNFR RNTO\r\n"
                               " ABOR QUIT ALLO STAT HELP SITE\r\n214 Help OK\r\n";
    tb_send_all(s->fd, help, sizeof(help) - 1);
    return 0;
}

static int h_site(ftp_sess *s, char *arg)
{
    if (strncasecmp(arg, "HELP", 4) == 0) {
        reply(s, "214 SITE commands: CHMOD HELP");
        return 0;
    }
    if (strncasecmp(arg, "CHMOD ", 6) != 0) {
        reply(s, "504 SITE command not supported");
        return 0;
    }
    char *p = arg + 6;
    while (*p == ' ')
        p++;
    char *end = NULL;
    long mode = strtol(p, &end, 8);
    if (end == p || !end || *end != ' ' || mode < 0 || mode > 07777) {
        reply(s, "501 Usage: SITE CHMOD <mode> <path>");
        return 0;
    }
    while (*end == ' ')
        end++;
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    if (resolve_or_reply(s, end, norm, real) != 0)
        return 0;
    struct stat cst;
    if (lstat(real, &cst) != 0 || S_ISLNK(cst.st_mode) || !fsp_may_modify(norm, S_ISDIR(cst.st_mode), (unsigned)mode) ||
        chmod(real, (mode_t)(mode & 0777)) != 0)
        reply(s, "550 CHMOD failed");
    else
        reply(s, "200 CHMOD command successful");
    return 0;
}

typedef struct {
    const char *name;
    ftp_fn fn;
    int pre_login;
} ftp_cmd;

static const ftp_cmd g_cmds[] = {
    {"USER", h_user, 1}, {"PASS", h_pass, 1}, {"QUIT", h_quit, 1}, {"FEAT", h_feat, 1}, {"NOOP", h_noop, 1},
    {"AUTH", h_auth, 1}, {"PBSZ", h_auth, 1}, {"PROT", h_auth, 1}, {"SYST", h_syst, 0}, {"OPTS", h_opts, 0},
    {"PWD", h_pwd, 0},   {"XPWD", h_pwd, 0},  {"CWD", h_cwd, 0},   {"XCWD", h_cwd, 0},  {"CDUP", h_cdup, 0},
    {"XCUP", h_cdup, 0}, {"TYPE", h_type, 0}, {"MODE", h_mode, 0}, {"STRU", h_stru, 0}, {"PASV", h_pasv, 0},
    {"EPSV", h_epsv, 0}, {"PORT", h_port, 0}, {"EPRT", h_eprt, 0}, {"LIST", h_list, 0}, {"NLST", h_nlst, 0},
    {"MLSD", h_mlsd, 0}, {"MLST", h_mlst, 0}, {"SIZE", h_size, 0}, {"MDTM", h_mdtm, 0}, {"RETR", h_retr, 0},
    {"STOR", h_stor, 0}, {"APPE", h_appe, 0}, {"REST", h_rest, 0}, {"DELE", h_dele, 0}, {"MKD", h_mkd, 0},
    {"XMKD", h_mkd, 0},  {"RMD", h_rmd, 0},   {"XRMD", h_rmd, 0},  {"RNFR", h_rnfr, 0}, {"RNTO", h_rnto, 0},
    {"ABOR", h_abor, 0}, {"ALLO", h_allo, 0}, {"STAT", h_stat, 0}, {"HELP", h_help, 0}, {"SITE", h_site, 0},
};

static int dispatch(ftp_sess *s, char *line)
{
    while (*line == ' ')
        line++;
    char *arg = line;
    while (*arg && *arg != ' ')
        arg++;
    if (*arg)
        *arg++ = 0;
    if (!line[0] || line[0] == '\x01') {
        reply(s, "500 Syntax error");
        return 0;
    }
    for (char *p = line; *p; p++)
        if (*p >= 'a' && *p <= 'z')
            *p = (char)(*p - 32);
    if (strcmp(line, "RNTO") != 0)
        s->have_rnfr = strcmp(line, "RNFR") == 0 ? s->have_rnfr : 0;
    for (size_t i = 0; i < sizeof(g_cmds) / sizeof(g_cmds[0]); i++) {
        if (strcmp(g_cmds[i].name, line) != 0)
            continue;
        if (!g_cmds[i].pre_login && !s->logged) {
            reply(s, "530 Please login with USER and PASS");
            return 0;
        }
        int rc = g_cmds[i].fn(s, arg);
        if (g_cmds[i].fn == h_stor || g_cmds[i].fn == h_appe || g_cmds[i].fn == h_dele || g_cmds[i].fn == h_mkd ||
            g_cmds[i].fn == h_rmd || g_cmds[i].fn == h_rnto)
            changes_bump(CH_FS);
        return rc;
    }
    reply(s, "502 Command not implemented");
    return 0;
}

static void ftp_session(tb_client *c)
{
    ftp_sess *s = calloc(1, sizeof(*s));
    if (!s)
        return;
    s->c = c;
    s->fd = c->fd;
    s->pasv_fd = -1;
    str_copy(s->cwd, sizeof(s->cwd), "/");
    socklen_t al = sizeof(s->local);
    getsockname(s->fd, (struct sockaddr *)&s->local, &al);
    al = sizeof(s->peer);
    getpeername(s->fd, (struct sockaddr *)&s->peer, &al);
    auth_peer_name(s->fd, s->peer_name, sizeof(s->peer_name));
    s->login_until = now_mono() + FTP_LOGIN_SEC;
    tb_sock_timeout(s->fd, FTP_DATA_TIMEOUT);
    int one = 1;
    setsockopt(s->fd, SOL_SOCKET, SO_OOBINLINE, &one, sizeof(one));
    if (reply(s, "220 PS5-Tools FTP server ready") == 0) {
        char line[FTP_LINE];
        while (read_line(s, line, sizeof(line)) == 0)
            if (dispatch(s, line) != 0)
                break;
    }
    close_pasv(s);
    free(s->buf);
    free(s);
}
