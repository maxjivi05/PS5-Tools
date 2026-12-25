#include "platform.h"
#include "../core/util.h"
#include "../core/log.h"

#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

static char g_self[PS5T_PATH_MAX];
static int64_t g_boot;

void plat_boot_mark(const char *step)
{
    (void)step;
}

int plat_init(void)
{
    signal(SIGPIPE, SIG_IGN);
    g_boot = now_unix();
    const char *root = getenv("PS5T_ROOT");
    ps5t_set_root(root && root[0] ? root : "./hostroot");
    ps5t_path(g_self, sizeof(g_self), "/data/homebrew/PS5-Tools/eboot.elf");
    return 0;
}

const char *plat_name(void)
{
    return "host";
}

int plat_is_console(void)
{
    return 0;
}

int plat_user_name_lookup(uint32_t id, char *out, size_t cap)
{
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), "/user/home/%x/username", id);
    char *text = NULL;
    size_t len = 0;
    if (fs_read_all(path, &text, &len, 256) != 0)
        return -1;
    while (len > 0 && (text[len - 1] == '\n' || text[len - 1] == '\r'))
        text[--len] = 0;
    str_copy(out, cap, text);
    free(text);
    return 0;
}

int plat_klog_open(void)
{
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), "/dev/klog");
    return open(path, O_RDONLY | O_NONBLOCK);
}

void plat_boot_log_path(char *out, size_t cap)
{
    ps5t_path(out, cap, "/data/ps5-tools-boot.log");
}

void plat_notify(const char *msg)
{
    log_msg("notify: %s", msg);
}

const char *plat_self_elf(void)
{
    return g_self;
}

int64_t plat_wall_clock(void)
{
    char path[PS5T_PATH_MAX], *text = NULL;
    size_t len = 0;
    int64_t skew = 0;
    ps5t_path(path, sizeof(path), "/data/clock-skew");
    if (fs_read_all(path, &text, &len, 64) == 0) {
        skew = strtoll(text, NULL, 10);
        free(text);
    }
    return now_unix() + skew;
}

int plat_console_model(char *out, size_t cap)
{
    char path[PS5T_PATH_MAX], *text = NULL;
    size_t len = 0;
    ps5t_path(path, sizeof(path), "/console.model");
    out[0] = 0;
    if (fs_read_all(path, &text, &len, 64) != 0)
        return -1;
    text[strcspn(text, "\r\n")] = 0;
    str_copy(out, cap, text);
    free(text);
    return out[0] ? 0 : -1;
}

int plat_launcher_port(void)
{
    const char *e = getenv("PS5T_LAUNCHER_PORT");
    int p = e ? atoi(e) : 0;
    return p > 0 && p < 65536 ? p : PLAT_LAUNCHER_PORT;
}

int plat_open_browser(const char *url)
{
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), "/browser.url");
    return fs_write_atomic(path, url, strlen(url), 0644);
}

int plat_reboot(void)
{
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), "/reboot.marker");
    return fs_write_atomic(path, "1", 1, 0644);
}

int plat_browser_reopen(const char *url)
{
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), "/browser.reopen");
    return fs_write_atomic(path, url, strlen(url), 0644);
}

int plat_rest(void)
{
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), "/rest.marker");
    return fs_write_atomic(path, "1", 1, 0644);
}

int plat_power_tick(void)
{
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), "/power.ticks");
    char buf[32];
    long n = 0;
    FILE *f = fopen(path, "r");
    if (f) {
        if (fgets(buf, sizeof(buf), f))
            n = strtol(buf, NULL, 10);
        fclose(f);
    }
    int len = snprintf(buf, sizeof(buf), "%ld", n + 1);
    return fs_write_atomic(path, buf, (size_t)len, 0644);
}

int plat_uninstall_app(const char *title_id)
{
    if (!is_title_id(title_id))
        return -1;
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), "/appinst.fail");
    if (fs_is_file(path))
        return (int)0x80990015;
    static const char *const dirs[] = {"/user/app", "/user/patch", "/mnt/ext1/user/app", "/mnt/ext1/user/patch", "/mnt/ext0/user/app",
                                       "/mnt/ext0/user/patch", "/system_data/priv/appmeta"};
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        ps5t_path(path, sizeof(path), "%s/%s", dirs[i], title_id);
        if (fs_is_dir(path) && fs_remove_tree(path) != 0)
            return -1;
    }
    return 0;
}

static pthread_mutex_t g_pkg_lock = PTHREAD_MUTEX_INITIALIZER;
static plat_pkg g_pkg;
static plat_pkg_state g_pkg_state;

static void pkg_state(const char *state, int64_t done, int64_t total)
{
    pthread_mutex_lock(&g_pkg_lock);
    str_copy(g_pkg_state.state, sizeof(g_pkg_state.state), state);
    g_pkg_state.done = done;
    g_pkg_state.total = total;
    pthread_mutex_unlock(&g_pkg_lock);
}

static int64_t pkg_fetch(int64_t from, int64_t to, char *out)
{
    char host[64], req[512], head[1024];
    int port = 0, at = 0;
    if (sscanf(g_pkg.url, "http://%63[^:]:%d%n", host, &port, &at) != 2)
        return -1;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int n = snprintf(req, sizeof(req), "GET %s HTTP/1.1\r\nHost: %s:%d\r\nRange: bytes=%lld-%lld\r\n\r\n", g_pkg.url + at, host, port,
                     (long long)from, (long long)to);
    int64_t total = -1, got = 0;
    size_t have = 0;
    char *body = NULL;
    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0 && send(fd, req, (size_t)n, 0) == n) {
        while (!body && have < sizeof(head) - 1) {
            ssize_t r = recv(fd, head + have, sizeof(head) - 1 - have, 0);
            if (r <= 0)
                break;
            have += (size_t)r;
            head[have] = 0;
            body = strstr(head, "\r\n\r\n");
        }
        char *range = body ? strstr(head, "Content-Range: bytes ") : NULL;
        char *slash = range ? strchr(range, '/') : NULL;
        if (slash && strncmp(head, "HTTP/1.1 206", 12) == 0) {
            total = strtoll(slash + 1, NULL, 10);
            got = (int64_t)(have - (size_t)(body + 4 - head));
            memcpy(out, body + 4, (size_t)got);
            while (got < to - from + 1) {
                ssize_t r = recv(fd, out + got, (size_t)(to - from + 1 - got), 0);
                if (r <= 0)
                    break;
                got += r;
            }
        }
    }
    close(fd);
    return got == to - from + 1 ? total : -1;
}

static void *pkg_main(void *arg)
{
    (void)arg;
    char dir[PS5T_PATH_MAX], path[PS5T_PATH_MAX], title[16] = "";
    static char buf[1 << 20];
    int64_t total = pkg_fetch(0, 4095, buf), at = 0;
    memcpy(title, g_pkg.content_id + 7, 9);
    ps5t_path(dir, sizeof(dir), "/user/app/%s", title);
    if (total > 0 && fs_is_dir(dir))
        fs_remove_tree(dir);
    fs_mkdirs(dir, 0755);
    snprintf(path, sizeof(path), "%s/app.pkg", dir);
    FILE *f = total > 0 ? fopen(path, "wb") : NULL;
    while (f && at < total) {
        int64_t n = total - at < (int64_t)sizeof(buf) ? total - at : (int64_t)sizeof(buf);
        if (pkg_fetch(at, at + n - 1, buf) != total || fwrite(buf, 1, (size_t)n, f) != (size_t)n)
            break;
        at += n;
        pkg_state("downloading", at, total);
    }
    if (f)
        fclose(f);
    pkg_state(f && at == total ? "playable" : "error", at, total);
    return NULL;
}

int plat_pkg_install(plat_pkg *pkg)
{
    char fail[PS5T_PATH_MAX], head[4096];
    ps5t_path(fail, sizeof(fail), "/appinst.fail");
    if (fs_is_file(fail))
        return (int)0x80B21104;
    pthread_mutex_lock(&g_pkg_lock);
    g_pkg = *pkg;
    memset(&g_pkg_state, 0, sizeof(g_pkg_state));
    pthread_mutex_unlock(&g_pkg_lock);
    if (pkg_fetch(0, 4095, head) < 0)
        return (int)0x80B22404;
    pkg_state("downloading", 0, 0);
    return thread_spawn(NULL, PS5T_STACK_SMALL, pkg_main, NULL);
}

int plat_pkg_status(const char *content_id, plat_pkg_state *out)
{
    pthread_mutex_lock(&g_pkg_lock);
    *out = g_pkg_state;
    if (strcmp(content_id, g_pkg.content_id) != 0)
        str_copy(out->state, sizeof(out->state), "none");
    pthread_mutex_unlock(&g_pkg_lock);
    return 0;
}

static int tile_call(const char *op, const char *title_id)
{
    if (!is_title_id(title_id))
        return -1;
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), "/tile.calls");
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW, 0644);
    if (fd >= 0) {
        char rec[64];
        int l = snprintf(rec, sizeof(rec), "%s %s\n", op, title_id);
        if (write(fd, rec, (size_t)l) != l)
            log_msg("tile: call record short write");
        close(fd);
    }
    ps5t_path(path, sizeof(path), "/tile.fail");
    return fs_is_file(path) ? (int)0x80990015 : 0;
}

int plat_tile_register(const char *title_id)
{
    return tile_call("install", title_id);
}

int plat_tile_unregister(const char *title_id)
{
    int rc = tile_call("uninstall", title_id);
    return rc ? rc : plat_uninstall_app(title_id);
}

static int64_t host_number(const char *name, int64_t none)
{
    char path[PS5T_PATH_MAX], *text = NULL;
    size_t len = 0;
    ps5t_path(path, sizeof(path), "/%s", name);
    if (fs_read_all(path, &text, &len, 64) != 0)
        return none;
    int64_t v = strtoll(text, NULL, 10);
    free(text);
    return v;
}

int64_t plat_boot_time(void)
{
    return host_number("boot.time", g_boot);
}

int plat_temperature(int *cpu, int *soc)
{
    *cpu = (int)host_number("temperature", 0);
    *soc = 0;
    return *cpu ? 0 : -1;
}

int plat_rp_connected(void)
{
    return (int)host_number("remoteplay.connected", -1);
}

int plat_firmware(void)
{
    char path[PS5T_PATH_MAX], *text = NULL;
    size_t len = 0;
    int major = 0, minor = 0;
    ps5t_path(path, sizeof(path), "/firmware");
    if (fs_read_all(path, &text, &len, 64) != 0)
        return 0;
    int ok = sscanf(text, "%x.%x", (unsigned *)&major, (unsigned *)&minor) == 2;
    free(text);
    return ok ? major << 8 | minor : 0;
}

int plat_kstuff_loaded(void)
{
    return (int)host_number("kstuff.loaded", 0);
}

static pthread_mutex_t g_proc_lock = PTHREAD_MUTEX_INITIALIZER;

static int proc_parse_list(const char *text, plat_proc *out, int max)
{
    int n = 0;
    for (const char *p = text; p && *p && n < max;) {
        const char *end = strchr(p, '\n');
        char line[96];
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len < sizeof(line)) {
            memcpy(line, p, len);
            line[len] = 0;
            int pid = 0;
            char name[PLAT_PROC_NAME];
            if (sscanf(line, "%d %31s", &pid, name) == 2 && pid > 0) {
                out[n].pid = pid;
                str_copy(out[n].name, sizeof(out[n].name), name);
                n++;
            }
        }
        p = end ? end + 1 : NULL;
    }
    return n;
}

int plat_proc_list(plat_proc *out, int max)
{
    if (!out || max <= 0)
        return -1;
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), "/proc.list");
    pthread_mutex_lock(&g_proc_lock);
    char *text = NULL;
    size_t len = 0;
    int n = fs_read_all(path, &text, &len, 1 << 20) == 0 ? proc_parse_list(text, out, max) : 0;
    free(text);
    pthread_mutex_unlock(&g_proc_lock);
    return n;
}

int plat_listen_ports(uint16_t *out, int max)
{
    if (!out || max <= 0)
        return -1;
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), "/listeners.list");
    char *text = NULL;
    size_t len = 0;
    if (fs_read_all(path, &text, &len, 1 << 20) != 0)
        return 0;
    int n = 0;
    for (const char *p = text; p && *p && n < max;) {
        int port = atoi(p);
        if (port > 0 && port <= 65535)
            out[n++] = (uint16_t)port;
        p = strchr(p, '\n');
        p = p ? p + 1 : NULL;
    }
    free(text);
    return n;
}

static int pid_listed(const char *text, int pid)
{
    for (const char *p = text; p && *p;) {
        if (atoi(p) == pid)
            return 1;
        p = strchr(p, '\n');
        p = p ? p + 1 : NULL;
    }
    return 0;
}

int plat_proc_signal(int pid, int sig)
{
    if (pid <= 1 || pid == (int)getpid())
        return -1;
    char path[PS5T_PATH_MAX];
    pthread_mutex_lock(&g_proc_lock);
    ps5t_path(path, sizeof(path), "/proc.signals");
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW, 0644);
    if (fd >= 0) {
        char rec[32];
        int l = snprintf(rec, sizeof(rec), "%d %d\n", pid, sig);
        if (write(fd, rec, (size_t)l) != l)
            log_msg("proc: signal record short write");
        close(fd);
    }
    char *stub = NULL;
    size_t slen = 0;
    ps5t_path(path, sizeof(path), "/proc.stubborn");
    int stubborn = sig == SIGTERM && fs_read_all(path, &stub, &slen, 65536) == 0 && pid_listed(stub, pid);
    free(stub);
    char *text = NULL;
    size_t len = 0;
    ps5t_path(path, sizeof(path), "/proc.list");
    int rc = -1;
    if (fs_read_all(path, &text, &len, 1 << 20) == 0) {
        rc = pid_listed(text, pid) ? 0 : -1;
        if (rc == 0 && !stubborn) {
            sbuf b;
            sb_init(&b);
            for (const char *p = text; p && *p;) {
                const char *end = strchr(p, '\n');
                size_t l = end ? (size_t)(end - p + 1) : strlen(p);
                if (atoi(p) != pid)
                    sb_putn(&b, p, l);
                p = end ? end + 1 : NULL;
            }
            if (b.oom || fs_write_atomic(path, b.p ? b.p : "", b.len, 0644) != 0)
                rc = -1;
            sb_free(&b);
        }
    }
    free(text);
    pthread_mutex_unlock(&g_proc_lock);
    return rc;
}

int plat_rp_pin(uint32_t *pin, uint8_t account[8], const char **err)
{
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), "/rp.unavailable");
    if (fs_is_file(path)) {
        *err = "error.rp_unavailable";
        return -1;
    }
    ps5t_path(path, sizeof(path), "/rp.account");
    char hex[17] = "";
    FILE *f = fopen(path, "r");
    size_t n = f ? fread(hex, 1, 16, f) : 0;
    if (f)
        fclose(f);
    if (n != 16 || hex_decode(hex, account, 8) != 8) {
        *err = "error.rp_no_account";
        return -1;
    }
    *pin = 1234567;
    return 0;
}

int plat_rp_confirm(uint32_t *status, uint32_t *code)
{
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), "/rp.paired");
    *status = fs_is_file(path) ? PLAT_RP_PAIRED : 0;
    *code = 0;
    return 0;
}
