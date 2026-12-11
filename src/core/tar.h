#ifndef PS5T_TAR_H
#define PS5T_TAR_H

#include <stdint.h>
#include <stdio.h>

typedef struct {
    FILE *f;
    uint64_t bytes;
    int err;
} tar_writer;

typedef int (*tar_filter_fn)(const char *rel_path, void *ctx);

int tar_open_write(tar_writer *w, const char *path);
int tar_add_tree(tar_writer *w, const char *base, const char *rel);
int tar_add_bytes(tar_writer *w, const char *name, const void *data, size_t len, int64_t mtime);
int tar_close(tar_writer *w);

int tar_extract(const char *archive, const char *dest_base, tar_filter_fn allow, void *ctx, uint64_t *out_files);
int tar_extract_as(const char *archive, const char *dest_base, tar_filter_fn allow, void *ctx, uint64_t *out_files,
                   int64_t uid, int64_t gid);
int tar_read_member(const char *archive, const char *name, char **out, size_t *len, size_t max);
int tar_list(const char *archive, int (*cb)(const char *name, uint64_t size, int is_dir, void *ctx), void *ctx);

#endif
