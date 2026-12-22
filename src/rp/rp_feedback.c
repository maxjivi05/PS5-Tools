#include "rp_feedback.h"

#include <string.h>

static void le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void be16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

void rp_state_format(const rp_pad *p, uint8_t out[RP_STATE_SIZE])
{
    memset(out, 0, RP_STATE_SIZE);
    out[0] = 0xa0;
    for (int i = 0; i < 3; i++)
        le16(out + 1 + i * 2, 0x7fff);
    le16(out + 7, 0x7fff);
    le16(out + 9, (uint16_t)(0xffff * 6.0 / 10.0));
    le16(out + 11, 0x7fff);
    uint32_t quat = 6u | 255u << 3 | 255u << 12 | 255u << 21;
    out[0xd] = (uint8_t)quat;
    out[0xe] = (uint8_t)(quat >> 8);
    out[0xf] = (uint8_t)(quat >> 16);
    out[0x10] = (uint8_t)(quat >> 24);
    be16(out + 0x11, (uint16_t)p->lx);
    be16(out + 0x13, (uint16_t)p->ly);
    be16(out + 0x15, (uint16_t)p->rx);
    be16(out + 0x17, (uint16_t)p->ry);
    out[0x1b] = 1;
}

static int button_event(uint32_t bit, int down, uint8_t ev[RP_EVENT_MAX])
{
    static const struct {
        uint32_t bit;
        uint8_t code;
        uint8_t on;
        uint8_t off;
    } map[] = {
        {RP_BTN_CROSS, 0x88, 0, 0},  {RP_BTN_CIRCLE, 0x89, 0, 0}, {RP_BTN_SQUARE, 0x8a, 0, 0},    {RP_BTN_TRIANGLE, 0x8b, 0, 0},
        {RP_BTN_UP, 0x80, 0, 0},     {RP_BTN_DOWN, 0x81, 0, 0},   {RP_BTN_LEFT, 0x82, 0, 0},      {RP_BTN_RIGHT, 0x83, 0, 0},
        {RP_BTN_L1, 0x84, 0, 0},     {RP_BTN_R1, 0x85, 0, 0},     {RP_BTN_L3, 0, 0xaf, 0x8f},     {RP_BTN_R3, 0, 0xb0, 0x90},
        {RP_BTN_OPTIONS, 0, 0xac, 0x8c}, {RP_BTN_CREATE, 0, 0xad, 0x8d}, {RP_BTN_PS, 0, 0xae, 0x8e}, {RP_BTN_TOUCHPAD, 0, 0xb1, 0x91},
    };
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (map[i].bit != bit)
            continue;
        ev[0] = 0x80;
        if (map[i].code) {
            ev[1] = map[i].code;
            ev[2] = down ? 0xff : 0;
            return 3;
        }
        ev[1] = down ? map[i].on : map[i].off;
        return 2;
    }
    return 0;
}

static int touch_event(int down, uint8_t id, uint16_t x, uint16_t y, uint8_t ev[RP_EVENT_MAX])
{
    if (x > 1919)
        x = 1919;
    if (y > 941)
        y = 941;
    ev[0] = down ? 0xd0 : 0xc0;
    ev[1] = id & 0x7f;
    ev[2] = (uint8_t)(x >> 4);
    ev[3] = (uint8_t)((x & 0xf) << 4 | y >> 8);
    ev[4] = (uint8_t)y;
    return 5;
}

static void push(rp_history *h, const uint8_t *ev, int len)
{
    int keep = h->n < RP_HISTORY_KEEP ? h->n : RP_HISTORY_KEEP - 1;
    memmove(h->ev[1], h->ev[0], (size_t)keep * RP_EVENT_MAX);
    memmove(h->len + 1, h->len, (size_t)keep);
    memcpy(h->ev[0], ev, (size_t)len);
    h->len[0] = (uint8_t)len;
    h->n = keep + 1;
}

static int next_button(uint32_t *shown, uint32_t now, int pressed, uint8_t ev[RP_EVENT_MAX])
{
    uint32_t changed = pressed ? now & ~*shown : *shown & ~now;
    for (uint32_t bit = 1; bit < 1u << RP_BTN_COUNT; bit <<= 1)
        if (changed & bit) {
            *shown ^= bit;
            return button_event(bit, pressed, ev);
        }
    return 0;
}

static int next_touch(rp_history *h, rp_pad *shown, const rp_pad *now, uint8_t ev[RP_EVENT_MAX])
{
    if (!shown->touch && !now->touch)
        return 0;
    if (shown->touch && now->touch && shown->touch_x == now->touch_x && shown->touch_y == now->touch_y)
        return 0;
    if (!shown->touch)
        h->touch_id = (uint8_t)((h->touch_id + 1) & 0x7f);
    if (now->touch) {
        shown->touch_x = now->touch_x;
        shown->touch_y = now->touch_y;
    }
    shown->touch = now->touch;
    return touch_event(now->touch, h->touch_id, shown->touch_x, shown->touch_y, ev);
}

static int next_trigger(uint8_t *shown, uint8_t now, uint8_t code, uint8_t ev[RP_EVENT_MAX])
{
    if (*shown == now)
        return 0;
    *shown = now;
    ev[0] = 0x80;
    ev[1] = code;
    ev[2] = now;
    return 3;
}

int rp_history_next(rp_history *h, rp_pad *shown, const rp_pad *now, uint8_t *out, size_t cap, size_t *len, uint8_t *count)
{
    uint8_t ev[RP_EVENT_MAX];
    int n = next_button(&shown->buttons, now->buttons, 0, ev);
    if (!n)
        n = next_touch(h, shown, now, ev);
    if (!n)
        n = next_button(&shown->buttons, now->buttons, 1, ev);
    if (!n)
        n = next_trigger(&shown->l2, now->l2, 0x86, ev);
    if (!n)
        n = next_trigger(&shown->r2, now->r2, 0x87, ev);
    if (!n)
        return 0;
    push(h, ev, n);
    size_t o = 0;
    for (int i = 0; i < h->n; i++) {
        if (o + h->len[i] > cap)
            break;
        memcpy(out + o, h->ev[i], h->len[i]);
        o += h->len[i];
    }
    *len = o;
    *count = (uint8_t)h->n;
    if (h->n > RP_HISTORY_RESEND)
        h->n = RP_HISTORY_RESEND;
    return 1;
}
