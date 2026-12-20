#include "sshd.h"
#include "../core/auth.h"
#include "../core/changes.h"
#include "../core/log.h"
#include "../core/sha256.h"
#include "../core/fspolicy.h"
#include "../core/vfs.h"
#include "../platform/platform.h"

#include <wolfssh/ssh.h>
#include <wolfssh/keygen.h>
#include <wolfssl/wolfcrypt/ed25519.h>
#include <wolfssl/wolfcrypt/asn_public.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#ifndef PS5T_VERSION
#define PS5T_VERSION "dev"
#endif

#define SSH_AUTH_SEC 30
#define SSH_CHUNK (32 * 1024)
#define SFTP_MAX_PACKET (1024 * 1024)
#define SFTP_MAX_READ (256 * 1024)
#define SFTP_HANDLES 32
#define SH_LINE 2048
#define SH_ARGS 32

enum {
    FX_INIT = 1,
    FX_VERSION = 2,
    FX_OPEN = 3,
    FX_CLOSE = 4,
    FX_READ = 5,
    FX_WRITE = 6,
    FX_LSTAT = 7,
    FX_FSTAT = 8,
    FX_SETSTAT = 9,
    FX_FSETSTAT = 10,
    FX_OPENDIR = 11,
    FX_READDIR = 12,
    FX_REMOVE = 13,
    FX_MKDIR = 14,
    FX_RMDIR = 15,
    FX_REALPATH = 16,
    FX_STAT = 17,
    FX_RENAME = 18,
    FX_READLINK = 19,
    FX_SYMLINK = 20,
    FX_STATUS = 101,
    FX_HANDLE = 102,
    FX_DATA = 103,
    FX_NAME = 104,
    FX_ATTRS = 105,
    FX_EXTENDED = 200,
    FX_EXTENDED_REPLY = 201,
};

enum {
    ST_OK = 0,
    ST_EOF = 1,
    ST_NO_SUCH_FILE = 2,
    ST_PERMISSION_DENIED = 3,
    ST_FAILURE = 4,
    ST_BAD_MESSAGE = 5,
    ST_OP_UNSUPPORTED = 8,
};

#define AT_SIZE 0x1u
#define AT_UIDGID 0x2u
#define AT_PERM 0x4u
#define AT_TIME 0x8u
#define AT_EXT 0x80000000u

#define PF_READ 0x1u
#define PF_WRITE 0x2u
#define PF_APPEND 0x4u
#define PF_CREAT 0x8u
#define PF_TRUNC 0x10u
#define PF_EXCL 0x20u

typedef struct {
    int used;
    int fd;
    int append;
    int writable;
    uint64_t since;
    DIR *dir;
    char norm[PS5T_PATH_MAX];
    char real[PS5T_PATH_MAX];
} sftp_handle;

#define SFTP_SPACE_EVERY (64ull << 20)
#define SFTP_GAP_MAX (64ull << 20)

static void parent_dir(const char *path, char *out, size_t cap)
{
    str_copy(out, cap, path);
    char *sl = strrchr(out, '/');
    if (sl && sl != out)
        *sl = 0;
    else if (sl)
        sl[1] = 0;
}

typedef struct {
    tb_client *c;
    WOLFSSH *ssh;
    int pty;
    int failed_auth;
    int64_t idle_until;
    char cwd[PS5T_PATH_MAX];
    uint8_t *rbuf;
    sftp_handle h[SFTP_HANDLES];
} ssh_sess;

typedef struct {
    const uint8_t *p;
    size_t n;
    size_t i;
    int bad;
} rd;

static void ssh_session(tb_client *c);

static tb_server g_srv = {
    .name = "ssh",
    .max_clients = 4,
    .fn = ssh_session,
    .lock = PTHREAD_MUTEX_INITIALIZER,
    .cond = PTHREAD_COND_INITIALIZER,
    .listen_fd = -1,
    .wake = {-1, -1},
};

static pthread_mutex_t g_key_lock = PTHREAD_MUTEX_INITIALIZER;
static WOLFSSH_CTX *g_ctx;
static int g_wolf_init;
static char g_fp[96];

int ps5t_wolf_rand_block(unsigned char *out, unsigned int sz)
{
    arc4random_buf(out, sz);
    return 0;
}

#ifdef __PROSPERO__
int accept4(int fd, struct sockaddr *addr, socklen_t *len, int flags)
{
    int c = accept(fd, addr, len);
    if (c >= 0 && (flags & SOCK_CLOEXEC))
        fcntl(c, F_SETFD, FD_CLOEXEC);
    return c;
}
#endif

tb_server *sshd_server(void)
{
    return &g_srv;
}

static void b64(char *out, size_t cap, const uint8_t *in, size_t n)
{
    static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0;
    for (size_t i = 0; i < n && o + 5 < cap; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < n)
            v |= (uint32_t)in[i + 1] << 8;
        if (i + 2 < n)
            v |= in[i + 2];
        out[o++] = t[(v >> 18) & 63];
        out[o++] = t[(v >> 12) & 63];
        if (i + 1 < n)
            out[o++] = t[(v >> 6) & 63];
        if (i + 2 < n)
            out[o++] = t[v & 63];
    }
    out[o] = 0;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static int key_fingerprint(const uint8_t *der, size_t len, char *out, size_t cap)
{
    ed25519_key key;
    if (wc_ed25519_init(&key) != 0)
        return -1;
    word32 idx = 0;
    uint8_t pub[ED25519_PUB_KEY_SIZE];
    word32 plen = sizeof(pub);
    int rc = -1;
    if (wc_Ed25519PrivateKeyDecode(der, &idx, &key, (word32)len) == 0 && wc_ed25519_export_public(&key, pub, &plen) == 0 &&
        plen == ED25519_PUB_KEY_SIZE) {
        static const char kt[] = "ssh-ed25519";
        uint8_t blob[4 + sizeof(kt) - 1 + 4 + ED25519_PUB_KEY_SIZE];
        put32(blob, sizeof(kt) - 1);
        memcpy(blob + 4, kt, sizeof(kt) - 1);
        put32(blob + 4 + sizeof(kt) - 1, ED25519_PUB_KEY_SIZE);
        memcpy(blob + 8 + sizeof(kt) - 1, pub, ED25519_PUB_KEY_SIZE);
        uint8_t h[32];
        sha256_ctx sc;
        sha256_init(&sc);
        sha256_update(&sc, blob, sizeof(blob));
        sha256_final(&sc, h);
        char enc[64];
        b64(enc, sizeof(enc), h, sizeof(h));
        snprintf(out, cap, "SHA256:%s", enc);
        rc = 0;
    }
    wc_ed25519_free(&key);
    return rc;
}

static int load_host_key(uint8_t *der, size_t cap, size_t *len)
{
    char dir[PS5T_PATH_MAX], path[PS5T_PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/secure", ps5t_data_dir());
    if (fs_mkdirs(dir, 0700) != 0)
        return -1;
    chmod(dir, 0700);
    snprintf(path, sizeof(path), "%s/ssh_host_key", dir);
    char *text = NULL;
    size_t n = 0;
    if (fs_read_all(path, &text, &n, cap) == 0 && n > 0) {
        memcpy(der, text, n);
        free(text);
        char fp[96];
        if (key_fingerprint(der, n, fp, sizeof(fp)) == 0) {
            *len = n;
            return 0;
        }
        log_msg("ssh: host key unreadable, generating a new one");
    } else {
        free(text);
    }
    int r = wolfSSH_MakeEd25519Key(der, (word32)cap, WOLFSSH_ED25519KEY);
    if (r <= 0)
        return -1;
    if (fs_write_atomic(path, der, (size_t)r, 0600) != 0)
        return -1;
    log_msg("ssh: generated host key");
    *len = (size_t)r;
    return 0;
}

static int auth_types(WOLFSSH *ssh, void *ctx)
{
    return WOLFSSH_USERAUTH_PASSWORD;
}

static int user_auth(byte type, WS_UserAuthData *d, void *ctx)
{
    ssh_sess *s = ctx;
    if (type != WOLFSSH_USERAUTH_PASSWORD || !d || !s)
        return WOLFSSH_USERAUTH_FAILURE;
    char user[64], pass[256];
    if (d->usernameSz >= sizeof(user) || d->sf.password.passwordSz >= sizeof(pass))
        return WOLFSSH_USERAUTH_FAILURE;
    memcpy(user, d->username, d->usernameSz);
    user[d->usernameSz] = 0;
    memcpy(pass, d->sf.password.password, d->sf.password.passwordSz);
    pass[d->sf.password.passwordSz] = 0;
    char peer[AUTH_PEER_LEN];
    auth_peer_name(s->c->fd, peer, sizeof(peer));
    int ok = auth_check_peer(user, pass, peer);
    memset(pass, 0, sizeof(pass));
    if (ok) {
        log_msg("ssh: %s logged in", user);
        return WOLFSSH_USERAUTH_SUCCESS;
    }
    s->failed_auth++;
    log_msg("ssh: failed login");
    for (int i = 0; i < 10 && !tb_server_stopping(s->c); i++)
        sleep_ms(100);
    return WOLFSSH_USERAUTH_INVALID_PASSWORD;
}

static int subsys_req(WOLFSSH_CHANNEL *ch, void *ctx)
{
    const char *cmd = wolfSSH_ChannelGetSessionCommand(ch);
    return cmd && wolfSSH_ChannelGetSessionCommandSz(ch) == 4 && strcmp(cmd, "sftp") == 0 ? 0 : 1;
}

int sshd_prepare(char *err, size_t cap)
{
    pthread_mutex_lock(&g_key_lock);
    if (g_ctx) {
        pthread_mutex_unlock(&g_key_lock);
        return 0;
    }
    if (!g_wolf_init) {
        if (wolfSSH_Init() != WS_SUCCESS) {
            pthread_mutex_unlock(&g_key_lock);
            str_copy(err, cap, "error.ssh_init_failed");
            return -1;
        }
        g_wolf_init = 1;
    }
    uint8_t der[512];
    size_t len = 0;
    char fp[96] = "";
    if (load_host_key(der, sizeof(der), &len) != 0 || key_fingerprint(der, len, fp, sizeof(fp)) != 0) {
        pthread_mutex_unlock(&g_key_lock);
        log_msg("ssh: cannot load or create the host key");
        str_copy(err, cap, "error.ssh_host_key");
        return -1;
    }
    WOLFSSH_CTX *ctx = wolfSSH_CTX_new(WOLFSSH_ENDPOINT_SERVER, NULL);
    if (!ctx || wolfSSH_CTX_UsePrivateKey_buffer(ctx, der, (word32)len, WOLFSSH_FORMAT_ASN1) != WS_SUCCESS) {
        if (ctx)
            wolfSSH_CTX_free(ctx);
        memset(der, 0, sizeof(der));
        pthread_mutex_unlock(&g_key_lock);
        log_msg("ssh: host key rejected");
        str_copy(err, cap, "error.ssh_host_key");
        return -1;
    }
    memset(der, 0, sizeof(der));
    wolfSSH_SetUserAuth(ctx, user_auth);
    wolfSSH_SetUserAuthTypes(ctx, auth_types);
    wolfSSH_CTX_SetChannelReqSubsysCb(ctx, subsys_req);
    wolfSSH_CTX_SetMaxAuthAttempts(ctx, 3);
    g_ctx = ctx;
    str_copy(g_fp, sizeof(g_fp), fp);
    pthread_mutex_unlock(&g_key_lock);
    log_msg("ssh: host key %s", fp);
    return 0;
}

void sshd_fingerprint(char *out, size_t cap)
{
    pthread_mutex_lock(&g_key_lock);
    str_copy(out, cap, g_fp);
    pthread_mutex_unlock(&g_key_lock);
}

void sshd_release(void)
{
    pthread_mutex_lock(&g_key_lock);
    if (g_ctx && tb_server_clients(&g_srv) == 0) {
        wolfSSH_CTX_free(g_ctx);
        g_ctx = NULL;
        if (g_wolf_init) {
            wolfSSH_Cleanup();
            g_wolf_init = 0;
        }
    }
    pthread_mutex_unlock(&g_key_lock);
}

static int retryable(int e)
{
    return e == WS_WANT_READ || e == WS_WANT_WRITE || e == WS_REKEYING || e == WS_WINDOW_FULL || e == WS_CHAN_RXD ||
           e == WS_SUCCESS;
}

static int alive(ssh_sess *s)
{
    if (tb_server_stopping(s->c))
        return 0;
    return now_mono() <= s->idle_until;
}

static int ch_send(ssh_sess *s, const void *data, size_t n)
{
    const uint8_t *p = data;
    while (n > 0) {
        word32 take = n > SSH_CHUNK ? SSH_CHUNK : (word32)n;
        int r = wolfSSH_stream_send(s->ssh, (byte *)p, take);
        if (r > 0) {
            p += r;
            n -= (size_t)r;
            s->idle_until = now_mono() + TB_IDLE_SEC;
            continue;
        }
        int e = r < 0 ? wolfSSH_get_error(s->ssh) : WS_SUCCESS;
        if (r == WS_WINDOW_FULL || r == WS_REKEYING || r == WS_WANT_WRITE)
            e = r;
        if (!retryable(e) || !alive(s))
            return -1;
        int w = wolfSSH_worker(s->ssh, NULL);
        if (w < 0 && !retryable(w) && w != WS_FATAL_ERROR)
            return -1;
        if (w == WS_FATAL_ERROR && !retryable(wolfSSH_get_error(s->ssh)))
            return -1;
    }
    return 0;
}

static int ch_read(ssh_sess *s, uint8_t *buf, size_t cap)
{
    for (;;) {
        if (!alive(s))
            return -1;
        int r = wolfSSH_stream_read(s->ssh, buf, (word32)cap);
        if (r > 0) {
            s->idle_until = now_mono() + TB_IDLE_SEC;
            return r;
        }
        int e = r == 0 ? WS_REKEYING : wolfSSH_get_error(s->ssh);
        if (e == WS_EOF)
            return 0;
        if (e == WS_REKEYING || e == WS_WANT_WRITE) {
            int w = wolfSSH_worker(s->ssh, NULL);
            if (w == WS_FATAL_ERROR && !retryable(wolfSSH_get_error(s->ssh)))
                return -1;
            continue;
        }
        if (e == WS_WANT_READ || e == WS_CHAN_RXD)
            continue;
        return -1;
    }
}

static void finish(ssh_sess *s, int status)
{
    wolfSSH_stream_exit(s->ssh, status);
    int64_t until = now_mono() + 2;
    while (now_mono() <= until && !tb_server_stopping(s->c)) {
        int w = wolfSSH_worker(s->ssh, NULL);
        if (w == WS_FATAL_ERROR)
            w = wolfSSH_get_error(s->ssh);
        if (w < 0 && !retryable(w) && w != WS_CHANNEL_CLOSED && w != WS_EOF && w != WS_EXTDATA)
            break;
    }
}

static int resolve(const char *base, const char *path, char *norm, char *real)
{
    if (vfs_resolve(base, path, norm, PS5T_PATH_MAX, real, PS5T_PATH_MAX) != 0)
        return -1;
    return vfs_is_private(norm) ? -2 : 0;
}

static uint32_t rd32(rd *r)
{
    if (r->i + 4 > r->n) {
        r->bad = 1;
        return 0;
    }
    const uint8_t *p = r->p + r->i;
    r->i += 4;
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint64_t rd64(rd *r)
{
    uint64_t hi = rd32(r);
    return (hi << 32) | rd32(r);
}

static const uint8_t *rdstr(rd *r, uint32_t *len)
{
    uint32_t l = rd32(r);
    if (r->bad || l > r->n - r->i) {
        r->bad = 1;
        *len = 0;
        return NULL;
    }
    const uint8_t *p = r->p + r->i;
    r->i += l;
    *len = l;
    return p;
}

static int rdcstr(rd *r, char *out, size_t cap)
{
    uint32_t l = 0;
    const uint8_t *p = rdstr(r, &l);
    if (!p || l >= cap || memchr(p, 0, l)) {
        r->bad = 1;
        return -1;
    }
    memcpy(out, p, l);
    out[l] = 0;
    return 0;
}

typedef struct {
    uint32_t flags;
    uint64_t size;
    uint32_t perm;
    uint32_t atime;
    uint32_t mtime;
} fx_attrs;

static void rdattrs(rd *r, fx_attrs *a)
{
    memset(a, 0, sizeof(*a));
    a->flags = rd32(r);
    if (a->flags & AT_SIZE)
        a->size = rd64(r);
    if (a->flags & AT_UIDGID) {
        rd32(r);
        rd32(r);
    }
    if (a->flags & AT_PERM)
        a->perm = rd32(r);
    if (a->flags & AT_TIME) {
        a->atime = rd32(r);
        a->mtime = rd32(r);
    }
    if (a->flags & AT_EXT) {
        uint32_t cnt = rd32(r);
        for (uint32_t i = 0; i < cnt && !r->bad; i++) {
            uint32_t l;
            rdstr(r, &l);
            rdstr(r, &l);
        }
    }
}

static void w32(sbuf *b, uint32_t v)
{
    uint8_t p[4];
    put32(p, v);
    sb_putn(b, (const char *)p, 4);
}

static void w64(sbuf *b, uint64_t v)
{
    w32(b, (uint32_t)(v >> 32));
    w32(b, (uint32_t)v);
}

static void wstr(sbuf *b, const void *s, size_t n)
{
    w32(b, (uint32_t)n);
    sb_putn(b, s, n);
}

static void wcstr(sbuf *b, const char *s)
{
    wstr(b, s, strlen(s));
}

static void wattrs(sbuf *b, const struct stat *st)
{
    w32(b, AT_SIZE | AT_UIDGID | AT_PERM | AT_TIME);
    w64(b, (uint64_t)st->st_size);
    w32(b, (uint32_t)st->st_uid);
    w32(b, (uint32_t)st->st_gid);
    w32(b, (uint32_t)st->st_mode);
    w32(b, (uint32_t)st->st_atime);
    w32(b, (uint32_t)st->st_mtime);
}

static void begin(sbuf *b, int type, uint32_t id)
{
    sb_reset(b);
    w32(b, 0);
    sb_putc(b, (char)type);
    w32(b, id);
}

static int flush_pkt(ssh_sess *s, sbuf *b)
{
    if (b->oom)
        return -1;
    put32((uint8_t *)b->p, (uint32_t)(b->len - 4));
    return ch_send(s, b->p, b->len);
}

static int send_status(ssh_sess *s, sbuf *b, uint32_t id, uint32_t code)
{
    static const char *const msg[] = {"Success", "End of file", "No such file", "Permission denied", "Failure",
                                      "Bad message", "No connection", "Connection lost", "Operation unsupported"};
    begin(b, FX_STATUS, id);
    w32(b, code);
    wcstr(b, code < 9 ? msg[code] : "Failure");
    wcstr(b, "");
    return flush_pkt(s, b);
}

static uint32_t errno_status(int e)
{
    if (e == ENOENT || e == ENOTDIR)
        return ST_NO_SUCH_FILE;
    if (e == EACCES || e == EPERM || e == EROFS)
        return ST_PERMISSION_DENIED;
    return ST_FAILURE;
}

static int send_errno(ssh_sess *s, sbuf *b, uint32_t id)
{
    return send_status(s, b, id, errno_status(errno));
}

static sftp_handle *get_handle(ssh_sess *s, rd *r)
{
    uint32_t l = 0;
    const uint8_t *p = rdstr(r, &l);
    if (!p || l != 4 || memcmp(p, "fh", 2) != 0)
        return NULL;
    int idx = (p[2] - '0') * 10 + (p[3] - '0');
    if (idx < 0 || idx >= SFTP_HANDLES || !s->h[idx].used)
        return NULL;
    return &s->h[idx];
}

static int new_handle(ssh_sess *s)
{
    for (int i = 0; i < SFTP_HANDLES; i++) {
        if (!s->h[i].used) {
            memset(&s->h[i], 0, sizeof(s->h[i]));
            s->h[i].used = 1;
            s->h[i].fd = -1;
            return i;
        }
    }
    return -1;
}

static void free_handle(sftp_handle *h)
{
    if (h->fd >= 0)
        close(h->fd);
    if (h->dir)
        closedir(h->dir);
    h->used = 0;
    h->fd = -1;
    h->dir = NULL;
}

static int send_handle(ssh_sess *s, sbuf *b, uint32_t id, int idx)
{
    char hs[5];
    snprintf(hs, sizeof(hs), "fh%02d", idx);
    begin(b, FX_HANDLE, id);
    wstr(b, hs, 4);
    return flush_pkt(s, b);
}

static int path_arg(ssh_sess *s, sbuf *b, uint32_t id, rd *r, char *norm, char *real, int *done)
{
    char path[PS5T_PATH_MAX];
    *done = 1;
    if (rdcstr(r, path, sizeof(path)) != 0)
        return send_status(s, b, id, ST_BAD_MESSAGE);
    int rc = resolve("/", path, norm, real);
    if (rc == -2)
        return send_status(s, b, id, ST_PERMISSION_DENIED);
    if (rc != 0)
        return send_status(s, b, id, ST_NO_SUCH_FILE);
    *done = 0;
    return 0;
}

static void apply_attrs(const char *real, int fd, const fx_attrs *a)
{
    if (a->flags & AT_SIZE) {
        if (fd >= 0)
            (void)!ftruncate(fd, (off_t)a->size);
        else
            (void)!truncate(real, (off_t)a->size);
    }
    if (a->flags & AT_PERM) {
        if (fd >= 0)
            fchmod(fd, (mode_t)(a->perm & 0777));
        else
            chmod(real, (mode_t)(a->perm & 0777));
    }
    if (a->flags & AT_TIME) {
        struct timeval tv[2];
        tv[0].tv_sec = a->atime;
        tv[0].tv_usec = 0;
        tv[1].tv_sec = a->mtime;
        tv[1].tv_usec = 0;
        if (fd >= 0)
            futimes(fd, tv);
        else
            utimes(real, tv);
    }
}

static int fx_open(ssh_sess *s, sbuf *b, uint32_t id, rd *r)
{
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    int done;
    int rc = path_arg(s, b, id, r, norm, real, &done);
    if (done)
        return rc;
    uint32_t pf = rd32(r);
    fx_attrs a;
    rdattrs(r, &a);
    if (r->bad)
        return send_status(s, b, id, ST_BAD_MESSAGE);
    int flags = (pf & PF_READ) && (pf & PF_WRITE) ? O_RDWR : (pf & PF_WRITE) ? O_WRONLY : O_RDONLY;
    if (pf & PF_CREAT)
        flags |= O_CREAT;
    if (pf & PF_TRUNC)
        flags |= O_TRUNC;
    if (pf & PF_EXCL)
        flags |= O_EXCL;
    if (pf & PF_APPEND)
        flags |= O_APPEND;
    struct stat st;
    int wants = (pf & (PF_WRITE | PF_CREAT | PF_TRUNC | PF_APPEND)) != 0;
    if (wants && !fsp_may_write(norm))
        return send_status(s, b, id, ST_PERMISSION_DENIED);
    if ((wants ? lstat(real, &st) : stat(real, &st)) == 0 && !S_ISREG(st.st_mode))
        return send_status(s, b, id, ST_FAILURE);
    if (wants) {
        char dir[PS5T_PATH_MAX];
        parent_dir(real, dir, sizeof(dir));
        if (!fs_space_ok(dir, 0, fsp_space_margin(norm)))
            return send_status(s, b, id, ST_FAILURE);
    }
    int idx = new_handle(s);
    if (idx < 0)
        return send_status(s, b, id, ST_FAILURE);
    int fd = fs_open_regular(real, flags, (a.flags & AT_PERM) ? (mode_t)(a.perm & 0777) : 0666);
    if (fd < 0) {
        s->h[idx].used = 0;
        return send_errno(s, b, id);
    }
    s->h[idx].fd = fd;
    s->h[idx].append = (pf & PF_APPEND) != 0;
    s->h[idx].writable = (pf & (PF_WRITE | PF_APPEND)) != 0;
    s->h[idx].since = 0;
    str_copy(s->h[idx].norm, sizeof(s->h[idx].norm), norm);
    str_copy(s->h[idx].real, sizeof(s->h[idx].real), real);
    return send_handle(s, b, id, idx);
}

static int fx_opendir(ssh_sess *s, sbuf *b, uint32_t id, rd *r)
{
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    int done;
    int rc = path_arg(s, b, id, r, norm, real, &done);
    if (done)
        return rc;
    int idx = new_handle(s);
    if (idx < 0)
        return send_status(s, b, id, ST_FAILURE);
    DIR *d = opendir(real);
    if (!d) {
        s->h[idx].used = 0;
        return send_errno(s, b, id);
    }
    s->h[idx].dir = d;
    str_copy(s->h[idx].norm, sizeof(s->h[idx].norm), norm);
    str_copy(s->h[idx].real, sizeof(s->h[idx].real), real);
    return send_handle(s, b, id, idx);
}

static int fx_readdir(ssh_sess *s, sbuf *b, uint32_t id, rd *r)
{
    sftp_handle *h = get_handle(s, r);
    if (!h || !h->dir)
        return send_status(s, b, id, ST_FAILURE);
    sbuf names;
    sb_init(&names);
    uint32_t count = 0;
    int64_t now = now_unix();
    struct dirent *e;
    while (count < 100 && names.len < 128 * 1024 && (e = readdir(h->dir)) != NULL) {
        char cn[PS5T_PATH_MAX], cr[PS5T_PATH_MAX];
        if (vfs_resolve(h->norm, e->d_name, cn, sizeof(cn), cr, sizeof(cr)) != 0)
            continue;
        if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0 && vfs_is_private(cn))
            continue;
        struct stat st;
        if (lstat(strcmp(e->d_name, ".") == 0 ? h->real : cr, &st) != 0)
            continue;
        sbuf ln;
        sb_init(&ln);
        tb_ls_line(&ln, e->d_name, &st, now);
        wcstr(&names, e->d_name);
        wstr(&names, ln.p ? ln.p : "", ln.len);
        wattrs(&names, &st);
        sb_free(&ln);
        count++;
    }
    if (count == 0) {
        sb_free(&names);
        return send_status(s, b, id, ST_EOF);
    }
    begin(b, FX_NAME, id);
    w32(b, count);
    sb_putn(b, names.p, names.len);
    sb_free(&names);
    return flush_pkt(s, b);
}

static int fx_read(ssh_sess *s, sbuf *b, uint32_t id, rd *r)
{
    sftp_handle *h = get_handle(s, r);
    uint64_t off = rd64(r);
    uint32_t len = rd32(r);
    if (!h || h->fd < 0 || r->bad)
        return send_status(s, b, id, ST_FAILURE);
    if (len > SFTP_MAX_READ)
        len = SFTP_MAX_READ;
    ssize_t got = pread(h->fd, s->rbuf, len, (off_t)off);
    if (got < 0)
        return send_errno(s, b, id);
    if (got == 0)
        return send_status(s, b, id, ST_EOF);
    begin(b, FX_DATA, id);
    wstr(b, s->rbuf, (size_t)got);
    return flush_pkt(s, b);
}

static int fx_write(ssh_sess *s, sbuf *b, uint32_t id, rd *r)
{
    sftp_handle *h = get_handle(s, r);
    uint64_t off = rd64(r);
    uint32_t len = 0;
    const uint8_t *p = rdstr(r, &len);
    if (!h || h->fd < 0 || !p || !h->writable)
        return send_status(s, b, id, ST_FAILURE);
    if (!h->append) {
        struct stat st;
        if (fstat(h->fd, &st) != 0 || off > (uint64_t)st.st_size + SFTP_GAP_MAX)
            return send_status(s, b, id, ST_FAILURE);
    }
    h->since += len;
    if (h->since >= SFTP_SPACE_EVERY) {
        h->since = 0;
        char dir[PS5T_PATH_MAX];
        parent_dir(h->real, dir, sizeof(dir));
        if (!fs_space_ok(dir, len, fsp_space_margin(h->norm)))
            return send_status(s, b, id, ST_FAILURE);
    }
    while (len > 0) {
        ssize_t w = h->append ? write(h->fd, p, len) : pwrite(h->fd, p, len, (off_t)off);
        if (w < 0 && errno == EINTR)
            continue;
        if (w <= 0)
            return send_errno(s, b, id);
        p += w;
        len -= (uint32_t)w;
        off += (uint64_t)w;
    }
    return send_status(s, b, id, ST_OK);
}

static int fx_stat(ssh_sess *s, sbuf *b, uint32_t id, rd *r, int follow)
{
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    int done;
    int rc = path_arg(s, b, id, r, norm, real, &done);
    if (done)
        return rc;
    struct stat st;
    if ((follow ? stat(real, &st) : lstat(real, &st)) != 0)
        return send_errno(s, b, id);
    begin(b, FX_ATTRS, id);
    wattrs(b, &st);
    return flush_pkt(s, b);
}

static int fx_fstat(ssh_sess *s, sbuf *b, uint32_t id, rd *r)
{
    sftp_handle *h = get_handle(s, r);
    struct stat st;
    if (!h)
        return send_status(s, b, id, ST_FAILURE);
    if ((h->fd >= 0 ? fstat(h->fd, &st) : stat(h->real, &st)) != 0)
        return send_errno(s, b, id);
    begin(b, FX_ATTRS, id);
    wattrs(b, &st);
    return flush_pkt(s, b);
}

static int fx_setstat(ssh_sess *s, sbuf *b, uint32_t id, rd *r, int by_handle)
{
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    int fd = -1;
    if (by_handle) {
        sftp_handle *h = get_handle(s, r);
        if (!h)
            return send_status(s, b, id, ST_FAILURE);
        fd = h->fd;
        str_copy(real, sizeof(real), h->real);
        str_copy(norm, sizeof(norm), h->norm);
    } else {
        int done;
        int rc = path_arg(s, b, id, r, norm, real, &done);
        if (done)
            return rc;
    }
    fx_attrs a;
    rdattrs(r, &a);
    if (r->bad)
        return send_status(s, b, id, ST_BAD_MESSAGE);
    if (!fsp_may_write(norm))
        return send_status(s, b, id, ST_PERMISSION_DENIED);
    struct stat st;
    if ((fd >= 0 ? fstat(fd, &st) : lstat(real, &st)) != 0)
        return send_errno(s, b, id);
    if (S_ISLNK(st.st_mode) || ((a.flags & AT_SIZE) && !S_ISREG(st.st_mode)))
        return send_status(s, b, id, ST_PERMISSION_DENIED);
    if ((a.flags & (AT_SIZE | AT_PERM)) &&
        !fsp_may_modify(norm, S_ISDIR(st.st_mode), (a.flags & AT_PERM) ? a.perm : 0700))
        return send_status(s, b, id, ST_PERMISSION_DENIED);
    if ((a.flags & AT_SIZE) && a.size > (uint64_t)st.st_size) {
        char dir[PS5T_PATH_MAX];
        parent_dir(real, dir, sizeof(dir));
        if (!fs_space_ok(dir, a.size - (uint64_t)st.st_size, fsp_space_margin(norm)))
            return send_status(s, b, id, ST_FAILURE);
    }
    apply_attrs(real, fd, &a);
    return send_status(s, b, id, ST_OK);
}

static int fx_remove(ssh_sess *s, sbuf *b, uint32_t id, rd *r)
{
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    int done;
    int rc = path_arg(s, b, id, r, norm, real, &done);
    if (done)
        return rc;
    struct stat st;
    if (lstat(real, &st) != 0)
        return send_errno(s, b, id);
    if (S_ISDIR(st.st_mode))
        return send_status(s, b, id, ST_FAILURE);
    if (!fsp_may_remove(norm))
        return send_status(s, b, id, ST_PERMISSION_DENIED);
    if (unlink(real) != 0)
        return send_errno(s, b, id);
    return send_status(s, b, id, ST_OK);
}

static int fx_mkdir(ssh_sess *s, sbuf *b, uint32_t id, rd *r)
{
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    int done;
    int rc = path_arg(s, b, id, r, norm, real, &done);
    if (done)
        return rc;
    fx_attrs a;
    rdattrs(r, &a);
    if (!fsp_may_write(norm))
        return send_status(s, b, id, ST_PERMISSION_DENIED);
    if (mkdir(real, (a.flags & AT_PERM) ? (mode_t)(a.perm & 0777) : 0777) != 0)
        return send_errno(s, b, id);
    return send_status(s, b, id, ST_OK);
}

static int fx_rmdir(ssh_sess *s, sbuf *b, uint32_t id, rd *r)
{
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    int done;
    int rc = path_arg(s, b, id, r, norm, real, &done);
    if (done)
        return rc;
    if (!fsp_may_remove(norm))
        return send_status(s, b, id, ST_PERMISSION_DENIED);
    if (rmdir(real) != 0)
        return send_errno(s, b, id);
    return send_status(s, b, id, ST_OK);
}

static int send_name1(ssh_sess *s, sbuf *b, uint32_t id, const char *name)
{
    begin(b, FX_NAME, id);
    w32(b, 1);
    wcstr(b, name);
    wcstr(b, name);
    w32(b, 0);
    return flush_pkt(s, b);
}

static int fx_realpath(ssh_sess *s, sbuf *b, uint32_t id, rd *r)
{
    char path[PS5T_PATH_MAX], norm[PS5T_PATH_MAX];
    if (rdcstr(r, path, sizeof(path)) != 0)
        return send_status(s, b, id, ST_BAD_MESSAGE);
    if (vfs_normalize("/", path, norm, sizeof(norm)) != 0)
        return send_status(s, b, id, ST_NO_SUCH_FILE);
    return send_name1(s, b, id, norm);
}

static int fx_readlink(ssh_sess *s, sbuf *b, uint32_t id, rd *r)
{
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    int done;
    int rc = path_arg(s, b, id, r, norm, real, &done);
    if (done)
        return rc;
    char target[PS5T_PATH_MAX];
    ssize_t n = readlink(real, target, sizeof(target) - 1);
    if (n < 0)
        return send_errno(s, b, id);
    target[n] = 0;
    return send_name1(s, b, id, target);
}

static int fx_rename(ssh_sess *s, sbuf *b, uint32_t id, rd *r, int overwrite)
{
    char n1[PS5T_PATH_MAX], r1[PS5T_PATH_MAX], n2[PS5T_PATH_MAX], r2[PS5T_PATH_MAX];
    int done;
    int rc = path_arg(s, b, id, r, n1, r1, &done);
    if (done)
        return rc;
    rc = path_arg(s, b, id, r, n2, r2, &done);
    if (done)
        return rc;
    if (!fsp_may_remove(n1) || !fsp_may_remove(n2))
        return send_status(s, b, id, ST_PERMISSION_DENIED);
    struct stat st;
    if (!overwrite && lstat(r2, &st) == 0)
        return send_status(s, b, id, ST_FAILURE);
    if (fs_rename(r1, r2) != 0)
        return send_errno(s, b, id);
    return send_status(s, b, id, ST_OK);
}

static int fx_extended(ssh_sess *s, sbuf *b, uint32_t id, rd *r)
{
    char name[64];
    if (rdcstr(r, name, sizeof(name)) != 0)
        return send_status(s, b, id, ST_BAD_MESSAGE);
    if (strcmp(name, "posix-rename@openssh.com") == 0)
        return fx_rename(s, b, id, r, 1);
    if (strcmp(name, "fsync@openssh.com") == 0) {
        sftp_handle *h = get_handle(s, r);
        if (!h || h->fd < 0)
            return send_status(s, b, id, ST_FAILURE);
        return send_status(s, b, id, fsync(h->fd) == 0 ? ST_OK : ST_FAILURE);
    }
    if (strcmp(name, "statvfs@openssh.com") == 0) {
        char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
        int done;
        int rc = path_arg(s, b, id, r, norm, real, &done);
        if (done)
            return rc;
        struct statvfs v;
        if (statvfs(real, &v) != 0)
            return send_errno(s, b, id);
        begin(b, FX_EXTENDED_REPLY, id);
        w64(b, v.f_bsize);
        w64(b, v.f_frsize);
        w64(b, v.f_blocks);
        w64(b, v.f_bfree);
        w64(b, v.f_bavail);
        w64(b, v.f_files);
        w64(b, v.f_ffree);
        w64(b, v.f_favail);
        w64(b, v.f_fsid);
        w64(b, v.f_flag);
        w64(b, v.f_namemax);
        return flush_pkt(s, b);
    }
    return send_status(s, b, id, ST_OP_UNSUPPORTED);
}

static int fx_dispatch(ssh_sess *s, sbuf *b, const uint8_t *pkt, size_t len)
{
    if (len < 5)
        return -1;
    rd r = {pkt + 1, len - 1, 0, 0};
    int type = pkt[0];
    if (type == FX_INIT) {
        sb_reset(b);
        w32(b, 0);
        sb_putc(b, FX_VERSION);
        w32(b, 3);
        wcstr(b, "posix-rename@openssh.com");
        wcstr(b, "1");
        wcstr(b, "statvfs@openssh.com");
        wcstr(b, "2");
        wcstr(b, "fsync@openssh.com");
        wcstr(b, "1");
        return flush_pkt(s, b);
    }
    uint32_t id = rd32(&r);
    if (r.bad)
        return -1;
    switch (type) {
    case FX_OPEN:
        return fx_open(s, b, id, &r);
    case FX_CLOSE: {
        sftp_handle *h = get_handle(s, &r);
        if (!h)
            return send_status(s, b, id, ST_FAILURE);
        int fd = h->fd;
        h->fd = -1;
        int ok = fd < 0 || close(fd) == 0;
        free_handle(h);
        return send_status(s, b, id, ok ? ST_OK : ST_FAILURE);
    }
    case FX_READ:
        return fx_read(s, b, id, &r);
    case FX_WRITE:
        return fx_write(s, b, id, &r);
    case FX_LSTAT:
        return fx_stat(s, b, id, &r, 0);
    case FX_STAT:
        return fx_stat(s, b, id, &r, 1);
    case FX_FSTAT:
        return fx_fstat(s, b, id, &r);
    case FX_SETSTAT:
        return fx_setstat(s, b, id, &r, 0);
    case FX_FSETSTAT:
        return fx_setstat(s, b, id, &r, 1);
    case FX_OPENDIR:
        return fx_opendir(s, b, id, &r);
    case FX_READDIR:
        return fx_readdir(s, b, id, &r);
    case FX_REMOVE:
        return fx_remove(s, b, id, &r);
    case FX_MKDIR:
        return fx_mkdir(s, b, id, &r);
    case FX_RMDIR:
        return fx_rmdir(s, b, id, &r);
    case FX_REALPATH:
        return fx_realpath(s, b, id, &r);
    case FX_RENAME:
        return fx_rename(s, b, id, &r, 0);
    case FX_READLINK:
        return fx_readlink(s, b, id, &r);
    case FX_EXTENDED:
        return fx_extended(s, b, id, &r);
    default:
        return send_status(s, b, id, ST_OP_UNSUPPORTED);
    }
}

static void sftp_loop(ssh_sess *s)
{
    uint8_t *in = malloc(SFTP_MAX_PACKET + 4);
    s->rbuf = malloc(SFTP_MAX_READ);
    sbuf out;
    sb_init(&out);
    size_t have = 0;
    while (in && s->rbuf) {
        while (have < 4) {
            int r = ch_read(s, in + have, SFTP_MAX_PACKET + 4 - have);
            if (r <= 0)
                goto done;
            have += (size_t)r;
        }
        size_t plen = ((size_t)in[0] << 24) | ((size_t)in[1] << 16) | ((size_t)in[2] << 8) | in[3];
        if (plen < 5 || plen > SFTP_MAX_PACKET)
            goto done;
        while (have < 4 + plen) {
            int r = ch_read(s, in + have, 4 + plen - have);
            if (r <= 0)
                goto done;
            have += (size_t)r;
        }
        int t = in[4];
        int frc = fx_dispatch(s, &out, in + 4, plen);
        if (t == FX_CLOSE || t == FX_REMOVE || t == FX_MKDIR || t == FX_RMDIR || t == FX_RENAME || t == FX_SETSTAT ||
            t == FX_FSETSTAT || t == FX_EXTENDED)
            changes_bump(CH_FS);
        if (frc != 0)
            break;
        memmove(in, in + 4 + plen, have - 4 - plen);
        have -= 4 + plen;
        if (out.cap > 1024 * 1024) {
            sb_free(&out);
            sb_init(&out);
        }
    }
done:
    for (int i = 0; i < SFTP_HANDLES; i++)
        if (s->h[i].used)
            free_handle(&s->h[i]);
    sb_free(&out);
    free(in);
    free(s->rbuf);
    s->rbuf = NULL;
}

typedef struct {
    ssh_sess *s;
    sbuf o;
    int fail;
} sh_ctx;

static int sh_flush(sh_ctx *x)
{
    if (!x->o.len)
        return 0;
    int rc = 0;
    if (x->s->pty) {
        sbuf t;
        sb_init(&t);
        for (size_t i = 0; i < x->o.len; i++) {
            if (x->o.p[i] == '\n')
                sb_putc(&t, '\r');
            sb_putc(&t, x->o.p[i]);
        }
        rc = t.oom ? -1 : ch_send(x->s, t.p, t.len);
        sb_free(&t);
    } else {
        rc = x->o.oom ? -1 : ch_send(x->s, x->o.p, x->o.len);
    }
    sb_reset(&x->o);
    return rc;
}

static void sh_err(sh_ctx *x, const char *cmd, const char *path, const char *what)
{
    sb_printf(&x->o, "%s: %s: %s\n", cmd, path, what);
    x->fail = 1;
}

static int sh_resolve(sh_ctx *x, const char *cmd, const char *arg, char *norm, char *real)
{
    int rc = resolve(x->s->cwd, arg, norm, real);
    if (rc == -2)
        sh_err(x, cmd, arg, "permission denied");
    else if (rc != 0)
        sh_err(x, cmd, arg, "invalid path");
    return rc;
}

static void sh_ls_one(sh_ctx *x, const char *arg, int lng, int all)
{
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    if (sh_resolve(x, "ls", arg, norm, real) != 0)
        return;
    struct stat st;
    if (lstat(real, &st) != 0) {
        sh_err(x, "ls", arg, strerror(errno));
        return;
    }
    int64_t now = now_unix();
    if (S_ISLNK(st.st_mode)) {
        struct stat t;
        if (stat(real, &t) == 0 && S_ISDIR(t.st_mode))
            st = t;
    }
    if (!S_ISDIR(st.st_mode)) {
        if (lng)
            tb_ls_line(&x->o, arg, &st, now);
        else
            sb_puts(&x->o, arg);
        sb_putc(&x->o, '\n');
        return;
    }
    DIR *d = opendir(real);
    if (!d) {
        sh_err(x, "ls", arg, strerror(errno));
        return;
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.' && !all)
            continue;
        char cn[PS5T_PATH_MAX], cr[PS5T_PATH_MAX];
        if (vfs_resolve(norm, e->d_name, cn, sizeof(cn), cr, sizeof(cr)) != 0)
            continue;
        if (strcmp(e->d_name, "..") != 0 && strcmp(e->d_name, ".") != 0 && vfs_is_private(cn))
            continue;
        struct stat cs;
        if (lstat(strcmp(e->d_name, ".") == 0 ? real : cr, &cs) != 0)
            continue;
        if (lng) {
            tb_ls_line(&x->o, e->d_name, &cs, now);
        } else {
            sb_puts(&x->o, e->d_name);
            if (S_ISDIR(cs.st_mode))
                sb_putc(&x->o, '/');
        }
        sb_putc(&x->o, '\n');
        if (x->o.len > 64 * 1024 && sh_flush(x) != 0)
            break;
    }
    closedir(d);
}

static void sh_ls(sh_ctx *x, int argc, char **argv)
{
    int lng = 0, all = 0, n = 0;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1]) {
            lng |= strchr(argv[i], 'l') != NULL;
            all |= strchr(argv[i], 'a') != NULL;
        }
    }
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1])
            continue;
        if (n++ && argc > 2)
            sb_putc(&x->o, '\n');
        sh_ls_one(x, argv[i], lng, all);
    }
    if (!n)
        sh_ls_one(x, ".", lng, all);
}

static void sh_cd(sh_ctx *x, int argc, char **argv)
{
    const char *arg = argc > 1 ? argv[1] : "/";
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    if (sh_resolve(x, "cd", arg, norm, real) != 0)
        return;
    struct stat st;
    if (stat(real, &st) != 0 || !S_ISDIR(st.st_mode)) {
        sh_err(x, "cd", arg, "no such directory");
        return;
    }
    str_copy(x->s->cwd, sizeof(x->s->cwd), norm);
}

static void sh_cat(sh_ctx *x, int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
        if (sh_resolve(x, "cat", argv[i], norm, real) != 0)
            continue;
        int fd = fs_open_regular(real, O_RDONLY, 0);
        if (fd < 0) {
            sh_err(x, "cat", argv[i], errno == EISDIR ? "is a directory" : errno == EPERM ? "not a regular file" : strerror(errno));
            continue;
        }
        char buf[16384];
        ssize_t r;
        while ((r = read(fd, buf, sizeof(buf))) > 0) {
            sb_putn(&x->o, buf, (size_t)r);
            if (x->o.len > 64 * 1024 && sh_flush(x) != 0)
                break;
        }
        close(fd);
    }
}

static void sh_mkdir(sh_ctx *x, int argc, char **argv)
{
    int parents = 0;
    for (int i = 1; i < argc; i++)
        if (strcmp(argv[i], "-p") == 0)
            parents = 1;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-p") == 0)
            continue;
        char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
        if (sh_resolve(x, "mkdir", argv[i], norm, real) != 0)
            continue;
        if (!fsp_may_write(norm)) {
            sh_err(x, "mkdir", argv[i], "permission denied");
            continue;
        }
        if ((parents ? fs_mkdirs(real, 0777) : mkdir(real, 0777)) != 0)
            sh_err(x, "mkdir", argv[i], strerror(errno));
    }
}

static void sh_rm(sh_ctx *x, int argc, char **argv)
{
    int rec = 0, force = 0;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1]) {
            rec |= strchr(argv[i], 'r') != NULL || strchr(argv[i], 'R') != NULL;
            force |= strchr(argv[i], 'f') != NULL;
        }
    }
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1])
            continue;
        char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
        if (sh_resolve(x, "rm", argv[i], norm, real) != 0)
            continue;
        struct stat st;
        if (lstat(real, &st) != 0) {
            if (!force)
                sh_err(x, "rm", argv[i], strerror(errno));
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            if (!rec) {
                sh_err(x, "rm", argv[i], "is a directory");
            } else if (!fsp_may_remove(norm)) {
                sh_err(x, "rm", argv[i], "permission denied");
            } else if (fs_remove_tree(real) != 0) {
                sh_err(x, "rm", argv[i], "could not remove everything");
            }
        } else if (!fsp_may_remove(norm)) {
            sh_err(x, "rm", argv[i], "permission denied");
        } else if (unlink(real) != 0) {
            sh_err(x, "rm", argv[i], strerror(errno));
        }
    }
}

static void sh_rmdir(sh_ctx *x, int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
        if (sh_resolve(x, "rmdir", argv[i], norm, real) != 0)
            continue;
        if (!fsp_may_remove(norm))
            sh_err(x, "rmdir", argv[i], "permission denied");
        else if (rmdir(real) != 0)
            sh_err(x, "rmdir", argv[i], strerror(errno));
    }
}

static int sh_target(sh_ctx *x, const char *cmd, const char *src_norm, const char *dst, char *norm, char *real)
{
    if (sh_resolve(x, cmd, dst, norm, real) != 0)
        return -1;
    struct stat st;
    if (stat(real, &st) == 0 && S_ISDIR(st.st_mode)) {
        const char *base = strrchr(src_norm, '/');
        base = base ? base + 1 : src_norm;
        char sub[PS5T_PATH_MAX];
        str_copy(sub, sizeof(sub), norm);
        if (vfs_resolve(sub, base, norm, PS5T_PATH_MAX, real, PS5T_PATH_MAX) != 0 || vfs_is_private(norm)) {
            sh_err(x, cmd, dst, "permission denied");
            return -1;
        }
    }
    return 0;
}

static void sh_mv_cp(sh_ctx *x, int argc, char **argv, int copy)
{
    const char *cmd = copy ? "cp" : "mv";
    if (argc != 3) {
        sb_printf(&x->o, "usage: %s <source> <target>\n", cmd);
        x->fail = 1;
        return;
    }
    char n1[PS5T_PATH_MAX], r1[PS5T_PATH_MAX], n2[PS5T_PATH_MAX], r2[PS5T_PATH_MAX];
    if (sh_resolve(x, cmd, argv[1], n1, r1) != 0 || sh_target(x, cmd, n1, argv[2], n2, r2) != 0)
        return;
    if (vfs_covers_private(n1) || vfs_covers_private(n2) || (!copy && !fsp_may_remove(n1)) || !fsp_may_remove(n2)) {
        sh_err(x, cmd, argv[1], "permission denied");
        return;
    }
    if (copy) {
        struct stat st;
        char dir[PS5T_PATH_MAX];
        parent_dir(r2, dir, sizeof(dir));
        if (stat(r1, &st) != 0 || !S_ISREG(st.st_mode))
            sh_err(x, cmd, argv[1], "not a regular file");
        else if (!fsp_may_write(n2))
            sh_err(x, cmd, argv[2], "permission denied");
        else if (!fs_space_ok(dir, (uint64_t)st.st_size, fsp_space_margin(n2)))
            sh_err(x, cmd, argv[2], "not enough free space");
        else if (fs_copy(r1, r2, st.st_mode & 0777) != 0)
            sh_err(x, cmd, argv[2], strerror(errno));
    } else if (fs_rename(r1, r2) != 0) {
        sh_err(x, cmd, argv[1], errno == EXDEV ? "cannot move across drives, use cp then rm" : strerror(errno));
    }
}

static void sh_df(sh_ctx *x, int argc, char **argv)
{
    const char *arg = argc > 1 ? argv[1] : ".";
    char norm[PS5T_PATH_MAX], real[PS5T_PATH_MAX];
    if (sh_resolve(x, "df", arg, norm, real) != 0)
        return;
    struct statvfs v;
    if (statvfs(real, &v) != 0) {
        sh_err(x, "df", arg, strerror(errno));
        return;
    }
    uint64_t unit = v.f_frsize ? v.f_frsize : v.f_bsize;
    uint64_t total = (uint64_t)v.f_blocks * unit;
    int64_t av = fs_avail_bytes(real);
    uint64_t avail = av > 0 ? (uint64_t)av : 0;
    uint64_t freeb = (uint64_t)v.f_bfree * unit;
    uint64_t used = total > freeb ? total - freeb : 0;
    char t[32], u[32], a[32];
    tb_human_size(t, sizeof(t), total);
    tb_human_size(u, sizeof(u), used);
    tb_human_size(a, sizeof(a), avail);
    sb_printf(&x->o, "Size\tUsed\tAvail\tUse%%\tPath\n%s\t%s\t%s\t%d%%\t%s\n", t, u, a,
              total ? (int)((used * 100 + total - 1) / total) : 0, norm);
}

static void sh_uptime(sh_ctx *x)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    long long up = (long long)ts.tv_sec;
    sb_printf(&x->o, "up %lld days, %02lld:%02lld:%02lld\n", up / 86400, (up / 3600) % 24, (up / 60) % 60, up % 60);
}

static void sh_help(sh_ctx *x)
{
    sb_puts(&x->o, "Commands: ls [-la] [path], cd [path], pwd, cat <file>, mkdir [-p] <dir>, rm [-rf] <path>,\n"
                   "rmdir <dir>, mv <src> <dst>, cp <src> <dst>, df [path], uptime, uname [-a], echo <text>, help, exit\n");
}

static int split_args(char *line, char **argv, int max)
{
    int argc = 0;
    char *o = line;
    char *p = line;
    while (*p && argc < max) {
        while (*p == ' ' || *p == '\t')
            p++;
        if (!*p)
            break;
        argv[argc++] = o;
        char q = 0;
        while (*p) {
            if (q) {
                if (*p == q) {
                    q = 0;
                    p++;
                    continue;
                }
            } else if (*p == '"' || *p == '\'') {
                q = *p++;
                continue;
            } else if (*p == ' ' || *p == '\t') {
                break;
            }
            if (*p == '\\' && p[1] && q != '\'')
                p++;
            *o++ = *p++;
        }
        if (*p)
            p++;
        *o++ = 0;
    }
    while (*p == ' ' || *p == '\t')
        p++;
    return *p ? -1 : argc;
}

static int sh_run(ssh_sess *s, char *line, int *quit)
{
    sh_ctx x;
    x.s = s;
    x.fail = 0;
    sb_init(&x.o);
    char *argv[SH_ARGS];
    int argc = split_args(line, argv, SH_ARGS);
    int status = 0;
    if (argc == 0) {
        sb_free(&x.o);
        return 0;
    }
    if (argc < 0) {
        sb_puts(&x.o, "sh: too many arguments\n");
        status = sh_flush(&x) != 0 ? -1 : 2;
        sb_free(&x.o);
        return status;
    }
    const char *c = argv[0];
    if (strcmp(c, "ls") == 0 || strcmp(c, "dir") == 0)
        sh_ls(&x, argc, argv);
    else if (strcmp(c, "cd") == 0)
        sh_cd(&x, argc, argv);
    else if (strcmp(c, "pwd") == 0)
        sb_printf(&x.o, "%s\n", s->cwd);
    else if (strcmp(c, "cat") == 0)
        sh_cat(&x, argc, argv);
    else if (strcmp(c, "mkdir") == 0)
        sh_mkdir(&x, argc, argv);
    else if (strcmp(c, "rm") == 0)
        sh_rm(&x, argc, argv);
    else if (strcmp(c, "rmdir") == 0)
        sh_rmdir(&x, argc, argv);
    else if (strcmp(c, "mv") == 0)
        sh_mv_cp(&x, argc, argv, 0);
    else if (strcmp(c, "cp") == 0)
        sh_mv_cp(&x, argc, argv, 1);
    else if (strcmp(c, "df") == 0)
        sh_df(&x, argc, argv);
    else if (strcmp(c, "uptime") == 0)
        sh_uptime(&x);
    else if (strcmp(c, "uname") == 0)
        sb_printf(&x.o, argc > 1 && strcmp(argv[1], "-a") == 0 ? "PS5-Tools %s %s\n" : "PS5-Tools\n", PS5T_VERSION,
                  plat_name());
    else if (strcmp(c, "echo") == 0) {
        for (int i = 1; i < argc; i++)
            sb_printf(&x.o, "%s%s", i > 1 ? " " : "", argv[i]);
        sb_putc(&x.o, '\n');
    } else if (strcmp(c, "help") == 0)
        sh_help(&x);
    else if (strcmp(c, "exit") == 0 || strcmp(c, "logout") == 0 || strcmp(c, "quit") == 0)
        *quit = 1;
    else {
        sb_printf(&x.o, "%s: command not found\n", c);
        status = 127;
    }
    if (x.fail && !status)
        status = 1;
    if (sh_flush(&x) != 0)
        status = -1;
    sb_free(&x.o);
    return status;
}

static int sh_run_all(ssh_sess *s, char *line, int *quit)
{
    int status = 0;
    char *part = line;
    char q = 0;
    for (char *p = line; !*quit; p++) {
        if (*p && q) {
            if (*p == q)
                q = 0;
            else if (*p == '\\' && q == '"' && p[1])
                p++;
            continue;
        }
        if (*p == '"' || *p == '\'') {
            q = *p;
            continue;
        }
        if (*p == '\\' && p[1]) {
            p++;
            continue;
        }
        if (*p && *p != ';')
            continue;
        int last = !*p;
        *p = 0;
        status = sh_run(s, part, quit);
        if (status < 0 || last)
            break;
        part = p + 1;
    }
    return status;
}

static int sh_prompt(ssh_sess *s)
{
    char p[PS5T_PATH_MAX + 16];
    int n = snprintf(p, sizeof(p), "ps5:%s$ ", s->cwd);
    return ch_send(s, p, (size_t)(n < (int)sizeof(p) ? n : (int)sizeof(p) - 1));
}

static int shell_loop(ssh_sess *s)
{
    char line[SH_LINE];
    size_t n = 0;
    int esc = 0, last_cr = 0, quit = 0, status = 0, overflow = 0;
    if (s->pty) {
        static const char hello[] = "PS5-Tools shell. Type help for commands.\r\n";
        if (ch_send(s, hello, sizeof(hello) - 1) != 0)
            return -1;
    }
    if (sh_prompt(s) != 0)
        return -1;
    uint8_t buf[512];
    while (!quit) {
        int r = ch_read(s, buf, sizeof(buf));
        if (r <= 0)
            return r < 0 ? -1 : status;
        for (int i = 0; i < r && !quit; i++) {
            uint8_t ch = buf[i];
            if (esc) {
                if (esc == 1 && (ch == '[' || ch == 'O'))
                    esc = 2;
                else if (esc == 1 || (ch >= 0x40 && ch <= 0x7e))
                    esc = 0;
                continue;
            }
            if (ch == 0x1b) {
                esc = 1;
                continue;
            }
            if (ch == '\n' && last_cr) {
                last_cr = 0;
                continue;
            }
            last_cr = ch == '\r';
            if (ch == '\r' || ch == '\n') {
                if (s->pty && ch_send(s, "\r\n", 2) != 0)
                    return -1;
                line[n] = 0;
                if (overflow) {
                    static const char msg[] = "sh: command line too long\r\n";
                    if (ch_send(s, msg, sizeof(msg) - 1) != 0)
                        return -1;
                    status = 2;
                } else {
                    status = sh_run_all(s, line, &quit);
                }
                if (status < 0)
                    return -1;
                n = 0;
                overflow = 0;
                if (!quit && sh_prompt(s) != 0)
                    return -1;
                continue;
            }
            if (ch == 0x7f || ch == 0x08) {
                if (n > 0) {
                    n--;
                    while (n > 0 && ((uint8_t)line[n] & 0xc0) == 0x80)
                        n--;
                    if (s->pty && ch_send(s, "\b \b", 3) != 0)
                        return -1;
                }
                continue;
            }
            if (ch == 0x03) {
                n = 0;
                overflow = 0;
                if ((s->pty && ch_send(s, "^C\r\n", 4) != 0) || sh_prompt(s) != 0)
                    return -1;
                continue;
            }
            if (ch == 0x04) {
                if (n == 0)
                    quit = 1;
                continue;
            }
            if (ch < 0x20 && ch != '\t')
                continue;
            if (n + 1 < sizeof(line)) {
                line[n++] = (char)ch;
                if (s->pty && ch_send(s, &ch, 1) != 0)
                    return -1;
            } else {
                overflow = 1;
            }
        }
    }
    return 0;
}

static void ssh_session(tb_client *c)
{
    ssh_sess *s = calloc(1, sizeof(*s));
    if (!s)
        return;
    s->c = c;
    str_copy(s->cwd, sizeof(s->cwd), "/");
    for (int i = 0; i < SFTP_HANDLES; i++)
        s->h[i].fd = -1;
    pthread_mutex_lock(&g_key_lock);
    WOLFSSH *ssh = g_ctx ? wolfSSH_new(g_ctx) : NULL;
    pthread_mutex_unlock(&g_key_lock);
    if (!ssh) {
        free(s);
        return;
    }
    s->ssh = ssh;
    wolfSSH_set_fd(ssh, c->fd);
    wolfSSH_SetUserAuthCtx(ssh, s);
    tb_sock_timeout(c->fd, 1);
    int64_t deadline = now_mono() + SSH_AUTH_SEC;
    int ok = 0;
    for (;;) {
        int r = wolfSSH_accept(ssh);
        if (r == WS_SUCCESS) {
            ok = 1;
            break;
        }
        int e = wolfSSH_get_error(ssh);
        if ((e == WS_WANT_READ || e == WS_WANT_WRITE) && now_mono() <= deadline && !tb_server_stopping(c))
            continue;
        break;
    }
    if (ok) {
        s->idle_until = now_mono() + TB_IDLE_SEC;
        WOLFSSH_CHANNEL *ch = wolfSSH_ChannelNext(ssh, NULL);
        s->pty = ch ? wolfSSH_ChannelIsPty(ch) : 0;
        WS_SessionType type = wolfSSH_GetSessionType(ssh);
        const char *cmd = wolfSSH_GetSessionCommand(ssh);
        if (type == WOLFSSH_SESSION_SUBSYSTEM && cmd && strcmp(cmd, "sftp") == 0) {
            sftp_loop(s);
            finish(s, 0);
        } else if (type == WOLFSSH_SESSION_EXEC && cmd) {
            char line[SH_LINE];
            int quit = 0, st;
            if (strlen(cmd) >= sizeof(line)) {
                static const char msg[] = "sh: command line too long\n";
                st = ch_send(s, msg, sizeof(msg) - 1) != 0 ? -1 : 2;
            } else {
                str_copy(line, sizeof(line), cmd);
                st = sh_run_all(s, line, &quit);
            }
            if (st >= 0)
                finish(s, st);
        } else if (type == WOLFSSH_SESSION_SHELL || type == WOLFSSH_SESSION_TERMINAL) {
            int st = shell_loop(s);
            if (st >= 0)
                finish(s, st);
        } else {
            finish(s, 1);
        }
    }
    wolfSSH_free(ssh);
    free(s);
}
