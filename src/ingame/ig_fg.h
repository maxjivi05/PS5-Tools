#ifndef PS5T_IG_FG_H
#define PS5T_IG_FG_H

#include "ig_gpu.h"
#include "ig_pace.h"

typedef struct {
    uint64_t now_us;
    uint32_t interval_us;
    uint32_t index;
    uint32_t issued;
    uint32_t done;
    uint64_t marker;
    const ig_settings *settings;
    const ig_inbox *inbox;
    const ig_surface *surface;
} ig_fg_input;

typedef struct {
    ig_words words;
    ig_image picture[IG_ADDED_MAX];
    uint32_t pictures;
    uint32_t flips[IG_ADDED_MAX];
    uint32_t added;
    uint32_t show;
    uint32_t paced;
    uint32_t gap_us;
} ig_fg_frame;

uint32_t ig_fg_expand(const ig_shared *b, const ig_inbox *in, const ig_surface *s, const ig_video_buffer *from, ig_video_buffer all[IG_BUFFERS]);
void ig_fg_registered(uint64_t handle, const ig_surface *s, int expanded);
int ig_fg_begin(const ig_fg_input *in, ig_fg_frame *out);
uint64_t ig_fg_seal(ig_fg_frame *frame, uint32_t issued);
int ig_fg_pass_on(ig_fg_frame *frame, uint32_t index, uint32_t issued, uint64_t mode, uint64_t arg);
void ig_fg_unsent(void);
void ig_fg_room(int enough);
void ig_fg_pause(void);
void ig_fg_stop(void);
int32_t ig_fg_rate(int32_t handle, int32_t rate);
void ig_fg_sent(uint64_t handle, uint32_t index, const ig_fg_frame *frame);
int32_t ig_fg_pending(int32_t handle, int32_t pending);
void ig_fg_status(int32_t handle, uint64_t *status);
void ig_fg_report(ig_outbox *out);
uint32_t ig_fg_shown_x10(void);
uint64_t ig_fg_pace(uint64_t now);

#endif
