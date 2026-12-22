#include "ig_core.h"
#include "ig_fg.h"
#include "ig_pad.h"
#include "ig_ui.h"

#define BLOCK_ALIGN 0x20000u
#define BLOCK_TYPE 12
#define BLOCK_PROT 0x33
#define MEMORY_LEFT (64ull << 20)
#define CODE_AT 0u
#define FENCE_AT 0x800u
#define MARKER_AT 0x900u
#define PIXELS_AT 0x1000u

#define STRIP_US 100000u
#define PUBLISH_US 250000u
#define SENSOR_US 5000000u
#define DAEMON_US 10000000u
#define MEMORY_US 2000000u
#define GPU_US 3000000u
#define MENU_FLIP_US 500000u
#define QUIET_FLIPS 120u
#define LATE_FLIPS 300u
#define NO_ROOM_FLIPS 60u
#define FLIP_WORDS 256
#define HELD_MAX 4096u
#define LOCK_TRIES 20000
#define PIXELS_PER_FLIP 200000u
#define INLINE_WORDS 192

enum { STRIP, MENU, LAYERS };

typedef struct {
    uint64_t at[2];
    uint32_t room;
    uint32_t w;
    uint32_t h;
    uint32_t next_w;
    uint32_t next_h;
    uint32_t used[2];
    uint32_t front;
    uint32_t valid;
    uint32_t busy;
    uint32_t row;
    uint32_t dirty;
    uint64_t drawn_us;
    ig_view view;
} layer;

typedef uint64_t (*flip_fn)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
typedef uint64_t (*register_fn)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
typedef int32_t (*pad_read_fn)(int32_t, void *, int32_t);
typedef int32_t (*flexible_fn)(void **, uint64_t, int32_t, int32_t);
typedef int32_t (*rate_fn)(int32_t, int32_t);
typedef int32_t (*pending_fn)(int32_t);
typedef int32_t (*status_fn)(int32_t, uint64_t *);
typedef int32_t (*pad_state_fn)(int32_t, void *);
typedef uint32_t *(*nop_fn)(void *, uint32_t);
typedef int32_t (*alloc_fn)(int64_t, int64_t, uint64_t, uint64_t, int32_t, int64_t *);
typedef int32_t (*map_fn)(void **, uint64_t, int32_t, int32_t, int64_t, uint64_t);
typedef int32_t (*release_fn)(int64_t, uint64_t);
typedef uint64_t (*size_fn)(void);
typedef int32_t (*avail_fn)(int64_t, int64_t, uint64_t, int64_t *, uint64_t *);

ig_shared ig_block;

static struct {
    ig_state state;
    ig_why why;
    ig_settings settings;
    ig_sensors sensors;
    uint32_t revision;
    uint32_t inbox_seen;
    uint32_t enabled;
    uint32_t language;
    uint64_t inbox_us;
    uint64_t memory_us;
    uint64_t publish_us;
    uint64_t gpu_us;
    uint64_t flip_us;
    uint32_t publish;
    uint32_t quiet;
    uint32_t flips;
    uint32_t pad_reads;
    uint32_t drawn;
    uint32_t cost_us;
    uint32_t issued;
    uint32_t no_room;
    uint32_t skipped;
    uint32_t missed;
    uint32_t done;
    int32_t free_mb;
    uint32_t menu_open;
    uint32_t flip_lock;
    uint32_t pad_lock;
    uint32_t new_buffers;
    uint64_t handle;
    uint64_t gpu;
    uint64_t gpu_bytes;
    uint64_t format;
    ig_menu menu;
    ig_surface surface;
    ig_stats stats;
    ig_pads pads;
    layer layers[LAYERS];
    ig_words words;
    uint32_t word[INLINE_WORDS];
    ig_inbox inbox;
    ig_fg_frame frame;
    ig_font font;
} g;

static int try_lock(uint32_t *lock)
{
    return !__atomic_exchange_n(lock, 1, __ATOMIC_ACQUIRE);
}

static int wait_lock(uint32_t *lock)
{
    for (int i = 0; i < LOCK_TRIES; i++) {
        if (try_lock(lock))
            return 1;
        __asm__ volatile("pause");
    }
    return 0;
}

static void unlock(uint32_t *lock)
{
    __atomic_store_n(lock, 0, __ATOMIC_RELEASE);
}

static void redraw(int i)
{
    __atomic_store_n(&g.layers[i].dirty, 1, __ATOMIC_RELEASE);
}

static void redraw_all(void)
{
    redraw(STRIP);
    redraw(MENU);
}

static void refuse(ig_why why)
{
    g.state = IG_REFUSED;
    g.why = why;
    ig_fg_stop();
    g.publish = 1;
}

static int enabled(uint64_t now)
{
    return g.enabled && now < g.inbox_us + DAEMON_US;
}

static void take_inbox(uint64_t now)
{
    if (ig_block.inbox.seq == g.inbox_seen)
        return;
    ig_inbox in = *(const volatile ig_inbox *)&ig_block.inbox;
    if (!ig_inbox_ok(&in) || !try_lock(&g.pad_lock))
        return;
    g.inbox_seen = in.seq;
    g.inbox = in;
    g.enabled = in.enabled;
    g.sensors = in.sensors;
    g.inbox_us = now;
    if (g.language != in.language) {
        g.language = in.language;
        redraw_all();
    }
    if (in.revision > g.revision) {
        g.revision = in.revision;
        g.settings = in.settings;
        ig_settings_fix(&g.settings);
        redraw_all();
    }
    g.publish = 1;
    unlock(&g.pad_lock);
}

static void publish(uint64_t now)
{
    if ((!g.publish && now < g.publish_us + PUBLISH_US) || !try_lock(&g.pad_lock))
        return;
    g.publish = 0;
    g.publish_us = now;
    ig_outbox out = {
        .seq = ig_block.outbox.seq + 1,
        .state = !enabled(now) ? IG_DISABLED : g.state == IG_READY && g.quiet ? IG_QUIET : g.state,
        .why = g.why,
        .revision = g.revision,
        .settings = g.settings,
        .menu_open = g.menu_open,
        .inbox_seen = g.inbox_seen,
        .fps_x10 = g.stats.fps_x10,
        .low1_x10 = g.stats.low1_x10,
        .width = g.surface.width,
        .height = g.surface.height,
        .format = g.format,
        .buffers = g.surface.count,
        .free_mb = g.free_mb > 0 ? (uint32_t)g.free_mb : 0,
        .flips = g.flips,
        .pad_reads = g.pad_reads,
        .drawn = g.drawn,
        .cost_us = g.cost_us,
        .skipped = g.skipped,
    };
    ig_fg_report(&out);
    unlock(&g.pad_lock);
    if (!out.seq)
        out.seq = 1;
    out.sum = ig_sum(&out, offsetof(ig_outbox, sum));
    *(volatile ig_outbox *)&ig_block.outbox = out;
    g.cost_us = 0;
}

static int64_t direct_end(void)
{
    return (int64_t)((size_fn)ig_block.calls.direct_size)();
}

static void *flexible(uint64_t bytes)
{
    void *map = NULL;
    if (!ig_block.calls.map_flexible || ((flexible_fn)ig_block.calls.map_flexible)(&map, bytes + BLOCK_ALIGN, BLOCK_PROT, 0) != 0 || !map)
        return NULL;
    return (void *)(((uintptr_t)map + BLOCK_ALIGN - 1) & ~(uintptr_t)(BLOCK_ALIGN - 1));
}

static void *direct(uint64_t bytes)
{
    const ig_calls *k = &ig_block.calls;
    int64_t at = 0, phys = 0;
    uint64_t room = 0;
    void *map = NULL;
    if (((avail_fn)k->avail_direct)(0, direct_end(), BLOCK_ALIGN, &at, &room) != 0 || room < bytes + MEMORY_LEFT)
        return NULL;
    if (((alloc_fn)k->alloc_direct)(0, direct_end(), bytes, BLOCK_ALIGN, BLOCK_TYPE, &phys) != 0)
        return NULL;
    if (((map_fn)k->map_direct)(&map, bytes, BLOCK_PROT, 0, phys, BLOCK_ALIGN) == 0 && map)
        return map;
    ((release_fn)k->release_direct)(phys, bytes);
    return NULL;
}

static int take_memory(void)
{
    uint32_t sw, sh, mw, mh, h = g.surface.height;
    ig_strip_box(g.surface.width, h, IG_SIZE_MAX, &sw, &sh);
    ig_menu_box(h, &mw, &mh);
    uint64_t strip = ((uint64_t)sw * sh * 4 + 0xfff) & ~0xfffull, menu = ((uint64_t)mw * mh * 4 + 0xfff) & ~0xfffull;
    uint64_t want = (PIXELS_AT + 2 * strip + 2 * menu + BLOCK_ALIGN - 1) & ~(uint64_t)(BLOCK_ALIGN - 1);
    if (g.gpu)
        return want <= g.gpu_bytes ? 0 : -1;
    void *map = flexible(want);
    if (!map)
        map = direct(want);
    if (!map)
        return -1;
    g.gpu = (uint64_t)(uintptr_t)map;
    g.gpu_bytes = want;
    __builtin_memset(map, 0, PIXELS_AT);
    ig_shader((uint32_t *)map);
    ig_flush(g.gpu, PIXELS_AT);
    g.layers[STRIP].room = (uint32_t)(strip / 4);
    g.layers[MENU].room = (uint32_t)(menu / 4);
    uint64_t p = g.gpu + PIXELS_AT;
    for (int i = 0; i < LAYERS; i++)
        for (int s = 0; s < 2; s++) {
            g.layers[i].at[s] = p;
            p += (uint64_t)g.layers[i].room * 4;
        }
    return 0;
}

static int expand(uint64_t start, uint64_t buffers, uint64_t count, uint64_t attribute, ig_surface *next, ig_video_buffer *all)
{
    ig_inbox in = *(const volatile ig_inbox *)&ig_block.inbox;
    if (!ig_inbox_ok(&in) || !buffers || !attribute || (uint32_t)start || !wait_lock(&g.flip_lock))
        return 0;
    uint32_t n = 0;
    if (g.why != IG_WHY_GPU && g.why != IG_WHY_COMMANDS && !ig_surface_read(next, (const ig_video_buffer *)(uintptr_t)buffers, (uint32_t)count, (const ig_video_attribute *)(uintptr_t)attribute))
        n = ig_fg_expand(&ig_block, &in, next, (const ig_video_buffer *)(uintptr_t)buffers, all);
    unlock(&g.flip_lock);
    return (int)n;
}

uint64_t ig_hook_register(uint64_t handle, uint64_t set, uint64_t start, uint64_t buffers, uint64_t count, uint64_t attribute, uint64_t category,
                          uint64_t option)
{
    register_fn real = (register_fn)ig_block.calls.register_buffers;
    ig_video_buffer all[IG_BUFFERS];
    ig_surface next = {0};
    int n = expand(start, buffers, count, attribute, &next, all), more = n > 0;
    uint64_t rc = n > 0 ? real(handle, set, start, (uint64_t)(uintptr_t)all, (uint64_t)n, attribute, category, option) : 0;
    if (n <= 0 || (int32_t)rc < 0) {
        more = n > 0 ? -1 : 0;
        rc = real(handle, set, start, buffers, count, attribute, category, option);
    }
    if ((int32_t)rc < 0 || !buffers || !attribute)
        return rc;
    if (!wait_lock(&g.flip_lock)) {
        __atomic_store_n(&g.missed, 1, __ATOMIC_RELEASE);
        return rc;
    }
    if (g.why != IG_WHY_GPU && g.why != IG_WHY_COMMANDS) {
        ig_why why = (uint32_t)start ? IG_WHY_LAYOUT
                                     : ig_surface_read(&next, (const ig_video_buffer *)(uintptr_t)buffers, (uint32_t)count,
                                                       (const ig_video_attribute *)(uintptr_t)attribute);
        ig_fg_registered((uint32_t)handle, &next, more);
        g.format = ((const ig_video_attribute *)(uintptr_t)attribute)->format;
        g.handle = (uint32_t)handle;
        for (int i = 0; i < LAYERS; i++)
            g.layers[i].valid = g.layers[i].busy = 0;
        redraw_all();
        if (why) {
            g.surface.count = 0;
            refuse(why);
        } else {
            g.surface = next;
            g.new_buffers = 1;
            g.missed = 0;
            g.state = IG_READY;
            g.why = IG_WHY_NONE;
            g.publish = 1;
        }
    }
    unlock(&g.flip_lock);
    return rc;
}

static void draw_layer(int i, uint64_t now, uint32_t *budget)
{
    layer *l = &g.layers[i];
    uint32_t back = l->front ^ 1u;
    if (!l->busy) {
        int due = __atomic_load_n(&l->dirty, __ATOMIC_ACQUIRE) || !l->valid || (i == STRIP && now >= l->drawn_us + STRIP_US);
        if (!due || (int32_t)(g.done - l->used[back]) < 0)
            return;
        __atomic_exchange_n(&l->dirty, 0, __ATOMIC_ACQ_REL);
        l->busy = 1;
        l->row = 0;
        l->drawn_us = now;
        ig_view *v = &l->view;
        v->settings = g.settings;
        v->sensors = g.sensors;
        v->fps_x10 = g.stats.fps_x10;
        v->low1_x10 = g.stats.low1_x10;
        v->shown_x10 = ig_fg_shown_x10();
        v->free_mb = g.free_mb;
        v->language = g.language;
        v->menu = g.menu;
        v->graph_head = g.stats.graph_head;
        for (int k = 0; k < IG_GRAPH_FRAMES; k++)
            v->graph[k] = g.stats.graph[k];
        if (now >= g.inbox_us + SENSOR_US)
            v->sensors = (ig_sensors){-1, -1, -1, -1, -1, -1};
        if (i == STRIP)
            ig_strip_box(g.surface.width, g.surface.height, v->settings.size, &l->next_w, &l->next_h);
        else
            ig_menu_box(g.surface.height, &l->next_w, &l->next_h);
        if (l->next_w * l->next_h > l->room) {
            refuse(IG_WHY_SIZE);
            return;
        }
    }
    uint32_t rows = *budget / l->next_w, end = l->row + rows;
    if (!rows)
        return;
    end = end > l->next_h ? l->next_h : end;
    ig_canvas c = {(uint32_t *)(uintptr_t)l->at[back], (int)l->next_w, (int)l->next_h, (int)l->row, (int)end};
    if (i == STRIP)
        ig_draw_strip(&g.font, &c, &l->view, g.surface.height);
    else
        ig_draw_menu(&g.font, &c, &l->view);
    uint32_t *from = c.px + (size_t)l->row * l->next_w;
    size_t count = (size_t)(end - l->row) * l->next_w;
    ig_convert(from, count, g.surface.color);
    ig_flush((uint64_t)(uintptr_t)from, count * 4);
    *budget -= (uint32_t)count;
    l->row = end;
    if (end == l->next_h) {
        l->front = back;
        l->w = l->next_w;
        l->h = l->next_h;
        l->busy = 0;
        l->valid = 1;
    }
}

static int put_words(ig_command_buffer *cb, uint32_t flips)
{
    if (!cb || !cb->bottom)
        return -1;
    if (g.words.overflow || cb->bottom > cb->up || cb->up > cb->down)
        return -1;
    uint32_t count = g.words.count, held = cb->held < HELD_MAX ? cb->held : 0, *at = NULL;
    if (cb->down - cb->up >= (int64_t)count + 1 + FLIP_WORDS * (int64_t)flips + held)
        at = ((nop_fn)ig_block.calls.cb_nop)(cb, count);
    if (!at)
        return 1;
    int64_t moved = cb->up - at;
    if (moved != count && moved != (int64_t)count + 1)
        return -1;
    for (uint32_t i = 0; i < count; i++)
        at[i] = g.words.word[i];
    if (moved != count)
        at[count] = 0xffff1000u;
    return 0;
}

static void overlays(ig_words *w, const ig_image *to, const uint32_t *show, uint32_t next)
{
    for (int i = 0; i < LAYERS; i++) {
        layer *l = &g.layers[i];
        if (!show[i] || !l->valid)
            continue;
        uint32_t x = i == MENU ? 64 * g.surface.height / 1080 : 0;
        uint32_t y = i == MENU ? (g.surface.height - l->h) / 2 : g.settings.position == IG_TOP ? 0 : g.surface.height - l->h;
        ig_emit_overlay(w, to, g.gpu + CODE_AT, l->at[l->front], x, y, l->w, l->h);
        l->used[l->front] = next;
    }
}

static int draw(ig_command_buffer *cb, uint32_t index, uint64_t now, uint32_t interval)
{
    uint32_t show[LAYERS] = {g.settings.hud && g.settings.readings, g.menu_open}, budget = PIXELS_PER_FLIP;
    ig_flush(g.gpu + MARKER_AT, 4);
    uint32_t done = *(volatile uint32_t *)(uintptr_t)(g.gpu + MARKER_AT);
    if (done != g.done || g.issued == done)
        g.gpu_us = now;
    g.done = done;
    if (now >= g.gpu_us + GPU_US) {
        refuse(IG_WHY_GPU);
        return 0;
    }
    if (g.settings.readings & (1u << IG_R_MEMORY) && now >= g.memory_us + MEMORY_US) {
        int64_t at = 0;
        uint64_t room = 0;
        g.memory_us = now;
        int rc = ((avail_fn)ig_block.calls.avail_direct)(0, direct_end(), BLOCK_ALIGN, &at, &room);
        g.free_mb = rc == 0 ? (int32_t)(room >> 20) : -1;
    }
    for (int i = LAYERS - 1; i >= 0; i--)
        if (show[i])
            draw_layer(i, now, &budget);
    if (g.state != IG_READY)
        return 0;
    uint32_t next = g.issued + 1;
    ig_fg_input in = {now, interval, index, g.issued, g.done, g.gpu + MARKER_AT, &g.settings, &g.inbox, &g.surface};
    int generated = ig_fg_begin(&in, &g.frame), any = 0;
    for (int i = 0; i < LAYERS; i++)
        any |= show[i] && g.layers[i].valid;
    ig_image screen = ig_surface_image(&g.surface, g.surface.address[index]);
    g.words = (ig_words){.word = g.word, .max = INLINE_WORDS};
    int rc = 1;
    if (generated) {
        for (uint32_t i = 0; i < g.frame.pictures; i++)
            overlays(&g.frame.words, &g.frame.picture[i], show, next);
        overlays(&g.frame.words, &screen, show, next);
        ig_emit_done(&g.frame.words, g.gpu + MARKER_AT, next);
        ig_emit_call(&g.words, ig_fg_seal(&g.frame, next), g.frame.words.count);
        if (!g.frame.words.overflow)
            rc = put_words(cb, 1 + g.frame.added);
        ig_fg_room(rc == 0);
        if (rc == 0)
            g.no_room = 0;
        if (rc > 0) {
            ig_fg_unsent();
            generated = 0;
            g.words = (ig_words){.word = g.word, .max = INLINE_WORDS};
        }
    }
    if (rc > 0 && !any)
        return 0;
    if (rc > 0) {
        ig_emit_barrier(&g.words, g.gpu + FENCE_AT, next);
        overlays(&g.words, &screen, show, next);
        ig_emit_done(&g.words, g.gpu + MARKER_AT, next);
        rc = put_words(cb, 1);
        g.skipped += rc > 0;
        g.no_room = rc > 0 ? g.no_room + 1 : 0;
        if (g.no_room >= NO_ROOM_FLIPS)
            rc = -1;
    }
    if (rc < 0)
        refuse(IG_WHY_COMMANDS);
    if (rc) {
        ig_fg_unsent();
        return 0;
    }
    g.issued = next;
    g.drawn++;
    return generated;
}

static int on_flip(uint64_t dcb, uint64_t handle, uint64_t index)
{
    uint64_t now = ig_now_us(ig_block.tsc_hz);
    uint32_t gap = ig_stats_flip(&g.stats, now);
    int generated = 0;
    g.flips++;
    take_inbox(now);
    __atomic_store_n(&g.flip_us, now, __ATOMIC_RELAXED);
    if (gap >= IG_PAUSE_US) {
        g.quiet = QUIET_FLIPS;
        g.gpu_us = g.inbox_us = now;
        g.memory_us = g.publish_us = 0;
        g.layers[STRIP].drawn_us = g.layers[MENU].drawn_us = 0;
        g.menu_open = 0;
        if (wait_lock(&g.pad_lock)) {
            ig_pad_forget(&g.pads);
            unlock(&g.pad_lock);
        }
    }
    if (g.state == IG_WAITING && g.flips > LATE_FLIPS)
        refuse(IG_WHY_LATE);
    if (g.missed && g.state == IG_READY)
        refuse(IG_WHY_LAYOUT);
    int ours = (uint32_t)handle == g.handle && (uint32_t)index < g.surface.count;
    if (g.state == IG_READY && ours && g.quiet) {
        g.quiet--;
        g.gpu_us = now;
        ig_fg_pause();
    } else if (g.state == IG_READY && ours && enabled(now) && g.new_buffers && take_memory() != 0) {
        g.surface.count = 0;
        refuse(IG_WHY_MEMORY);
    } else if (g.state == IG_READY && ours && enabled(now)) {
        g.new_buffers = 0;
        generated = draw((ig_command_buffer *)(uintptr_t)dcb, (uint32_t)index, now, gap);
    } else {
        ig_fg_pause();
    }
    publish(now);
    uint32_t cost = (uint32_t)(ig_now_us(ig_block.tsc_hz) - now);
    if (cost > g.cost_us)
        g.cost_us = cost;
    return generated;
}

uint64_t ig_hook_flip(uint64_t dcb, uint64_t handle, uint64_t index, uint64_t mode, uint64_t arg, uint64_t rest)
{
    flip_fn real = (flip_fn)ig_block.calls.flip;
    if (!try_lock(&g.flip_lock))
        return real(dcb, handle, index, mode, arg, rest);
    uint32_t before[IG_ADDED_MAX], count = 0;
    uint64_t show = index;
    int generated = on_flip(dcb, handle, index);
    if (generated) {
        show = g.frame.show;
        if (ig_fg_pass_on(&g.frame, (uint32_t)index, g.issued, mode, arg))
            show = g.frame.flips[0];
        else
            for (; count < g.frame.added; count++)
                before[count] = g.frame.flips[count];
    }
    for (uint32_t i = 0; i < count; i++)
        real(dcb, handle, before[i], mode, arg, rest);
    uint64_t rc = real(dcb, handle, show, mode, arg, rest);
    ig_fg_sent(handle, (uint32_t)index, generated ? &g.frame : NULL);
    unlock(&g.flip_lock);
    return rc;
}

static void on_pad(int32_t handle, uint8_t *data, uint64_t now)
{
    uint64_t flip = __atomic_load_n(&g.flip_us, __ATOMIC_RELAXED);
    int live = g.state == IG_READY && enabled(now) && !g.quiet && now + MENU_FLIP_US > flip && now < flip + MENU_FLIP_US;
    if (!live)
        ig_pad_forget(&g.pads);
    uint32_t was = g.pads.open, keys = ig_pad_sample(&g.pads, handle, data, now, g.settings.shortcut, g.settings.hold_ms, live);
    if (keys) {
        uint32_t did = ig_menu_key(&g.menu, &g.settings, keys);
        if (did & IG_MENU_CLOSE)
            g.pads.open = 0;
        if (did & IG_MENU_CHANGED) {
            g.revision++;
            g.publish = 1;
            redraw(STRIP);
        }
        if (did)
            redraw(MENU);
    }
    if (g.pads.open != was) {
        g.publish = 1;
        if (g.pads.open) {
            g.menu = (ig_menu){0};
            g.layers[MENU].valid = 0;
        }
        redraw(MENU);
    }
    g.menu_open = g.pads.open;
}

static void on_pads(int32_t handle, uint8_t *data, int32_t count)
{
    uint64_t now = ig_now_us(ig_block.tsc_hz);
    if (!wait_lock(&g.pad_lock)) {
        for (int32_t i = 0; i < count && g.menu_open; i++)
            ig_pad_neutral(data + (size_t)i * IG_PAD_BYTES);
        return;
    }
    g.pad_reads++;
    for (int32_t i = 0; i < count; i++)
        on_pad(handle, data + (size_t)i * IG_PAD_BYTES, now);
    unlock(&g.pad_lock);
}

int32_t ig_hook_pad_read(int32_t handle, void *data, int32_t count)
{
    int32_t got = ((pad_read_fn)ig_block.calls.pad_read)(handle, data, count);
    if (got > 0 && got <= count && data)
        on_pads(handle, data, got);
    return got;
}

int32_t ig_hook_flip_rate(int32_t handle, int32_t rate)
{
    return ((rate_fn)ig_block.calls.flip_rate)(handle, ig_fg_rate(handle, rate));
}

int32_t ig_hook_flip_pending(int32_t handle)
{
    return ig_fg_pending(handle, ((pending_fn)ig_block.calls.flip_pending)(handle));
}

int32_t ig_hook_flip_status(int32_t handle, uint64_t *status)
{
    int32_t rc = ((status_fn)ig_block.calls.flip_status)(handle, status);
    if (rc == 0 && status)
        ig_fg_status(handle, status);
    return rc;
}

int32_t ig_hook_pad_state(int32_t handle, void *data)
{
    int32_t rc = ((pad_state_fn)ig_block.calls.pad_state)(handle, data);
    if (rc == 0 && data)
        on_pads(handle, data, 1);
    return rc;
}
