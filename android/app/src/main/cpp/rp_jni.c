#include <jni.h>
#include <stdint.h>
#include <string.h>

#include "rp.h"

static jstring result(JNIEnv *env, const char *json)
{
    return (*env)->NewStringUTF(env, json);
}

JNIEXPORT jstring JNICALL Java_dev_ps5tools_remote_play_RpNative_nativePair(JNIEnv *env, jclass cls, jstring host, jstring account, jint pin,
                                                                            jint timeoutMs)
{
    (void)cls;
    const char *h = (*env)->GetStringUTFChars(env, host, NULL);
    const char *a = h ? (*env)->GetStringUTFChars(env, account, NULL) : NULL;
    char out[512] = "{\"ok\":false,\"rc\":-4,\"reason\":\"\"}";
    if (h && a)
        rp_pair_json(h, a, (uint32_t)pin, timeoutMs, out, sizeof(out));
    if (a)
        (*env)->ReleaseStringUTFChars(env, account, a);
    if (h)
        (*env)->ReleaseStringUTFChars(env, host, h);
    return result(env, out);
}

JNIEXPORT jint JNICALL Java_dev_ps5tools_remote_play_RpNative_nativeWake(JNIEnv *env, jclass cls, jstring host, jstring registKey)
{
    (void)cls;
    const char *h = (*env)->GetStringUTFChars(env, host, NULL);
    const char *k = h ? (*env)->GetStringUTFChars(env, registKey, NULL) : NULL;
    int rc = RP_E_BAD;
    uint8_t key[16];
    if (h && k && rp_key_from_hex(k, key) == 0)
        rc = rp_wake(h, key);
    memset(key, 0, sizeof(key));
    if (k)
        (*env)->ReleaseStringUTFChars(env, registKey, k);
    if (h)
        (*env)->ReleaseStringUTFChars(env, host, h);
    return rc;
}
