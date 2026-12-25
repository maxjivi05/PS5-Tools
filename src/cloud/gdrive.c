#include "cloud.h"
#include "../core/config.h"
#include "../core/json.h"
#include "../core/log.h"
#include "../net/https.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define GD_SCOPE "https://www.googleapis.com/auth/drive.file"
#define GD_CHUNK (8 * 1024 * 1024)
#define FOLDER_MIME "application/vnd.google-apps.folder"
#define FOLDER_CACHE 64
#define FOLDER_CACHE_SECS 600

#ifndef PS5T_GDRIVE_WEB_CLIENT_ID
#define PS5T_GDRIVE_WEB_CLIENT_ID ""
#endif
#ifndef PS5T_GDRIVE_WEB_CLIENT_SECRET
#define PS5T_GDRIVE_WEB_CLIENT_SECRET ""
#endif

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_client[8];
static int g_loaded;
static char g_refresh[512];
static char g_access[2048];
static int64_t g_expires;
static int g_relink;
static char g_app_id[160];
static char g_app_secret[80];

typedef struct {
    char path[512];
    char id[CLOUD_ID_MAX];
} folder_entry;

static folder_entry g_folders[FOLDER_CACHE];
static int g_nfolders;
static int64_t g_folders_until;

static const char *oauth_base(void)
{
    const char *e = getenv("PS5T_GOOGLE_OAUTH");
    return e && e[0] ? e : "https://oauth2.googleapis.com";
}

static const char *api_base(void)
{
    const char *e = getenv("PS5T_GOOGLE_API");
    return e && e[0] ? e : "https://www.googleapis.com";
}

static void load_locked(void)
{
    if (g_loaded)
        return;
    g_loaded = 1;
    char *text = NULL;
    size_t len = 0;
    if (token_store_load("gdrive", &text, &len) != 0)
        return;
    jval *o = json_parse(text, len);
    free(text);
    if (!o)
        return;
    str_copy(g_refresh, sizeof(g_refresh), json_str(o, "refresh_token", ""));
    str_copy(g_access, sizeof(g_access), json_str(o, "access_token", ""));
    g_expires = (int64_t)json_int(o, "expires_at", 0, 0, INT64_MAX);
    g_relink = json_bool(o, "relink", 0);
    str_copy(g_client, sizeof(g_client), json_str(o, "client", ""));
    str_copy(g_app_id, sizeof(g_app_id), json_str(o, "app_id", ""));
    str_copy(g_app_secret, sizeof(g_app_secret), json_str(o, "app_secret", ""));
    json_free(o);
}

static int save_locked(void)
{
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "{\"refresh_token\":");
    sb_json_str(&b, g_refresh);
    sb_puts(&b, ",\"access_token\":");
    sb_json_str(&b, g_access);
    sb_printf(&b, ",\"expires_at\":%lld,\"relink\":%s,\"client\":", (long long)g_expires, g_relink ? "true" : "false");
    sb_json_str(&b, g_client);
    sb_puts(&b, ",\"app_id\":");
    sb_json_str(&b, g_app_id);
    sb_puts(&b, ",\"app_secret\":");
    sb_json_str(&b, g_app_secret);
    sb_putc(&b, '}');
    int rc = b.oom ? -1 : token_store_save("gdrive", b.p, b.len);
    sb_free(&b);
    return rc;
}

static const char *web_id(void)
{
    const char *e = getenv("PS5T_GOOGLE_WEB_ID");
    return e ? e : PS5T_GDRIVE_WEB_CLIENT_ID;
}

static const char *web_secret(void)
{
    const char *e = getenv("PS5T_GOOGLE_WEB_SECRET");
    return e ? e : PS5T_GDRIVE_WEB_CLIENT_SECRET;
}

static int web_client_set(void)
{
    return web_id()[0] && web_secret()[0];
}

static int gd_is_configured(void)
{
    ps5t_config c;
    config_get(&c);
    if ((c.gdrive_client_id[0] && c.gdrive_client_secret[0]) || web_client_set())
        return 1;
    pthread_mutex_lock(&g_lock);
    load_locked();
    int kept = g_refresh[0] && g_app_id[0] && g_app_secret[0];
    pthread_mutex_unlock(&g_lock);
    return kept;
}

static int gd_phone_link(void)
{
    return web_client_set();
}

typedef struct {
    char id[160];
    char secret[80];
} google_app;

static void current_app(google_app *a, const char *client, const ps5t_config *c)
{
    int web = strcmp(client, "web") == 0;
    str_copy(a->id, sizeof(a->id), web ? web_id() : c->gdrive_client_id);
    str_copy(a->secret, sizeof(a->secret), web ? web_secret() : c->gdrive_client_secret);
}

static void signed_in_app(google_app *a, const char *client, const ps5t_config *c)
{
    current_app(a, client, c);
    pthread_mutex_lock(&g_lock);
    load_locked();
    if (g_app_id[0] && g_app_secret[0] && (!a->id[0] || !a->secret[0] || strcmp(a->id, g_app_id) != 0)) {
        str_copy(a->id, sizeof(a->id), g_app_id);
        str_copy(a->secret, sizeof(a->secret), g_app_secret);
    }
    pthread_mutex_unlock(&g_lock);
}

static void client_form(sbuf *form, const google_app *a)
{
    sb_puts(form, "client_id=");
    url_encode(form, a->id);
    sb_puts(form, "&client_secret=");
    url_encode(form, a->secret);
}

static int gd_is_linked(void)
{
    pthread_mutex_lock(&g_lock);
    load_locked();
    int r = g_refresh[0] != 0 && !g_relink;
    pthread_mutex_unlock(&g_lock);
    return r;
}

static int gd_needs_relink(void)
{
    pthread_mutex_lock(&g_lock);
    load_locked();
    int r = g_refresh[0] != 0 && g_relink;
    pthread_mutex_unlock(&g_lock);
    return r;
}

static void mark_relink(void)
{
    pthread_mutex_lock(&g_lock);
    load_locked();
    if (!g_relink) {
        g_relink = 1;
        g_access[0] = 0;
        g_expires = 0;
        g_nfolders = 0;
        if (save_locked() != 0)
            log_msg("gdrive: could not persist relink state");
        log_msg("gdrive: sign-in rejected, relink required");
    }
    pthread_mutex_unlock(&g_lock);
}

static void forget_folders(void)
{
    pthread_mutex_lock(&g_lock);
    g_nfolders = 0;
    pthread_mutex_unlock(&g_lock);
}

static int gd_link_begin(cloud_link_info *info, char *err, size_t cap)
{
    ps5t_config c;
    config_get(&c);
    if (!c.gdrive_client_id[0] || !c.gdrive_client_secret[0]) {
        str_copy(err, cap, "error.no_client_id");
        return -1;
    }
    sbuf form, url;
    sb_init(&form);
    sb_init(&url);
    sb_puts(&form, "client_id=");
    url_encode(&form, c.gdrive_client_id);
    sb_puts(&form, "&scope=");
    url_encode(&form, GD_SCOPE);
    sb_printf(&url, "%s/device/code", oauth_base());
    int rc = oauth_device_begin(url.p, form.p, "https://www.google.com/device", info, err, cap);
    sb_free(&form);
    sb_free(&url);
    return rc;
}

static int store_token_response(const jval *o, int keep_refresh, const char *client, const google_app *app)
{
    const char *at = json_str(o, "access_token", "");
    const char *rt = json_str(o, "refresh_token", "");
    if (!at[0] || strlen(at) >= sizeof(g_access) || strlen(rt) >= sizeof(g_refresh))
        return -1;
    for (const char *p = at; *p; p++)
        if ((unsigned char)*p <= 0x20 || (unsigned char)*p >= 0x7f)
            return -1;
    pthread_mutex_lock(&g_lock);
    load_locked();
    str_copy(g_access, sizeof(g_access), at);
    if (rt[0] || !keep_refresh)
        str_copy(g_refresh, sizeof(g_refresh), rt);
    if (!keep_refresh) {
        g_relink = 0;
        g_nfolders = 0;
        str_copy(g_client, sizeof(g_client), client);
    }
    str_copy(g_app_id, sizeof(g_app_id), app->id);
    str_copy(g_app_secret, sizeof(g_app_secret), app->secret);
    g_expires = now_unix() + (int64_t)json_int(o, "expires_in", 3600, 0, 365LL * 24 * 3600);
    int rc = save_locked();
    pthread_mutex_unlock(&g_lock);
    return rc;
}

static link_result gd_link_poll(const cloud_link_info *info, char *err, size_t cap)
{
    ps5t_config c;
    config_get(&c);
    google_app app;
    current_app(&app, "", &c);
    sbuf form, url;
    sb_init(&form);
    sb_init(&url);
    client_form(&form, &app);
    sb_puts(&form, "&device_code=");
    url_encode(&form, info->device_code);
    sb_puts(&form, "&grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Adevice_code");
    sb_printf(&url, "%s/token", oauth_base());
    jval *o = NULL;
    link_result res = oauth_device_poll(url.p, form.p, &o, err, cap);
    sb_free(&form);
    sb_free(&url);
    if (res == LINK_DONE) {
        if (!json_str(o, "refresh_token", "")[0]) {
            str_copy(err, cap, "error.oauth");
            res = LINK_FAILED;
        } else if (store_token_response(o, 0, "", &app) != 0) {
            str_copy(err, cap, "error.save_failed");
            res = LINK_FAILED;
        }
    }
    json_free(o);
    return res;
}

static int refresh_access(char *err, size_t cap)
{
    ps5t_config c;
    config_get(&c);
    char refresh[sizeof(g_refresh)], client[sizeof(g_client)];
    pthread_mutex_lock(&g_lock);
    load_locked();
    str_copy(refresh, sizeof(refresh), g_refresh);
    str_copy(client, sizeof(client), g_client);
    pthread_mutex_unlock(&g_lock);
    if (!refresh[0]) {
        str_copy(err, cap, "error.not_linked");
        return -1;
    }
    if (gd_needs_relink()) {
        str_copy(err, cap, "error.relink_required");
        return -1;
    }
    google_app app;
    signed_in_app(&app, client, &c);
    if (!app.id[0] || !app.secret[0]) {
        str_copy(err, cap, "error.google_id_missing");
        return -1;
    }
    sbuf form, url;
    sb_init(&form);
    sb_init(&url);
    client_form(&form, &app);
    sb_puts(&form, "&refresh_token=");
    url_encode(&form, refresh);
    sb_puts(&form, "&grant_type=refresh_token");
    sb_printf(&url, "%s/token", oauth_base());
    https_resp rs;
    https_resp_init(&rs);
    int rc = https_post_form(url.p, form.p, &rs);
    sb_free(&form);
    sb_free(&url);
    jval *o = rc == 0 ? json_parse(rs.body.p, rs.body.len) : NULL;
    if (rc != 0 || rs.status != 200 || !o || store_token_response(o, 1, NULL, &app) != 0) {
        oauth_map_error(o ? json_str(o, "error", "x") : NULL, err, cap);
        if (strcmp(err, "error.relink_required") == 0)
            mark_relink();
        rc = -1;
    }
    json_free(o);
    https_resp_free(&rs);
    return rc;
}

static int gd_link_code(const char *code, char *err, size_t cap)
{
    if (!web_client_set()) {
        str_copy(err, cap, "error.no_client_id");
        return -1;
    }
    ps5t_config c;
    config_get(&c);
    google_app app;
    current_app(&app, "web", &c);
    sbuf form, url;
    sb_init(&form);
    sb_init(&url);
    client_form(&form, &app);
    sb_puts(&form, "&code=");
    url_encode(&form, code);
    sb_puts(&form, "&redirect_uri=&grant_type=authorization_code");
    sb_printf(&url, "%s/token", oauth_base());
    https_resp rs;
    https_resp_init(&rs);
    int rc = https_post_form(url.p, form.p, &rs);
    sb_free(&form);
    sb_free(&url);
    jval *o = rc == 0 ? json_parse(rs.body.p, rs.body.len) : NULL;
    if (rc != 0 || rs.status != 200 || !o) {
        oauth_map_error(o ? json_str(o, "error", "x") : NULL, err, cap);
        rc = -1;
    } else if (!json_str(o, "refresh_token", "")[0]) {
        str_copy(err, cap, "error.oauth");
        rc = -1;
    } else if (store_token_response(o, 0, "web", &app) != 0) {
        str_copy(err, cap, "error.save_failed");
        rc = -1;
    }
    json_free(o);
    https_resp_free(&rs);
    return rc;
}

static int bearer(char *out, size_t cap, int force, char *err, size_t ecap)
{
    pthread_mutex_lock(&g_lock);
    load_locked();
    int fresh = !force && g_access[0] && g_expires > now_unix() + 60;
    pthread_mutex_unlock(&g_lock);
    if (!fresh && refresh_access(err, ecap) != 0)
        return -1;
    pthread_mutex_lock(&g_lock);
    snprintf(out, cap, "Authorization: Bearer %s", g_access);
    pthread_mutex_unlock(&g_lock);
    return 0;
}

static int gd_call(const char *method, const char *url, const char *ctype, const char *const *extra, const void *body,
                   size_t body_len, FILE *sink, int follow, job *j, https_resp *rs, char *err, size_t cap)
{
    for (int attempt = 0; attempt < 2; attempt++) {
        char auth[2200];
        if (bearer(auth, sizeof(auth), attempt > 0, err, cap) != 0)
            return -1;
        char ct[128];
        const char *hdrs[8];
        int n = 0;
        hdrs[n++] = auth;
        if (ctype) {
            snprintf(ct, sizeof(ct), "Content-Type: %s", ctype);
            hdrs[n++] = ct;
        }
        for (int i = 0; extra && extra[i] && n < 7; i++)
            hdrs[n++] = extra[i];
        hdrs[n] = NULL;
        https_req rq;
        memset(&rq, 0, sizeof(rq));
        rq.method = method;
        rq.url = url;
        rq.headers = hdrs;
        rq.body = body;
        rq.body_len = body_len;
        rq.sink = sink;
        rq.follow = follow;
        rq.max_body = sink ? 0 : 4 << 20;
        rq.cancel = j ? job_cancel_flag(j) : NULL;
        if (https_do(&rq, rs) != 0) {
            str_copy(err, cap, j && job_cancelled(j) ? "error.cancelled" : "error.network");
            return -1;
        }
        if (rs->status >= 400 && rs->status != 401 && !sink) {
            char snip[301];
            size_t n = rs->body.len < sizeof(snip) - 1 ? rs->body.len : sizeof(snip) - 1;
            memcpy(snip, rs->body.p ? rs->body.p : "", n);
            snip[n] = 0;
            for (size_t i = 0; i < n; i++)
                if ((unsigned char)snip[i] < 0x20)
                    snip[i] = ' ';
            log_msg("gdrive: %s %d: %s", method, rs->status, snip);
            if (rs->status == 403 && rs->body.p && (strstr(rs->body.p, "SERVICE_DISABLED") || strstr(rs->body.p, "accessNotConfigured"))) {
                str_copy(err, cap, "error.drive_api_disabled");
                return -1;
            }
            if (rs->status == 403 && rs->body.p && strstr(rs->body.p, "storageQuotaExceeded")) {
                str_copy(err, cap, "error.dest_full");
                return -1;
            }
        }
        if (rs->status != 401)
            return 0;
        if (sink && (fflush(sink) != 0 || fseek(sink, 0, SEEK_SET) != 0 || ftruncate(fileno(sink), 0) != 0))
            break;
    }
    str_copy(err, cap, "error.relink_required");
    return -1;
}

static void q_escape(sbuf *b, const char *s)
{
    for (; *s; s++) {
        if (*s == '\'' || *s == '\\')
            sb_putc(b, '\\');
        sb_putc(b, *s);
    }
}

static int folder_lookup(const char *parent, const char *name, int create, char *out, size_t cap, char *err, size_t ecap)
{
    sbuf q, url;
    sb_init(&q);
    sb_init(&url);
    sb_puts(&q, "mimeType='" FOLDER_MIME "' and name='");
    q_escape(&q, name);
    sb_puts(&q, "' and '");
    q_escape(&q, parent);
    sb_puts(&q, "' in parents and trashed=false");
    sb_printf(&url, "%s/drive/v3/files?spaces=drive&fields=files(id,name)&pageSize=10&q=", api_base());
    url_encode(&url, q.p);
    sb_free(&q);
    https_resp rs;
    https_resp_init(&rs);
    int rc = gd_call("GET", url.p, NULL, NULL, NULL, 0, NULL, 0, NULL, &rs, err, ecap);
    sb_free(&url);
    if (rc == 0 && rs.status == 200) {
        jval *o = json_parse(rs.body.p, rs.body.len);
        jval *files = json_get(o, "files");
        if (files && files->child && json_str(files->child, "id", NULL)) {
            str_copy(out, cap, json_str(files->child, "id", ""));
            json_free(o);
            https_resp_free(&rs);
            return 0;
        }
        json_free(o);
    } else if (rc == 0) {
        str_copy(err, ecap, "error.cloud_api");
        https_resp_free(&rs);
        return -1;
    }
    if (rc != 0 || !create) {
        if (rc == 0)
            str_copy(err, ecap, "error.not_found");
        https_resp_free(&rs);
        return -1;
    }
    sbuf meta;
    sb_init(&meta);
    sb_puts(&meta, "{\"name\":");
    sb_json_str(&meta, name);
    sb_puts(&meta, ",\"mimeType\":\"" FOLDER_MIME "\",\"parents\":[");
    sb_json_str(&meta, parent);
    sb_puts(&meta, "]}");
    sbuf curl;
    sb_init(&curl);
    sb_printf(&curl, "%s/drive/v3/files?fields=id", api_base());
    rc = gd_call("POST", curl.p, "application/json; charset=UTF-8", NULL, meta.p, meta.len, NULL, 0, NULL, &rs, err, ecap);
    sb_free(&curl);
    sb_free(&meta);
    if (rc == 0 && (rs.status == 200 || rs.status == 201)) {
        jval *o = json_parse(rs.body.p, rs.body.len);
        const char *id = json_str(o, "id", "");
        str_copy(out, cap, id);
        rc = id[0] ? 0 : -1;
        json_free(o);
    } else {
        rc = -1;
    }
    if (rc != 0 && !err[0])
        str_copy(err, ecap, "error.cloud_api");
    https_resp_free(&rs);
    return rc;
}

static int walk_folders(const char *const *parts, int nparts, int create, char *folder_id, size_t cap, char *err, size_t ecap)
{
    char path[512] = "";
    char parent[CLOUD_ID_MAX] = "root";
    pthread_mutex_lock(&g_lock);
    if (now_mono() >= g_folders_until) {
        g_nfolders = 0;
        g_folders_until = now_mono() + FOLDER_CACHE_SECS;
    }
    pthread_mutex_unlock(&g_lock);
    for (int i = 0; i < nparts; i++) {
        size_t pl = strlen(path);
        snprintf(path + pl, sizeof(path) - pl, "/%s", parts[i]);
        char id[CLOUD_ID_MAX] = "";
        pthread_mutex_lock(&g_lock);
        for (int k = 0; k < g_nfolders; k++)
            if (strcmp(g_folders[k].path, path) == 0)
                str_copy(id, sizeof(id), g_folders[k].id);
        pthread_mutex_unlock(&g_lock);
        if (!id[0]) {
            if (folder_lookup(parent, parts[i], create, id, sizeof(id), err, ecap) != 0)
                return -1;
            pthread_mutex_lock(&g_lock);
            if (g_nfolders < FOLDER_CACHE) {
                str_copy(g_folders[g_nfolders].path, sizeof(g_folders[0].path), path);
                str_copy(g_folders[g_nfolders].id, sizeof(g_folders[0].id), id);
                g_nfolders++;
            }
            pthread_mutex_unlock(&g_lock);
        }
        str_copy(parent, sizeof(parent), id);
    }
    str_copy(folder_id, cap, parent);
    return 0;
}

static int gd_ensure_folder(const cloud_dest *d, const char *const *parts, int nparts, char *folder_id, size_t cap, char *err, size_t ecap)
{
    return walk_folders(parts, nparts, 1, folder_id, cap, err, ecap);
}

static int gd_find_folder(const cloud_dest *d, const char *const *parts, int nparts, char *folder_id, size_t cap, char *err, size_t ecap)
{
    return walk_folders(parts, nparts, 0, folder_id, cap, err, ecap);
}

static int gd_upload(const cloud_dest *d, const char *folder_id, const char *name, cloud_src *src, job *j, char *err, size_t cap)
{
    int64_t total = src->size;
    sbuf meta, url;
    sb_init(&meta);
    sb_init(&url);
    sb_puts(&meta, "{\"name\":");
    sb_json_str(&meta, name);
    sb_puts(&meta, ",\"parents\":[");
    sb_json_str(&meta, folder_id);
    sb_puts(&meta, "]}");
    sb_printf(&url, "%s/upload/drive/v3/files?uploadType=resumable&fields=id", api_base());
    char xlen[64];
    snprintf(xlen, sizeof(xlen), "X-Upload-Content-Length: %lld", (long long)total);
    const char *extra[] = {"X-Upload-Content-Type: application/x-tar", xlen, NULL};
    https_resp rs;
    https_resp_init(&rs);
    int rc = gd_call("POST", url.p, "application/json; charset=UTF-8", extra, meta.p, meta.len, NULL, 0, j, &rs, err, cap);
    sb_free(&meta);
    sb_free(&url);
    char session[2048];
    if (rc != 0 || rs.status != 200 || https_header(&rs, "location", session, sizeof(session)) != 0) {
        if (rc == 0 && rs.status == 404) {
            forget_folders();
            str_copy(err, cap, "error.not_found");
        } else if (rc == 0) {
            str_copy(err, cap, "error.cloud_api");
        }
        https_resp_free(&rs);
        return -1;
    }
    char *chunk = malloc(GD_CHUNK);
    if (!chunk) {
        https_resp_free(&rs);
        str_copy(err, cap, "error.out_of_memory");
        return -1;
    }
    int64_t off = 0;
    int done = 0;
    int retries = 0;
    int resync = 0;
    rc = -1;
    while (!done) {
        if (job_cancelled(j)) {
            str_copy(err, cap, "error.cancelled");
            break;
        }
        size_t want = (size_t)((total - off) > GD_CHUNK ? GD_CHUNK : (total - off));
        if (src->read(src, off, chunk, want) != (int64_t)want) {
            str_copy(err, cap, cloud_src_error(src));
            break;
        }
        char cr[96];
        if (total == 0)
            snprintf(cr, sizeof(cr), "Content-Range: bytes */0");
        else
            snprintf(cr, sizeof(cr), "Content-Range: bytes %lld-%lld/%lld", (long long)off,
                     (long long)(off + (int64_t)want - 1), (long long)total);
        const char *ex[] = {cr, NULL};
        int sent = resync ? -1 : gd_call("PUT", session, "application/x-tar", ex, chunk, want, NULL, 0, j, &rs, err, cap);
        int retried = 0;
        if (sent != 0 && strcmp(err, "error.dest_full") == 0)
            break;
        if (resync || sent != 0 || rs.status >= 500) {
            retried = 1;
            if (job_cancelled(j) || ++retries > 5) {
                if (!err[0])
                    str_copy(err, cap, "error.cloud_api");
                break;
            }
            err[0] = 0;
            sleep_ms(2000u * (unsigned)retries);
            char probe[96];
            snprintf(probe, sizeof(probe), "Content-Range: bytes */%lld", (long long)total);
            const char *px[] = {probe, NULL};
            resync = gd_call("PUT", session, NULL, px, "", 0, NULL, 0, j, &rs, err, cap) != 0 || rs.status >= 500;
            if (resync)
                continue;
        }
        if (rs.status == 200 || rs.status == 201) {
            done = 1;
            rc = 0;
        } else if (rs.status == 308) {
            int64_t end = https_range_end(&rs);
            int64_t next = end >= 0 ? end + 1 : 0;
            if (next > off) {
                retries = 0;
            } else if (!retried) {
                if (++retries > 5) {
                    str_copy(err, cap, "error.cloud_api");
                    break;
                }
                sleep_ms(500u * (unsigned)retries);
            }
            off = next > total ? total : next;
            if (total)
                job_progress(j, (int)(off * 100 / total), NULL, NULL);
        } else {
            str_copy(err, cap, "error.cloud_api");
            break;
        }
    }
    free(chunk);
    https_resp_free(&rs);
    return rc;
}

static int gd_list(const cloud_dest *d, const char *folder_id, cloud_file *out, int max, char *err, size_t cap)
{
    int n = 0;
    char token[512] = "";
    do {
        sbuf q, url;
        sb_init(&q);
        sb_init(&url);
        sb_puts(&q, "'");
        q_escape(&q, folder_id);
        sb_puts(&q, "' in parents and trashed=false");
        sb_printf(&url, "%s/drive/v3/files?spaces=drive&orderBy=name%%20desc&pageSize=200"
                        "&fields=nextPageToken,files(id,name,size,createdTime,mimeType)&q=", api_base());
        url_encode(&url, q.p);
        if (token[0]) {
            sb_puts(&url, "&pageToken=");
            url_encode(&url, token);
        }
        sb_free(&q);
        https_resp rs;
        https_resp_init(&rs);
        int rc = gd_call("GET", url.p, NULL, NULL, NULL, 0, NULL, 0, NULL, &rs, err, cap);
        sb_free(&url);
        if (rc != 0 || rs.status != 200) {
            if (rc == 0 && rs.status == 404)
                forget_folders();
            if (rc == 0)
                str_copy(err, cap, rs.status == 404 ? "error.not_found" : "error.cloud_api");
            https_resp_free(&rs);
            return -1;
        }
        jval *o = json_parse(rs.body.p, rs.body.len);
        https_resp_free(&rs);
        if (!o) {
            str_copy(err, cap, "error.cloud_api");
            return -1;
        }
        for (jval *f = json_get(o, "files") ? json_get(o, "files")->child : NULL; f && n < max; f = f->next) {
            cloud_file *cf = &out[n++];
            memset(cf, 0, sizeof(*cf));
            str_copy(cf->id, sizeof(cf->id), json_str(f, "id", ""));
            str_copy(cf->name, sizeof(cf->name), json_str(f, "name", ""));
            str_copy(cf->created, sizeof(cf->created), json_str(f, "createdTime", ""));
            cf->size = (int64_t)json_int(f, "size", 0, 0, INT64_MAX);
            cf->is_folder = strcmp(json_str(f, "mimeType", ""), FOLDER_MIME) == 0;
        }
        str_copy(token, sizeof(token), json_str(o, "nextPageToken", ""));
        json_free(o);
    } while (token[0] && n < max);
    return n;
}

static int gd_fits(const char *file_id, const char *local, char *err, size_t cap)
{
    sbuf url;
    sb_init(&url);
    sb_printf(&url, "%s/drive/v3/files/", api_base());
    url_encode(&url, file_id);
    sb_puts(&url, "?fields=size");
    https_resp rs;
    https_resp_init(&rs);
    int rc = gd_call("GET", url.p, NULL, NULL, NULL, 0, NULL, 0, NULL, &rs, err, cap);
    sb_free(&url);
    jval *o = rc == 0 && rs.status == 200 ? json_parse(rs.body.p, rs.body.len) : NULL;
    https_resp_free(&rs);
    if (rc != 0)
        return -1;
    if (!o) {
        str_copy(err, cap, "error.cloud_api");
        return -1;
    }
    const char *sz = json_str(o, "size", NULL);
    long long size = sz ? strtoll(sz, NULL, 10) : (long long)json_int(o, "size", -1, -1, INT64_MAX);
    json_free(o);
    char dir[PS5T_PATH_MAX];
    str_copy(dir, sizeof(dir), local);
    char *sl = strrchr(dir, '/');
    if (sl)
        *sl = 0;
    if (size < 0) {
        str_copy(err, cap, "error.cloud_api");
        return -1;
    }
    if (!fs_space_ok(dir, (uint64_t)size, 512ull << 20)) {
        str_copy(err, cap, "error.no_space_console");
        return -1;
    }
    return 0;
}

static int gd_download(const cloud_dest *d, const char *file_id, const char *local, job *j, char *err, size_t cap)
{
    if (gd_fits(file_id, local, err, cap) != 0)
        return -1;
    FILE *f = fopen(local, "wb");
    if (!f) {
        str_copy(err, cap, "error.io");
        return -1;
    }
    sbuf url;
    sb_init(&url);
    sb_printf(&url, "%s/drive/v3/files/", api_base());
    url_encode(&url, file_id);
    sb_puts(&url, "?alt=media");
    https_resp rs;
    https_resp_init(&rs);
    int rc = gd_call("GET", url.p, NULL, NULL, NULL, 0, f, 1, j, &rs, err, cap);
    sb_free(&url);
    if (fclose(f) != 0 && rc == 0) {
        str_copy(err, cap, "error.io");
        rc = -1;
    }
    if (rc == 0 && rs.status != 200) {
        str_copy(err, cap, "error.cloud_api");
        rc = -1;
    }
    https_resp_free(&rs);
    return rc;
}

static int gd_remove(const cloud_dest *d, const char *file_id, char *err, size_t cap)
{
    sbuf url;
    sb_init(&url);
    sb_printf(&url, "%s/drive/v3/files/", api_base());
    url_encode(&url, file_id);
    https_resp rs;
    https_resp_init(&rs);
    int rc = gd_call("DELETE", url.p, NULL, NULL, NULL, 0, NULL, 0, NULL, &rs, err, cap);
    sb_free(&url);
    if (rc == 0 && rs.status != 204 && rs.status != 200 && rs.status != 404) {
        str_copy(err, cap, "error.cloud_api");
        rc = -1;
    }
    https_resp_free(&rs);
    return rc;
}

static int gd_unlink(void)
{
    char token[sizeof(g_refresh)];
    pthread_mutex_lock(&g_lock);
    load_locked();
    str_copy(token, sizeof(token), g_refresh);
    g_refresh[0] = 0;
    g_access[0] = 0;
    g_expires = 0;
    g_nfolders = 0;
    g_relink = 0;
    g_client[0] = 0;
    g_app_id[0] = 0;
    g_app_secret[0] = 0;
    pthread_mutex_unlock(&g_lock);
    if (token[0]) {
        sbuf form, url;
        sb_init(&form);
        sb_init(&url);
        sb_puts(&form, "token=");
        url_encode(&form, token);
        sb_printf(&url, "%s/revoke", oauth_base());
        https_resp rs;
        https_resp_init(&rs);
        if (https_post_form(url.p, form.p, &rs) != 0 || rs.status != 200)
            log_msg("gdrive: token revoke did not succeed (status %d)", rs.status);
        https_resp_free(&rs);
        sb_free(&form);
        sb_free(&url);
    }
    return token_store_delete("gdrive");
}

static int gd_check(const cloud_dest *d, char *err, size_t cap)
{
    if (!gd_is_linked()) {
        str_copy(err, cap, "error.not_linked");
        return -1;
    }
    const char *parts[] = {CLOUD_ROOT};
    char id[CLOUD_ID_MAX];
    return walk_folders(parts, 1, 1, id, sizeof(id), err, cap);
}

const cloud_provider cloud_gdrive = {
    .id = "gdrive",
    .name_key = "provider.gdrive",
    .needs_link = 1,
    .is_configured = gd_is_configured,
    .is_linked = gd_is_linked,
    .needs_relink = gd_needs_relink,
    .link_begin = gd_link_begin,
    .link_poll = gd_link_poll,
    .phone_link = gd_phone_link,
    .link_code = gd_link_code,
    .unlink = gd_unlink,
    .check = gd_check,
    .ensure_folder = gd_ensure_folder,
    .find_folder = gd_find_folder,
    .upload = gd_upload,
    .list = gd_list,
    .download = gd_download,
    .remove = gd_remove,
};
