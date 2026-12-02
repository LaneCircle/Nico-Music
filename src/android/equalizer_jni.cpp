// JNI bridge for the equalizer, reusing src/audio/equalizer.cpp on Android.
//
// The desktop shell renders the filter graph into mpv's `af` property; the same
// filter string is applied here through the libmpv bridge.
#include <jni.h>

#include <string>

#include "equalizer.hpp"
#include "json.hpp"

namespace {

std::string fromJava(JNIEnv* env, jstring value) {
    if (!value) return std::string();
    const char* chars = env->GetStringUTFChars(value, nullptr);
    std::string out = chars ? chars : "";
    if (chars) env->ReleaseStringUTFChars(value, chars);
    return out;
}

std::string settingsJson(const eq::Settings& settings, const std::string& filter, bool catalog) {
    std::string json = "{\"mode\":" + json::quote(settings.mode) +
                       ",\"custom\":[" + eq::values(settings.custom, ',') + "]" +
                       ",\"filter\":" + json::quote(filter);
    if (catalog) {
        json += ",\"frequencies\":[";
        for (std::size_t i = 0; i < eq::frequencies.size(); ++i) {
            if (i) json += ',';
            json += std::to_string(eq::frequencies[i]);
        }
        json += "],\"presets\":[";
        std::size_t index = 0;
        for (const auto& preset : eq::presets) {
            if (index++) json += ',';
            json += "{\"id\":" + json::quote(preset.id) +
                    ",\"label\":" + json::quote(preset.label) +
                    ",\"curve\":[" + eq::values(preset.curve, ',') + "]}";
        }
        json += ']';
    }
    return json + "}";
}

} // namespace

extern "C" JNIEXPORT jstring JNICALL
Java_com_nicomusic_NativeEqualizer_apply(JNIEnv* env, jclass, jstring args, jstring path) {
    try {
        eq::Settings settings = eq::load(fromJava(env, path));
        eq::Settings next = settings.changed(fromJava(env, args));
        eq::save(fromJava(env, path), next);
        const eq::Curve* curve = next.active();
        std::string filter = curve ? eq::filter(*curve) : std::string();
        return env->NewStringUTF(settingsJson(next, filter, true).c_str());
    } catch (const std::exception& error) {
        std::string json = std::string("{\"error\":") + json::quote(error.what()) + "}";
        return env->NewStringUTF(json.c_str());
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_nicomusic_NativeEqualizer_load(JNIEnv* env, jclass, jstring path) {
    eq::Settings settings = eq::load(fromJava(env, path));
    const eq::Curve* curve = settings.active();
    std::string filter = curve ? eq::filter(*curve) : std::string();
    return env->NewStringUTF(settingsJson(settings, filter, true).c_str());
}

// Applies the transient preview without persisting; returns the filter string.
extern "C" JNIEXPORT jstring JNICALL
Java_com_nicomusic_NativeEqualizer_preview(JNIEnv* env, jclass, jstring args, jstring path) {
    try {
        eq::Settings settings = eq::load(fromJava(env, path));
        eq::Settings next = settings.changed(fromJava(env, args));
        const eq::Curve* curve = next.active();
        std::string filter = curve ? eq::filter(*curve) : std::string();
        return env->NewStringUTF(filter.c_str());
    } catch (const std::exception&) {
        return env->NewStringUTF("");
    }
}
