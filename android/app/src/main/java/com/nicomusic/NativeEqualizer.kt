package com.nicomusic

/**
 * Equalizer bridge (src/android/equalizer_jni.cpp). The desktop shell applies the
 * same filter graph to mpv's `af`, so presets and custom curves behave identically.
 */
object NativeEqualizer {
    init {
        System.loadLibrary("nicomusic")
    }

    /** Validates, persists and returns {mode, custom, filter, frequencies, presets}. */
    @JvmStatic external fun apply(args: String, path: String): String

    /** Reads the saved settings and the catalog. */
    @JvmStatic external fun load(path: String): String

    /** Transient preview; returns only the filter string. */
    @JvmStatic external fun preview(args: String, path: String): String
}
