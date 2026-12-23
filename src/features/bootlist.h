#ifndef PS5T_BOOTLIST_H
#define PS5T_BOOTLIST_H

#include "../core/util.h"

#define BOOTLIST_MAX 24

typedef struct {
    char dir[PS5T_PATH_MAX];
    char line[PS5T_PATH_MAX];
    char sha[65];
    int kernel;
} bootlist_entry;

int bootlist_entries(bootlist_entry *out, int max);
int bootlist_has_sha(const char *sha);
void bootlist_file(const bootlist_entry *e, char *out, size_t cap);
void bootlist_path(const char *dir, char *out, size_t cap);
int bootlist_read(const char *dir, char **text, size_t *len);
int bootlist_write(const char *dir, const char *text, size_t len, int ours);
int bootlist_drop(const char *dir, const char *line, char *err, size_t cap);

#endif
