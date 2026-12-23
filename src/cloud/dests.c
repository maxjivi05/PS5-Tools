#include "dests.h"
#include "../core/changes.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define DESTS_FILE "backup_dests.json"

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

static void file_path(char *out, size_t cap)
{
    snprintf(out, cap, "%s/%s", ps5t_data_dir(), DESTS_FILE);
}

static void pw_key(const char *id, char *out, size_t cap)
{
    snprintf(out, cap, "destpw_%s", id);
}

static void hk_key(const char *id, char *out, size_t cap)
{
    snprintf(out, cap, "sftphk_%s", id);
}

static int valid_id(const char *s)
{
    size_t n = strlen(s);
    if (n == 0 || n >= DEST_ID_MAX)
        return 0;
    for (const char *p = s; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9')))
            return 0;
    return 1;
}

int dests_path_ok(const char *path)
{
    if (strlen(path) >= 256)
        return 0;
    const char *p = path;
    while (*p) {
        while (*p == '/')
            p++;
        const char *e = p;
        while (*e && *e != '/')
            e++;
        size_t n = (size_t)(e - p);
        if ((n == 1 && p[0] == '.') || (n == 2 && p[0] == '.' && p[1] == '.'))
            return 0;
        for (const char *q = p; q < e; q++)
            if ((unsigned char)*q < 0x20 || *q == '\\')
                return 0;
        p = e;
    }
    return 1;
}

static void normalize_path(char *path)
{
    char out[256];
    size_t o = 0;
    const char *p = path;
    while (*p) {
        while (*p == '/')
            p++;
        if (!*p)
            break;
        if (o && o < sizeof(out) - 1)
            out[o++] = '/';
        while (*p && *p != '/' && o < sizeof(out) - 1)
            out[o++] = *p++;
    }
    out[o] = 0;
    memcpy(path, out, o + 1);
}

static int type_known(const char *t)
{
    return cloud_get(t) != NULL;
}

static void load_password(cloud_dest *d)
{
    char key[40], *json = NULL;
    size_t len = 0;
    d->password[0] = 0;
    pw_key(d->id, key, sizeof(key));
    if (token_store_load(key, &json, &len) != 0)
        return;
    jval *o = json_parse(json, len);
    if (o)
        str_copy(d->password, sizeof(d->password), json_str(o, "password", ""));
    json_free(o);
    free(json);
}

static int save_password(const char *id, const char *pw)
{
    char key[40];
    pw_key(id, key, sizeof(key));
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "{\"password\":");
    sb_json_str(&b, pw);
    sb_putc(&b, '}');
    int rc = token_store_save(key, b.p, b.len);
    sb_free(&b);
    return rc;
}

static void forget(const char *id)
{
    char key[40];
    pw_key(id, key, sizeof(key));
    token_store_delete(key);
    hk_key(id, key, sizeof(key));
    token_store_delete(key);
}

static void slashes(char *s)
{
    for (; *s; s++)
        if (*s == '\\')
            *s = '/';
}

static void split_smb(cloud_dest *d)
{
    char a[sizeof(d->host)];
    str_copy(a, sizeof(a), d->host);
    slashes(a);
    slashes(d->path);
    char *h = a;
    if (strncasecmp(h, "smb://", 6) == 0)
        h += 6;
    while (*h == '/')
        h++;
    char *rest = strchr(h, '/');
    if (rest && !d->share[0]) {
        *rest++ = 0;
        char *sub = strchr(rest, '/');
        if (sub)
            *sub++ = 0;
        str_copy(d->share, sizeof(d->share), rest);
        if (sub && !d->path[0])
            str_copy(d->path, sizeof(d->path), sub);
    }
    if (h != a || rest)
        str_copy(d->host, sizeof(d->host), h);
    char *bs = strchr(d->user, '\\');
    if (bs && !d->domain[0]) {
        *bs = 0;
        str_copy(d->domain, sizeof(d->domain), d->user);
        memmove(d->user, bs + 1, strlen(bs + 1) + 1);
    }
}

static void fill(const jval *o, cloud_dest *d)
{
    str_copy(d->type, sizeof(d->type), json_str(o, "type", ""));
    str_copy_utf8(d->name, sizeof(d->name), json_str(o, "name", ""));
    d->enabled = json_bool(o, "enabled", 1);
    str_copy(d->host, sizeof(d->host), json_str(o, "host", ""));
    d->port = (int)json_int(o, "port", 0, 0, 65535);
    str_copy_utf8(d->share, sizeof(d->share), json_str(o, "share", ""));
    str_copy_utf8(d->path, sizeof(d->path), json_str(o, "path", ""));
    str_copy_utf8(d->user, sizeof(d->user), json_str(o, "user", ""));
    str_copy_utf8(d->domain, sizeof(d->domain), json_str(o, "domain", ""));
    if (strcmp(d->type, "smb") == 0)
        split_smb(d);
    normalize_path(d->path);
}

static int load_locked(cloud_dest *out, int max)
{
    char path[PS5T_PATH_MAX], *json = NULL;
    size_t len = 0;
    file_path(path, sizeof(path));
    if (fs_read_all(path, &json, &len, 64 * 1024) != 0) {
        if (max < 1)
            return 0;
        memset(&out[0], 0, sizeof(out[0]));
        str_copy(out[0].id, sizeof(out[0].id), "gdrive");
        str_copy(out[0].type, sizeof(out[0].type), "gdrive");
        const cloud_provider *g = cloud_get("gdrive");
        out[0].enabled = g && (g->is_linked() || (g->needs_relink && g->needs_relink()));
        return 1;
    }
    jval *root = json_parse(json, len);
    free(json);
    int n = 0;
    jval *arr = root ? json_get(root, "destinations") : NULL;
    for (jval *e = arr ? arr->child : NULL; e && n < max; e = e->next) {
        cloud_dest d;
        memset(&d, 0, sizeof(d));
        str_copy(d.id, sizeof(d.id), json_str(e, "id", ""));
        fill(e, &d);
        if (!valid_id(d.id) || !type_known(d.type))
            continue;
        out[n++] = d;
    }
    json_free(root);
    return n;
}

int dests_load(cloud_dest *out, int max, int with_password)
{
    pthread_mutex_lock(&g_lock);
    int n = load_locked(out, max);
    pthread_mutex_unlock(&g_lock);
    if (with_password)
        for (int i = 0; i < n; i++)
            load_password(&out[i]);
    return n;
}

int dests_get(const char *id, cloud_dest *out, int with_password)
{
    cloud_dest all[DEST_MAX];
    int n = dests_load(all, DEST_MAX, 0);
    for (int i = 0; i < n; i++) {
        if (strcmp(all[i].id, id) == 0) {
            *out = all[i];
            if (with_password)
                load_password(out);
            return 0;
        }
    }
    return -1;
}

int dests_enabled(cloud_dest *out, int max)
{
    cloud_dest all[DEST_MAX];
    int n = dests_load(all, DEST_MAX, 1), k = 0;
    for (int i = 0; i < n && k < max; i++)
        if (all[i].enabled)
            out[k++] = all[i];
    return k;
}

static int validate(cloud_dest *d, char *err, size_t cap)
{
    if (!type_known(d->type)) {
        str_copy(err, cap, "error.bad_request");
        return -1;
    }
    if (strcmp(d->type, "gdrive") == 0)
        return 0;
    if (strcmp(d->type, "usb") == 0)
        return dests_path_ok(d->path) ? 0 : (str_copy(err, cap, "error.dest_path"), -1);
    if (!d->host[0] || strchr(d->host, ' ') || strchr(d->host, '/')) {
        str_copy(err, cap, "error.dest_host");
        return -1;
    }
    if (strcmp(d->type, "smb") == 0 && (!d->share[0] || strchr(d->share, '/') || strchr(d->share, '\\'))) {
        str_copy(err, cap, "error.dest_share");
        return -1;
    }
    if (!dests_path_ok(d->path)) {
        str_copy(err, cap, "error.dest_path");
        return -1;
    }
    return 0;
}

int dests_from_json(const jval *o, cloud_dest *out, char *err, size_t cap)
{
    memset(out, 0, sizeof(*out));
    str_copy(out->id, sizeof(out->id), json_str(o, "id", ""));
    fill(o, out);
    if (validate(out, err, cap) != 0)
        return -1;
    jval *pw = json_get(o, "password");
    if (pw && pw->t == J_STR)
        str_copy(out->password, sizeof(out->password), pw->s);
    else if (valid_id(out->id))
        load_password(out);
    cloud_dest saved;
    if (!valid_id(out->id) || dests_get(out->id, &saved, 0) != 0 || strcmp(saved.host, out->host) != 0 || saved.port != out->port)
        str_copy(out->id, sizeof(out->id), DEST_PROBE);
    return 0;
}

static void new_id(char *out, size_t cap, const cloud_dest *taken, int n)
{
    for (;;) {
        unsigned char r[4];
        arc4random_buf(r, sizeof(r));
        snprintf(out, cap, "d%02x%02x%02x%02x", r[0], r[1], r[2], r[3]);
        int clash = 0;
        for (int i = 0; i < n; i++)
            if (strcmp(taken[i].id, out) == 0)
                clash = 1;
        if (!clash)
            return;
    }
}

static void write_json(sbuf *b, const cloud_dest *d, int n, int public_view)
{
    sb_puts(b, "[");
    for (int i = 0; i < n; i++) {
        const cloud_dest *x = &d[i];
        if (i)
            sb_putc(b, ',');
        sb_puts(b, "{\"id\":");
        sb_json_str(b, x->id);
        sb_puts(b, ",\"type\":");
        sb_json_str(b, x->type);
        sb_puts(b, ",\"name\":");
        sb_json_str(b, x->name);
        sb_printf(b, ",\"enabled\":%s,\"port\":%d", x->enabled ? "true" : "false", x->port);
        sb_puts(b, ",\"host\":");
        sb_json_str(b, x->host);
        sb_puts(b, ",\"share\":");
        sb_json_str(b, x->share);
        sb_puts(b, ",\"path\":");
        sb_json_str(b, x->path);
        sb_puts(b, ",\"user\":");
        sb_json_str(b, x->user);
        sb_puts(b, ",\"domain\":");
        sb_json_str(b, x->domain);
        if (public_view) {
            const cloud_provider *p = cloud_get(x->type);
            cloud_dest pw = *x;
            load_password(&pw);
            sb_printf(b, ",\"has_password\":%s", pw.password[0] ? "true" : "false");
            memset(pw.password, 0, sizeof(pw.password));
            if (p && p->needs_link)
                sb_printf(b, ",\"linked\":%s,\"relink\":%s,\"configured\":%s", p->is_linked() ? "true" : "false",
                          p->needs_relink && p->needs_relink() ? "true" : "false",
                          p->is_configured && p->is_configured() ? "true" : "false");
            sb_printf(b, ",\"default_port\":%d", p ? p->default_port : 0);
        }
        sb_putc(b, '}');
    }
    sb_puts(b, "]");
}

static int store_locked(const cloud_dest *d, int n)
{
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "{\"destinations\":");
    write_json(&b, d, n, 0);
    sb_puts(&b, "}");
    char path[PS5T_PATH_MAX];
    file_path(path, sizeof(path));
    int rc = b.oom ? -1 : fs_write_atomic(path, b.p, b.len, 0600);
    sb_free(&b);
    changes_bump(CH_CLOUD);
    return rc;
}

int dests_use_gdrive(void)
{
    char path[PS5T_PATH_MAX];
    file_path(path, sizeof(path));
    pthread_mutex_lock(&g_lock);
    if (!fs_is_file(path)) {
        pthread_mutex_unlock(&g_lock);
        return 0;
    }
    cloud_dest d[DEST_MAX];
    int n = load_locked(d, DEST_MAX), at = -1;
    for (int i = 0; i < n; i++)
        if (strcmp(d[i].type, "gdrive") == 0)
            at = i;
    if (at < 0 && n < DEST_MAX) {
        at = n++;
        memset(&d[at], 0, sizeof(d[at]));
        str_copy(d[at].id, sizeof(d[at].id), "gdrive");
        str_copy(d[at].type, sizeof(d[at].type), "gdrive");
    }
    int rc = 0;
    if (at >= 0 && !d[at].enabled) {
        d[at].enabled = 1;
        rc = store_locked(d, n);
    }
    pthread_mutex_unlock(&g_lock);
    return rc;
}

int dests_replace(const jval *arr, char *err, size_t cap)
{
    if (!arr || arr->t != J_ARR || json_len(arr) > DEST_MAX) {
        str_copy(err, cap, "error.bad_request");
        return -1;
    }
    pthread_mutex_lock(&g_lock);
    cloud_dest old[DEST_MAX], next[DEST_MAX];
    int nold = load_locked(old, DEST_MAX), n = 0, gdrive = 0;
    const char *pw_new[DEST_MAX] = {0};
    for (const jval *e = arr->child; e; e = e->next) {
        cloud_dest d;
        memset(&d, 0, sizeof(d));
        fill(e, &d);
        if (validate(&d, err, cap) != 0) {
            pthread_mutex_unlock(&g_lock);
            return -1;
        }
        if (strcmp(d.type, "gdrive") == 0) {
            if (gdrive++) {
                str_copy(err, cap, "error.bad_request");
                pthread_mutex_unlock(&g_lock);
                return -1;
            }
            str_copy(d.id, sizeof(d.id), "gdrive");
        } else {
            const char *id = json_str(e, "id", "");
            int known = 0;
            for (int i = 0; i < nold; i++)
                if (valid_id(id) && strcmp(old[i].id, id) == 0 && strcmp(old[i].type, d.type) == 0)
                    known = 1;
            if (known)
                str_copy(d.id, sizeof(d.id), id);
            else
                new_id(d.id, sizeof(d.id), next, n);
        }
        jval *pw = json_get(e, "password");
        pw_new[n] = pw && pw->t == J_STR ? pw->s : NULL;
        next[n++] = d;
    }
    if (store_locked(next, n) != 0) {
        pthread_mutex_unlock(&g_lock);
        str_copy(err, cap, "error.io");
        return -1;
    }
    for (int i = 0; i < nold; i++) {
        int kept = 0, moved = 0;
        for (int k = 0; k < n; k++) {
            if (strcmp(old[i].id, next[k].id) == 0) {
                kept = 1;
                moved = strcmp(old[i].host, next[k].host) != 0 || old[i].port != next[k].port;
            }
        }
        if (!kept)
            forget(old[i].id);
        else if (moved) {
            char key[40];
            hk_key(old[i].id, key, sizeof(key));
            token_store_delete(key);
        }
    }
    for (int i = 0; i < n; i++)
        if (pw_new[i] && strcmp(next[i].type, "gdrive") != 0)
            save_password(next[i].id, pw_new[i]);
    pthread_mutex_unlock(&g_lock);
    return 0;
}

void dests_json(sbuf *b)
{
    cloud_dest d[DEST_MAX];
    int n = dests_load(d, DEST_MAX, 0);
    write_json(b, d, n, 1);
}
