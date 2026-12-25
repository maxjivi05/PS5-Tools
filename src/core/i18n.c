#include "i18n.h"
#include "config.h"
#include "json.h"
#include "log.h"
#include "../net/httpd.h"
#include "../platform/platform.h"

#include <pthread.h>
#include <string.h>

extern const http_asset g_assets[];
extern const int g_assets_count;

#define I18N_CACHE 8

typedef struct {
    char lang[16];
    jval *root;
} cache_entry;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static cache_entry g_cache[I18N_CACHE];
static int g_ncache;
static unsigned g_evict;

static jval *load_lang(const char *lang)
{
    for (int i = 0; i < g_ncache; i++)
        if (strcmp(g_cache[i].lang, lang) == 0)
            return g_cache[i].root;
    char path[64];
    snprintf(path, sizeof(path), "/i18n/%s.json", lang);
    for (int i = 0; i < g_assets_count; i++) {
        if (strcmp(g_assets[i].path, path) != 0)
            continue;
        jval *root = json_parse((const char *)g_assets[i].data, g_assets[i].len);
        if (root) {
            int slot = g_ncache < I18N_CACHE ? g_ncache++ : (int)(g_evict++ % I18N_CACHE);
            json_free(g_cache[slot].root);
            str_copy(g_cache[slot].lang, sizeof(g_cache[0].lang), lang);
            g_cache[slot].root = root;
        }
        return root;
    }
    return NULL;
}

void i18n_text(const char *key, char *out, size_t cap)
{
    ps5t_config c;
    config_get(&c);
    const char *lang = strcmp(c.language, "auto") == 0 ? "en" : c.language;
    pthread_mutex_lock(&g_lock);
    const char *v = json_str(load_lang(lang), key, NULL);
    if (!v)
        v = json_str(load_lang("en"), key, NULL);
    str_copy(out, cap, v ? v : key);
    pthread_mutex_unlock(&g_lock);
}

void i18n_format(const char *key, const i18n_arg *args, int nargs, char *out, size_t cap)
{
    char tmpl[512];
    i18n_text(key, tmpl, sizeof(tmpl));
    size_t o = 0;
    for (const char *p = tmpl; *p && o + 1 < cap;) {
        int matched = 0;
        if (*p == '{') {
            for (int i = 0; i < nargs; i++) {
                size_t nl = strlen(args[i].name);
                if (strncmp(p + 1, args[i].name, nl) == 0 && p[1 + nl] == '}') {
                    for (const char *v = args[i].value; *v && o + 1 < cap; v++)
                        out[o++] = *v;
                    p += nl + 2;
                    matched = 1;
                    break;
                }
            }
        }
        if (!matched)
            out[o++] = *p++;
    }
    out[o] = 0;
}

void note_send(note_kind kind, const char *msg)
{
    ps5t_config c;
    config_get(&c);
    if (c.notify[kind])
        plat_notify(msg);
    else
        log_msg("notification off: %s", msg);
}

void i18n_notify(note_kind kind, const char *key, const i18n_arg *args, int nargs)
{
    char msg[512];
    i18n_format(key, args, nargs, msg, sizeof(msg));
    note_send(kind, msg);
}
