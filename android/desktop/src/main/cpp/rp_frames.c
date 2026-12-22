#include <jni.h>
#include <stdlib.h>
#include <string.h>

#include "picture.h"
#include "rp.h"
#include "rp_stream.h"

typedef struct {
    picture *picture;
    rp_stream *stream;
} frames;

typedef struct {
    JNIEnv *env;
    jintArray size;
    jobjectArray planes;
} copy;

static int on_video(void *user, const uint8_t *data, size_t n, int keyframe)
{
    frames *f = user;
    (void)keyframe;
    picture_feed(f->picture, data, n);
    return 0;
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

static void frames_free(frames *f)
{
    if (f->stream)
        rp_stream_close(f->stream);
    picture_close(f->picture);
    free(f);
}

JNIEXPORT jlong JNICALL Java_dev_ps5tools_remote_play_RpFrames_nativeOpen(JNIEnv *env, jclass cls, jstring host, jstring regist, jstring rpKey, jint width,
                                                                          jint height, jint fps, jint kbps, jint codec, jobjectArray reasonOut)
{
    (void)cls;
    frames *f = calloc(1, sizeof(*f));
    if (!f)
        return 0;
    uint8_t rk[16], mk[16];
    char reason[32] = "bad_key";
    const char *h = (*env)->GetStringUTFChars(env, host, NULL);
    if (h && unhex(env, regist, rk) == 0 && unhex(env, rpKey, mk) == 0) {
        f->picture = picture_open();
        if (f->picture) {
            rp_stream_cfg cfg = {width, height, fps, kbps, codec, 0};
            rp_stream_cb cb = {f, on_video, NULL, NULL, NULL, NULL, NULL, NULL};
            reason[0] = 0;
            f->stream = rp_stream_open(h, rk, mk, &cfg, &cb, reason);
        } else {
            strcpy(reason, "decoder");
        }
    }
    memset(rk, 0, sizeof(rk));
    memset(mk, 0, sizeof(mk));
    if (h)
        (*env)->ReleaseStringUTFChars(env, host, h);
    if (f->stream)
        return (jlong)(intptr_t)f;
    frames_free(f);
    jstring r = (*env)->NewStringUTF(env, reason);
    if (r)
        (*env)->SetObjectArrayElement(env, reasonOut, 0, r);
    return 0;
}

JNIEXPORT void JNICALL Java_dev_ps5tools_remote_play_RpFrames_nativePad(JNIEnv *env, jclass cls, jlong handle, jint buttons)
{
    (void)env;
    (void)cls;
    frames *f = (frames *)(intptr_t)handle;
    rp_pad pad = {0};
    pad.buttons = (uint32_t)buttons;
    rp_stream_pad(f->stream, &pad);
}

static void copy_planes(void *user, const picture_view *v)
{
    copy *c = user;
    JNIEnv *env = c->env;
    jint size[5] = {v->width, v->height, v->stride[0], v->stride[1], v->stride[2]};
    (*env)->SetIntArrayRegion(env, c->size, 0, 5, size);
    for (int i = 0; i < 3; i++) {
        jsize n = v->stride[i] * (i ? (v->height + 1) / 2 : v->height);
        jbyteArray bytes = (*env)->NewByteArray(env, n);
        if (!bytes)
            return;
        (*env)->SetByteArrayRegion(env, bytes, 0, n, (const jbyte *)v->plane[i]);
        (*env)->SetObjectArrayElement(env, c->planes, i, bytes);
        (*env)->DeleteLocalRef(env, bytes);
    }
}

JNIEXPORT jboolean JNICALL Java_dev_ps5tools_remote_play_RpFrames_nativeFrame(JNIEnv *env, jclass cls, jlong handle, jint timeoutMs, jintArray size,
                                                                              jobjectArray planes)
{
    (void)cls;
    frames *f = (frames *)(intptr_t)handle;
    copy c = {env, size, planes};
    return picture_next(f->picture, timeoutMs, copy_planes, &c) == 0 && !(*env)->ExceptionCheck(env);
}

JNIEXPORT void JNICALL Java_dev_ps5tools_remote_play_RpFrames_nativeClose(JNIEnv *env, jclass cls, jlong handle)
{
    (void)env;
    (void)cls;
    frames_free((frames *)(intptr_t)handle);
}
