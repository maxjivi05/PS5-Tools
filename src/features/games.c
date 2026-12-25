#include "games.h"
#include "moves.h"
#include "savedata.h"
#include "../core/jobs.h"
#include "../core/fspolicy.h"
#include "../core/json.h"
#include "../core/log.h"
#include "../platform/platform.h"

#include <dirent.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define GAMES_MAX 1024
#define META_DIRS 5

typedef struct {
    const char *id;
    const char *apps;
    const char *patch;
    const char *mount;
    int external;
} game_place;

static const game_place PLACES[] = {
    {"internal", "/user/app", "/user/patch", "/user", 0},
    {"m2", "/mnt/ext1/user/app", "/mnt/ext1/user/patch", "/mnt/ext1", 1},
    {"usb", "/mnt/ext0/user/app", "/mnt/ext0/user/patch", "/mnt/ext0", 1},
};
#define NPLACES (int)(sizeof(PLACES) / sizeof(PLACES[0]))

typedef struct {
    char title[16];
    char name[128];
    int place;
    int ps4;
    int running;
    int mounted;
    int move;
    int64_t size;
} game_entry;

static uint16_t rd16(const unsigned char *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t rd32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

int games_sfo_find(const void *data, size_t len, const char *key, size_t *off, size_t *vlen)
{
    const unsigned char *b = data;
    if (len < 20 || memcmp(b, "\0PSF", 4) != 0)
        return -1;
    uint32_t keys = rd32(b + 8), vals = rd32(b + 12), n = rd32(b + 16);
    for (uint32_t i = 0; i < n; i++) {
        size_t e = 20 + (size_t)i * 16;
        if (e + 16 > len)
            break;
        size_t ko = (size_t)keys + rd16(b + e);
        uint32_t dlen = rd32(b + e + 4);
        size_t vo = (size_t)vals + rd32(b + e + 12);
        if (ko >= len || vo > len || dlen > len - vo)
            continue;
        if (strnlen((const char *)b + ko, len - ko) == len - ko || strcmp((const char *)b + ko, key) != 0)
            continue;
        *off = vo;
        *vlen = dlen;
        return 0;
    }
    return -1;
}

int games_sfo_string(const char *sfo_path, const char *key, char *out, size_t cap)
{
    char *data = NULL;
    size_t len = 0, vo, dlen;
    if (fs_read_all(sfo_path, &data, &len, 1 << 20) != 0)
        return -1;
    int rc = -1;
    if (games_sfo_find(data, len, key, &vo, &dlen) == 0) {
        size_t n2 = strnlen(data + vo, dlen);
        if (n2 > 0) {
            if (n2 >= cap)
                n2 = cap - 1;
            memcpy(out, data + vo, n2);
            out[n2] = 0;
            rc = 0;
        }
    }
    free(data);
    return rc;
}

int games_sfo_title(const char *sfo_path, char *out, size_t cap)
{
    return games_sfo_string(sfo_path, "TITLE", out, cap);
}

static int installed_place(const char *title)
{
    for (int i = 0; i < NPLACES; i++) {
        char path[PS5T_PATH_MAX];
        ps5t_path(path, sizeof(path), "%s/%s", PLACES[i].apps, title);
        if (fs_is_dir(path))
            return i;
    }
    return -1;
}

static int place_mounted(int i)
{
    if (!PLACES[i].external)
        return 1;
    char path[PS5T_PATH_MAX];
    ps5t_path(path, sizeof(path), "%s/user", PLACES[i].mount);
    return fsp_drive_mounted(PLACES[i].mount) && fs_is_dir(path);
}

static int app_mounted(const char *app)
{
#ifdef __PROSPERO__
    return fs_is_mount_point(app);
#else
    char mark[PS5T_PATH_MAX];
    snprintf(mark, sizeof(mark), "%s/.mounted", app);
    return fs_is_file(mark);
#endif
}

static int meta_dirs(const char *title, int place, char (*dirs)[PS5T_PATH_MAX])
{
    const char *drive = place >= 0 && PLACES[place].external ? PLACES[place].mount : "";
    int nd = 0;
    ps5t_path(dirs[nd++], PS5T_PATH_MAX, "/system_data/priv/appmeta/%s", title);
    if (drive[0])
        ps5t_path(dirs[nd++], PS5T_PATH_MAX, "%s/user/appmeta/%s", drive, title);
    ps5t_path(dirs[nd++], PS5T_PATH_MAX, "/user/appmeta/%s", title);
    ps5t_path(dirs[nd++], PS5T_PATH_MAX, "/user/appmeta/external/%s", title);
    if (place >= 0)
        ps5t_path(dirs[nd++], PS5T_PATH_MAX, "%s/%s/sce_sys", PLACES[place].apps, title);
    return nd;
}

static int param_version(const char *path, char *out, size_t cap)
{
    char *text = NULL;
    size_t len = 0;
    if (fs_read_all(path, &text, &len, 4 << 20) != 0)
        return -1;
    jval *o = json_parse(text, len);
    free(text);
    str_copy(out, cap, json_str(o, "contentVersion", ""));
    json_free(o);
    return out[0] ? 0 : -1;
}

int games_version(const char *title, char *out, size_t cap)
{
    char dirs[META_DIRS + 1][PS5T_PATH_MAX], path[PS5T_PATH_MAX];
    ps5t_path(dirs[0], PS5T_PATH_MAX, "/system_ex/app/%s/sce_sys", title);
    int nd = 1 + meta_dirs(title, installed_place(title), dirs + 1);
    out[0] = 0;
    for (int i = 0; i < nd; i++)
        if (snprintf(path, sizeof(path), "%s/param.json", dirs[i]) < (int)sizeof(path) && param_version(path, out, cap) == 0)
            return 0;
    return -1;
}

static int game_name(const char *title, int place, char *out, size_t cap, int *ps4)
{
    char dirs[META_DIRS][PS5T_PATH_MAX];
    int nd = meta_dirs(title, place, dirs);
    str_copy(out, cap, title);
    char path[PS5T_PATH_MAX];
    for (int i = 0; i < nd; i++) {
        snprintf(path, sizeof(path), "%s/param.json", dirs[i]);
        if (titles_name_at(path, out, cap) == 0) {
            *ps4 = 0;
            return 0;
        }
    }
    for (int i = 0; i < nd; i++) {
        snprintf(path, sizeof(path), "%s/param.sfo", dirs[i]);
        if (games_sfo_title(path, out, cap) == 0) {
            *ps4 = 1;
            return 0;
        }
    }
    *ps4 = strncmp(title, "CUSA", 4) == 0;
    return -1;
}

static int cmp_game(const void *a, const void *b)
{
    const game_entry *x = a, *y = b;
    int c = strcasecmp(x->name, y->name);
    return c ? c : strcmp(x->title, y->title);
}

static int collect(game_entry *games, int max)
{
    int n = 0;
    for (int p = 0; p < NPLACES && n < max; p++) {
        if (!place_mounted(p))
            continue;
        char dir[PS5T_PATH_MAX];
        ps5t_path(dir, sizeof(dir), "%s", PLACES[p].apps);
        DIR *d = opendir(dir);
        if (!d)
            continue;
        struct dirent *e;
        while ((e = readdir(d)) != NULL && n < max) {
            if (!is_title_id(e->d_name) || strncmp(e->d_name, "NPXS", 4) == 0)
                continue;
            int dup = 0;
            for (int i = 0; i < n && !dup; i++)
                dup = strcmp(games[i].title, e->d_name) == 0;
            if (dup)
                continue;
            game_entry *g = &games[n++];
            memset(g, 0, sizeof(*g));
            str_copy(g->title, sizeof(g->title), e->d_name);
            g->place = p;
        }
        closedir(d);
    }
    return n;
}

int games_titles(char (*ids)[16], int max)
{
    game_entry *games = malloc(sizeof(game_entry) * GAMES_MAX);
    int n = games ? collect(games, GAMES_MAX) : 0;
    if (n > max)
        n = max;
    for (int i = 0; i < n; i++)
        str_copy(ids[i], 16, games[i].title);
    free(games);
    return n;
}

int games_installed(const char *title)
{
    int place = installed_place(title);
    return place >= 0 && place_mounted(place);
}

static int scan_job(job *j, void *argp, sbuf *res, char *err, size_t cap)
{
    (void)argp;
    game_entry *games = malloc(sizeof(game_entry) * GAMES_MAX);
    if (!games) {
        str_copy(err, cap, "error.out_of_memory");
        return -1;
    }
    int n = collect(games, GAMES_MAX);
    for (int i = 0; i < n; i++) {
        if (job_cancelled(j)) {
            free(games);
            str_copy(err, cap, "error.cancelled");
            return -1;
        }
        game_entry *g = &games[i];
        game_name(g->title, g->place, g->name, sizeof(g->name), &g->ps4);
        job_progress(j, i * 100 / n, "job.scanning", g->name);
        char path[PS5T_PATH_MAX];
        ps5t_path(path, sizeof(path), "%s/%s", PLACES[g->place].apps, g->title);
        g->mounted = app_mounted(path);
        g->size = (int64_t)fs_tree_bytes(path);
        ps5t_path(path, sizeof(path), "%s/%s", PLACES[g->place].patch, g->title);
        g->size += (int64_t)fs_tree_bytes(path);
        char source[PS5T_PATH_MAX];
        ps5t_path(path, sizeof(path), "%s/%s", PLACES[g->place].apps, g->title);
        g->move = moves_kind(g->title, path, source, sizeof(source));
        if (g->move == MOVE_FOLDER)
            g->size += (int64_t)fs_tree_bytes(source);
        else if (g->move == MOVE_IMAGE)
            g->size += fs_size(source);
        g->running = plat_title_running(g->title);
    }
    qsort(games, (size_t)n, sizeof(game_entry), cmp_game);
    sb_puts(res, "{\"storage\":[");
    int first = 1;
    for (int p = 0; p < NPLACES; p++) {
        if (!place_mounted(p))
            continue;
        char mount[PS5T_PATH_MAX];
        ps5t_path(mount, sizeof(mount), "%s", PLACES[p].mount);
        int64_t total = fs_total_bytes(mount), avail = fs_avail_bytes(mount);
        if (total < 0 || avail < 0)
            total = avail = 0;
        if (!first)
            sb_putc(res, ',');
        first = 0;
        sb_puts(res, "{\"id\":");
        sb_json_str(res, PLACES[p].id);
        sb_printf(res, ",\"total\":%lld,\"free\":%lld}", (long long)total, (long long)avail);
    }
    sb_puts(res, "],\"games\":[");
    for (int i = 0; i < n; i++) {
        game_entry *g = &games[i];
        if (i)
            sb_putc(res, ',');
        sb_puts(res, "{\"title\":");
        sb_json_str(res, g->title);
        sb_puts(res, ",\"name\":");
        sb_json_str(res, g->name);
        sb_puts(res, ",\"place\":");
        sb_json_str(res, PLACES[g->place].id);
        sb_printf(res, ",\"ps4\":%s,\"running\":%s,\"mounted\":%s,\"move\":\"%s\",\"size\":%lld}", g->ps4 ? "true" : "false",
                  g->running ? "true" : "false", g->mounted ? "true" : "false", moves_kind_name(g->move), (long long)g->size);
    }
    sb_puts(res, "]}");
    free(games);
    if (res->oom) {
        str_copy(err, cap, "error.out_of_memory");
        return -1;
    }
    return 0;
}

int games_locate(const char *title, char *app, size_t acap, char *name, size_t ncap, int *ps4, int *mounted)
{
    int place = installed_place(title);
    game_name(title, place, name, ncap, ps4);
    if (place < 0)
        return -1;
    ps5t_path(app, acap, "%s/%s", PLACES[place].apps, title);
    *mounted = app_mounted(app);
    return 0;
}

const char *games_remove(const char *title)
{
    int rc = plat_uninstall_app(title);
    if (rc != 0) {
        log_msg("uninstall %s failed: 0x%08x", title, (unsigned)rc);
        return rc == PLAT_ERR_BUSY ? "error.uninstall_busy" : rc == PLAT_ERR_INIT_TIMEOUT || rc == PLAT_ERR_CALL_TIMEOUT ? "error.uninstall_timeout" : "error.uninstall_failed";
    }
    for (int i = 0; i < 40; i++) {
        if (installed_place(title) < 0)
            return NULL;
        usleep(250 * 1000);
    }
    log_msg("uninstall %s reported success but the game is still installed", title);
    return "error.uninstall_failed";
}

static int uninstall_job(job *j, void *argp, sbuf *res, char *err, size_t cap)
{
    const char *title = argp;
    char name[128], app[PS5T_PATH_MAX];
    int ps4 = 0, mounted = 0;
    int found = games_locate(title, app, sizeof(app), name, sizeof(name), &ps4, &mounted) == 0;
    job_progress(j, -1, "job.uninstalling", name);
    const char *bad = !found                       ? "error.not_found"
                      : mounted                    ? "error.game_mounted"
                      : plat_title_running(title)  ? "error.title_running"
                      : job_cancelled(j)           ? "error.cancelled"
                                                   : games_remove(title);
    if (bad) {
        str_copy(err, cap, bad);
        return -1;
    }
    log_msg("uninstalled %s (%s)", title, name);
    sb_puts(res, "{\"ok\":true,\"removed\":true}");
    return 0;
}

int games_scan_submit(void)
{
    return jobs_submit("games.scan", LANE_LOCAL, scan_job, NULL, NULL);
}

int games_uninstall_submit(const char *title)
{
    if (!is_title_id(title) || strncmp(title, "NPXS", 4) == 0)
        return -2;
    char *a = strdup(title);
    if (!a)
        return -1;
    return jobs_submit_key("games.uninstall", title, LANE_LOCAL, uninstall_job, a, free);
}
