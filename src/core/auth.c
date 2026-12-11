#include "auth.h"
#include "json.h"
#include "log.h"
#include "sha256.h"
#include "util.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define AUTH_ITER 60000
#define SALT_LEN 16
#define MAX_SESSIONS 32
#define SESSION_TTL (7 * 24 * 3600)
#define FAIL_SLOTS 64
#define FAIL_FORGET_SEC 900
#define AUTH_PASS_MAX 256

typedef struct {
    char token[AUTH_TOKEN_LEN + 1];
    int64_t expires;
} session;

typedef struct {
    char peer[AUTH_PEER_LEN];
    int used;
    int fails;
    int64_t until;
    int64_t last;
} fail_rec;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_user[64];
static uint8_t g_salt[SALT_LEN];
static uint8_t g_hash[32];
static unsigned g_iter;
static int g_set;
static session g_sessions[MAX_SESSIONS];
static fail_rec g_fail[FAIL_SLOTS];

void auth_random(void *buf, size_t n)
{
    arc4random_buf(buf, n);
}

typedef struct {
    sha256_ctx in;
    sha256_ctx out;
} hmac_key;

static void hmac_init(hmac_key *h, const void *key, size_t klen)
{
    uint8_t k[64];
    memset(k, 0, sizeof(k));
    if (klen > 64) {
        sha256_ctx c;
        sha256_init(&c);
        sha256_update(&c, key, klen);
        sha256_final(&c, k);
    } else {
        memcpy(k, key, klen);
    }
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++) {
        ipad[i] = k[i] ^ 0x36;
        opad[i] = k[i] ^ 0x5c;
    }
    sha256_init(&h->in);
    sha256_update(&h->in, ipad, 64);
    sha256_init(&h->out);
    sha256_update(&h->out, opad, 64);
    memset(k, 0, sizeof(k));
    memset(ipad, 0, sizeof(ipad));
    memset(opad, 0, sizeof(opad));
}

static void hmac_run(const hmac_key *h, const void *msg, size_t mlen, uint8_t out[32])
{
    uint8_t inner[32];
    sha256_ctx c = h->in;
    sha256_update(&c, msg, mlen);
    sha256_final(&c, inner);
    c = h->out;
    sha256_update(&c, inner, 32);
    sha256_final(&c, out);
}

void hmac_sha256(const void *key, size_t klen, const void *msg, size_t mlen, uint8_t out[32])
{
    hmac_key h;
    hmac_init(&h, key, klen);
    hmac_run(&h, msg, mlen, out);
    memset(&h, 0, sizeof(h));
}

void pbkdf2_sha256(const char *pass, const uint8_t *salt, size_t slen, unsigned iter, uint8_t *out, size_t olen)
{
    hmac_key h;
    hmac_init(&h, pass, strlen(pass));
    uint8_t block_salt[SALT_LEN + 4 + 64];
    if (slen > sizeof(block_salt) - 4)
        slen = sizeof(block_salt) - 4;
    for (uint32_t blk = 1; olen > 0; blk++) {
        memcpy(block_salt, salt, slen);
        block_salt[slen] = (uint8_t)(blk >> 24);
        block_salt[slen + 1] = (uint8_t)(blk >> 16);
        block_salt[slen + 2] = (uint8_t)(blk >> 8);
        block_salt[slen + 3] = (uint8_t)blk;
        uint8_t u[32], t[32];
        hmac_run(&h, block_salt, slen + 4, u);
        memcpy(t, u, 32);
        for (unsigned i = 1; i < iter; i++) {
            hmac_run(&h, u, 32, u);
            for (int k = 0; k < 32; k++)
                t[k] ^= u[k];
        }
        size_t take = olen < 32 ? olen : 32;
        memcpy(out, t, take);
        out += take;
        olen -= take;
    }
    memset(&h, 0, sizeof(h));
}

static void path_of(char *out, size_t cap)
{
    char dir[PS5T_PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/secure", ps5t_data_dir());
    fs_mkdirs(dir, 0700);
    snprintf(out, cap, "%s/auth.json", dir);
}

int auth_load(void)
{
    char path[PS5T_PATH_MAX];
    path_of(path, sizeof(path));
    char *text = NULL;
    size_t len = 0;
    pthread_mutex_lock(&g_lock);
    g_set = 0;
    if (fs_read_all(path, &text, &len, 4096) == 0) {
        jval *o = json_parse(text, len);
        str_copy(g_user, sizeof(g_user), json_str(o, "user", ""));
        g_iter = (unsigned)json_int(o, "iterations", 0, 0, 10000000);
        if (g_user[0] && g_iter > 0 && hex_decode(json_str(o, "salt", ""), g_salt, SALT_LEN) == SALT_LEN &&
            hex_decode(json_str(o, "hash", ""), g_hash, 32) == 32)
            g_set = 1;
        json_free(o);
        free(text);
    }
    pthread_mutex_unlock(&g_lock);
    return 0;
}

int auth_configured(void)
{
    pthread_mutex_lock(&g_lock);
    int r = g_set;
    pthread_mutex_unlock(&g_lock);
    return r;
}

void auth_username(char *out, size_t cap)
{
    pthread_mutex_lock(&g_lock);
    str_copy(out, cap, g_set ? g_user : "");
    pthread_mutex_unlock(&g_lock);
}

static int valid_user(const char *u)
{
    size_t n = strlen(u);
    if (n < 1 || n > 32)
        return 0;
    for (const char *p = u; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_' ||
              *p == '-' || *p == '.'))
            return 0;
    return 1;
}

int auth_set(const char *user, const char *pass, char *err, size_t cap)
{
    if (!user || !valid_user(user)) {
        str_copy(err, cap, "error.invalid_username");
        return -1;
    }
    if (!pass || strlen(pass) < 8 || strlen(pass) > 128) {
        str_copy(err, cap, "error.weak_password");
        return -1;
    }
    uint8_t salt[SALT_LEN], hash[32];
    auth_random(salt, sizeof(salt));
    pbkdf2_sha256(pass, salt, sizeof(salt), AUTH_ITER, hash, sizeof(hash));
    char shex[SALT_LEN * 2 + 1], hhex[65];
    hex_encode(shex, salt, sizeof(salt));
    hex_encode(hhex, hash, sizeof(hash));
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "{\"user\":");
    sb_json_str(&b, user);
    sb_printf(&b, ",\"iterations\":%u,\"salt\":\"%s\",\"hash\":\"%s\"}", AUTH_ITER, shex, hhex);
    char path[PS5T_PATH_MAX];
    path_of(path, sizeof(path));
    int rc = b.oom ? -1 : fs_write_atomic(path, b.p, b.len, 0600);
    sb_free(&b);
    if (rc != 0) {
        str_copy(err, cap, "error.save_failed");
        return -1;
    }
    pthread_mutex_lock(&g_lock);
    str_copy(g_user, sizeof(g_user), user);
    memcpy(g_salt, salt, sizeof(salt));
    memcpy(g_hash, hash, sizeof(hash));
    g_iter = AUTH_ITER;
    g_set = 1;
    memset(g_sessions, 0, sizeof(g_sessions));
    pthread_mutex_unlock(&g_lock);
    return 0;
}

int auth_clear(void)
{
    char path[PS5T_PATH_MAX];
    path_of(path, sizeof(path));
    pthread_mutex_lock(&g_lock);
    g_set = 0;
    g_user[0] = 0;
    memset(g_sessions, 0, sizeof(g_sessions));
    pthread_mutex_unlock(&g_lock);
    return (unlink(path) == 0 || !fs_is_file(path)) ? 0 : -1;
}

void auth_peer_name(int fd, char *out, size_t cap)
{
    struct sockaddr_storage ss;
    socklen_t sl = sizeof(ss);
    if (!out || cap == 0)
        return;
    out[0] = 0;
    if (fd < 0 || getpeername(fd, (struct sockaddr *)&ss, &sl) != 0)
        return;
    if (ss.ss_family == AF_INET)
        inet_ntop(AF_INET, &((struct sockaddr_in *)&ss)->sin_addr, out, (socklen_t)cap);
    else if (ss.ss_family == AF_INET6)
        inet_ntop(AF_INET6, &((struct sockaddr_in6 *)&ss)->sin6_addr, out, (socklen_t)cap);
}

static fail_rec *fail_find(const char *peer, int create, int64_t now)
{
    fail_rec *lru = NULL;
    for (int i = 0; i < FAIL_SLOTS; i++) {
        fail_rec *r = &g_fail[i];
        if (r->used && strcmp(r->peer, peer) == 0) {
            if (now - r->last > FAIL_FORGET_SEC && now >= r->until)
                r->fails = 0;
            return r;
        }
        if (!lru || (!r->used && lru->used) || (r->used == lru->used && r->last < lru->last))
            lru = r;
    }
    if (!create)
        return NULL;
    memset(lru, 0, sizeof(*lru));
    lru->used = 1;
    str_copy(lru->peer, sizeof(lru->peer), peer);
    return lru;
}

int auth_check_peer(const char *user, const char *pass, const char *peer)
{
    if (!user || !pass)
        return 0;
    if (!peer)
        peer = "";
    pthread_mutex_lock(&g_lock);
    int64_t now = now_mono();
    fail_rec *fr = fail_find(peer, 0, now);
    int locked = fr && now < fr->until;
    int set = g_set;
    char u[64];
    uint8_t salt[SALT_LEN], want[32];
    unsigned iter = g_iter;
    str_copy(u, sizeof(u), g_user);
    memcpy(salt, g_salt, sizeof(salt));
    memcpy(want, g_hash, sizeof(want));
    pthread_mutex_unlock(&g_lock);
    if (!set || locked)
        return 0;
    int ok = 0;
    if (strlen(pass) <= AUTH_PASS_MAX) {
        uint8_t got[32];
        pbkdf2_sha256(pass, salt, sizeof(salt), iter, got, sizeof(got));
        uint8_t diff = 0;
        for (int i = 0; i < 32; i++)
            diff |= got[i] ^ want[i];
        ok = diff == 0 && strcmp(u, user) == 0;
    }
    pthread_mutex_lock(&g_lock);
    now = now_mono();
    if (ok) {
        fr = fail_find(peer, 0, now);
        if (fr)
            memset(fr, 0, sizeof(*fr));
    } else {
        fr = fail_find(peer, 1, now);
        fr->last = now;
        if (++fr->fails >= 5) {
            fr->until = now + (fr->fails >= 10 ? 300 : 30);
            log_msg("auth: too many failed logins from %s, locked for a while", peer[0] ? peer : "?");
        }
    }
    pthread_mutex_unlock(&g_lock);
    return ok;
}

static int token_eq(const char *a, const char *b)
{
    uint8_t diff = 0;
    for (size_t i = 0; i < AUTH_TOKEN_LEN; i++)
        diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0 && a[AUTH_TOKEN_LEN] == 0;
}

int auth_session_create(char out[AUTH_TOKEN_LEN + 1])
{
    uint8_t raw[AUTH_TOKEN_LEN / 2];
    auth_random(raw, sizeof(raw));
    hex_encode(out, raw, sizeof(raw));
    pthread_mutex_lock(&g_lock);
    int slot = 0;
    for (int i = 0; i < MAX_SESSIONS; i++)
        if (g_sessions[i].expires < g_sessions[slot].expires)
            slot = i;
    str_copy(g_sessions[slot].token, sizeof(g_sessions[slot].token), out);
    g_sessions[slot].expires = now_mono() + SESSION_TTL;
    pthread_mutex_unlock(&g_lock);
    return 0;
}

int auth_session_valid(const char *token)
{
    if (!token || strlen(token) != AUTH_TOKEN_LEN)
        return 0;
    int ok = 0;
    int64_t now = now_mono();
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < MAX_SESSIONS; i++)
        ok |= token_eq(g_sessions[i].token, token) & (g_sessions[i].expires > now);
    pthread_mutex_unlock(&g_lock);
    return ok;
}

void auth_session_revoke(const char *token)
{
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < MAX_SESSIONS; i++)
        if (strcmp(g_sessions[i].token, token) == 0)
            memset(&g_sessions[i], 0, sizeof(g_sessions[i]));
    pthread_mutex_unlock(&g_lock);
}
