#include "ig_fg.h"
#include "ig_core.h"
#include "ig_graph.h"

#define ALIGN 0x20000u
#define TYPE 12
#define PROT 0x33
#define SENT 64u
#define MEMORY_LEFT (64ull << 20)
#define MENU_LEFT (24ull << 20)
#ifndef IG_SHADER_WINDOW
#define IG_SHADER_WINDOW 2u
#endif
#define HINT_FIRST (((uint64_t)IG_SHADER_WINDOW << 32) + 0x10000000u)
#define HINT_STEP 0x20000000ull
#define HINTS 6
#define SLOTS 4u
#define SLOT_WORDS 32768u
#define TAIL_WORDS 1024u
#define FENCE_AT 0u
#define COPY_AT 0x100u
#define SLOTS_AT 0x1000u
#define ZERO_BYTES (8u << 20)
#define ASK_AGAIN_US 10000000u
#define LOOK_US 1000000u
#define NAP_ON_US 1000u
#define NAP_OFF_US 5000u
#define NAP_MAX_US 2000u
#define SPIN_US 500u
#define OLD_FRAMES 16u
#define NO_ROOM_COST 4u
#define NO_ROOM_MOST 60u

enum { PACK_NONE, PACK_ASKED, PACK_ZERO, PACK_READY, PACK_BAD };

typedef int32_t (*alloc_fn)(int64_t, int64_t, uint64_t, uint64_t, int32_t, int64_t *);
typedef int32_t (*map_fn)(void **, uint64_t, int32_t, int32_t, int64_t, uint64_t);
typedef int32_t (*unmap_fn)(void *, uint64_t);
typedef int32_t (*release_fn)(int64_t, uint64_t);
typedef uint64_t (*size_fn)(void);
typedef int32_t (*avail_fn)(int64_t, int64_t, uint64_t, int64_t *, uint64_t *);
typedef int32_t (*status_fn)(int32_t, uint64_t *);
typedef int32_t (*rate_fn)(int32_t, int32_t);
typedef int32_t (*submit_fn)(int32_t, int32_t, int32_t, int64_t);
typedef int32_t (*create_fn)(void **, const void *, void *(*)(void *), void *, const char *);
typedef int32_t (*sleep_fn)(uint32_t);

typedef struct {
    uint64_t at;
    int64_t phys;
    uint64_t bytes;
} block;

typedef struct {
    block tables;
    block images;
    uint64_t fixed_room;
    uint64_t images_room;
    uint64_t picture_bytes;
    uint32_t width;
    uint32_t height;
    uint32_t sets;
    uint32_t each;
    uint32_t held;
    uint32_t touched;
} store;

static struct {
    ig_calls calls;
    ig_fg_calls more;
    uint64_t tsc_hz;
    uint64_t handle;
    uint64_t marker;
    ig_fg_state state;
    ig_fg_why why;
    uint32_t expanded;
    uint32_t first;
    uint32_t turn;
    uint32_t slot;
    uint32_t used[SLOTS];
    uint32_t last_used;
    uint32_t last_issued;
    uint32_t fence;
    store now;
    store next;
    store old;
    uint32_t old_used;
    uint32_t old_frames;
    uint32_t pack;
    uint32_t model;
    uint32_t token;
    uint64_t asked_at;
    uint64_t zeroed;
    uint32_t on;
    uint32_t hold;
    int32_t asked_handle;
    uint32_t asked_hold;
    uint32_t asked_anew;
    uint32_t lost;
    uint32_t no_room;
    uint32_t most;
    uint32_t planned;
    uint32_t tried_model;
    uint32_t tried_target;
    uint32_t times;
    uint32_t shown_x10;
    uint64_t look_at;
    uint64_t flips;
    uint64_t flips_at;
    uint32_t code;
    void *thread;
    uint32_t thread_failed;
    uint32_t owner[IG_BUFFERS];
    uint8_t sent[SENT];
    uint32_t sent_count;
    uint32_t sent_added;
    uint64_t seen_count;
    uint64_t told_count;
    ig_vblanks vblanks;
    ig_governor governor;
    ig_pacer pacer;
    ig_lsfg graph;
} f = {0};

static uint8_t g_pack[IG_PACK_MAX] __attribute__((aligned(64)));

static uint64_t up(uint64_t v, uint64_t align)
{
    return (v + align - 1) & ~(align - 1);
}

static void set(ig_fg_state state, ig_fg_why why)
{
    f.state = state;
    f.why = why;
}

static int64_t direct_end(void)
{
    return (int64_t)((size_fn)f.calls.direct_size)();
}

static void give(block *b)
{
    if (b->at && ((unmap_fn)f.more.unmap)((void *)(uintptr_t)b->at, b->bytes) != 0)
        return;
    if (b->bytes)
        ((release_fn)f.calls.release_direct)(b->phys, b->bytes);
    *b = (block){0};
}

static void empty(store *s)
{
    give(&s->tables);
    give(&s->images);
    *s = (store){0};
}

static void retire(store *s)
{
    if (s->held && s->touched) {
        empty(&f.old);
        f.old = *s;
        f.old_used = f.last_used;
        f.old_frames = OLD_FRAMES;
        *s = (store){0};
    } else if (s->held) {
        empty(s);
    }
}

static int in_window(uint64_t at, uint64_t bytes)
{
    return at >> 32 == IG_SHADER_WINDOW && (at + bytes - 1) >> 32 == IG_SHADER_WINDOW;
}

static int take(block *b, uint64_t bytes, int window)
{
    int64_t phys = 0;
    if (((alloc_fn)f.calls.alloc_direct)(0, direct_end(), bytes, ALIGN, TYPE, &phys) != 0)
        return -1;
    b->phys = phys;
    b->bytes = bytes;
    for (uint32_t i = 0; i <= (window ? HINTS : 0); i++) {
        void *map = (void *)(uintptr_t)(i ? HINT_FIRST + (i - 1) * HINT_STEP : 0);
        if (((map_fn)f.calls.map_direct)(&map, bytes, PROT, 0, phys, ALIGN) != 0 || !map)
            continue;
        b->at = (uint64_t)(uintptr_t)map;
        if (!window || in_window(b->at, bytes))
            return 0;
        if (((unmap_fn)f.more.unmap)(map, bytes) != 0)
            return -1;
        b->at = 0;
    }
    give(b);
    return -1;
}

static const ig_offer *offer_for(const ig_inbox *in, const ig_surface *s)
{
    for (int i = 0; i < IG_OFFERS; i++)
        if (in->offers[i].fixed && in->offers[i].width == s->width && in->offers[i].height == s->height)
            return &in->offers[i];
    return NULL;
}

static uint32_t wanted_each(const ig_inbox *in)
{
    if (in->stage)
        return 1;
    return in->settings.fg_target == IG_TARGET_120 ? 3 : in->settings.fg_target == IG_TARGET_DOUBLE ? 1 : 2;
}

static int reserve(const ig_inbox *in, const ig_surface *s, store *to)
{
    static const ig_offer empty_offer;
    const ig_offer *o = offer_for(in, s);
    int needs_pack = !in->stage || in->stage >= IG_FG_STAGE_GENERATE;
    if (!o && needs_pack) {
        set(IG_FG_REFUSED, IG_FG_NO_PACK);
        return -1;
    }
    o = o ? o : &empty_offer;
    if (!f.more.unmap || !f.calls.flip_status || !f.more.vblank_status || !f.calls.flip_rate) {
        set(IG_FG_REFUSED, IG_FG_FUNCTIONS);
        return -1;
    }
    *to = (store){.width = s->width, .height = s->height, .sets = s->count, .picture_bytes = ig_tiled_bytes(s->width, s->height)};
    to->fixed_room = up(o->fixed, IG_IMAGE_ALIGN);
    to->images_room = up(o->images, IG_IMAGE_ALIGN);
    uint64_t tables = up(to->fixed_room + SLOTS_AT + (uint64_t)SLOTS * SLOT_WORDS * 4, ALIGN), room = 0;
    int64_t at = 0;
    if (((avail_fn)f.calls.avail_direct)(0, direct_end(), ALIGN, &at, &room) != 0)
        room = 0;
    for (to->each = wanted_each(in); to->each; to->each--) {
        uint64_t images = up(to->images_room + (1 + (uint64_t)to->each * to->sets) * to->picture_bytes, ALIGN);
        if (s->count + to->each * to->sets > IG_BUFFERS || room < tables + images + MEMORY_LEFT + MENU_LEFT)
            continue;
        if (take(&to->tables, tables, 1) != 0)
            break;
        if (take(&to->images, images, 0) == 0) {
            uint8_t *cpu = (uint8_t *)(uintptr_t)(to->tables.at + to->fixed_room);
            __builtin_memset(cpu, 0, SLOTS_AT);
            ig_copy_shader((uint32_t *)(void *)(cpu + COPY_AT));
            ig_flush(to->tables.at + to->fixed_room, SLOTS_AT);
            to->held = 1;
            return 0;
        }
        give(&to->tables);
    }
    set(IG_FG_REFUSED, IG_FG_MEMORY);
    return -1;
}

static uint64_t history(void)
{
    return f.now.images.at + f.now.images_room;
}

static uint64_t picture(const store *s, uint32_t i)
{
    return s->images.at + s->images_room + (1 + (uint64_t)i) * s->picture_bytes;
}

static int fits(const store *s, const ig_surface *to)
{
    return s->held && s->width == to->width && s->height == to->height && to->count <= s->sets && to->count + s->each * s->sets <= IG_BUFFERS;
}

uint32_t ig_fg_expand(const ig_shared *b, const ig_inbox *in, const ig_surface *s, const ig_video_buffer *from, ig_video_buffer all[IG_BUFFERS])
{
    empty(&f.next);
    if (!in->settings.fg || in->stage == IG_FG_STAGE_OFF)
        return 0;
    f.calls = b->calls;
    f.more = in->calls;
    f.tsc_hz = b->tsc_hz;
    const store *use = &f.now;
    if (!fits(use, s)) {
        if (reserve(in, s, &f.next) != 0)
            return 0;
        use = &f.next;
    }
    uint32_t n = s->count;
    for (uint32_t i = 0; i < n; i++)
        all[i] = from[i];
    for (uint32_t i = 0; i < use->each * use->sets; i++, n++) {
        all[n] = from[0];
        all[n].data = picture(use, i);
    }
    return n;
}

static void try_again(void)
{
    f.most = IG_ADDED_MAX;
    f.no_room = 0;
    ig_governor_forgive(&f.governor);
}

void ig_fg_registered(uint64_t handle, const ig_surface *s, int expanded)
{
    ig_fg_stop();
    ig_governor_reset(&f.governor);
    ig_vblanks_reset(&f.vblanks);
    f.expanded = expanded > 0;
    if (f.handle != handle)
        f.sent_count = f.sent_added = 0, f.seen_count = f.told_count = 0;
    f.handle = handle;
    try_again();
    f.first = s ? s->count : 0;
    if (expanded <= 0) {
        empty(&f.next);
        retire(&f.now);
    } else if (f.next.held) {
        retire(&f.now);
        f.now = f.next;
        f.next = (store){0};
        f.pack = PACK_NONE;
    }
    if (expanded > 0)
        set(IG_FG_WAITING, IG_FG_NONE);
    else if (expanded < 0)
        set(IG_FG_REFUSED, IG_FG_BUFFERS);
}

static void set_rate(uint32_t hold)
{
    if (hold != f.hold)
        ((rate_fn)f.calls.flip_rate)((int32_t)f.handle, (int32_t)hold - 1);
    f.hold = hold;
}

void ig_fg_sent(uint64_t handle, uint32_t index, const ig_fg_frame *frame)
{
    if (handle != f.handle)
        return;
    uint32_t added = frame ? frame->added : 0, more = frame && !frame->paced ? added : 0;
    if (frame && frame->show != index && frame->show < IG_BUFFERS)
        __atomic_store_n(&f.owner[frame->show], index, __ATOMIC_RELAXED);
    for (uint32_t i = 0; i < added; i++)
        __atomic_store_n(&f.owner[frame->flips[i]], index, __ATOMIC_RELAXED);
    __atomic_store_n(&f.sent[f.sent_count % SENT], (uint8_t)(more + 1), __ATOMIC_RELAXED);
    __atomic_add_fetch(&f.sent_added, more, __ATOMIC_RELEASE);
    __atomic_store_n(&f.sent_count, f.sent_count + 1, __ATOMIC_RELEASE);
}

static uint32_t own_frames(uint32_t flips)
{
    uint32_t at = __atomic_load_n(&f.sent_count, __ATOMIC_ACQUIRE), frames = 0;
    for (uint32_t i = 1; flips && i <= SENT; i++) {
        uint32_t of = at >= i ? __atomic_load_n(&f.sent[(at - i) % SENT], __ATOMIC_RELAXED) : 1;
        if (flips < of)
            return frames;
        flips -= of;
        frames++;
    }
    return frames + flips;
}

int32_t ig_fg_pending(int32_t handle, int32_t pending)
{
    if (pending <= 0 || handle != (int32_t)f.handle || !__atomic_load_n(&f.sent_added, __ATOMIC_ACQUIRE))
        return pending;
    uint64_t v[16] = {0};
    if (f.calls.flip_status && ((status_fn)f.calls.flip_status)(handle, v) == 0 && (int32_t)(v[6] >> 32) > pending)
        pending = (int32_t)(v[6] >> 32);
    return (int32_t)own_frames((uint32_t)pending);
}

void ig_fg_status(int32_t handle, uint64_t *v)
{
    uint32_t added = __atomic_load_n(&f.sent_added, __ATOMIC_ACQUIRE);
    if (handle != (int32_t)f.handle || !added)
        return;
    uint32_t waiting = (uint32_t)(v[6] >> 32), frames = own_frames(waiting), shown = (uint32_t)v[7];
    uint64_t count = v[0] + (waiting > frames ? waiting - frames : 0);
    count = count > added ? count - added : 0;
    uint64_t told = __atomic_load_n(&f.told_count, __ATOMIC_RELAXED);
    if (v[0] >= __atomic_load_n(&f.seen_count, __ATOMIC_RELAXED) && count < told)
        count = told;
    __atomic_store_n(&f.seen_count, v[0], __ATOMIC_RELAXED);
    __atomic_store_n(&f.told_count, count, __ATOMIC_RELAXED);
    v[0] = count;
    v[6] = (uint64_t)frames << 32 | own_frames((uint32_t)v[6]);
    if (shown >= f.first && shown < IG_BUFFERS && shown < f.first + f.now.each * f.now.sets)
        v[7] = (v[7] & ~0xffffffffull) | __atomic_load_n(&f.owner[shown], __ATOMIC_RELAXED);
}

int32_t ig_fg_rate(int32_t handle, int32_t rate)
{
    uint32_t hold = (uint32_t)rate + 1;
    if (f.on && handle == (int32_t)f.handle && (hold != f.asked_hold || handle != f.asked_handle))
        __atomic_store_n(&f.asked_anew, 1, __ATOMIC_RELEASE);
    f.asked_handle = handle;
    f.asked_hold = hold;
    return f.on && handle == (int32_t)f.handle ? (int32_t)f.hold - 1 : rate;
}

static uint32_t own_hold(void)
{
    return f.asked_hold && f.asked_handle == (int32_t)f.handle ? f.asked_hold : 1;
}

void ig_fg_stop(void)
{
    if (!f.on)
        return;
    f.on = 0;
    f.times = 1;
    ig_pacer_forget(&f.pacer);
    ig_graph_restart(&f.graph);
    set_rate(own_hold());
    f.hold = 0;
    if (f.state == IG_FG_ON)
        set(IG_FG_WAITING, IG_FG_NONE);
}

static void lost(void)
{
    f.lost++;
    ig_graph_restart(&f.graph);
}

void ig_fg_unsent(void)
{
    f.last_used = f.used[f.slot] = f.last_issued;
    if (f.on)
        lost();
}

void ig_fg_room(int enough)
{
    if (enough) {
        f.no_room -= f.no_room > 0;
        return;
    }
    f.no_room += NO_ROOM_COST;
    if (f.no_room < NO_ROOM_MOST)
        return;
    f.no_room = 0;
    f.most = f.planned ? f.planned - 1 : 0;
}

void ig_fg_pause(void)
{
    ig_fg_stop();
    ig_governor_reset(&f.governor);
    ig_vblanks_reset(&f.vblanks);
    f.flips_at = 0;
}

static int idle(const ig_fg_input *in)
{
    return (int32_t)(in->done - f.last_used) >= 0;
}

static void ask(const ig_fg_input *in)
{
    f.token++;
    f.asked_at = in->now_us;
    f.model = in->settings->fg_model;
    f.pack = PACK_ASKED;
}

static void bad_pack(ig_fg_why why)
{
    f.pack = PACK_BAD;
    set(IG_FG_REFUSED, why);
}

static void open_pack(const ig_fg_input *in)
{
    if (!in->inbox->pack_bytes) {
        bad_pack(IG_FG_NO_PACK);
        return;
    }
    ig_lsfg *g = &f.graph;
    if (in->inbox->pack_bytes > IG_PACK_MAX || ig_graph_open(g, g_pack, in->inbox->pack_bytes, f.now.each) != 0 || g->pack->frame_w != f.now.width ||
        g->pack->frame_h != f.now.height || ig_graph_most_words(g, f.now.each) + TAIL_WORDS > SLOT_WORDS || !ig_graph_reach(g, f.now.tables.at)) {
        bad_pack(IG_FG_BAD_PACK);
        return;
    }
    if (g->fixed_bytes > f.now.fixed_room || g->images_bytes > f.now.images_room) {
        bad_pack(IG_FG_NEXT_START);
        return;
    }
    f.pack = PACK_ZERO;
    f.zeroed = 0;
    set(IG_FG_WAITING, IG_FG_NONE);
}

static void zero_some(void)
{
    uint64_t end = up(f.graph.images_bytes, 64), stop = f.zeroed + ZERO_BYTES < end ? f.zeroed + ZERO_BYTES : end;
    for (uint64_t at = f.zeroed; at < stop; at += 8)
        __asm__ volatile("movnti %1, (%0)" : : "r"(f.now.images.at + at), "r"(0ull) : "memory");
    __asm__ volatile("sfence" : : : "memory");
    f.zeroed = stop;
    if (stop < end)
        return;
    if (ig_graph_place(&f.graph, (uint8_t *)(uintptr_t)f.now.tables.at, f.now.tables.at, f.now.images.at) != 0) {
        bad_pack(IG_FG_BAD_PACK);
        return;
    }
    ig_flush(f.now.tables.at, f.graph.fixed_bytes);
    f.pack = PACK_READY;
}

static int pack_ready(const ig_fg_input *in)
{
    if (f.pack == PACK_NONE || in->settings->fg_model != f.model) {
        ig_fg_stop();
        if (idle(in)) {
            ask(in);
            set(IG_FG_WAITING, IG_FG_NONE);
        }
    } else if (f.pack == PACK_ASKED && in->inbox->pack_token == f.token) {
        open_pack(in);
    } else if (f.pack == PACK_ZERO) {
        zero_some();
    } else if (f.pack == PACK_BAD && f.why == IG_FG_NO_PACK && in->now_us > f.asked_at + ASK_AGAIN_US) {
        ask(in);
    }
    return f.pack == PACK_READY;
}

static void look(uint64_t now)
{
    uint64_t v[16] = {0};
    if (now >= f.look_at && now < f.look_at + LOOK_US)
        return;
    f.look_at = now;
    if (f.more.resolution_status && ((status_fn)f.more.resolution_status)((int32_t)f.handle, v) == 0)
        f.code = (uint32_t)v[2];
    v[0] = 0;
    if (((status_fn)f.calls.flip_status)((int32_t)f.handle, v) != 0)
        return;
    uint64_t flips = v[0];
    v[0] = 0;
    if (((status_fn)f.more.vblank_status)((int32_t)f.handle, v) == 0)
        ig_vblanks_add(&f.vblanks, now, v[0], flips, f.code);
    uint64_t span = now - f.flips_at;
    f.shown_x10 = f.flips_at && flips >= f.flips && span && span < 3 * LOOK_US ? (uint32_t)(((flips - f.flips) * 10000000u + span / 2) / span) : 0;
    f.flips = flips;
    f.flips_at = now;
}

static uint32_t marker(void *ctx)
{
    (void)ctx;
    ig_flush(f.marker, 4);
    return *(volatile uint32_t *)(uintptr_t)f.marker;
}

static int32_t submit(void *ctx, const ig_job *job, uint32_t index)
{
    (void)ctx;
    uint8_t *flips = __atomic_load_n(&f.sent_count, __ATOMIC_ACQUIRE) - job->sent <= SENT ? &f.sent[job->sent % SENT] : NULL;
    __atomic_add_fetch(&f.sent_added, 1, __ATOMIC_ACQ_REL);
    if (flips)
        __atomic_add_fetch(flips, 1, __ATOMIC_ACQ_REL);
    int32_t rc = ((submit_fn)f.more.submit_flip)((int32_t)job->handle, (int32_t)index, (int32_t)job->mode, (int64_t)job->arg);
    if (rc != 0) {
        __atomic_sub_fetch(&f.sent_added, 1, __ATOMIC_ACQ_REL);
        if (flips)
            __atomic_sub_fetch(flips, 1, __ATOMIC_ACQ_REL);
    }
    return rc;
}

static uint32_t pending(void *ctx, const ig_job *job)
{
    (void)ctx;
    uint64_t v[16] = {0};
    if (((status_fn)f.calls.flip_status)((int32_t)job->handle, v) != 0)
        return 0;
    return (uint32_t)(v[6] >> 32) > (uint32_t)v[6];
}

uint64_t ig_fg_pace(uint64_t now)
{
    ig_pacer_ops ops;
    ops.ctx = NULL;
    ops.marker = marker;
    ops.flip = submit;
    ops.pending = pending;
    return ig_pacer_step(&f.pacer, now, &ops);
}

static void *pace_thread(void *arg)
{
    for (;;) {
        uint64_t next = ig_fg_pace(ig_now_us(f.tsc_hz));
        for (uint64_t now = ig_now_us(f.tsc_hz); now < next; now = ig_now_us(f.tsc_hz)) {
            uint64_t left = next - now;
            if (!f.pacer.exact) {
                ((sleep_fn)f.more.sleep_us)(!f.on ? NAP_OFF_US : left < NAP_ON_US ? (uint32_t)left : NAP_ON_US);
                break;
            }
            if (left > SPIN_US + 200)
                ((sleep_fn)f.more.sleep_us)(left - SPIN_US > NAP_MAX_US ? NAP_MAX_US : (uint32_t)(left - SPIN_US));
            else
                __asm__ volatile("pause");
        }
    }
    return arg;
}

static int may_pace(void)
{
    if (f.thread)
        return !__atomic_load_n(&f.pacer.failed, __ATOMIC_RELAXED);
    if (f.thread_failed || !f.more.submit_flip || !f.more.thread_create || !f.more.sleep_us)
        return 0;
    void *made = NULL;
    if (((create_fn)f.more.thread_create)(&made, NULL, pace_thread, NULL, "ingame") != 0 || !made) {
        f.thread_failed = 1;
        return 0;
    }
    f.thread = made;
    return 1;
}

static uint32_t target_fps(const ig_settings *s)
{
    static const uint8_t fps[IG_TARGET_COUNT] = {0, 60, 90, 120};
    return fps[s->fg_target];
}

static int open_slot(const ig_fg_input *in, ig_fg_frame *out)
{
    uint32_t next = (f.slot + 1) % SLOTS;
    if ((int32_t)(in->done - f.used[next]) < 0 || in->issued - in->done >= SLOTS)
        return 0;
    f.slot = next;
    out->words = (ig_words){.word = (uint32_t *)(uintptr_t)(f.now.tables.at + f.now.fixed_room + SLOTS_AT + (uint64_t)next * SLOT_WORDS * 4), .max = SLOT_WORDS};
    return 1;
}

static void barrier(ig_words *w)
{
    ig_emit_barrier(w, f.now.tables.at + f.now.fixed_room + FENCE_AT, ++f.fence);
}

static void copy(ig_words *w, const ig_image *from, const ig_image *to)
{
    ig_emit_copy(w, from, to, f.now.tables.at + f.now.fixed_room + COPY_AT);
    barrier(w);
}

static int generate(const ig_fg_input *in, ig_fg_frame *out, uint32_t added)
{
    ig_lsfg *g = &f.graph;
    uint8_t *cpu = (uint8_t *)(uintptr_t)f.now.tables.at;
    ig_image newer = ig_surface_image(in->surface, in->surface->address[in->index]), older = ig_surface_image(in->surface, history());
    float phase[IG_ADDED_MAX];
    uint32_t at = f.turn % f.now.sets * f.now.each;
    f.turn++;
    for (uint32_t i = 0; i < added; i++) {
        phase[i] = (float)(i + 1) / (float)(added + 1);
        out->picture[i] = ig_surface_image(in->surface, picture(&f.now, at + i));
        out->flips[i] = f.first + at + i;
    }
    ig_graph_io io = {&newer, &older, &out->picture[0], out->picture, phase, added};
    uint32_t passes = ig_graph_frame(g, cpu, f.now.tables.at, &io);
    if (!passes)
        return 0;
    ig_flush(f.now.tables.at + g->ring_at + (uint64_t)g->place * g->ring_step, g->ring_step);
    for (uint32_t i = 0; i < passes; i++)
        if (ig_graph_emit(g, f.now.tables.at, i, &out->words) != 0)
            return 0;
    barrier(&out->words);
    if (g->uses[IGP_OLDER])
        copy(&out->words, &newer, &older);
    out->pictures = g->frame_count;
    return 1;
}

static int staged(const ig_fg_input *in, ig_fg_frame *out)
{
    uint32_t stage = in->inbox->stage;
    if (stage == IG_FG_STAGE_BUFFERS || (stage == IG_FG_STAGE_GENERATE && !pack_ready(in)))
        return 0;
    if (!open_slot(in, out)) {
        lost();
        return 0;
    }
    set(IG_FG_ON, IG_FG_NONE);
    if (stage == IG_FG_STAGE_GENERATE)
        return generate(in, out, 1);
    barrier(&out->words);
    if (stage == IG_FG_STAGE_COPY) {
        uint32_t i = f.turn++ % (f.now.sets * f.now.each);
        ig_image from = ig_surface_image(in->surface, in->surface->address[in->index]);
        out->picture[0] = ig_surface_image(in->surface, picture(&f.now, i));
        copy(&out->words, &from, &out->picture[0]);
        out->pictures = 1;
        out->show = f.first + i;
    }
    return 1;
}

int ig_fg_begin(const ig_fg_input *in, ig_fg_frame *out)
{
    __builtin_memset(out, 0, sizeof(*out));
    out->show = in->index;
    f.marker = in->marker;
    if (f.old.held && (f.old_frames ? !--f.old_frames : 1) && (int32_t)(in->done - f.old_used) >= 0)
        empty(&f.old);
    f.last_issued = in->issued;
    if (!in->settings->fg) {
        ig_fg_stop();
        set(IG_FG_OFF, IG_FG_NONE);
        return 0;
    }
    if (!f.expanded) {
        if (f.state != IG_FG_REFUSED)
            set(IG_FG_REFUSED, IG_FG_NEXT_START);
        return 0;
    }
    if (in->settings->fg_model != f.tried_model || in->settings->fg_target != f.tried_target || f.state == IG_FG_OFF) {
        try_again();
        f.tried_model = in->settings->fg_model;
        f.tried_target = in->settings->fg_target;
    }
    if (f.state == IG_FG_OFF) {
        set(IG_FG_WAITING, IG_FG_NONE);
        f.pack = f.pack == PACK_BAD ? PACK_NONE : f.pack;
    }
    look(in->now_us);
    if (in->inbox->stage)
        return staged(in, out);
    int ready = pack_ready(in);
    if (!f.most) {
        ig_fg_stop();
        set(IG_FG_REFUSED, IG_FG_COMMANDS);
        return 0;
    }
    uint32_t most = f.most < f.now.each ? f.most : f.now.each;
    ig_display display = f.vblanks.seen;
    if (__atomic_exchange_n(&f.asked_anew, 0, __ATOMIC_ACQ_REL)) {
        ig_fg_stop();
        ig_governor_reset(&f.governor);
    }
    f.governor.own_us = display.hz && own_hold() > 1 ? own_hold() * 1000000u / display.hz : 0;
    ig_plan plan = ig_governor_step(&f.governor, in->now_us, in->interval_us, display, target_fps(in->settings), ready ? most : 0);
    if (!ready || !plan.added) {
        ig_fg_stop();
        if (ready && f.governor.slow)
            set(IG_FG_REFUSED, IG_FG_SLOW);
        else if (ready && display.hz && ig_governor_steady(&f.governor))
            set(IG_FG_WAITING, IG_FG_DISPLAY);
        return 0;
    }
    if (display.vrr && !may_pace()) {
        ig_fg_stop();
        set(IG_FG_REFUSED, IG_FG_FLIPS);
        return 0;
    }
    if (!f.on)
        ig_graph_restart(&f.graph);
    f.on = 1;
    f.planned = plan.added;
    set_rate(plan.hold);
    if (!open_slot(in, out)) {
        lost();
        return 0;
    }
    if (!generate(in, out, plan.added)) {
        ig_fg_stop();
        bad_pack(IG_FG_BAD_PACK);
        return 0;
    }
    set(IG_FG_ON, IG_FG_NONE);
    out->added = out->pictures;
    out->paced = display.vrr && out->added;
    out->gap_us = plan.gap_us;
    f.times = out->added + 1;
    return 1;
}

uint64_t ig_fg_seal(ig_fg_frame *frame, uint32_t issued)
{
    if (frame->words.overflow)
        return 0;
    uint64_t at = (uint64_t)(uintptr_t)frame->words.word;
    ig_flush(at, (size_t)frame->words.count * 4);
    f.used[f.slot] = f.last_used = issued;
    f.now.touched = 1;
    return at;
}

int ig_fg_pass_on(ig_fg_frame *frame, uint32_t index, uint32_t issued, uint64_t mode, uint64_t arg)
{
    if (!frame->paced)
        return 0;
    ig_job job = {.mark = issued, .sent = f.sent_count, .count = frame->added, .gap_us = frame->gap_us, .handle = f.handle, .mode = mode, .arg = arg};
    for (uint32_t i = 1; i < frame->added; i++)
        job.index[i - 1] = frame->flips[i];
    job.index[frame->added - 1] = index;
    frame->paced = (uint32_t)ig_pacer_give(&f.pacer, &job);
    return (int)frame->paced;
}

void ig_fg_report(ig_outbox *out)
{
    out->fg_state = f.state;
    out->fg_why = f.why;
    out->fg_times = f.on ? f.times : 1;
    out->shown_x10 = f.shown_x10;
    out->display_hz = f.vblanks.seen.hz;
    out->vrr = f.vblanks.seen.vrr;
    out->pack_token = f.token;
    out->fg_flags = f.pack == PACK_ASKED ? IG_FG_ASKING : 0;
    out->pack_at = (uint64_t)(uintptr_t)g_pack;
    out->fg_mb = (uint32_t)((f.now.tables.bytes + f.now.images.bytes) >> 20);
    out->fg_lost = f.lost;
}

uint32_t ig_fg_shown_x10(void)
{
    return f.on ? f.shown_x10 : 0;
}
