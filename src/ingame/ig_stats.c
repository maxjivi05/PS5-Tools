#include "ig_stats.h"

#define FPS_PERIOD_US 500000u

void ig_stats_reset(ig_stats *s)
{
    *s = (ig_stats){0};
}

static void low1(ig_stats *s)
{
    uint32_t skip = s->size / 100, seen = 0;
    for (int i = IG_LOW_BUCKETS - 1; i > 0; i--) {
        seen += s->bucket[i];
        if (seen > skip) {
            s->low1_x10 = (100000u + (uint32_t)i / 2) / (uint32_t)i;
            return;
        }
    }
    s->low1_x10 = 0;
}

uint32_t ig_stats_flip(ig_stats *s, uint64_t now_us)
{
    if (now_us < s->last && s->last - now_us < IG_SKEW_US)
        now_us = s->last;
    uint32_t gap = now_us < s->last ? IG_PAUSE_US : s->last && now_us > s->last ? (uint32_t)(now_us - s->last > 0xffffffffu ? 0xffffffffu : now_us - s->last) : 0;
    if (gap >= IG_PAUSE_US)
        ig_stats_reset(s);
    if (!s->last || gap >= IG_PAUSE_US) {
        s->last = s->period_start = now_us;
        return gap;
    }
    s->last = now_us;
    uint32_t tenth = (gap + 50) / 100;
    tenth = tenth < 1 ? 1 : tenth >= IG_LOW_BUCKETS ? IG_LOW_BUCKETS - 1 : tenth;
    s->graph[s->graph_head] = (uint16_t)tenth;
    s->graph_head = (s->graph_head + 1) % IG_GRAPH_FRAMES;
    if (s->size == IG_LOW_FRAMES)
        s->bucket[s->ring[s->head]]--;
    else
        s->size++;
    s->ring[s->head] = (uint16_t)tenth;
    s->bucket[tenth]++;
    s->head = (s->head + 1) % IG_LOW_FRAMES;
    s->period_frames++;
    uint64_t span = now_us - s->period_start;
    if (span >= FPS_PERIOD_US) {
        s->fps_x10 = (uint32_t)((s->period_frames * 10000000ull + span / 2) / span);
        s->period_frames = 0;
        s->period_start = now_us;
        low1(s);
    }
    return gap;
}
