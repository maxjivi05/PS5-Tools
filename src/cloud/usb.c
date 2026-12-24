#include "cloud.h"
#include "../core/fspolicy.h"
#include "../core/log.h"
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

static int split_drive(const char *path, const char **sub)
{
    static const char pre[] = "mnt/usb";
    size_t n = sizeof(pre) - 1;
    *sub = path;
    if (strncmp(path, pre, n) != 0 || path[n] < '0' || path[n] >= '0' + USB_DRIVES || (path[n + 1] && path[n + 1] != '/'))
        return -1;
    *sub = path[n + 1] ? path + n + 2 : path + n + 1;
    return path[n] - '0';
}

static void adopt_nested(const char *real, const cloud_dest *d, const char *base)
{
    char from[PS5T_PATH_MAX], to[PS5T_PATH_MAX];
    if (snprintf(from, sizeof(from), "%s/%s/" CLOUD_ROOT, real, d->path) >= (int)sizeof(from) ||
        snprintf(to, sizeof(to), "%s/" CLOUD_ROOT, base) >= (int)sizeof(to))
        return;
    struct stat st;
    if (lstat(from, &st) != 0 || !S_ISDIR(st.st_mode) || lstat(to, &st) == 0 || errno != ENOENT)
        return;
    if (fs_mkdirs(base, 0777) != 0 || rename(from, to) != 0) {
        log_msg("usb: could not move backups out of %s", from);
        return;
    }
    log_msg("usb: moved backups from %s to %s", from, to);
    size_t stop = strlen(real);
    for (char *sl = strrchr(from, '/'); sl && (size_t)(sl - from) > stop; sl = strrchr(from, '/')) {
        *sl = 0;
        if (rmdir(from) != 0)
            break;
    }
}

static int base_dir(const cloud_dest *d, char *out, size_t cap, char *err, size_t ecap)
{
    char real[PS5T_PATH_MAX], first[PS5T_PATH_MAX] = "";
    const char *sub;
    int want = split_drive(d->path, &sub);
    if (want >= 0 && drive_ok(want, real, sizeof(real))) {
        join(out, cap, real, sub);
        adopt_nested(real, d, out);
        return 0;
    }
    for (int i = 0; i < USB_DRIVES; i++) {
        if (!drive_ok(i, real, sizeof(real)))
            continue;
        char base[PS5T_PATH_MAX];
        join(base, sizeof(base), real, sub);
        if (want >= 0)
            adopt_nested(real, d, base);
        if (sub[0] && fs_is_dir(base)) {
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

static int copy_out(cloud_src *src, const char *dst, const char *full, job *j, char *err, size_t cap)
{
    int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0666);
    if (out < 0) {
        str_copy(err, cap, errno == EACCES || errno == EROFS ? "error.permission_denied" : errno == ENOSPC ? full : "error.io");
        return -1;
    }
    char *buf = malloc(USB_CHUNK);
    int64_t done = 0;
    int last = -1, rc = 0;
    if (!buf) {
        str_copy(err, cap, "error.out_of_memory");
        rc = -1;
    }
    while (rc == 0) {
        if (j && job_cancelled(j)) {
            str_copy(err, cap, "error.cancelled");
            rc = -1;
            break;
        }
        int64_t r = src->read(src, done, buf, USB_CHUNK);
        if (r == 0)
            break;
        if (r < 0) {
            str_copy(err, cap, cloud_src_error(src));
            rc = -1;
            break;
        }
        for (int64_t o = 0; o < r;) {
            ssize_t w = write(out, buf + o, (size_t)(r - o));
            if (w < 0 && errno == EINTR)
                continue;
            if (w <= 0) {
                str_copy(err, cap, errno == ENOSPC ? full : "error.io");
                rc = -1;
                break;
            }
            o += w;
        }
        done += r;
        if (rc == 0 && j && src->size > 0) {
            int pct = (int)(done * 100 / src->size);
            if (pct != last) {
                last = pct;
                job_progress(j, pct, NULL, NULL);
            }
        }
    }
    free(buf);
    if (rc == 0 && fsync(out) != 0) {
        str_copy(err, cap, errno == ENOSPC ? full : "error.io");
        rc = -1;
    }
    if (close(out) != 0 && rc == 0) {
        str_copy(err, cap, errno == ENOSPC ? full : "error.io");
        rc = -1;
    }
    return rc;
}

static int usb_upload(const cloud_dest *d, const char *folder_id, const char *name, cloud_src *src, job *j, char *err,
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
    int rc = copy_out(src, part, "error.dest_full", j, err, cap);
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
    cloud_src src;
    if (cloud_src_open(&src, path) != 0) {
        str_copy(err, cap, fs_is_file(path) ? "error.io" : "error.not_found");
        return -1;
    }
    int rc = copy_out(&src, local, "error.no_space_console", j, err, cap);
    cloud_src_close(&src);
    return rc;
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
