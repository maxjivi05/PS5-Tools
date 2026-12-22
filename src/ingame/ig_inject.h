#ifndef PS5T_IG_INJECT_H
#define PS5T_IG_INJECT_H

#include "ig_abi.h"

#define IG_SLOTS_MAX 4
#define IG_WISHES_MAX 32

enum { IG_STAGE_FULL, IG_STAGE_STOP, IG_STAGE_SPACE, IG_STAGE_PASS, IG_STAGE_MEET, IG_STAGE_HOOKS };

enum { IG_HOOK_FLIP, IG_HOOK_REGISTER, IG_HOOK_PAD_READ, IG_HOOK_PAD_STATE, IG_HOOK_FLIP_RATE, IG_HOOK_FLIP_PENDING, IG_HOOK_FLIP_STATUS, IG_HOOKS };

typedef struct {
    uint64_t code;
    uint64_t code_bytes;
    uint64_t imports;
    uint64_t imports_bytes;
    uint64_t data;
    uint64_t data_bytes;
} ig_target;

typedef struct {
    const char *library;
    const char *name;
    uint64_t at;
} ig_wish;

typedef struct {
    void *ctx;
    void *asker;
    int (*allowed)(void *asker);
    int (*survey)(void *ctx, ig_target *out, ig_wish *wishes, int count);
    int (*read)(void *ctx, uint64_t at, void *buf, size_t bytes);
    int (*write)(void *ctx, uint64_t at, const void *buf, size_t bytes);
    int (*hold)(void *ctx);
    int (*ready)(void *ctx);
    void (*release)(void *ctx);
    int (*protection)(void *ctx, uint64_t at, size_t bytes);
    uint64_t (*vacant)(void *ctx, uint64_t from, uint64_t limit, size_t bytes);
    int (*protect)(void *ctx, uint64_t at, size_t bytes, int prot);
    int64_t (*now_us)(void *ctx);
    void (*nap)(void *ctx, int us);
    void (*say)(void *ctx, const char *text);
} ig_ops;

typedef struct {
    const uint8_t *module;
    size_t module_bytes;
    const uint8_t *stub;
    size_t stub_bytes;
    uint64_t tsc_hz;
} ig_images;

typedef struct {
    uint64_t at[IG_SLOTS_MAX];
    uint32_t count;
    uint64_t from;
    uint64_t to;
} ig_hook;

typedef struct {
    int stage;
    int armed;
    int surveyed;
    int wish_count;
    ig_wish wishes[IG_WISHES_MAX];
    ig_target target;
    uint32_t scans;
    int64_t armed_us;
    ig_head head;
    ig_calls calls;
    ig_hook hooks[IG_HOOKS];
    uint64_t stub;
    uint64_t base;
    uint64_t code_bytes;
    uint64_t data_bytes;
    uint64_t gate;
    uint64_t token;
} ig_load;

typedef enum { IG_INJECT_DONE, IG_INJECT_LATER, IG_INJECT_REFUSED, IG_INJECT_TRIED, IG_INJECT_ARMED } ig_inject_state;

typedef struct {
    ig_why why;
    char detail[40];
    int held;
    uint64_t base;
    uint64_t shared;
} ig_inject_result;

ig_inject_state ig_inject(ig_load *load, const ig_ops *ops, const ig_images *images, const ig_inbox *inbox, ig_inject_result *out);
int ig_inject_wish(ig_load *load, const char *library, const char *name);
int ig_inject_undo(ig_load *load, const ig_ops *ops);

#endif
