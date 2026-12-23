#include "https.h"
#include "../core/log.h"
#include "dnsfb.h"

#include <curl/curl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const unsigned char ps5t_cacert[];
extern const size_t ps5t_cacert_len;

static pthread_once_t g_once = PTHREAD_ONCE_INIT;

#define ALT_SLOTS 8

typedef struct {
    char host[128];
    char ip[64];
} alt_entry;

static pthread_mutex_t g_alt_lock = PTHREAD_MUTEX_INITIALIZER;
static alt_entry g_alt[ALT_SLOTS];
static unsigned g_alt_next;

static int alt_get(const char *host, char *ip, size_t cap)
{
    int found = 0;
    pthread_mutex_lock(&g_alt_lock);
    for (int i = 0; i < ALT_SLOTS && !found; i++)
        if (g_alt[i].host[0] && strcmp(g_alt[i].host, host) == 0) {
            snprintf(ip, cap, "%s", g_alt[i].ip);
            found = 1;
        }
    pthread_mutex_unlock(&g_alt_lock);
    return found;
}

static void alt_set(const char *host, const char *ip)
{
    pthread_mutex_lock(&g_alt_lock);
    int slot = -1;
    for (int i = 0; i < ALT_SLOTS && slot < 0; i++)
        if (strcmp(g_alt[i].host, host) == 0)
            slot = i;
    if (slot < 0)
        slot = (int)(g_alt_next++ % ALT_SLOTS);
    if (ip) {
        snprintf(g_alt[slot].host, sizeof(g_alt[slot].host), "%s", host);
        snprintf(g_alt[slot].ip, sizeof(g_alt[slot].ip), "%s", ip);
    } else if (strcmp(g_alt[slot].host, host) == 0) {
        g_alt[slot].host[0] = 0;
    }
    pthread_mutex_unlock(&g_alt_lock);
}

static void init_once(void)
{
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

int https_init(void)
{
    pthread_once(&g_once, init_once);
    return 0;
}

void https_term(void)
{
}

typedef struct {
    const https_req *rq;
    https_resp *rs;
    size_t total;
    int failed;
} ctx_t;

static size_t on_body(char *p, size_t sz, size_t nm, void *u)
{
    ctx_t *c = u;
    size_t n = sz * nm;
    if (c->rq->cancel && *c->rq->cancel)
        return 0;
    c->total += n;
    if (c->rq->max_body && c->total > c->rq->max_body) {
        c->failed = 1;
        return 0;
    }
    if (c->rq->sink)
        return fwrite(p, 1, n, c->rq->sink);
    sb_putn(&c->rs->body, p, n);
    return c->rs->body.oom ? 0 : n;
}

static int on_xfer(void *u, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ultotal, curl_off_t ulnow)
{
    ctx_t *c = u;
    if (c->rq->cancel && *c->rq->cancel)
        return 1;
    if (dltotal > 0 && c->rq->progress)
        c->rq->progress(c->rq->progress_ctx, (int64_t)dlnow, (int64_t)dltotal);
    return 0;
}

static size_t on_header(char *p, size_t sz, size_t nm, void *u)
{
    ctx_t *c = u;
    size_t n = sz * nm;
    if (n >= 5 && strncmp(p, "HTTP/", 5) == 0)
        sb_reset(&c->rs->headers);
    else
        sb_putn(&c->rs->headers, p, n);
    return n;
}

static void url_host(const char *url, char *host, size_t cap, int *port)
{
    host[0] = 0;
    *port = strncmp(url, "https://", 8) == 0 ? 443 : 80;
    const char *p = strstr(url, "://");
    if (!p)
        return;
    p += 3;
    size_t n = strcspn(p, ":/?#");
    if (n >= cap)
        return;
    memcpy(host, p, n);
    host[n] = 0;
    if (p[n] == ':')
        *port = atoi(p + n + 1);
}

static CURLcode perform(const https_req *rq, https_resp *rs, ctx_t *c, struct curl_slist *resolve, char *ip, size_t ipcap, long *oserr)
{
    rs->status = 0;
    sb_reset(&rs->body);
    sb_reset(&rs->headers);
    CURL *h = curl_easy_init();
    if (!h)
        return CURLE_FAILED_INIT;
    struct curl_slist *list = NULL;
    for (const char *const *x = rq->headers; x && *x; x++)
        list = curl_slist_append(list, *x);
    list = curl_slist_append(list, "Expect:");
    curl_easy_setopt(h, CURLOPT_URL, rq->url);
    curl_easy_setopt(h, CURLOPT_CUSTOMREQUEST, rq->method);
    curl_easy_setopt(h, CURLOPT_HTTPHEADER, list);
    curl_easy_setopt(h, CURLOPT_USERAGENT, "PS5-Tools/1.0");
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, rq->follow ? 1L : 0L);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, on_body);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, c);
    if (rq->progress || rq->cancel) {
        curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, on_xfer);
        curl_easy_setopt(h, CURLOPT_XFERINFODATA, c);
    }
    curl_easy_setopt(h, CURLOPT_HEADERFUNCTION, on_header);
    curl_easy_setopt(h, CURLOPT_HEADERDATA, c);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_TIME, 60L);
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(h, CURLOPT_REDIR_PROTOCOLS_STR, strncmp(rq->url, "https://", 8) == 0 ? "https" : "http,https");
    if (rq->timeout_s > 0)
        curl_easy_setopt(h, CURLOPT_TIMEOUT, rq->timeout_s);
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 2L);
    struct curl_blob ca = {(void *)ps5t_cacert, ps5t_cacert_len, CURL_BLOB_NOCOPY};
    curl_easy_setopt(h, CURLOPT_CAINFO_BLOB, &ca);
    if (strcmp(rq->method, "GET") != 0 && strcmp(rq->method, "DELETE") != 0) {
        curl_easy_setopt(h, CURLOPT_POSTFIELDS, rq->body ? (const char *)rq->body : "");
        curl_easy_setopt(h, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)rq->body_len);
    }
    if (resolve)
        curl_easy_setopt(h, CURLOPT_RESOLVE, resolve);
    CURLcode rc = curl_easy_perform(h);
    long status = 0;
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &status);
    rs->status = (int)status;
    char *primary = NULL;
    if (curl_easy_getinfo(h, CURLINFO_PRIMARY_IP, &primary) == CURLE_OK && primary)
        snprintf(ip, ipcap, "%s", primary);
    curl_easy_getinfo(h, CURLINFO_OS_ERRNO, oserr);
    curl_slist_free_all(list);
    curl_easy_cleanup(h);
    return rc;
}

int https_do(const https_req *rq, https_resp *rs)
{
    https_init();
    ctx_t c = {rq, rs, 0, 0};
    char ip[64] = "", host[128] = "", alt[64] = "";
    long oserr = 0;
    int port = 0;
    url_host(rq->url, host, sizeof(host), &port);
    CURLcode rc;
    int known = host[0] && port > 0 && alt_get(host, alt, sizeof(alt));
    if (known) {
        char entry[256];
        snprintf(entry, sizeof(entry), "%s:%d:%s", host, port, alt);
        struct curl_slist *resolve = curl_slist_append(NULL, entry);
        rc = perform(rq, rs, &c, resolve, ip, sizeof(ip), &oserr);
        curl_slist_free_all(resolve);
        if (rc == CURLE_COULDNT_CONNECT && c.total == 0) {
            alt_set(host, NULL);
            rc = perform(rq, rs, &c, NULL, ip, sizeof(ip), &oserr);
        }
    } else {
        rc = perform(rq, rs, &c, NULL, ip, sizeof(ip), &oserr);
    }
    if ((rc == CURLE_COULDNT_CONNECT || rc == CURLE_COULDNT_RESOLVE_HOST) && c.total == 0 && !(rq->cancel && *rq->cancel) && host[0] &&
        port > 0) {
        log_msg("https: %s connect failed (address %s, os error %ld)", host, ip[0] ? ip : "none", oserr);
        if (dns_public_a(host, alt, sizeof(alt)) == 0 && strcmp(alt, ip) != 0) {
            char entry[256];
            snprintf(entry, sizeof(entry), "%s:%d:%s", host, port, alt);
            struct curl_slist *resolve = curl_slist_append(NULL, entry);
            log_msg("https: retrying %s via public DNS address %s", host, alt);
            ip[0] = 0;
            rc = perform(rq, rs, &c, resolve, ip, sizeof(ip), &oserr);
            curl_slist_free_all(resolve);
            if (rc == CURLE_OK)
                alt_set(host, alt);
        }
    }
    if (rc != CURLE_OK || c.failed) {
        log_msg("https: %s %s failed: %s", rq->method, rq->url, curl_easy_strerror(rc));
        return -1;
    }
    return 0;
}
