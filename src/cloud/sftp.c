#include "cloud.h"
#include "netio.h"
#include "../core/sha256.h"
#include "../core/util.h"

#include <wolfssh/ssh.h>
#include <wolfssh/error.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SF_CHUNK 32768
#define SF_WINDOW 16
#define SF_MAX_PKT (512 * 1024)
#define SF_HANDLE_MAX 256
#define SF_PROBE ".ps5-tools-probe"

enum {
    FXP_INIT = 1,
    FXP_VERSION = 2,
    FXP_OPEN = 3,
    FXP_CLOSE = 4,
    FXP_READ = 5,
    FXP_WRITE = 6,
    FXP_OPENDIR = 11,
    FXP_READDIR = 12,
    FXP_REMOVE = 13,
    FXP_MKDIR = 14,
    FXP_STAT = 17,
    FXP_RENAME = 18,
    FXP_EXTENDED = 200,
    FXP_STATUS = 101,
    FXP_HANDLE = 102,
    FXP_DATA = 103,
    FXP_NAME = 104,
    FXP_ATTRS = 105,
};

enum {
    FX_OK = 0,
    FX_EOF = 1,
    FX_NO_SUCH_FILE = 2,
    FX_PERMISSION_DENIED = 3,
    FX_FAILURE = 4,
    FX_NO_CONNECTION = 6,
    FX_CONNECTION_LOST = 7,
    FX_NO_SPACE = 14,
    FX_QUOTA = 15,
};

enum {
    PF_READ = 1,
    PF_WRITE = 2,
    PF_CREAT = 8,
    PF_TRUNC = 16,
};

#define AT_SIZE 1u
#define AT_UIDGID 2u
#define AT_PERMS 4u
#define AT_TIMES 8u
#define AT_EXTENDED 0x80000000u

typedef struct {
    int fd;
    int wolf;
    WOLFSSH_CTX *ctx;
    WOLFSSH *ssh;
    const cloud_dest *d;
    char *err;
    size_t cap;
    int auth_calls;
    int auth_failed;
    int key_changed;
    int key_new;
    char fp[96];
    uint32_t next_id;
    int posix_rename;
    uint8_t *pkt;
    size_t pkt_len;
    sbuf out;
} sf_conn;

typedef struct {
    const uint8_t *p;
    size_t n;
    int bad;
} sf_rd;

typedef struct {
    uint32_t flags;
    int64_t size;
    uint32_t perms;
    int64_t mtime;
} sf_attrs;

typedef struct {
    uint8_t b[SF_HANDLE_MAX];
    uint32_t n;
} sf_handle;

static int set_err(sf_conn *c, const char *key)
{
    str_copy(c->err, c->cap, key);
    return -1;
}

static void put32(sbuf *b, uint32_t v)
{
    char x[4] = {(char)(v >> 24), (char)(v >> 16), (char)(v >> 8), (char)v};
    sb_putn(b, x, 4);
}

static void put64(sbuf *b, uint64_t v)
{
    put32(b, (uint32_t)(v >> 32));
    put32(b, (uint32_t)v);
}

static void putstr(sbuf *b, const void *s, size_t n)
{
    put32(b, (uint32_t)n);
    sb_putn(b, s, n);
}

static void putcstr(sbuf *b, const char *s)
{
    putstr(b, s, strlen(s));
}

static uint32_t rd32(sf_rd *r)
{
    if (r->bad || r->n < 4) {
        r->bad = 1;
        return 0;
    }
    uint32_t v = (uint32_t)r->p[0] << 24 | (uint32_t)r->p[1] << 16 | (uint32_t)r->p[2] << 8 | r->p[3];
    r->p += 4;
    r->n -= 4;
    return v;
}

static uint64_t rd64(sf_rd *r)
{
    uint64_t hi = rd32(r);
    return hi << 32 | rd32(r);
}

static const uint8_t *rdstr(sf_rd *r, uint32_t *len)
{
    *len = rd32(r);
    if (r->bad || r->n < *len) {
        r->bad = 1;
        *len = 0;
        return NULL;
    }
    const uint8_t *s = r->p;
    r->p += *len;
    r->n -= *len;
    return s;
}

static void rdattrs(sf_rd *r, sf_attrs *a)
{
    memset(a, 0, sizeof(*a));
    a->size = -1;
    a->flags = rd32(r);
    if (a->flags & AT_SIZE)
        a->size = (int64_t)rd64(r);
    if (a->flags & AT_UIDGID) {
        rd32(r);
        rd32(r);
    }
    if (a->flags & AT_PERMS)
        a->perms = rd32(r);
    if (a->flags & AT_TIMES) {
        rd32(r);
        a->mtime = rd32(r);
    }
    if (a->flags & AT_EXTENDED) {
        uint32_t count = rd32(r);
        for (uint32_t i = 0; i < count && !r->bad; i++) {
            uint32_t l;
            rdstr(r, &l);
            rdstr(r, &l);
        }
    }
}

static int is_dir(const sf_attrs *a)
{
    return (a->flags & AT_PERMS) && (a->perms & 0170000) == 0040000;
}

static int wolf_err(sf_conn *c, int e)
{
    if (e == WS_WANT_READ || e == WS_WANT_WRITE)
        return set_err(c, "error.timeout");
    return set_err(c, "error.network");
}

static int retry_worker(sf_conn *c, int64_t *deadline)
{
    if (now_mono_ms() > *deadline)
        return set_err(c, "error.timeout");
    int w = wolfSSH_worker(c->ssh, NULL);
    if (w == WS_FATAL_ERROR) {
        int e = wolfSSH_get_error(c->ssh);
        if (e != WS_REKEYING && e != WS_CHAN_RXD && e != WS_WINDOW_FULL && e != WS_SUCCESS)
            return wolf_err(c, e);
    }
    return 0;
}

static int sf_write(sf_conn *c, const uint8_t *p, size_t n)
{
    int64_t deadline = now_mono_ms() + NETIO_IO_MS;
    while (n > 0) {
        word32 take = n > SF_CHUNK ? SF_CHUNK : (word32)n;
        int r = wolfSSH_stream_send(c->ssh, (byte *)p, take);
        if (r > 0) {
            p += r;
            n -= (size_t)r;
            deadline = now_mono_ms() + NETIO_IO_MS;
            continue;
        }
        int e = r == WS_WINDOW_FULL || r == WS_REKEYING ? r : wolfSSH_get_error(c->ssh);
        if (e != WS_WINDOW_FULL && e != WS_REKEYING && e != WS_CHAN_RXD && e != WS_SUCCESS)
            return wolf_err(c, e);
        if (retry_worker(c, &deadline) != 0)
            return -1;
    }
    return 0;
}

static int sf_read(sf_conn *c, uint8_t *buf, size_t n)
{
    int64_t deadline = now_mono_ms() + NETIO_IO_MS;
    while (n > 0) {
        int r = wolfSSH_stream_read(c->ssh, buf, (word32)n);
        if (r > 0) {
            buf += r;
            n -= (size_t)r;
            deadline = now_mono_ms() + NETIO_IO_MS;
            continue;
        }
        int e = r == 0 ? WS_REKEYING : wolfSSH_get_error(c->ssh);
        if (e != WS_REKEYING && e != WS_CHAN_RXD && e != WS_SUCCESS)
            return wolf_err(c, e);
        if (now_mono_ms() > deadline)
            return set_err(c, "error.timeout");
        if (e == WS_REKEYING && retry_worker(c, &deadline) != 0)
            return -1;
    }
    return 0;
}

static void begin(sf_conn *c, int type, uint32_t id)
{
    sb_reset(&c->out);
    put32(&c->out, 0);
    sb_putc(&c->out, (char)type);
    if (type != FXP_INIT)
        put32(&c->out, id);
}

static int flush(sf_conn *c)
{
    if (c->out.oom)
        return set_err(c, "error.io");
    uint32_t len = (uint32_t)c->out.len - 4;
    uint8_t *p = (uint8_t *)c->out.p;
    p[0] = (uint8_t)(len >> 24);
    p[1] = (uint8_t)(len >> 16);
    p[2] = (uint8_t)(len >> 8);
    p[3] = (uint8_t)len;
    return sf_write(c, p, c->out.len);
}

static int recv_pkt(sf_conn *c)
{
    uint8_t hdr[4];
    if (sf_read(c, hdr, 4) != 0)
        return -1;
    uint32_t len = (uint32_t)hdr[0] << 24 | (uint32_t)hdr[1] << 16 | (uint32_t)hdr[2] << 8 | hdr[3];
    if (len < 1 || len > SF_MAX_PKT)
        return set_err(c, "error.network");
    if (sf_read(c, c->pkt, len) != 0)
        return -1;
    c->pkt_len = len;
    return 0;
}

static int pkt_id(sf_conn *c, uint32_t *id)
{
    if (c->pkt_len < 5 || c->pkt[0] == FXP_VERSION)
        return -1;
    *id = (uint32_t)c->pkt[1] << 24 | (uint32_t)c->pkt[2] << 16 | (uint32_t)c->pkt[3] << 8 | c->pkt[4];
    return 0;
}

static void pkt_body(sf_conn *c, sf_rd *r)
{
    r->p = c->pkt + 5;
    r->n = c->pkt_len - 5;
    r->bad = 0;
}

static int wait_reply(sf_conn *c, uint32_t id)
{
    for (;;) {
        if (recv_pkt(c) != 0)
            return -1;
        uint32_t got;
        if (pkt_id(c, &got) == 0 && got == id)
            return c->pkt[0];
    }
}

static int status_code(sf_conn *c, char *msg, size_t cap)
{
    sf_rd r;
    pkt_body(c, &r);
    uint32_t code = rd32(&r);
    uint32_t ml = 0;
    const uint8_t *m = rdstr(&r, &ml);
    if (msg) {
        snprintf(msg, cap, "%.*s", m ? (int)ml : 0, m ? (const char *)m : "");
        for (char *p = msg; *p; p++)
            if (*p >= 'A' && *p <= 'Z')
                *p = (char)(*p - 'A' + 'a');
    }
    return r.bad ? FX_FAILURE : (int)code;
}

static int status_err(sf_conn *c, int lookup)
{
    char msg[128];
    int code = status_code(c, msg, sizeof(msg));
    if (code == FX_NO_SUCH_FILE)
        return set_err(c, lookup ? "error.not_found" : "error.permission_denied");
    if (code == FX_NO_SPACE || code == FX_QUOTA || strstr(msg, "space") || strstr(msg, "quota"))
        return set_err(c, "error.no_space");
    if (code == FX_NO_CONNECTION || code == FX_CONNECTION_LOST)
        return set_err(c, "error.network");
    return set_err(c, "error.permission_denied");
}

static int expect_ok(sf_conn *c, uint32_t id, int lookup)
{
    int t = wait_reply(c, id);
    if (t < 0)
        return -1;
    if (t != FXP_STATUS)
        return set_err(c, "error.network");
    if (status_code(c, NULL, 0) == FX_OK)
        return 0;
    return status_err(c, lookup);
}

static int sf_path_op(sf_conn *c, int type, const char *path, int lookup)
{
    uint32_t id = c->next_id++;
    begin(c, type, id);
    putcstr(&c->out, path);
    if (type == FXP_MKDIR)
        put32(&c->out, 0);
    if (flush(c) != 0)
        return -1;
    return expect_ok(c, id, lookup);
}

static int sf_stat(sf_conn *c, const char *path, sf_attrs *a)
{
    uint32_t id = c->next_id++;
    begin(c, FXP_STAT, id);
    putcstr(&c->out, path);
    if (flush(c) != 0)
        return -1;
    int t = wait_reply(c, id);
    if (t < 0)
        return -1;
    if (t == FXP_STATUS)
        return status_err(c, 1);
    if (t != FXP_ATTRS)
        return set_err(c, "error.network");
    sf_rd r;
    pkt_body(c, &r);
    rdattrs(&r, a);
    return r.bad ? set_err(c, "error.network") : 0;
}

static int sf_open_handle(sf_conn *c, int type, const char *path, uint32_t pflags, sf_handle *h, int lookup)
{
    uint32_t id = c->next_id++;
    begin(c, type, id);
    putcstr(&c->out, path);
    if (type == FXP_OPEN) {
        put32(&c->out, pflags);
        put32(&c->out, 0);
    }
    if (flush(c) != 0)
        return -1;
    int t = wait_reply(c, id);
    if (t < 0)
        return -1;
    if (t == FXP_STATUS)
        return status_err(c, lookup);
    if (t != FXP_HANDLE)
        return set_err(c, "error.network");
    sf_rd r;
    pkt_body(c, &r);
    const uint8_t *p = rdstr(&r, &h->n);
    if (!p || h->n == 0 || h->n > SF_HANDLE_MAX)
        return set_err(c, "error.network");
    memcpy(h->b, p, h->n);
    return 0;
}

static int sf_close_handle(sf_conn *c, const sf_handle *h)
{
    uint32_t id = c->next_id++;
    begin(c, FXP_CLOSE, id);
    putstr(&c->out, h->b, h->n);
    if (flush(c) != 0)
        return -1;
    return expect_ok(c, id, 0);
}

static void quietly(sf_conn *c, int type, const char *path, const sf_handle *h)
{
    char scratch[64];
    char *err = c->err;
    size_t cap = c->cap;
    c->err = scratch;
    c->cap = sizeof(scratch);
    if (h)
        sf_close_handle(c, h);
    if (path)
        sf_path_op(c, type, path, 0);
    c->err = err;
    c->cap = cap;
}

static int sf_rename(sf_conn *c, const char *from, const char *to)
{
    uint32_t id = c->next_id++;
    if (c->posix_rename) {
        begin(c, FXP_EXTENDED, id);
        putcstr(&c->out, "posix-rename@openssh.com");
    } else {
        quietly(c, FXP_REMOVE, to, NULL);
        id = c->next_id++;
        begin(c, FXP_RENAME, id);
    }
    putcstr(&c->out, from);
    putcstr(&c->out, to);
    if (flush(c) != 0)
        return -1;
    return expect_ok(c, id, 0);
}

static void fingerprint(const uint8_t *key, size_t n, char *out, size_t cap)
{
    sha256_ctx s;
    uint8_t h[32];
    sha256_init(&s);
    sha256_update(&s, key, n);
    sha256_final(&s, h);
    char b64[48];
    b64_encode(b64, h, sizeof(h));
    size_t l = strlen(b64);
    while (l && b64[l - 1] == '=')
        b64[--l] = 0;
    snprintf(out, cap, "{\"fingerprint\":\"SHA256:%s\"}", b64);
}

static void store_name(const cloud_dest *d, char *out, size_t cap)
{
    snprintf(out, cap, "sftphk_%s", d->id);
}

static int host_key_cb(const byte *key, word32 n, void *ctx)
{
    sf_conn *c = ctx;
    fingerprint(key, n, c->fp, sizeof(c->fp));
    if (strcmp(c->d->id, DEST_PROBE) == 0)
        return 0;
    char name[64];
    store_name(c->d, name, sizeof(name));
    char *saved = NULL;
    size_t len = 0;
    if (token_store_load(name, &saved, &len) != 0 || !saved) {
        c->key_new = 1;
        return 0;
    }
    while (len && (saved[len - 1] == '\n' || saved[len - 1] == '\r' || saved[len - 1] == ' '))
        len--;
    int same = len == strlen(c->fp) && memcmp(saved, c->fp, len) == 0;
    free(saved);
    if (same)
        return 0;
    c->key_changed = 1;
    return 1;
}

static int auth_cb(byte type, WS_UserAuthData *data, void *ctx)
{
    sf_conn *c = ctx;
    if (type != WOLFSSH_USERAUTH_PASSWORD)
        return WOLFSSH_USERAUTH_FAILURE;
    if (c->auth_calls++ > 0) {
        c->auth_failed = 1;
        return WOLFSSH_USERAUTH_FAILURE;
    }
    data->sf.password.password = (const byte *)c->d->password;
    data->sf.password.passwordSz = (word32)strlen(c->d->password);
    return WOLFSSH_USERAUTH_SUCCESS;
}

static void sf_close(sf_conn *c)
{
    if (c->ssh) {
        if (c->fd >= 0)
            netio_timeouts(c->fd, 2000);
        wolfSSH_shutdown(c->ssh);
        wolfSSH_free(c->ssh);
    }
    if (c->ctx)
        wolfSSH_CTX_free(c->ctx);
    netio_close(c->fd);
    if (c->wolf)
        wolfSSH_Cleanup();
    free(c->pkt);
    sb_free(&c->out);
    memset(c, 0, sizeof(*c));
    c->fd = -1;
}

static int sf_handshake(sf_conn *c)
{
    int64_t deadline = now_mono_ms() + NETIO_IO_MS;
    for (;;) {
        if (wolfSSH_connect(c->ssh) == WS_SUCCESS)
            return 0;
        int e = wolfSSH_get_error(c->ssh);
        if (c->key_changed || e == WS_PUBKEY_REJECTED_E)
            return set_err(c, c->key_changed ? "error.host_key_changed" : "error.network");
        if (c->auth_failed || e == WS_USER_AUTH_E)
            return set_err(c, "error.login_failed");
        if ((e != WS_REKEYING && e != WS_CHAN_RXD) || now_mono_ms() > deadline)
            return c->auth_calls ? set_err(c, "error.login_failed") : wolf_err(c, e);
    }
}

static int sf_init(sf_conn *c)
{
    begin(c, FXP_INIT, 0);
    put32(&c->out, 3);
    if (flush(c) != 0 || recv_pkt(c) != 0)
        return -1;
    if (c->pkt[0] != FXP_VERSION)
        return set_err(c, "error.network");
    sf_rd r = {c->pkt + 1, c->pkt_len - 1, 0};
    rd32(&r);
    while (!r.bad && r.n > 0) {
        uint32_t nl, vl;
        const uint8_t *name = rdstr(&r, &nl);
        rdstr(&r, &vl);
        if (name && nl == 24 && memcmp(name, "posix-rename@openssh.com", 24) == 0)
            c->posix_rename = 1;
    }
    return 0;
}

static int sf_open(sf_conn *c, const cloud_dest *d, char *err, size_t cap)
{
    memset(c, 0, sizeof(*c));
    c->fd = -1;
    c->d = d;
    c->err = err;
    c->cap = cap;
    c->next_id = 1;
    sb_init(&c->out);
    c->pkt = malloc(SF_MAX_PKT);
    if (!c->pkt) {
        set_err(c, "error.io");
        sf_close(c);
        return -1;
    }
    if (wolfSSH_Init() != WS_SUCCESS) {
        set_err(c, "error.network");
        sf_close(c);
        return -1;
    }
    c->wolf = 1;
    c->fd = netio_connect(d->host, d->port > 0 ? d->port : 22, NETIO_CONNECT_MS, err, cap);
    if (c->fd < 0) {
        sf_close(c);
        return -1;
    }
    c->ctx = wolfSSH_CTX_new(WOLFSSH_ENDPOINT_CLIENT, NULL);
    c->ssh = c->ctx ? wolfSSH_new(c->ctx) : NULL;
    if (!c->ssh) {
        set_err(c, "error.network");
        sf_close(c);
        return -1;
    }
    wolfSSH_SetUserAuth(c->ctx, auth_cb);
    wolfSSH_CTX_SetPublicKeyCheck(c->ctx, host_key_cb);
    wolfSSH_SetUserAuthCtx(c->ssh, c);
    wolfSSH_SetPublicKeyCheckCtx(c->ssh, c);
    if (wolfSSH_SetUsername(c->ssh, d->user) != WS_SUCCESS ||
        wolfSSH_SetChannelType(c->ssh, WOLFSSH_SESSION_SUBSYSTEM, (byte *)"sftp", 4) != WS_SUCCESS ||
        wolfSSH_set_fd(c->ssh, c->fd) != WS_SUCCESS) {
        set_err(c, "error.login_failed");
        sf_close(c);
        return -1;
    }
    if (sf_handshake(c) != 0 || sf_init(c) != 0) {
        sf_close(c);
        return -1;
    }
    if (c->key_new) {
        char name[64];
        store_name(d, name, sizeof(name));
        token_store_save(name, c->fp, strlen(c->fp));
    }
    return 0;
}

static int join(char *out, size_t cap, const char *a, const char *b)
{
    if (!b[0])
        return snprintf(out, cap, "%s", a) >= (int)cap ? -1 : 0;
    if (!a[0])
        return snprintf(out, cap, "%s", b) >= (int)cap ? -1 : 0;
    size_t al = strlen(a);
    return snprintf(out, cap, "%s%s%s", a, a[al - 1] == '/' ? "" : "/", b) >= (int)cap ? -1 : 0;
}

static int full_path(sf_conn *c, const char *rel, char *out, size_t cap)
{
    char base[PS5T_PATH_MAX];
    str_copy(base, sizeof(base), c->d->path);
    size_t n = strlen(base);
    while (n > 1 && base[n - 1] == '/')
        base[--n] = 0;
    if (join(out, cap, base, rel) != 0)
        return set_err(c, "error.permission_denied");
    return 0;
}

static int valid_part(const char *s)
{
    return s && s[0] && strcmp(s, ".") != 0 && strcmp(s, "..") != 0 && !strchr(s, '/');
}

static int join_parts(const char *const *parts, int nparts, char *out, size_t cap)
{
    out[0] = 0;
    for (int i = 0; i < nparts; i++) {
        if (!valid_part(parts[i]))
            return -1;
        char tmp[CLOUD_ID_MAX];
        if (join(tmp, sizeof(tmp), out, parts[i]) != 0 || strlen(tmp) >= cap)
            return -1;
        str_copy(out, cap, tmp);
    }
    return 0;
}

static int dir_state(sf_conn *c, const char *path)
{
    sf_attrs a;
    char scratch[64];
    char *err = c->err;
    size_t cap = c->cap;
    c->err = scratch;
    c->cap = sizeof(scratch);
    int rc = sf_stat(c, path, &a);
    c->err = err;
    c->cap = cap;
    if (rc == 0)
        return is_dir(&a) ? 1 : 2;
    if (strcmp(scratch, "error.not_found") == 0)
        return 0;
    str_copy(c->err, c->cap, scratch);
    return -1;
}

static int mkpath(sf_conn *c, const char *path, int create)
{
    if (!path[0])
        return 0;
    int st = dir_state(c, path);
    if (st == 1)
        return 0;
    if (st < 0)
        return -1;
    if (st == 2)
        return set_err(c, "error.permission_denied");
    if (!create)
        return set_err(c, "error.not_found");
    char pre[PS5T_PATH_MAX];
    size_t len = strlen(path);
    for (size_t i = 1; i <= len; i++) {
        if ((i < len && path[i] != '/') || path[i - 1] == '/')
            continue;
        memcpy(pre, path, i);
        pre[i] = 0;
        st = dir_state(c, pre);
        if (st < 0)
            return -1;
        if (st == 2)
            return set_err(c, "error.permission_denied");
        if (st == 1)
            continue;
        if (sf_path_op(c, FXP_MKDIR, pre, 0) != 0) {
            char saved[64];
            str_copy(saved, sizeof(saved), c->err);
            if (dir_state(c, pre) != 1)
                return set_err(c, saved);
        }
    }
    return 0;
}

static int sf_ensure_common(const cloud_dest *d, const char *const *parts, int nparts, char *folder_id, size_t cap,
                            char *err, size_t ecap, int create)
{
    char rel[CLOUD_ID_MAX];
    if (join_parts(parts, nparts, rel, sizeof(rel)) != 0 || strlen(rel) >= cap) {
        str_copy(err, ecap, "error.permission_denied");
        return -1;
    }
    sf_conn c;
    if (sf_open(&c, d, err, ecap) != 0)
        return -1;
    char path[PS5T_PATH_MAX];
    int rc = full_path(&c, rel, path, sizeof(path));
    if (rc == 0)
        rc = mkpath(&c, path, create);
    sf_close(&c);
    if (rc == 0)
        str_copy(folder_id, cap, rel);
    return rc;
}

static int sftp_ensure_folder(const cloud_dest *d, const char *const *parts, int nparts, char *folder_id, size_t cap,
                              char *err, size_t ecap)
{
    return sf_ensure_common(d, parts, nparts, folder_id, cap, err, ecap, 1);
}

static int sftp_find_folder(const cloud_dest *d, const char *const *parts, int nparts, char *folder_id, size_t cap,
                            char *err, size_t ecap)
{
    return sf_ensure_common(d, parts, nparts, folder_id, cap, err, ecap, 0);
}

static void progress(job *j, int64_t done, int64_t total, int *last)
{
    if (!j || total <= 0)
        return;
    int pct = (int)(done * 100 / total);
    if (pct > 100)
        pct = 100;
    if (pct != *last) {
        *last = pct;
        job_progress(j, pct, NULL, NULL);
    }
}

typedef struct {
    int fd;
    const uint8_t *mem;
    size_t len;
} sf_src;

static int put_file(sf_conn *c, const char *path, const sf_src *src, int64_t total, job *j)
{
    sf_handle h;
    if (sf_open_handle(c, FXP_OPEN, path, PF_WRITE | PF_CREAT | PF_TRUNC, &h, 0) != 0)
        return -1;
    uint8_t *buf = malloc(SF_CHUNK);
    if (!buf) {
        quietly(c, FXP_REMOVE, path, &h);
        return set_err(c, "error.io");
    }
    uint32_t ids[SF_WINDOW];
    uint32_t lens[SF_WINDOW];
    int pending = 0;
    uint64_t off = 0;
    int64_t acked = 0;
    int last = -1;
    int eof = 0;
    int rc = 0;
    int cancelled = 0;
    while (rc == 0 && (!eof || pending > 0)) {
        while (rc == 0 && !eof && pending < SF_WINDOW) {
            if (j && job_cancelled(j)) {
                cancelled = 1;
                break;
            }
            ssize_t n;
            const uint8_t *p = buf;
            if (src->fd >= 0) {
                n = read(src->fd, buf, SF_CHUNK);
                if (n < 0 && errno == EINTR)
                    continue;
                if (n < 0) {
                    rc = set_err(c, "error.io");
                    break;
                }
            } else {
                size_t left = src->len - (size_t)off;
                n = (ssize_t)(left > SF_CHUNK ? SF_CHUNK : left);
                p = src->mem + off;
            }
            if (n == 0) {
                eof = 1;
                break;
            }
            uint32_t id = c->next_id++;
            begin(c, FXP_WRITE, id);
            putstr(&c->out, h.b, h.n);
            put64(&c->out, off);
            putstr(&c->out, p, (size_t)n);
            if (flush(c) != 0) {
                rc = -1;
                break;
            }
            ids[pending] = id;
            lens[pending] = (uint32_t)n;
            pending++;
            off += (uint64_t)n;
        }
        if (rc != 0 || cancelled || pending == 0)
            break;
        if (recv_pkt(c) != 0) {
            rc = -1;
            break;
        }
        uint32_t id;
        if (pkt_id(c, &id) != 0)
            continue;
        int slot = -1;
        for (int i = 0; i < pending; i++)
            if (ids[i] == id)
                slot = i;
        if (slot < 0)
            continue;
        if (c->pkt[0] != FXP_STATUS || status_code(c, NULL, 0) != FX_OK) {
            rc = c->pkt[0] == FXP_STATUS ? status_err(c, 0) : set_err(c, "error.network");
            break;
        }
        acked += lens[slot];
        ids[slot] = ids[pending - 1];
        lens[slot] = lens[pending - 1];
        pending--;
        progress(j, acked, total, &last);
    }
    free(buf);
    if (cancelled || rc != 0) {
        quietly(c, FXP_REMOVE, path, &h);
        return cancelled ? set_err(c, "error.cancelled") : -1;
    }
    if (sf_close_handle(c, &h) != 0) {
        quietly(c, FXP_REMOVE, path, NULL);
        return -1;
    }
    return 0;
}

static int sftp_check(const cloud_dest *d, char *err, size_t cap)
{
    sf_conn c;
    if (sf_open(&c, d, err, cap) != 0)
        return -1;
    char base[PS5T_PATH_MAX], probe[PS5T_PATH_MAX], name[64];
    snprintf(name, sizeof(name), "%s-%s", SF_PROBE, d->id);
    int rc = full_path(&c, "", base, sizeof(base));
    if (rc == 0)
        rc = mkpath(&c, base, 1);
    if (rc == 0 && join(probe, sizeof(probe), base, name) != 0)
        rc = set_err(&c, "error.permission_denied");
    if (rc == 0) {
        static const char data[] = "ps5-tools\n";
        sf_src src = {-1, (const uint8_t *)data, sizeof(data) - 1};
        rc = put_file(&c, probe, &src, (int64_t)src.len, NULL);
    }
    if (rc == 0)
        rc = sf_path_op(&c, FXP_REMOVE, probe, 0);
    sf_close(&c);
    return rc;
}

static int sftp_upload(const cloud_dest *d, const char *folder_id, const char *name, const char *local_path, job *j,
                       char *err, size_t cap)
{
    if (!valid_part(name)) {
        str_copy(err, cap, "error.permission_denied");
        return -1;
    }
    int lfd = fs_open_regular(local_path, O_RDONLY, 0);
    struct stat st;
    if (lfd < 0 || fstat(lfd, &st) != 0) {
        if (lfd >= 0)
            close(lfd);
        str_copy(err, cap, "error.io");
        return -1;
    }
    sf_conn c;
    if (sf_open(&c, d, err, cap) != 0) {
        close(lfd);
        return -1;
    }
    char dir[PS5T_PATH_MAX], final[PS5T_PATH_MAX], part[PS5T_PATH_MAX + 8];
    int rc = full_path(&c, folder_id, dir, sizeof(dir));
    if (rc == 0 && join(final, sizeof(final), dir, name) != 0)
        rc = set_err(&c, "error.permission_denied");
    if (rc == 0) {
        snprintf(part, sizeof(part), "%s.part", final);
        sf_src src = {lfd, NULL, 0};
        rc = put_file(&c, part, &src, (int64_t)st.st_size, j);
    }
    if (rc == 0) {
        rc = sf_rename(&c, part, final);
        if (rc != 0)
            quietly(&c, FXP_REMOVE, part, NULL);
    }
    close(lfd);
    sf_close(&c);
    return rc;
}

static int local_room(const char *local_path, int64_t need)
{
    if (need <= 0)
        return 1;
    char dir[PS5T_PATH_MAX];
    str_copy(dir, sizeof(dir), local_path);
    char *slash = strrchr(dir, '/');
    if (!slash)
        str_copy(dir, sizeof(dir), ".");
    else if (slash == dir)
        dir[1] = 0;
    else
        *slash = 0;
    int64_t avail = fs_avail_bytes(dir);
    return avail < 0 || avail >= need;
}

typedef struct {
    uint32_t id;
    uint64_t off;
    uint32_t len;
} sf_req;

static int send_read(sf_conn *c, const sf_handle *h, sf_req *q, uint64_t off, uint32_t len)
{
    q->id = c->next_id++;
    q->off = off;
    q->len = len;
    begin(c, FXP_READ, q->id);
    putstr(&c->out, h->b, h->n);
    put64(&c->out, off);
    put32(&c->out, len);
    return flush(c);
}

static int get_file(sf_conn *c, const sf_handle *h, int lfd, int64_t total, job *j)
{
    sf_req q[SF_WINDOW];
    int pending = 0;
    uint64_t next = 0;
    uint64_t limit = total >= 0 ? (uint64_t)total : UINT64_MAX;
    int64_t got = 0;
    int last = -1;
    int eof = 0;
    for (;;) {
        while (!eof && pending < SF_WINDOW && next < limit) {
            if (j && job_cancelled(j))
                return set_err(c, "error.cancelled");
            uint64_t left = limit - next;
            uint32_t len = left > SF_CHUNK ? SF_CHUNK : (uint32_t)left;
            if (send_read(c, h, &q[pending], next, len) != 0)
                return -1;
            pending++;
            next += len;
        }
        if (pending == 0)
            return 0;
        if (j && job_cancelled(j))
            return set_err(c, "error.cancelled");
        if (recv_pkt(c) != 0)
            return -1;
        uint32_t id;
        if (pkt_id(c, &id) != 0)
            continue;
        int slot = -1;
        for (int i = 0; i < pending; i++)
            if (q[i].id == id)
                slot = i;
        if (slot < 0)
            continue;
        sf_req r = q[slot];
        q[slot] = q[pending - 1];
        pending--;
        if (c->pkt[0] == FXP_STATUS) {
            if (status_code(c, NULL, 0) != FX_EOF)
                return status_err(c, 1);
            eof = 1;
            continue;
        }
        if (c->pkt[0] != FXP_DATA)
            return set_err(c, "error.network");
        sf_rd rd;
        pkt_body(c, &rd);
        uint32_t n = 0;
        const uint8_t *p = rdstr(&rd, &n);
        if (!p || n > r.len)
            return set_err(c, "error.network");
        size_t done = 0;
        while (done < n) {
            ssize_t w = pwrite(lfd, p + done, n - done, (off_t)(r.off + done));
            if (w < 0 && errno == EINTR)
                continue;
            if (w <= 0)
                return set_err(c, errno == ENOSPC ? "error.no_space" : "error.io");
            done += (size_t)w;
        }
        got += n;
        progress(j, got, total, &last);
        if (n == 0) {
            eof = 1;
            continue;
        }
        if (n < r.len && send_read(c, h, &q[pending], r.off + n, r.len - n) == 0)
            pending++;
        else if (n < r.len)
            return -1;
    }
}

static int sftp_download(const cloud_dest *d, const char *file_id, const char *local_path, job *j, char *err,
                         size_t cap)
{
    sf_conn c;
    if (sf_open(&c, d, err, cap) != 0)
        return -1;
    char path[PS5T_PATH_MAX];
    sf_attrs a;
    int rc = full_path(&c, file_id, path, sizeof(path));
    if (rc == 0)
        rc = sf_stat(&c, path, &a);
    if (rc == 0 && is_dir(&a))
        rc = set_err(&c, "error.not_found");
    if (rc == 0 && !local_room(local_path, a.size))
        rc = set_err(&c, "error.no_space");
    sf_handle h;
    if (rc == 0)
        rc = sf_open_handle(&c, FXP_OPEN, path, PF_READ, &h, 1);
    if (rc != 0) {
        sf_close(&c);
        return -1;
    }
    int lfd = fs_open_regular(local_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (lfd < 0)
        rc = set_err(&c, "error.io");
    else
        rc = get_file(&c, &h, lfd, a.size, j);
    if (rc != 0)
        quietly(&c, 0, NULL, &h);
    else
        rc = sf_close_handle(&c, &h);
    if (lfd >= 0 && close(lfd) != 0 && rc == 0)
        rc = set_err(&c, "error.io");
    if (rc != 0 && lfd >= 0)
        unlink(local_path);
    sf_close(&c);
    return rc;
}

static int sftp_list(const cloud_dest *d, const char *folder_id, cloud_file *out, int max, char *err, size_t cap)
{
    sf_conn c;
    if (sf_open(&c, d, err, cap) != 0)
        return -1;
    char path[PS5T_PATH_MAX];
    sf_handle h;
    int rc = full_path(&c, folder_id, path, sizeof(path));
    if (rc == 0)
        rc = sf_open_handle(&c, FXP_OPENDIR, path[0] ? path : ".", 0, &h, 1);
    if (rc != 0) {
        sf_close(&c);
        return -1;
    }
    int n = 0;
    while (rc == 0) {
        uint32_t id = c.next_id++;
        begin(&c, FXP_READDIR, id);
        putstr(&c.out, h.b, h.n);
        if (flush(&c) != 0) {
            rc = -1;
            break;
        }
        int t = wait_reply(&c, id);
        if (t < 0) {
            rc = -1;
            break;
        }
        if (t == FXP_STATUS) {
            if (status_code(&c, NULL, 0) != FX_EOF)
                rc = status_err(&c, 1);
            break;
        }
        if (t != FXP_NAME) {
            rc = set_err(&c, "error.network");
            break;
        }
        sf_rd r;
        pkt_body(&c, &r);
        uint32_t count = rd32(&r);
        for (uint32_t i = 0; i < count && !r.bad; i++) {
            uint32_t nl, ll;
            const uint8_t *name = rdstr(&r, &nl);
            const uint8_t *longname = rdstr(&r, &ll);
            sf_attrs a;
            rdattrs(&r, &a);
            if (r.bad || !name || n >= max)
                continue;
            char nm[256];
            snprintf(nm, sizeof(nm), "%.*s", (int)nl, (const char *)name);
            if (!nm[0] || strcmp(nm, ".") == 0 || strcmp(nm, "..") == 0)
                continue;
            cloud_file *f = &out[n];
            memset(f, 0, sizeof(*f));
            str_copy(f->name, sizeof(f->name), nm);
            if (join(f->id, sizeof(f->id), folder_id, nm) != 0)
                continue;
            f->size = a.size > 0 ? a.size : 0;
            f->is_folder = (a.flags & AT_PERMS) ? is_dir(&a) : (longname && ll > 0 && longname[0] == 'd');
            if (a.flags & AT_TIMES)
                time_iso(f->created, sizeof(f->created), a.mtime);
            n++;
        }
        if (r.bad)
            rc = set_err(&c, "error.network");
    }
    if (rc == 0)
        rc = sf_close_handle(&c, &h);
    else
        quietly(&c, 0, NULL, &h);
    sf_close(&c);
    return rc == 0 ? n : -1;
}

static int sftp_remove(const cloud_dest *d, const char *file_id, char *err, size_t cap)
{
    sf_conn c;
    if (sf_open(&c, d, err, cap) != 0)
        return -1;
    char path[PS5T_PATH_MAX];
    int rc = full_path(&c, file_id, path, sizeof(path));
    if (rc == 0)
        rc = sf_path_op(&c, FXP_REMOVE, path, 1);
    sf_close(&c);
    return rc;
}

const cloud_provider cloud_sftp = {
    .id = "sftp",
    .name_key = "provider.sftp",
    .needs_link = 0,
    .default_port = 22,
    .check = sftp_check,
    .ensure_folder = sftp_ensure_folder,
    .find_folder = sftp_find_folder,
    .upload = sftp_upload,
    .list = sftp_list,
    .download = sftp_download,
    .remove = sftp_remove,
};
