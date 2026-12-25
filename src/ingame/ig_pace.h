#ifndef PS5T_IG_PACE_H
#define PS5T_IG_PACE_H

#include <stdint.h>

#define IG_ADDED_MAX 3u
#define IG_HOLD_FLIPS_MAX 3u
#define IG_WINDOW 32u
#define IG_JOBS 8u

typedef struct {
    uint32_t hz;
    uint32_t vrr;
} ig_display;

typedef struct {
    uint32_t added;
    uint32_t hold;
    uint32_t gap_us;
} ig_plan;

typedef struct {
    uint64_t count;
    uint64_t flips;
    uint64_t at;
    uint32_t wrong;
    ig_display seen;
} ig_vblanks;

typedef struct {
    uint32_t interval[IG_WINDOW];
    uint32_t head;
    uint32_t filled;
    uint32_t differs;
    uint32_t active;
    uint32_t best_us;
    uint32_t base_us;
    uint32_t own_us;
    uint32_t probing;
    uint32_t probe_us;
    uint32_t alone_us;
    uint32_t block_us;
    uint32_t block;
    uint32_t slow_blocks;
    uint32_t ran;
    uint32_t doubt;
    uint32_t strikes;
    uint32_t slow;
    uint64_t trust_until;
    uint64_t slow_until;
    uint64_t probe_at;
    uint64_t probe_wait;
    ig_plan plan;
    ig_plan kept;
} ig_governor;

typedef struct {
    uint32_t epoch;
    uint32_t mark;
    uint32_t sent;
    uint32_t count;
    uint32_t index[IG_ADDED_MAX];
    uint32_t gap_us;
    uint64_t handle;
    uint64_t mode;
    uint64_t arg;
} ig_job;

typedef struct {
    ig_job jobs[IG_JOBS];
    uint32_t given;
    uint32_t taken;
    uint32_t epoch;
    uint32_t failed;
    uint32_t made;
    uint32_t tries;
    uint32_t refused;
    uint32_t behind;
    uint32_t before;
    uint32_t dropped;
    uint32_t exact;
    uint64_t marked_at;
    uint64_t wait_from;
    uint64_t last_made;
} ig_pacer;

typedef struct {
    void *ctx;
    uint32_t (*marker)(void *ctx);
    int32_t (*flip)(void *ctx, const ig_job *job, uint32_t index);
    uint32_t (*pending)(void *ctx, const ig_job *job);
} ig_pacer_ops;

void ig_vblanks_reset(ig_vblanks *v);
void ig_vblanks_add(ig_vblanks *v, uint64_t now_us, uint64_t count, uint64_t flips, uint32_t refresh_code);
ig_plan ig_plan_for(ig_display display, uint32_t base_us, uint32_t target_fps, uint32_t capacity);
void ig_governor_reset(ig_governor *g);
ig_plan ig_governor_step(ig_governor *g, uint64_t now_us, uint32_t interval_us, ig_display display, uint32_t target_fps, uint32_t capacity);
int ig_governor_steady(const ig_governor *g);
void ig_governor_forgive(ig_governor *g);
int ig_pacer_give(ig_pacer *p, const ig_job *job);
void ig_pacer_forget(ig_pacer *p);
uint64_t ig_pacer_step(ig_pacer *p, uint64_t now_us, const ig_pacer_ops *ops);

#endif
