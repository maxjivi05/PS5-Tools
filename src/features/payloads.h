#ifndef PS5T_PAYLOADS_H
#define PS5T_PAYLOADS_H

#include "../core/jobs.h"
#include "../core/json.h"
#include "../core/util.h"

typedef struct {
    char id[32];
    char name[64];
    int port;
    char path[64];
} pl_web;

int payloads_init(void);
int payloads_web(pl_web *out, int max);
int payloads_ports(int *out, int max);
void payloads_stop(void);
void payloads_json(sbuf *out);
int payloads_set_sources(const jval *arr, char *err, size_t cap);
int payloads_patch_source(const jval *o, char *err, size_t cap);
int payloads_check_submit(void);
int payloads_update_submit(const char *id, const char *version);
int payloads_versions_submit(const char *id);
int payloads_auto_submit(void);
int payloads_send_path_submit(const char *real_path);
int payloads_send_path_submit_ex(const char *real_path, int force);
int payloads_reset_sources(void);
int payloads_rollback_submit(const char *id);
int payloads_apply_submit(const char *id);
int payloads_boot_autoload_submit(void);
int payloads_load_submit(const char *id);
int payloads_load_submit_ex(const char *id, int force);
int payloads_installed(const char *id, char *version, size_t cap);
int payloads_ensure(job *j, const char *id, const char *version, char *err, size_t cap);
int payloads_start(job *j, const char *id, int force, char *err, size_t cap);
int payloads_elfldr_up(void);
int payloads_file(const char *id, char *out, size_t cap);
int payloads_restart_self(char *err, size_t cap);
void payloads_set_restart_hook(int (*fn)(void));
int autoload_preview(sbuf *out);
int autoload_setup_submit(void);
int autoload_toggle_submit(const char *id, int on);
int autoload_self_submit(void);
void autoload_status_json(sbuf *out);
void payloads_processes_json(sbuf *out);
int payloads_stop_submit(const char *id);
int payloads_config_json(const char *id, sbuf *out, char *err, size_t cap);
int payloads_config_submit(const char *id, const jval *values, char *err, size_t cap);

#endif
