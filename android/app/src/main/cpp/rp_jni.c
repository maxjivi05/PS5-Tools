#include <jni.h>
#include <stdint.h>
#include <string.h>

#include "rp.h"
#include "rp_session.h"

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

JNIEXPORT jint JNICALL Java_dev_ps5tools_remote_play_RpNative_nativeRest(JNIEnv *env, jclass cls, jstring host, jstring registKey, jstring rpKey)
{
    (void)cls;
    const char *h = (*env)->GetStringUTFChars(env, host, NULL);
    const char *k = h ? (*env)->GetStringUTFChars(env, registKey, NULL) : NULL;
    const char *m = k ? (*env)->GetStringUTFChars(env, rpKey, NULL) : NULL;
    int rc = RP_E_BAD;
    uint8_t regist[16], master[16];
    char reason[16];
    if (m && rp_key_from_hex(k, regist) == 0 && rp_key_from_hex(m, master) == 0)
        rc = rp_rest(h, regist, master, reason);
    memset(regist, 0, sizeof(regist));
    memset(master, 0, sizeof(master));
    if (m)
        (*env)->ReleaseStringUTFChars(env, rpKey, m);
    if (k)
        (*env)->ReleaseStringUTFChars(env, registKey, k);
    if (h)
        (*env)->ReleaseStringUTFChars(env, host, h);
    return rc;
}
