#ifndef PS5T_RP_STREAM_H
#define PS5T_RP_STREAM_H

#include "rp_feedback.h"
#include "rp_proto.h"
#include "rp_session.h"

#include <stddef.h>
#include <stdint.h>

#define RP_STREAM_STARTING 1
#define RP_STREAM_RUNNING 2
#define RP_STREAM_ENDED 3
#define RP_STREAM_FAILED 4

typedef struct {
    void *user;
    int (*video)(void *user, const uint8_t *data, size_t n, int keyframe);
    void (*audio)(void *user, const uint8_t *data, size_t n);
    void (*state)(void *user, int state, const char *detail);
    void (*rumble)(void *user, uint8_t left, uint8_t right);
    void (*triggers)(void *user, const rp_triggers *t);
    void (*haptics)(void *user, const uint8_t *pcm, size_t n);
    int (*cancelled)(void *user);
} rp_stream_cb;

typedef struct {
    int width;
    int height;
    int fps;
    int bitrate_kbps;
    int codec;
    int mtu;
} rp_stream_cfg;

typedef struct rp_stream rp_stream;

rp_stream *rp_stream_open(const char *host, const uint8_t regist_key[16], const uint8_t rp_key[16], const rp_stream_cfg *cfg,
                          const rp_stream_cb *cb, char reason[32]);
void rp_stream_pad(rp_stream *s, const rp_pad *pad);
size_t rp_stream_audio_header(rp_stream *s, uint8_t *out, size_t cap);
void rp_stream_stats(rp_stream *s, unsigned *frames, unsigned *lost, unsigned *bad_mac);
void rp_stream_close(rp_stream *s);

#endif
