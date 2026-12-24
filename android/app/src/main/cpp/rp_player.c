#include <aaudio/AAudio.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "rp.h"
#include "rp_stream.h"

#define OUTPUT_RETRY_US 500000

typedef struct {
    JavaVM *vm;
    jobject listener;
    jmethodID on_state;
    ANativeWindow *window;
    AMediaCodec *video;
    AMediaCodec *audio;
    AAudioStream *out;
    pthread_t video_drain;
    pthread_t audio_drain;
    atomic_int running;
    atomic_int failed;
    int attempt;
    int64_t out_at;
    int video_started;
    int audio_started;
    int width;
    int height;
    int hevc;
    rp_stream *stream;
    int64_t pts;
    atomic_uint rumble;
    atomic_uint haptic;
    pthread_mutex_t trig_lock;
    uint8_t trig[2 + 2 * RP_TRIGGER_EFFECT];
    atomic_int trig_seq;
} player;

static int64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static atomic_int cancelled_attempt;

static void on_state(void *user, int state, const char *detail);

static void codec_failed(player *p)
{
    if (!atomic_exchange(&p->failed, 1))
        on_state(p, RP_STREAM_FAILED, "decoder");
}

static void open_output(player *p)
{
    p->out_at = now_us();
    AAudioStreamBuilder *b = NULL;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK)
        return;
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setChannelCount(b, 2);
    AAudioStreamBuilder_setSampleRate(b, 48000);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    if (AAudioStreamBuilder_openStream(b, &p->out) != AAUDIO_OK) {
        p->out = NULL;
    } else if (AAudioStream_requestStart(p->out) != AAUDIO_OK) {
        AAudioStream_close(p->out);
        p->out = NULL;
    }
    AAudioStreamBuilder_delete(b);
}

static void play(player *p, const uint8_t *pcm, int32_t frames)
{
    if (!p->out && now_us() - p->out_at >= OUTPUT_RETRY_US)
        open_output(p);
    if (p->out && AAudioStream_write(p->out, pcm, frames, 0) == AAUDIO_ERROR_DISCONNECTED) {
        AAudioStream_close(p->out);
        p->out = NULL;
    }
}

static void *video_drain(void *arg)
{
    player *p = arg;
    while (atomic_load(&p->running)) {
        AMediaCodecBufferInfo info;
        ssize_t idx = AMediaCodec_dequeueOutputBuffer(p->video, &info, 10000);
        if (idx >= 0) {
            AMediaCodec_releaseOutputBuffer(p->video, (size_t)idx, info.size > 0);
        } else if (idx < AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) {
            codec_failed(p);
            break;
        }
    }
    return NULL;
}

static void *audio_drain(void *arg)
{
    player *p = arg;
    while (atomic_load(&p->running)) {
        AMediaCodecBufferInfo info;
        ssize_t idx = AMediaCodec_dequeueOutputBuffer(p->audio, &info, 10000);
        if (idx < AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) {
            codec_failed(p);
            break;
        }
        if (idx < 0)
            continue;
        size_t cap = 0;
        uint8_t *buf = AMediaCodec_getOutputBuffer(p->audio, (size_t)idx, &cap);
        if (buf && info.size > 0)
            play(p, buf + info.offset, info.size / 4);
        AMediaCodec_releaseOutputBuffer(p->audio, (size_t)idx, false);
    }
    return NULL;
}

static int feed(AMediaCodec *codec, const uint8_t *data, size_t n, int64_t pts, uint32_t flags)
{
    ssize_t idx = AMediaCodec_dequeueInputBuffer(codec, 20000);
    if (idx < 0)
        return -1;
    size_t cap = 0;
    uint8_t *buf = AMediaCodec_getInputBuffer(codec, (size_t)idx, &cap);
    if (!buf || n > cap) {
        AMediaCodec_queueInputBuffer(codec, (size_t)idx, 0, 0, pts, 0);
        return -1;
    }
    memcpy(buf, data, n);
    return AMediaCodec_queueInputBuffer(codec, (size_t)idx, 0, n, pts, flags) == AMEDIA_OK ? 0 : -1;
}

static int on_video(void *user, const uint8_t *data, size_t n, int keyframe)
{
    player *p = user;
    (void)keyframe;
    if (!p->video_started || atomic_load(&p->failed))
        return 0;
    return feed(p->video, data, n, now_us(), 0);
}

static void start_audio(player *p)
{
    if (p->audio_started)
        return;
    uint8_t head[19] = {'O', 'p', 'u', 's', 'H', 'e', 'a', 'd', 1, 2, 0x38, 0x01, 0x80, 0xbb, 0, 0, 0, 0, 0};
    uint64_t zero = 0;
    AMediaFormat *f = AMediaFormat_new();
    AMediaFormat_setString(f, AMEDIAFORMAT_KEY_MIME, "audio/opus");
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_SAMPLE_RATE, 48000);
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_CHANNEL_COUNT, 2);
    AMediaFormat_setBuffer(f, "csd-0", head, sizeof(head));
    AMediaFormat_setBuffer(f, "csd-1", &zero, sizeof(zero));
    AMediaFormat_setBuffer(f, "csd-2", &zero, sizeof(zero));
    p->audio = AMediaCodec_createDecoderByType("audio/opus");
    if (p->audio && AMediaCodec_configure(p->audio, f, NULL, NULL, 0) == AMEDIA_OK && AMediaCodec_start(p->audio) == AMEDIA_OK) {
        open_output(p);
        p->audio_started = pthread_create(&p->audio_drain, NULL, audio_drain, p) == 0;
    }
    AMediaFormat_delete(f);
}

static void on_audio(void *user, const uint8_t *data, size_t n)
{
    player *p = user;
    if (!p->audio_started)
        start_audio(p);
    if (p->audio_started)
        feed(p->audio, data, n, now_us(), 0);
}

static void on_rumble(void *user, uint8_t left, uint8_t right)
{
    player *p = user;
    atomic_store(&p->rumble, (unsigned)left << 8 | right);
}

static void on_triggers(void *user, const rp_triggers *t)
{
    player *p = user;
    pthread_mutex_lock(&p->trig_lock);
    p->trig[0] = t->type_left;
    p->trig[1] = t->type_right;
    memcpy(p->trig + 2, t->left, RP_TRIGGER_EFFECT);
    memcpy(p->trig + 2 + RP_TRIGGER_EFFECT, t->right, RP_TRIGGER_EFFECT);
    pthread_mutex_unlock(&p->trig_lock);
    atomic_fetch_add(&p->trig_seq, 1);
}

static void on_haptics(void *user, const uint8_t *pcm, size_t n)
{
    player *p = user;
    uint8_t l, r;
    if (rp_haptics_level(pcm, n, &l, &r) != 0)
        return;
    unsigned cur = atomic_load(&p->haptic);
    for (;;) {
        unsigned cl = cur >> 8 & 0xff, cr = cur & 0xff;
        unsigned next = (l > cl ? l : cl) << 8 | (r > cr ? r : cr);
        if (next == cur || atomic_compare_exchange_weak(&p->haptic, &cur, next))
            break;
    }
}

static void on_state(void *user, int state, const char *detail)
{
    player *p = user;
    JNIEnv *env = NULL;
    int attached = 0;
    if ((*p->vm)->GetEnv(p->vm, (void **)&env, JNI_VERSION_1_6) != JNI_OK) {
        if ((*p->vm)->AttachCurrentThread(p->vm, &env, NULL) != JNI_OK)
            return;
        attached = 1;
    }
    jstring d = (*env)->NewStringUTF(env, detail);
    (*env)->CallVoidMethod(env, p->listener, p->on_state, state, d);
    if ((*env)->ExceptionCheck(env))
        (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, d);
    if (attached)
        (*p->vm)->DetachCurrentThread(p->vm);
}

static int on_cancelled(void *user)
{
    player *p = user;
    return p->attempt && atomic_load(&cancelled_attempt) >= p->attempt;
}

static int start_video(player *p)
{
    const char *mime = p->hevc ? "video/hevc" : "video/avc";
    AMediaFormat *f = AMediaFormat_new();
    AMediaFormat_setString(f, AMEDIAFORMAT_KEY_MIME, mime);
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_WIDTH, p->width);
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_HEIGHT, p->height);
    AMediaFormat_setInt32(f, "low-latency", 1);
    AMediaFormat_setInt32(f, "priority", 0);
    p->video = AMediaCodec_createDecoderByType(mime);
    int ok = p->video && AMediaCodec_configure(p->video, f, p->window, NULL, 0) == AMEDIA_OK && AMediaCodec_start(p->video) == AMEDIA_OK;
    AMediaFormat_delete(f);
    if (!ok)
        return -1;
    p->video_started = pthread_create(&p->video_drain, NULL, video_drain, p) == 0;
    return p->video_started ? 0 : -1;
}

static void player_free(JNIEnv *env, player *p)
{
    atomic_store(&p->running, 0);
    if (p->stream)
        rp_stream_close(p->stream);
    if (p->video_started)
        pthread_join(p->video_drain, NULL);
    if (p->audio_started)
        pthread_join(p->audio_drain, NULL);
    if (p->video) {
        AMediaCodec_stop(p->video);
        AMediaCodec_delete(p->video);
    }
    if (p->audio) {
        AMediaCodec_stop(p->audio);
        AMediaCodec_delete(p->audio);
    }
    if (p->out) {
        AAudioStream_requestStop(p->out);
        AAudioStream_close(p->out);
    }
    if (p->window)
        ANativeWindow_release(p->window);
    if (p->listener)
        (*env)->DeleteGlobalRef(env, p->listener);
    pthread_mutex_destroy(&p->trig_lock);
    free(p);
}

static int unhex(JNIEnv *env, jstring s, uint8_t out[16])
{
    const char *c = (*env)->GetStringUTFChars(env, s, NULL);
    if (!c)
        return -1;
    int rc = rp_key_from_hex(c, out);
    (*env)->ReleaseStringUTFChars(env, s, c);
    return rc;
}

JNIEXPORT jlong JNICALL Java_dev_ps5tools_remote_play_RpPlayer_nativeStreamOpen(JNIEnv *env, jclass cls, jstring host, jstring regist, jstring rpKey,
                                                                                  jint width, jint height, jint fps, jint kbps, jint codec, jint mtu, jboolean sound,
                                                                                  jobject surface, jint attempt, jobject listener, jobjectArray reasonOut)
{
    (void)cls;
    player *p = calloc(1, sizeof(*p));
    if (!p)
        return 0;
    pthread_mutex_init(&p->trig_lock, NULL);
    (*env)->GetJavaVM(env, &p->vm);
    p->listener = (*env)->NewGlobalRef(env, listener);
    jclass lc = (*env)->GetObjectClass(env, listener);
    p->on_state = (*env)->GetMethodID(env, lc, "onState", "(ILjava/lang/String;)V");
    p->window = ANativeWindow_fromSurface(env, surface);
    p->attempt = attempt;
    p->width = width;
    p->height = height;
    p->hevc = codec != RP_CODEC_H264;
    atomic_store(&p->running, 1);
    uint8_t rk[16], mk[16];
    const char *h = (*env)->GetStringUTFChars(env, host, NULL);
    char reason[32] = "bad_key";
    if (h && p->window && p->on_state && unhex(env, regist, rk) == 0 && unhex(env, rpKey, mk) == 0 && start_video(p) == 0) {
        rp_stream_cfg cfg = {width, height, fps, kbps, codec, mtu};
        rp_stream_cb cb = {p, on_video, sound ? on_audio : NULL, on_state, on_rumble, on_triggers, on_haptics, on_cancelled};
        reason[0] = 0;
        p->stream = rp_stream_open(h, rk, mk, &cfg, &cb, reason);
    } else if (h && p->window) {
        strcpy(reason, "decoder");
    }
    if (h)
        (*env)->ReleaseStringUTFChars(env, host, h);
    memset(rk, 0, sizeof(rk));
    memset(mk, 0, sizeof(mk));
    if (p->stream && atomic_load(&p->failed))
        strcpy(reason, "decoder");
    if (!p->stream || atomic_load(&p->failed)) {
        if (reasonOut && (*env)->GetArrayLength(env, reasonOut) > 0) {
            jstring r = (*env)->NewStringUTF(env, reason);
            (*env)->SetObjectArrayElement(env, reasonOut, 0, r);
        }
        player_free(env, p);
        return 0;
    }
    return (jlong)(intptr_t)p;
}

JNIEXPORT void JNICALL Java_dev_ps5tools_remote_play_RpPlayer_nativeStreamCancel(JNIEnv *env, jclass cls, jint attempt)
{
    (void)env;
    (void)cls;
    atomic_store(&cancelled_attempt, attempt);
}

JNIEXPORT void JNICALL Java_dev_ps5tools_remote_play_RpPlayer_nativeStreamPad(JNIEnv *env, jclass cls, jlong handle, jint buttons, jint lx, jint ly,
                                                                                jint rx, jint ry, jint l2, jint r2)
{
    (void)env;
    (void)cls;
    player *p = (player *)(intptr_t)handle;
    if (!p || !p->stream)
        return;
    rp_pad pad = {(uint32_t)buttons, (int16_t)lx, (int16_t)ly, (int16_t)rx, (int16_t)ry, (uint8_t)l2, (uint8_t)r2, 0, 0, 0};
    rp_stream_pad(p->stream, &pad);
}

JNIEXPORT jintArray JNICALL Java_dev_ps5tools_remote_play_RpPlayer_nativeStreamStats(JNIEnv *env, jclass cls, jlong handle)
{
    (void)cls;
    player *p = (player *)(intptr_t)handle;
    jintArray out = (*env)->NewIntArray(env, 3);
    if (!p || !p->stream || !out)
        return out;
    unsigned f, l, b;
    rp_stream_stats(p->stream, &f, &l, &b);
    jint v[3] = {(jint)f, (jint)l, (jint)b};
    (*env)->SetIntArrayRegion(env, out, 0, 3, v);
    return out;
}

JNIEXPORT jint JNICALL Java_dev_ps5tools_remote_play_RpPlayer_nativeStreamFeedback(JNIEnv *env, jclass cls, jlong handle, jintArray levels,
                                                                                     jbyteArray triggers)
{
    (void)cls;
    player *p = (player *)(intptr_t)handle;
    if (!p || !p->stream || !levels || (*env)->GetArrayLength(env, levels) < 4)
        return 0;
    unsigned rumble = atomic_load(&p->rumble);
    unsigned haptic = atomic_exchange(&p->haptic, 0);
    jint v[4] = {(jint)(rumble >> 8 & 0xff), (jint)(rumble & 0xff), (jint)(haptic >> 8 & 0xff), (jint)(haptic & 0xff)};
    (*env)->SetIntArrayRegion(env, levels, 0, 4, v);
    int seq = atomic_load(&p->trig_seq);
    if (triggers && (*env)->GetArrayLength(env, triggers) >= (jsize)sizeof(p->trig)) {
        uint8_t t[sizeof(p->trig)];
        pthread_mutex_lock(&p->trig_lock);
        memcpy(t, p->trig, sizeof(t));
        pthread_mutex_unlock(&p->trig_lock);
        (*env)->SetByteArrayRegion(env, triggers, 0, (jsize)sizeof(t), (const jbyte *)t);
    }
    return seq;
}

JNIEXPORT jboolean JNICALL Java_dev_ps5tools_remote_play_RpPlayer_nativeStreamSurface(JNIEnv *env, jclass cls, jlong handle, jobject surface)
{
    (void)cls;
    player *p = (player *)(intptr_t)handle;
    ANativeWindow *window = p && p->video ? ANativeWindow_fromSurface(env, surface) : NULL;
    if (!window)
        return JNI_FALSE;
    if (AMediaCodec_setOutputSurface(p->video, window) != AMEDIA_OK) {
        ANativeWindow_release(window);
        return JNI_FALSE;
    }
    ANativeWindow_release(p->window);
    p->window = window;
    return JNI_TRUE;
}

JNIEXPORT void JNICALL Java_dev_ps5tools_remote_play_RpPlayer_nativeStreamClose(JNIEnv *env, jclass cls, jlong handle)
{
    (void)cls;
    player *p = (player *)(intptr_t)handle;
    if (p)
        player_free(env, p);
}
