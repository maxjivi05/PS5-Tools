#ifndef PS5T_BACKUP_H
#define PS5T_BACKUP_H

#include "../core/json.h"
#include "../core/util.h"

int backup_start_scheduler(void);
void backup_stop_scheduler(void);
void backup_clean_temp(void);
int dests_save(const jval *arr, char *err, size_t cap);
int backup_submit(const char *user_hex, const char *title, int force);
int restore_submit(const char *user_hex, const char *title, const char *file_id);
int restore_submit_ex(const char *user_hex, const char *title, const char *file_id, int other_user, const char *dest);
int cloud_list_submit(const char *user_hex, const char *title, const char *dest);
int cloud_delete_submit(const char *file_id, const char *dest);
int dest_test_submit(const jval *o, char *err, size_t cap);
int link_submit(void);
int link_code_submit(const char *code);
int unlink_submit(void);
int saves_scan_submit(void);
void cloud_status_json(sbuf *out);
void backup_recent_json(sbuf *out, int limit);

#endif
