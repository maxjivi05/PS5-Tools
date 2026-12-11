#include "fuzz.h"
#include "../../src/net/httpd.c"
#include "../../src/core/json.h"

#include <fcntl.h>

static void h_query(http_ctx *c)
{
    char a[8], b[64], p[PS5T_PATH_MAX];
    int ra = http_query(c, "a", a, sizeof(a));
    int rb = http_query(c, "b", b, sizeof(b));
    int rp = http_query(c, "path", p, sizeof(p));
    if ((ra == 0 && strlen(a) >= sizeof(a)) || (rb == 0 && strlen(b) >= sizeof(b)) || (rp == 0 && strlen(p) >= sizeof(p)))
        abort();
    sbuf o;
    sb_init(&o);
    sb_puts(&o, "{\"a\":");
    sb_json_str(&o, ra == 0 ? a : "");
    sb_putc(&o, '}');
    http_json(c, 200, &o);
    sb_free(&o);
}

static void h_post(http_ctx *c)
{
    if (c->body_len > MAX_BODY || (c->body && strlen(c->body) > c->body_len))
        abort();
    jval *o = json_parse(c->body ? c->body : "", c->body_len);
    json_free(o);
    http_error(c, 400, "error.bad_request");
}

static void h_stream(http_ctx *c)
{
    char buf[512];
    long r;
    size_t total = 0;
    while ((r = http_read_body(c, buf, sizeof(buf))) > 0)
        total += (size_t)r;
    if (total > c->content_length)
        abort();
    http_error(c, 200, "ok");
}

static int guard(http_ctx *c)
{
    if (c->path[0] != '/' || strstr(c->path, "..") || strlen(c->path) >= sizeof(c->path) ||
        strlen(c->query) >= sizeof(c->query) || strlen(c->session) >= sizeof(c->session) ||
        strlen(c->range) >= sizeof(c->range) || strlen(c->host) >= sizeof(c->host))
        abort();
    return 0;
}

static const http_route routes[] = {{"GET", "/api/q", h_query}, {"POST", "/api/p", h_post}};
static const http_route streams[] = {{"PUT", "/api/s", h_stream}, {"GET", "/api/g", h_stream}};
static const unsigned char index_html[] = "<html></html>";
static const http_asset assets[] = {{"/index.html", "text/html", index_html, sizeof(index_html) - 1}};

static void direct(const uint8_t *d, size_t n)
{
    if (n > MAX_HEADER)
        n = MAX_HEADER;
    char *buf = malloc(MAX_HEADER + 1);
    memcpy(buf, d, n);
    buf[n] = 0;
    http_ctx c;
    memset(&c, 0, sizeof(c));
    c.fd = -1;
    size_t off = 0, clen = 0;
    int pr = parse_request(&c, buf, n, &off, &clen);
    if (pr == 0) {
        guard(&c);
        if (off > n || strlen(c.method) >= sizeof(c.method))
            abort();
        if (c.has_length && clen != c.content_length && c.content_length)
            abort();
    }
    host_allowed(c.host);
    char h[300];
    size_t hl = n < sizeof(h) - 1 ? n : sizeof(h) - 1;
    memcpy(h, d, hl);
    h[hl] = 0;
    host_allowed(h);
    parse_cookie(&c, h);
    if (strlen(c.session) >= sizeof(c.session))
        abort();
    free(buf);
}

static void full(const uint8_t *d, size_t n)
{
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0)
        abort();
    int big = 1 << 20;
    setsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &big, sizeof(big));
    setsockopt(sv[1], SOL_SOCKET, SO_RCVBUF, &big, sizeof(big));
    size_t off = 0;
    while (off < n) {
        ssize_t w = send(sv[0], d + off, n - off, MSG_NOSIGNAL);
        if (w <= 0)
            break;
        off += (size_t)w;
    }
    shutdown(sv[0], SHUT_WR);
    atomic_fetch_add(&g_active, 1);
    conn_thread((void *)(intptr_t)sv[1]);
    char tmp[4096];
    while (recv(sv[0], tmp, sizeof(tmp), MSG_DONTWAIT) > 0) {
    }
    close(sv[0]);
}

static void fz_one(const uint8_t *d, size_t n)
{
    direct(d, n);
    full(d, n);
}

static const char *const dict[] = {"GET ", "POST ", "PUT ", " HTTP/1.1\r\n", "\r\n", "\r\n\r\n", "Content-Length: ",
                                   "Transfer-Encoding: chunked\r\n", "Host: ", "X-PS5T: 1\r\n", "Cookie: ps5t_session=",
                                   "Range: bytes=", "Accept-Language: ", "/api/q?", "/api/p", "/api/s", "%2e%2e", "%00",
                                   "%2F", "&path=", "a=", "b=", "[::1]:8090", "ps5.local", "localhost:"};

static void fz_seeds(void)
{
    g_routes = routes;
    g_nroutes = 2;
    g_assets = assets;
    g_nassets = 1;
    httpd_set_streams(streams, 2);
    httpd_set_guard(guard);
    fz_dict = dict;
    fz_ndict = (int)(sizeof(dict) / sizeof(dict[0]));
    fz_maxlen = 12000;
    fz_add_str("GET /api/q?a=1&b=%41%42&path=%2Fdata%2Fx HTTP/1.1\r\nHost: 192.168.1.2:8090\r\nCookie: x=1; ps5t_session=abc\r\n\r\n");
    fz_add_str("POST /api/p HTTP/1.1\r\nHost: ps5.local\r\nX-PS5T: 1\r\nContent-Length: 7\r\n\r\n{\"a\":1}");
    fz_add_str("PUT /api/s HTTP/1.1\r\nHost: [::1]:8090\r\nX-PS5T: 1\r\nContent-Length: 5\r\n\r\nhello");
    fz_add_str("GET / HTTP/1.1\r\nRange: bytes=0-10\r\nAccept-Language: de-DE,de;q=0.9\r\n\r\n");
    fz_add_str("GET /api/g HTTP/1.1\r\nContent-Length: 3\r\nContent-Length: 3\r\n\r\nabc");
}

FUZZ_MAIN("http")
