#include "smp.h"
#include "../core/auth.h"
#include "../core/config.h"
#include "../core/log.h"
#include "../net/httpd.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define SMP_DIR "/data/shadowmount"
#define SMP_CONFIG SMP_DIR "/config.ini"
#define SMP_PROXY_PORT 10102
#define CONFIG_MAX (1u << 20)
#define HEAD_MAX 16384
#define RELAY_BUF 32768
#define UPSTREAM_TIMEOUT_S 120

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_proxy;

static int proxy_setting(void)
{
    const char *e = getenv("PS5T_SMP_PROXY_PORT");
    int p = e ? atoi(e) : 0;
    return p > 0 && p < 65536 ? p : SMP_PROXY_PORT;
}

void smp_read(smp_config *out)
{
    static const char *const old[] = {SMP_DIR "/autotune.ini", SMP_DIR "/smb.json"};
    char path[PS5T_PATH_MAX], *text = NULL;
    size_t len = 0;
    ps5t_path(path, sizeof(path), "%s", SMP_CONFIG);
    if (fs_read_all(path, &text, &len, CONFIG_MAX) == 0) {
        smp_ini_parse(text, out);
        if (strlen(text) != len)
            out->state = SMP_BROKEN;
        free(text);
        return;
    }
    smp_ini_defaults(out, access(path, F_OK) == 0 ? SMP_BROKEN : SMP_MISSING);
    for (size_t i = 0; i < sizeof(old) / sizeof(old[0]) && out->state == SMP_MISSING; i++) {
        ps5t_path(path, sizeof(path), "%s", old[i]);
        if (access(path, F_OK) == 0)
            out->state = SMP_LEGACY;
    }
}

int smp_is_local(const smp_config *c)
{
    return strncmp(c->bind, "127.", 4) == 0;
}

static int save_config(const char *path, const char *text)
{
    sbuf b;
    smp_config check;
    sb_init(&b);
    smp_ini_bind_local(text, &b);
    smp_ini_parse(b.p, &check);
    int rc = b.oom || check.state != SMP_READY || strcmp(check.bind, SMP_LOCAL) != 0 ? -1 : 0;
    if (rc == 0 && text) {
        char bak[PS5T_PATH_MAX + 48], stamp[32];
        time_stamp(stamp, sizeof(stamp), now_unix());
        snprintf(bak, sizeof(bak), "%s.bak-%s", path, stamp);
        rc = fs_copy(path, bak, 0644);
    }
    if (rc == 0)
        rc = fs_write_atomic(path, b.p, b.len, 0644);
    sb_free(&b);
    return rc;
}

int smp_bind_local(char *err, size_t cap)
{
    smp_config c;
    smp_read(&c);
    if (c.state == SMP_READY && smp_is_local(&c))
        return 0;
    if (c.state != SMP_READY && c.state != SMP_MISSING) {
        str_copy(err, cap, "error.smp_config");
        return -1;
    }
    char dir[PS5T_PATH_MAX], path[PS5T_PATH_MAX], *text = NULL;
    size_t len = 0;
    ps5t_path(dir, sizeof(dir), "%s", SMP_DIR);
    ps5t_path(path, sizeof(path), "%s", SMP_CONFIG);
    int rc = c.state == SMP_MISSING ? fs_mkdirs(dir, 0777) : fs_read_all(path, &text, &len, CONFIG_MAX);
    if (rc == 0)
        rc = save_config(path, text);
    free(text);
    if (rc != 0)
        str_copy(err, cap, "error.io");
    else
        log_msg("shadowmountplus: web page limited to this console");
    return rc;
}

static int same_origin(const http_ctx *c)
{
    return c->has_csrf_header || (strncasecmp(c->origin, "http://", 7) == 0 && c->host[0] && strcasecmp(c->origin + 7, c->host) == 0);
}

int smp_has_login(void)
{
    ps5t_config cfg;
    config_get(&cfg);
    return cfg.web_auth && auth_configured();
}

static int signed_in(const http_ctx *c)
{
    return !smp_has_login() || auth_session_valid(c->session);
}

static void to_login(http_ctx *c)
{
    ps5t_config cfg;
    config_get(&cfg);
    char host[sizeof(c->host)], extra[sizeof(c->host) + 64];
    str_copy(host, sizeof(host), c->host);
    char *port = strrchr(host, ':');
    if (port && !strchr(port, ']'))
        *port = 0;
    snprintf(extra, sizeof(extra), "Location: http://%s:%d/\r\nCache-Control: no-store\r\n", host, cfg.http_port);
    http_send(c, 302, "text/plain", "", 0, extra);
}

static int upstream_open(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    struct timeval tv = {UPSTREAM_TIMEOUT_S, 0};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int put_all(int fd, const char *p, size_t n)
{
    while (n > 0) {
        ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
        if (w <= 0)
            return -1;
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

static int send_request(http_ctx *c, int up, int port, char *buf)
{
    sbuf b;
    sb_init(&b);
    sb_printf(&b, "%s ", c->method);
    for (const unsigned char *p = (const unsigned char *)c->path; *p; p++)
        if (isalnum(*p) || strchr("/-_.~", *p))
            sb_putc(&b, (char)*p);
        else
            sb_printf(&b, "%%%02X", *p);
    sb_printf(&b, "%s%s HTTP/1.0\r\nHost: " SMP_LOCAL ":%d\r\nConnection: close\r\n", c->query[0] ? "?" : "", c->query, port);
    if (c->content_type[0])
        sb_printf(&b, "Content-Type: %s\r\n", c->content_type);
    if (strcmp(c->method, "POST") == 0)
        sb_printf(&b, "Content-Length: %zu\r\n", c->content_length);
    sb_puts(&b, "\r\n");
    int rc = b.oom ? -1 : put_all(up, b.p, b.len);
    sb_free(&b);
    while (rc == 0 && c->consumed < c->content_length) {
        long n = http_read_body(c, buf, RELAY_BUF);
        if (n <= 0 || put_all(up, buf, (size_t)n) != 0)
            rc = -1;
    }
    return rc;
}

static void relay_head(http_ctx *c, char *head)
{
    static const char *const passed[] = {"Content-Type:", "Content-Length:", "Cache-Control:", "X-ShadowMount-Local-Time:"};
    sbuf b;
    sb_init(&b);
    char *line = strstr(head, "\r\n");
    if (line)
        *line = 0;
    const char *status = strchr(head, ' ');
    sb_printf(&b, "HTTP/1.1%s\r\n", status ? status : " 502 Bad Gateway");
    c->status = status ? atoi(status + 1) : 502;
    for (char *h = line ? line + 2 : NULL; h && *h;) {
        char *next = strstr(h, "\r\n");
        if (next)
            *next = 0;
        for (size_t i = 0; i < sizeof(passed) / sizeof(passed[0]); i++)
            if (strncasecmp(h, passed[i], strlen(passed[i])) == 0)
                sb_printf(&b, "%s\r\n", h);
        h = next ? next + 2 : NULL;
    }
    sb_puts(&b, "Connection: close\r\nX-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\n"
                "Cross-Origin-Resource-Policy: same-origin\r\nReferrer-Policy: no-referrer\r\n\r\n");
    if (b.oom)
        c->send_failed = 1;
    else
        http_write(c, b.p, b.len);
    sb_free(&b);
}

static int relay_response(http_ctx *c, int up, char *buf)
{
    size_t have = 0;
    char *end = NULL;
    while (!end && have < HEAD_MAX) {
        ssize_t n = recv(up, buf + have, HEAD_MAX - have, 0);
        if (n <= 0)
            return -1;
        have += (size_t)n;
        buf[have] = 0;
        end = strstr(buf, "\r\n\r\n");
    }
    if (!end || strncmp(buf, "HTTP/1.", 7) != 0)
        return -1;
    *end = 0;
    size_t body = have - (size_t)(end + 4 - buf);
    char *rest = malloc(body + 1);
    if (!rest)
        return -1;
    memcpy(rest, end + 4, body);
    relay_head(c, buf);
    int rc = c->send_failed || (body && http_write(c, rest, body) != 0);
    free(rest);
    while (!rc) {
        ssize_t n = recv(up, buf, RELAY_BUF, 0);
        if (n <= 0)
            break;
        rc = http_write(c, buf, (size_t)n);
    }
    return 0;
}

static void proxy(http_ctx *c)
{
    int post = strcmp(c->method, "POST") == 0;
    if (!post && strcmp(c->method, "GET") != 0) {
        http_error(c, 403, "error.forbidden");
        return;
    }
    if (!signed_in(c)) {
        if (!post && strcmp(c->path, "/") == 0 && c->host[0])
            to_login(c);
        else
            http_error(c, 401, "error.login_required");
        return;
    }
    if (post && !same_origin(c)) {
        http_error(c, 403, "error.forbidden");
        return;
    }
    smp_config s;
    smp_read(&s);
    char *buf = malloc(RELAY_BUF + 1);
    int up = buf ? upstream_open(s.port) : -1;
    if (up < 0 || send_request(c, up, s.port, buf) != 0 || relay_response(c, up, buf) != 0)
        http_error(c, 502, "error.server_unreachable");
    if (up >= 0)
        close(up);
    free(buf);
}

void smp_proxy_refresh(void)
{
    smp_config c;
    smp_read(&c);
    if (c.state != SMP_READY || !c.enabled || !smp_is_local(&c))
        return;
    pthread_mutex_lock(&g_lock);
    int port = proxy_setting();
    if (!g_proxy && port != c.port && httpd_start_proxy(port, proxy) == 0) {
        g_proxy = port;
        log_msg("shadowmountplus: page available on port %d", port);
    }
    pthread_mutex_unlock(&g_lock);
}

int smp_proxy_port(void)
{
    pthread_mutex_lock(&g_lock);
    int p = g_proxy;
    pthread_mutex_unlock(&g_lock);
    return p;
}

int smp_guarded(int port)
{
    smp_config c;
    smp_read(&c);
    return c.port == port && c.state == SMP_READY && smp_is_local(&c);
}

int smp_proxy_reserved(int port)
{
    return port == proxy_setting();
}
