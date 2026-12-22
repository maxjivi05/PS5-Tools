#ifndef PS5T_IG_ABI_H
#define PS5T_IG_ABI_H

#include <stddef.h>
#include <stdint.h>

#define IG_MAGIC 0x3147493554355350ull
#define IG_ABI 3u
#define IG_PAGE 0x4000u
#define IG_BUFFERS 16
#define IG_OFFERS 6
#define IG_PACK_MAX 0xc0000u

enum {
    IG_R_FPS,
    IG_R_GRAPH,
    IG_R_LOW1,
    IG_R_CPU,
    IG_R_CPU_TEMP,
    IG_R_SOC_TEMP,
    IG_R_GPU_CLOCK,
    IG_R_POWER,
    IG_R_FAN,
    IG_R_MEMORY,
    IG_R_COUNT
};

#define IG_R_ALL ((1u << IG_R_COUNT) - 1u)
#define IG_R_DEFAULT ((1u << IG_R_FPS) | (1u << IG_R_GRAPH) | (1u << IG_R_LOW1) | (1u << IG_R_CPU) | (1u << IG_R_CPU_TEMP) | (1u << IG_R_SOC_TEMP))

enum { IG_TOP, IG_BOTTOM };

enum { IG_KEYS_STICKS, IG_KEYS_SHOULDERS_STICK, IG_KEYS_SHOULDERS_TOUCH, IG_KEYS_COUNT };

enum { IG_MODEL_31_FAST, IG_MODEL_31, IG_MODEL_4, IG_MODEL_COUNT };

enum { IG_TARGET_DOUBLE, IG_TARGET_60, IG_TARGET_90, IG_TARGET_120, IG_TARGET_COUNT };

enum { IG_FG_STAGE_FULL, IG_FG_STAGE_BUFFERS, IG_FG_STAGE_JUMP, IG_FG_STAGE_COPY, IG_FG_STAGE_GENERATE, IG_FG_STAGE_OFF };

#define IG_FG_ASKING 1u

enum { IG_LANG_EN, IG_LANG_DE, IG_LANG_ES, IG_LANG_FR, IG_LANG_JA, IG_LANG_COUNT };

#define IG_OPACITY_MIN 20
#define IG_OPACITY_MAX 100
#define IG_OPACITY_STEP 10
#define IG_SIZE_MIN 80
#define IG_SIZE_MAX 150
#define IG_SIZE_STEP 10
#define IG_HOLD_MIN 500
#define IG_HOLD_MAX 2000
#define IG_HOLD_STEP 250

typedef struct {
    uint32_t hud;
    uint32_t readings;
    uint32_t position;
    uint32_t opacity;
    uint32_t size;
    uint32_t shortcut;
    uint32_t hold_ms;
    uint32_t fg;
    uint32_t fg_model;
    uint32_t fg_target;
} ig_settings;

typedef struct {
    int32_t cpu_pct;
    int32_t cpu_c;
    int32_t soc_c;
    int32_t gpu_mhz;
    int32_t power_w;
    int32_t fan_pct;
} ig_sensors;

typedef enum {
    IG_WAITING,
    IG_READY,
    IG_REFUSED,
    IG_QUIET,
    IG_DISABLED
} ig_state;

typedef enum {
    IG_WHY_NONE,
    IG_WHY_LATE,
    IG_WHY_FORMAT,
    IG_WHY_COMPRESSED,
    IG_WHY_LAYOUT,
    IG_WHY_SIZE,
    IG_WHY_MEMORY,
    IG_WHY_COMMANDS,
    IG_WHY_GPU,
    IG_WHY_OTHER_MOD,
    IG_WHY_NO_FLIP,
    IG_WHY_NO_PAD,
    IG_WHY_SYMBOLS,
    IG_WHY_ACCESS,
    IG_WHY_FIRMWARE,
    IG_WHY_COUNT
} ig_why;

typedef enum {
    IG_FG_OFF,
    IG_FG_WAITING,
    IG_FG_ON,
    IG_FG_REFUSED
} ig_fg_state;

typedef enum {
    IG_FG_NONE,
    IG_FG_NEXT_START,
    IG_FG_NO_PACK,
    IG_FG_BAD_PACK,
    IG_FG_MEMORY,
    IG_FG_BUFFERS,
    IG_FG_FUNCTIONS,
    IG_FG_DISPLAY,
    IG_FG_FLIPS,
    IG_FG_COMMANDS,
    IG_FG_SLOW,
    IG_FG_WHY_COUNT
} ig_fg_why;

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t images;
    uint32_t fixed;
} ig_offer;

typedef struct {
    uint64_t unmap;
    uint64_t vblank_status;
    uint64_t resolution_status;
    uint64_t submit_flip;
    uint64_t thread_create;
    uint64_t sleep_us;
} ig_fg_calls;

typedef struct {
    uint32_t seq;
    uint32_t enabled;
    uint32_t language;
    uint32_t revision;
    ig_settings settings;
    ig_sensors sensors;
    ig_fg_calls calls;
    ig_offer offers[IG_OFFERS];
    uint32_t stage;
    uint32_t pack_token;
    uint32_t pack_bytes;
    uint32_t sum;
} ig_inbox;

typedef struct {
    uint32_t seq;
    uint32_t state;
    uint32_t why;
    uint32_t revision;
    ig_settings settings;
    uint32_t menu_open;
    uint32_t inbox_seen;
    uint32_t fps_x10;
    uint32_t low1_x10;
    uint32_t width;
    uint32_t height;
    uint64_t format;
    uint32_t buffers;
    uint32_t free_mb;
    uint32_t flips;
    uint32_t pad_reads;
    uint32_t drawn;
    uint32_t cost_us;
    uint32_t skipped;
    uint32_t fg_state;
    uint32_t fg_why;
    uint32_t fg_times;
    uint32_t shown_x10;
    uint32_t display_hz;
    uint32_t vrr;
    uint32_t pack_token;
    uint32_t fg_mb;
    uint32_t fg_flags;
    uint64_t pack_at;
    uint32_t fg_lost;
    uint32_t sum;
} ig_outbox;

typedef struct {
    uint64_t flip;
    uint64_t register_buffers;
    uint64_t pad_read;
    uint64_t pad_state;
    uint64_t cb_nop;
    uint64_t alloc_direct;
    uint64_t map_direct;
    uint64_t release_direct;
    uint64_t avail_direct;
    uint64_t direct_size;
    uint64_t flip_rate;
    uint64_t flip_pending;
    uint64_t flip_status;
    uint64_t map_flexible;
} ig_calls;

typedef struct {
    uint64_t magic;
    uint32_t abi;
    uint32_t bytes;
    ig_calls calls;
    uint64_t tsc_hz;
    ig_inbox inbox;
    ig_outbox outbox;
} ig_shared;

typedef struct {
    uint64_t magic;
    uint32_t abi;
    uint32_t code_bytes;
    uint32_t data_at;
    uint32_t data_end;
    uint32_t shared_at;
    uint32_t flip_rate_at;
    uint32_t flip_at;
    uint32_t register_at;
    uint32_t pad_read_at;
    uint32_t pad_state_at;
    uint32_t flip_pending_at;
    uint32_t flip_status_at;
} ig_head;

_Static_assert(sizeof(ig_settings) == 40, "settings size");
_Static_assert(sizeof(ig_head) == 56, "image head size");
_Static_assert(offsetof(ig_shared, calls) == 16, "calls offset");
_Static_assert(sizeof(ig_inbox) == offsetof(ig_inbox, sum) + 4, "inbox padding");
_Static_assert(offsetof(ig_outbox, pack_at) == offsetof(ig_outbox, fg_flags) + 4, "outbox padding");
_Static_assert(sizeof(ig_outbox) == offsetof(ig_outbox, sum) + 4, "outbox end padding");

static inline uint32_t ig_sum(const void *data, size_t bytes)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < bytes; i++)
        h = (h ^ p[i]) * 16777619u;
    return h ? h : 1u;
}

static inline int ig_inbox_ok(const ig_inbox *b)
{
    return b->seq != 0 && b->sum == ig_sum(b, offsetof(ig_inbox, sum));
}

static inline int ig_outbox_ok(const ig_outbox *b)
{
    return b->seq != 0 && b->sum == ig_sum(b, offsetof(ig_outbox, sum));
}

static inline uint32_t ig_step(uint32_t v, uint32_t lo, uint32_t hi, uint32_t step)
{
    if (v < lo)
        return lo;
    if (v > hi)
        return hi;
    return lo + (v - lo + step / 2) / step * step;
}

static inline void ig_settings_defaults(ig_settings *s)
{
    *s = (ig_settings){.hud = 1, .readings = IG_R_DEFAULT, .position = IG_BOTTOM, .opacity = 80, .size = 100, .shortcut = IG_KEYS_STICKS, .hold_ms = 1000};
}

static inline void ig_settings_fix(ig_settings *s)
{
    s->hud = s->hud ? 1 : 0;
    s->readings &= IG_R_ALL;
    s->position = s->position == IG_TOP ? IG_TOP : IG_BOTTOM;
    s->opacity = ig_step(s->opacity, IG_OPACITY_MIN, IG_OPACITY_MAX, IG_OPACITY_STEP);
    s->size = ig_step(s->size, IG_SIZE_MIN, IG_SIZE_MAX, IG_SIZE_STEP);
    s->shortcut = s->shortcut < IG_KEYS_COUNT ? s->shortcut : IG_KEYS_STICKS;
    s->hold_ms = ig_step(s->hold_ms, IG_HOLD_MIN, IG_HOLD_MAX, IG_HOLD_STEP);
    s->fg = s->fg ? 1 : 0;
    s->fg_model = s->fg_model < IG_MODEL_COUNT ? s->fg_model : IG_MODEL_31_FAST;
    s->fg_target = s->fg_target < IG_TARGET_COUNT ? s->fg_target : IG_TARGET_DOUBLE;
}

static inline int ig_settings_same(const ig_settings *a, const ig_settings *b)
{
    return a->hud == b->hud && a->readings == b->readings && a->position == b->position && a->opacity == b->opacity && a->size == b->size &&
           a->shortcut == b->shortcut && a->hold_ms == b->hold_ms && a->fg == b->fg && a->fg_model == b->fg_model && a->fg_target == b->fg_target;
}

#endif
