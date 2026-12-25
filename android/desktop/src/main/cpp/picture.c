#include "picture.h"

#include <errno.h>
#include <libavcodec/avcodec.h>
#include <libavutil/log.h>
#include <limits.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct picture {
    AVCodecContext *codec;
    AVPacket *packet;
    AVFrame *work;
    AVFrame *last;
    pthread_mutex_t lock;
    pthread_cond_t fresh;
    clockid_t clock;
    unsigned seq;
};

picture *picture_open(void)
{
    picture *p = calloc(1, sizeof(*p));
    if (!p)
        return NULL;
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    p->clock = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC) == 0 ? CLOCK_MONOTONIC : CLOCK_REALTIME;
    pthread_cond_init(&p->fresh, &attr);
    pthread_condattr_destroy(&attr);
    pthread_mutex_init(&p->lock, NULL);
    av_log_set_level(AV_LOG_QUIET);
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    p->codec = codec ? avcodec_alloc_context3(codec) : NULL;
    p->packet = av_packet_alloc();
    p->work = av_frame_alloc();
    p->last = av_frame_alloc();
    if (p->codec) {
        p->codec->flags |= AV_CODEC_FLAG_LOW_DELAY;
        p->codec->thread_count = 1;
    }
    if (!p->codec || !p->packet || !p->work || !p->last || avcodec_open2(p->codec, codec, NULL) < 0) {
        picture_close(p);
        return NULL;
    }
    return p;
}

void picture_feed(picture *p, const uint8_t *data, size_t n)
{
    if (n == 0 || n > INT_MAX / 2 || av_new_packet(p->packet, (int)n) < 0)
        return;
    memcpy(p->packet->data, data, n);
    avcodec_send_packet(p->codec, p->packet);
    av_packet_unref(p->packet);
    while (avcodec_receive_frame(p->codec, p->work) == 0) {
        if (p->work->format != AV_PIX_FMT_YUV420P && p->work->format != AV_PIX_FMT_YUVJ420P)
            continue;
        pthread_mutex_lock(&p->lock);
        av_frame_unref(p->last);
        av_frame_move_ref(p->last, p->work);
        p->seq++;
        pthread_cond_broadcast(&p->fresh);
        pthread_mutex_unlock(&p->lock);
    }
}

int picture_next(picture *p, int timeout_ms, void (*use)(void *user, const picture_view *v), void *user)
{
    struct timespec until;
    clock_gettime(p->clock, &until);
    until.tv_sec += timeout_ms / 1000;
    until.tv_nsec += (long)(timeout_ms % 1000) * 1000000;
    if (until.tv_nsec >= 1000000000) {
        until.tv_nsec -= 1000000000;
        until.tv_sec++;
    }
    pthread_mutex_lock(&p->lock);
    unsigned seq = p->seq;
    int rc = 0;
    while (p->seq == seq && rc != ETIMEDOUT)
        rc = pthread_cond_timedwait(&p->fresh, &p->lock, &until);
    AVFrame *frame = p->seq != seq ? av_frame_clone(p->last) : NULL;
    pthread_mutex_unlock(&p->lock);
    if (!frame)
        return -1;
    picture_view v = {frame->width, frame->height, {frame->data[0], frame->data[1], frame->data[2]},
                      {frame->linesize[0], frame->linesize[1], frame->linesize[2]}};
    use(user, &v);
    av_frame_free(&frame);
    return 0;
}

void picture_close(picture *p)
{
    if (!p)
        return;
    avcodec_free_context(&p->codec);
    av_packet_free(&p->packet);
    av_frame_free(&p->work);
    av_frame_free(&p->last);
    pthread_cond_destroy(&p->fresh);
    pthread_mutex_destroy(&p->lock);
    free(p);
}
