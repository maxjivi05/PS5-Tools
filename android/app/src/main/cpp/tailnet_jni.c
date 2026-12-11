#include <jni.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <android/log.h>

#include "tailnet.h"

#define LOG_TAG "tailnet"
#define PEER_CAP 256u
#define TEXT_MAX 2048u

static JavaVM *g_vm;
static pthread_key_t g_detach_key;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static tn_ctx *g_ctx;
static jobject g_sink;
static jmethodID g_on_event;

static void detach_thread(void *value)
{
	(void)value;
	if (g_vm)
		(*g_vm)->DetachCurrentThread(g_vm);
}

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *reserved)
{
	(void)reserved;
	g_vm = vm;
	if (pthread_key_create(&g_detach_key, detach_thread) != 0)
		return JNI_ERR;
	return JNI_VERSION_1_6;
}

static JNIEnv *thread_env(void)
{
	JNIEnv *env = NULL;
	jint r = (*g_vm)->GetEnv(g_vm, (void **)&env, JNI_VERSION_1_6);
	if (r == JNI_OK)
		return env;
	if (r != JNI_EDETACHED)
		return NULL;
	if ((*g_vm)->AttachCurrentThreadAsDaemon(g_vm, (void *)&env, NULL) != JNI_OK)
		return NULL;
	pthread_setspecific(g_detach_key, env);
	return env;
}

static jbyteArray bytes_of(JNIEnv *env, const char *s, size_t max)
{
	size_t n = s ? strnlen(s, max) : 0;
	jbyteArray a = (*env)->NewByteArray(env, (jsize)n);
	if (a && n)
		(*env)->SetByteArrayRegion(env, a, 0, (jsize)n, (const jbyte *)s);
	return a;
}

static void on_event(void *user, const tn_event *ev)
{
	if (ev->type == TN_EV_LOG) {
		if (ev->text)
			__android_log_print(ANDROID_LOG_DEBUG, LOG_TAG, "%s", ev->text);
		return;
	}
	jobject sink = (jobject)user;
	JNIEnv *env = thread_env();
	if (!env || !sink || !g_on_event)
		return;
	jbyteArray text = bytes_of(env, ev->text, TEXT_MAX);
	if (!text) {
		(*env)->ExceptionClear(env);
		return;
	}
	(*env)->CallVoidMethod(env, sink, g_on_event, (jint)ev->type, (jint)ev->state, (jint)ev->err, text);
	if ((*env)->ExceptionCheck(env))
		(*env)->ExceptionClear(env);
	(*env)->DeleteLocalRef(env, text);
}

static const char *chars_of(JNIEnv *env, jstring s)
{
	return s ? (*env)->GetStringUTFChars(env, s, NULL) : NULL;
}

static void release_chars(JNIEnv *env, jstring s, const char *c)
{
	if (s && c)
		(*env)->ReleaseStringUTFChars(env, s, c);
}

static int resolve_sink_method(JNIEnv *env)
{
	if (g_on_event)
		return 1;
	jclass cls = (*env)->FindClass(env, "dev/ps5tools/remote/tailnet/TailnetNative$EventSink");
	if (!cls) {
		(*env)->ExceptionClear(env);
		return 0;
	}
	g_on_event = (*env)->GetMethodID(env, cls, "onEvent", "(III[B)V");
	(*env)->DeleteLocalRef(env, cls);
	if (!g_on_event) {
		(*env)->ExceptionClear(env);
		return 0;
	}
	return 1;
}

JNIEXPORT jint JNICALL Java_dev_ps5tools_remote_tailnet_TailnetNative_nativeStart(JNIEnv *env, jclass cls,
		jstring jdir, jstring jhost, jstring jurl, jstring jkey, jobject jsink)
{
	(void)cls;
	if (!jdir || !jurl || !jsink)
		return TN_E_ARG;
	pthread_mutex_lock(&g_lock);
	if (g_ctx) {
		pthread_mutex_unlock(&g_lock);
		return TN_E_STATE;
	}
	if (!resolve_sink_method(env)) {
		pthread_mutex_unlock(&g_lock);
		return TN_E_ARG;
	}
	const char *dir = chars_of(env, jdir);
	const char *host = chars_of(env, jhost);
	const char *url = chars_of(env, jurl);
	const char *key = chars_of(env, jkey);
	jobject sink = (*env)->NewGlobalRef(env, jsink);
	int r = TN_E_NOMEM;
	tn_ctx *ctx = NULL;
	if (dir && url && sink && (!jhost || host) && (!jkey || key)) {
		tn_config cfg;
		memset(&cfg, 0, sizeof cfg);
		cfg.state_dir = dir;
		cfg.control_url = url;
		cfg.auth_key = (key && *key) ? key : NULL;
		cfg.hostname = (host && *host) ? host : NULL;
		cfg.os = "android";
		cfg.app = "ps5-tools-remote";
		cfg.ephemeral = 0;
		cfg.verbose = 0;
		cfg.cb = on_event;
		cfg.user = sink;
		cfg.map_msg_max = 1u << 20;
		cfg.json_tokens_max = 16384;
		r = tn_create(&cfg, &ctx);
		if (r == TN_OK) {
			r = tn_start(ctx);
			if (r != TN_OK) {
				tn_destroy(ctx);
				ctx = NULL;
			}
		}
	}
	release_chars(env, jdir, dir);
	release_chars(env, jhost, host);
	release_chars(env, jurl, url);
	release_chars(env, jkey, key);
	if (r == TN_OK) {
		g_ctx = ctx;
		g_sink = sink;
	} else if (sink) {
		(*env)->DeleteGlobalRef(env, sink);
	}
	pthread_mutex_unlock(&g_lock);
	return r;
}

JNIEXPORT void JNICALL Java_dev_ps5tools_remote_tailnet_TailnetNative_nativeStop(JNIEnv *env, jclass cls)
{
	(void)cls;
	pthread_mutex_lock(&g_lock);
	tn_ctx *ctx = g_ctx;
	jobject sink = g_sink;
	g_ctx = NULL;
	g_sink = NULL;
	if (ctx)
		tn_destroy(ctx);
	if (sink)
		(*env)->DeleteGlobalRef(env, sink);
	pthread_mutex_unlock(&g_lock);
}

JNIEXPORT jint JNICALL Java_dev_ps5tools_remote_tailnet_TailnetNative_nativeReauth(JNIEnv *env, jclass cls)
{
	(void)env;
	(void)cls;
	pthread_mutex_lock(&g_lock);
	int r = g_ctx ? tn_reauth(g_ctx) : TN_E_STATE;
	pthread_mutex_unlock(&g_lock);
	return r;
}

JNIEXPORT void JNICALL Java_dev_ps5tools_remote_tailnet_TailnetNative_nativePause(JNIEnv *env, jclass cls)
{
	(void)env;
	(void)cls;
	pthread_mutex_lock(&g_lock);
	if (g_ctx)
		tn_pause(g_ctx);
	pthread_mutex_unlock(&g_lock);
}

JNIEXPORT void JNICALL Java_dev_ps5tools_remote_tailnet_TailnetNative_nativeResume(JNIEnv *env, jclass cls)
{
	(void)env;
	(void)cls;
	pthread_mutex_lock(&g_lock);
	if (g_ctx)
		tn_resume(g_ctx);
	pthread_mutex_unlock(&g_lock);
}

JNIEXPORT jint JNICALL Java_dev_ps5tools_remote_tailnet_TailnetNative_nativeMap(JNIEnv *env, jclass cls,
		jint proto, jint peer_ip, jint peer_port, jint want_port)
{
	(void)env;
	(void)cls;
	if ((proto != 6 && proto != 17) || peer_port <= 0 || peer_port > 65535 || want_port < 0 || want_port > 65535)
		return TN_E_ARG;
	pthread_mutex_lock(&g_lock);
	int r = TN_E_STATE;
	uint16_t local_port = 0;
	if (g_ctx)
		r = tn_map(g_ctx, (uint8_t)proto, (uint32_t)peer_ip, (uint16_t)peer_port, (uint16_t)want_port, &local_port);
	pthread_mutex_unlock(&g_lock);
	return r == TN_OK ? (jint)local_port : (jint)r;
}

JNIEXPORT void JNICALL Java_dev_ps5tools_remote_tailnet_TailnetNative_nativeUnmap(JNIEnv *env, jclass cls,
		jint proto, jint local_port)
{
	(void)env;
	(void)cls;
	if (proto < 0 || proto > 255 || local_port < 0 || local_port > 65535)
		return;
	pthread_mutex_lock(&g_lock);
	if (g_ctx)
		tn_unmap(g_ctx, (uint8_t)proto, (uint16_t)local_port);
	pthread_mutex_unlock(&g_lock);
}

typedef struct {
	uint8_t *p;
	size_t len, cap;
} wbuf;

static void put_u8(wbuf *b, uint8_t v)
{
	if (b->len < b->cap)
		b->p[b->len++] = v;
}

static void put_u16(wbuf *b, uint16_t v)
{
	put_u8(b, (uint8_t)(v >> 8));
	put_u8(b, (uint8_t)v);
}

static void put_u32(wbuf *b, uint32_t v)
{
	put_u16(b, (uint16_t)(v >> 16));
	put_u16(b, (uint16_t)v);
}

static void put_str(wbuf *b, const char *s, size_t max)
{
	size_t n = strnlen(s, max);
	put_u16(b, (uint16_t)n);
	for (size_t i = 0; i < n; i++)
		put_u8(b, (uint8_t)s[i]);
}

JNIEXPORT jbyteArray JNICALL Java_dev_ps5tools_remote_tailnet_TailnetNative_nativeStatus(JNIEnv *env, jclass cls)
{
	(void)cls;
	tn_peer_status *peers = calloc(PEER_CAP, sizeof *peers);
	if (!peers)
		return NULL;
	tn_status st;
	memset(&st, 0, sizeof st);
	pthread_mutex_lock(&g_lock);
	int r = g_ctx ? tn_get_status(g_ctx, &st, peers, PEER_CAP) : TN_E_STATE;
	pthread_mutex_unlock(&g_lock);
	if (r != TN_OK) {
		free(peers);
		return NULL;
	}
	uint32_t n = st.n_peers < PEER_CAP ? st.n_peers : PEER_CAP;
	size_t cap = 16 + 2 * (2 + TN_NAME_MAX) + sizeof st.login_url + (size_t)n * (8 + TN_NAME_MAX);
	uint8_t *mem = malloc(cap);
	if (!mem) {
		free(peers);
		return NULL;
	}
	wbuf b = { mem, 0, cap };
	put_u32(&b, (uint32_t)st.state);
	put_u32(&b, st.self_addr4);
	put_str(&b, st.self_name, sizeof st.self_name);
	put_str(&b, st.login_url, sizeof st.login_url);
	put_u32(&b, n);
	for (uint32_t i = 0; i < n; i++) {
		put_u32(&b, peers[i].addr4);
		put_u8(&b, peers[i].online ? 1 : 0);
		put_str(&b, peers[i].name, sizeof peers[i].name);
	}
	free(peers);
	jbyteArray out = (*env)->NewByteArray(env, (jsize)b.len);
	if (out)
		(*env)->SetByteArrayRegion(env, out, 0, (jsize)b.len, (const jbyte *)b.p);
	free(mem);
	return out;
}
