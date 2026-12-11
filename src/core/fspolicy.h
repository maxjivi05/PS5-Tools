#ifndef PS5T_FSPOLICY_H
#define PS5T_FSPOLICY_H

#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/types.h>

int fsp_system(const char *norm);
int fsp_locked(const char *norm);
int fsp_may_write(const char *norm);
int fsp_may_remove(const char *norm);
int fsp_may_modify(const char *norm, int is_dir, unsigned mode);
int fsp_app_data(const char *norm);
int fsp_drive_mounted(const char *norm);
int fsp_save_busy(const char *norm);
int fsp_canonical(const char *norm, char *out, size_t cap);
int fsp_within(const char *child, const char *parent);
void fsp_set_busy_hook(int (*hook)(const char *title));
uint64_t fsp_space_margin(const char *norm);
int fsp_descend(const struct stat *st, dev_t root_dev);

#endif
