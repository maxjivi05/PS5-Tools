#include "debuglog.h"
#include "guard.h"
#include "../core/arc.h"
#include "../core/changes.h"
#include "../core/config.h"
#include "../core/log.h"
#include "../core/logscrub.h"
#include "../platform/platform.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define PART_MAX (4 * 1024 * 1024)
#define SYNC_GAP_MS 250
#define BEAT_MS 30000
#define KLOG_RETRY_MS 5000
#define KLOG_SERVER_PORT 3232
#define KLOG_LINE 1024
#define STAMP_LEN 15
#define FILES_MAX 64
#define OWN_TAG "[ps5-tools] "
#define REST_MARK "State Change: MAIN_ON_STANDBY"
#define SLEEP_MARK "State Change: SUSPEND_ON_GOING"
#define REST_MAX_MS 900000
#define REST_FROZEN_MS 5000
#define REST_SETTLE_MS 3000

typedef struct {
    int64_t mono;
    int64_t wall;
    int64_t until;
} rest_clock;

typedef struct {
    char name[48];
    int64_t size;
    int64_t at;
} log_file;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_switch = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_export = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond;
static int g_cond_ok;
static int g_fd = -1;
static int64_t g_size;
static char g_stamp[STAMP_LEN + 1];
static int g_dirty;
static int g_run;
static int g_resting;
static pthread_t g_sync_thread, g_klog_thread;

static void logs_dir(char *out, size_t cap)
{
    config_path(out, cap, "logs");
}

static void log_path(char *out, size_t cap, const char *name)
{
    char dir[PS5T_PATH_MAX - 64];
    logs_dir(dir, sizeof(dir));
    snprintf(out, cap, "%s/%s", dir, name);
}

static int is_log_name(const char *name)
{
    if (strncmp(name, "debug-", 6) != 0 || strlen(name) < 6 + STAMP_LEN + 4)
        return 0;
    for (int i = 0; i < STAMP_LEN; i++)
        if (i == 8 ? name[6 + i] != '-' : name[6 + i] < '0' || name[6 + i] > '9')
            return 0;
    const char *end = name + 6 + STAMP_LEN;
    return strcmp(end, ".log") == 0 || strcmp(end, ".old.log") == 0;
}

static int newest_first(const void *a, const void *b)
{
    return strcmp(((const log_file *)b)->name, ((const log_file *)a)->name);
}

static int list_logs(log_file *out, int max)
{
    char dir[PS5T_PATH_MAX - 64];
    logs_dir(dir, sizeof(dir));
    DIR *d = opendir(dir);
    int n = 0;
    for (struct dirent *e; d && n < max && (e = readdir(d));) {
        if (!is_log_name(e->d_name))
            continue;
        char path[PS5T_PATH_MAX];
        log_path(path, sizeof(path), e->d_name);
        struct stat st;
        if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode))
            continue;
        str_copy(out[n].name, sizeof(out[n].name), e->d_name);
        out[n].size = st.st_size;
        out[n++].at = st.st_mtime;
    }
    if (d)
        closedir(d);
    qsort(out, (size_t)n, sizeof(*out), newest_first);
    return n;
}

static void prune(int keep)
{
    log_file v[FILES_MAX];
    int n = list_logs(v, FILES_MAX), sessions = 0;
    char last[STAMP_LEN + 1] = "";
    for (int i = 0; i < n; i++) {
        if (strncmp(v[i].name + 6, last, STAMP_LEN) != 0) {
            memcpy(last, v[i].name + 6, STAMP_LEN);
            sessions++;
        }
        if (sessions <= keep)
            continue;
        char path[PS5T_PATH_MAX];
        log_path(path, sizeof(path), v[i].name);
        unlink(path);
    }
}

static void part_path(char *out, size_t cap, const char *tail)
{
    char name[48];
    snprintf(name, sizeof(name), "debug-%s%s", g_stamp, tail);
    log_path(out, cap, name);
}

static void add_locked(const char *kind, const char *text, size_t len)
{
    if (g_fd < 0)
        return;
    if (g_size > PART_MAX) {
        char path[PS5T_PATH_MAX], old[PS5T_PATH_MAX];
        part_path(path, sizeof(path), ".log");
        part_path(old, sizeof(old), ".old.log");
        close(g_fd);
        rename(path, old);
        g_fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
        g_size = 0;
        if (g_fd < 0)
            return;
    }
    char line[KLOG_LINE + 64], at[32];
    time_iso(at, sizeof(at), now_unix());
    int n = snprintf(line, sizeof(line), "%s %s %.*s\n", at, kind, (int)(len > KLOG_LINE ? KLOG_LINE : len), text);
    if (n > (int)sizeof(line) - 1) {
        n = (int)sizeof(line) - 1;
        line[n - 1] = '\n';
    }
    ssize_t put = write(g_fd, line, (size_t)n);
    if (put > 0)
        g_size += put;
    g_dirty = 1;
    pthread_cond_broadcast(&g_cond);
}

static void add(const char *kind, const char *text, size_t len)
{
    pthread_mutex_lock(&g_lock);
    add_locked(kind, text, len);
    pthread_mutex_unlock(&g_lock);
}

static void on_log(const char *line)
{
    const char *text = strchr(line, ' ');
    text = text ? text + 1 : line;
    add("tools", text, strlen(text));
}

static void running_text(char *out, size_t cap)
{
    char ids[PLAT_MAX_TITLES][16];
    int n = plat_running_titles(ids, PLAT_MAX_TITLES);
    out[0] = 0;
    for (int i = 0; i < n; i++) {
        size_t used = strlen(out);
        snprintf(out + used, cap - used, "%s%s", i ? "," : "", ids[i]);
    }
    if (!n)
        str_copy(out, cap, "none");
}

static void beat(void)
{
    char games[PLAT_MAX_TITLES * 16], line[PLAT_MAX_TITLES * 16 + 96];
    int cpu = 0, soc = 0;
    running_text(games, sizeof(games));
    int n = snprintf(line, sizeof(line), "game=%s kstuff=%d", games, plat_kstuff_loaded());
    if (plat_temperature(&cpu, &soc) == 0)
        n += snprintf(line + n, sizeof(line) - (size_t)n, " cpu=%dC soc=%dC", cpu, soc);
    add("state", line, (size_t)n);
}

static void *sync_main(void *arg)
{
    (void)arg;
    int64_t next = 0;
    pthread_mutex_lock(&g_lock);
    while (g_run) {
        if (now_mono_ms() >= next) {
            int resting = g_resting;
            pthread_mutex_unlock(&g_lock);
            if (!resting)
                beat();
            next = now_mono_ms() + BEAT_MS;
            pthread_mutex_lock(&g_lock);
        }
        if (!g_dirty) {
            cond_wait_ms(&g_cond, &g_lock, 1000);
            continue;
        }
        g_dirty = 0;
        int fd = g_fd >= 0 ? dup(g_fd) : -1;
        pthread_mutex_unlock(&g_lock);
        if (fd >= 0) {
            fsync(fd);
            close(fd);
        }
        sleep_ms(SYNC_GAP_MS);
        pthread_mutex_lock(&g_lock);
    }
    pthread_mutex_unlock(&g_lock);
    return NULL;
}

static int running(void)
{
    pthread_mutex_lock(&g_lock);
    int on = g_run;
    pthread_mutex_unlock(&g_lock);
    return on;
}

static int resting(void)
{
    pthread_mutex_lock(&g_lock);
    int on = g_resting;
    pthread_mutex_unlock(&g_lock);
    return on;
}

static void rest_begin(void)
{
    pthread_mutex_lock(&g_lock);
    add_locked("state", "rest mode: recording paused", 27);
    g_resting = 1;
    if (g_fd >= 0) {
        fsync(g_fd);
        close(g_fd);
        g_fd = -1;
    }
    pthread_mutex_unlock(&g_lock);
}

static void rest_end(void)
{
    char path[PS5T_PATH_MAX];
    part_path(path, sizeof(path), ".log");
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW, 0600);
    if (fd < 0)
        return;
    pthread_mutex_lock(&g_lock);
    g_fd = fd;
    g_resting = 0;
    add_locked("state", "rest mode: recording again", 26);
    pthread_mutex_unlock(&g_lock);
}

static void rest_tick(rest_clock *t)
{
    int64_t mono = now_mono_ms(), wall = plat_wall_clock();
    int frozen = t->mono && (mono - t->mono > REST_FROZEN_MS || (wall - t->wall) * 1000 > REST_FROZEN_MS);
    t->mono = mono;
    t->wall = wall;
    if (!resting()) {
        t->until = 0;
        return;
    }
    if (!t->until)
        t->until = mono + REST_MAX_MS;
    if (frozen)
        t->until = mono + REST_SETTLE_MS;
    if (mono >= t->until)
        rest_end();
}

static int klog_server(void)
{
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(KLOG_SERVER_PORT);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd >= 0 && connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
        close(fd);
        fd = -1;
    }
    return fd;
}

static void klog_line(char *s, size_t n)
{
    s[n] = 0;
    size_t from = 0;
    if (n > 2 && s[0] == '<') {
        const char *end = memchr(s, '>', n < 6 ? n : 6);
        from = end ? (size_t)(end - s) + 1 : 0;
    }
    while (n > from && (s[n - 1] == '\r' || s[n - 1] == ' '))
        n--;
    for (size_t i = from; i < n; i++)
        if ((unsigned char)s[i] < 0x20)
            s[i] = ' ';
    if (n > from && !strstr(s + from, OWN_TAG))
        add("kernel", s + from, n - from);
    if (n > from && (strstr(s + from, REST_MARK) || strstr(s + from, SLEEP_MARK)) && !resting())
        rest_begin();
}

static void klog_follow(int fd, rest_clock *t)
{
    char buf[4096], line[KLOG_LINE + 1];
    size_t len = 0;
    while (running()) {
        rest_tick(t);
        struct pollfd p = {fd, POLLIN, 0};
        int rc = poll(&p, 1, 500);
        if (rc == 0 || (rc < 0 && errno == EINTR))
            continue;
        ssize_t r = rc < 0 ? -1 : read(fd, buf, sizeof(buf));
        if (r < 0 && (errno == EAGAIN || errno == EINTR))
            continue;
        if (r <= 0)
            break;
        for (ssize_t i = 0; i < r; i++) {
            if (buf[i] && buf[i] != '\n')
                line[len++] = buf[i];
            if (len == KLOG_LINE || buf[i] == '\n') {
                klog_line(line, len);
                len = 0;
            }
        }
    }
    klog_line(line, len);
}

static void *klog_main(void *arg)
{
    (void)arg;
    int told = 0;
    rest_clock t = {0, 0, 0};
    while (running()) {
        int fd = plat_klog_open();
        const char *from = "kernel log: device";
        if (fd < 0) {
            fd = klog_server();
            from = "kernel log: klogsrv";
        }
        if (fd >= 0) {
            told = 0;
            add("state", from, strlen(from));
            klog_follow(fd, &t);
            close(fd);
        } else if (!told) {
            told = 1;
            add("state", "kernel log: unavailable", 23);
        }
        for (int i = 0; i < KLOG_RETRY_MS / 250 && running(); i++) {
            sleep_ms(250);
            rest_tick(&t);
        }
    }
    return NULL;
}

static void facts(sbuf *b)
{
    char model[256], games[PLAT_MAX_TITLES * 16];
    int fw = plat_firmware();
    if (plat_console_model(model, sizeof(model)) != 0)
        str_copy(model, sizeof(model), "unknown");
    running_text(games, sizeof(games));
    sb_printf(b, "PS5-Tools %s\nmodel %s\nfirmware %x.%02x\nkstuff %s\nrunning %s\n", PS5T_VERSION, model, (unsigned)(fw >> 8), (unsigned)(fw & 0xff),
              plat_kstuff_loaded() ? "loaded" : "not loaded", games);
}

static int begin(void)
{
    char dir[PS5T_PATH_MAX - 64], path[PS5T_PATH_MAX];
    logs_dir(dir, sizeof(dir));
    if (fs_mkdirs(dir, 0700) != 0)
        return -1;
    prune(DEBUG_LOGS_KEPT - 1);
    pthread_mutex_lock(&g_lock);
    time_stamp(g_stamp, sizeof(g_stamp), now_unix());
    part_path(path, sizeof(path), ".log");
    g_fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW, 0600);
    g_size = 0;
    g_run = g_fd >= 0;
    g_resting = 0;
    pthread_mutex_unlock(&g_lock);
    if (g_fd < 0)
        return -1;
    sbuf b;
    sb_init(&b);
    facts(&b);
    for (char *s = b.p, *end; s && *s; s = end + 1) {
        end = strchr(s, '\n');
        add("state", s, (size_t)(end - s));
    }
    sb_free(&b);
    log_set_sink(on_log);
    int sync_ok = thread_spawn(&g_sync_thread, PS5T_STACK_SMALL, sync_main, NULL) == 0;
    int klog_ok = sync_ok && thread_spawn(&g_klog_thread, PS5T_STACK_SMALL, klog_main, NULL) == 0;
    if (klog_ok)
        return 0;
    log_set_sink(NULL);
    pthread_mutex_lock(&g_lock);
    g_run = 0;
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
    if (sync_ok)
        pthread_join(g_sync_thread, NULL);
    pthread_mutex_lock(&g_lock);
    close(g_fd);
    g_fd = -1;
    pthread_mutex_unlock(&g_lock);
    return -1;
}

static void end(void)
{
    if (!running())
        return;
    log_set_sink(NULL);
    pthread_mutex_lock(&g_lock);
    g_run = 0;
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
    pthread_join(g_sync_thread, NULL);
    pthread_join(g_klog_thread, NULL);
    pthread_mutex_lock(&g_lock);
    fsync(g_fd);
    close(g_fd);
    g_fd = -1;
    pthread_mutex_unlock(&g_lock);
}

void debuglog_apply(void)
{
    ps5t_config c;
    config_get(&c);
    pthread_mutex_lock(&g_switch);
    if (!g_cond_ok)
        g_cond_ok = cond_init_mono(&g_cond) == 0;
    if (!c.debug_log)
        end();
    else if (!running() && (!g_cond_ok || begin() != 0))
        log_msg("debug log: could not start");
    pthread_mutex_unlock(&g_switch);
}

void debuglog_stop(void)
{
    pthread_mutex_lock(&g_switch);
    end();
    pthread_mutex_unlock(&g_switch);
}

int debuglog_clear(void)
{
    ps5t_config c;
    config_get(&c);
    pthread_mutex_lock(&g_switch);
    pthread_mutex_lock(&g_export);
    int was = running();
    end();
    prune(0);
    int rc = was && c.debug_log ? begin() : 0;
    pthread_mutex_unlock(&g_export);
    pthread_mutex_unlock(&g_switch);
    changes_bump(CH_CONFIG);
    return rc;
}

static int own_address(char *out, size_t cap)
{
    struct sockaddr_in a;
    socklen_t len = sizeof(a);
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(9);
    a.sin_addr.s_addr = htonl(0xC0000201u);
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    int ok = fd >= 0 && connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0 && getsockname(fd, (struct sockaddr *)&a, &len) == 0 &&
             inet_ntop(AF_INET, &a.sin_addr, out, (socklen_t)cap);
    if (fd >= 0)
        close(fd);
    return ok ? 0 : -1;
}

void debuglog_json(sbuf *out)
{
    log_file v[FILES_MAX];
    int n = list_logs(v, FILES_MAX);
    char ip[INET_ADDRSTRLEN] = "";
    int64_t bytes = 0;
    int sessions = 0;
    ps5t_config c;
    config_get(&c);
    for (int i = 0; i < n; i++) {
        bytes += v[i].size;
        sessions += !i || strncmp(v[i].name, v[i - 1].name, 6 + STAMP_LEN) != 0;
    }
    if (own_address(ip, sizeof(ip)) != 0)
        ip[0] = 0;
    sb_printf(out, "{\"enabled\":%s,\"recording\":%s,\"count\":%d,\"keep\":%d,\"bytes\":%lld,\"url\":\"", c.debug_log ? "true" : "false",
              running() ? "true" : "false", sessions, DEBUG_LOGS_KEPT, (long long)bytes);
    if (ip[0])
        sb_printf(out, "http://%s:%d/#settings", ip, c.http_port);
    sb_puts(out, "\"}");
}

static int user_names(char (*out)[64], const char **names)
{
    plat_user u[PLAT_MAX_USERS];
    int nu = plat_list_users(u, PLAT_MAX_USERS), n = 0;
    for (int i = 0; i < nu; i++) {
        if (strlen(u[i].name) < 3)
            continue;
        str_copy(out[n], sizeof(out[n]), u[i].name);
        names[n] = out[n];
        n++;
    }
    return n;
}

static int scrub_file(const char *src, const char *dst, const char *const *names, int nnames)
{
    int in = fs_open_regular(src, O_RDONLY | O_NOFOLLOW, 0);
    if (in < 0)
        return -1;
    FILE *f = fdopen(in, "r");
    int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    char *line = malloc(8192);
    int rc = f && out >= 0 && line ? 0 : -1;
    size_t len = 0;
    sbuf b;
    sb_init(&b);
    for (int ch = 0; rc == 0 && ch != EOF;) {
        ch = getc(f);
        if (ch > 0 && ch != '\n')
            line[len++] = (char)ch;
        if (len && (ch <= 0 || ch == '\n' || len == 8192)) {
            scrub_text(&b, line, len, names, nnames);
            sb_putc(&b, '\n');
            len = 0;
        }
        if (b.len && (b.len > 65536 || ch == EOF)) {
            if (b.oom || write(out, b.p, b.len) != (ssize_t)b.len)
                rc = -1;
            sb_reset(&b);
        }
    }
    sb_free(&b);
    free(line);
    if (f)
        fclose(f);
    else
        close(in);
    if (out >= 0)
        close(out);
    return rc;
}

static int write_info(const char *path)
{
    ps5t_config c;
    config_get(&c);
    sbuf b;
    sb_init(&b);
    facts(&b);
    int cpu, soc;
    if (plat_temperature(&cpu, &soc) == 0)
        sb_printf(&b, "temperature cpu %d C soc %d C\n", cpu, soc);
    sb_printf(&b, "started %lld\nexported %lld\n", (long long)plat_boot_time(), (long long)now_unix());
    sb_printf(&b, "settings language=%s backups=%d every=%dmin auto_update=%d keep_awake=%d ftp=%d ssh=%d web_auth=%d remote=%d debug_log=%d\n", c.language,
              c.backup_enabled, c.backup_interval_min, c.auto_update, c.keep_awake, c.ftp_enabled, c.ssh_enabled, c.web_auth, c.remote_enabled, c.debug_log);
    sb_puts(&b, "autoload");
    for (int i = 0; i < c.autoload_count; i++)
        sb_printf(&b, " %s:%d", c.autoload[i].id, c.autoload[i].delay_ms);
    sb_puts(&b, "\nprocesses");
    plat_proc *p = calloc(128, sizeof(*p));
    int n = p ? plat_proc_list(p, 128) : 0;
    for (int i = 0; i < n; i++)
        sb_printf(&b, " %s", p[i].name);
    free(p);
    sb_putc(&b, '\n');
    int rc = b.oom ? -1 : fs_write_atomic(path, b.p, b.len, 0600);
    sb_free(&b);
    return rc;
}

static int gather(const char *dir, char (*names)[48], int max)
{
    char users[PLAT_MAX_USERS][64], path[PS5T_PATH_MAX], out[PS5T_PATH_MAX];
    const char *hide[PLAT_MAX_USERS];
    int nh = user_names(users, hide), n = 0;
    snprintf(out, sizeof(out), "%s/info.txt", dir);
    if (write_info(out) == 0)
        str_copy(names[n++], 48, "info.txt");
    static const char *const own[][2] = {{"ps5-tools.log", "ps5-tools.log"}, {"ps5-tools.log.1", "ps5-tools.old.log"}};
    for (int i = 0; i < 2; i++) {
        config_path(path, sizeof(path), own[i][0]);
        snprintf(out, sizeof(out), "%s/%s", dir, own[i][1]);
        if (scrub_file(path, out, hide, nh) == 0)
            str_copy(names[n++], 48, own[i][1]);
    }
    plat_boot_log_path(path, sizeof(path));
    snprintf(out, sizeof(out), "%s/starts.log", dir);
    if (scrub_file(path, out, hide, nh) == 0)
        str_copy(names[n++], 48, "starts.log");
    ps5t_path(path, sizeof(path), "%s", VSHLOG);
    snprintf(out, sizeof(out), "%s/console.log", dir);
    if (scrub_file(path, out, hide, nh) == 0)
        str_copy(names[n++], 48, "console.log");
    log_file v[FILES_MAX];
    int nv = list_logs(v, FILES_MAX);
    for (int i = 0; i < nv && n < max; i++) {
        log_path(path, sizeof(path), v[i].name);
        snprintf(out, sizeof(out), "%s/%s", dir, v[i].name);
        if (scrub_file(path, out, hide, nh) == 0)
            str_copy(names[n++], 48, v[i].name);
    }
    return n;
}

static void clean(const char *dir)
{
    DIR *d = opendir(dir);
    for (struct dirent *e; d && (e = readdir(d));) {
        char path[PS5T_PATH_MAX + 256];
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0)
            unlink(path);
    }
    if (d)
        closedir(d);
    rmdir(dir);
}

static void send_zip(http_ctx *c, const char *path)
{
    char at[32], extra[160], buf[16384];
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) != 0) {
        if (fd >= 0)
            close(fd);
        http_error(c, 500, "error.save_failed");
        return;
    }
    time_stamp(at, sizeof(at), now_unix());
    snprintf(extra, sizeof(extra), "Content-Disposition: attachment; filename=\"PS5-Tools-logs-%s.zip\"\r\nCache-Control: no-store\r\n", at);
    if (http_send_head(c, 200, "application/zip", st.st_size, extra) == 0)
        for (ssize_t r; (r = read(fd, buf, sizeof(buf))) > 0 && http_write(c, buf, (size_t)r) == 0;) {
        }
    close(fd);
}

void h_debug_export(http_ctx *c)
{
    char dir[PS5T_PATH_MAX - 64], zip[PS5T_PATH_MAX], names[FILES_MAX + 8][48], err[64] = "";
    const char *rels[FILES_MAX + 8];
    log_msg("debug log: packing the logs to share");
    pthread_mutex_lock(&g_export);
    config_path(dir, sizeof(dir), "logs-share");
    clean(dir);
    snprintf(zip, sizeof(zip), "%s/share.zip", dir);
    int rc = fs_mkdirs(dir, 0700);
    if (rc == 0 && !fs_space_ok(dir, 2ull * DEBUG_LOGS_KEPT * 2 * PART_MAX, 16u << 20)) {
        rc = -1;
        str_copy(err, sizeof(err), "error.no_space");
    }
    int n = rc == 0 ? gather(dir, names, FILES_MAX + 8) : 0;
    for (int i = 0; i < n; i++)
        rels[i] = names[i];
    if (rc == 0)
        rc = n ? arc_create(zip, "zip", dir, rels, n, NULL, err, sizeof(err)) : -1;
    if (rc == 0)
        send_zip(c, zip);
    else
        http_error(c, 500, err[0] ? err : "error.save_failed");
    clean(dir);
    pthread_mutex_unlock(&g_export);
}
