package com.nicomusic

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject
import java.io.File

/** A track as the shared UI expects it. */
data class Track(
    val url: String,
    val name: String,
    val thumbnail: String,
    val source: String
)

/**
 * Local library for the Android client.
 *
 * The desktop build keeps a TSV; here the list is small enough to store as JSON
 * in app-private storage. Import order is preserved and shown newest first,
 * matching the desktop lists.
 */
class Library(context: Context) {

    private val file = File(context.filesDir, "library.json")
    private val tracks = mutableListOf<Track>()

    init {
        load()
    }

    val size: Int get() = tracks.size

    fun all(): List<Track> = tracks

    fun at(index: Int): Track? = tracks.getOrNull(index)

    fun indexOf(url: String): Int = tracks.indexOfFirst { it.url == url }

    /** Adds a track unless the URL is already present; returns its index. */
    fun add(track: Track): Int {
        val existing = indexOf(track.url)
        if (existing >= 0) {
            if (tracks[existing].name.isBlank() && track.name.isNotBlank()) {
                tracks[existing] = track
                save()
            }
            return existing
        }
        tracks.add(track)
        save()
        return tracks.lastIndex
    }

    fun removeAt(index: Int): Boolean {
        if (index !in tracks.indices) return false
        tracks.removeAt(index)
        save()
        return true
    }

    /** Restores a snapshot for undo/redo. */
    fun replaceAll(next: List<Track>) {
        tracks.clear()
        tracks.addAll(next)
        save()
    }

    fun removeUrls(urls: Set<String>): Boolean {
        val removed = tracks.removeAll { it.url in urls }
        if (removed) save()
        return removed
    }

    /** Display order used by the UI: newest import first. */
    fun displayOrder(): List<Int> = tracks.indices.reversed().toList()

    private fun load() {
        if (!file.exists()) return
        try {
            val array = JSONArray(file.readText(Charsets.UTF_8))
            for (i in 0 until array.length()) {
                val item = array.getJSONObject(i)
                tracks.add(
                    Track(
                        url = item.optString("url"),
                        name = item.optString("name"),
                        thumbnail = item.optString("thumbnail"),
                        source = item.optString("source")
                    )
                )
            }
        } catch (_: Exception) {
            // A corrupt library must not stop the app from starting.
        }
    }

    private fun save() {
        val array = JSONArray()
        tracks.forEach { track ->
            array.put(
                JSONObject()
                    .put("url", track.url)
                    .put("name", track.name)
                    .put("thumbnail", track.thumbnail)
                    .put("source", track.source)
            )
        }
        runCatching { file.writeText(array.toString(), Charsets.UTF_8) }
    }
}

/** Maps a page URL to the resolver that can handle it. */
object Sources {

    internal data class Entry(val id: String, val name: String, val hosts: List<String>)

    private val entries = listOf(
        Entry("netease", "网易云音乐", listOf("music.163.com", "y.music.163.com", "163cn.tv")),
        Entry("qqmusic", "QQ 音乐", listOf("y.qq.com", "c6.y.qq.com", "i.y.qq.com")),
        Entry("fivesing", "5sing 音乐", listOf("5sing.kugou.com")),
        Entry("bilibili", "哔哩哔哩", listOf("www.bilibili.com", "bilibili.com", "m.bilibili.com", "b23.tv"))
    )

    internal fun match(url: String): Entry? {
        val host = runCatching { java.net.URI(url).host?.lowercase() }.getOrNull() ?: return null
        return entries.firstOrNull { entry ->
            entry.hosts.any { host == it || host.endsWith(".$it") }
        }
    }

    fun idOf(url: String): String = match(url)?.id ?: ""

    fun nameOf(url: String): String = match(url)?.name ?: ""
}
