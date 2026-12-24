#ifndef PS5T_TAR_H
#define PS5T_TAR_H

#include <stdint.h>
#include <stdio.h>

typedef struct {
    uint64_t off;
    uint64_t len;
    size_t mem;
    char *path;
    int64_t mtime;
} tar_seg;

typedef struct {
    tar_seg *segs;
    size_t nsegs;
    size_t cap;
    char *mem;
    size_t mem_len;
    size_t mem_cap;
    uint64_t size;
    size_t open_seg;
    int fd;
} tar_plan;

typedef struct {
    FILE *f;
    tar_plan *plan;
    uint64_t bytes;
    int err;
    int full;
} tar_writer;

typedef int (*tar_filter_fn)(const char *rel_path, void *ctx);

int tar_open_write(tar_writer *w, const char *path);
int tar_add_tree(tar_writer *w, const char *base, const char *rel);
int tar_add_bytes(tar_writer *w, const char *name, const void *data, size_t len, int64_t mtime);
int tar_close(tar_writer *w);

void tar_open_plan(tar_writer *w, tar_plan *p);
int64_t tar_plan_read(tar_plan *p, uint64_t off, void *buf, size_t n);
void tar_plan_free(tar_plan *p);

int tar_extract(const char *archive, const char *dest_base, tar_filter_fn allow, void *ctx, uint64_t *out_files);
int tar_extract_as(const char *archive, const char *dest_base, tar_filter_fn allow, void *ctx, uint64_t *out_files,
                   int64_t uid, int64_t gid);
int tar_read_member(const char *archive, const char *name, char **out, size_t *len, size_t max);
int tar_list(const char *archive, int (*cb)(const char *name, uint64_t size, int is_dir, void *ctx), void *ctx);

#endif
