#include "toolbox.h"
#include "ftpd.h"
#include "sshd.h"
#include "../core/auth.h"
#include "../core/changes.h"
#include "../core/config.h"
#include "../core/log.h"
#include "../core/vfs.h"

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define TB_STACK (512 * 1024)
#define TB_ERR_CAP 48
#define TB_ERR_NAP_MS 50
#define TB_REBIND_AFTER_MS 5000
#define TB_REBIND_MIN_MS 250
#define TB_REBIND_MAX_MS 5000

typedef struct {
    int enabled;
    int running;
    int port;
    char error[TB_ERR_CAP];
} tb_state;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_st_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_started;
static tb_state g_ftp_st;
static tb_state g_ssh_st;

static void sock_opts(int fd)
{
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#ifdef SO_NOSIGPIPE
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
}

void tb_sock_timeout(int fd, int sec)
{
    struct timeval tv;
    tv.tv_sec = sec;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

int tb_send_all(int fd, const void *buf, size_t len)
{
    const char *p = buf;
    while (len > 0) {
        ssize_t w = send(fd, p, len, MSG_NOSIGNAL);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (w == 0)
            return -1;
        p += w;
        len -= (size_t)w;
    }
    return 0;
}

static void *client_main(void *arg)
{
    tb_client *c = arg;
    tb_server *s = c->srv;
    s->fn(c);
    pthread_mutex_lock(&s->lock);
    int fd = c->fd;
    c->fd = -1;
    c->aux_fd = -1;
    c->used = 0;
    s->nclients--;
    pthread_cond_broadcast(&s->cond);
    pthread_mutex_unlock(&s->lock);
    if (fd >= 0)
        close(fd);
    changes_bump_quiet(CH_TOOLBOX);
    return NULL;
}

static int tb_listen(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(fd, 16) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void tb_nap(tb_server *s, int ms)
{
    struct pollfd w;
    w.fd = s->wake[0];
    w.events = POLLIN;
    w.revents = 0;
    if (poll(&w, 1, ms) < 0)
        sleep_ms(ms < 50 ? (unsigned)ms : 50);
}

static void *accept_main(void *arg)
{
    tb_server *s = arg;
    int64_t err_since = -1;
    int backoff = TB_REBIND_MIN_MS;
    while (!__atomic_load_n(&s->stop, __ATOMIC_SEQ_CST)) {
        if (s->listen_fd < 0) {
            int lfd = tb_listen(s->port);
            if (lfd < 0) {
                tb_nap(s, backoff);
                backoff = backoff * 2 > TB_REBIND_MAX_MS ? TB_REBIND_MAX_MS : backoff * 2;
                continue;
            }
            s->listen_fd = lfd;
            backoff = TB_REBIND_MIN_MS;
            err_since = -1;
            log_msg("%s: listener restored on port %d", s->name, s->port);
            continue;
        }
        struct pollfd p[2];
        p[0].fd = s->listen_fd;
        p[0].events = POLLIN;
        p[0].revents = 0;
        p[1].fd = s->wake[0];
        p[1].events = POLLIN;
        p[1].revents = 0;
        int r = poll(p, 2, 1000);
        if (__atomic_load_n(&s->stop, __ATOMIC_SEQ_CST))
            break;
        int bad = 0;
        int fd = -1;
        if (r < 0) {
            if (errno == EINTR)
                continue;
            bad = 1;
        } else if (r == 0) {
            err_since = -1;
            continue;
        } else if (p[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
            bad = 1;
        } else if (!(p[0].revents & POLLIN)) {
            continue;
        } else {
            fd = accept(s->listen_fd, NULL, NULL);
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
            if (now - err_since >= TB_REBIND_AFTER_MS) {
                log_msg("%s: listener failing, rebinding port %d", s->name, s->port);
                close(s->listen_fd);
                s->listen_fd = -1;
                err_since = -1;
                continue;
            }
            tb_nap(s, TB_ERR_NAP_MS);
            continue;
        }
        err_since = -1;
        sock_opts(fd);
        tb_client *c = NULL;
        pthread_mutex_lock(&s->lock);
        if (s->nclients < s->max_clients) {
            for (int i = 0; i < s->max_clients && i < TB_MAX_CLIENTS; i++) {
                if (!s->clients[i].used) {
                    c = &s->clients[i];
                    c->used = 1;
                    c->fd = fd;
                    c->aux_fd = -1;
                    c->srv = s;
                    c->gen++;
                    s->nclients++;
                    break;
                }
            }
        }
        pthread_mutex_unlock(&s->lock);
        if (!c) {
            if (s->busy)
                tb_send_all(fd, s->busy, strlen(s->busy));
            close(fd);
            continue;
        }
        if (thread_spawn(NULL, TB_STACK, client_main, c) != 0) {
            pthread_mutex_lock(&s->lock);
            c->used = 0;
            c->fd = -1;
            s->nclients--;
            pthread_cond_broadcast(&s->cond);
            pthread_mutex_unlock(&s->lock);
            close(fd);
        } else {
            changes_bump_quiet(CH_TOOLBOX);
        }
    }
    return NULL;
}

int tb_server_start(tb_server *s, int port)
{
    if (s->running)
        return 0;
    int fd = tb_listen(port);
    if (fd < 0)
        return -1;
    if (pipe(s->wake) != 0) {
        close(fd);
        return -1;
    }
    s->listen_fd = fd;
    s->port = port;
    __atomic_store_n(&s->stop, 0, __ATOMIC_SEQ_CST);
    pthread_mutex_lock(&s->lock);
    if (!s->cond_ready && s->nclients == 0 && cond_init_mono(&s->cond) == 0)
        s->cond_ready = 1;
    pthread_mutex_unlock(&s->lock);
    if (thread_spawn(&s->thread, PS5T_STACK_SMALL, accept_main, s) != 0) {
        close(fd);
        close(s->wake[0]);
        close(s->wake[1]);
        s->listen_fd = -1;
        return -1;
    }
    pthread_mutex_lock(&s->lock);
    s->running = 1;
    pthread_mutex_unlock(&s->lock);
    return 0;
}

void tb_server_stop(tb_server *s, int wait_clients)
{
    if (!s->running)
        return;
    __atomic_store_n(&s->stop, 1, __ATOMIC_SEQ_CST);
    char b = 1;
    if (write(s->wake[1], &b, 1) < 0)
        log_msg("%s: wake failed", s->name);
    pthread_join(s->thread, NULL);
    if (s->listen_fd >= 0)
        close(s->listen_fd);
    close(s->wake[0]);
    close(s->wake[1]);
    s->listen_fd = -1;
    pthread_mutex_lock(&s->lock);
    s->running = 0;
    for (int i = 0; i < TB_MAX_CLIENTS; i++) {
        if (!s->clients[i].used)
            continue;
        if (s->clients[i].fd >= 0)
            shutdown(s->clients[i].fd, SHUT_RDWR);
        if (s->clients[i].aux_fd >= 0)
            shutdown(s->clients[i].aux_fd, SHUT_RDWR);
    }
    if (wait_clients) {
        int64_t until = now_mono_ms() + 10000;
        while (s->nclients > 0 && now_mono_ms() < until)
            cond_wait_ms(&s->cond, &s->lock, until - now_mono_ms());
        if (s->nclients > 0)
            log_msg("%s: %d sessions did not close in time", s->name, s->nclients);
    }
    pthread_mutex_unlock(&s->lock);
}

int tb_server_clients(tb_server *s)
{
    pthread_mutex_lock(&s->lock);
    int n = s->nclients;
    pthread_mutex_unlock(&s->lock);
    return n;
}

int tb_server_stopping(tb_client *c)
{
    return __atomic_load_n(&c->srv->stop, __ATOMIC_SEQ_CST);
}

void tb_client_set_aux(tb_client *c, int fd)
{
    pthread_mutex_lock(&c->srv->lock);
    c->aux_fd = fd;
    if (fd >= 0 && __atomic_load_n(&c->srv->stop, __ATOMIC_SEQ_CST))
        shutdown(fd, SHUT_RDWR);
    pthread_mutex_unlock(&c->srv->lock);
}

void tb_ls_line(sbuf *out, const char *name, const struct stat *st, int64_t now)
{
    char perm[11];
    mode_t m = st->st_mode;
    perm[0] = S_ISDIR(m) ? 'd' : S_ISLNK(m) ? 'l' : S_ISCHR(m) ? 'c' : S_ISBLK(m) ? 'b' : S_ISFIFO(m) ? 'p' : S_ISSOCK(m) ? 's' : '-';
    static const char rwx[] = "rwxrwxrwx";
    for (int i = 0; i < 9; i++)
        perm[i + 1] = (m & (1u << (8 - i))) ? rwx[i] : '-';
    perm[10] = 0;
    time_t t = st->st_mtime;
    struct tm tm;
    gmtime_r(&t, &tm);
    char date[32];
    int64_t age = now - (int64_t)t;
    if (age < 0 || age > 180LL * 24 * 3600)
        strftime(date, sizeof(date), "%b %e  %Y", &tm);
    else
        strftime(date, sizeof(date), "%b %e %H:%M", &tm);
    sb_printf(out, "%s %3u ps5 ps5 %12lld %s %s", perm, (unsigned)st->st_nlink, (long long)st->st_size, date, name);
}

void tb_human_size(char *out, size_t cap, uint64_t v)
{
    static const char units[] = "BKMGTP";
    double d = (double)v;
    int u = 0;
    while (d >= 1024.0 && u < 5) {
        d /= 1024.0;
        u++;
    }
    if (u == 0)
        snprintf(out, cap, "%lluB", (unsigned long long)v);
    else
        snprintf(out, cap, "%.1f%c", d, units[u]);
}

static void set_state(tb_state *st, int enabled, int running, int port, const char *err)
{
    pthread_mutex_lock(&g_st_lock);
    int moved = st->enabled != enabled || st->running != running || st->port != port || strcmp(st->error, err ? err : "") != 0;
    st->enabled = enabled;
    st->running = running;
    st->port = port;
    str_copy(st->error, sizeof(st->error), err ? err : "");
    pthread_mutex_unlock(&g_st_lock);
    if (moved)
        changes_bump_quiet(CH_TOOLBOX);
}

static int g_retry;
static int g_retries;

static void reconcile(void)
{
    ps5t_config cfg;
    config_get(&cfg);
    int account = auth_configured();
    tb_server *f = ftpd_server();
    if (f->running && (!cfg.ftp_enabled || f->port != cfg.ftp_port)) {
        tb_server_stop(f, 0);
        log_msg("ftp: stopped");
    }
    const char *ferr = "";
    if (cfg.ftp_enabled && !f->running) {
        if (tb_server_start(f, cfg.ftp_port) != 0) {
            ferr = "error.port_in_use";
            log_msg("ftp: cannot listen on port %d", cfg.ftp_port);
        } else {
            log_msg("ftp: listening on port %d", cfg.ftp_port);
        }
    }
    if (f->running && !account)
        ferr = "error.account_required";
    set_state(&g_ftp_st, cfg.ftp_enabled, f->running, f->running ? f->port : cfg.ftp_port, ferr);

    tb_server *s = sshd_server();
    int want = cfg.ssh_enabled && account;
    if (s->running && (!want || s->port != cfg.ssh_port)) {
        tb_server_stop(s, 0);
        log_msg("ssh: stopped");
    }
    char serr[TB_ERR_CAP] = "";
    if (want && !s->running) {
        if (sshd_prepare(serr, sizeof(serr)) == 0) {
            if (tb_server_start(s, cfg.ssh_port) != 0) {
                str_copy(serr, sizeof(serr), "error.port_in_use");
                log_msg("ssh: cannot listen on port %d", cfg.ssh_port);
            } else {
                log_msg("ssh: listening on port %d", cfg.ssh_port);
            }
        }
    }
    if (cfg.ssh_enabled && !account)
        str_copy(serr, sizeof(serr), "error.account_required");
    set_state(&g_ssh_st, cfg.ssh_enabled, s->running, s->running ? s->port : cfg.ssh_port, serr);
    g_retry = strcmp(ferr, "error.port_in_use") == 0 || strcmp(serr, "error.port_in_use") == 0;
    if (!g_retry)
        g_retries = 0;
}

int toolbox_start(void)
{
    pthread_mutex_lock(&g_lock);
    if (!auth_configured())
        auth_load();
    g_started = 1;
    reconcile();
    pthread_mutex_unlock(&g_lock);
    return 0;
}

void toolbox_reload(void)
{
    pthread_mutex_lock(&g_lock);
    if (g_started)
        reconcile();
    pthread_mutex_unlock(&g_lock);
}

void toolbox_retry(void)
{
    pthread_mutex_lock(&g_lock);
    if (g_started && g_retry && g_retries < 24) {
        g_retries++;
        reconcile();
    }
    pthread_mutex_unlock(&g_lock);
}

void toolbox_stop(void)
{
    pthread_mutex_lock(&g_lock);
    g_started = 0;
    tb_server_stop(ftpd_server(), 1);
    tb_server_stop(sshd_server(), 1);
    sshd_release();
    set_state(&g_ftp_st, g_ftp_st.enabled, 0, g_ftp_st.port, "");
    set_state(&g_ssh_st, g_ssh_st.enabled, 0, g_ssh_st.port, "");
    pthread_mutex_unlock(&g_lock);
}

static void state_json(sbuf *out, const tb_state *st, int clients)
{
    sb_printf(out, "{\"enabled\":%s,\"running\":%s,\"port\":%d,\"clients\":%d,\"error\":", st->enabled ? "true" : "false",
              st->running ? "true" : "false", st->port, clients);
    sb_json_str(out, st->error);
}

void toolbox_status_json(sbuf *out)
{
    tb_state f, s;
    pthread_mutex_lock(&g_st_lock);
    f = g_ftp_st;
    s = g_ssh_st;
    pthread_mutex_unlock(&g_st_lock);
    char fp[96];
    sshd_fingerprint(fp, sizeof(fp));
    sb_puts(out, "{\"ftp\":");
    state_json(out, &f, f.running ? tb_server_clients(ftpd_server()) : 0);
    sb_puts(out, "},\"ssh\":");
    state_json(out, &s, s.running ? tb_server_clients(sshd_server()) : 0);
    sb_puts(out, ",\"fingerprint\":");
    sb_json_str(out, fp);
    sb_puts(out, "}}");
}
