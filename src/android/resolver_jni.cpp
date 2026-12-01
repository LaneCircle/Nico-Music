// JNI entry points for the four source resolvers.
//
// Kotlin calls NativeResolver.run(name, args) and gets the same single-line JSON
// the desktop plugins receive from their helper executables.
#include <jni.h>

#include <string>
#include <vector>

#include "resolver.hpp"

namespace {

std::string fromJava(JNIEnv* env, jstring value) {
    if (!value) return std::string();
    const char* chars = env->GetStringUTFChars(value, nullptr);
    std::string out = chars ? chars : "";
    if (chars) env->ReleaseStringUTFChars(value, chars);
    return out;
}

} // namespace

extern "C" JNIEXPORT jstring JNICALL
Java_com_nicomusic_NativeResolver_run(JNIEnv* env, jclass, jstring name, jobjectArray arguments) {
    std::vector<std::string> args;
    if (arguments) {
        const jsize count = env->GetArrayLength(arguments);
        for (jsize i = 0; i < count; ++i) {
            auto item = static_cast<jstring>(env->GetObjectArrayElement(arguments, i));
            args.push_back(fromJava(env, item));
            if (item) env->DeleteLocalRef(item);
        }
    }

    const std::string source = fromJava(env, name);
    std::string reply;
    int code = 23;
    if (source == "netease") code = res::neteaseRun(args, reply);
    else if (source == "qqmusic") code = res::qqmusicRun(args, reply);
    else if (source == "fivesing") code = res::fivesingRun(args, reply);
    else if (source == "bilibili") code = res::bilibiliRun(args, reply);
    else reply = "{\"error\":\"resolve_failed\",\"message\":\"未知音源\"}";

    if (reply.empty())
        reply = "{\"error\":\"resolve_failed\",\"message\":\"解析器返回空结果\",\"exit\":" +
                std::to_string(code) + "}";
    return env->NewStringUTF(reply.c_str());
}

// In-process credential commands: the secret arrives as an argument instead of stdin.
extern "C" JNIEXPORT jint JNICALL
Java_com_nicomusic_NativeResolver_credentialAction(JNIEnv* env, jclass, jstring name,
                                                   jstring action, jstring value) {
    const std::string source = fromJava(env, name);
    const std::string op = fromJava(env, action);
    const std::string secret = fromJava(env, value);
    res::CredentialResult result;
    if (source == "netease") result = res::neteaseCredential(op, secret);
    else if (source == "qqmusic") result = res::qqmusicCredential(op, secret);
    else result = res::CredentialResult::Invalid;
    switch (result) {
    case res::CredentialResult::Saved: return 20;
    case res::CredentialResult::Empty: return 21;
    case res::CredentialResult::Invalid: return 22;
    default: return 23;
    }
}

// Credential commands share the same argv contract as the desktop helpers.
extern "C" JNIEXPORT jint JNICALL
Java_com_nicomusic_NativeResolver_credential(JNIEnv* env, jclass, jstring name, jstring command) {
    const std::string source = fromJava(env, name);
    std::vector<std::string> args{fromJava(env, command)};
    std::string reply;
    if (source == "netease") return res::neteaseRun(args, reply);
    if (source == "qqmusic") return res::qqmusicRun(args, reply);
    return 23;
}
