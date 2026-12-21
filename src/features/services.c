#include "services.h"
#include "payloads.h"
#include "smp.h"
#include "../core/config.h"
#include "../core/json.h"
#include "../core/log.h"
#include "../platform/platform.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>
#include <zlib.h>

#define TRACK_MAX 96
#define BOUND_MAX 1024
#define LAUNCH_MAX 8
#define KICK_MAX 16
#define WANTED_MS 60000
#define RESCAN_MS 15000
#define CLOSED_RETRY_MS 60000
#define ATTRIBUTE_MS 30000
#define FIRST_SCAN_MS 5000
#define PROBE_CONNECT_MS 500
#define PROBE_BANNER_MS 300
#define PROBE_READ_MS 2500
#define PROBE_MAX (128 * 1024)
#define ORBIT_PORT 34177

enum { ST_NEW, ST_WEB, ST_OTHER, ST_CLOSED };

typedef struct {
    int port;
    int state;
    int bound;
    int64_t seen;
    int64_t probed;
    char owner[32];
    char owner_name[64];
    char title[64];
    char path[64];
} svc_port;

typedef struct {
    char id[32];
    char name[64];
    int64_t at;
} svc_launch;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond = PTHREAD_COND_INITIALIZER;
static pthread_t g_thread;
static int g_running;
static int g_quit;
static svc_port g_ports[TRACK_MAX];
static int g_nports;
static svc_launch g_launches[LAUNCH_MAX];
static int64_t g_kicks[KICK_MAX];
static int64_t g_wanted_until;
static int64_t g_last_scan;
static int g_scanned;

static int valid_path(const char *p)
{
    size_t n = strlen(p);
    if (n == 0 || n >= 64 || p[0] != '/' || (n > 1 && p[1] == '/'))
        return 0;
    for (const char *c = p; *c; c++)
        if ((unsigned char)*c <= 0x20 || (unsigned char)*c >= 0x7f || strchr("\"'<>\\`", *c))
            return 0;
    return 1;
}

static void store_path(char *out, size_t cap)
{
    config_path(out, cap, "services.json");
}

static void save_locked(void)
{
    sbuf b;
    sb_init(&b);
    sb_putc(&b, '[');
    int n = 0;
    for (int i = 0; i < g_nports; i++) {
        const svc_port *p = &g_ports[i];
        if (p->state != ST_WEB && !p->owner[0])
            continue;
        sb_printf(&b, "%s{\"port\":%d,\"owner\":", n++ ? "," : "", p->port);
        sb_json_str(&b, p->owner);
        sb_puts(&b, ",\"owner_name\":");
        sb_json_str(&b, p->owner_name);
        sb_puts(&b, ",\"title\":");
        sb_json_str(&b, p->title);
        sb_puts(&b, ",\"path\":");
        sb_json_str(&b, p->path);
        sb_putc(&b, '}');
    }
    sb_putc(&b, ']');
    char path[PS5T_PATH_MAX];
    store_path(path, sizeof(path));
    if (b.oom || fs_write_atomic(path, b.p, b.len, 0644) != 0)
        log_msg("services: list not saved");
    sb_free(&b);
}

static void load_locked(void)
{
    char path[PS5T_PATH_MAX];
    store_path(path, sizeof(path));
    char *text = NULL;
    size_t len = 0;
    if (fs_read_all(path, &text, &len, 65536) != 0)
        return;
    jval *arr = json_parse(text, len);
    free(text);
    for (jval *it = arr && arr->t == J_ARR ? arr->child : NULL; it && g_nports < TRACK_MAX; it = it->next) {
        const jval *pv = json_get(it, "port");
        if (!pv || pv->t != J_NUM || pv->n < 1 || pv->n > 65535)
            continue;
        svc_port *p = &g_ports[g_nports++];
        memset(p, 0, sizeof(*p));
        p->port = (int)pv->n;
        p->state = ST_NEW;
        str_copy_utf8(p->owner, sizeof(p->owner), json_str(it, "owner", ""));
        str_copy_utf8(p->owner_name, sizeof(p->owner_name), json_str(it, "owner_name", ""));
        str_copy_utf8(p->title, sizeof(p->title), json_str(it, "title", ""));
        const char *wp = json_str(it, "path", "/");
        str_copy(p->path, sizeof(p->path), valid_path(wp) ? wp : "/");
    }
    json_free(arr);
}

static int connect_local(int port, int ms)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    int fl = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int ok = 0;
    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0) {
        ok = 1;
    } else if (errno == EINPROGRESS) {
        struct pollfd p = {fd, POLLOUT, 0};
        int err = 0;
        socklen_t el = sizeof(err);
        if (poll(&p, 1, ms) == 1 && getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) == 0 && err == 0)
            ok = 1;
    }
    if (!ok) {
        close(fd);
        return -1;
    }
    fcntl(fd, F_SETFL, fl);
    return fd;
}

static void hang_up(int fd)
{
    struct linger lg = {1, 0};
    setsockopt(fd, SOL_SOCKET, SO_LINGER, &lg, sizeof(lg));
    close(fd);
}

static const char *header(const char *head, const char *name, char *out, size_t cap)
{
    size_t nl = strlen(name);
    out[0] = 0;
    for (const char *h = strstr(head, "\r\n"); h; h = strstr(h, "\r\n")) {
        h += 2;
        if (h[0] == '\r')
            break;
        if (strncasecmp(h, name, nl) == 0 && h[nl] == ':') {
            const char *v = h + nl + 1;
            while (*v == ' ' || *v == '\t')
                v++;
            size_t n = strcspn(v, "\r\n");
            if (n >= cap)
                n = cap - 1;
            memcpy(out, v, n);
            out[n] = 0;
            return out;
        }
    }
    return NULL;
}

static size_t dechunk(char *body, size_t len)
{
    size_t in = 0, out = 0;
    while (in < len) {
        char *end = NULL;
        unsigned long n = strtoul(body + in, &end, 16);
        if (!end || end == body + in)
            break;
        char *crlf = strstr(end, "\r\n");
        if (!crlf)
            break;
        in = (size_t)(crlf - body) + 2;
        if (n == 0 || n > len - in)
            break;
        memmove(body + out, body + in, n);
        out += n;
        in += n + 2;
    }
    return out;
}

static size_t gunzip(const char *src, size_t len, char *dst, size_t cap)
{
    z_stream z;
    memset(&z, 0, sizeof(z));
    if (inflateInit2(&z, 16 + MAX_WBITS) != Z_OK)
        return 0;
    z.next_in = (Bytef *)src;
    z.avail_in = (uInt)len;
    z.next_out = (Bytef *)dst;
    z.avail_out = (uInt)cap;
    int rc = inflate(&z, Z_SYNC_FLUSH);
    size_t got = cap - z.avail_out;
    inflateEnd(&z);
    return rc == Z_OK || rc == Z_STREAM_END || rc == Z_BUF_ERROR ? got : 0;
}

static void page_title(const char *html, size_t len, char *out, size_t cap)
{
    out[0] = 0;
    const char *end = html + len;
    for (const char *p = html; p + 7 < end; p++) {
        if (*p != '<' || strncasecmp(p + 1, "title", 5) != 0 || (p[6] != '>' && p[6] != ' '))
            continue;
        const char *s = memchr(p, '>', (size_t)(end - p));
        if (!s)
            return;
        s++;
        char buf[256];
        size_t n = 0;
        int space = 1;
        for (const char *c = s; c < end && *c != '<' && n + 1 < sizeof(buf); c++) {
            if (*c == '&') {
                const char *semi = memchr(c, ';', (size_t)(end - c) < 8 ? (size_t)(end - c) : 8);
                if (semi) {
                    char ent = 0;
                    if (strncmp(c, "&amp;", 5) == 0)
                        ent = '&';
                    else if (strncmp(c, "&lt;", 4) == 0)
                        ent = '<';
                    else if (strncmp(c, "&gt;", 4) == 0)
                        ent = '>';
                    else if (strncmp(c, "&quot;", 6) == 0)
                        ent = '"';
                    else if (strncmp(c, "&#39;", 5) == 0)
                        ent = '\'';
                    if (ent) {
                        buf[n++] = ent;
                        space = 0;
                        c = semi;
                        continue;
                    }
                }
            }
            if ((unsigned char)*c <= 0x20) {
                if (!space)
                    buf[n++] = ' ';
                space = 1;
                continue;
            }
            buf[n++] = *c;
            space = 0;
        }
        while (n && buf[n - 1] == ' ')
            n--;
        buf[n] = 0;
        str_copy_utf8(out, cap, buf);
        return;
    }
}

static int probe_once(int port, const char *path, char *title, size_t tcap, char *next, size_t ncap)
{
    next[0] = 0;
    int fd = connect_local(port, PROBE_CONNECT_MS);
    if (fd < 0)
        return -1;
    struct pollfd p = {fd, POLLIN, 0};
    if (poll(&p, 1, PROBE_BANNER_MS) != 0) {
        hang_up(fd);
        return 0;
    }
    char req[256];
    int rn = snprintf(req, sizeof(req),
                      "GET %s HTTP/1.0\r\nHost: 127.0.0.1:%d\r\nAccept: text/html\r\nAccept-Encoding: gzip\r\nConnection: close\r\n\r\n",
                      path, port);
    if (rn <= 0 || (size_t)rn >= sizeof(req) || send(fd, req, (size_t)rn, MSG_NOSIGNAL) != rn) {
        hang_up(fd);
        return 0;
    }
    char *buf = malloc(PROBE_MAX + 1);
    if (!buf) {
        hang_up(fd);
        return 0;
    }
    size_t have = 0;
    int64_t deadline = now_mono_ms() + PROBE_READ_MS;
    while (have < PROBE_MAX) {
        int64_t left = deadline - now_mono_ms();
        if (left <= 0 || poll(&p, 1, (int)left) != 1)
            break;
        ssize_t r = recv(fd, buf + have, PROBE_MAX - have, 0);
        if (r <= 0)
            break;
        have += (size_t)r;
    }
    hang_up(fd);
    buf[have] = 0;
    int web = 0;
    char *body = strstr(buf, "\r\n\r\n");
    if (have > 12 && strncmp(buf, "HTTP/1.", 7) == 0 && body) {
        *body = 0;
        body += 4;
        size_t blen = have - (size_t)(body - buf);
        int status = atoi(buf + 9);
        char v[256];
        if (status >= 300 && status < 400 && header(buf, "Location", v, sizeof(v)) && valid_path(v)) {
            str_copy(next, ncap, v);
            web = 1;
        } else {
            int html = header(buf, "Content-Type", v, sizeof(v)) && strcasestr(v, "text/html");
            web = html || status == 401;
            if (html) {
                if (header(buf, "Transfer-Encoding", v, sizeof(v)) && strcasestr(v, "chunked"))
                    blen = dechunk(body, blen);
                if (header(buf, "Content-Encoding", v, sizeof(v)) && strcasestr(v, "gzip")) {
                    char *plain = malloc(PROBE_MAX + 1);
                    size_t pl = plain ? gunzip(body, blen, plain, PROBE_MAX) : 0;
                    if (plain) {
                        plain[pl] = 0;
                        page_title(plain, pl, title, tcap);
                    }
                    free(plain);
                } else {
                    page_title(body, blen, title, tcap);
                }
            }
        }
    }
    free(buf);
    return web;
}

static int probe(int port, char *title, size_t tcap, char *path, size_t pcap)
{
    char next[64];
    str_copy(path, pcap, "/");
    title[0] = 0;
    int r = probe_once(port, "/", title, tcap, next, sizeof(next));
    if (r == 1 && next[0]) {
        char t2[64];
        char again[64];
        if (probe_once(port, next, t2, sizeof(t2), again, sizeof(again)) == 1) {
            str_copy(path, pcap, next);
            str_copy(title, tcap, t2);
        }
    }
    return r;
}

static int skip_port(int port, const int *known, int nknown, const ps5t_config *cfg)
{
    if (port == cfg->http_port || port == cfg->ssh_port || port == cfg->ftp_port || port == plat_launcher_port() || port == ORBIT_PORT ||
        smp_proxy_reserved(port))
        return 1;
    for (int i = 0; i < nknown; i++)
        if (known[i] == port)
            return 1;
    return 0;
}

static svc_port *find_locked(int port)
{
    for (int i = 0; i < g_nports; i++)
        if (g_ports[i].port == port)
            return &g_ports[i];
    return NULL;
}

static svc_port *track_locked(int port, int64_t now)
{
    svc_port *p = find_locked(port);
    if (p)
        return p;
    if (g_nports == TRACK_MAX) {
        int victim = -1;
        for (int i = 0; i < g_nports; i++)
            if (!g_ports[i].bound && (victim < 0 || g_ports[i].seen < g_ports[victim].seen))
                victim = i;
        if (victim < 0)
            return NULL;
        g_ports[victim] = g_ports[--g_nports];
    }
    p = &g_ports[g_nports++];
    memset(p, 0, sizeof(*p));
    p->port = port;
    p->state = ST_NEW;
    p->seen = now;
    return p;
}

static const svc_launch *sole_launch_locked(int64_t seen)
{
    const svc_launch *hit = NULL;
    for (int i = 0; i < LAUNCH_MAX; i++) {
        const svc_launch *l = &g_launches[i];
        if (!l->id[0] || seen + 1000 < l->at || seen > l->at + ATTRIBUTE_MS)
            continue;
        if (hit)
            return NULL;
        hit = l;
    }
    return hit;
}

static void scan(void)
{
    uint16_t *bound = malloc(BOUND_MAX * sizeof(*bound));
    int known[64];
    int nknown = payloads_ports(known, 64);
    ps5t_config cfg;
    config_get(&cfg);
    int n = bound ? plat_listen_ports(bound, BOUND_MAX) : -1;
    int64_t now = now_mono_ms();
    if (n < 0) {
        free(bound);
        return;
    }
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_nports; i++)
        g_ports[i].bound = -g_ports[i].bound;
    for (int i = 0; i < n; i++) {
        if (skip_port(bound[i], known, nknown, &cfg))
            continue;
        svc_port *p = track_locked(bound[i], now);
        if (!p)
            continue;
        if (p->bound == 0) {
            p->seen = now;
            p->state = ST_NEW;
        }
        p->bound = 1;
    }
    int probes[TRACK_MAX], np = 0;
    for (int i = 0; i < g_nports; i++) {
        svc_port *p = &g_ports[i];
        if (p->bound < 0)
            p->bound = 0;
        if (p->bound && (p->state == ST_NEW || (p->state == ST_CLOSED && now - p->probed >= CLOSED_RETRY_MS)))
            probes[np++] = p->port;
    }
    g_last_scan = now;
    g_scanned = 1;
    pthread_mutex_unlock(&g_lock);
    free(bound);
    int changed = 0;
    for (int i = 0; i < np && !__atomic_load_n(&g_quit, __ATOMIC_ACQUIRE); i++) {
        char title[64], path[64];
        int r = probe(probes[i], title, sizeof(title), path, sizeof(path));
        pthread_mutex_lock(&g_lock);
        svc_port *p = find_locked(probes[i]);
        if (p) {
            int was = p->state;
            p->probed = now_mono_ms();
            p->state = r == 1 ? ST_WEB : r == 0 ? ST_OTHER : ST_CLOSED;
            if (r == 1) {
                const svc_launch *l = sole_launch_locked(p->seen);
                if (l) {
                    str_copy(p->owner, sizeof(p->owner), l->id);
                    str_copy(p->owner_name, sizeof(p->owner_name), l->name);
                } else if (p->title[0] && strcmp(p->title, title) != 0) {
                    p->owner[0] = 0;
                    p->owner_name[0] = 0;
                }
                str_copy(p->title, sizeof(p->title), title);
                str_copy(p->path, sizeof(p->path), path);
                log_msg("services: web page on port %d (%s)", p->port, p->owner_name[0] ? p->owner_name : p->title);
                changed = 1;
            } else if (was == ST_WEB) {
                changed = 1;
            }
        }
        pthread_mutex_unlock(&g_lock);
    }
    if (changed) {
        pthread_mutex_lock(&g_lock);
        save_locked();
        pthread_mutex_unlock(&g_lock);
    }
}

static int due_locked(int64_t now)
{
    if (!g_scanned && now >= FIRST_SCAN_MS)
        return 1;
    for (int i = 0; i < KICK_MAX; i++)
        if (g_kicks[i] && g_kicks[i] <= now) {
            for (int k = 0; k < KICK_MAX; k++)
                if (g_kicks[k] && g_kicks[k] <= now)
                    g_kicks[k] = 0;
            return 1;
        }
    return g_wanted_until > now && now - g_last_scan >= RESCAN_MS;
}

static void *services_thread(void *arg)
{
    (void)arg;
    while (!__atomic_load_n(&g_quit, __ATOMIC_ACQUIRE)) {
        pthread_mutex_lock(&g_lock);
        int64_t now = now_mono_ms();
        int due = due_locked(now);
        if (!due) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_sec += 1;
            pthread_cond_timedwait(&g_cond, &g_lock, &ts);
        }
        pthread_mutex_unlock(&g_lock);
        if (due && !__atomic_load_n(&g_quit, __ATOMIC_ACQUIRE))
            scan();
    }
    return NULL;
}

void services_start(void)
{
    pthread_mutex_lock(&g_lock);
    load_locked();
    pthread_mutex_unlock(&g_lock);
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 256 * 1024);
    if (pthread_create(&g_thread, &at, services_thread, NULL) == 0)
        g_running = 1;
    else
        log_msg("services: thread not started");
    pthread_attr_destroy(&at);
}

void services_stop(void)
{
    if (!g_running)
        return;
    __atomic_store_n(&g_quit, 1, __ATOMIC_RELEASE);
    pthread_mutex_lock(&g_lock);
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
    pthread_join(g_thread, NULL);
    g_running = 0;
}

static void kick_locked(int64_t at)
{
    for (int i = 0; i < KICK_MAX; i++)
        if (!g_kicks[i]) {
            g_kicks[i] = at;
            return;
        }
}

void services_launched(const char *id, const char *name)
{
    if (!id || !id[0])
        return;
    int64_t now = now_mono_ms();
    pthread_mutex_lock(&g_lock);
    int slot = 0;
    for (int i = 0; i < LAUNCH_MAX; i++)
        if (g_launches[i].at < g_launches[slot].at)
            slot = i;
    str_copy(g_launches[slot].id, sizeof(g_launches[slot].id), id);
    str_copy_utf8(g_launches[slot].name, sizeof(g_launches[slot].name), name && name[0] ? name : id);
    g_launches[slot].at = now;
    kick_locked(now + 3000);
    kick_locked(now + 8000);
    kick_locked(now + 20000);
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
}

void services_wanted(void)
{
    int64_t now = now_mono_ms();
    pthread_mutex_lock(&g_lock);
    int idle = g_wanted_until <= now;
    g_wanted_until = now + WANTED_MS;
    if (idle && now - g_last_scan >= RESCAN_MS)
        pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
}

static int bound_locked(int port, int *known)
{
    svc_port *p = find_locked(port);
    *known = g_scanned;
    return p && p->bound;
}

static int port_live(int port)
{
    int fd = connect_local(port, 300);
    if (fd < 0)
        return 0;
    hang_up(fd);
    return 1;
}

int services_web(svc_web *out, int max)
{
    services_wanted();
    ps5t_config cfg;
    config_get(&cfg);
    pl_web decl[SERVICES_MAX];
    int nd = payloads_web(decl, SERVICES_MAX);
    int n = 0;
    for (int i = 0; i < nd && n < max; i++) {
        if (decl[i].port == cfg.http_port || decl[i].port == ORBIT_PORT)
            continue;
        str_copy(out[n].id, sizeof(out[n].id), decl[i].id);
        str_copy(out[n].name, sizeof(out[n].name), decl[i].name);
        out[n].port = decl[i].port;
        str_copy(out[n].path, sizeof(out[n].path), decl[i].path);
        out[n].available = -1;
        n++;
    }
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < n; i++) {
        int known = 0;
        int b = bound_locked(out[i].port, &known);
        if (known && find_locked(out[i].port))
            out[i].available = b;
    }
    for (int i = 0; i < g_nports && n < max; i++) {
        const svc_port *p = &g_ports[i];
        if (p->state != ST_WEB || !p->bound)
            continue;
        int dup = 0;
        for (int k = 0; k < n && !dup; k++)
            dup = out[k].port == p->port;
        if (dup)
            continue;
        if (p->owner[0])
            str_copy(out[n].id, sizeof(out[n].id), p->owner);
        else
            snprintf(out[n].id, sizeof(out[n].id), "port-%d", p->port);
        str_copy(out[n].name, sizeof(out[n].name), p->owner_name[0] ? p->owner_name : p->title);
        out[n].port = p->port;
        str_copy(out[n].path, sizeof(out[n].path), p->path[0] ? p->path : "/");
        out[n].available = 1;
        n++;
    }
    pthread_mutex_unlock(&g_lock);
    for (int i = 0; i < n; i++)
        if (out[i].available < 0)
            out[i].available = port_live(out[i].port);
    for (int i = 0; i < n; i++)
        for (int k = i + 1; k < n; k++)
            if (strcmp(out[i].id, out[k].id) == 0)
                snprintf(out[k].id, sizeof(out[k].id), "port-%d", out[k].port);
    return n;
}

int services_tunnel_allowed(int port)
{
    if (port == ORBIT_PORT)
        return 1;
    svc_web list[SERVICES_MAX];
    int n = services_web(list, SERVICES_MAX);
    for (int i = 0; i < n; i++)
        if (list[i].port == port && list[i].available)
            return 1;
    return 0;
}
