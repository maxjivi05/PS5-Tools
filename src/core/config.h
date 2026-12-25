#ifndef PS5T_CONFIG_H
#define PS5T_CONFIG_H

#include "util.h"
#include "json.h"

#define AUTOLOAD_MAX 8

typedef enum { NOTE_TRANSFERS, NOTE_BACKUPS, NOTE_PAYLOADS, NOTE_REMOTE_PLAY, NOTE_SYSTEM, NOTE_KINDS } note_kind;

typedef struct {
    char id[32];
    int delay_ms;
} autoload_item;

typedef struct {
    char language[16];
    int http_port;
    int backup_enabled;
    int backup_interval_min;
    int backup_while_playing;
    int keep_versions;
    int include_ps4;
    int backup_homebrew;
    char provider[16];
    char gdrive_client_id[160];
    char gdrive_client_secret[80];
    char github_client_id[64];
    char elfldr_host[64];
    int elfldr_port;
    int ftp_enabled;
    int ftp_port;
    int ssh_enabled;
    int ssh_port;
    int web_auth;
    int auto_update;
    int autoload_sync;
    int keep_awake;
    int keep_awake_chosen;
    int update_interval_h;
    int remote_enabled;
    char remote_hostname[64];
    char remote_control_url[256];
    int notify[NOTE_KINDS];
    int debug_log;
    int autoload_count;
    autoload_item autoload[AUTOLOAD_MAX];
} ps5t_config;

void config_defaults(ps5t_config *c);
int config_load(void);
int config_save(void);
void config_get(ps5t_config *out);
int config_apply_json(const jval *obj, char *err_key, size_t err_cap);
void config_to_json(const ps5t_config *c, sbuf *out);
void config_path(char *out, size_t cap, const char *name);

#endif
