#include "ingame.h"
#include "platform.h"
#include "../core/util.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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

int64_t plat_game_age_ms(const plat_game *g)
{
    return now_unix() * 1000 - g->started;
}

static int game_target(void *ctx, ig_target *out)
{
    const plat_game *g = ctx;
    out->data = number(g->pid, "data");
    out->data_bytes = number(g->pid, "data_bytes");
    return out->data ? 0 : -1;
}

static uint64_t game_symbol(void *ctx, const char *library, const char *name)
{
    return library ? number(((plat_game *)ctx)->pid, name) : 0;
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
    return number(((plat_game *)ctx)->pid, "no_attach_yet") ? 1 : 0;
}

static int game_ready(void *ctx)
{
    return plat_game_alive(ctx);
}

static int game_answers(void *ctx)
{
    return number(((plat_game *)ctx)->pid, "no_answer") ? -1 : 0;
}

static void game_release(void *ctx)
{
    (void)ctx;
}

static uint64_t g_code;
static uint64_t g_holes[2];

static int game_map(void *ctx, size_t bytes, uint64_t *at)
{
    char path[PS5T_PATH_MAX];
    struct stat st;
    ps5t_path(path, sizeof(path), "/ingame/%d.mem", ((plat_game *)ctx)->pid);
    if (stat(path, &st) != 0)
        return -1;
    g_code = 0;
    *at = ((uint64_t)st.st_size + IG_PAGE - 1) & ~(uint64_t)(IG_PAGE - 1);
    return truncate(path, (off_t)(*at + bytes));
}

static int game_unmap(void *ctx, uint64_t at, size_t bytes)
{
    (void)ctx;
    g_holes[0] = g_holes[1];
    g_holes[1] = at;
    return at && bytes ? 0 : -1;
}

static int game_protection(void *ctx, uint64_t at, size_t bytes)
{
    (void)ctx;
    if (at == g_holes[0] || at == g_holes[1])
        return -1;
    return bytes && at == g_code ? 5 : 3;
}

static int game_protect(void *ctx, uint64_t at, size_t bytes, int prot)
{
    (void)ctx;
    if (prot == 5)
        g_code = at;
    return bytes ? 0 : -1;
}

static int game_step(void *ctx, uint64_t at, uint64_t *next, uint32_t *value)
{
    uint8_t code[IG_SELFTEST_BYTES];
    if (game_read(ctx, at, code, sizeof(code)) != 0 || code[0] != 0xb8)
        return -1;
    memcpy(value, code + 1, sizeof(*value));
    *next = at + sizeof(code);
    return 0;
}

void plat_game_ops(plat_game *g, ig_ops *out)
{
    *out = (ig_ops){
        .ctx = g,
        .target = game_target,
        .symbol = game_symbol,
        .read = game_read,
        .hold = game_hold,
        .ready = game_ready,
        .answers = game_answers,
        .release = game_release,
        .held_read = game_read,
        .held_write = game_write,
        .map = game_map,
        .unmap = game_unmap,
        .protection = game_protection,
        .protect = game_protect,
        .step = game_step,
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
