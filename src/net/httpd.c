#include "httpd.h"
#include "../core/auth.h"
#include "../core/log.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define MAX_CONN 32
#define MAX_HEADER 8192
#define MAX_BODY (1 << 20)
#define SAVE_BLOCK (256 * 1024)
#define DRAIN_MS 3000
#define DRAIN_BLOCK 65536
#define HEADER_DEADLINE_MS 20000
#define BODY_DEADLINE_MS 60000
#define ERR_NAP_MS 50
#define REBIND_AFTER_MS 5000
#define REBIND_MIN_MS 250
#define REBIND_MAX_MS 5000

typedef struct {
    const http_route *routes;
    int nroutes;
    const http_asset *assets;
    int nassets;
    const http_route *streams;
    int nstreams;
    http_guard guard;
    http_handler any;
    int log_failures;
} http_site;

typedef struct {
    http_site site;
    int fd;
    int port;
    int loopback;
    int started;
    atomic_int active;
    pthread_mutex_t lock;
    pthread_t thread;
} http_listener;

typedef struct {
    int fd;
    const http_site *site;
    atomic_int *active;
} http_conn;

static http_listener g_main = {.fd = -1, .lock = PTHREAD_MUTEX_INITIALIZER};
static http_listener g_side = {.fd = -1, .lock = PTHREAD_MUTEX_INITIALIZER};
static http_listener g_proxy = {.fd = -1, .lock = PTHREAD_MUTEX_INITIALIZER};
static atomic_int g_running;
static atomic_int g_active;

void httpd_set_streams(const http_route *routes, int n)
{
    g_main.site.streams = routes;
    g_main.site.nstreams = n;
}

void httpd_set_guard(http_guard g)
{
    g_main.site.guard = g;
}

static const char *reason(int s)
{
    switch (s) {
    case 200: return "OK";
    case 202: return "Accepted";
    case 302: return "Found";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 206: return "Partial Content";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 409: return "Conflict";
    case 411: return "Length Required";
    case 413: return "Payload Too Large";
    case 415: return "Unsupported Media Type";
    case 416: return "Range Not Satisfiable";
    case 507: return "Insufficient Storage";
    case 500: return "Internal Server Error";
    case 502: return "Bad Gateway";
    case 503: return "Service Unavailable";
    default: return "Status";
    }
}

static int send_all(int fd, const void *p, size_t n)
{
    const char *s = p;
    while (n > 0) {
        ssize_t w = send(fd, s, n, 0);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        s += w;
        n -= (size_t)w;
    }
    return 0;
}

int http_send_head(http_ctx *c, int status, const char *mime, long long len, const char *extra)
{
    char hdr[1024];
    char clen[48] = "";
    if (len >= 0)
        snprintf(clen, sizeof(clen), "Content-Length: %lld\r\n", len);
    int n = snprintf(hdr, sizeof(hdr),
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\n%sConnection: close\r\n"
                     "X-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n%s\r\n",
                     status, reason(status), mime, clen, extra ? extra : "");
    if (n < 0 || (size_t)n >= sizeof(hdr))
        return -1;
    c->status = status;
    int r = send_all(c->fd, hdr, (size_t)n);
    if (r != 0)
        c->send_failed = 1;
    return r;
}

int http_write(http_ctx *c, const void *data, size_t len)
{
    int r = send_all(c->fd, data, len);
    if (r != 0)
        c->send_failed = 1;
    return r;
}

long http_read_body(http_ctx *c, void *buf, size_t cap)
{
    if (c->consumed >= c->content_length)
        return 0;
    size_t left = c->content_length - c->consumed;
    if (cap > left)
        cap = left;
    if (c->pre_len) {
        size_t n = c->pre_len < cap ? c->pre_len : cap;
        memcpy(buf, c->pre, n);
        c->pre += n;
        c->pre_len -= n;
        c->consumed += n;
        return (long)n;
    }
    for (;;) {
        ssize_t r = recv(c->fd, buf, cap, 0);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            return -1;
        c->consumed += (size_t)r;
        return (long)r;
    }
}

static int write_block(int fd, const char *buf, size_t n)
{
    while (n > 0) {
        ssize_t w = write(fd, buf, n);
        if (w < 0 && errno == EINTR)
            continue;
        if (w < 0)
            return errno;
        buf += w;
        n -= (size_t)w;
    }
    return 0;
}

int http_save_body(http_ctx *c, const char *path, mode_t mode)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, mode);
    if (fd < 0)
        return errno;
    char *buf = malloc(SAVE_BLOCK);
    int e = buf ? 0 : ENOMEM;
    while (e == 0 && c->consumed < c->content_length) {
        long r = http_read_body(c, buf, SAVE_BLOCK);
        e = r <= 0 ? HTTP_BODY_CUT : write_block(fd, buf, (size_t)r);
    }
    free(buf);
    if (e == 0 && fsync(fd) != 0)
        e = errno;
    if (close(fd) != 0 && e == 0)
        e = errno;
    if (e != 0)
        unlink(path);
    return e;
}

void http_send(http_ctx *c, int status, const char *mime, const void *data, size_t len, const char *extra)
{
    char hdr[1024];
    int n = snprintf(hdr, sizeof(hdr),
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n"
                     "X-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n%s\r\n",
                     status, reason(status), mime, len, extra ? extra : "");
    if (n < 0 || (size_t)n >= sizeof(hdr))
        return;
    c->status = status;
    if (send_all(c->fd, hdr, (size_t)n) != 0 || (len && send_all(c->fd, data, len) != 0))
        c->send_failed = 1;
}

void http_json(http_ctx *c, int status, const sbuf *body)
{
    if (body->oom) {
        http_error(c, 500, "error.out_of_memory");
        return;
    }
    http_send(c, status, "application/json; charset=utf-8", body->p ? body->p : "{}", body->p ? body->len : 2,
              "Cache-Control: no-store\r\n");
}

void http_error(http_ctx *c, int status, const char *key)
{
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "{\"ok\":false,\"error\":");
    sb_json_str(&b, key);
    sb_putc(&b, '}');
    http_json(c, status, &b);
    sb_free(&b);
}

int http_query(const http_ctx *c, const char *key, char *out, size_t cap)
{
    return form_get(c->query, key, out, cap);
}

static void serve_asset(http_ctx *c, const http_site *site)
{
    const char *p = c->path;
    if (strcmp(p, "/") == 0)
        p = "/index.html";
    for (int i = 0; i < site->nassets; i++) {
        if (strcmp(site->assets[i].path, p) == 0) {
            http_send(c, 200, site->assets[i].mime, site->assets[i].data, site->assets[i].len, "Cache-Control: no-cache\r\n");
            return;
        }
    }
    http_error(c, 404, "error.not_found");
}

static void dispatch(http_ctx *c, const http_site *site)
{
    if (strcmp(c->method, "GET") != 0 && !c->has_csrf_header) {
        http_error(c, 403, "error.forbidden");
        return;
    }
    if (site->guard && strncmp(c->path, "/api/", 5) == 0 && site->guard(c) != 0)
        return;
    for (int i = 0; i < site->nroutes; i++) {
        if (strcmp(site->routes[i].method, c->method) == 0 && strcmp(site->routes[i].path, c->path) == 0) {
            site->routes[i].fn(c);
            return;
        }
    }
    if (strcmp(c->method, "GET") == 0 && strncmp(c->path, "/api/", 5) != 0) {
        serve_asset(c, site);
        return;
    }
    http_error(c, 404, "error.not_found");
}

static int64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static ssize_t recv_until(int fd, void *buf, size_t cap, int64_t deadline)
{
    for (;;) {
        int64_t left = deadline - mono_ms();
        if (left <= 0)
            return -1;
        struct pollfd p;
        p.fd = fd;
        p.events = POLLIN;
        p.revents = 0;
        int r = poll(&p, 1, left > 1000 ? 1000 : (int)left);
        if (r < 0 && errno == EINTR)
            continue;
        if (r < 0)
            return -1;
        if (r == 0)
            continue;
        ssize_t n = recv(fd, buf, cap, 0);
        if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
            continue;
        return n;
    }
}

static void drain(int fd)
{
    char *buf = malloc(DRAIN_BLOCK);
    int64_t deadline = mono_ms() + DRAIN_MS;
    while (buf && atomic_load(&g_running) && recv_until(fd, buf, DRAIN_BLOCK, deadline) > 0)
        ;
    free(buf);
}

static int port_ok(const char *p)
{
    if (!*p)
        return 1;
    if (*p++ != ':' || !*p || strlen(p) > 5)
        return 0;
    for (; *p; p++)
        if (*p < '0' || *p > '9')
            return 0;
    return 1;
}

static int host_allowed(const char *h)
{
    if (!h[0])
        return 1;
    char name[256];
    if (h[0] == '[') {
        const char *e = strchr(h, ']');
        if (!e || (size_t)(e - h - 1) >= sizeof(name) || !port_ok(e + 1))
            return 0;
        memcpy(name, h + 1, (size_t)(e - h - 1));
        name[e - h - 1] = 0;
        struct in6_addr a6;
        return inet_pton(AF_INET6, name, &a6) == 1;
    }
    const char *colon = strchr(h, ':');
    size_t n = colon ? (size_t)(colon - h) : strlen(h);
    if (n == 0 || n >= sizeof(name) || (colon && !port_ok(colon)))
        return 0;
    memcpy(name, h, n);
    name[n] = 0;
    struct in_addr a4;
    if (inet_pton(AF_INET, name, &a4) == 1)
        return 1;
    for (const char *c = name; *c; c++)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '-' || *c == '.' ||
              *c == '_'))
            return 0;
    if (strcasecmp(name, "localhost") == 0 || !strchr(name, '.'))
        return 1;
    return n > 6 && name[0] != '.' && strcasecmp(name + n - 6, ".local") == 0;
}

static void parse_cookie(http_ctx *c, const char *v)
{
    const char *p = v;
    while (p && *p) {
        while (*p == ' ' || *p == '\t' || *p == ';')
            p++;
        if (strncmp(p, "ps5t_session=", 13) == 0) {
            p += 13;
            size_t n = strcspn(p, "; \t");
            if (n < sizeof(c->session)) {
                memcpy(c->session, p, n);
                c->session[n] = 0;
            }
            return;
        }
        p = strchr(p, ';');
    }
}

static const char *header_end(const char *buf, size_t have)
{
    for (size_t i = 0; i + 3 < have; i++)
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n')
            return buf + i;
    return NULL;
}

static int parse_request(http_ctx *c, char *buf, size_t have, size_t *body_off, size_t *clen)
{
    char *end = (char *)header_end(buf, have);
    if (memchr(buf, 0, end ? (size_t)(end - buf) : have))
        return -1;
    if (!end)
        return 1;
    *end = 0;
    *body_off = (size_t)(end - buf) + 4;
    char *line_end = strstr(buf, "\r\n");
    if (line_end)
        *line_end = 0;
    char method[sizeof(c->method) + 1], target[4353];
    if (sscanf(buf, "%8s %4352s", method, target) != 2 || strlen(method) >= sizeof(c->method) ||
        strlen(target) >= sizeof(target) - 1)
        return -1;
    str_copy(c->method, sizeof(c->method), method);
    char *q = strchr(target, '?');
    if (q) {
        *q = 0;
        if (strlen(q + 1) >= sizeof(c->query))
            return -1;
        str_copy(c->query, sizeof(c->query), q + 1);
    }
    size_t tl = strlen(target);
    if (tl >= sizeof(c->path) || url_decode(c->path, sizeof(c->path), target, tl) != strlen(c->path))
        return -1;
    if (strstr(c->path, "..") || c->path[0] != '/')
        return -1;
    *clen = 0;
    char *h = line_end ? line_end + 2 : NULL;
    while (h && *h) {
        char *next = strstr(h, "\r\n");
        if (next)
            *next = 0;
        if (strncasecmp(h, "Content-Length:", 15) == 0) {
            const char *v = h + 15;
            while (*v == ' ' || *v == '\t')
                v++;
            char *e = NULL;
            if (*v < '0' || *v > '9')
                return -1;
            unsigned long long n = strtoull(v, &e, 10);
            while (e && (*e == ' ' || *e == '\t'))
                e++;
            if (!e || *e || (c->has_length && *clen != (size_t)n))
                return -1;
            *clen = (size_t)n;
            c->has_length = 1;
        } else if (strncasecmp(h, "Transfer-Encoding:", 18) == 0) {
            c->chunked = 1;
        } else if (strncasecmp(h, "User-Agent:", 11) == 0) {
            const char *v = h + 11;
            while (*v == ' ' || *v == '\t')
                v++;
            str_copy(c->user_agent, sizeof(c->user_agent), v);
        } else if (strncasecmp(h, "Host:", 5) == 0) {
            const char *v = h + 5;
            while (*v == ' ' || *v == '\t')
                v++;
            if (strlen(v) >= sizeof(c->host))
                return -1;
            str_copy(c->host, sizeof(c->host), v);
            size_t n = strlen(c->host);
            while (n > 0 && (c->host[n - 1] == ' ' || c->host[n - 1] == '\t'))
                c->host[--n] = 0;
        } else if (strncasecmp(h, "Content-Type:", 13) == 0) {
            const char *v = h + 13;
            while (*v == ' ' || *v == '\t')
                v++;
            str_copy(c->content_type, sizeof(c->content_type), v);
        } else if (strncasecmp(h, "Origin:", 7) == 0) {
            const char *v = h + 7;
            while (*v == ' ' || *v == '\t')
                v++;
            str_copy(c->origin, sizeof(c->origin), v);
        } else if (strncasecmp(h, "X-PS5T:", 7) == 0)
            c->has_csrf_header = 1;
        else if (strncasecmp(h, "Cookie:", 7) == 0) {
            parse_cookie(c, h + 7);
        } else if (strncasecmp(h, "Range:", 6) == 0) {
            const char *v = h + 6;
            while (*v == ' ')
                v++;
            str_copy(c->range, sizeof(c->range), v);
        } else if (strncasecmp(h, "Accept-Language:", 16) == 0) {
            const char *v = h + 16;
            while (*v == ' ')
                v++;
            str_copy(c->accept_language, sizeof(c->accept_language), v);
        }
        h = next ? next + 2 : NULL;
    }
    return 0;
}

#define TUNNEL_MAX 64
#define TUNNEL_BUF 16384
#define TUNNEL_IDLE_MS (15 * 60 * 1000)

static atomic_int g_tunnels;

typedef struct {
    int a;
    int b;
} tunnel_pair;

static void *tunnel_thread(void *arg)
{
    tunnel_pair t = *(tunnel_pair *)arg;
    free(arg);
    char *buf = malloc(TUNNEL_BUF);
    int open_a = 1, open_b = 1;
    int64_t last = now_mono_ms();
    while (buf && (open_a || open_b)) {
        struct pollfd p[2] = {{t.a, open_a ? POLLIN : 0, 0}, {t.b, open_b ? POLLIN : 0, 0}};
        int r = poll(p, 2, 1000);
        if (r < 0 && errno != EINTR)
            break;
        if (r <= 0) {
            if (now_mono_ms() - last > TUNNEL_IDLE_MS)
                break;
            continue;
        }
        last = now_mono_ms();
        int failed = 0;
        for (int i = 0; i < 2 && !failed; i++) {
            if (!(p[i].revents & (POLLIN | POLLHUP | POLLERR)))
                continue;
            int from = i ? t.b : t.a, to = i ? t.a : t.b;
            ssize_t n = recv(from, buf, TUNNEL_BUF, 0);
            if (n <= 0) {
                shutdown(to, SHUT_WR);
                if (i)
                    open_b = 0;
                else
                    open_a = 0;
                continue;
            }
            for (ssize_t off = 0; off < n;) {
                ssize_t w = send(to, buf + off, (size_t)(n - off), MSG_NOSIGNAL);
                if (w <= 0) {
                    failed = 1;
                    break;
                }
                off += w;
            }
        }
        if (failed)
            break;
    }
    free(buf);
    close(t.a);
    close(t.b);
    atomic_fetch_sub(&g_tunnels, 1);
    return NULL;
}

int http_tunnel(http_ctx *c, int upstream)
{
    if (atomic_fetch_add(&g_tunnels, 1) >= TUNNEL_MAX) {
        atomic_fetch_sub(&g_tunnels, 1);
        return -1;
    }
    tunnel_pair *t = malloc(sizeof(*t));
    static const char head[] = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: ps5t-tunnel\r\nConnection: Upgrade\r\n\r\n";
    if (!t || send(c->fd, head, sizeof(head) - 1, MSG_NOSIGNAL) != (ssize_t)(sizeof(head) - 1)) {
        free(t);
        atomic_fetch_sub(&g_tunnels, 1);
        return -1;
    }
    c->status = 101;
    struct timeval none = {0, 0};
    setsockopt(c->fd, SOL_SOCKET, SO_RCVTIMEO, &none, sizeof(none));
    setsockopt(c->fd, SOL_SOCKET, SO_SNDTIMEO, &none, sizeof(none));
    t->a = c->fd;
    t->b = upstream;
    pthread_t th;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&at, 64 * 1024);
    int rc = pthread_create(&th, &at, tunnel_thread, t);
    pthread_attr_destroy(&at);
    if (rc != 0) {
        free(t);
        atomic_fetch_sub(&g_tunnels, 1);
        return -2;
    }
    c->fd = -1;
    return 0;
}

static int is_write(const char *method)
{
    return strcmp(method, "GET") != 0 && strcmp(method, "HEAD") != 0;
}

static int stream_matches(const char *route, const char *path)
{
    size_t n = strlen(route);
    return route[n - 1] == '/' ? strncmp(route, path, n) == 0 : strcmp(route, path) == 0;
}

static void *conn_thread(void *arg)
{
    http_conn *hc = arg;
    int fd = hc->fd;
    const http_site *site = hc->site;
    atomic_int *active = hc->active;
    free(hc);
    struct timeval tv = {10, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    http_ctx c;
    memset(&c, 0, sizeof(c));
    c.fd = fd;
    auth_peer_name(fd, c.peer, sizeof(c.peer));
    char *buf = malloc(MAX_HEADER + 1);
    size_t have = 0, body_off = 0, clen = 0;
    int pr = 1;
    int64_t deadline = mono_ms() + HEADER_DEADLINE_MS;
    while (buf && have < MAX_HEADER) {
        ssize_t r = recv_until(fd, buf + have, MAX_HEADER - have, deadline);
        if (r <= 0)
            break;
        have += (size_t)r;
        buf[have] = 0;
        pr = parse_request(&c, buf, have, &body_off, &clen);
        if (pr != 1)
            break;
    }
    const http_route *stream = NULL;
    const http_route any = {c.method, c.path, site->any};
    if (pr == 0 && site->any)
        stream = &any;
    for (int i = 0; pr == 0 && i < site->nstreams; i++)
        if (strcmp(site->streams[i].method, c.method) == 0 && stream_matches(site->streams[i].path, c.path))
            stream = &site->streams[i];
    if (pr == 0 && (site->any || strncmp(c.path, "/api/", 5) == 0) && !host_allowed(c.host)) {
        http_error(&c, 403, "error.forbidden");
    } else if (pr == 0 && c.chunked) {
        http_error(&c, 411, "error.length_required");
    } else if (stream && is_write(c.method) && !c.has_length) {
        http_error(&c, 411, "error.length_required");
    } else if (stream) {
        c.content_length = clen;
        c.pre = buf + body_off;
        c.pre_len = have > body_off ? have - body_off : 0;
        if (c.pre_len > clen)
            c.pre_len = clen;
        if (!site->any && is_write(c.method) && !c.has_csrf_header)
            http_error(&c, 403, "error.forbidden");
        else if (!site->guard || site->guard(&c) == 0)
            stream->fn(&c);
    } else if (pr == 0 && clen > MAX_BODY) {
        http_error(&c, 413, "error.too_large");
    } else if (pr == 0) {
        char *body = malloc(clen + 1);
        if (body) {
            size_t got = have - body_off;
            if (got > clen)
                got = clen;
            memcpy(body, buf + body_off, got);
            int64_t body_deadline = mono_ms() + BODY_DEADLINE_MS;
            while (got < clen) {
                ssize_t r = recv_until(fd, body + got, clen - got, body_deadline);
                if (r <= 0)
                    break;
                got += (size_t)r;
            }
            body[got] = 0;
            c.body = body;
            c.body_len = got;
            if (got == clen)
                dispatch(&c, site);
            free(body);
        }
    } else if (pr < 0) {
        http_error(&c, 400, "error.bad_request");
    }
    free(buf);
    if (site->log_failures && ((c.status != 200 && c.status != 101) || c.send_failed))
        log_msg("httpd: port %d %s %s -> %d%s", site->log_failures, c.method[0] ? c.method : "-", c.path[0] ? c.path : "-", c.status,
                c.send_failed ? " (send failed)" : "");
    if (c.fd >= 0) {
        shutdown(fd, SHUT_WR);
        if (c.status >= 400 && clen && (stream || clen > MAX_BODY))
            drain(fd);
        close(fd);
    }
    atomic_fetch_sub(active, 1);
    atomic_fetch_sub(&g_active, 1);
    return NULL;
}

static int http_listen(int port, int loopback)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(loopback ? INADDR_LOOPBACK : INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(fd, 64) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void http_nap(int ms)
{
    while (ms > 0 && atomic_load(&g_running)) {
        int step = ms < ERR_NAP_MS ? ms : ERR_NAP_MS;
        sleep_ms((unsigned)step);
        ms -= step;
    }
}

static int http_rebind(http_listener *l)
{
    pthread_mutex_lock(&l->lock);
    if (!atomic_load(&g_running)) {
        pthread_mutex_unlock(&l->lock);
        return -1;
    }
    if (l->fd >= 0)
        close(l->fd);
    l->fd = http_listen(l->port, l->loopback);
    int fd = l->fd;
    pthread_mutex_unlock(&l->lock);
    return fd;
}

static void *accept_thread(void *arg)
{
    http_listener *l = arg;
    int lfd = l->fd;
    int64_t err_since = -1;
    int backoff = REBIND_MIN_MS;
    while (atomic_load(&g_running)) {
        if (lfd < 0) {
            lfd = http_rebind(l);
            if (lfd < 0) {
                http_nap(backoff);
                backoff = backoff * 2 > REBIND_MAX_MS ? REBIND_MAX_MS : backoff * 2;
                continue;
            }
            backoff = REBIND_MIN_MS;
            err_since = -1;
            log_msg("httpd: listener restored on port %d", l->port);
            continue;
        }
        struct pollfd pl = {lfd, POLLIN, 0};
        int pr = poll(&pl, 1, 500);
        if (!atomic_load(&g_running))
            break;
        int bad = 0;
        int fd = -1;
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            bad = 1;
        } else if (pr == 0) {
            err_since = -1;
            continue;
        } else if (pl.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            bad = 1;
        } else if (!(pl.revents & POLLIN)) {
            continue;
        } else {
            fd = accept(lfd, NULL, NULL);
            if (fd < 0) {
                if (errno == EINTR || errno == ECONNABORTED || errno == EAGAIN || errno == EWOULDBLOCK)
                    continue;
                bad = 1;
            }
        }
        if (bad) {
            int64_t now = now_mono_ms();
            if (err_since < 0)
                err_since = now;
            if (now - err_since >= REBIND_AFTER_MS) {
                log_msg("httpd: listener failing, rebinding port %d", l->port);
                pthread_mutex_lock(&l->lock);
                if (l->fd >= 0)
                    close(l->fd);
                l->fd = -1;
                pthread_mutex_unlock(&l->lock);
                lfd = -1;
                err_since = -1;
                continue;
            }
            http_nap(ERR_NAP_MS);
            continue;
        }
        err_since = -1;
        if (atomic_fetch_add(&l->active, 1) >= MAX_CONN) {
            atomic_fetch_sub(&l->active, 1);
            if (l == &g_side)
                log_msg("httpd: launcher port %d busy", l->port);
            static const char busy[] = "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            send_all(fd, busy, sizeof(busy) - 1);
            close(fd);
            continue;
        }
        http_conn *hc = malloc(sizeof(*hc));
        if (hc) {
            hc->fd = fd;
            hc->site = &l->site;
            hc->active = &l->active;
        }
        atomic_fetch_add(&g_active, 1);
        if (!hc || thread_spawn(NULL, 256 * 1024, conn_thread, hc) != 0) {
            free(hc);
            atomic_fetch_sub(&g_active, 1);
            atomic_fetch_sub(&l->active, 1);
            close(fd);
            sleep_ms(50);
        }
    }
    return NULL;
}

static int listener_start(http_listener *l, int port, int loopback)
{
    l->fd = http_listen(port, loopback);
    if (l->fd < 0)
        return -1;
    l->port = port;
    l->loopback = loopback;
    if (thread_spawn(&l->thread, PS5T_STACK_SMALL, accept_thread, l) != 0) {
        close(l->fd);
        l->fd = -1;
        return -1;
    }
    l->started = 1;
    return 0;
}

static void listener_stop(http_listener *l)
{
    if (!l->started)
        return;
    pthread_mutex_lock(&l->lock);
    if (l->fd >= 0)
        shutdown(l->fd, SHUT_RDWR);
    pthread_mutex_unlock(&l->lock);
    pthread_join(l->thread, NULL);
    l->started = 0;
    if (l->fd >= 0)
        close(l->fd);
    l->fd = -1;
}

int httpd_start(int port, const http_route *routes, int nroutes, const http_asset *assets, int nassets)
{
    g_main.site.routes = routes;
    g_main.site.nroutes = nroutes;
    g_main.site.assets = assets;
    g_main.site.nassets = nassets;
    atomic_store(&g_running, 1);
    if (listener_start(&g_main, port, 0) != 0) {
        atomic_store(&g_running, 0);
        return -1;
    }
    return 0;
}

int httpd_start_local(int port, const http_route *routes, int nroutes, const http_asset *assets, int nassets)
{
    if (!g_main.started || g_side.started)
        return -1;
    g_side.site.routes = routes;
    g_side.site.nroutes = nroutes;
    g_side.site.assets = assets;
    g_side.site.nassets = nassets;
    g_side.site.log_failures = port;
    return listener_start(&g_side, port, 1);
}

int httpd_start_proxy(int port, http_handler fn)
{
    if (!g_main.started || g_proxy.started)
        return -1;
    g_proxy.site.any = fn;
    return listener_start(&g_proxy, port, 0);
}

void httpd_stop(void)
{
    if (!g_main.started)
        return;
    atomic_store(&g_running, 0);
    listener_stop(&g_proxy);
    listener_stop(&g_side);
    listener_stop(&g_main);
    for (int i = 0; i < 100 && atomic_load(&g_active) > 0; i++)
        sleep_ms(50);
}
