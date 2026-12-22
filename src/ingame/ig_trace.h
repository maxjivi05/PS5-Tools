#ifndef PS5T_IG_TRACE_H
#define PS5T_IG_TRACE_H

#include <stddef.h>
#include <stdint.h>

#define IG_TRACE_THREADS 1024
#define IG_TRACE_SIGNALS 64
#define IG_TRACE_GONE (-2)
#define IG_TRACE_FLAG 0x100u

typedef struct {
    uint64_t rip;
    uint64_t rflags;
    uint64_t rax;
    uint64_t rdi;
    uint64_t rsi;
    uint64_t rdx;
    uint64_t r10;
    uint64_t r8;
    uint64_t r9;
    uint64_t full[32];
} ig_regs;

typedef struct {
    int lwp;
    int trap_waits;
} ig_stop_info;

typedef struct {
    void *ctx;
    int (*attach)(void *ctx);
    int (*detach)(void *ctx, int sig);
    int (*wait)(void *ctx, int *sig);
    int (*info)(void *ctx, int lwp, ig_stop_info *out);
    int (*threads)(void *ctx, int *list, int max);
    int (*freeze)(void *ctx, int lwp, int frozen);
    int (*resume)(void *ctx, int lwp, int step);
    int (*clear_step)(void *ctx, int lwp);
    int (*get_regs)(void *ctx, int lwp, ig_regs *r);
    int (*set_regs)(void *ctx, int lwp, const ig_regs *r);
    int (*signal)(void *ctx, int lwp, int sig);
    int (*read)(void *ctx, uint64_t at, void *buf, size_t bytes);
    int64_t (*now_us)(void *ctx);
    void (*nap)(void *ctx, int us);
} ig_trace_ops;

typedef struct {
    int lwp;
    int sig;
} ig_signal;

typedef struct {
    ig_trace_ops o;
    int attached;
    int gone;
    int stop_asked;
    int borrowed;
    int lwp;
    int count;
    int frozen;
    int queued;
    int lost;
    int64_t since;
    int64_t held_us;
    int64_t longest_us;
    ig_regs saved;
    int thread[IG_TRACE_THREADS];
    ig_signal queue[IG_TRACE_SIGNALS];
} ig_trace;

int ig_trace_hold(ig_trace *t);
int ig_trace_release(ig_trace *t);
int ig_trace_fresh(const ig_trace *t);
int ig_trace_run(ig_trace *t, const ig_regs *in, ig_regs *after);
int ig_trace_call(ig_trace *t, uint64_t syscall_at, uint64_t number, const uint64_t args[6], uint64_t *result);

#endif
