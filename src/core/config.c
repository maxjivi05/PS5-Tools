#include "config.h"
#include "changes.h"
#include "log.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#ifndef PS5T_GITHUB_CLIENT_ID
#define PS5T_GITHUB_CLIENT_ID ""
#endif
#ifndef PS5T_GDRIVE_CLIENT_ID
#define PS5T_GDRIVE_CLIENT_ID ""
#endif
#ifndef PS5T_GDRIVE_CLIENT_SECRET
#define PS5T_GDRIVE_CLIENT_SECRET ""
#endif

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_save_lock = PTHREAD_MUTEX_INITIALIZER;
static ps5t_config g_cfg;
static const char *const g_note_names[NOTE_KINDS] = {"transfers", "backups", "payloads", "remote_play", "system"};

void config_path(char *out, size_t cap, const char *name)
{
    snprintf(out, cap, "%s/%s", ps5t_data_dir(), name);
}

void config_defaults(ps5t_config *c)
{
    memset(c, 0, sizeof(*c));
    str_copy(c->language, sizeof(c->language), "auto");
    c->http_port = 8090;
    c->backup_enabled = 0;
    c->backup_interval_min = 60;
    c->keep_versions = 5;
    c->backup_while_playing = 1;
    c->include_ps4 = 1;
    str_copy(c->provider, sizeof(c->provider), "gdrive");
    str_copy(c->gdrive_client_id, sizeof(c->gdrive_client_id), PS5T_GDRIVE_CLIENT_ID);
    str_copy(c->github_client_id, sizeof(c->github_client_id), PS5T_GITHUB_CLIENT_ID);
    str_copy(c->gdrive_client_secret, sizeof(c->gdrive_client_secret), PS5T_GDRIVE_CLIENT_SECRET);
    str_copy(c->elfldr_host, sizeof(c->elfldr_host), "127.0.0.1");
    c->elfldr_port = 9021;
    c->ftp_port = 2121;
    c->ssh_port = 2222;
    c->update_interval_h = 12;
    c->auto_update = 1;
    str_copy(c->remote_hostname, sizeof(c->remote_hostname), "ps5-tools");
    str_copy(c->remote_control_url, sizeof(c->remote_control_url), "https://controlplane.tailscale.com");
    c->autoload_sync = 1;
    c->keep_awake = 1;
    for (int i = 0; i < NOTE_KINDS; i++)
        c->notify[i] = 1;
    c->autoload_count = 2;
    str_copy(c->autoload[0].id, sizeof(c->autoload[0].id), "kstuff");
    c->autoload[0].delay_ms = 3000;
    str_copy(c->autoload[1].id, sizeof(c->autoload[1].id), "ps5-tools");
    c->autoload[1].delay_ms = 0;
}

static int is_id(const char *s)
{
    if (!s[0] || strlen(s) >= 32)
        return 0;
    for (const char *p = s; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_'))
            return 0;
    return 1;
}

static int apply(ps5t_config *c, const jval *o, char *err, size_t cap)
{
    const char *s;
    jval *v;
    if ((s = json_str(o, "language", NULL)))
        str_copy(c->language, sizeof(c->language), s);
    if ((v = json_get(o, "http_port")) && v->t == J_NUM)
        c->http_port = (int)json_clamp(v->n, 1024, 65535);
    if ((v = json_get(o, "backup_enabled")) && v->t == J_BOOL)
        c->backup_enabled = v->b;
    if ((v = json_get(o, "backup_interval_min")) && v->t == J_NUM)
        c->backup_interval_min = (int)json_clamp(v->n, 5, 1440);
    if ((v = json_get(o, "backup_while_playing")) && v->t == J_BOOL)
        c->backup_while_playing = v->b;
    if ((v = json_get(o, "keep_versions")) && v->t == J_NUM)
        c->keep_versions = (int)json_clamp(v->n, 1, 50);
    if ((v = json_get(o, "include_ps4")) && v->t == J_BOOL)
        c->include_ps4 = v->b;
    if ((v = json_get(o, "backup_homebrew")) && v->t == J_BOOL)
        c->backup_homebrew = v->b;
    if ((v = json_get(o, "ftp_enabled")) && v->t == J_BOOL)
        c->ftp_enabled = v->b;
    if ((v = json_get(o, "ftp_port")) && v->t == J_NUM)
        c->ftp_port = (int)json_clamp(v->n, 1024, 65535);
    if ((v = json_get(o, "ssh_enabled")) && v->t == J_BOOL)
        c->ssh_enabled = v->b;
    if ((v = json_get(o, "ssh_port")) && v->t == J_NUM)
        c->ssh_port = (int)json_clamp(v->n, 1024, 65535);
    if ((v = json_get(o, "web_auth")) && v->t == J_BOOL)
        c->web_auth = v->b;
    if ((v = json_get(o, "auto_update")) && v->t == J_BOOL)
        c->auto_update = v->b;
    if ((v = json_get(o, "autoload_sync")) && v->t == J_BOOL)
        c->autoload_sync = v->b;
    if ((v = json_get(o, "keep_awake")) && v->t == J_NUM)
        c->keep_awake = (int)json_clamp(v->n, 0, 2);
    if ((v = json_get(o, "debug_log")) && v->t == J_BOOL)
        c->debug_log = v->b;
    const jval *notes = json_get(o, "notify");
    for (int i = 0; notes && notes->t == J_OBJ && i < NOTE_KINDS; i++)
        c->notify[i] = json_bool(notes, g_note_names[i], c->notify[i]);
    if ((v = json_get(o, "update_interval_h")) && v->t == J_NUM)
        c->update_interval_h = (int)json_clamp(v->n, 1, 168);
    if ((v = json_get(o, "remote_enabled")) && v->t == J_BOOL)
        c->remote_enabled = v->b;
    if ((s = json_str(o, "remote_hostname", NULL))) {
        size_t n = strlen(s);
        int ok = n > 0 && n < sizeof(c->remote_hostname) && s[0] != '-' && s[n - 1] != '-';
        for (const char *p = s; ok && *p; p++)
            ok = (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-';
        if (!ok) {
            str_copy(err, cap, "error.invalid_hostname");
            return -1;
        }
        str_copy(c->remote_hostname, sizeof(c->remote_hostname), s);
    }
    if ((s = json_str(o, "remote_control_url", NULL))) {
        if (strncmp(s, "https://", 8) != 0 || strlen(s) >= sizeof(c->remote_control_url) || strpbrk(s, " \"<>")) {
            str_copy(err, cap, "error.invalid_url");
            return -1;
        }
        str_copy(c->remote_control_url, sizeof(c->remote_control_url), s);
    }
    if ((s = json_str(o, "provider", NULL)))
        str_copy(c->provider, sizeof(c->provider), s);
    if ((s = json_str(o, "github_client_id", NULL)))
        str_copy(c->github_client_id, sizeof(c->github_client_id), s[0] ? s : PS5T_GITHUB_CLIENT_ID);
    if ((s = json_str(o, "gdrive_client_id", NULL)))
        str_copy(c->gdrive_client_id, sizeof(c->gdrive_client_id), s[0] ? s : PS5T_GDRIVE_CLIENT_ID);
    if ((s = json_str(o, "gdrive_client_secret", NULL)) && s[0])
        str_copy(c->gdrive_client_secret, sizeof(c->gdrive_client_secret), s);
    if ((s = json_str(o, "elfldr_host", NULL)) && s[0])
        str_copy(c->elfldr_host, sizeof(c->elfldr_host), s);
    if ((v = json_get(o, "elfldr_port")) && v->t == J_NUM)
        c->elfldr_port = (int)json_clamp(v->n, 1, 65535);
    if ((v = json_get(o, "autoload")) && v->t == J_ARR) {
        int n = 0;
        for (jval *it = v->child; it && n < AUTOLOAD_MAX; it = it->next) {
            const char *id = json_str(it, "id", "");
            if (!is_id(id)) {
                str_copy(err, cap, "error.invalid_payload_id");
                return -1;
            }
            str_copy(c->autoload[n].id, sizeof(c->autoload[n].id), id);
            c->autoload[n].delay_ms = (int)json_int(it, "delay_ms", 0, 0, 60000);
            n++;
        }
        c->autoload_count = n;
    }
    return 0;
}

void config_to_json(const ps5t_config *c, sbuf *b)
{
    sb_puts(b, "{\"language\":");
    sb_json_str(b, c->language);
    sb_printf(b, ",\"http_port\":%d,\"backup_enabled\":%s,\"backup_interval_min\":%d,\"keep_versions\":%d,\"include_ps4\":%s",
              c->http_port, c->backup_enabled ? "true" : "false", c->backup_interval_min, c->keep_versions,
              c->include_ps4 ? "true" : "false");
    sb_printf(b, ",\"backup_while_playing\":%s,\"backup_homebrew\":%s", c->backup_while_playing ? "true" : "false",
              c->backup_homebrew ? "true" : "false");
    sb_puts(b, ",\"provider\":");
    sb_json_str(b, c->provider);
    sb_puts(b, ",\"github_client_id\":");
    sb_json_str(b, c->github_client_id);
    sb_puts(b, ",\"gdrive_client_id\":");
    sb_json_str(b, c->gdrive_client_id);
    sb_printf(b, ",\"gdrive_client_secret_set\":%s,\"gdrive_builtin\":%s,\"github_builtin\":%s", c->gdrive_client_secret[0] ? "true" : "false",
              PS5T_GDRIVE_CLIENT_ID[0] && PS5T_GDRIVE_CLIENT_SECRET[0] ? "true" : "false", PS5T_GITHUB_CLIENT_ID[0] ? "true" : "false");
    sb_printf(b, ",\"remote_enabled\":%s,\"remote_hostname\":", c->remote_enabled ? "true" : "false");
    sb_json_str(b, c->remote_hostname);
    sb_puts(b, ",\"remote_control_url\":");
    sb_json_str(b, c->remote_control_url);
    sb_puts(b, ",\"elfldr_host\":");
    sb_json_str(b, c->elfldr_host);
    sb_printf(b, ",\"elfldr_port\":%d,\"ftp_enabled\":%s,\"ftp_port\":%d,\"ssh_enabled\":%s,\"ssh_port\":%d,\"web_auth\":%s,\"auto_update\":%s,\"autoload_sync\":%s,\"update_interval_h\":%d,\"keep_awake\":%d,\"debug_log\":%s,\"notify\":{",
              c->elfldr_port, c->ftp_enabled ? "true" : "false", c->ftp_port, c->ssh_enabled ? "true" : "false", c->ssh_port,
              c->web_auth ? "true" : "false", c->auto_update ? "true" : "false", c->autoload_sync ? "true" : "false",
              c->update_interval_h, c->keep_awake, c->debug_log ? "true" : "false");
    for (int i = 0; i < NOTE_KINDS; i++)
        sb_printf(b, "%s\"%s\":%s", i ? "," : "", g_note_names[i], c->notify[i] ? "true" : "false");
    sb_puts(b, "},\"autoload\":[");
    for (int i = 0; i < c->autoload_count; i++) {
        if (i)
            sb_putc(b, ',');
        sb_puts(b, "{\"id\":");
        sb_json_str(b, c->autoload[i].id);
        sb_printf(b, ",\"delay_ms\":%d}", c->autoload[i].delay_ms);
    }
    sb_puts(b, "]}");
}

static void to_file_json(const ps5t_config *c, sbuf *b)
{
    config_to_json(c, b);
    b->len--;
    sb_puts(b, c->keep_awake_chosen ? ",\"keep_awake_chosen\":true" : "");
    sb_puts(b, ",\"gdrive_client_secret\":");
    sb_json_str(b, c->gdrive_client_secret);
    sb_putc(b, '}');
}

int config_load(void)
{
    ps5t_config c;
    config_defaults(&c);
    char path[PS5T_PATH_MAX];
    config_path(path, sizeof(path), "config.json");
    char *text = NULL;
    size_t len = 0;
    if (fs_read_all(path, &text, &len, 1 << 20) == 0) {
        jval *o = json_parse(text, len);
        char err[64];
        if (!o || apply(&c, o, err, sizeof(err)) != 0)
            log_msg("config: invalid file, using defaults");
        c.keep_awake_chosen = o && json_bool(o, "keep_awake_chosen", 0);
        if (!c.keep_awake_chosen && c.keep_awake == 2)
            c.keep_awake = 1;
        json_free(o);
        free(text);
    }
    pthread_mutex_lock(&g_lock);
    g_cfg = c;
    pthread_mutex_unlock(&g_lock);
    return 0;
}

int config_save(void)
{
    ps5t_config c;
    config_get(&c);
    sbuf b;
    sb_init(&b);
    to_file_json(&c, &b);
    char path[PS5T_PATH_MAX];
    config_path(path, sizeof(path), "config.json");
    int rc = b.oom ? -1 : fs_write_atomic(path, b.p, b.len, 0600);
    sb_free(&b);
    changes_bump(CH_CONFIG);
    return rc;
}

void config_get(ps5t_config *out)
{
    pthread_mutex_lock(&g_lock);
    *out = g_cfg;
    pthread_mutex_unlock(&g_lock);
}

int config_apply_json(const jval *obj, char *err, size_t cap)
{
    pthread_mutex_lock(&g_save_lock);
    pthread_mutex_lock(&g_lock);
    ps5t_config c = g_cfg;
    int rc = apply(&c, obj, err, cap);
    if (rc == 0 && json_get(obj, "keep_awake"))
        c.keep_awake_chosen = 1;
    if (rc == 0)
        g_cfg = c;
    pthread_mutex_unlock(&g_lock);
    if (rc == 0 && config_save() != 0) {
        str_copy(err, cap, "error.save_failed");
        rc = -1;
    }
    pthread_mutex_unlock(&g_save_lock);
    return rc;
}
