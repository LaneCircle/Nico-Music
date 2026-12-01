// Minimal libmpv wrapper for the Android player.
//
// The mobile build plays audio only, so the video output is disabled and audio
// goes through mpv's audiotrack/OpenSLES output. Everything else (seeking,
// volume, equalizer) is driven with mpv_command_string from the UI bridge.
//
// Java side:
//   package com.nicomusic;
//   final class NativePlayer {
//       static native long create();
//       static native boolean command(long handle, String command);
//       static native boolean setOption(long handle, String name, String value);
//       static native String property(long handle, String name);
//       static native void destroy(long handle);
//   }

#include <jni.h>

#include <android/log.h>
#include <mpv/client.h>

#include <atomic>
#include <string>
#include <thread>

namespace {

std::string asString(JNIEnv* env, jstring value) {
    if (!value) return std::string();
    const char* chars = env->GetStringUTFChars(value, nullptr);
    std::string out = chars ? chars : "";
    if (chars) env->ReleaseStringUTFChars(value, chars);
    return out;
}

mpv_handle* handleOf(jlong handle) { return reinterpret_cast<mpv_handle*>(handle); }

const char* const kLogTag = "NicoMusicMpv";

// libmpv only reports load failures through events, so a small watcher thread
// mirrors the interesting ones into logcat.
std::thread* startWatcher(mpv_handle* mpv) {
    return new std::thread([mpv]() {
        for (;;) {
            mpv_event* event = mpv_wait_event(mpv, -1);
            if (!event || event->event_id == MPV_EVENT_NONE) break;
            if (event->event_id == MPV_EVENT_SHUTDOWN) break;
            if (event->event_id == MPV_EVENT_LOG_MESSAGE) {
                auto* message = static_cast<mpv_event_log_message*>(event->data);
                __android_log_print(ANDROID_LOG_DEBUG, kLogTag, "[%s] %s: %s",
                                    message->prefix ? message->prefix : "-",
                                    message->level ? message->level : "-", message->text);
            } else if (event->event_id == MPV_EVENT_END_FILE) {
                auto* end = static_cast<mpv_event_end_file*>(event->data);
                __android_log_print(ANDROID_LOG_DEBUG, kLogTag,
                                    "end-file reason=%d error=%d", int(end->reason), end->error);
            } else if (event->event_id == MPV_EVENT_FILE_LOADED) {
                __android_log_print(ANDROID_LOG_DEBUG, kLogTag, "file-loaded");
            }
        }
    });
}

} // namespace

extern "C" {

JNIEXPORT jlong JNICALL
Java_com_nicomusic_NativePlayer_create(JNIEnv*, jclass) {
    mpv_handle* mpv = mpv_create();
    if (!mpv) return 0;
    // Audio only; the UI renders text and artwork itself.
    mpv_set_option_string(mpv, "vo", "null");
    mpv_set_option_string(mpv, "ao", "opensles");
    mpv_set_option_string(mpv, "audio-display", "no");
    mpv_set_option_string(mpv, "idle", "yes");
    mpv_set_option_string(mpv, "keep-open", "yes");
    mpv_set_option_string(mpv, "terminal", "no");
    mpv_set_option_string(mpv, "config", "no");
    if (mpv_initialize(mpv) < 0) {
        mpv_terminate_destroy(mpv);
        return 0;
    }
    mpv_request_log_messages(mpv, "info");
    startWatcher(mpv);
    return reinterpret_cast<jlong>(mpv);
}

JNIEXPORT jboolean JNICALL
Java_com_nicomusic_NativePlayer_command(JNIEnv* env, jclass, jlong handle, jstring command) {
    mpv_handle* mpv = handleOf(handle);
    if (!mpv) return JNI_FALSE;
    return mpv_command_string(mpv, asString(env, command).c_str()) >= 0 ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_nicomusic_NativePlayer_setOption(JNIEnv* env, jclass, jlong handle, jstring name,
                                          jstring value) {
    mpv_handle* mpv = handleOf(handle);
    if (!mpv) return JNI_FALSE;
    return mpv_set_option_string(mpv, asString(env, name).c_str(), asString(env, value).c_str()) >= 0
               ? JNI_TRUE
               : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_com_nicomusic_NativePlayer_property(JNIEnv* env, jclass, jlong handle, jstring name) {
    mpv_handle* mpv = handleOf(handle);
    if (!mpv) return nullptr;
    char* value = mpv_get_property_string(mpv, asString(env, name).c_str());
    if (!value) return nullptr;
    jstring out = env->NewStringUTF(value);
    mpv_free(value);
    return out;
}

JNIEXPORT void JNICALL
Java_com_nicomusic_NativePlayer_destroy(JNIEnv*, jclass, jlong handle) {
    mpv_handle* mpv = handleOf(handle);
    if (mpv) mpv_terminate_destroy(mpv);
}

// Allows the Kotlin layer to verify the bundled libmpv before building the player.
JNIEXPORT jint JNICALL
Java_com_nicomusic_NativePlayer_clientApiVersion(JNIEnv*, jclass) {
    return int(mpv_client_api_version());
}

} // extern "C"
