#ifndef PS5T_IG_STATS_H
#define PS5T_IG_STATS_H

#include <stdint.h>

#define IG_GRAPH_FRAMES 200
#define IG_GRAPH_TOP 500
#define IG_LOW_FRAMES 2048
#define IG_LOW_BUCKETS 1024
#define IG_PAUSE_US 1000000u
#define IG_SKEW_US 1000u

typedef struct {
    uint64_t last;
    uint64_t period_start;
    uint32_t period_frames;
    uint32_t fps_x10;
    uint32_t low1_x10;
    uint16_t graph[IG_GRAPH_FRAMES];
    uint16_t ring[IG_LOW_FRAMES];
    uint16_t bucket[IG_LOW_BUCKETS];
    uint32_t graph_head;
    uint32_t head;
    uint32_t size;
} ig_stats;

uint32_t ig_stats_flip(ig_stats *s, uint64_t now_us);
void ig_stats_reset(ig_stats *s);

#endif
