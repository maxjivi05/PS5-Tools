#include "cloud.h"
#include "../core/util.h"

#include <smb2/smb2.h>
#include <smb2/libsmb2.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SMB_TIMEOUT_S 30
#define SMB_CHUNK (1024 * 1024)

typedef struct {
    struct smb2_context *ctx;
    char base[256];
} smb_conn;

static int has(const char *msg, const char *what)
{
    return msg && strstr(msg, what) != NULL;
}

static void map_error(smb_conn *c, int rc, int connecting, char *err, size_t cap)
{
    const char *msg = c->ctx ? smb2_get_error(c->ctx) : "";
    if (has(msg, "LOGON_FAILURE") || has(msg, "WRONG_PASSWORD") || has(msg, "ACCOUNT_") || has(msg, "PASSWORD_EXPIRED") ||
        has(msg, "LOGON_TYPE_NOT_GRANTED"))
        str_copy(err, cap, "error.login_failed");
    else if (has(msg, "BAD_NETWORK_NAME"))
        str_copy(err, cap, "error.share_not_found");
    else if (has(msg, "DISK_FULL") || has(msg, "QUOTA_EXCEEDED") || rc == -ENOSPC)
        str_copy(err, cap, "error.no_space");
    else if (rc == -ETIMEDOUT || has(msg, "IO_TIMEOUT") || has(msg, "Timeout"))
        str_copy(err, cap, "error.timeout");
    else if (has(msg, "ACCESS_DENIED") || (!connecting && (rc == -EACCES || rc == -EPERM)))
        str_copy(err, cap, "error.permission_denied");
    else if (!connecting && rc == -ENOENT)
        str_copy(err, cap, "error.not_found");
    else
        str_copy(err, cap, connecting ? "error.server_unreachable" : "error.network");
}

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

static void full_path(const smb_conn *c, const char *rel, char *out, size_t cap)
{
    join(out, cap, c->base, rel);
}

static void close_conn(smb_conn *c)
{
    if (c->ctx) {
        smb2_disconnect_share(c->ctx);
        smb2_destroy_context(c->ctx);
    }
    c->ctx = NULL;
}

static int open_conn(const cloud_dest *d, smb_conn *c, char *err, size_t cap)
{
    memset(c, 0, sizeof(*c));
    str_copy(c->base, sizeof(c->base), d->path);
    c->ctx = smb2_init_context();
    if (!c->ctx) {
        str_copy(err, cap, "error.out_of_memory");
        return -1;
    }
    smb2_set_timeout(c->ctx, SMB_TIMEOUT_S);
    smb2_set_security_mode(c->ctx, SMB2_NEGOTIATE_SIGNING_ENABLED);
    if (d->user[0])
        smb2_set_user(c->ctx, d->user);
    smb2_set_password(c->ctx, d->password);
    if (d->domain[0])
        smb2_set_domain(c->ctx, d->domain);
    char server[160];
    snprintf(server, sizeof(server), "%s:%d", d->host, d->port > 0 ? d->port : 445);
    int rc = smb2_connect_share(c->ctx, server, d->share, d->user[0] ? d->user : NULL);
    if (rc < 0) {
        map_error(c, rc, 1, err, cap);
        smb2_destroy_context(c->ctx);
        c->ctx = NULL;
        return -1;
    }
    return 0;
}

static int is_dir(smb_conn *c, const char *path)
{
    struct smb2_stat_64 st;
    if (!path[0])
        return 1;
    return smb2_stat(c->ctx, path, &st) == 0 && st.smb2_type == SMB2_TYPE_DIRECTORY;
}

static int make_dirs(smb_conn *c, const char *path, char *err, size_t cap)
{
    char built[CLOUD_ID_MAX + 256] = "";
    const char *p = path;
    while (*p) {
        while (*p == '/')
            p++;
        if (!*p)
            break;
        const char *e = strchr(p, '/');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        size_t used = strlen(built);
        if (used + n + 2 >= sizeof(built)) {
            str_copy(err, cap, "error.bad_request");
            return -1;
        }
        if (used)
            built[used++] = '/';
        memcpy(built + used, p, n);
        built[used + n] = 0;
        if (!is_dir(c, built)) {
            int rc = smb2_mkdir(c->ctx, built);
            if (rc < 0 && !is_dir(c, built)) {
                map_error(c, rc, 0, err, cap);
                return -1;
            }
        }
        p += n;
    }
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
    smb_conn c;
    if (open_conn(d, &c, err, ecap) != 0)
        return -1;
    char full[CLOUD_ID_MAX + 256];
    full_path(&c, rel, full, sizeof(full));
    int rc = 0;
    if (create)
        rc = make_dirs(&c, full, err, ecap);
    else if (!is_dir(&c, full)) {
        str_copy(err, ecap, "error.not_found");
        rc = -1;
    }
    close_conn(&c);
    if (rc == 0)
        str_copy(folder_id, cap, rel);
    return rc;
}

static int smb_ensure_folder(const cloud_dest *d, const char *const *parts, int nparts, char *folder_id, size_t cap,
                             char *err, size_t ecap)
{
    return walk(d, parts, nparts, 1, folder_id, cap, err, ecap);
}

static int smb_find_folder(const cloud_dest *d, const char *const *parts, int nparts, char *folder_id, size_t cap,
                           char *err, size_t ecap)
{
    return walk(d, parts, nparts, 0, folder_id, cap, err, ecap);
}

static int send_file(smb_conn *c, const char *remote, int fd, int64_t total, job *j, char *err, size_t cap)
{
    struct smb2fh *fh = smb2_open(c->ctx, remote, O_WRONLY | O_CREAT | O_TRUNC);
    if (!fh) {
        map_error(c, -errno, 0, err, cap);
        return -1;
    }
    uint32_t max = smb2_get_max_write_size(c->ctx);
    size_t chunk = max && max < SMB_CHUNK ? max : SMB_CHUNK;
    uint8_t *buf = malloc(chunk);
    if (!buf) {
        smb2_close(c->ctx, fh);
        str_copy(err, cap, "error.out_of_memory");
        return -1;
    }
    int64_t off = 0;
    int rc = 0;
    for (;;) {
        if (j && job_cancelled(j)) {
            str_copy(err, cap, "error.cancelled");
            rc = -1;
            break;
        }
        ssize_t n = read(fd, buf, chunk);
        if (n < 0) {
            str_copy(err, cap, "error.io");
            rc = -1;
            break;
        }
        if (n == 0)
            break;
        ssize_t done = 0;
        while (done < n) {
            int w = smb2_pwrite(c->ctx, fh, buf + done, (uint32_t)(n - done), (uint64_t)(off + done));
            if (w <= 0) {
                map_error(c, w, 0, err, cap);
                rc = -1;
                break;
            }
            done += w;
        }
        if (rc)
            break;
        off += n;
        if (j && total > 0)
            job_progress(j, (int)(off * 100 / total), NULL, NULL);
    }
    free(buf);
    if (smb2_close(c->ctx, fh) < 0 && rc == 0) {
        map_error(c, -EIO, 0, err, cap);
        rc = -1;
    }
    return rc;
}

static int smb_upload(const cloud_dest *d, const char *folder_id, const char *name, const char *local, job *j, char *err,
                      size_t cap)
{
    char file[256];
    if (clean_part(name, file, sizeof(file)) != 0) {
        str_copy(err, cap, "error.bad_request");
        return -1;
    }
    int fd = open(local, O_RDONLY);
    if (fd < 0) {
        str_copy(err, cap, "error.io");
        return -1;
    }
    int64_t total = fs_size(local);
    smb_conn c;
    if (open_conn(d, &c, err, cap) != 0) {
        close(fd);
        return -1;
    }
    char rel[CLOUD_ID_MAX], dir[CLOUD_ID_MAX + 256], final_path[CLOUD_ID_MAX + 320], part[CLOUD_ID_MAX + 330];
    full_path(&c, folder_id, dir, sizeof(dir));
    join(rel, sizeof(rel), dir, file);
    str_copy(final_path, sizeof(final_path), rel);
    snprintf(part, sizeof(part), "%s.part", final_path);
    int rc = 0;
    if (!is_dir(&c, dir)) {
        str_copy(err, cap, "error.not_found");
        rc = -1;
    }
    if (rc == 0)
        rc = send_file(&c, part, fd, total, j, err, cap);
    if (rc == 0) {
        smb2_unlink(c.ctx, final_path);
        int r = smb2_rename(c.ctx, part, final_path);
        if (r < 0) {
            map_error(&c, r, 0, err, cap);
            rc = -1;
        }
    }
    if (rc != 0)
        smb2_unlink(c.ctx, part);
    close(fd);
    close_conn(&c);
    return rc;
}

static void iso_time(uint64_t t, char *out, size_t cap)
{
    if (t)
        time_iso(out, cap, (int64_t)t);
    else
        out[0] = 0;
}

static int smb_list(const cloud_dest *d, const char *folder_id, cloud_file *out, int max, char *err, size_t cap)
{
    smb_conn c;
    if (open_conn(d, &c, err, cap) != 0)
        return -1;
    char dir[CLOUD_ID_MAX + 256];
    full_path(&c, folder_id, dir, sizeof(dir));
    struct smb2dir *h = smb2_opendir(c.ctx, dir);
    if (!h) {
        map_error(&c, -errno ? -errno : -ENOENT, 0, err, cap);
        close_conn(&c);
        return -1;
    }
    int n = 0;
    struct smb2dirent *e;
    while (n < max && (e = smb2_readdir(c.ctx, h)) != NULL) {
        if (!strcmp(e->name, ".") || !strcmp(e->name, "..") || str_ends_with(e->name, ".part"))
            continue;
        cloud_file *f = &out[n];
        memset(f, 0, sizeof(*f));
        char id[CLOUD_ID_MAX + 256];
        join(id, sizeof(id), folder_id, e->name);
        if (strlen(id) >= sizeof(f->id))
            continue;
        str_copy(f->id, sizeof(f->id), id);
        str_copy(f->name, sizeof(f->name), e->name);
        f->is_folder = e->st.smb2_type == SMB2_TYPE_DIRECTORY;
        f->size = f->is_folder ? 0 : (int64_t)e->st.smb2_size;
        iso_time(e->st.smb2_mtime, f->created, sizeof(f->created));
        n++;
    }
    smb2_closedir(c.ctx, h);
    close_conn(&c);
    return n;
}

static int smb_download(const cloud_dest *d, const char *file_id, const char *local, job *j, char *err, size_t cap)
{
    smb_conn c;
    if (open_conn(d, &c, err, cap) != 0)
        return -1;
    char path[CLOUD_ID_MAX + 256];
    full_path(&c, file_id, path, sizeof(path));
    struct smb2_stat_64 st;
    int r = smb2_stat(c.ctx, path, &st);
    if (r < 0) {
        map_error(&c, r, 0, err, cap);
        close_conn(&c);
        return -1;
    }
    struct smb2fh *fh = smb2_open(c.ctx, path, O_RDONLY);
    if (!fh) {
        map_error(&c, -ENOENT, 0, err, cap);
        close_conn(&c);
        return -1;
    }
    int fd = fs_open_regular(local, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    uint32_t max = smb2_get_max_read_size(c.ctx);
    size_t chunk = max && max < SMB_CHUNK ? max : SMB_CHUNK;
    uint8_t *buf = fd >= 0 ? malloc(chunk) : NULL;
    int rc = 0;
    if (!buf) {
        str_copy(err, cap, fd < 0 ? "error.io" : "error.out_of_memory");
        rc = -1;
    }
    uint64_t off = 0;
    while (rc == 0 && off < st.smb2_size) {
        if (j && job_cancelled(j)) {
            str_copy(err, cap, "error.cancelled");
            rc = -1;
            break;
        }
        uint64_t left = st.smb2_size - off;
        int n = smb2_pread(c.ctx, fh, buf, (uint32_t)(left < chunk ? left : chunk), off);
        if (n <= 0) {
            map_error(&c, n ? n : -EIO, 0, err, cap);
            rc = -1;
            break;
        }
        ssize_t w = 0;
        while (w < n) {
            ssize_t k = write(fd, buf + w, (size_t)(n - w));
            if (k <= 0) {
                str_copy(err, cap, errno == ENOSPC ? "error.no_space" : "error.io");
                rc = -1;
                break;
            }
            w += k;
        }
        off += (uint64_t)n;
        if (j)
            job_progress(j, (int)(off * 100 / (st.smb2_size ? st.smb2_size : 1)), NULL, NULL);
    }
    free(buf);
    smb2_close(c.ctx, fh);
    close_conn(&c);
    if (fd >= 0 && close(fd) != 0 && rc == 0) {
        str_copy(err, cap, "error.io");
        rc = -1;
    }
    if (rc != 0)
        unlink(local);
    return rc;
}

static int smb_remove(const cloud_dest *d, const char *file_id, char *err, size_t cap)
{
    smb_conn c;
    if (open_conn(d, &c, err, cap) != 0)
        return -1;
    char path[CLOUD_ID_MAX + 256];
    full_path(&c, file_id, path, sizeof(path));
    int r = smb2_unlink(c.ctx, path);
    if (r < 0)
        map_error(&c, r, 0, err, cap);
    close_conn(&c);
    return r < 0 ? -1 : 0;
}

static int smb_check(const cloud_dest *d, char *err, size_t cap)
{
    smb_conn c;
    if (open_conn(d, &c, err, cap) != 0)
        return -1;
    int rc = make_dirs(&c, c.base, err, cap);
    if (rc == 0) {
        char probe[320];
        join(probe, sizeof(probe), c.base, ".ps5-tools-probe");
        struct smb2fh *fh = smb2_open(c.ctx, probe, O_WRONLY | O_CREAT | O_TRUNC);
        if (!fh) {
            map_error(&c, -EACCES, 0, err, cap);
            rc = -1;
        } else {
            static const char data[] = "ok";
            int w = smb2_pwrite(c.ctx, fh, (const uint8_t *)data, 2, 0);
            smb2_close(c.ctx, fh);
            smb2_unlink(c.ctx, probe);
            if (w != 2) {
                map_error(&c, w < 0 ? w : -EIO, 0, err, cap);
                rc = -1;
            }
        }
    }
    close_conn(&c);
    return rc;
}

const cloud_provider cloud_smb = {
    .id = "smb",
    .name_key = "provider.smb",
    .needs_link = 0,
    .default_port = 445,
    .check = smb_check,
    .ensure_folder = smb_ensure_folder,
    .find_folder = smb_find_folder,
    .upload = smb_upload,
    .list = smb_list,
    .download = smb_download,
    .remove = smb_remove,
};
