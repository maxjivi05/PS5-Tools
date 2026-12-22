#ifndef PS5T_IG_INJECT_H
#define PS5T_IG_INJECT_H

#include "ig_abi.h"

#define IG_SELFTEST_BYTES 5
#define IG_SLOTS_MAX 4
#define IG_STAGE_ATTACH 1
#define IG_STAGE_STEP 2
#define IG_STAGE_HOOKS 3
#define IG_STAGE_BUFFERS 4
#define IG_STAGE_JUMP 5
#define IG_STAGE_COPY 6
#define IG_STAGE_GENERATE 7

typedef struct {
    uint64_t data;
    uint64_t data_bytes;
} ig_target;

typedef struct {
    void *ctx;
    void *asker;
    int (*allowed)(void *asker);
    int (*target)(void *ctx, ig_target *out);
    uint64_t (*symbol)(void *ctx, const char *library, const char *name);
    int (*read)(void *ctx, uint64_t at, void *buf, size_t bytes);
    int (*hold)(void *ctx);
    int (*ready)(void *ctx);
    int (*answers)(void *ctx);
    void (*release)(void *ctx);
    int (*held_read)(void *ctx, uint64_t at, void *buf, size_t bytes);
    int (*held_write)(void *ctx, uint64_t at, const void *buf, size_t bytes);
    int (*map)(void *ctx, size_t bytes, uint64_t *at);
    int (*unmap)(void *ctx, uint64_t at, size_t bytes);
    int (*protection)(void *ctx, uint64_t at, size_t bytes);
    int (*protect)(void *ctx, uint64_t at, size_t bytes, int prot);
    int (*step)(void *ctx, uint64_t at, uint64_t *next, uint32_t *value);
} ig_ops;

typedef enum { IG_INJECT_DONE, IG_INJECT_LATER, IG_INJECT_REFUSED, IG_INJECT_TRIED } ig_inject_state;

typedef struct {
    ig_why why;
    char detail[40];
    int held;
    uint64_t base;
    uint64_t shared;
} ig_inject_result;

ig_inject_state ig_inject(const ig_ops *ops, const uint8_t *image, size_t image_bytes, uint64_t tsc_hz, const ig_inbox *inbox, ig_inject_result *out);

#endif
