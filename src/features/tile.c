#include "tile.h"
#include "../core/config.h"
#include "../core/jobs.h"
#include "../core/log.h"
#include "../platform/platform.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void offline_path(char *out, size_t cap)
{
    config_path(out, cap, "launcher_cache");
}

static int offline_ready(void)
{
    char path[PS5T_PATH_MAX];
    offline_path(path, sizeof(path));
    char *text = NULL;
    size_t len = 0;
    int ok = fs_read_all(path, &text, &len, 64) == 0 && strcmp(text, PS5T_VERSION) == 0;
    free(text);
    return ok;
}

static void h_cached(http_ctx *c)
{
    char v[32] = "";
    http_query(c, "v", v, sizeof(v));
    if (strcmp(v, PS5T_VERSION) != 0) {
        http_error(c, 409, "error.bad_request");
        return;
    }
    char path[PS5T_PATH_MAX];
    offline_path(path, sizeof(path));
    if (fs_write_atomic(path, v, strlen(v), 0644) != 0) {
        http_error(c, 500, "error.io");
        return;
    }
    log_msg("tile: launcher saved for offline use (%s)", v);
    http_send(c, 200, "application/json", "{\"ok\":true}", 11, NULL);
}

static void h_failed(http_ctx *c)
{
    char why[128] = "";
    http_query(c, "why", why, sizeof(why));
    for (char *p = why; *p; p++)
        if ((unsigned char)*p < 0x20 || (unsigned char)*p > 0x7e)
            *p = '?';
    log_msg("tile: launcher save failed: %s", why[0] ? why : "unknown");
    http_send(c, 200, "application/json", "{\"ok\":true}", 11, NULL);
}

static int firmware_at(const char *p, char *out, size_t cap)
{
    p += 11;
    while (*p == ' ')
        p++;
    while (*p >= '0' && *p <= '9')
        p++;
    if (*p != '/' && *p != ' ')
        return -1;
    p++;
    char *end;
    long major = strtol(p, &end, 10);
    if (end == p || *end != '.' || major < 0 || major > 99)
        return -1;
    p = end + 1;
    long minor = strtol(p, &end, 16);
    if (end == p || minor < 0 || minor > 0xff)
        return -1;
    int n = snprintf(out, cap, "%ld.%02lx", major, minor);
    return n > 0 && (size_t)n < cap ? 0 : -1;
}

int tile_launcher_firmware(const char *ua, char *out, size_t cap)
{
    for (const char *p = ua ? strstr(ua, "PlayStation") : NULL; p; p = strstr(p + 11, "PlayStation"))
        if (firmware_at(p, out, cap) == 0)
            return 0;
    return -1;
}

static int offsets_line(const char *line, size_t len, const char **name, size_t *nlen)
{
    static const char tag[] = "/offsets/";
    for (size_t i = 0; i + sizeof(tag) - 1 <= len; i++) {
        if (memcmp(line + i, tag, sizeof(tag) - 1) == 0) {
            *name = line + i + sizeof(tag) - 1;
            *nlen = len - i - (sizeof(tag) - 1);
            return 1;
        }
    }
    return 0;
}

static int line_has(const char *line, size_t len, const char *tag)
{
    size_t tl = strlen(tag);
    for (size_t i = 0; i + tl <= len; i++)
        if (memcmp(line + i, tag, tl) == 0)
            return 1;
    return 0;
}

void tile_launcher_manifest(const char *m, size_t len, const char *fw, sbuf *out)
{
    char want[40] = "";
    int known = 0;
    if (fw && fw[0]) {
        snprintf(want, sizeof(want), "%s.js", fw);
        for (size_t i = 0; i < len;) {
            const char *nl = memchr(m + i, '\n', len - i);
            size_t ll = nl ? (size_t)(nl - (m + i)) : len - i;
            const char *name;
            size_t nlen;
            if (offsets_line(m + i, ll, &name, &nlen) && nlen == strlen(want) && memcmp(name, want, nlen) == 0)
                known = 1;
            i += ll + (nl ? 1 : 0);
        }
    }
    int legacy = known && atoi(fw) < 14;
    int late = known && !legacy && strcmp(fw, "14.20") >= 0;
    int line_no = 0;
    for (size_t i = 0; i < len;) {
        const char *nl = memchr(m + i, '\n', len - i);
        size_t ll = nl ? (size_t)(nl - (m + i)) : len - i;
        const char *name;
        size_t nlen;
        int keep = !known || !offsets_line(m + i, ll, &name, &nlen) || (nlen == strlen(want) && memcmp(name, want, nlen) == 0);
        if (keep && known && (legacy || late) && line_has(m + i, ll, "/m14/"))
            keep = 0;
        if (keep && known && strcmp(fw, "14.10") != 0 && line_has(m + i, ll, "/tlg/"))
            keep = 0;
        if (keep && known && !late && line_has(m + i, ll, "/elnino/"))
            keep = 0;
        if (keep) {
            sb_putn(out, m + i, ll);
            if (known && line_no == 1)
                sb_printf(out, " fw %s", fw);
            if (nl)
                sb_putc(out, '\n');
        }
        line_no++;
        i += ll + (nl ? 1 : 0);
    }
}

static void h_manifest(http_ctx *c)
{
    for (int i = 0; i < g_launcher_count; i++) {
        if (strcmp(g_launcher[i].path, "/cache.appcache") != 0)
            continue;
        char fw[16] = "";
        tile_launcher_firmware(c->user_agent, fw, sizeof(fw));
        sbuf b;
        sb_init(&b);
        tile_launcher_manifest((const char *)g_launcher[i].data, g_launcher[i].len, fw, &b);
        http_send(c, 200, g_launcher[i].mime, b.p ? b.p : "", b.len, "Cache-Control: no-cache\r\n");
        sb_free(&b);
        return;
    }
    http_error(c, 404, "error.not_found");
}

#define PROBE_SLOTS 8
#define PROBE_MAX_KB 4096

static atomic_int g_probe_dropped[PROBE_SLOTS];
static atomic_int g_probe_size[PROBE_SLOTS];

static int probe_kb(http_ctx *c)
{
    char v[16] = "";
    http_query(c, "s", v, sizeof(v));
    int kb = atoi(v);
    return kb > 0 && kb <= PROBE_MAX_KB ? kb : -1;
}

static int probe_slot(int kb, int create)
{
    for (int i = 0; i < PROBE_SLOTS; i++)
        if (atomic_load(&g_probe_size[i]) == kb)
            return i;
    if (!create)
        return -1;
    for (int i = 0; i < PROBE_SLOTS; i++) {
        int zero = 0;
        if (atomic_compare_exchange_strong(&g_probe_size[i], &zero, kb)) {
            atomic_store(&g_probe_dropped[i], 0);
            return i;
        }
    }
    return -1;
}

static void h_probe_page(http_ctx *c)
{
    int kb = probe_kb(c);
    int slot = kb < 0 ? -1 : probe_slot(kb, 1);
    if (slot < 0) {
        http_error(c, 400, "error.bad_request");
        return;
    }
    atomic_store(&g_probe_dropped[slot], 0);
    sbuf b;
    sb_init(&b);
    sb_printf(&b,
              "<!DOCTYPE html><html manifest=\"/probe/manifest?s=%d\"><head><meta charset=\"utf-8\"></head><body><script>"
              "(function(){var a=window.applicationCache,s=%d,done=0;"
              "function say(r){if(done)return;done=1;parent.postMessage('probe '+s+' '+r,'*');}"
              "if(!a){say('none');return;}"
              "function drop(){fetch('/probe/drop?s='+s).then(function(){try{a.update();}catch(e){say('kept');}});}"
              "a.addEventListener('cached',drop);a.addEventListener('noupdate',drop);a.addEventListener('updateready',drop);"
              "a.addEventListener('obsolete',function(){say('ok');});"
              "a.addEventListener('error',function(){say(a.status===a.UNCACHED?'fail':'kept');});"
              "setTimeout(function(){say('timeout');},20000);})();"
              "</script></body></html>",
              kb, kb);
    http_send(c, 200, "text/html; charset=utf-8", b.p ? b.p : "", b.len, "Cache-Control: no-cache\r\n");
    sb_free(&b);
}

static void h_probe_manifest(http_ctx *c)
{
    int kb = probe_kb(c);
    int slot = kb < 0 ? -1 : probe_slot(kb, 1);
    if (slot < 0 || atomic_load(&g_probe_dropped[slot])) {
        http_error(c, 404, "error.not_found");
        return;
    }
    char m[160];
    int n = snprintf(m, sizeof(m), "CACHE MANIFEST\n# probe %d %ld\nCACHE:\n/probe/blob?s=%d\nNETWORK:\n*\n", kb, (long)time(NULL), kb);
    http_send(c, 200, "text/cache-manifest", m, (size_t)n, "Cache-Control: no-cache\r\n");
}

static void h_probe_blob(http_ctx *c)
{
    int kb = probe_kb(c);
    if (kb < 0) {
        http_error(c, 400, "error.bad_request");
        return;
    }
    size_t len = (size_t)kb * 1024;
    char *data = malloc(len);
    if (!data) {
        http_error(c, 500, "error.io");
        return;
    }
    for (size_t i = 0; i < len; i++)
        data[i] = (char)('a' + (i * 7 + i / 61) % 26);
    http_send(c, 200, "application/octet-stream", data, len, NULL);
    free(data);
}

static void h_probe_drop(http_ctx *c)
{
    int kb = probe_kb(c);
    int slot = kb < 0 ? -1 : probe_slot(kb, 0);
    if (slot >= 0)
        atomic_store(&g_probe_dropped[slot], 1);
    http_send(c, 200, "application/json", "{\"ok\":true}", 11, NULL);
}

static const http_route g_launcher_routes[] = {
    {"GET", "/cache.appcache", h_manifest},
    {"GET", "/probe/page", h_probe_page},
    {"GET", "/probe/manifest", h_probe_manifest},
    {"GET", "/probe/blob", h_probe_blob},
    {"GET", "/probe/drop", h_probe_drop},
    {"GET", "/cached", h_cached},
    {"GET", "/failed", h_failed},
};

const http_route *tile_launcher_routes(int *n)
{
    *n = (int)(sizeof(g_launcher_routes) / sizeof(g_launcher_routes[0]));
    return g_launcher_routes;
}

static const char *tile_error(int rc, int install)
{
    if (rc == PLAT_ERR_IO)
        return "error.tile_write";
    if (rc == PLAT_ERR_BUSY)
        return "error.tile_busy";
    if (rc == PLAT_ERR_INIT_TIMEOUT || rc == PLAT_ERR_CALL_TIMEOUT)
        return "error.tile_timeout";
    return install ? "error.tile_failed" : "error.tile_remove_failed";
}

void tile_status_json(sbuf *out)
{
    int installed = 0, current = 0;
    plat_tile_status(&installed, &current);
    int offline = offline_ready();
    sb_printf(out, "{\"supported\":true,\"installed\":%s,\"current\":%s,\"offline\":%s,\"title_id\":\"%s\"}",
              installed ? "true" : "false", current && offline ? "true" : "false", offline ? "true" : "false", PLAT_TILE_ID);
}

static int tile_install_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    (void)arg;
    int rc = plat_tile_install();
    if (rc != 0) {
        log_msg("tile: install failed 0x%08x", (unsigned)rc);
        str_copy(err, cap, tile_error(rc, 1));
        return -1;
    }
    log_msg("tile: %s installed", PLAT_TILE_ID);
    plat_browser_cache_repair();
    char url[96];
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/?v=%s", plat_launcher_port(), PS5T_VERSION);
    int browser = plat_open_browser(url) == 0;
    if (!browser)
        log_msg("tile: could not open the browser to save the launcher");
    sb_printf(res, "{\"installed\":true,\"browser\":%s}", browser ? "true" : "false");
    return 0;
}

static int tile_remove_job(job *j, void *arg, sbuf *res, char *err, size_t cap)
{
    (void)arg;
    int rc = plat_tile_remove();
    if (rc != 0) {
        log_msg("tile: remove failed 0x%08x", (unsigned)rc);
        str_copy(err, cap, tile_error(rc, 0));
        return -1;
    }
    log_msg("tile: %s removed", PLAT_TILE_ID);
    sb_puts(res, "{\"installed\":false}");
    return 0;
}

static int tile_busy(void)
{
    return jobs_active("tile.install") || jobs_active("tile.remove");
}

int tile_install_submit(void)
{
    if (tile_busy())
        return TILE_BUSY;
    return jobs_submit("tile.install", LANE_LOCAL, tile_install_job, NULL, NULL);
}

int tile_remove_submit(void)
{
    if (tile_busy())
        return TILE_BUSY;
    return jobs_submit("tile.remove", LANE_LOCAL, tile_remove_job, NULL, NULL);
}
