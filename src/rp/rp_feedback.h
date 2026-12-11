#ifndef PS5T_RP_FEEDBACK_H
#define PS5T_RP_FEEDBACK_H

#include <stddef.h>
#include <stdint.h>

#define RP_BTN_CROSS (1u << 0)
#define RP_BTN_CIRCLE (1u << 1)
#define RP_BTN_SQUARE (1u << 2)
#define RP_BTN_TRIANGLE (1u << 3)
#define RP_BTN_UP (1u << 4)
#define RP_BTN_DOWN (1u << 5)
#define RP_BTN_LEFT (1u << 6)
#define RP_BTN_RIGHT (1u << 7)
#define RP_BTN_L1 (1u << 8)
#define RP_BTN_R1 (1u << 9)
#define RP_BTN_L3 (1u << 10)
#define RP_BTN_R3 (1u << 11)
#define RP_BTN_OPTIONS (1u << 12)
#define RP_BTN_CREATE (1u << 13)
#define RP_BTN_PS (1u << 14)
#define RP_BTN_TOUCHPAD (1u << 15)
#define RP_BTN_COUNT 16

#define RP_STATE_SIZE 0x1c
#define RP_HISTORY_KEEP 16
#define RP_HISTORY_RESEND 8
#define RP_EVENT_MAX 5

typedef struct {
    uint32_t buttons;
    int16_t lx, ly, rx, ry;
    uint8_t l2, r2;
    int touch;
    uint16_t touch_x, touch_y;
} rp_pad;

typedef struct {
    uint8_t ev[RP_HISTORY_KEEP][RP_EVENT_MAX];
    uint8_t len[RP_HISTORY_KEEP];
    int n;
    uint8_t touch_id;
    unsigned pushes;
} rp_history;

void rp_state_format(const rp_pad *p, uint8_t out[RP_STATE_SIZE]);
int rp_history_change(rp_history *h, const rp_pad *prev, const rp_pad *now, uint8_t *out, size_t cap, size_t *len, uint8_t *count);

#endif
