package com.nicomusic

/**
 * Calls the C++ source resolvers (src/android/resolver_jni.cpp).
 *
 * The reply is the same single-line JSON the desktop plugin helpers print, for
 * example {"url":"..."} or {"error":"auth_required","message":"..."}.
 */
object NativeResolver {
    init {
        System.loadLibrary("nicomusic")
    }

    private val loaded = arrayOf("netease", "qqmusic", "fivesing", "bilibili")

    @JvmStatic external fun run(name: String, args: Array<String>): String

    /** Returns 20 saved, 21 empty, 22 invalid, 23 failed (same codes as the desktop helpers). */
    @JvmStatic external fun credentialAction(name: String, action: String, value: String): Int

    fun isSupported(name: String) = loaded.contains(name)
}
