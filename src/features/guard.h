#ifndef PS5T_GUARD_H
#define PS5T_GUARD_H

#include "../core/util.h"

#define VSHLOG "/system_data/priv/vshlog/vshlog.0.txt"

void guard_start(int loads_boot_list);
void guard_stop(int console_stays_up);
void guard_loading(const char *path, const char *via);
void guard_load_failed(const char *path);
int guard_proven(const char *sha);
int guard_crashed(const char *sha);
int guard_boot_check(const char *path, char *err, size_t cap);
void guard_pldmgr_note(const char *file, const char *path);
void guard_json(sbuf *b);
int guard_action_submit(const char *action);

#endif
