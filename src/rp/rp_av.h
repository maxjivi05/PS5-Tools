#ifndef PS5T_RP_AV_H
#define PS5T_RP_AV_H

#include <stddef.h>
#include <stdint.h>

typedef struct rp_av rp_av;

typedef struct {
    void *user;
    void (*video)(void *user, const uint8_t *frame, size_t n, int keyframe, int stream_index, uint16_t frame_index);
    void (*audio)(void *user, const uint8_t *data, size_t n, int haptics);
    void (*lost)(void *user, uint16_t from, uint16_t to);
} rp_av_cb;

rp_av *rp_av_new(const rp_av_cb *cb, int hevc);
void rp_av_free(rp_av *av);
int rp_av_packet(rp_av *av, const uint8_t *pkt, size_t n, uint64_t now_ms);
void rp_av_tick(rp_av *av, uint64_t now_ms);
void rp_av_counts(rp_av *av, uint16_t *received, uint16_t *lost);

#endif
