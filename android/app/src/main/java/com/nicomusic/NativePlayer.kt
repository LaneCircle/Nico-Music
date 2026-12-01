package com.nicomusic

/** Thin wrapper over the libmpv bridge in src/android/mpv_jni.cpp. */
object NativePlayer {
    init {
        System.loadLibrary("nicomusic")
    }

    @JvmStatic external fun create(): Long
    @JvmStatic external fun command(handle: Long, command: String): Boolean
    @JvmStatic external fun setOption(handle: Long, name: String, value: String): Boolean
    @JvmStatic external fun property(handle: Long, name: String): String?
    @JvmStatic external fun destroy(handle: Long)
    @JvmStatic external fun clientApiVersion(): Int
}
