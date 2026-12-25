#include "pkg.h"
#include "files.h"
#include "games.h"
#include "savedata.h"
#include "../core/auth.h"
#include "../core/changes.h"
#include "../core/config.h"
#include "../core/fspolicy.h"
#include "../core/jobs.h"
#include "../core/json.h"
#include "../core/log.h"
#include "../platform/platform.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SESSIONS 8
#define BLOCK (2 * 1024 * 1024)
#define BLOCKS 24
#define AHEAD 10
#define LEASE_MS 15000
#define WANT_WAIT_MS 20000
#define READ_WAIT_MS 90000
#define CLIENT_SLOW_MS 15000
#define CLIENT_GONE_MS 300000
#define IDLE_MS 600000
#define STALL_MS 300000
#define SETTLE_MS 120000
#define HEAD_MAX (4 * 1024 * 1024)
#define ICON_MAX (4 * 1024 * 1024)

#define ENTRY_SFO 0x1000
#define ENTRY_ICON 0x1200
#define ENTRY_JSON 0x2000

typedef enum { B_EMPTY, B_WANTED, B_LEASED, B_READY } block_state;

typedef struct {
    int64_t index;
    int64_t until;
    uint64_t stamp;
    block_state state;
    int read;
    int pins;
    char *data;
} block;

typedef struct pkg_session {
    int id;
    int refs;
    int closed;
    int running;
    char token[33];
    char file[256];
    char path[PS5T_PATH_MAX];
    int64_t size;
    int64_t client_ms;
    int64_t served;
    int64_t before;
    int64_t total;
    uint64_t stamp;
    block blocks[BLOCKS];
    int parsed;
    int ps5;
    char content_id[48];
    char title[16];
    char name[128];
    char category[8];
    char version[16];
    int64_t icon_off;
    int64_t icon_len;
} session;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond;
static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static session *g_sessions[SESSIONS];
static int g_next = 1;
static int g_stopping;

static void cond_setup(void)
{
    cond_init_mono(&g_cond);
}

static void lock(void)
{
    pthread_once(&g_once, cond_setup);
    pthread_mutex_lock(&g_lock);
}

static void unlock(void)
{
    pthread_mutex_unlock(&g_lock);
}

static void drop_locked(session *s)
{
    if (--s->refs > 0)
        return;
    for (int i = 0; i < SESSIONS; i++)
        if (g_sessions[i] == s)
            g_sessions[i] = NULL;
    for (int i = 0; i < BLOCKS; i++)
        free(s->blocks[i].data);
    free(s);
}

static void release(session *s)
{
    lock();
    drop_locked(s);
    unlock();
}

static void close_locked(session *s)
{
    if (s->closed)
        return;
    s->closed = 1;
    pthread_cond_broadcast(&g_cond);
    drop_locked(s);
}

static session *acquire(int id)
{
    session *s = NULL;
    lock();
    for (int i = 0; i < SESSIONS; i++)
        if (g_sessions[i] && g_sessions[i]->id == id && !g_sessions[i]->closed)
            s = g_sessions[i];
    if (s)
        s->refs++;
    unlock();
    return s;
}

static session *acquire_token(const char *token)
{
    session *s = NULL;
    lock();
    for (int i = 0; i < SESSIONS; i++)
        if (g_sessions[i] && !g_sessions[i]->closed && g_sessions[i]->running && strcmp(g_sessions[i]->token, token) == 0)
            s = g_sessions[i];
    if (s)
        s->refs++;
    unlock();
    return s;
}

static session *acquire_query(http_ctx *c)
{
    char v[16] = "";
    http_query(c, "id", v, sizeof(v));
    session *s = acquire(atoi(v));
    if (!s)
        http_error(c, 404, "error.not_found");
    return s;
}

static block *find_block(session *s, int64_t index)
{
    for (int i = 0; i < BLOCKS; i++)
        if (s->blocks[i].state != B_EMPTY && s->blocks[i].index == index)
            return &s->blocks[i];
    return NULL;
}

static block *take_block(session *s, int64_t index, int force)
{
    block *b = NULL;
    for (int i = 0; i < BLOCKS; i++) {
        block *x = &s->blocks[i];
        if (x->state == B_EMPTY) {
            b = x;
            break;
        }
        if (x->pins || x->state != B_READY || (!x->read && !force))
            continue;
        if (!b || (x->read && !b->read) || (x->read == b->read && x->stamp < b->stamp))
            b = x;
    }
    if (!b)
        return NULL;
    b->index = index;
    b->state = B_WANTED;
    b->read = 0;
    b->stamp = ++s->stamp;
    pthread_cond_broadcast(&g_cond);
    return b;
}

static int relay_read(session *s, int64_t off, char *out, size_t len)
{
    int64_t index = off / BLOCK;
    size_t at = (size_t)(off % BLOCK);
    int64_t last = (s->size - 1) / BLOCK;
    int64_t until = now_mono_ms() + READ_WAIT_MS;
    int rc = -1;
    lock();
    for (;;) {
        if (s->closed || g_stopping)
            break;
        block *b = find_block(s, index);
        if (!b)
            b = take_block(s, index, 1);
        if (b && b->state == B_READY) {
            b->pins++;
            for (int64_t i = index + 1; i <= last && i <= index + AHEAD; i++)
                if (!find_block(s, i) && !take_block(s, i, 0))
                    break;
            unlock();
            memcpy(out, b->data + at, len);
            lock();
            b->pins--;
            b->read = 1;
            b->stamp = ++s->stamp;
            pthread_cond_broadcast(&g_cond);
            rc = 0;
            break;
        }
        int64_t left = until - now_mono_ms();
        if (left <= 0)
            break;
        cond_wait_ms(&g_cond, &g_lock, left);
    }
    unlock();
    return rc;
}

static int source_read(session *s, int fd, int64_t off, char *out, size_t len)
{
    if (off < 0 || len > (uint64_t)s->size || off > s->size - (int64_t)len)
        return -1;
    while (len) {
        size_t n = len;
        if (fd >= 0) {
            ssize_t r = pread(fd, out, n, (off_t)off);
            if (r <= 0)
                return -1;
            n = (size_t)r;
        } else {
            size_t room = BLOCK - (size_t)(off % BLOCK);
            if (n > room)
                n = room;
            if (relay_read(s, off, out, n) != 0)
                return -1;
        }
        out += n;
        off += (int64_t)n;
        len -= n;
    }
    return 0;
}

static int source_open(session *s)
{
    if (!s->path[0])
        return -1;
    int fd = fs_open_regular(s->path, O_RDONLY | O_NOFOLLOW, 0);
    struct stat st;
    if (fd >= 0 && (fstat(fd, &st) != 0 || st.st_size != s->size)) {
        close(fd);
        fd = -1;
    }
    return fd;
}

static uint32_t be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint64_t le64(const unsigned char *p)
{
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--)
        v = v << 8 | p[i];
    return v;
}

static void sfo_text(const char *data, size_t len, const char *key, char *out, size_t cap)
{
    size_t off, n;
    if (games_sfo_find(data, len, key, &off, &n) != 0)
        return;
    n = strnlen(data + off, n);
    char text[256];
    if (n >= sizeof(text))
        n = sizeof(text) - 1;
    memcpy(text, data + off, n);
    text[n] = 0;
    str_copy_utf8(out, cap, text);
}

static const char *parse_package(session *s, int fd)
{
    unsigned char head[0x1000];
    int64_t base = 0;
    if (s->size < (int64_t)sizeof(head) || source_read(s, fd, 0, (char *)head, sizeof(head)) != 0)
        return s->size < (int64_t)sizeof(head) ? "error.pkg_invalid" : "error.pkg_source_gone";
    if (memcmp(head, "\x7f" "FIH", 4) == 0) {
        s->ps5 = 1;
        base = (int64_t)le64(head + 0x58);
        if (base <= 0 || base > s->size - (int64_t)sizeof(head))
            return "error.pkg_invalid";
        if (source_read(s, fd, base, (char *)head, sizeof(head)) != 0)
            return "error.pkg_source_gone";
    }
    if (memcmp(head, "\x7f" "CNT", 4) != 0)
        return "error.pkg_invalid";
    memcpy(s->content_id, head + 0x40, 36);
    s->content_id[36] = 0;
    if (strlen(s->content_id) != 36 || s->content_id[6] != '-')
        return "error.pkg_invalid";
    memcpy(s->title, s->content_id + 7, 9);
    s->title[9] = 0;
    if (!is_title_id(s->title))
        return "error.pkg_invalid";
    str_copy(s->name, sizeof(s->name), s->title);
    uint32_t count = be32(head + 0x10), table = be32(head + 0x18);
    if (!count || count > 4096 || table > (uint64_t)(s->size - base))
        return "error.pkg_invalid";
    size_t tlen = (size_t)count * 32;
    unsigned char *entries = malloc(tlen);
    if (!entries)
        return "error.out_of_memory";
    const char *bad = source_read(s, fd, base + table, (char *)entries, tlen) == 0 ? NULL : "error.pkg_source_gone";
    for (uint32_t i = 0; !bad && i < count; i++) {
        const unsigned char *e = entries + (size_t)i * 32;
        uint32_t id = be32(e), off = be32(e + 16), len = be32(e + 20);
        if (id == ENTRY_ICON && len && len <= ICON_MAX) {
            s->icon_off = base + off;
            s->icon_len = len;
        }
        if ((id != ENTRY_SFO && id != ENTRY_JSON) || !len || len > HEAD_MAX)
            continue;
        char *data = malloc((size_t)len + 1);
        if (!data) {
            bad = "error.out_of_memory";
        } else if (source_read(s, fd, base + off, data, len) != 0) {
            bad = "error.pkg_source_gone";
        } else if (id == ENTRY_SFO) {
            sfo_text(data, len, "TITLE", s->name, sizeof(s->name));
            sfo_text(data, len, "CATEGORY", s->category, sizeof(s->category));
            sfo_text(data, len, "APP_VER", s->version, sizeof(s->version));
        } else {
            data[len] = 0;
            titles_name_from(data, len, s->name, sizeof(s->name));
            jval *o = json_parse(data, len);
            str_copy(s->version, sizeof(s->version), json_str(o, "contentVersion", ""));
            json_free(o);
        }
        free(data);
    }
    free(entries);
    return bad;
}

static int is_extra(const session *s)
{
    return strcmp(s->category, "gp") == 0 || strcmp(s->category, "ac") == 0;
}

static void expire_locked(void)
{
    int64_t now = now_mono_ms();
    for (int i = 0; i < SESSIONS; i++) {
        session *s = g_sessions[i];
        if (s && !s->running && s->refs == 1 && now - s->client_ms > IDLE_MS)
            close_locked(s);
    }
}

static int add_session(session *s)
{
    uint8_t raw[16];
    auth_random(raw, sizeof(raw));
    hex_encode(s->token, raw, sizeof(raw));
    s->client_ms = now_mono_ms();
    s->refs = 1;
    int id = 0;
    lock();
    expire_locked();
    for (int i = 0; i < SESSIONS && !id && !g_stopping; i++)
        if (!g_sessions[i]) {
            g_sessions[i] = s;
            id = s->id = g_next++;
        }
    unlock();
    return id;
}

void h_pkg_open(http_ctx *c)
{
    jval *o = json_parse(c->body ? c->body : "", c->body_len);
    session *s = o ? calloc(1, sizeof(*s)) : NULL;
    if (!s) {
        json_free(o);
        http_error(c, 400, "error.bad_request");
        return;
    }
    const char *path = json_str(o, "path", "");
    str_copy_utf8(s->file, sizeof(s->file), json_str(o, "name", ""));
    s->size = (int64_t)json_num(o, "size", 0);
    int ok = 1;
    if (path[0]) {
        ok = files_readable(path, s->path, sizeof(s->path)) == 0;
        s->size = ok ? fs_size(s->path) : 0;
        const char *base = strrchr(path, '/');
        str_copy_utf8(s->file, sizeof(s->file), base ? base + 1 : path);
    }
    json_free(o);
    if (!ok || s->size <= 0) {
        free(s);
        http_error(c, 400, ok ? "error.pkg_invalid" : "error.invalid_path");
        return;
    }
    int id = add_session(s);
    if (!id) {
        free(s);
        http_error(c, 503, "error.busy");
        return;
    }
    sbuf b;
    sb_init(&b);
    sb_printf(&b, "{\"ok\":true,\"id\":%d,\"block\":%d}", id, BLOCK);
    http_json(c, 200, &b);
    sb_free(&b);
}

static const char *ensure_parsed(session *s)
{
    if (s->parsed)
        return NULL;
    int fd = source_open(s);
    const char *bad = s->path[0] && fd < 0 ? "error.not_found" : parse_package(s, fd);
    if (fd >= 0)
        close(fd);
    if (!bad)
        s->parsed = 1;
    return bad;
}

void h_pkg_info(http_ctx *c)
{
    session *s = acquire_query(c);
    if (!s)
        return;
    const char *bad = ensure_parsed(s);
    if (bad) {
        http_error(c, 400, bad);
        release(s);
        return;
    }
    char user[PS5T_PATH_MAX];
    ps5t_path(user, sizeof(user), "/user");
    sbuf b;
    sb_init(&b);
    sb_printf(&b, "{\"id\":%d,\"size\":%lld,\"free\":%lld,\"ps4\":%s,\"icon\":%s,\"installed\":%s,\"running\":%s,\"title\":", s->id,
              (long long)s->size, (long long)fs_avail_bytes(user), s->ps5 ? "false" : "true", s->icon_len ? "true" : "false",
              games_installed(s->title) ? "true" : "false", plat_title_running(s->title) ? "true" : "false");
    sb_json_str(&b, s->title);
    sb_puts(&b, ",\"name\":");
    sb_json_str(&b, s->name);
    sb_puts(&b, ",\"file\":");
    sb_json_str(&b, s->file);
    sb_puts(&b, ",\"version\":");
    sb_json_str(&b, s->version);
    sb_printf(&b, ",\"kind\":\"%s\"}", strcmp(s->category, "gp") == 0 ? "update" : strcmp(s->category, "ac") == 0 ? "extra" : "game");
    http_json(c, 200, &b);
    sb_free(&b);
    release(s);
}

void h_pkg_icon(http_ctx *c)
{
    session *s = acquire_query(c);
    if (!s)
        return;
    char *data = s->parsed && s->icon_len ? malloc((size_t)s->icon_len) : NULL;
    int fd = data ? source_open(s) : -1;
    if (data && source_read(s, fd, s->icon_off, data, (size_t)s->icon_len) == 0)
        http_send(c, 200, "image/png", data, (size_t)s->icon_len, "Cache-Control: no-store\r\n");
    else
        http_error(c, 404, "error.not_found");
    if (fd >= 0)
        close(fd);
    free(data);
    release(s);
}

void h_pkg_want(http_ctx *c)
{
    session *s = acquire_query(c);
    if (!s)
        return;
    int64_t until = now_mono_ms() + WANT_WAIT_MS, off = -1, len = 0;
    lock();
    for (;;) {
        int64_t now = now_mono_ms();
        s->client_ms = now;
        block *best = NULL;
        for (int i = 0; i < BLOCKS; i++) {
            block *b = &s->blocks[i];
            if (b->state == B_LEASED && now > b->until)
                b->state = B_WANTED;
            if (b->state == B_WANTED && (!best || b->stamp < best->stamp))
                best = b;
        }
        if (s->closed || g_stopping)
            break;
        if (best) {
            best->state = B_LEASED;
            best->until = now + LEASE_MS;
            off = best->index * BLOCK;
            len = s->size - off < BLOCK ? s->size - off : BLOCK;
            break;
        }
        if (now >= until)
            break;
        cond_wait_ms(&g_cond, &g_lock, until - now < 1000 ? until - now : 1000);
    }
    int closed = s->closed || g_stopping;
    unlock();
    sbuf b;
    sb_init(&b);
    if (closed)
        sb_puts(&b, "{\"closed\":true}");
    else if (off < 0)
        sb_puts(&b, "{\"wait\":true}");
    else
        sb_printf(&b, "{\"off\":%lld,\"len\":%lld}", (long long)off, (long long)len);
    http_json(c, 200, &b);
    sb_free(&b);
    release(s);
}

void h_pkg_give(http_ctx *c)
{
    session *s = acquire_query(c);
    if (!s)
        return;
    char v[32] = "";
    http_query(c, "off", v, sizeof(v));
    int64_t off = strtoll(v, NULL, 10);
    int64_t len = off >= 0 && off < s->size ? (s->size - off < BLOCK ? s->size - off : BLOCK) : 0;
    char *data = off % BLOCK == 0 && len > 0 && (int64_t)c->content_length == len ? malloc(BLOCK) : NULL;
    if (!data) {
        http_error(c, 400, "error.bad_request");
        release(s);
        return;
    }
    size_t got = 0;
    while (got < (size_t)len) {
        long r = http_read_body(c, data + got, (size_t)len - got);
        if (r <= 0)
            break;
        got += (size_t)r;
        lock();
        s->client_ms = now_mono_ms();
        block *b = find_block(s, off / BLOCK);
        if (b && b->state == B_LEASED)
            b->until = s->client_ms + LEASE_MS;
        unlock();
    }
    if (got == (size_t)len) {
        lock();
        block *b = find_block(s, off / BLOCK);
        if (b && b->state != B_READY) {
            char *old = b->data;
            b->data = data;
            b->state = B_READY;
            data = old;
            pthread_cond_broadcast(&g_cond);
        }
        unlock();
        http_send(c, 200, "application/json", "{\"ok\":true}", 11, "Cache-Control: no-store\r\n");
    }
    free(data);
    release(s);
}

void h_pkg_close(http_ctx *c)
{
    session *s = acquire_query(c);
    if (!s)
        return;
    lock();
    if (!s->running)
        close_locked(s);
    drop_locked(s);
    unlock();
    http_send(c, 200, "application/json", "{\"ok\":true}", 11, "Cache-Control: no-store\r\n");
}

static int parse_range(const char *r, int64_t size, int64_t *start, int64_t *end)
{
    *start = 0;
    *end = size - 1;
    if (strncmp(r, "bytes=", 6) != 0)
        return 0;
    r += 6;
    char *e = NULL;
    if (*r == '-') {
        int64_t n = strtoll(r + 1, &e, 10);
        if (n <= 0)
            return -1;
        *start = size > n ? size - n : 0;
        return 1;
    }
    int64_t a = strtoll(r, &e, 10);
    if (e == r || *e != '-' || a < 0 || a >= size)
        return -1;
    *start = a;
    if (e[1]) {
        int64_t b = strtoll(e + 1, NULL, 10);
        if (b < a)
            return -1;
        if (b < size)
            *end = b;
    }
    return 1;
}

void h_pkg_file(http_ctx *c)
{
    char token[33] = "";
    const char *p = c->path + strlen(PKG_FILE_PREFIX);
    size_t n = strcspn(p, "/");
    if (n < sizeof(token)) {
        memcpy(token, p, n);
        token[n] = 0;
    }
    session *s = strcmp(c->peer, "127.0.0.1") == 0 && token[0] ? acquire_token(token) : NULL;
    if (!s || strcmp(p + n, "/package.pkg") != 0) {
        http_error(c, 404, "error.not_found");
        if (s)
            release(s);
        return;
    }
    int64_t start, end;
    int partial = parse_range(c->range, s->size, &start, &end);
    char extra[160];
    if (partial < 0) {
        snprintf(extra, sizeof(extra), "Content-Range: bytes */%lld\r\n", (long long)s->size);
        http_send(c, 416, "text/plain", "", 0, extra);
        release(s);
        return;
    }
    int fd = source_open(s);
    if (s->path[0] && fd < 0) {
        http_error(c, 404, "error.not_found");
        release(s);
        return;
    }
    int len = snprintf(extra, sizeof(extra), "Accept-Ranges: bytes\r\n");
    if (partial)
        snprintf(extra + len, sizeof(extra) - (size_t)len, "Content-Range: bytes %lld-%lld/%lld\r\n", (long long)start, (long long)end,
                 (long long)s->size);
    if (http_send_head(c, partial ? 206 : 200, "application/octet-stream", end - start + 1, extra) == 0 && strcmp(c->method, "HEAD") != 0) {
        size_t cap = 256 * 1024;
        char *buf = malloc(cap);
        while (buf && start <= end) {
            size_t want = end - start + 1 < (int64_t)cap ? (size_t)(end - start + 1) : cap;
            if (source_read(s, fd, start, buf, want) != 0 || http_write(c, buf, want) != 0)
                break;
            start += (int64_t)want;
            lock();
            s->served += (int64_t)want;
            unlock();
        }
        free(buf);
    }
    if (fd >= 0)
        close(fd);
    release(s);
}

static const char *install_error(int code)
{
    switch ((unsigned)code) {
    case 0x80A30002u:
    case 0x80B21104u:
    case 0x80B22410u:
        return "error.no_space";
    case 0x80A3000Cu:
        return "error.title_running";
    case 0x80A3000Du:
        return "error.pkg_firmware";
    case 0x80A30017u:
    case 0x80A3000Au:
        return "error.pkg_needs_game";
    case 0x80A30009u:
    case 0x80A30019u:
        return "error.pkg_invalid";
    default:
        return "error.pkg_refused";
    }
}

static int finished(const session *s, const plat_pkg_state *st)
{
    if (strcmp(st->state, "playable") != 0 || (st->total > 0 && st->done < st->total))
        return 0;
    return is_extra(s) || games_installed(s->title);
}

static const char *follow_install(job *j, session *s, const char *content_id)
{
    char last[16] = "-";
    int64_t start = now_mono_ms(), moved = start, seen = -1, bytes = 0, at = start;
    int64_t rate = 0;
    for (;;) {
        sleep_ms(500);
        if (job_cancelled(j))
            return "error.cancelled";
        plat_pkg_state st;
        int rc = plat_pkg_status(content_id, &st);
        int64_t now = now_mono_ms();
        lock();
        int64_t quiet = s->path[0] ? 0 : now - s->client_ms, served = s->served;
        unlock();
        if (rc == 0 && strcmp(last, st.state) != 0) {
            log_msg("package %s: %s, %lld of %lld", s->title, st.state, (long long)st.done, (long long)st.total);
            str_copy(last, sizeof(last), st.state);
        }
        if (rc == 0 && strcmp(st.state, "error") == 0) {
            log_msg("package %s failed: 0x%08x", s->title, (unsigned)st.error);
            return install_error(st.error);
        }
        if (rc == 0 && finished(s, &st))
            return NULL;
        int64_t mark = served + st.done + st.promote;
        if (mark != seen) {
            seen = mark;
            moved = now;
        }
        if (quiet > CLIENT_GONE_MS)
            return "error.pkg_source_gone";
        if (now - moved > STALL_MS)
            return "error.pkg_stalled";
        if (now - at >= 1000) {
            int64_t fresh = (st.done - bytes) * 1000 / (now - at);
            rate = fresh < 0 ? 0 : rate ? (rate * 3 + fresh) / 4 : fresh;
            bytes = st.done;
            at = now;
            job_transfer(j, s->before + st.done, s->total, rate);
            job_progress(j, (int)((s->before + st.done) * 100 / s->total),
                         quiet > CLIENT_SLOW_MS                        ? "job.pkg_waiting"
                         : st.total > 0 && st.done >= st.total         ? "job.pkg_finishing"
                                                                       : "job.pkg_installing",
                         s->name);
        }
    }
}

static const char *install_session(job *j, session *s)
{
    job_transfer(j, s->before, s->total, 0);
    job_progress(j, (int)(s->before * 100 / s->total), "job.pkg_starting", s->name);
    char user[PS5T_PATH_MAX];
    ps5t_path(user, sizeof(user), "/user");
    if (plat_title_running(s->title))
        return "error.title_running";
    if (is_extra(s) && !games_installed(s->title))
        return "error.pkg_needs_game";
    if (!fs_space_ok(user, (uint64_t)s->size, fsp_space_margin("/user")))
        return "error.no_space";
    ps5t_config cfg;
    config_get(&cfg);
    plat_pkg p;
    memset(&p, 0, sizeof(p));
    snprintf(p.url, sizeof(p.url), "http://127.0.0.1:%d" PKG_FILE_PREFIX "%s/package.pkg", cfg.http_port, s->token);
    str_copy_utf8(p.name, sizeof(p.name), s->name);
    str_copy(p.content_id, sizeof(p.content_id), s->content_id);
    int rc = plat_pkg_install(&p);
    log_msg("package %s (%s): installer answered 0x%08x, content %s", s->title, s->name, (unsigned)rc, p.content_id);
    if (rc == PLAT_ERR_BUSY)
        return "error.uninstall_busy";
    if (rc == PLAT_ERR_INIT_TIMEOUT || rc == PLAT_ERR_CALL_TIMEOUT)
        return "error.uninstall_timeout";
    if (rc != 0)
        return install_error(rc);
    const char *bad = follow_install(j, s, p.content_id);
    if (bad && !is_extra(s))
        plat_uninstall_app(s->title);
    if (!bad)
        log_msg("package %s installed", s->title);
    return bad;
}

static int install_job(job *j, void *argp, sbuf *res, char *err, size_t cap)
{
    session *s = argp;
    s->total = s->size;
    const char *bad = install_session(j, s);
    lock();
    s->running = 0;
    close_locked(s);
    unlock();
    if (bad) {
        str_copy(err, cap, bad);
        return -1;
    }
    job_transfer(j, s->size, s->size, 0);
    sb_puts(res, "{\"ok\":true,\"title\":");
    sb_json_str(res, s->title);
    sb_puts(res, ",\"name\":");
    sb_json_str(res, s->name);
    sb_putc(res, '}');
    return 0;
}

static void free_session(void *arg)
{
    session *s = arg;
    lock();
    s->running = 0;
    close_locked(s);
    drop_locked(s);
    unlock();
}

void h_pkg_install(http_ctx *c)
{
    session *s = acquire_query(c);
    if (!s)
        return;
    const char *bad = ensure_parsed(s);
    int id = -1;
    if (!bad) {
        lock();
        int again = s->running;
        s->running = 1;
        unlock();
        if (again) {
            http_error(c, 409, "error.busy");
            release(s);
            return;
        }
        id = jobs_submit_key("games.install", s->token, LANE_MOVE, install_job, s, free_session);
        if (id < 0)
            bad = "error.busy";
    } else {
        release(s);
    }
    if (bad) {
        http_error(c, 400, bad);
        return;
    }
    sbuf b;
    sb_init(&b);
    sb_printf(&b, "{\"ok\":true,\"job\":%d}", id);
    http_json(c, 202, &b);
    sb_free(&b);
}

pkg_session *pkg_relay_open(const char *name, int64_t size)
{
    session *s = size > 0 ? calloc(1, sizeof(*s)) : NULL;
    if (!s)
        return NULL;
    str_copy_utf8(s->file, sizeof(s->file), name);
    s->size = size;
    s->running = 1;
    s->refs = 1;
    if (!add_session(s)) {
        free(s);
        return NULL;
    }
    lock();
    s->refs++;
    unlock();
    return s;
}

int pkg_relay_id(const pkg_session *s)
{
    return s->id;
}

int pkg_relay_read(pkg_session *s, int64_t off, void *out, size_t len)
{
    return source_read(s, -1, off, out, len);
}

int64_t pkg_relay_quiet_ms(pkg_session *s)
{
    lock();
    int64_t ms = now_mono_ms() - s->client_ms;
    unlock();
    return ms;
}

const char *pkg_relay_install(job *j, pkg_session *s, int64_t before, int64_t total)
{
    const char *bad = ensure_parsed(s);
    if (bad)
        return bad;
    s->before = before;
    s->total = total;
    return install_session(j, s);
}

void pkg_relay_close(pkg_session *s)
{
    free_session(s);
}

void pkg_stop(void)
{
    lock();
    g_stopping = 1;
    pthread_cond_broadcast(&g_cond);
    unlock();
}
