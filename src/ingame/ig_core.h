#ifndef PS5T_IG_CORE_H
#define PS5T_IG_CORE_H

#include "ig_abi.h"

extern ig_shared ig_block;

uint64_t ig_hook_flip(uint64_t dcb, uint64_t handle, uint64_t index, uint64_t mode, uint64_t arg, uint64_t rest);
int32_t ig_hook_flip_rate(int32_t handle, int32_t rate);
int32_t ig_hook_flip_pending(int32_t handle);
int32_t ig_hook_flip_status(int32_t handle, uint64_t *status);
uint64_t ig_hook_register(uint64_t handle, uint64_t set, uint64_t start, uint64_t buffers, uint64_t count, uint64_t attribute, uint64_t category,
                          uint64_t option);
int32_t ig_hook_pad_read(int32_t handle, void *data, int32_t count);
int32_t ig_hook_pad_state(int32_t handle, void *data);
uint64_t ig_now_us(uint64_t tsc_hz);

#endif
