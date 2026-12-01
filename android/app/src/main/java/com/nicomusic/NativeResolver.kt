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

    @JvmStatic external fun credential(name: String, command: String): Int

    fun isSupported(name: String) = loaded.contains(name)
}
