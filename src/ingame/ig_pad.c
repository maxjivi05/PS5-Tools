#include "ig_pad.h"

#define REPEAT_FIRST_US 400000u
#define REPEAT_NEXT_US 110000u
#define PAD_IDLE_US 5000000u
#define TOUCHES_AT 0x34
#define NAV (IG_PAD_UP | IG_PAD_DOWN | IG_PAD_LEFT | IG_PAD_RIGHT)

uint32_t ig_pad_combo(uint32_t shortcut)
{
    if (shortcut == IG_KEYS_SHOULDERS_STICK)
        return IG_PAD_L1 | IG_PAD_R1 | IG_PAD_L3;
    if (shortcut == IG_KEYS_SHOULDERS_TOUCH)
        return IG_PAD_L1 | IG_PAD_R1 | IG_PAD_TOUCH;
    return IG_PAD_L3 | IG_PAD_R3;
}

static uint32_t buttons_of(const uint8_t *d)
{
    return (uint32_t)d[0] | (uint32_t)d[1] << 8 | (uint32_t)d[2] << 16 | (uint32_t)d[3] << 24;
}

static void buttons_set(uint8_t *d, uint32_t b)
{
    d[0] = (uint8_t)b;
    d[1] = (uint8_t)(b >> 8);
    d[2] = (uint8_t)(b >> 16);
    d[3] = (uint8_t)(b >> 24);
}

void ig_pad_neutral(uint8_t *data)
{
    buttons_set(data, 0);
    for (int i = 4; i < 8; i++)
        data[i] = 0x80;
    data[8] = data[9] = data[TOUCHES_AT] = 0;
}

void ig_pad_forget(ig_pads *p)
{
    p->open = 0;
    for (int i = 0; i < IG_PADS; i++)
        p->pad[i].held_since = 0;
}

static ig_pad_one *pad_for(ig_pads *p, int32_t handle, uint64_t now_us)
{
    for (int i = 0; i < IG_PADS; i++)
        if (p->pad[i].used && p->pad[i].handle == handle)
            return &p->pad[i];
    for (int i = 0; i < IG_PADS; i++)
        if (!p->pad[i].used || (!p->pad[i].was_open && p->pad[i].seen_us + PAD_IDLE_US <= now_us)) {
            p->pad[i] = (ig_pad_one){.handle = handle, .used = 1};
            return &p->pad[i];
        }
    return NULL;
}

static uint32_t keys_of(uint32_t b)
{
    return (b & IG_PAD_UP ? IG_KEY_UP : 0) | (b & IG_PAD_DOWN ? IG_KEY_DOWN : 0) | (b & IG_PAD_LEFT ? IG_KEY_LEFT : 0) |
           (b & IG_PAD_RIGHT ? IG_KEY_RIGHT : 0) | (b & IG_PAD_CROSS ? IG_KEY_OK : 0) | (b & IG_PAD_CIRCLE ? IG_KEY_BACK : 0);
}

uint32_t ig_pad_sample(ig_pads *p, int32_t handle, uint8_t *data, uint64_t now_us, uint32_t shortcut, uint32_t hold_ms, int may_open)
{
    ig_pad_one *o = pad_for(p, handle, now_us);
    if (!o) {
        if (p->open)
            ig_pad_neutral(data);
        return 0;
    }
    if (now_us < o->seen_us) {
        o->held_since = 0;
        o->repeat_at = now_us;
    }
    o->seen_us = now_us;
    uint32_t b = buttons_of(data), combo = ig_pad_combo(shortcut), keys = 0;
    if ((b & combo) != combo) {
        o->held_since = 0;
        o->fired = 0;
    } else if (!o->held_since) {
        o->held_since = now_us;
    } else if (!o->fired && now_us >= o->held_since + hold_ms * 1000ull) {
        o->fired = 1;
        if (p->open)
            p->open = 0;
        else if (may_open)
            p->open = 1;
    }
    if (p->open) {
        uint32_t pressed = o->was_open ? b & ~o->before : 0;
        if (pressed)
            o->repeat_at = now_us + REPEAT_FIRST_US;
        else if ((b & NAV) && o->was_open && now_us >= o->repeat_at) {
            pressed = b & NAV;
            o->repeat_at = now_us + REPEAT_NEXT_US;
        }
        keys = keys_of(pressed);
        if (!o->was_open)
            o->repeat_at = now_us + REPEAT_FIRST_US;
        o->was_open = 1;
        o->before = b;
        ig_pad_neutral(data);
        return keys;
    }
    if (o->was_open) {
        o->was_open = 0;
        o->mask = b;
    }
    o->mask &= b;
    o->before = b;
    if (o->mask) {
        buttons_set(data, b & ~o->mask);
        if (o->mask & IG_PAD_L2)
            data[8] = 0;
        if (o->mask & IG_PAD_R2)
            data[9] = 0;
    }
    return 0;
}
