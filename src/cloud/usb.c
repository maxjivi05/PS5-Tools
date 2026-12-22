#include "cloud.h"
#include "../core/fspolicy.h"
#include "../core/util.h"
#include "../core/vfs.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define USB_DRIVES 8
#define USB_CHUNK (1024 * 1024)

static int clean_part(const char *in, char *out, size_t cap)
{
    size_t n = strlen(in);
    if (n == 0 || n >= cap || !strcmp(in, ".") || !strcmp(in, ".."))
        return -1;
    for (size_t i = 0; i <= n; i++) {
        unsigned char ch = (unsigned char)in[i];
        if (ch && (ch < 0x20 || ch == '/' || ch == '\\'))
            return -1;
        out[i] = ch && strchr(":*?\"<>|", ch) ? '_' : (char)ch;
    }
    return 0;
}

static void join(char *out, size_t cap, const char *a, const char *b)
{
    if (!a[0])
        snprintf(out, cap, "%s", b);
    else if (!b[0])
        snprintf(out, cap, "%s", a);
    else
        snprintf(out, cap, "%s/%s", a, b);
}

static int drive_ok(int i, char *real, size_t cap)
{
    char norm[24];
    snprintf(norm, sizeof(norm), "/mnt/usb%d", i);
    return vfs_real(norm, real, cap) == 0 && fs_is_dir(real) && fsp_drive_mounted(norm);
}

static int base_dir(const cloud_dest *d, char *out, size_t cap, char *err, size_t ecap)
{
    char real[PS5T_PATH_MAX], first[PS5T_PATH_MAX] = "";
    for (int i = 0; i < USB_DRIVES; i++) {
        if (!drive_ok(i, real, sizeof(real)))
            continue;
        char base[PS5T_PATH_MAX];
        join(base, sizeof(base), real, d->path);
        if (d->path[0] && fs_is_dir(base)) {
            str_copy(out, cap, base);
            return 0;
        }
        if (!first[0])
            str_copy(first, sizeof(first), base);
    }
    if (!first[0]) {
        str_copy(err, ecap, "error.usb_missing");
        return -1;
    }
    str_copy(out, cap, first);
    return 0;
}

static int resolve(const cloud_dest *d, const char *rel, char *out, size_t cap, char *err, size_t ecap)
{
    char base[PS5T_PATH_MAX];
    if (base_dir(d, base, sizeof(base), err, ecap) != 0)
        return -1;
    if (strstr(rel, "..")) {
        str_copy(err, ecap, "error.bad_request");
        return -1;
    }
    join(out, cap, base, rel);
    return 0;
}

static int walk(const cloud_dest *d, const char *const *parts, int nparts, int create, char *folder_id, size_t cap,
                char *err, size_t ecap)
{
    char rel[CLOUD_ID_MAX] = "";
    for (int i = 0; i < nparts; i++) {
        char part[256], next[CLOUD_ID_MAX];
        if (clean_part(parts[i], part, sizeof(part)) != 0) {
            str_copy(err, ecap, "error.bad_request");
            return -1;
        }
        join(next, sizeof(next), rel, part);
        str_copy(rel, sizeof(rel), next);
    }
    char full[PS5T_PATH_MAX];
    if (resolve(d, rel, full, sizeof(full), err, ecap) != 0)
        return -1;
    if (create ? fs_mkdirs(full, 0777) != 0 : !fs_is_dir(full)) {
        str_copy(err, ecap, create ? "error.io" : "error.not_found");
        return -1;
    }
    str_copy(folder_id, cap, rel);
    return 0;
}

static int usb_ensure_folder(const cloud_dest *d, const char *const *parts, int nparts, char *folder_id, size_t cap,
                             char *err, size_t ecap)
{
    return walk(d, parts, nparts, 1, folder_id, cap, err, ecap);
}

static int usb_find_folder(const cloud_dest *d, const char *const *parts, int nparts, char *folder_id, size_t cap,
                           char *err, size_t ecap)
{
    return walk(d, parts, nparts, 0, folder_id, cap, err, ecap);
}

static int copy_fd(int in, int out, int64_t total, job *j, char *err, size_t cap)
{
    char *buf = malloc(USB_CHUNK);
    if (!buf) {
        str_copy(err, cap, "error.io");
        return -1;
    }
    int64_t done = 0;
    int last = -1, rc = 0;
    for (;;) {
        if (j && job_cancelled(j)) {
            str_copy(err, cap, "error.cancelled");
            rc = -1;
            break;
        }
        ssize_t r = read(in, buf, USB_CHUNK);
        if (r == 0)
            break;
        if (r < 0) {
            if (errno == EINTR)
                continue;
            str_copy(err, cap, "error.io");
            rc = -1;
            break;
        }
        for (ssize_t o = 0; o < r;) {
            ssize_t w = write(out, buf + o, (size_t)(r - o));
            if (w < 0 && errno == EINTR)
                continue;
            if (w <= 0) {
                str_copy(err, cap, errno == ENOSPC ? "error.no_space" : "error.io");
                rc = -1;
                break;
            }
            o += w;
        }
        if (rc != 0)
            break;
        done += r;
        if (j && total > 0) {
            int pct = (int)(done * 100 / total);
            if (pct != last) {
                last = pct;
                job_progress(j, pct, NULL, NULL);
            }
        }
    }
    free(buf);
    if (rc == 0 && fsync(out) != 0) {
        str_copy(err, cap, "error.io");
        rc = -1;
    }
    return rc;
}

static int copy_file(const char *src, const char *dst, job *j, char *err, size_t cap)
{
    int in = fs_open_regular(src, O_RDONLY, 0);
    if (in < 0) {
        str_copy(err, cap, errno == ENOENT ? "error.not_found" : "error.io");
        return -1;
    }
    int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0666);
    if (out < 0) {
        close(in);
        str_copy(err, cap, errno == EACCES || errno == EROFS ? "error.permission_denied" : "error.io");
        return -1;
    }
    int rc = copy_fd(in, out, fs_size(src), j, err, cap);
    close(in);
    if (close(out) != 0 && rc == 0) {
        str_copy(err, cap, "error.io");
        rc = -1;
    }
    return rc;
}

static int usb_upload(const cloud_dest *d, const char *folder_id, const char *name, const char *local, job *j, char *err,
                      size_t cap)
{
    char file[256];
    if (clean_part(name, file, sizeof(file)) != 0) {
        str_copy(err, cap, "error.bad_request");
        return -1;
    }
    char dir[PS5T_PATH_MAX], final_path[PS5T_PATH_MAX + 256], part[PS5T_PATH_MAX + 264];
    if (resolve(d, folder_id, dir, sizeof(dir), err, cap) != 0)
        return -1;
    if (!fs_is_dir(dir)) {
        str_copy(err, cap, "error.not_found");
        return -1;
    }
    join(final_path, sizeof(final_path), dir, file);
    snprintf(part, sizeof(part), "%s.part", final_path);
    int rc = copy_file(local, part, j, err, cap);
    if (rc == 0 && rename(part, final_path) != 0) {
        str_copy(err, cap, "error.io");
        rc = -1;
    }
    if (rc != 0)
        unlink(part);
    return rc;
}

static int usb_list(const cloud_dest *d, const char *folder_id, cloud_file *out, int max, char *err, size_t cap)
{
    char dir[PS5T_PATH_MAX];
    if (resolve(d, folder_id, dir, sizeof(dir), err, cap) != 0)
        return -1;
    DIR *h = opendir(dir);
    if (!h) {
        str_copy(err, cap, errno == ENOENT ? "error.not_found" : "error.io");
        return -1;
    }
    int n = 0;
    struct dirent *e;
    while (n < max && (e = readdir(h)) != NULL) {
        if (e->d_name[0] == '.' || str_ends_with(e->d_name, ".part"))
            continue;
        char id[CLOUD_ID_MAX + 256], full[PS5T_PATH_MAX + 256];
        join(id, sizeof(id), folder_id, e->d_name);
        if (strlen(id) >= sizeof(out[n].id))
            continue;
        join(full, sizeof(full), dir, e->d_name);
        struct stat st;
        if (lstat(full, &st) != 0 || S_ISLNK(st.st_mode))
            continue;
        cloud_file *f = &out[n];
        memset(f, 0, sizeof(*f));
        str_copy(f->id, sizeof(f->id), id);
        str_copy(f->name, sizeof(f->name), e->d_name);
        f->is_folder = S_ISDIR(st.st_mode);
        f->size = f->is_folder ? 0 : (int64_t)st.st_size;
        time_iso(f->created, sizeof(f->created), (int64_t)st.st_mtime);
        n++;
    }
    closedir(h);
    return n;
}

static int usb_download(const cloud_dest *d, const char *file_id, const char *local, job *j, char *err, size_t cap)
{
    char path[PS5T_PATH_MAX];
    if (resolve(d, file_id, path, sizeof(path), err, cap) != 0)
        return -1;
    return copy_file(path, local, j, err, cap);
}

static int usb_remove(const cloud_dest *d, const char *file_id, char *err, size_t cap)
{
    char path[PS5T_PATH_MAX];
    if (resolve(d, file_id, path, sizeof(path), err, cap) != 0)
        return -1;
    if (unlink(path) != 0 && errno != ENOENT) {
        str_copy(err, cap, "error.io");
        return -1;
    }
    return 0;
}

static int usb_check(const cloud_dest *d, char *err, size_t cap)
{
    char base[PS5T_PATH_MAX];
    if (base_dir(d, base, sizeof(base), err, cap) != 0)
        return -1;
    if (fs_mkdirs(base, 0777) != 0) {
        str_copy(err, cap, "error.permission_denied");
        return -1;
    }
    char probe[PS5T_PATH_MAX + 32];
    join(probe, sizeof(probe), base, ".ps5-tools-probe");
    int fd = open(probe, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0666);
    if (fd < 0) {
        str_copy(err, cap, "error.permission_denied");
        return -1;
    }
    int ok = write(fd, "ok", 2) == 2;
    close(fd);
    unlink(probe);
    if (!ok) {
        str_copy(err, cap, "error.io");
        return -1;
    }
    return 0;
}

const cloud_provider cloud_usb = {
    .id = "usb",
    .name_key = "provider.usb",
    .needs_link = 0,
    .default_port = 0,
    .check = usb_check,
    .ensure_folder = usb_ensure_folder,
    .find_folder = usb_find_folder,
    .upload = usb_upload,
    .list = usb_list,
    .download = usb_download,
    .remove = usb_remove,
};
