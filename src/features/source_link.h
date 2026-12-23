#ifndef PS5T_SOURCE_LINK_H
#define PS5T_SOURCE_LINK_H

#include <stddef.h>

typedef struct {
    char repo[128];
    char tag[64];
    char file[96];
    char url[512];
    char name[64];
} source_link;

int source_link_parse(const char *text, source_link *out);
int source_file_rank(const char *name);
int source_file_pick(const char *const *names, int n, const char *repo);
void source_file_pattern(const char *name, const char *tag, char *out, size_t cap);
void source_link_id(const char *name, int nth, char *out, size_t cap);

#endif
