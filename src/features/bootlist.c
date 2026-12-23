#include "bootlist.h"
#include "payloads.h"
#include "../core/config.h"
#include "../core/sha256.h"

#include <stdlib.h>
#include <string.h>

void bootlist_path(const char *dir, char *out, size_t cap)
{
    ps5t_path(out, cap, "%s/autoload.txt", dir);
}

int bootlist_read(const char *dir, char **text, size_t *len)
{
    char path[PS5T_PATH_MAX];
    bootlist_path(dir, path, sizeof(path));
    return fs_read_all(path, text, len, 65536);
}

int bootlist_write(const char *dir, const char *text, size_t len, int ours)
{
    char path[PS5T_PATH_MAX];
    bootlist_path(dir, path, sizeof(path));
    if (fs_write_atomic(path, text, len, 0644) != 0)
        return -1;
    if (!ours)
        return 0;
    config_path(path, sizeof(path), "autoload-managed.txt");
    return fs_write_atomic(path, text, len, 0644);
}

int bootlist_drop(const char *dir, const char *line, char *err, size_t cap)
{
    char path[PS5T_PATH_MAX], *text = NULL;
    size_t len = 0;
    bootlist_path(dir, path, sizeof(path));
    int ours = autoload_is_ours(path);
    if (autoload_remove_from(dir, line, err, cap) != 0)
        return -1;
    int rc = !ours ? 0 : bootlist_read(dir, &text, &len) == 0 ? bootlist_write(dir, text, len, 1) : -1;
    free(text);
    if (rc != 0)
        str_copy(err, cap, "error.io");
    return rc;
}

void bootlist_file(const bootlist_entry *e, char *out, size_t cap)
{
    if (e->line[0] == '/')
        ps5t_path(out, cap, "%s", e->line);
    else
        ps5t_path(out, cap, "%s/%s", e->dir, e->line);
}

static int read_line(const char *dir, const char *p, size_t len, bootlist_entry *e)
{
    while (len && (*p == ' ' || *p == '\t')) {
        p++;
        len--;
    }
    while (len && (p[len - 1] == '\r' || p[len - 1] == ' ' || p[len - 1] == '\t'))
        len--;
    if (!len || len >= sizeof(e->line) || strchr("!#@", *p))
        return 0;
    memset(e, 0, sizeof(*e));
    str_copy(e->dir, sizeof(e->dir), dir);
    memcpy(e->line, p, len);
    const char *base = strrchr(e->line, '/');
    e->kernel = payloads_kernel_file(base ? base + 1 : e->line);
    char path[PS5T_PATH_MAX];
    bootlist_file(e, path, sizeof(path));
    if (e->kernel && fs_is_file(path) && sha256_file_hex(path, e->sha) != 0)
        e->sha[0] = 0;
    return 1;
}

int bootlist_entries(bootlist_entry *out, int max)
{
    char (*dirs)[PS5T_PATH_MAX] = calloc(BOOTLIST_MAX, sizeof(*dirs));
    int nd = dirs ? autoload_dirs(dirs, BOOTLIST_MAX) : 0;
    int n = 0;
    for (int i = 0; i < nd; i++) {
        char *text = NULL;
        size_t len = 0;
        if (bootlist_read(dirs[i], &text, &len) != 0)
            continue;
        for (const char *p = text; p && *p && n < max;) {
            const char *end = strchr(p, '\n');
            n += read_line(dirs[i], p, end ? (size_t)(end - p) : strlen(p), &out[n]);
            p = end ? end + 1 : NULL;
        }
        free(text);
    }
    free(dirs);
    return n;
}

int bootlist_has_sha(const char *sha)
{
    bootlist_entry *e = calloc(BOOTLIST_MAX * 4, sizeof(*e));
    int n = e && sha[0] ? bootlist_entries(e, BOOTLIST_MAX * 4) : 0;
    int found = 0;
    for (int i = 0; i < n; i++)
        found |= strcmp(e[i].sha, sha) == 0;
    free(e);
    return found;
}
