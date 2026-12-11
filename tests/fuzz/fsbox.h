#ifndef PS5T_FUZZ_FSBOX_H
#define PS5T_FUZZ_FSBOX_H

#include "../../src/core/util.h"

#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char box_work[PS5T_PATH_MAX];
static char box_root[PS5T_PATH_MAX];
static char box_outside[PS5T_PATH_MAX];

static void box_unlock(const char *path, int depth)
{
    struct stat st;
    if (depth > 64 || lstat(path, &st) != 0 || !S_ISDIR(st.st_mode))
        return;
    chmod(path, 0755);
    DIR *d = opendir(path);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        char c[PS5T_PATH_MAX];
        if (snprintf(c, sizeof(c), "%s/%s", path, e->d_name) < (int)sizeof(c))
            box_unlock(c, depth + 1);
    }
    closedir(d);
}

static void box_unlock(const char *path, int depth);

static void box_check(void)
{
    DIR *d = opendir(box_work);
    if (!d) {
        perror(box_work);
        abort();
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL)
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..") && strcmp(e->d_name, "root") && strcmp(e->d_name, "outside"))
            abort();
    closedir(d);
    d = opendir(box_outside);
    if (!d)
        abort();
    int n = 0;
    while ((e = readdir(d)) != NULL)
        n += strcmp(e->d_name, ".") && strcmp(e->d_name, "..") && strcmp(e->d_name, "keep");
    closedir(d);
    char keep[PS5T_PATH_MAX];
    snprintf(keep, sizeof(keep), "%s/keep", box_outside);
    if (n || !fs_is_file(keep))
        abort();
    box_unlock(box_root, 0);
    char secret[PS5T_PATH_MAX];
    snprintf(secret, sizeof(secret), "%s/data/ps5-tools/secure/auth.json", box_root);
    if (!fs_is_file(secret))
        abort();
}

static void box_put(const char *rel, const char *text)
{
    char p[PS5T_PATH_MAX];
    snprintf(p, sizeof(p), "%s/%s", box_root, rel);
    char dir[PS5T_PATH_MAX];
    str_copy(dir, sizeof(dir), p);
    *strrchr(dir, '/') = 0;
    fs_mkdirs(dir, 0755);
    fs_write_atomic(p, text, strlen(text), 0644);
}

static void box_reset(void)
{
    box_unlock(box_root, 0);
    fs_remove_tree(box_root);
    fs_mkdirs(box_root, 0755);
    box_put("data/ps5-tools/secure/auth.json", "{}");
    box_put("data/file.txt", "hello world\n");
    box_put("data/dir/sub/a.bin", "abc");
    box_put("user/home/10000000/savedata_prospero/CUSA00001/data.bin", "save");
    box_put("mnt/usb0/x.txt", "usb");
}

static void box_init(const char *name)
{
    char cwd[512];
    if (!getcwd(cwd, sizeof(cwd)))
        abort();
    snprintf(box_work, sizeof(box_work), "%s/build/fuzz/work/%s-%d", cwd, name, (int)getpid());
    snprintf(box_root, sizeof(box_root), "%s/root", box_work);
    snprintf(box_outside, sizeof(box_outside), "%s/outside", box_work);
    fs_mkdirs(box_outside, 0755);
    char keep[PS5T_PATH_MAX];
    snprintf(keep, sizeof(keep), "%s/keep", box_outside);
    fs_write_atomic(keep, "keep", 4, 0644);
    ps5t_set_root(box_root);
    box_reset();
}

#endif
