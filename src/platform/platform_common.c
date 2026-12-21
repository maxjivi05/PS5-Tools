#include "platform.h"
#include "../core/json.h"
#include "../core/log.h"
#include "../core/util.h"

#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BOOT_SLACK_S 10

int plat_user_name_lookup(uint32_t id, char *out, size_t cap);

static int cmp_user(const void *a, const void *b)
{
    const plat_user *x = a, *y = b;
    return strcmp(x->hex, y->hex);
}

int plat_list_users(plat_user *out, int max)
{
    char home[PS5T_PATH_MAX];
    ps5t_path(home, sizeof(home), "/user/home");
    DIR *d = opendir(home);
    if (!d)
        return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && n < max) {
        size_t len = strlen(e->d_name);
        if (len == 0 || len > 8)
            continue;
        char *end = NULL;
        unsigned long id = strtoul(e->d_name, &end, 16);
        if (!end || *end || id == 0)
            continue;
        char full[PS5T_PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", home, e->d_name);
        if (!fs_is_dir(full))
            continue;
        plat_user *u = &out[n++];
        memset(u, 0, sizeof(*u));
        u->id = (uint32_t)id;
        str_copy(u->hex, sizeof(u->hex), e->d_name);
        if (plat_user_name_lookup(u->id, u->name, sizeof(u->name)) != 0 || !u->name[0])
            str_copy(u->name, sizeof(u->name), u->hex);
    }
    closedir(d);
    qsort(out, (size_t)n, sizeof(plat_user), cmp_user);
    return n;
}

static int browser_owner(const char *shell, struct stat *owner)
{
    static const char *const probes[] = {"local", "NKCookie.jar.db", "resourceloadstatistics"};
    char path[PS5T_PATH_MAX];
    for (size_t i = 0; i < sizeof(probes) / sizeof(probes[0]); i++) {
        snprintf(path, sizeof(path), "%s/%s", shell, probes[i]);
        if (lstat(path, owner) == 0 && !S_ISLNK(owner->st_mode) && owner->st_uid != 0)
            return 0;
    }
    return -1;
}

int plat_browser_cache_repair(void)
{
    static const char *const files[] = {"ApplicationCache.db", "ApplicationCache.db-wal", "ApplicationCache.db-shm", "ApplicationCache.db-journal"};
    plat_user users[16];
    int n = plat_list_users(users, 16);
    int fixed = 0;
    for (int u = 0; u < n; u++) {
        char shell[PS5T_PATH_MAX];
        char home[PS5T_PATH_MAX];
        ps5t_path(home, sizeof(home), "/user/home");
        snprintf(shell, sizeof(shell), "%s/%s/webkit/shell", home, users[u].hex);
        struct stat owner;
        if (browser_owner(shell, &owner) != 0)
            continue;
        for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
            char path[PS5T_PATH_MAX];
            snprintf(path, sizeof(path), "%s/appcache/%s", shell, files[i]);
            struct stat st;
            if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode) || (st.st_uid == owner.st_uid && st.st_gid == owner.st_gid))
                continue;
            if (lchown(path, owner.st_uid, owner.st_gid) == 0) {
                log_msg("tile: gave browser storage %s/%s back to the browser (uid %u)", users[u].hex, files[i], (unsigned)owner.st_uid);
                fixed++;
            } else {
                log_msg("tile: could not repair browser storage %s/%s (errno %d)", users[u].hex, files[i], errno);
            }
        }
    }
    return fixed;
}

int plat_running_titles(char (*ids)[16], int max)
{
    char dir[PS5T_PATH_MAX];
    ps5t_path(dir, sizeof(dir), "/mnt/sandbox");
    DIR *d = opendir(dir);
    if (!d)
        return -1;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && n < max) {
        char tid[16];
        if (strlen(e->d_name) < 9)
            continue;
        memcpy(tid, e->d_name, 9);
        tid[9] = 0;
        if (!is_title_id(tid) || strncmp(tid, "NPXS", 4) == 0)
            continue;
        if (e->d_name[9] != 0 && e->d_name[9] != '_')
            continue;
        int dup = 0;
        for (int i = 0; i < n; i++)
            if (strcmp(ids[i], tid) == 0)
                dup = 1;
        if (!dup)
            str_copy(ids[n++], 16, tid);
    }
    closedir(d);
    return n;
}

int plat_title_running(const char *title_id)
{
    char ids[PLAT_MAX_TITLES][16];
    int n = plat_running_titles(ids, PLAT_MAX_TITLES);
    if (n < 0 || n >= PLAT_MAX_TITLES)
        return 1;
    for (int i = 0; i < n; i++)
        if (strcmp(ids[i], title_id) == 0)
            return 1;
    return 0;
}

static int dir_populated(const char *path)
{
    DIR *d = opendir(path);
    if (!d)
        return 1;
    int found = 0;
    struct dirent *e;
    while (!found && (e = readdir(d)) != NULL)
        found = strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0;
    closedir(d);
    return found;
}

int plat_title_sandbox(const char *title_id, char *out, size_t cap)
{
    char dir[PS5T_PATH_MAX], path[PS5T_PATH_MAX];
    ps5t_path(dir, sizeof(dir), "/mnt/sandbox");
    out[0] = 0;
    DIR *d = opendir(dir);
    if (!d)
        return -1;
    size_t n = strlen(title_id);
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strncmp(e->d_name, title_id, n) != 0 || (e->d_name[n] != 0 && e->d_name[n] != '_'))
            continue;
        if (snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) < (int)sizeof(path) && dir_populated(path) && strcmp(path, out) > 0)
            str_copy(out, cap, path);
    }
    closedir(d);
    return out[0] != 0;
}

int plat_same_boot(int64_t a, int64_t b)
{
    return a > 0 && b > 0 && (a > b ? a - b : b - a) <= BOOT_SLACK_S;
}

extern const unsigned char ps5t_icon0[];
extern const size_t ps5t_icon0_len;

static pthread_mutex_t g_tile_lock = PTHREAD_MUTEX_INITIALIZER;

static void tile_param(sbuf *b)
{
    sb_printf(b,
              "{\n    \"titleId\": \"%s\",\n    \"applicationCategoryType\": 65536,\n    \"deeplinkUri\": \"http://127.0.0.1:%d/app/index.html\",\n"
              "    \"localizedParameters\": {\n        \"defaultLanguage\": \"en-US\",\n        \"en-US\": {\n"
              "            \"titleName\": \"PS5-Tools\"\n        }\n    }\n}\n",
              PLAT_TILE_ID, plat_launcher_port());
}

static void tile_paths(char *dir, char *sys, char *param, char *icon)
{
    ps5t_path(dir, PS5T_PATH_MAX, "/user/app/%s", PLAT_TILE_ID);
    ps5t_path(sys, PS5T_PATH_MAX, "/user/app/%s/sce_sys", PLAT_TILE_ID);
    ps5t_path(param, PS5T_PATH_MAX, "/user/app/%s/sce_sys/param.json", PLAT_TILE_ID);
    ps5t_path(icon, PS5T_PATH_MAX, "/user/app/%s/sce_sys/icon0.png", PLAT_TILE_ID);
}

static int tile_dir(const char *path)
{
    struct stat st;
    if (lstat(path, &st) != 0) {
        if (errno != ENOENT || (mkdir(path, 0755) != 0 && errno != EEXIST) || lstat(path, &st) != 0)
            return -1;
    }
    return S_ISDIR(st.st_mode) ? 0 : -1;
}

static int tile_same(const char *path, const void *want, size_t len)
{
    char *have = NULL;
    size_t n = 0;
    if (!fs_is_file(path) || fs_read_all(path, &have, &n, len + 1) != 0) {
        free(have);
        return 0;
    }
    int same = n == len && memcmp(have, want, len) == 0;
    free(have);
    return same;
}

static int tile_installed(const char *param)
{
    char *text = NULL;
    size_t n = 0;
    if (!fs_is_file(param) || fs_read_all(param, &text, &n, 65536) != 0) {
        free(text);
        return 0;
    }
    jval *o = json_parse(text, n);
    int ok = o && strcmp(json_str(o, "titleId", ""), PLAT_TILE_ID) == 0;
    json_free(o);
    free(text);
    return ok;
}

static void tile_clear(const char *dir, const char *sys, const char *param, const char *icon)
{
    if (fs_is_file(param))
        unlink(param);
    if (fs_is_file(icon))
        unlink(icon);
    if (fs_is_dir(sys))
        rmdir(sys);
    if (fs_is_dir(dir))
        rmdir(dir);
}

int plat_tile_status(int *installed, int *current)
{
    char dir[PS5T_PATH_MAX], sys[PS5T_PATH_MAX], param[PS5T_PATH_MAX], icon[PS5T_PATH_MAX];
    tile_paths(dir, sys, param, icon);
    sbuf want;
    sb_init(&want);
    tile_param(&want);
    pthread_mutex_lock(&g_tile_lock);
    *installed = tile_installed(param);
    *current = *installed && !want.oom && tile_same(param, want.p, want.len) && tile_same(icon, ps5t_icon0, ps5t_icon0_len);
    pthread_mutex_unlock(&g_tile_lock);
    int rc = want.oom ? -1 : 0;
    sb_free(&want);
    return rc;
}

int plat_tile_install(void)
{
    char app[PS5T_PATH_MAX], dir[PS5T_PATH_MAX], sys[PS5T_PATH_MAX], param[PS5T_PATH_MAX], icon[PS5T_PATH_MAX];
    ps5t_path(app, sizeof(app), "/user/app");
    tile_paths(dir, sys, param, icon);
    sbuf want;
    sb_init(&want);
    tile_param(&want);
    if (want.oom) {
        sb_free(&want);
        return PLAT_ERR_IO;
    }
    pthread_mutex_lock(&g_tile_lock);
    int was = tile_installed(param);
    int rc = 0;
    if (tile_dir(app) != 0 || tile_dir(dir) != 0 || tile_dir(sys) != 0 || fs_write_atomic(param, want.p, want.len, 0644) != 0 ||
        fs_write_atomic(icon, ps5t_icon0, ps5t_icon0_len, 0644) != 0)
        rc = PLAT_ERR_IO;
    if (rc == 0)
        rc = plat_tile_register(PLAT_TILE_ID);
    if (rc != 0 && !was)
        tile_clear(dir, sys, param, icon);
    pthread_mutex_unlock(&g_tile_lock);
    sb_free(&want);
    return rc;
}

int plat_tile_remove(void)
{
    char dir[PS5T_PATH_MAX], sys[PS5T_PATH_MAX], param[PS5T_PATH_MAX], icon[PS5T_PATH_MAX];
    tile_paths(dir, sys, param, icon);
    pthread_mutex_lock(&g_tile_lock);
    int rc = 0;
    if (tile_installed(param) || fs_is_dir(dir)) {
        rc = plat_tile_unregister(PLAT_TILE_ID);
        if (rc == 0) {
            tile_clear(dir, sys, param, icon);
            if (tile_installed(param))
                rc = PLAT_ERR_IO;
        }
    }
    pthread_mutex_unlock(&g_tile_lock);
    return rc;
}
