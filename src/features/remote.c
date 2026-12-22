#include "remote.h"
#include "kraken.h"
#include "payloads.h"
#include "services.h"
#include "smp.h"
#include "../core/config.h"
#include "../core/log.h"
#include "../core/util.h"

#include "tailnet.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define REMOTE_ORBIT_PORT 34177
#define REMOTE_WEB_MAX 16
#define REMOTE_PEERS_MAX 32
#define REMOTE_RP_SESSION 9295
#define REMOTE_RP_STREAM 9296
#define REMOTE_RP_WAKE 9302

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_msg = PTHREAD_MUTEX_INITIALIZER;
static tn_ctx *g_ctx;
static tn_serve g_serve[TN_SERVE_MAX];
static char g_state_dir[PS5T_PATH_MAX];
static char g_login_url[512];
static char g_error[160];
static char g_self_name[64];
static uint32_t g_self_ip;
static int g_state;
static int g_nserve;

static void set_text(char *dst, size_t cap, const char *src)
{
    pthread_mutex_lock(&g_msg);
    str_copy_utf8(dst, cap, src ? src : "");
    pthread_mutex_unlock(&g_msg);
}

static void on_event(void *user, const tn_event *ev)
{
    (void)user;
    switch (ev->type) {
    case TN_EV_STATE:
        __atomic_store_n(&g_state, (int)ev->state, __ATOMIC_SEQ_CST);
        if (ev->state == TN_ST_RUNNING)
            set_text(g_login_url, sizeof(g_login_url), "");
        log_msg("remote: %s", tn_state_name(ev->state));
        break;
    case TN_EV_LOGIN_URL:
        if (ev->text && strncmp(ev->text, "https://", 8) == 0)
            set_text(g_login_url, sizeof(g_login_url), ev->text);
        break;
    case TN_EV_NETMAP:
        if (ev->netmap) {
            pthread_mutex_lock(&g_msg);
            g_self_ip = ev->netmap->self_addr4;
            str_copy_utf8(g_self_name, sizeof(g_self_name), ev->netmap->self_name);
            pthread_mutex_unlock(&g_msg);
        }
        break;
    case TN_EV_ERROR:
        set_text(g_error, sizeof(g_error), ev->text);
        log_msg("remote: %s", ev->text ? ev->text : tn_strerror(ev->err));
        break;
    case TN_EV_WARN:
        set_text(g_error, sizeof(g_error), ev->text);
        break;
    default:
        break;
    }
}

static int serve_has(const tn_serve *list, int n, uint8_t proto, int port)
{
    for (int i = 0; i < n; i++)
        if (list[i].proto == proto && list[i].port == port)
            return 1;
    return 0;
}

static void serve_add(tn_serve *list, int *n, uint8_t proto, int port)
{
    if (*n < TN_SERVE_MAX && port > 0 && port <= 65535 && !serve_has(list, *n, proto, port))
        list[(*n)++] = (tn_serve){proto, (uint16_t)port, 0, 0};
}

static int serve_list(const ps5t_config *cfg, tn_serve *list)
{
    int n = 0;
    serve_add(list, &n, 6, cfg->http_port);
    if (cfg->ssh_enabled)
        serve_add(list, &n, 6, cfg->ssh_port);
    serve_add(list, &n, 6, REMOTE_RP_SESSION);
    serve_add(list, &n, 17, REMOTE_RP_STREAM);
    serve_add(list, &n, 17, REMOTE_RP_WAKE);
    serve_add(list, &n, 6, REMOTE_ORBIT_PORT);
    serve_add(list, &n, 6, smp_proxy_port());
    pl_web web[REMOTE_WEB_MAX];
    int nweb = payloads_web(web, REMOTE_WEB_MAX);
    for (int i = 0; i < nweb; i++)
        if (!smp_guarded(web[i].port) && web[i].port != KRAKEN_PORT)
            serve_add(list, &n, 6, web[i].port);
    return n;
}

static int start_locked(const ps5t_config *cfg)
{
    if (g_ctx)
        return 0;
    ps5t_path(g_state_dir, sizeof(g_state_dir), "/data/ps5-tools/secure/tailnet");
    if (fs_mkdirs(g_state_dir, 0700) != 0) {
        set_text(g_error, sizeof(g_error), "state");
        return -1;
    }
    g_nserve = serve_list(cfg, g_serve);
    tn_config tc;
    memset(&tc, 0, sizeof(tc));
    tc.state_dir = g_state_dir;
    tc.control_url = cfg->remote_control_url;
    tc.hostname = cfg->remote_hostname[0] ? cfg->remote_hostname : "ps5-tools";
    tc.os = "ps5";
    tc.app = "ps5-tools";
    tc.cb = on_event;
    tc.serve = g_serve;
    tc.n_serve = (uint32_t)g_nserve;
    tc.thread_stack = 256 * 1024;
    tc.max_peers = 64;
    tc.max_regions = 64;
    tc.max_rules = 64;
    tc.map_msg_max = 1u << 20;
    tc.json_tokens_max = 16384;
    tn_ctx *c = NULL;
    int r = tn_create(&tc, &c);
    if (r == 0)
        r = tn_start(c);
    if (r != 0) {
        set_text(g_error, sizeof(g_error), tn_strerror(r));
        log_msg("remote: cannot start: %s", tn_strerror(r));
        if (c)
            tn_destroy(c);
        return -1;
    }
    tn_set_net_policy(c, TN_NETPOL_SELF_RESUME | TN_NETPOL_CONTROL_STREAK);
    set_text(g_error, sizeof(g_error), "");
    log_msg("remote: started (%zu KiB)", tn_memory_footprint(c) / 1024);
    g_ctx = c;
    return 0;
}

static void stop_locked(void)
{
    if (!g_ctx)
        return;
    tn_stop(g_ctx);
    tn_destroy(g_ctx);
    g_ctx = NULL;
    __atomic_store_n(&g_state, TN_ST_STOPPED, __ATOMIC_SEQ_CST);
    set_text(g_login_url, sizeof(g_login_url), "");
    pthread_mutex_lock(&g_msg);
    g_self_ip = 0;
    g_self_name[0] = 0;
    pthread_mutex_unlock(&g_msg);
}

static int config_ok(const ps5t_config *cfg)
{
    return cfg->remote_enabled && cfg->remote_control_url[0];
}

static int serves_current(const ps5t_config *cfg)
{
    tn_serve now[TN_SERVE_MAX];
    int n = serve_list(cfg, now);
    int same = n == g_nserve;
    for (int i = 0; same && i < n; i++)
        same = serve_has(g_serve, g_nserve, now[i].proto, now[i].port);
    return same;
}

void remote_refresh(void)
{
    ps5t_config cfg;
    config_get(&cfg);
    pthread_mutex_lock(&g_lock);
    int stale = g_ctx && !serves_current(&cfg);
    pthread_mutex_unlock(&g_lock);
    if (stale)
        remote_reload();
}

void remote_reload(void)
{
    ps5t_config cfg;
    config_get(&cfg);
    pthread_mutex_lock(&g_lock);
    int want = config_ok(&cfg);
    if (g_ctx && (!want || !serves_current(&cfg)))
        stop_locked();
    if (want && !g_ctx)
        start_locked(&cfg);
    pthread_mutex_unlock(&g_lock);
}

void remote_stop(void)
{
    pthread_mutex_lock(&g_lock);
    stop_locked();
    pthread_mutex_unlock(&g_lock);
}

static int control_resolves(const char *url)
{
    const char *p = strstr(url, "://");
    p = p ? p + 3 : url;
    size_t n = strcspn(p, ":/?");
    char host[256];
    if (!n || n >= sizeof(host))
        return 1;
    memcpy(host, p, n);
    host[n] = 0;
    struct in_addr ia;
    if (inet_pton(AF_INET, host, &ia) == 1)
        return 1;
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    int ok = getaddrinfo(host, NULL, &hints, &res) == 0 && res;
    if (res)
        freeaddrinfo(res);
    return ok;
}

int remote_woke(void)
{
    ps5t_config cfg;
    pthread_mutex_lock(&g_lock);
    int down = g_ctx && tn_net_down(g_ctx);
    pthread_mutex_unlock(&g_lock);
    if (!down)
        return 1;
    config_get(&cfg);
    if (!control_resolves(cfg.remote_control_url))
        return 0;
    pthread_mutex_lock(&g_lock);
    if (g_ctx && tn_net_down(g_ctx)) {
        tn_resume(g_ctx);
        log_msg("remote: resumed after rest mode");
    }
    pthread_mutex_unlock(&g_lock);
    return 1;
}

int remote_logout(void)
{
    pthread_mutex_lock(&g_lock);
    stop_locked();
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), "/data/ps5-tools/secure/tailnet");
    int rc = fs_remove_tree(path);
    if (rc != 0 && fs_is_dir(path))
        rc = -1;
    else
        rc = 0;
    pthread_mutex_unlock(&g_lock);
    remote_reload();
    return rc;
}

int remote_reauth(void)
{
    pthread_mutex_lock(&g_lock);
    int rc = g_ctx ? tn_reauth(g_ctx) : -1;
    pthread_mutex_unlock(&g_lock);
    return rc == 0 ? 0 : -1;
}

static int port_open(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return 0;
    int fl = fcntl(fd, F_GETFL);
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
        if (poll(&p, 1, 300) == 1 && getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) == 0 && err == 0)
            ok = 1;
    }
    close(fd);
    return ok;
}

int remote_orbit_available(void)
{
    return port_open(REMOTE_ORBIT_PORT);
}

static void peers_json(sbuf *b, int stable)
{
    static tn_peer_status peers[REMOTE_PEERS_MAX];
    tn_status st;
    int n = -1;
    pthread_mutex_lock(&g_lock);
    if (g_ctx && tn_get_status(g_ctx, &st, peers, REMOTE_PEERS_MAX) == 0)
        n = (int)(st.n_peers < REMOTE_PEERS_MAX ? st.n_peers : REMOTE_PEERS_MAX);
    if (n >= 0) {
        sb_printf(b, ",\"relay_connected\":%s,\"peers\":[", st.derp_connected ? "true" : "false");
        for (int i = 0; i < n; i++) {
            char ip[16];
            tn_ip4_str(peers[i].addr4, ip);
            sb_puts(b, i ? ",{\"name\":" : "{\"name\":");
            sb_json_str(b, peers[i].name);
            sb_puts(b, ",\"ip\":");
            sb_json_str(b, ip);
            sb_printf(b, ",\"online\":%s,\"connected\":%s,\"path\":\"%s\"", peers[i].online ? "true" : "false",
                      peers[i].handshake ? "true" : "false",
                      peers[i].path == TN_PATH_DIRECT ? "direct" : peers[i].path == TN_PATH_DERP ? "relay" : "none");
            if (!stable)
                sb_printf(b, ",\"last_seen_ms\":%lld", (long long)peers[i].last_rx_ms);
            sb_putc(b, '}');
        }
        sb_putc(b, ']');
    }
    pthread_mutex_unlock(&g_lock);
}

static void status_json(sbuf *b, int stable)
{
    ps5t_config cfg;
    config_get(&cfg);
    int st = __atomic_load_n(&g_state, __ATOMIC_SEQ_CST);
    char ip[16] = "";
    pthread_mutex_lock(&g_msg);
    if (g_self_ip)
        tn_ip4_str(g_self_ip, ip);
    sb_printf(b, "{\"enabled\":%s,\"state\":", cfg.remote_enabled ? "true" : "false");
    sb_json_str(b, tn_state_name((tn_state)st));
    sb_puts(b, ",\"login_url\":");
    sb_json_str(b, g_login_url);
    sb_puts(b, ",\"ip\":");
    sb_json_str(b, ip);
    sb_puts(b, ",\"name\":");
    sb_json_str(b, g_self_name);
    sb_puts(b, ",\"error\":");
    sb_json_str(b, g_error);
    pthread_mutex_unlock(&g_msg);
    sb_puts(b, ",\"hostname\":");
    sb_json_str(b, cfg.remote_hostname);
    sb_puts(b, ",\"control_url\":");
    sb_json_str(b, cfg.remote_control_url);
    peers_json(b, stable);
    sb_putc(b, '}');
}

void remote_status_json(sbuf *b)
{
    status_json(b, 0);
}

void remote_state_json(sbuf *b)
{
    status_json(b, 1);
}

void remote_discover_json(sbuf *b, const char *version)
{
    ps5t_config cfg;
    config_get(&cfg);
    char ip[16] = "";
    pthread_mutex_lock(&g_msg);
    if (g_self_ip)
        tn_ip4_str(g_self_ip, ip);
    pthread_mutex_unlock(&g_msg);
    sb_puts(b, "{\"app\":\"ps5-tools\",\"version\":");
    sb_json_str(b, version);
    sb_puts(b, ",\"name\":");
    sb_json_str(b, cfg.remote_hostname);
    tn_serve served[TN_SERVE_MAX];
    pthread_mutex_lock(&g_lock);
    int nserved = g_ctx ? g_nserve : serve_list(&cfg, served);
    if (g_ctx)
        memcpy(served, g_serve, sizeof(served));
    pthread_mutex_unlock(&g_lock);
    sb_printf(b, ",\"http_port\":%d,\"tunnel\":true,\"services\":[{\"id\":\"orbit\",\"name\":\"Orbit Store\",\"port\":%d,\"path\":\"/\",\"available\":%s,\"tailnet\":%s}",
              cfg.http_port, REMOTE_ORBIT_PORT, port_open(REMOTE_ORBIT_PORT) ? "true" : "false",
              serve_has(served, nserved, 6, REMOTE_ORBIT_PORT) ? "true" : "false");
    svc_web web[SERVICES_MAX];
    int nweb = services_web(web, SERVICES_MAX);
    for (int i = 0; i < nweb; i++) {
        sb_puts(b, ",{\"id\":");
        sb_json_str(b, web[i].id);
        sb_puts(b, ",\"name\":");
        sb_json_str(b, web[i].name);
        sb_printf(b, ",\"port\":%d,\"path\":", web[i].port);
        sb_json_str(b, web[i].path);
        sb_printf(b, ",\"available\":%s,\"tailnet\":%s}", web[i].available ? "true" : "false",
                  serve_has(served, nserved, 6, web[i].port) ? "true" : "false");
    }
    sb_putc(b, ']');
    sb_printf(b, ",\"remote\":{\"enabled\":%s,\"remote_play\":true,\"ip\":", cfg.remote_enabled ? "true" : "false");
    sb_json_str(b, ip);
    sb_puts(b, "}}");
}
