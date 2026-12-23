#include "ingame.h"
#include "platform.h"
#include "../core/log.h"
#include "../core/util.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define LINE_MAX_BYTES 128

static int note(int pid, const char *key, char *out, size_t cap)
{
    char path[PS5T_PATH_MAX], *text = NULL, *keep = NULL;
    size_t len = 0, n = strlen(key);
    int rc = -1;
    ps5t_path(path, sizeof(path), "/ingame/%d.txt", pid);
    if (fs_read_all(path, &text, &len, 1 << 16) != 0)
        return -1;
    for (char *line = strtok_r(text, "\n", &keep); line && rc != 0; line = strtok_r(NULL, "\n", &keep))
        if (strncmp(line, key, n) == 0 && line[n] == ' ') {
            str_copy(out, cap, line + n + 1);
            rc = 0;
        }
    free(text);
    return rc;
}

static uint64_t number(int pid, const char *key)
{
    char v[LINE_MAX_BYTES];
    return note(pid, key, v, sizeof(v)) == 0 ? strtoull(v, NULL, 0) : 0;
}

static int transfer(const plat_game *g, uint64_t at, void *buf, size_t bytes, int to_game)
{
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), "/ingame/%d.mem", g->pid);
    int fd = open(path, to_game ? O_WRONLY : O_RDONLY);
    if (fd < 0)
        return -1;
    ssize_t n = to_game ? pwrite(fd, buf, bytes, (off_t)at) : pread(fd, buf, bytes, (off_t)at);
    close(fd);
    return n == (ssize_t)bytes ? 0 : -1;
}

int plat_game_find(const char *title_id, plat_game *out)
{
    plat_proc procs[64];
    char title[LINE_MAX_BYTES];
    int n = plat_proc_list(procs, 64);
    for (int i = 0; i < n; i++)
        if (note(procs[i].pid, "title", title, sizeof(title)) == 0 && strcmp(title, title_id) == 0) {
            out->pid = procs[i].pid;
            out->started = (int64_t)number(procs[i].pid, "started");
            return 0;
        }
    return -1;
}

int plat_game_alive(const plat_game *g)
{
    plat_proc procs[64];
    int n = plat_proc_list(procs, 64);
    for (int i = 0; i < n; i++)
        if (procs[i].pid == g->pid)
            return (int64_t)number(g->pid, "started") == g->started;
    return 0;
}

int plat_game_halted(const plat_game *g)
{
    return !plat_game_alive(g) || number(g->pid, "halted");
}

int64_t plat_game_age_ms(const plat_game *g)
{
    return now_unix() * 1000 - g->started;
}

static int game_survey(void *ctx, ig_target *out, ig_wish *wishes, int count)
{
    const plat_game *g = ctx;
    uint64_t data = number(g->pid, "data"), bytes = number(g->pid, "data_bytes");
    *out = (ig_target){number(g->pid, "code"), number(g->pid, "code_bytes"), data, bytes / 2, data + bytes / 2, bytes / 2};
    for (int i = 0; i < count; i++)
        wishes[i].at = number(g->pid, wishes[i].name);
    return data ? 0 : -1;
}

static int game_read(void *ctx, uint64_t at, void *buf, size_t bytes)
{
    return transfer(ctx, at, buf, bytes, 0);
}

int plat_game_write(const plat_game *g, uint64_t at, const void *buf, size_t bytes)
{
    return transfer(g, at, (void *)(uintptr_t)buf, bytes, 1);
}

static int game_write(void *ctx, uint64_t at, const void *buf, size_t bytes)
{
    return plat_game_write(ctx, at, buf, bytes);
}

static int game_hold(void *ctx)
{
    return number(((plat_game *)ctx)->pid, "no_stop_yet") ? 1 : 0;
}

static int game_ready(void *ctx)
{
    return plat_game_alive(ctx);
}

static void game_release(void *ctx)
{
    (void)ctx;
}

int plat_game_wake(const plat_game *g)
{
    return plat_game_alive(g) ? 0 : -1;
}

void plat_game_pulse(const plat_game *g, char *out, size_t cap)
{
    str_copy(out, cap, plat_game_alive(g) ? "running" : "gone");
}

static uint64_t g_runnable;

static int game_protection(void *ctx, uint64_t at, size_t bytes)
{
    const plat_game *g = ctx;
    uint64_t code = number(g->pid, "code"), data = number(g->pid, "module_data"), module = number(g->pid, "module");
    if (!bytes)
        return -1;
    if (at >= code && at < code + number(g->pid, "code_bytes"))
        return 4;
    if (module && at >= module && at < module + number(g->pid, "module_code"))
        return at == g_runnable ? 7 : 3;
    if (data && at >= data && at < data + number(g->pid, "module_data_bytes"))
        return 3;
    return at < number(g->pid, "data") + number(g->pid, "data_bytes") ? 3 : -1;
}

static uint64_t game_vacant(void *ctx, uint64_t from, uint64_t limit, size_t bytes)
{
    return bytes && bytes <= limit && from <= limit - bytes && game_protection(ctx, from, IG_PAGE) < 0 ? from : 0;
}

static int game_protect(void *ctx, uint64_t at, size_t bytes, int prot)
{
    int pid = ((plat_game *)ctx)->pid;
    if (at != number(pid, "module") || bytes != number(pid, "module_code"))
        return -1;
    g_runnable = prot == 7 ? at : 0;
    return 0;
}

static int64_t game_now(void *ctx)
{
    (void)ctx;
    return now_mono_ms() * 1000;
}

static void game_nap(void *ctx, int us)
{
    (void)ctx;
    usleep((useconds_t)us);
}

static void game_say(void *ctx, const char *text)
{
    log_msg("ingame: pid %d %s", ((plat_game *)ctx)->pid, text);
}

void plat_game_ops(plat_game *g, ig_ops *out)
{
    *out = (ig_ops){
        .ctx = g,
        .survey = game_survey,
        .read = game_read,
        .write = game_write,
        .hold = game_hold,
        .ready = game_ready,
        .release = game_release,
        .protection = game_protection,
        .vacant = game_vacant,
        .protect = game_protect,
        .now_us = game_now,
        .nap = game_nap,
        .say = game_say,
    };
}

uint64_t plat_tsc_hz(void)
{
    return 1000000000;
}

void plat_sensors(ig_sensors *out)
{
    *out = (ig_sensors){41, 62, 57, 2230, 160, 35};
}
