#ifndef PS5T_GAMES_H
#define PS5T_GAMES_H

#include "../core/util.h"

int games_scan_submit(void);
int games_uninstall_submit(const char *title);
int games_titles(char (*ids)[16], int max);
int games_installed(const char *title);
int games_locate(const char *title, char *app, size_t acap, char *name, size_t ncap, int *ps4, int *mounted);
const char *games_remove(const char *title);
int games_version(const char *title, char *out, size_t cap);
int games_sfo_title(const char *sfo_path, char *out, size_t cap);
int games_sfo_string(const char *sfo_path, const char *key, char *out, size_t cap);
int games_sfo_find(const void *data, size_t len, const char *key, size_t *off, size_t *vlen);

#endif
