#include "../src/cloud/cloud.h"
#include "../src/core/util.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

struct job {
    int calls;
    int last;
    int cancel_at;
};

void job_progress(job *j, int pct, const char *msg_key, const char *detail)
{
    (void)msg_key;
    (void)detail;
    j->calls++;
    j->last = pct;
}

int job_cancelled(const job *j)
{
    return j->cancel_at > 0 && j->calls >= j->cancel_at;
}

int ps5t_wolf_rand_block(unsigned char *out, unsigned int sz)
{
    while (sz) {
        ssize_t n = getrandom(out, sz, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return -1;
        out += n;
        sz -= (unsigned)n;
    }
    return 0;
}

#define STORE_MAX 8

static struct {
    char name[64];
    char *data;
    size_t len;
} g_store[STORE_MAX];

static int store_find(const char *name)
{
    for (int i = 0; i < STORE_MAX; i++)
        if (g_store[i].data && strcmp(g_store[i].name, name) == 0)
            return i;
    return -1;
}

int token_store_load(const char *provider, char **json, size_t *len)
{
    int i = store_find(provider);
    if (i < 0)
        return -1;
    *json = malloc(g_store[i].len + 1);
    memcpy(*json, g_store[i].data, g_store[i].len);
    (*json)[g_store[i].len] = 0;
    *len = g_store[i].len;
    return 0;
}

int token_store_save(const char *provider, const char *json, size_t len)
{
    int i = store_find(provider);
    for (int k = 0; i < 0 && k < STORE_MAX; k++)
        if (!g_store[k].data)
            i = k;
    if (i < 0)
        return -1;
    free(g_store[i].data);
    g_store[i].data = malloc(len);
    memcpy(g_store[i].data, json, len);
    g_store[i].len = len;
    str_copy(g_store[i].name, sizeof(g_store[i].name), provider);
    return 0;
}

int token_store_delete(const char *provider)
{
    int i = store_find(provider);
    if (i >= 0) {
        free(g_store[i].data);
        g_store[i].data = NULL;
    }
    return 0;
}

extern const cloud_provider cloud_ftp;
extern const cloud_provider cloud_sftp;

static int g_pass;
static int g_fail;

#define CHECK(cond, ...)                                                                                               \
    do {                                                                                                               \
        if (cond) {                                                                                                    \
            g_pass++;                                                                                                  \
        } else {                                                                                                       \
            g_fail++;                                                                                                  \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

static int write_random(const char *path, size_t n)
{
    uint8_t *b = malloc(n);
    if (!b || ps5t_wolf_rand_block(b, (unsigned)n) != 0) {
        free(b);
        return -1;
    }
    int rc = fs_write_atomic(path, b, n, 0644);
    free(b);
    return rc;
}

static int same_file(const char *a, const char *b)
{
    char *x = NULL, *y = NULL;
    size_t xl = 0, yl = 0;
    int same = fs_read_all(a, &x, &xl, 64u << 20) == 0 && fs_read_all(b, &y, &yl, 64u << 20) == 0 && xl == yl &&
               memcmp(x, y, xl) == 0;
    free(x);
    free(y);
    return same;
}

static int iso_ok(const char *s)
{
    return strlen(s) == 20 && s[4] == '-' && s[7] == '-' && s[10] == 'T' && s[13] == ':' && s[16] == ':' && s[19] == 'Z';
}

static int count_named(const cloud_file *f, int n, const char *name)
{
    int k = 0;
    for (int i = 0; i < n; i++)
        if (strcmp(f[i].name, name) == 0)
            k++;
    return k;
}

static void run(const cloud_provider *p, const cloud_dest *base, const char *work, int closed_port)
{
    char err[64];
    char folder[CLOUD_ID_MAX];
    cloud_dest d = *base;
    static cloud_file files[64];
    printf("== %s\n", p->id);

    CHECK(p->needs_link == 0 && p->default_port == (strcmp(p->id, "ftp") == 0 ? 21 : 22), "provider fields");

    err[0] = 0;
    CHECK(p->check(&d, err, sizeof(err)) == 0, "check: %s", err);

    cloud_dest home = d;
    home.path[0] = 0;
    err[0] = 0;
    CHECK(p->check(&home, err, sizeof(err)) == 0, "check in home dir: %s", err);

    const char *parts[] = {"PS5 Saves", "Max Test", "PPSA01234"};
    err[0] = 0;
    CHECK(p->ensure_folder(&d, parts, 3, folder, sizeof(folder), err, sizeof(err)) == 0, "ensure_folder: %s", err);
    CHECK(strcmp(folder, "PS5 Saves/Max Test/PPSA01234") == 0, "folder id %s", folder);
    char again[CLOUD_ID_MAX];
    CHECK(p->ensure_folder(&d, parts, 3, again, sizeof(again), err, sizeof(err)) == 0 && strcmp(again, folder) == 0,
          "ensure_folder idempotent: %s", err);
    CHECK(p->find_folder(&d, parts, 3, again, sizeof(again), err, sizeof(err)) == 0 && strcmp(again, folder) == 0,
          "find_folder existing: %s", err);

    char src[PS5T_PATH_MAX], dst[PS5T_PATH_MAX];
    snprintf(src, sizeof(src), "%s/%s-src.tar", work, p->id);
    snprintf(dst, sizeof(dst), "%s/%s-dst.tar", work, p->id);
    size_t size = 3 * 1024 * 1024 + 4321;
    CHECK(write_random(src, size) == 0, "write local source");

    const char *name = "PPSA01234_20261210-1530.tar";
    job j = {0, -1, 0};
    err[0] = 0;
    CHECK(p->upload(&d, folder, name, src, &j, err, sizeof(err)) == 0, "upload: %s", err);
    CHECK(j.last == 100 && j.calls > 5, "upload progress calls=%d last=%d", j.calls, j.last);
    err[0] = 0;
    CHECK(p->upload(&d, folder, name, src, NULL, err, sizeof(err)) == 0, "upload replaces existing: %s", err);

    err[0] = 0;
    int n = p->list(&d, folder, files, 64, err, sizeof(err));
    CHECK(n == 1, "list count %d: %s", n, err);
    if (n == 1) {
        char want[CLOUD_ID_MAX];
        snprintf(want, sizeof(want), "%s/%s", folder, name);
        CHECK(strcmp(files[0].name, name) == 0, "list name %s", files[0].name);
        CHECK(strcmp(files[0].id, want) == 0, "list id %s", files[0].id);
        CHECK(files[0].size == (int64_t)size, "list size %lld", (long long)files[0].size);
        CHECK(!files[0].is_folder, "list is_folder");
        CHECK(iso_ok(files[0].created), "list created '%s'", files[0].created);
    }
    const char *parent_parts[] = {"PS5 Saves", "Max Test"};
    char parent[CLOUD_ID_MAX];
    CHECK(p->find_folder(&d, parent_parts, 2, parent, sizeof(parent), err, sizeof(err)) == 0, "find parent: %s", err);
    n = p->list(&d, parent, files, 64, err, sizeof(err));
    CHECK(n == 1 && strcmp(files[0].name, "PPSA01234") == 0 && files[0].is_folder, "parent lists the folder (%d)", n);

    char file_id[CLOUD_ID_MAX];
    snprintf(file_id, sizeof(file_id), "%s/%s", folder, name);
    job jd = {0, -1, 0};
    err[0] = 0;
    CHECK(p->download(&d, file_id, dst, &jd, err, sizeof(err)) == 0, "download: %s", err);
    CHECK(same_file(src, dst), "downloaded bytes match");
    CHECK(jd.last == 100, "download progress last=%d", jd.last);

    job jc = {0, -1, 3};
    err[0] = 0;
    CHECK(p->upload(&d, folder, "cancelled.tar", src, &jc, err, sizeof(err)) == -1 &&
              strcmp(err, "error.cancelled") == 0,
          "cancelled upload: %s", err);
    n = p->list(&d, folder, files, 64, err, sizeof(err));
    CHECK(n == 1 && count_named(files, n, "cancelled.tar.part") == 0 && count_named(files, n, "cancelled.tar") == 0,
          "cancelled upload leaves nothing (%d entries)", n);

    char cdst[PS5T_PATH_MAX];
    snprintf(cdst, sizeof(cdst), "%s/%s-cancel.tar", work, p->id);
    job jdc = {0, -1, 3};
    err[0] = 0;
    CHECK(p->download(&d, file_id, cdst, &jdc, err, sizeof(err)) == -1 && strcmp(err, "error.cancelled") == 0,
          "cancelled download: %s", err);
    CHECK(!fs_is_file(cdst), "cancelled download removed the local file");

    err[0] = 0;
    CHECK(p->remove(&d, file_id, err, sizeof(err)) == 0, "remove: %s", err);
    n = p->list(&d, folder, files, 64, err, sizeof(err));
    CHECK(n == 0, "list after remove %d", n);

    err[0] = 0;
    CHECK(p->download(&d, file_id, dst, NULL, err, sizeof(err)) == -1 && strcmp(err, "error.not_found") == 0,
          "download missing: %s", err);
    err[0] = 0;
    n = p->list(&d, "PS5 Saves/Nobody", files, 64, err, sizeof(err));
    CHECK(n == -1 && strcmp(err, "error.not_found") == 0, "list missing: %d %s", n, err);

    const char *missing[] = {"PS5 Saves", "Nobody", "PPSA09999"};
    err[0] = 0;
    CHECK(p->find_folder(&d, missing, 3, again, sizeof(again), err, sizeof(err)) == -1 &&
              strcmp(err, "error.not_found") == 0,
          "find_folder missing: %s", err);

    cloud_dest bad = d;
    str_copy(bad.password, sizeof(bad.password), "wrong-password");
    err[0] = 0;
    CHECK(p->check(&bad, err, sizeof(err)) == -1 && strcmp(err, "error.login_failed") == 0, "wrong password: %s", err);

    cloud_dest off = d;
    off.port = closed_port;
    err[0] = 0;
    CHECK(p->check(&off, err, sizeof(err)) == -1 && strcmp(err, "error.server_unreachable") == 0,
          "closed port: %s", err);

    if (p == &cloud_sftp) {
        char key[64];
        snprintf(key, sizeof(key), "sftphk_%s", d.id);
        char *orig = NULL;
        size_t olen = 0;
        CHECK(token_store_load(key, &orig, &olen) == 0 && strstr(orig, "SHA256:"), "host key pinned on first use");
        const char *other = "{\"fingerprint\":\"SHA256:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\"}";
        token_store_save(key, other, strlen(other));
        err[0] = 0;
        CHECK(p->check(&d, err, sizeof(err)) == -1 && strcmp(err, "error.host_key_changed") == 0,
              "changed host key: %s", err);
        if (orig)
            token_store_save(key, orig, olen);
        free(orig);
        err[0] = 0;
        CHECK(p->check(&d, err, sizeof(err)) == 0, "pinned key accepted again: %s", err);
    }

    unlink(src);
    unlink(dst);
}

int main(int argc, char **argv)
{
    if (argc != 9) {
        fprintf(stderr, "usage: %s ftp|sftp host port user password base-path work-dir closed-port\n", argv[0]);
        return 2;
    }
    const cloud_provider *p = strcmp(argv[1], "ftp") == 0 ? &cloud_ftp : strcmp(argv[1], "sftp") == 0 ? &cloud_sftp : NULL;
    if (!p)
        return 2;
    cloud_dest d;
    memset(&d, 0, sizeof(d));
    str_copy(d.id, sizeof(d.id), "t1");
    str_copy(d.type, sizeof(d.type), p->id);
    str_copy(d.host, sizeof(d.host), argv[2]);
    d.port = atoi(argv[3]);
    str_copy(d.user, sizeof(d.user), argv[4]);
    str_copy(d.password, sizeof(d.password), argv[5]);
    str_copy(d.path, sizeof(d.path), argv[6]);
    run(p, &d, argv[7], atoi(argv[8]));
    printf("%s: %d passed, %d failed\n", p->id, g_pass, g_fail);
    for (int i = 0; i < STORE_MAX; i++)
        free(g_store[i].data);
    return g_fail ? 1 : 0;
}
