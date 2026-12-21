#include "fg_input.h"
#include "fg_output.h"

#include <android/log.h>
#include <android/native_window_jni.h>
#include <dlfcn.h>
#include <jni.h>

namespace {

struct Pipeline {
    FgCore core;
    FgInput input{core};
    FgOutput output{core};
};

Pipeline *from(jlong handle)
{
    return reinterpret_cast<Pipeline *>(static_cast<intptr_t>(handle));
}

constexpr jint kNone = 0;
constexpr jint kFrame = 1;
constexpr jint kResized = 2;
constexpr jint kFailed = 3;

}

extern "C" JNIEXPORT jlong JNICALL Java_dev_ps5tools_remote_play_FrameGenNative_nativeOpen(JNIEnv *, jclass, jint width, jint height)
{
    void *loader = dlopen("libvulkan.so", RTLD_NOW);
    auto lookup = loader ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(loader, "vkGetInstanceProcAddr")) : nullptr;
    if (!lookup)
        return 0;
    auto *pipeline = new Pipeline;
    const bool ok = pipeline->core.open(lookup, {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME},
                                        {VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME,
                                         VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME},
                                        {VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME}, 0) &&
                    pipeline->core.resize(static_cast<uint32_t>(width), static_cast<uint32_t>(height)) &&
                    pipeline->input.open(static_cast<uint32_t>(width), static_cast<uint32_t>(height));
    __android_log_print(ANDROID_LOG_INFO, "ps5t-framegen", "%s: %s", pipeline->core.adapter_name.c_str(), ok ? "ready" : "unsupported");
    if (ok)
        return static_cast<jlong>(reinterpret_cast<intptr_t>(pipeline));
    delete pipeline;
    return 0;
}

extern "C" JNIEXPORT jobject JNICALL Java_dev_ps5tools_remote_play_FrameGenNative_nativeInput(JNIEnv *env, jclass, jlong handle)
{
    return ANativeWindow_toSurface(env, from(handle)->input.window());
}

extern "C" JNIEXPORT jboolean JNICALL Java_dev_ps5tools_remote_play_FrameGenNative_nativeShow(JNIEnv *env, jclass, jlong handle, jobject surface)
{
    ANativeWindow *window = ANativeWindow_fromSurface(env, surface);
    if (!window)
        return JNI_FALSE;
    const bool ok = from(handle)->output.open(window);
    ANativeWindow_release(window);
    return ok ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL Java_dev_ps5tools_remote_play_FrameGenNative_nativeHide(JNIEnv *, jclass, jlong handle)
{
    from(handle)->output.close();
}

extern "C" JNIEXPORT jboolean JNICALL Java_dev_ps5tools_remote_play_FrameGenNative_nativeTimed(JNIEnv *, jclass, jlong handle)
{
    return from(handle)->output.timed() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jint JNICALL Java_dev_ps5tools_remote_play_FrameGenNative_nativeNext(JNIEnv *env, jclass, jlong handle, jint timeout_ms,
                                                                                           jlongArray timing, jfloatArray change)
{
    Pipeline *p = from(handle);
    FgInput::Frame frame;
    switch (p->input.next(timeout_ms, &frame)) {
    case FgInput::Next::none:
        return kNone;
    case FgInput::Next::failed:
        return kFailed;
    case FgInput::Next::frame:
        break;
    }
    jint status = kFrame;
    bool ok = true;
    if (frame.width != p->core.width || frame.height != p->core.height) {
        status = kResized;
        ok = p->core.resize(frame.width, frame.height) && p->output.rebuild();
    }
    FgChange seen;
    ok = ok && p->core.ingest(frame.source, &seen);
    p->input.done(frame);
    if (!ok)
        return kFailed;
    const jlong times[2] = {frame.timestamp, frame.waiting};
    const jfloat changes[3] = {seen.mean, seen.peak, seen.histogram};
    env->SetLongArrayRegion(timing, 0, 2, times);
    env->SetFloatArrayRegion(change, 0, 3, changes);
    return status;
}

extern "C" JNIEXPORT void JNICALL Java_dev_ps5tools_remote_play_FrameGenNative_nativeAccept(JNIEnv *, jclass, jlong handle)
{
    from(handle)->core.accept();
}

extern "C" JNIEXPORT jint JNICALL Java_dev_ps5tools_remote_play_FrameGenNative_nativeGenerate(JNIEnv *, jclass, jlong handle, jlong timeout_ns)
{
    return static_cast<jint>(from(handle)->core.generate(timeout_ns > 0 ? static_cast<uint64_t>(timeout_ns) : 0));
}

extern "C" JNIEXPORT jint JNICALL Java_dev_ps5tools_remote_play_FrameGenNative_nativePresent(JNIEnv *, jclass, jlong handle, jboolean generated,
                                                                                              jlong at_ns)
{
    return static_cast<jint>(from(handle)->output.show(generated ? FgPicture::generated : FgPicture::real, at_ns > 0 ? static_cast<uint64_t>(at_ns) : 0));
}

extern "C" JNIEXPORT void JNICALL Java_dev_ps5tools_remote_play_FrameGenNative_nativeClose(JNIEnv *, jclass, jlong handle)
{
    delete from(handle);
}
