#ifndef PS5T_ARC_H
#define PS5T_ARC_H

#include <stddef.h>
#include <stdint.h>

#include "util.h"

typedef int (*arc_filter_fn)(const char *rel_path, void *ctx);
typedef int (*arc_entry_fn)(const char *name, uint64_t size, int is_dir, void *ctx);

typedef struct {
    volatile int *cancel;
    void (*progress)(void *ctx, uint64_t done, uint64_t total);
    void *progress_ctx;
    int flatten;
    uint64_t max_bytes;
    uint64_t max_entries;
} arc_opts;

int arc_detect(const char *path, char *fmt, size_t cap);
int arc_is_archive(const char *path);
int arc_list(const char *path, arc_entry_fn cb, void *ctx);
int arc_list_json(const char *path, sbuf *out, int limit);
int arc_extract(const char *path, const char *dest, arc_filter_fn allow, void *ctx, const arc_opts *o,
                uint64_t *files, char *err, size_t cap);
int arc_extract_member(const char *path, const char *pattern, const char *dest_file, char *matched, size_t mcap,
                       uint64_t max_bytes);
int arc_create(const char *out, const char *fmt, const char *base, const char *const *rels, int n,
               const arc_opts *o, char *err, size_t cap);
int arc_safe_rel(const char *name, char *out, size_t cap);

#endif
