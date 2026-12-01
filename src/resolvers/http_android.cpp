// Android HTTP implementation backed by java.net.HttpURLConnection.
//
// Android ships no libcurl, and building one would drag in a TLS stack. Routing
// through the platform HTTP client keeps the resolver code identical while
// reusing the system trust store.
//
// The Kotlin side provides:
//   package com.nicomusic;
//   final class NativeHttp {
//       static String[] get(String url, String referer, String cookie,
//                           String range, int timeoutMs, String body, String contentType);
//   }
// returning {status, location, body}.
#include "http.hpp"

#ifdef __ANDROID__

#include <jni.h>

#include <mutex>

namespace {

JavaVM* gVm = nullptr;
jclass gClass = nullptr;
jmethodID gGet = nullptr;
std::mutex gMutex;

const char* const kClass = "com/nicomusic/NativeHttp";
const char* const kSignature = "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;"
                               "Ljava/lang/String;ILjava/lang/String;Ljava/lang/String;)"
                               "[Ljava/lang/String;";

bool ensureReady(JNIEnv* env) {
    if (gClass && gGet) return true;
    jclass local = env->FindClass(kClass);
    if (!local) {
        env->ExceptionClear();
        return false;
    }
    gGet = env->GetStaticMethodID(local, "get", kSignature);
    if (!gGet) {
        env->ExceptionClear();
        env->DeleteLocalRef(local);
        return false;
    }
    gClass = static_cast<jclass>(env->NewGlobalRef(local));
    env->DeleteLocalRef(local);
    return true;
}

struct Env {
    JNIEnv* env = nullptr;
    bool attached = false;
    ~Env() {
        if (attached && gVm) gVm->DetachCurrentThread();
    }
};

bool acquire(Env& holder) {
    if (!gVm) return false;
    jint code = gVm->GetEnv(reinterpret_cast<void**>(&holder.env), JNI_VERSION_1_6);
    if (code == JNI_EDETACHED) {
        if (gVm->AttachCurrentThread(&holder.env, nullptr) != JNI_OK) return false;
        holder.attached = true;
    } else if (code != JNI_OK) {
        return false;
    }
    return holder.env != nullptr;
}

jstring toJava(JNIEnv* env, const std::string& text) {
    if (text.empty()) return nullptr;
    return env->NewStringUTF(text.c_str());
}

std::string fromJava(JNIEnv* env, jstring value) {
    if (!value) return std::string();
    const char* chars = env->GetStringUTFChars(value, nullptr);
    std::string out = chars ? chars : "";
    if (chars) env->ReleaseStringUTFChars(value, chars);
    return out;
}

} // namespace

// Called once from JNI_OnLoad in the app's native library.
extern "C" jint JNI_OnLoad(JavaVM* vm, void*) {
    gVm = vm;
    return JNI_VERSION_1_6;
}

namespace http {

Response get(const Request& request) {
    Response out;
    std::lock_guard<std::mutex> lock(gMutex);
    Env holder;
    if (!acquire(holder)) {
        out.error = Error::Network;
        return out;
    }
    JNIEnv* env = holder.env;
    if (!ensureReady(env)) {
        out.error = Error::Network;
        return out;
    }

    jstring url = toJava(env, request.url);
    jstring referer = toJava(env, request.referer);
    jstring cookie = toJava(env, request.cookie);
    jstring range = toJava(env, request.range);
    jstring body = toJava(env, request.body);
    jstring contentType = toJava(env, request.contentType);

    auto result = static_cast<jobjectArray>(env->CallStaticObjectMethod(
        gClass, gGet, url, referer, cookie, range, jint(request.timeoutMs), body, contentType));
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        out.error = Error::Network;
    } else if (!result) {
        out.error = Error::Network;
    } else {
        const jsize count = env->GetArrayLength(result);
        auto element = [&](jsize index) -> std::string {
            if (index >= count) return std::string();
            auto value = static_cast<jstring>(env->GetObjectArrayElement(result, index));
            std::string text = fromJava(env, value);
            if (value) env->DeleteLocalRef(value);
            return text;
        };
        out.status = std::atoi(element(0).c_str());
        out.location = element(1);
        out.body = element(2);
        env->DeleteLocalRef(result);
    }

    for (jstring value : {url, referer, cookie, range, body, contentType})
        if (value) env->DeleteLocalRef(value);
    return out;
}

} // namespace http

#endif // __ANDROID__
