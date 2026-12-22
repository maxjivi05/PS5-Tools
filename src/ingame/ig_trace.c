#include "ig_trace.h"

#include <signal.h>
#include <string.h>

#define CARRY 1u
#define STOP_US 1500000
#define STEP_US 1000000
#define HOLD_US 3000000
#define DETACH_US 10000000
#define REAP_US 2000000
#define NAP_US 200
#define STEPS_MAX 200
#define TRAPS_MAX 8

static int64_t now(const ig_trace *t)
{
    return t->o.now_us(t->o.ctx);
}

static int next_stop(ig_trace *t, int64_t until, int *sig)
{
    for (;;) {
        int got = t->o.wait(t->o.ctx, sig);
        if (got < 0) {
            t->gone = 1;
            return IG_TRACE_GONE;
        }
        if (got > 0)
            return 1;
        if (now(t) >= until)
            return 0;
        t->o.nap(t->o.ctx, NAP_US);
    }
}

static void keep(ig_trace *t, int sig)
{
    ig_stop_info i = {0};
    if (sig == SIGTRAP || sig == SIGCONT)
        return;
    if (sig == SIGSTOP && t->stop_asked) {
        t->stop_asked = 0;
        return;
    }
    if (t->queued == IG_TRACE_SIGNALS) {
        t->lost++;
        return;
    }
    if (t->o.info(t->o.ctx, 0, &i) != 0)
        i.lwp = 0;
    t->queue[t->queued++] = (ig_signal){i.lwp, sig};
}

static int stop_seen(ig_trace *t, int64_t until)
{
    while (t->stop_asked) {
        int sig = 0, got = next_stop(t, until, &sig);
        if (got <= 0)
            return got == 0 ? 1 : got;
        keep(t, sig);
        if (t->stop_asked && t->o.resume(t->o.ctx, 0, 0) != 0)
            return 1;
    }
    return 0;
}

static int stop_now(ig_trace *t)
{
    int sig = 0;
    t->stop_asked = 1;
    t->o.signal(t->o.ctx, 0, SIGSTOP);
    int got = next_stop(t, now(t) + STOP_US, &sig);
    if (got > 0)
        keep(t, sig);
    return got;
}

static void drain(ig_trace *t)
{
    for (int i = 0; i < TRAPS_MAX && !t->gone && t->lwp; i++) {
        ig_stop_info own = {0};
        ig_regs seen;
        int sig = 0;
        if (t->o.info(t->o.ctx, t->lwp, &own) != 0 || !own.trap_waits || t->o.resume(t->o.ctx, t->lwp, 0) != 0)
            return;
        int got = next_stop(t, now(t) + STEP_US, &sig);
        if (got > 0)
            keep(t, sig);
        else if (got == 0)
            stop_now(t);
        if (!t->gone && (t->o.get_regs(t->o.ctx, t->lwp, &seen) != 0 || seen.rip != t->saved.rip))
            t->lwp = 0;
    }
}

static int in_user_code(ig_trace *t, int lwp, ig_regs *r)
{
    uint8_t before[2] = {0x0f, 0x05};
    if (t->o.get_regs(t->o.ctx, lwp, r) != 0 || r->rip < 2 || r->rflags & IG_TRACE_FLAG)
        return 0;
    return t->o.read(t->o.ctx, r->rip - 2, before, 2) == 0 && (before[0] != 0x0f || before[1] != 0x05);
}

static int freeze_others(ig_trace *t)
{
    for (; t->frozen < t->count; t->frozen++)
        if (t->thread[t->frozen] != t->lwp && t->o.freeze(t->o.ctx, t->thread[t->frozen], 1) != 0)
            return -1;
    return 0;
}

int ig_trace_hold(ig_trace *t)
{
    ig_trace_ops o = t->o;
    int64_t longest = t->longest_us;
    memset(t, 0, sizeof(*t));
    t->o = o;
    t->longest_us = longest;
    if (o.attach(o.ctx) != 0)
        return -1;
    t->attached = 1;
    t->stop_asked = 1;
    t->since = now(t);
    int rc = stop_seen(t, t->since + STOP_US);
    if (rc == 0) {
        t->count = o.threads(o.ctx, t->thread, IG_TRACE_THREADS);
        for (int i = 0; i < t->count && !t->lwp; i++)
            if (in_user_code(t, t->thread[i], &t->saved))
                t->lwp = t->thread[i];
        rc = t->lwp && t->count < IG_TRACE_THREADS && freeze_others(t) == 0 ? 0 : 1;
    }
    if (rc != 0)
        ig_trace_release(t);
    return rc == IG_TRACE_GONE ? -1 : rc;
}

int ig_trace_fresh(const ig_trace *t)
{
    int64_t held = now(t) - t->since;
    return t->attached && !t->gone && held >= 0 && held < HOLD_US;
}

static void reap(ig_trace *t)
{
    int sig = 0;
    int64_t until = now(t) + REAP_US;
    while (t->o.wait(t->o.ctx, &sig) >= 0 && now(t) < until)
        t->o.nap(t->o.ctx, NAP_US);
}

static int settle(ig_trace *t)
{
    const ig_trace_ops *o = &t->o;
    if (t->lwp) {
        if (o->clear_step(o->ctx, t->lwp) != 0)
            return -1;
        if (t->borrowed && o->set_regs(o->ctx, t->lwp, &t->saved) != 0)
            return -1;
        t->borrowed = 0;
        drain(t);
    }
    for (int i = 0; i < t->count && i <= t->frozen && !t->gone; i++)
        if (t->thread[i] != t->lwp)
            o->freeze(o->ctx, t->thread[i], 0);
    return 0;
}

int ig_trace_release(ig_trace *t)
{
    const ig_trace_ops *o = &t->o;
    if (!t->attached)
        return 0;
    int asked = t->stop_asked && !t->gone, last = 0, rc = t->gone ? IG_TRACE_GONE : -1;
    int64_t until = now(t) + DETACH_US;
    while (rc == -1) {
        int ready = settle(t) == 0;
        if (t->gone) {
            rc = IG_TRACE_GONE;
            break;
        }
        for (int i = 0; i < t->queued && ready; i++)
            if (o->signal(o->ctx, t->queue[i].lwp, t->queue[i].sig) != 0)
                last = t->queue[i].sig;
        t->queued = ready ? 0 : t->queued;
        if (asked && ready)
            o->signal(o->ctx, 0, SIGCONT);
        rc = ready ? o->detach(o->ctx, last) : -1;
        if (rc != -1 || now(t) >= until)
            break;
        asked = 1;
        if (stop_now(t) == IG_TRACE_GONE)
            rc = IG_TRACE_GONE;
    }
    if (rc == IG_TRACE_GONE)
        reap(t);
    else if (asked)
        o->signal(o->ctx, 0, SIGCONT);
    t->held_us = now(t) - t->since;
    t->longest_us = t->held_us > t->longest_us ? t->held_us : t->longest_us;
    t->attached = rc == -1;
    return rc;
}

int ig_trace_run(ig_trace *t, const ig_regs *in, ig_regs *after)
{
    const ig_trace_ops *o = &t->o;
    ig_regs use = t->saved;
    if (!ig_trace_fresh(t) || !t->lwp)
        return -1;
    use.rip = in->rip;
    use.rax = in->rax;
    use.rdi = in->rdi;
    use.rsi = in->rsi;
    use.rdx = in->rdx;
    use.r10 = in->r10;
    use.r8 = in->r8;
    use.r9 = in->r9;
    use.rflags &= ~(uint64_t)IG_TRACE_FLAG;
    if (o->set_regs(o->ctx, t->lwp, &use) != 0)
        return -1;
    t->borrowed = 1;
    int64_t until = now(t) + STEP_US;
    int done = 0;
    for (int i = 0; i < STEPS_MAX && !done; i++) {
        int sig = 0, late = 0;
        if (o->resume(o->ctx, t->lwp, 1) != 0)
            break;
        int got = next_stop(t, until, &sig);
        if (got > 0)
            keep(t, sig);
        else if (got == 0)
            late = 1;
        if (late && stop_now(t) == 0)
            break;
        if (t->gone)
            return -1;
        done = o->get_regs(o->ctx, t->lwp, after) == 0 && after->rip != use.rip;
        if (late)
            break;
    }
    o->clear_step(o->ctx, t->lwp);
    t->borrowed = o->set_regs(o->ctx, t->lwp, &t->saved) != 0;
    done = done && !t->borrowed;
    drain(t);
    return done ? 0 : -1;
}

int ig_trace_call(ig_trace *t, uint64_t syscall_at, uint64_t number, const uint64_t args[6], uint64_t *result)
{
    static const uint8_t opcode[2] = {0x0f, 0x05};
    uint8_t seen[2] = {0};
    ig_regs after, r = {.rip = syscall_at, .rax = number, .rdi = args[0], .rsi = args[1], .rdx = args[2], .r10 = args[3], .r8 = args[4], .r9 = args[5]};
    if (!syscall_at || t->o.read(t->o.ctx, syscall_at, seen, 2) != 0 || memcmp(seen, opcode, 2) != 0)
        return -1;
    if (ig_trace_run(t, &r, &after) != 0 || after.rip != syscall_at + 2 || after.rflags & CARRY)
        return -1;
    *result = after.rax;
    return 0;
}
