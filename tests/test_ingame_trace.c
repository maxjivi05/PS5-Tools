#include "../src/ingame/ig_trace.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
static int checks;

#define CHECK(cond)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(cond)) {                                                 \
            fails++;                                                   \
            fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        }                                                              \
    } while (0)

#define THREADS 5
#define FIRST_LWP 100
#define SYSCALL_AT 0x5000u
#define CODE_AT 0x9000u
#define PENDING 32

typedef struct {
    int lwp;
    uint64_t rip;
    uint64_t rflags;
    uint64_t rax;
    uint64_t own;
    int frozen;
    int step;
    int trap;
    int calls;
} thread;

static struct {
    thread t[THREADS];
    int traced;
    int stopped;
    int dead;
    int reaped;
    int dies_at_detach;
    int dying;
    int reported;
    int stop_lwp;
    int stop_pending;
    int job_stopped;
    int pending[PENDING];
    int pending_lwp[PENDING];
    int npending;
    int stray;
    int strays_left;
    int stuck;
    int dies_at;
    int events;
    int detach_fails;
    int detaches;
    int late_trap;
    int no_stop;
    int regs_fail;
    int attach_error;
    int many;
    int delivered[NSIG];
    int delivered_lwp[NSIG];
    int trap_to_game;
    int resumes;
    int64_t clock;
} k;

static int64_t now_us(void *ctx)
{
    (void)ctx;
    return k.clock;
}

static void nap(void *ctx, int us)
{
    (void)ctx;
    k.clock += us;
}

static thread *find(int lwp)
{
    for (int i = 0; i < THREADS; i++)
        if (k.t[i].lwp == lwp)
            return &k.t[i];
    return NULL;
}

static int died(void)
{
    if (k.dies_at && ++k.events >= k.dies_at) {
        k.dead = 1;
        k.stopped = 0;
    }
    return k.dead;
}

static void report(int sig, int lwp)
{
    k.stopped = 1;
    k.reported = sig;
    k.stop_lwp = lwp;
}

static void deliver(int sig, int lwp)
{
    k.delivered[sig]++;
    k.delivered_lwp[sig] = lwp;
    if (sig == SIGTRAP)
        k.trap_to_game++;
}

static void leave_kernel(thread *t)
{
    if (t->rip == SYSCALL_AT) {
        t->calls++;
        t->rax = t->rax == 20 ? 4242 : t->rax;
        t->rip += 2;
    } else if (t->rip == CODE_AT) {
        t->rax = 0x1234;
        t->rip += 5;
    } else {
        t->own++;
    }
}

static void run(void)
{
    k.stopped = 0;
    for (int i = 0; i < THREADS && k.stuck; i++)
        if (k.t[i].step)
            return;
    if (k.stop_pending) {
        k.stop_pending = 0;
        report(SIGSTOP, k.t[0].lwp);
        return;
    }
    for (int i = 0; i < THREADS; i++) {
        thread *t = &k.t[i];
        if (t->frozen)
            continue;
        if (t->step && k.strays_left > 0) {
            k.strays_left--;
            report(k.stray, t->lwp);
            return;
        }
        if (t->trap) {
            t->trap = 0;
            report(SIGTRAP, t->lwp);
            return;
        }
        int stepped = t->step || t->rflags & IG_TRACE_FLAG;
        leave_kernel(t);
        if (stepped) {
            t->step = 0;
            t->rflags &= ~(uint64_t)IG_TRACE_FLAG;
            if (k.late_trap) {
                k.late_trap = 0;
                t->trap = 1;
                report(SIGUSR1, t->lwp);
            } else {
                report(SIGTRAP, t->lwp);
            }
            return;
        }
    }
}

static int op_attach(void *ctx)
{
    (void)ctx;
    if (k.dead || k.attach_error)
        return -1;
    k.traced = 1;
    if (k.npending) {
        report(k.pending[0], k.pending_lwp[0]);
        k.npending = 0;
        k.stop_pending = 1;
    } else if (!k.no_stop) {
        report(SIGSTOP, k.t[0].lwp);
    } else {
        k.stop_pending = 1;
    }
    return 0;
}

static int op_detach(void *ctx, int sig)
{
    (void)ctx;
    if (k.dies_at_detach) {
        k.dead = 1;
        k.dying = 3;
    }
    if (k.dead)
        return IG_TRACE_GONE;
    k.detaches++;
    if (!k.stopped || k.detach_fails > 0) {
        k.detach_fails--;
        return -1;
    }
    CHECK(!k.stop_pending);
    k.traced = k.stopped = 0;
    if (sig)
        deliver(sig, k.stop_lwp);
    for (int i = 0; i < k.npending; i++)
        deliver(k.pending[i], k.pending_lwp[i]);
    for (int i = 0; i < THREADS; i++) {
        CHECK(!k.t[i].trap);
        k.trap_to_game += (k.t[i].rflags & IG_TRACE_FLAG) != 0 || k.t[i].step;
        k.t[i].frozen = 0;
    }
    k.job_stopped = k.stop_pending;
    return 0;
}

static int op_wait(void *ctx, int *sig)
{
    (void)ctx;
    if (k.dead && k.dying-- > 0)
        return 0;
    if (k.dead) {
        k.reaped = 1;
        return -1;
    }
    if (!k.reported)
        return 0;
    *sig = k.reported;
    k.reported = 0;
    return 1;
}

static int op_info(void *ctx, int lwp, ig_stop_info *out)
{
    (void)ctx;
    if (!k.stopped)
        return -1;
    thread *t = find(lwp ? lwp : k.stop_lwp);
    *out = (ig_stop_info){t->lwp, t->trap};
    return 0;
}

static int op_threads(void *ctx, int *list, int max)
{
    (void)ctx;
    if (!k.stopped)
        return -1;
    for (int i = 0; i < THREADS && i < max; i++)
        list[i] = k.t[i].lwp;
    for (int i = THREADS; i < max && k.many; i++)
        list[i] = k.t[0].lwp;
    return k.many ? max : THREADS;
}

static int op_freeze(void *ctx, int lwp, int frozen)
{
    (void)ctx;
    if (!k.stopped)
        return -1;
    find(lwp)->frozen = frozen;
    return 0;
}

static int op_resume(void *ctx, int lwp, int step)
{
    (void)ctx;
    if (!k.stopped || died())
        return -1;
    k.resumes++;
    thread *t = find(lwp ? lwp : k.stop_lwp);
    if (step) {
        t->step = 1;
        t->rflags |= IG_TRACE_FLAG;
    }
    run();
    return 0;
}

static int op_clear_step(void *ctx, int lwp)
{
    (void)ctx;
    if (!k.stopped)
        return -1;
    thread *t = find(lwp);
    t->step = 0;
    t->rflags &= ~(uint64_t)IG_TRACE_FLAG;
    return 0;
}

static int op_get_regs(void *ctx, int lwp, ig_regs *r)
{
    (void)ctx;
    thread *t = find(lwp);
    if (!k.stopped || !t)
        return -1;
    memset(r, 0, sizeof(*r));
    r->rip = t->rip;
    r->rflags = t->rflags;
    r->rax = t->rax;
    r->full[0] = (uint64_t)t->lwp;
    return 0;
}

static int op_set_regs(void *ctx, int lwp, const ig_regs *r)
{
    (void)ctx;
    thread *t = find(lwp);
    if (!k.stopped || !t || (k.regs_fail && k.regs_fail-- == 1))
        return -1;
    CHECK(r->full[0] == (uint64_t)lwp);
    t->rip = r->rip;
    t->rflags = r->rflags;
    t->rax = r->rax;
    return 0;
}

static int op_signal(void *ctx, int lwp, int sig)
{
    (void)ctx;
    if (k.dead)
        return -1;
    if (sig == SIGCONT) {
        k.stop_pending = k.job_stopped = 0;
        return 0;
    }
    if (sig == SIGSTOP) {
        if (k.stopped)
            k.stop_pending = 1;
        else
            report(SIGSTOP, k.t[0].lwp);
        return 0;
    }
    if (k.npending == PENDING)
        return -1;
    k.pending[k.npending] = sig;
    k.pending_lwp[k.npending++] = lwp;
    return 0;
}

static int op_read(void *ctx, uint64_t at, void *buf, size_t bytes)
{
    static const uint8_t call[2] = {0x0f, 0x05}, other[2] = {0x90, 0x90};
    (void)ctx;
    int is_call = at == SYSCALL_AT;
    for (int i = 0; i < THREADS; i++)
        is_call |= at == 0x700000u + (uint64_t)i * 0x1000 - 2 && i != 2;
    memcpy(buf, is_call ? call : other, bytes < 2 ? bytes : 2);
    return k.stopped ? 0 : -1;
}

static ig_trace g_t;

static void start(void)
{
    memset(&k, 0, sizeof(k));
    memset(&g_t, 0, sizeof(g_t));
    k.clock = 1000000;
    for (int i = 0; i < THREADS; i++)
        k.t[i] = (thread){.lwp = FIRST_LWP + i, .rip = 0x700000u + (uint64_t)i * 0x1000, .rflags = 0x202, .rax = 7};
    g_t.o = (ig_trace_ops){NULL,       op_attach,     op_detach,   op_wait,     op_info,   op_threads, op_freeze, op_resume,
                           op_clear_step, op_get_regs, op_set_regs, op_signal, op_read, now_us,     nap};
}

static int call(uint64_t *got)
{
    const uint64_t args[6] = {1, 2, 3, 4, 5, 6};
    return ig_trace_call(&g_t, SYSCALL_AT, 20, args, got);
}

static void game_as_before(void)
{
    CHECK(!k.traced && !k.stopped && !k.trap_to_game && !k.job_stopped);
    for (int i = 0; i < THREADS; i++)
        CHECK(k.t[i].rip == 0x700000u + (uint64_t)i * 0x1000 && k.t[i].rax == 7 && k.t[i].rflags == 0x202 && !k.t[i].frozen);
}

static void case_plain(void)
{
    uint64_t got = 0;
    ig_regs after, in = {.rip = CODE_AT};
    start();
    CHECK(ig_trace_hold(&g_t) == 0 && g_t.lwp == FIRST_LWP + 2);
    for (int i = 0; i < 3; i++)
        CHECK(call(&got) == 0 && got == 4242);
    CHECK(ig_trace_run(&g_t, &in, &after) == 0 && after.rip == CODE_AT + 5 && after.rax == 0x1234);
    CHECK(k.t[2].calls == 3);
    for (int i = 0; i < THREADS; i++)
        CHECK(k.t[i].own == 0 && (i == 2 || !k.t[i].calls));
    k.clock += 700;
    CHECK(ig_trace_release(&g_t) == 0 && g_t.held_us == 700 && g_t.longest_us == 700);
    game_as_before();
    CHECK(ig_trace_release(&g_t) == 0 && k.detaches == 1);
    CHECK(ig_trace_call(&g_t, SYSCALL_AT, 20, (uint64_t[6]){0}, &got) != 0);
}

static void case_signals(void)
{
    uint64_t got = 0;
    start();
    k.pending[0] = SIGUSR2;
    k.pending_lwp[0] = FIRST_LWP + 3;
    k.npending = 1;
    CHECK(ig_trace_hold(&g_t) == 0);
    k.stray = SIGUSR1;
    k.strays_left = 3;
    CHECK(call(&got) == 0 && got == 4242 && k.t[2].calls == 1);
    CHECK(ig_trace_release(&g_t) == 0);
    CHECK(k.delivered[SIGUSR2] == 1 && k.delivered_lwp[SIGUSR2] == FIRST_LWP + 3);
    CHECK(k.delivered[SIGUSR1] == 3 && k.delivered_lwp[SIGUSR1] == FIRST_LWP + 2 && !g_t.lost);
    game_as_before();

    start();
    k.late_trap = 1;
    CHECK(ig_trace_hold(&g_t) == 0 && call(&got) == 0 && got == 4242);
    CHECK(ig_trace_release(&g_t) == 0 && k.delivered[SIGUSR1] == 1);
    game_as_before();

    start();
    k.stray = SIGUSR1;
    k.strays_left = 1000;
    CHECK(ig_trace_hold(&g_t) == 0 && call(&got) != 0);
    CHECK(ig_trace_release(&g_t) == 0 && g_t.lost && k.delivered[SIGUSR1] > 1);
    game_as_before();
}

static void case_timeout(void)
{
    uint64_t got = 0;
    start();
    CHECK(ig_trace_hold(&g_t) == 0);
    k.stuck = 1;
    int64_t from = k.clock;
    CHECK(call(&got) != 0 && k.clock - from < 3000000);
    CHECK(k.t[2].rip == 0x702000 && k.t[2].rflags == 0x202 && !k.t[2].step);
    CHECK(ig_trace_release(&g_t) == 0);
    game_as_before();
}

static void case_death(void)
{
    uint64_t got = 0;
    for (int at = 1; at < 6; at++) {
        start();
        k.dies_at = at;
        int64_t from = k.clock;
        int rc = ig_trace_hold(&g_t);
        for (int i = 0; i < 6 && rc == 0; i++)
            call(&got);
        CHECK(k.dead && ig_trace_release(&g_t) == IG_TRACE_GONE && !g_t.attached && k.reaped);
        CHECK(k.clock - from < 12000000);
    }
    start();
    CHECK(ig_trace_hold(&g_t) == 0);
    k.dead = 1;
    k.stopped = 0;
    CHECK(call(&got) != 0 && ig_trace_release(&g_t) == IG_TRACE_GONE && k.reaped);
    start();
    k.dies_at_detach = 1;
    CHECK(ig_trace_hold(&g_t) == 0 && ig_trace_release(&g_t) == IG_TRACE_GONE && k.reaped && !g_t.attached);
}

static void case_detach(void)
{
    uint64_t got = 0;
    start();
    CHECK(ig_trace_hold(&g_t) == 0 && call(&got) == 0);
    k.detach_fails = 3;
    CHECK(ig_trace_release(&g_t) == 0 && k.detaches == 4);
    game_as_before();
    start();
    CHECK(ig_trace_hold(&g_t) == 0);
    k.detach_fails = 1000000;
    int64_t from = k.clock;
    CHECK(ig_trace_release(&g_t) == -1 && g_t.attached && k.clock - from >= 9000000 && k.clock - from < 13000000);
    k.detach_fails = 0;
    CHECK(ig_trace_release(&g_t) == 0 && !g_t.attached);
    game_as_before();
}

static void case_registers(void)
{
    uint64_t got = 0;
    start();
    CHECK(ig_trace_hold(&g_t) == 0);
    k.regs_fail = 2;
    CHECK(call(&got) != 0 && g_t.borrowed);
    CHECK(ig_trace_release(&g_t) == 0);
    game_as_before();
}

static void case_no_stop(void)
{
    start();
    k.no_stop = 1;
    int64_t from = k.clock;
    CHECK(ig_trace_hold(&g_t) == 1 && k.clock - from < 13000000);
    game_as_before();
    start();
    k.t[2].rip = 0x700000;
    CHECK(ig_trace_hold(&g_t) == 1 && !k.resumes && !k.traced && !k.trap_to_game);
    start();
    k.many = 1;
    CHECK(ig_trace_hold(&g_t) == 1);
    game_as_before();
    start();
    k.attach_error = 1;
    CHECK(ig_trace_hold(&g_t) == -1 && !k.detaches);
}

static void case_long(void)
{
    uint64_t got = 0;
    start();
    CHECK(ig_trace_hold(&g_t) == 0 && ig_trace_fresh(&g_t));
    k.clock += 60000000;
    CHECK(!ig_trace_fresh(&g_t) && call(&got) != 0 && !k.t[2].calls);
    CHECK(ig_trace_release(&g_t) == 0);
    game_as_before();
    start();
    CHECK(ig_trace_hold(&g_t) == 0);
    k.clock -= 500000;
    CHECK(!ig_trace_fresh(&g_t) && ig_trace_release(&g_t) == 0);
}

int main(void)
{
    case_plain();
    case_signals();
    case_timeout();
    case_death();
    case_detach();
    case_registers();
    case_no_stop();
    case_long();
    printf("test_ingame_trace: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
