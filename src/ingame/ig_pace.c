#include "ig_pace.h"

#define CODE_120 13u
#define VBLANK_WINDOW_US 1000000u
#define VBLANK_GAP_US 3000000u
#define WRONG_MAX 2u
#define FOLLOWS_FROM 105000u
#define CLOSE_START 28u
#define CLOSE_KEEP 20u
#define DIFFERS_MAX 8u
#define PROBE_FIRST_US 10000000u
#define PROBE_LAST_US 160000000u
#define PROBE_FRAMES 12u
#define PROBE_COUNTED 6u
#define BLOCK 96u
#define SLOW_BLOCKS 2u
#define SETTLE_FRAMES 8u
#define SOON 1800u
#define STRIKES_MAX 3u
#define TRUST_US 60000000u
#define COST_FIXED 15u
#define FIT_FASTER 3u
#define FIT_SLOWER 10u
#define REST_US 120000000u
#define COST_VRR 20u
#define POLL_US 250u
#define IDLE_US 1000u
#define MARK_WAIT_US 250000u
#define SETTLED_US 2000u
#define TRIES_MAX 8u
#define REFUSED_MAX 4u
#define BEHIND_MAX 8u
#define QUEUE_FULL ((int32_t)0x80290012)

void ig_vblanks_reset(ig_vblanks *v)
{
    *v = (ig_vblanks){0};
}

void ig_vblanks_add(ig_vblanks *v, uint64_t now_us, uint64_t count, uint64_t flips, uint32_t refresh_code)
{
    uint64_t span = now_us - v->at, seen = count - v->count, shown = flips - v->flips;
    if (!v->at || now_us < v->at || span > VBLANK_GAP_US || count < v->count || flips < v->flips) {
        v->at = now_us;
        v->count = count;
        v->flips = flips;
        return;
    }
    if (span < VBLANK_WINDOW_US)
        return;
    v->at = now_us;
    v->count = count;
    v->flips = flips;
    uint64_t rate = seen * 1000000000u / span;
    uint32_t hz = rate > 57500 && rate < 62500 ? 60 : rate > 115000 && rate < 125000 ? 120 : 0;
    ig_display next = {hz, 0};
    if (refresh_code == CODE_120 && hz != 120)
        next = (ig_display){120, 1};
    if (hz == 120 && v->seen.hz == 120 && shown * 1000000000u / span > FOLLOWS_FROM)
        next = v->seen;
    if (next.hz == v->seen.hz && next.vrr == v->seen.vrr) {
        v->wrong = 0;
    } else if (!v->seen.hz || ++v->wrong >= WRONG_MAX) {
        v->seen = next;
        v->wrong = 0;
    }
}

static uint32_t vblanks_of(ig_display display, uint32_t base_us)
{
    return (uint32_t)(((uint64_t)base_us * display.hz + 500000u) / 1000000u);
}

ig_plan ig_plan_for(ig_display display, uint32_t base_us, uint32_t target_fps, uint32_t capacity)
{
    ig_plan none = {0, 0, 0};
    if (!display.hz || !base_us || !capacity)
        return none;
    capacity = capacity > IG_ADDED_MAX ? IG_ADDED_MAX : capacity;
    uint32_t top = !target_fps || target_fps > display.hz ? display.hz : target_fps;
    uint32_t times = (uint32_t)((uint64_t)top * base_us * 103u / 100000000u);
    if (!target_fps && times > 2)
        times = 2;
    if (times > capacity + 1)
        times = capacity + 1;
    if (display.vrr)
        return times < 2 ? none : (ig_plan){times - 1, 1, base_us / times};
    uint32_t n = vblanks_of(display, base_us);
    uint64_t exact = n * 1000000ull / display.hz;
    if (!n || base_us * 100ull < exact * (100u - FIT_FASTER) || base_us * 100ull > exact * (100u + FIT_SLOWER))
        return none;
    for (; times >= 2; times--)
        if (n % times == 0 && n / times <= IG_HOLD_FLIPS_MAX)
            return (ig_plan){times - 1, n / times, 0};
    return none;
}

void ig_governor_reset(ig_governor *g)
{
    *g = (ig_governor){.best_us = g->best_us, .own_us = g->own_us, .strikes = g->strikes, .slow = g->slow, .slow_until = g->slow_until};
}

static uint32_t measure(const ig_governor *g, uint32_t *close)
{
    uint64_t sum = 0, regular = 0;
    for (uint32_t i = 0; i < IG_WINDOW; i++)
        sum += g->interval[i];
    uint32_t mean = (uint32_t)(sum / IG_WINDOW);
    *close = 0;
    for (uint32_t i = 0; i < IG_WINDOW; i++) {
        uint32_t v = g->interval[i], off = v > mean ? v - mean : mean - v;
        if (off > mean * 35u / 100u)
            continue;
        regular += v;
        ++*close;
    }
    return *close ? (uint32_t)(regular / *close) : mean;
}

void ig_governor_forgive(ig_governor *g)
{
    g->strikes = g->slow = g->doubt = 0;
}

static uint32_t newest(const ig_governor *g, uint32_t count)
{
    uint64_t sum = 0;
    for (uint32_t i = 1; i <= count; i++)
        sum += g->interval[(g->head + IG_WINDOW - i) % IG_WINDOW];
    return (uint32_t)(sum / count);
}

static int costs(const ig_governor *g, ig_display display, uint32_t us)
{
    return (uint64_t)us * 100u > (uint64_t)g->alone_us * (100u + (display.vrr ? COST_VRR : COST_FIXED));
}

static int costs_now(const ig_governor *g, ig_display display)
{
    uint32_t count = g->ran < IG_WINDOW ? g->ran : IG_WINDOW;
    return count >= SETTLE_FRAMES && costs(g, display, newest(g, count));
}

static void stop(ig_governor *g)
{
    g->active = g->differs = 0;
    g->plan = (ig_plan){0, 0, 0};
}

int ig_governor_steady(const ig_governor *g)
{
    uint32_t close;
    return !g->probing && g->filled >= IG_WINDOW && measure(g, &close) && close >= CLOSE_START;
}

static int was_faster(const ig_governor *g)
{
    return (uint64_t)g->best_us * 14u < (uint64_t)g->base_us * 10u;
}

static void start(ig_governor *g, uint64_t now_us, ig_plan plan)
{
    uint64_t first = was_faster(g) ? PROBE_FIRST_US : 2u * PROBE_FIRST_US;
    g->active = 1;
    g->plan = plan;
    g->probe_wait = !g->probe_wait ? first : g->probe_wait >= PROBE_LAST_US ? PROBE_LAST_US : g->probe_wait * 2;
    g->probe_at = now_us + g->probe_wait;
    g->block_us = g->block = g->slow_blocks = 0;
}

static void doubt(ig_governor *g)
{
    stop(g);
    g->doubt = 1;
    g->filled = 0;
}

static int slowed(ig_governor *g, uint64_t now_us, uint32_t interval_us, ig_display display)
{
    g->block_us += interval_us;
    if (++g->block < BLOCK)
        return 0;
    uint32_t mean = g->block_us / BLOCK;
    g->block_us = g->block = 0;
    g->slow_blocks = now_us >= g->trust_until && costs(g, display, mean) ? g->slow_blocks + 1 : 0;
    g->alone_us = mean < g->alone_us ? mean : g->alone_us;
    return g->slow_blocks >= SLOW_BLOCKS;
}

static void judge(ig_governor *g, uint64_t now_us, ig_display display)
{
    uint32_t mean = newest(g, IG_WINDOW - SETTLE_FRAMES), was = g->alone_us;
    g->doubt = 0;
    if ((uint64_t)mean * 100u > (uint64_t)was * (100u + (display.vrr ? COST_VRR : COST_FIXED) / 2u)) {
        g->trust_until = now_us + TRUST_US;
        return;
    }
    g->strikes = g->ran <= SOON ? g->strikes + 1 : 1;
    g->slow = g->strikes >= STRIKES_MAX;
    g->slow_until = now_us + REST_US;
}

static int only_dipped(const ig_governor *g, ig_display display, ig_plan next, uint32_t mean)
{
    if (display.vrr || !display.hz || next.added)
        return 0;
    uint64_t exact = (g->plan.added + 1) * g->plan.hold * 1000000ull / display.hz;
    return mean >= exact && mean * 100ull <= exact * (100u + COST_FIXED);
}

static int held_back(const ig_governor *g, ig_display display)
{
    return !display.vrr && (uint64_t)g->own_us * 100u < (uint64_t)g->base_us * 97u;
}

static void probe(ig_governor *g, uint64_t now_us, uint32_t interval_us)
{
    if (--g->probing < PROBE_COUNTED)
        g->probe_us += interval_us;
    if (g->probing)
        return;
    uint64_t took = g->probe_us * 10ull, same = (uint64_t)g->base_us * PROBE_COUNTED;
    if (took >= same * 9u && took <= same * 11u)
        start(g, now_us, g->kept);
    else
        g->filled = 0;
}

ig_plan ig_governor_step(ig_governor *g, uint64_t now_us, uint32_t interval_us, ig_display display, uint32_t target_fps, uint32_t capacity)
{
    g->interval[g->head] = interval_us;
    g->head = (g->head + 1) % IG_WINDOW;
    if (g->probing) {
        probe(g, now_us, interval_us);
        return g->plan;
    }
    if (g->filled < IG_WINDOW && ++g->filled < IG_WINDOW)
        return g->plan;
    if (g->doubt)
        judge(g, now_us, display);
    if (g->slow) {
        if (now_us < g->slow_until)
            return g->plan;
        g->slow = 0;
        g->strikes = STRIKES_MAX - 1;
    }
    g->ran += g->active;
    uint32_t close, mean = measure(g, &close);
    if (close < (g->active ? CLOSE_KEEP : CLOSE_START)) {
        if (g->active && costs_now(g, display))
            doubt(g);
        else
            stop(g);
        return g->plan;
    }
    ig_plan next = ig_plan_for(display, mean, target_fps, capacity);
    if (!g->active) {
        if (close >= CLOSE_START && (!g->best_us || mean < g->best_us)) {
            g->best_us = mean;
            g->probe_wait = 0;
        }
        if (next.added) {
            if ((uint64_t)mean * 100u > g->base_us * 103ull || mean * 103ull < (uint64_t)g->base_us * 100u)
                g->probe_wait = 0;
            g->base_us = mean;
            g->alone_us = newest(g, IG_WINDOW - SETTLE_FRAMES);
            g->ran = 0;
            start(g, now_us, next);
        } else {
            g->probe_wait = 0;
        }
        return g->plan;
    }
    if (next.added == g->plan.added && next.hold == g->plan.hold) {
        g->differs = 0;
        g->plan.gap_us = next.gap_us;
        g->base_us = mean;
    } else if (only_dipped(g, display, next, mean)) {
        g->differs = 0;
    } else if (++g->differs >= DIFFERS_MAX) {
        if (costs_now(g, display))
            doubt(g);
        else
            stop(g);
        return g->plan;
    }
    if (slowed(g, now_us, interval_us, display)) {
        doubt(g);
        return g->plan;
    }
    if (now_us >= g->probe_at && held_back(g, display)) {
        g->kept = g->plan;
        g->probing = PROBE_FRAMES;
        g->probe_us = 0;
        stop(g);
    }
    return g->plan;
}

int ig_pacer_give(ig_pacer *p, const ig_job *job)
{
    uint32_t taken = __atomic_load_n(&p->taken, __ATOMIC_ACQUIRE);
    if (__atomic_load_n(&p->failed, __ATOMIC_RELAXED) || job->count > IG_ADDED_MAX || p->given - taken >= IG_JOBS - 1)
        return 0;
    ig_job *to = &p->jobs[p->given % IG_JOBS];
    *to = *job;
    to->epoch = p->epoch;
    __atomic_store_n(&p->given, p->given + 1, __ATOMIC_RELEASE);
    return 1;
}

void ig_pacer_forget(ig_pacer *p)
{
    __atomic_add_fetch(&p->epoch, 1, __ATOMIC_RELEASE);
}

static void finish(ig_pacer *p, const ig_job *job)
{
    p->dropped += job->count - p->made;
    p->before = p->made;
    p->made = p->tries = 0;
    p->marked_at = p->wait_from = 0;
    __atomic_store_n(&p->taken, p->taken + 1, __ATOMIC_RELEASE);
}

static int reached(uint32_t marker, const ig_job *job)
{
    return (int32_t)(marker - job->mark) >= 0;
}

static void fail(ig_pacer *p)
{
    __atomic_store_n(&p->failed, 1, __ATOMIC_RELAXED);
}

uint64_t ig_pacer_step(ig_pacer *p, uint64_t now_us, const ig_pacer_ops *ops)
{
    uint32_t given = __atomic_load_n(&p->given, __ATOMIC_ACQUIRE);
    p->exact = 0;
    if (p->taken == given)
        return now_us + IDLE_US;
    const ig_job *job = &p->jobs[p->taken % IG_JOBS];
    if (job->epoch != __atomic_load_n(&p->epoch, __ATOMIC_ACQUIRE) || p->failed) {
        finish(p, job);
        p->before = 0;
        return now_us;
    }
    if (!p->marked_at) {
        if (!p->wait_from)
            p->wait_from = now_us;
        if (!reached(ops->marker(ops->ctx), job)) {
            if (now_us > p->wait_from + MARK_WAIT_US)
                finish(p, job);
            return now_us + POLL_US;
        }
        p->marked_at = now_us;
        if (p->before && now_us > p->last_made + job->gap_us / 2 + SETTLED_US) {
            p->behind = ops->pending(ops->ctx, job) ? p->behind + 1 : 0;
            if (p->behind >= BEHIND_MAX) {
                fail(p);
                return now_us;
            }
        }
    }
    if (p->made == job->count) {
        finish(p, job);
        return now_us;
    }
    const ig_job *next = given - p->taken > 1 ? &p->jobs[(p->taken + 1) % IG_JOBS] : 0;
    if (next && next->epoch == job->epoch && reached(ops->marker(ops->ctx), next)) {
        finish(p, job);
        return now_us;
    }
    uint64_t due = p->marked_at + (uint64_t)job->gap_us * (p->made + 1);
    if (now_us < due) {
        p->exact = 1;
        return due;
    }
    int32_t rc = ops->flip(ops->ctx, job, job->index[p->made]);
    if (rc == QUEUE_FULL && p->tries < TRIES_MAX) {
        p->tries++;
        return now_us + IDLE_US;
    }
    p->tries = 0;
    if (rc != 0) {
        if (++p->refused >= REFUSED_MAX)
            fail(p);
        finish(p, job);
        return now_us;
    }
    p->refused = 0;
    p->last_made = now_us;
    p->made++;
    return now_us;
}
