#ifndef PS5T_IG_PAD_H
#define PS5T_IG_PAD_H

#include "ig_abi.h"

#define IG_PAD_BYTES 120
#define IG_PADS 4

#define IG_PAD_L3 0x000002u
#define IG_PAD_R3 0x000004u
#define IG_PAD_UP 0x000010u
#define IG_PAD_RIGHT 0x000020u
#define IG_PAD_DOWN 0x000040u
#define IG_PAD_LEFT 0x000080u
#define IG_PAD_L2 0x000100u
#define IG_PAD_R2 0x000200u
#define IG_PAD_L1 0x000400u
#define IG_PAD_R1 0x000800u
#define IG_PAD_CIRCLE 0x002000u
#define IG_PAD_CROSS 0x004000u
#define IG_PAD_TOUCH 0x100000u

enum { IG_KEY_UP = 1, IG_KEY_DOWN = 2, IG_KEY_LEFT = 4, IG_KEY_RIGHT = 8, IG_KEY_OK = 16, IG_KEY_BACK = 32 };

typedef struct {
    int32_t handle;
    uint32_t used;
    uint32_t was_open;
    uint32_t mask;
    uint32_t before;
    uint32_t fired;
    uint64_t held_since;
    uint64_t repeat_at;
    uint64_t seen_us;
} ig_pad_one;

typedef struct {
    ig_pad_one pad[IG_PADS];
    uint32_t open;
} ig_pads;

uint32_t ig_pad_combo(uint32_t shortcut);
uint32_t ig_pad_sample(ig_pads *p, int32_t handle, uint8_t *data, uint64_t now_us, uint32_t shortcut, uint32_t hold_ms, int may_open);
void ig_pad_neutral(uint8_t *data);
void ig_pad_forget(ig_pads *p);

#endif
