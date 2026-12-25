#include "github.h"
#include "../cloud/cloud.h"
#include "../core/changes.h"
#include "../core/config.h"
#include "../core/i18n.h"
#include "../core/jobs.h"
#include "../core/json.h"
#include "../core/log.h"
#include "../net/https.h"
#include "../net/oauth_device.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static link_state g_link = LINK_STATE_INIT;
static pthread_mutex_t g_renewing = PTHREAD_MUTEX_INITIALIZER;
static char g_token[160];
static char g_refresh[256];
static int64_t g_until;
static int64_t g_renew_after;
static char g_login[64];
static int g_loaded;
static int g_expired;

#define RENEW_EARLY_S 600
#define RENEW_AGAIN_S 60

static const char *oauth_base(void)
{
    const char *e = getenv("PS5T_GITHUB_OAUTH");
    return e && e[0] ? e : "https://github.com/login";
}

const char *github_api_base(void)
{
    const char *e = getenv("PS5T_GITHUB_API");
    return e && e[0] ? e : "https://api.github.com";
}

static void load_locked(void)
{
    if (g_loaded)
        return;
    g_loaded = 1;
    char *text = NULL;
    size_t len = 0;
    if (token_store_load("github", &text, &len) != 0)
        return;
    jval *o = json_parse(text, len);
    str_copy(g_token, sizeof(g_token), json_str(o, "token", ""));
    str_copy(g_login, sizeof(g_login), json_str(o, "login", ""));
    str_copy(g_refresh, sizeof(g_refresh), json_str(o, "refresh", ""));
    g_until = (int64_t)json_num(o, "until", 0);
    json_free(o);
    free(text);
}

int github_linked(void)
{
    pthread_mutex_lock(&g_lock);
    load_locked();
    int r = g_token[0] != 0;
    pthread_mutex_unlock(&g_lock);
    return r;
}

void github_headers(gh_headers *h, const char *accept, int with_auth)
{
    int n = 0;
    h->list[n++] = accept ? accept : "Accept: application/vnd.github+json";
    h->list[n++] = "X-GitHub-Api-Version: 2022-11-28";
    h->auth[0] = 0;
    if (with_auth) {
        github_renew(0);
        pthread_mutex_lock(&g_lock);
        load_locked();
        if (g_token[0])
            snprintf(h->auth, sizeof(h->auth), "Authorization: Bearer %s", g_token);
        pthread_mutex_unlock(&g_lock);
        if (h->auth[0])
            h->list[n++] = h->auth;
    }
    h->list[n] = NULL;
}

static int fetch_login(const char *token, char *login, size_t lcap, char *err, size_t cap)
{
    char auth[200];
    snprintf(auth, sizeof(auth), "Authorization: Bearer %s", token);
    const char *hdrs[] = {"Accept: application/vnd.github+json", "X-GitHub-Api-Version: 2022-11-28", auth, NULL};
    sbuf url;
    sb_init(&url);
    sb_printf(&url, "%s/user", github_api_base());
    https_req rq;
    memset(&rq, 0, sizeof(rq));
    rq.method = "GET";
    rq.url = url.p;
    rq.headers = hdrs;
    rq.max_body = 1 << 20;
    https_resp rs;
    https_resp_init(&rs);
    int rc = https_do(&rq, &rs);
    sb_free(&url);
    jval *o = rc == 0 && rs.status == 200 ? json_parse(rs.body.p, rs.body.len) : NULL;
    int status = rs.status;
    https_resp_free(&rs);
    if (!o) {
        str_copy(err, cap, rc != 0 ? "error.network" : status == 401 ? "error.invalid_token" : "error.github");
        return -1;
    }
    str_copy(login, lcap, json_str(o, "login", ""));
    json_free(o);
    return 0;
}

static int store(const char *token, const char *login, const char *refresh, int64_t until)
{
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "{\"token\":");
    sb_json_str(&b, token);
    sb_puts(&b, ",\"login\":");
    sb_json_str(&b, login);
    if (refresh[0]) {
        sb_puts(&b, ",\"refresh\":");
        sb_json_str(&b, refresh);
        sb_printf(&b, ",\"until\":%lld", (long long)until);
    }
    sb_putc(&b, '}');
    int rc = b.oom ? -1 : token_store_save("github", b.p, b.len);
    sb_free(&b);
    if (rc == 0) {
        pthread_mutex_lock(&g_lock);
        g_loaded = 1;
        g_expired = 0;
        str_copy(g_token, sizeof(g_token), token);
        str_copy(g_login, sizeof(g_login), login);
        str_copy(g_refresh, sizeof(g_refresh), refresh);
        g_until = until;
        g_renew_after = 0;
        pthread_mutex_unlock(&g_lock);
    }
    return rc;
}

static int valid_token(const char *t, size_t cap)
{
    size_t n = strlen(t);
    if (n < 20 || n >= cap)
        return 0;
    for (const char *p = t; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_'))
            return 0;
    return 1;
}

static int store_reply(const jval *o, const char *login)
{
    const char *tok = json_str(o, "access_token", ""), *refresh = json_str(o, "refresh_token", "");
    double lasts = json_num(o, "expires_in", 0);
    if (!valid_token(tok, sizeof(g_token) - 10))
        return -1;
    if (!valid_token(refresh, sizeof(g_refresh)) || lasts <= 0)
        refresh = "";
    int64_t until = refresh[0] ? (int64_t)time(NULL) + (int64_t)lasts : 0;
    if (store(tok, login, refresh, until) != 0)
        return -2;
    log_msg("github: signed in, %s", refresh[0] ? "renews itself" : "no end date");
    return 0;
}

static void drop_refresh(void)
{
    char token[sizeof(g_token)], login[sizeof(g_login)];
    pthread_mutex_lock(&g_lock);
    str_copy(token, sizeof(token), g_token);
    str_copy(login, sizeof(login), g_login);
    pthread_mutex_unlock(&g_lock);
    store(token, login, "", 0);
    github_note_rejected(NULL, 0);
}

int github_renew(int rejected)
{
    char old[sizeof(g_refresh)], login[sizeof(g_login)];
    int64_t now = (int64_t)time(NULL);
    int rc = -1;
    pthread_mutex_lock(&g_renewing);
    pthread_mutex_lock(&g_lock);
    load_locked();
    int due = g_token[0] && g_refresh[0] && now >= g_renew_after && (rejected || now >= g_until - RENEW_EARLY_S);
    str_copy(old, sizeof(old), g_refresh);
    str_copy(login, sizeof(login), g_login);
    if (due)
        g_renew_after = now + RENEW_AGAIN_S;
    pthread_mutex_unlock(&g_lock);
    if (due) {
        ps5t_config c;
        config_get(&c);
        sbuf form, url;
        sb_init(&form);
        sb_init(&url);
        sb_puts(&form, "client_id=");
        url_encode(&form, c.github_client_id);
        sb_puts(&form, "&grant_type=refresh_token&refresh_token=");
        url_encode(&form, old);
        sb_printf(&url, "%s/oauth/access_token", oauth_base());
        jval *o = NULL;
        char err[64] = "";
        link_result r = oauth_device_poll(url.p, form.p, &o, err, sizeof(err));
        sb_free(&form);
        sb_free(&url);
        pthread_mutex_lock(&g_lock);
        int same = strcmp(old, g_refresh) == 0;
        pthread_mutex_unlock(&g_lock);
        if (r == LINK_DONE) {
            rc = same ? store_reply(o, login) : -1;
            json_free(o);
        } else if (same && strcmp(err, "error.relink_required") == 0) {
            log_msg("github: renewing the sign-in was refused: %s", err);
            drop_refresh();
        }
    }
    pthread_mutex_unlock(&g_renewing);
    return rc;
}

static int gh_begin(cloud_link_info *info, char *err, size_t cap)
{
    ps5t_config c;
    config_get(&c);
    if (!c.github_client_id[0]) {
        str_copy(err, cap, "error.no_github_client_id");
        return -1;
    }
    sbuf form, url;
    sb_init(&form);
    sb_init(&url);
    sb_puts(&form, "client_id=");
    url_encode(&form, c.github_client_id);
    sb_printf(&url, "%s/device/code", oauth_base());
    int rc = oauth_device_begin(url.p, form.p, "https://github.com/login/device", info, err, cap);
    sb_free(&form);
    sb_free(&url);
    return rc;
}

static link_result gh_poll(const cloud_link_info *info, char *err, size_t cap)
{
    ps5t_config c;
    config_get(&c);
    sbuf form, url;
    sb_init(&form);
    sb_init(&url);
    sb_puts(&form, "client_id=");
    url_encode(&form, c.github_client_id);
    sb_puts(&form, "&device_code=");
    url_encode(&form, info->device_code);
    sb_puts(&form, "&grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Adevice_code");
    sb_printf(&url, "%s/oauth/access_token", oauth_base());
    jval *o = NULL;
    link_result r = oauth_device_poll(url.p, form.p, &o, err, cap);
    sb_free(&form);
    sb_free(&url);
    if (r == LINK_DONE) {
        char login[64] = "";
        fetch_login(json_str(o, "access_token", ""), login, sizeof(login), err, cap);
        int rc = store_reply(o, login);
        if (rc != 0) {
            str_copy(err, cap, rc == -1 ? "error.oauth" : "error.save_failed");
            r = LINK_FAILED;
        }
    }
    json_free(o);
    return r;
}

static int link_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    if (oauth_device_run(j, &g_link, gh_begin, gh_poll, err, cap) != 0)
        return -1;
    i18n_notify(NOTE_SYSTEM, "notify.github_linked", NULL, 0);
    return 0;
}

static int token_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    const char *tok = arg;
    char login[64] = "";
    job_progress(j, -1, "job.checking", "GitHub");
    if (fetch_login(tok, login, sizeof(login), err, cap) != 0)
        return -1;
    if (store(tok, login, "", 0) != 0) {
        str_copy(err, cap, "error.save_failed");
        return -1;
    }
    sb_puts(res, "{\"login\":");
    sb_json_str(res, login);
    sb_putc(res, '}');
    return 0;
}

int github_link_submit(void)
{
    return jobs_submit("github.link", LANE_LINK, link_job, NULL, NULL);
}

int github_token_submit(const char *token)
{
    if (!token || !valid_token(token, sizeof(g_token) - 10))
        return -2;
    char *dup = strdup(token);
    if (!dup)
        return -1;
    return jobs_submit_key("github.token", NULL, LANE_CLOUD, token_job, dup, free);
}

void github_note_rejected(const char *body, size_t len)
{
    static int64_t last;
    int64_t now = (int64_t)time(NULL);
    pthread_mutex_lock(&g_lock);
    int news = !g_expired;
    g_expired = 1;
    pthread_mutex_unlock(&g_lock);
    if (news)
        changes_bump(CH_GITHUB);
    if (now - last < 600)
        return;
    last = now;
    char kind[8] = "";
    pthread_mutex_lock(&g_lock);
    load_locked();
    const char *u = strchr(g_token, '_');
    if (u && u - g_token < 5)
        snprintf(kind, sizeof(kind), "%.*s", (int)(u - g_token + 1), g_token);
    pthread_mutex_unlock(&g_lock);
    jval *o = body && len ? json_parse(body, len) : NULL;
    log_msg("github: token %s rejected: %s; public checks continue without sign-in", kind[0] ? kind : "?", json_str(o, "message", "no message"));
    json_free(o);
}

int github_unlink(void)
{
    pthread_mutex_lock(&g_lock);
    g_loaded = 1;
    g_expired = 0;
    g_token[0] = 0;
    g_login[0] = 0;
    g_refresh[0] = 0;
    g_until = 0;
    pthread_mutex_unlock(&g_lock);
    return token_store_delete("github");
}

void github_status_json(sbuf *b)
{
    ps5t_config c;
    config_get(&c);
    pthread_mutex_lock(&g_lock);
    load_locked();
    sb_printf(b, "{\"linked\":%s,\"expired\":%s,\"client_id_set\":%s,\"login\":", g_token[0] ? "true" : "false",
              g_token[0] && g_expired ? "true" : "false", c.github_client_id[0] ? "true" : "false");
    sb_json_str(b, g_login);
    pthread_mutex_unlock(&g_lock);
    sb_puts(b, ",\"link\":");
    link_state_json(&g_link, b);
    sb_putc(b, '}');
}
