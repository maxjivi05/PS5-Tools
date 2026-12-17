#include "pldmgr.h"
#include "../core/json.h"
#include "../core/log.h"
#include "../core/util.h"
#include "../net/https.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PLDMGR_MAX_ELF (64u << 20)
#define PLDMGR_MAX_BODY (1u << 20)

static const char *base(void)
{
    const char *e = getenv("PS5T_PLDMGR");
    return e && e[0] ? e : "http://127.0.0.1:8084";
}

static int call(const char *method, const char *path, const void *body, size_t len, const char *type, long timeout,
                https_resp *rs)
{
    char url[512], ct[96];
    https_resp_init(rs);
    if (snprintf(url, sizeof(url), "%s%s", base(), path) >= (int)sizeof(url))
        return -1;
    snprintf(ct, sizeof(ct), "Content-Type: %s", type ? type : "application/json");
    const char *hdrs[] = {"X-PLDMGR-Request: 1", ct, NULL};
    https_req rq;
    memset(&rq, 0, sizeof(rq));
    rq.method = method;
    rq.url = url;
    rq.headers = hdrs;
    rq.body = body;
    rq.body_len = len;
    rq.max_body = PLDMGR_MAX_BODY;
    rq.timeout_s = timeout;
    return https_do(&rq, rs);
}

static int version_like(const char *s, size_t len)
{
    if (len == 0 || len >= 32 || s[0] < '0' || s[0] > '9')
        return 0;
    int dots = 0;
    for (size_t i = 0; i < len; i++) {
        if (s[i] == '.')
            dots++;
        else if (s[i] == '\r' || s[i] == '\n')
            len = i;
        else if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'z') || s[i] == '-'))
            return 0;
    }
    return dots > 0;
}

static jval *get_json(const char *path, long timeout)
{
    https_resp rs;
    int rc = call("GET", path, NULL, 0, NULL, timeout, &rs);
    jval *o = rc == 0 && rs.status == 200 ? json_parse(rs.body.p, rs.body.len) : NULL;
    https_resp_free(&rs);
    return o;
}

int pldmgr_present(char *version, size_t cap)
{
    jval *o = get_json("/api/v1/info", 3);
    if (o && json_bool(o, "ok", 0)) {
        str_copy(version, cap, json_str(o, "version", ""));
        json_free(o);
        return 1;
    }
    json_free(o);
    https_resp rs;
    int rc = call("GET", "/version", NULL, 0, NULL, 3, &rs);
    int ok = rc == 0 && rs.status == 200 && rs.body.p && version_like(rs.body.p, rs.body.len);
    if (ok) {
        char text[32];
        memcpy(text, rs.body.p, rs.body.len);
        text[rs.body.len] = 0;
        text[strcspn(text, "\r\n")] = 0;
        str_copy(version, cap, text);
    }
    https_resp_free(&rs);
    return ok;
}

static int find_slot(const char *filename, char *slot, size_t cap)
{
    jval *o = get_json("/list_payloads", 15);
    int found = 0;
    jval *items = o ? json_get(o, "items") : NULL;
    for (jval *it = items && items->t == J_ARR ? items->child : NULL; it && !found; it = it->next) {
        if (strcmp(json_str(it, "kind", ""), "local") == 0 && strcmp(json_str(it, "filename", ""), filename) == 0) {
            str_copy(slot, cap, json_str(it, "slot", ""));
            found = slot[0] != 0;
        }
    }
    json_free(o);
    return found;
}

static int upload(const char *src, const char *filename)
{
    char *data = NULL;
    size_t len = 0;
    if (fs_read_all(src, &data, &len, PLDMGR_MAX_ELF) != 0 || !len) {
        free(data);
        return -1;
    }
    char path[160];
    snprintf(path, sizeof(path), "/manage:upload?filename=%s&mode=replace", filename);
    https_resp rs;
    int rc = call("POST", path, data, len, "application/octet-stream", 60, &rs);
    int ok = rc == 0 && rs.status == 200;
    https_resp_free(&rs);
    free(data);
    return ok ? 0 : -1;
}

int pldmgr_install(const char *src, const char *filename, char *slot, size_t cap, char *err, size_t ecap)
{
    if (upload(src, filename) != 0) {
        str_copy(err, ecap, "error.pldmgr");
        return -1;
    }
    if (!find_slot(filename, slot, cap)) {
        str_copy(err, ecap, "error.pldmgr");
        return -1;
    }
    log_msg("pldmgr: %s stored as %s", filename, slot);
    return 0;
}

int pldmgr_launch(const char *slot)
{
    char path[256];
    if (snprintf(path, sizeof(path), "/loadpayload:%s", slot) >= (int)sizeof(path))
        return -1;
    https_resp rs;
    int rc = call("POST", path, NULL, 0, "text/plain", 30, &rs);
    int ok = rc == 0 && rs.status == 200;
    https_resp_free(&rs);
    log_msg("pldmgr: launch %s (%s)", slot, ok ? "ok" : "failed");
    return ok ? 0 : -1;
}

static int list_has(const char *csv, const char *slot)
{
    size_t n = strlen(slot);
    for (const char *p = csv; p && *p;) {
        const char *end = strchr(p, ',');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len == n && strncmp(p, slot, n) == 0)
            return 1;
        p = end ? end + 1 : NULL;
    }
    return 0;
}

static int set_list(const char *list, char *err, size_t ecap)
{
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "{\"AUTOLOAD_ENABLED\":true,\"AUTOLOAD_LIST\":");
    sb_json_str(&b, list);
    sb_putc(&b, '}');
    https_resp rs;
    https_resp_init(&rs);
    int rc = b.oom ? -1 : call("POST", "/set_config", b.p, b.len, "application/json", 15, &rs);
    int ok = rc == 0 && rs.status == 200;
    https_resp_free(&rs);
    sb_free(&b);
    if (!ok)
        str_copy(err, ecap, "error.pldmgr");
    return ok ? 0 : -1;
}

static int get_list(char *list, size_t cap, int *enabled, char *err, size_t ecap)
{
    jval *o = get_json("/get_config", 15);
    if (!o) {
        str_copy(err, ecap, "error.pldmgr");
        return -1;
    }
    str_copy(list, cap, json_str(o, "AUTOLOAD_LIST", ""));
    *enabled = json_bool(o, "AUTOLOAD_ENABLED", 0);
    json_free(o);
    return 0;
}

int pldmgr_autoload_put(const char *slot, int front, int *added, char *err, size_t ecap)
{
    *added = 0;
    char list[4096];
    int enabled;
    if (get_list(list, sizeof(list), &enabled, err, ecap) != 0)
        return -1;
    int listed = list_has(list, slot);
    if (listed && enabled)
        return 0;
    char next[sizeof(list) + 160];
    if (listed)
        str_copy(next, sizeof(next), list);
    else if (front)
        snprintf(next, sizeof(next), "%s%s%s", slot, list[0] ? "," : "", list);
    else
        snprintf(next, sizeof(next), "%s%s%s", list, list[0] ? "," : "", slot);
    if (set_list(next, err, ecap) != 0)
        return -1;
    *added = !listed;
    return 0;
}

int pldmgr_autoload_add(const char *slot, int *added, char *err, size_t ecap)
{
    return pldmgr_autoload_put(slot, 0, added, err, ecap);
}

int pldmgr_autoload_drop(const char *filename, int *removed, char *err, size_t ecap)
{
    *removed = 0;
    char slot[160];
    if (!find_slot(filename, slot, sizeof(slot)))
        return 0;
    char list[4096], next[4096] = "";
    int enabled;
    if (get_list(list, sizeof(list), &enabled, err, ecap) != 0)
        return -1;
    if (!list_has(list, slot))
        return 0;
    size_t n = strlen(slot), at = 0;
    for (const char *p = list; p && *p;) {
        const char *end = strchr(p, ',');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len && !(len == n && strncmp(p, slot, n) == 0) && at + len + 2 < sizeof(next)) {
            if (at)
                next[at++] = ',';
            memcpy(next + at, p, len);
            at += len;
            next[at] = 0;
        }
        p = end ? end + 1 : NULL;
    }
    if (set_list(next, err, ecap) != 0)
        return -1;
    *removed = 1;
    return 0;
}

int pldmgr_refresh(const char *src, const char *filename)
{
    char version[32], slot[160];
    if (!pldmgr_present(version, sizeof(version)) || !find_slot(filename, slot, sizeof(slot)))
        return 0;
    int rc = upload(src, filename);
    log_msg("pldmgr: refreshed %s (%s)", slot, rc == 0 ? "ok" : "failed");
    return rc;
}
