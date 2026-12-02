package com.nicomusic

import android.content.Context
import android.os.Handler
import android.os.Looper
import android.util.Log
import org.json.JSONArray
import org.json.JSONObject
import java.util.concurrent.Executors

/**
 * Implements the desktop shell's message protocol for the Android client.
 *
 * The shared UI is unchanged: it sends the same `add` / `start` / `play` /
 * `repeat` commands and expects the same state JSON back. Playback and source
 * resolution happen through the native library.
 */
class Session(context: Context, deliver: (String) -> Unit) {

    private val appContext = context.applicationContext
    /** Rebound when the activity is recreated; the service may outlive it. */
    var deliver: ((String) -> Unit)? = deliver
    /** Notified after every state publish so the notification can follow. */
    var onState: ((title: String, playing: Boolean, paused: Boolean) -> Unit)? = null

    private val library = Library(context)
    private val eqPath = java.io.File(context.filesDir, "equalizer.txt").absolutePath
    private var eqCatalog: String? = null
    private val caBundle = prepareCaBundle(context)
    private val handle = NativePlayer.create()
    private val worker = Executors.newSingleThreadExecutor()
    private val handler = Handler(Looper.getMainLooper())

    private var index = -1
    private var repeatMode = "off"
    private var queue: MutableList<Int> = mutableListOf()
    private var queuePos = -1
    @Volatile private var playing = false

    private val ticker = object : Runnable {
        override fun run() {
            if (!playing) return
            publish(withLibrary = false)
            handler.postDelayed(this, 700)
        }
    }

    init {
        // mpv cannot read Android's system CA store, and its ytdl hook would look
        // for a Python helper that does not exist here.
        command("set ytdl no")
        command("set tls-ca-file \"$caBundle\"")
        applyEqualizer(NativeEqualizer.load(eqPath), request = 0, publishIt = false)
    }

    private fun prepareCaBundle(context: Context): String {
        val target = java.io.File(context.filesDir, "cacert.pem")
        if (!target.exists() || target.length() < 1024) {
            runCatching {
                context.assets.open("cacert.pem").use { input ->
                    target.outputStream().use { input.copyTo(it) }
                }
            }
        }
        return target.absolutePath
    }

    val mpvAvailable: Boolean get() = handle != 0L
    val isPlaying: Boolean get() = playing && index >= 0

    fun close() {
        handler.removeCallbacks(ticker)
        worker.shutdownNow()
        if (handle != 0L) NativePlayer.destroy(handle)
    }

    // ------------------------------------------------------------- commands

    fun handle(message: String) {
        worker.execute {
            try {
                dispatch(message)
            } catch (e: Exception) {
                Log.w(TAG, "command failed: $message", e)
                publish(true, error = e.message)
            }
        }
    }

    private fun dispatch(message: String) {
        val space = message.indexOf(' ')
        val cmd = if (space < 0) message else message.substring(0, space)
        val arg = if (space < 0) "" else message.substring(space + 1).trim()

        when (cmd) {
            "ready" -> {
                if (arg.isNotEmpty()) repeatMode = arg
                publish(withLibrary = true)
            }
            "add" -> {
                importUrls(arg, startPlaying = false)
                publish(withLibrary = true)
            }
            "start" -> {
                importUrls(arg, startPlaying = true)
                publish(withLibrary = true)
            }
            "play" -> playIndex(arg.toIntOrNull() ?: return, rebuildQueue = false)
            "playset" -> playSelection(arg)
            "pause" -> togglePause()
            "resume" -> {
                command("set pause no")
                publish(withLibrary = false)
            }
            "pause-only" -> {
                command("set pause yes")
                publish(withLibrary = false)
            }
            "stop" -> {
                stopPlayback()
                index = -1
                publish(withLibrary = true)
            }
            "next" -> step(1)
            "prev" -> step(-1)
            "seek" -> arg.toIntOrNull()?.let { command("seek $it absolute") }
            "volume" -> arg.toIntOrNull()?.let { command("set volume ${it.coerceIn(0, 100)}") }
            "volume-step" -> stepVolume(arg.toIntOrNull() ?: 0)
            "repeat" -> {
                if (arg in setOf("off", "one", "all", "shuffle")) repeatMode = arg
                publish(withLibrary = false)
            }
            "remove" -> {
                val i = arg.toIntOrNull()
                if (i != null && library.removeAt(i)) {
                    if (i == index) stopPlayback()
                    index = -1
                    queue.clear()
                    queuePos = -1
                }
                publish(withLibrary = true)
            }
            "removeurls" -> {
                val urls = arg.split(Regex("\\s+")).filter { it.isNotEmpty() }.toSet()
                if (library.removeUrls(urls)) stopPlayback()
                index = -1
                publish(withLibrary = true)
            }
            "source-credential" -> handleCredential(arg)
            "eq-preview" -> {
                val filter = NativeEqualizer.preview(arg, eqPath)
                applyAfFilter(filter)
            }
            "eq-set" -> {
                val space = arg.indexOf(' ')
                if (space <= 0) return
                val request = arg.substring(0, space).toIntOrNull() ?: return
                val body = arg.substring(space + 1)
                val reply = NativeEqualizer.apply(body, eqPath)
                applyEqualizer(reply, request, publishIt = true)
            }
            "levels" -> deliver?.invoke("{\"levels\":null}")
            "debug" -> Log.d(TAG, "af=" + (NativePlayer.property(handle, "af") ?: "null") +
                    " volume=" + (NativePlayer.property(handle, "volume") ?: "null"))
            else -> Log.d(TAG, "ignoring command: $message")
        }
    }

    /**
     * Mirrors the desktop flow: `source-credential <request> <source> <op> [value]`.
     * The reply uses the same shape the shared UI already understands.
     */
    /** Pending credential request while the login page is open. */
    private var pendingCredential: Triple<String, String, String>? = null

    /** Called by LoginActivity when the user finishes (cookie null = cancelled). */
    fun loginFinished(source: String, cookie: String?) {
        val pending = pendingCredential ?: return
        pendingCredential = null
        val (request, pendingSource, _) = pending
        if (pendingSource != source) return
        if (cookie.isNullOrBlank()) {
            replyCredential(request, storedStatus(source))
            return
        }
        val code = NativeResolver.credentialAction(source, "save", cookie)
        replyCredential(request, if (code == 20) "saved" else "invalid")
        publish(withLibrary = false)
    }

    private fun storedStatus(source: String): String =
        if (NativeResolver.credentialAction(source, "status", "") == 20) "saved" else "empty"

    private fun replyCredential(request: String, status: String) {
        deliver?.invoke("{\"sourceCredential\":{\"id\":\"$request\",\"status\":\"$status\"}}")
    }

    /** Applies the C++ reply: update mpv's filter chain and publish the state. */
    private fun applyEqualizer(reply: String, request: Int, publishIt: Boolean) {
        val json = runCatching { JSONObject(reply) }.getOrNull() ?: return
        if (json.has("error")) {
            if (publishIt) deliver?.invoke("{\"equalizer\":{\"request\":$request,\"error\":" +
                    JSONObject.quote(json.optString("error")) + "}}")
            return
        }
        applyAfFilter(json.optString("filter"))
        if (json.has("presets")) eqCatalog = json.toString()
        if (publishIt) {
            json.put("request", request)
            if (request != 0) {
                json.remove("frequencies")
                json.remove("presets")
            }
            deliver?.invoke("{\"equalizer\":" + json.toString() + "}")
        }
    }

    /** mpv's `af` property carries the same graph the desktop builds. */
    private fun applyAfFilter(filter: String) {
        // Same shape as src/audio/player.cpp: a named filter that is replaced,
        // never stacked.
        command("af remove @nicomusic-eq")
        if (filter.isEmpty()) return
        if (!command("af add \"$filter\"")) Log.w(TAG, "equalizer filter rejected by mpv")
    }

    private fun handleCredential(arg: String) {
        val parts = arg.split(" ", limit = 4)
        if (parts.size < 3) return
        val request = parts[0]
        val source = parts[1]
        val action = parts[2]
        val value = parts.getOrElse(3) { "" }
        // Tapping 配置登录 opens the in-app login page instead of the paste box.
        if (action == "status" && (source == "netease" || source == "qqmusic") &&
            NativeResolver.credentialAction(source, "status", "") != 20
        ) {
            pendingCredential = Triple(request, source, action)
            val intent = android.content.Intent(appContext, LoginActivity::class.java)
                .putExtra(LoginActivity.EXTRA_SOURCE, source)
                .addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK)
            runCatching { appContext.startActivity(intent) }
            return
        }
        val status = when {
            source != "netease" && source != "qqmusic" -> "unavailable"
            action == "status" || action == "clear" || (action == "save" && value.isNotEmpty()) -> {
                when (NativeResolver.credentialAction(source, action, value)) {
                    20 -> "saved"
                    21 -> "empty"
                    22 -> "invalid"
                    else -> "failed"
                }
            }
            else -> "invalid"
        }
        deliver?.invoke("{\"sourceCredential\":{\"id\":\"$request\",\"status\":\"$status\"}}")
    }

    private fun importUrls(list: String, startPlaying: Boolean) {
        var first = -1
        list.split(Regex("[\\s]+"))
            .filter { it.startsWith("http://") || it.startsWith("https://") }
            .forEach { url ->
                val added = importOne(url) ?: return@forEach
                if (first < 0) first = added
            }
        if (startPlaying && first >= 0) playIndex(first, rebuildQueue = true)
    }

    /** Resolves title and cover before storing, so the list is usable offline. */
    private fun importOne(url: String): Int? {
        val source = Sources.idOf(url)
        if (source.isEmpty()) {
            Log.w(TAG, "unsupported source: $url")
            return null
        }
        var title = url
        var cover = ""
        val reply = NativeResolver.run(source, arrayOf("meta", url))
        runCatching {
            val json = JSONObject(reply)
            if (json.has("error")) {
                Log.w(TAG, "meta failed: $reply")
            } else {
                title = json.optString("title").ifBlank { url }
                cover = json.optString("thumbnail")
            }
        }
        return library.add(Track(url, title, cover, Sources.nameOf(url)))
    }

    private fun playIndex(target: Int, rebuildQueue: Boolean) {
        val track = library.at(target) ?: return
        if (rebuildQueue || queue.isEmpty() || !queue.contains(target)) {
            // Desktop lists are newest-first; the queue follows that order.
            queue = library.displayOrder().toMutableList()
            queuePos = queue.indexOf(target).coerceAtLeast(0)
        } else {
            queuePos = queue.indexOf(target).coerceAtLeast(0)
        }

        val source = Sources.idOf(track.url)
        val reply = NativeResolver.run(source, arrayOf("play", track.url))
        val json = JSONObject(reply)
        if (json.has("error")) {
            publish(withLibrary = false, error = json.optString("message", "无法播放"))
            return
        }
        val stream = json.optString("url")
        if (stream.isEmpty()) {
            publish(withLibrary = false, error = "解析器未返回播放地址")
            return
        }
        val headers = json.optJSONObject("http_headers")
        if (headers != null) {
            val fields = buildList {
                headers.keys().forEach { key -> add("$key: ${headers.optString(key)}") }
            }
            command("set http-header-fields \"${fields.joinToString(",")}\"")
        } else {
            command("set http-header-fields \"\"")
        }
        command("loadfile $stream")
        PlaybackService.start(appContext)
        // Temporary diagnostics: mpv is polled instead of evented, so log the
        // properties that explain a stuck "loading" state.
        handler.postDelayed({
            val keys = listOf("idle-active", "core-idle", "paused-for-cache", "path",
                              "audio-out-params", "current-ao", "media-title", "time-pos",
                              "demuxer-cache-time", "cache-buffering-state")
            Log.d(TAG, "mpv state: " + keys.joinToString { "$it=" + (NativePlayer.property(handle, it) ?: "null") })
        }, 4000)
        index = target
        playing = true
        handler.removeCallbacks(ticker)
        handler.post(ticker)
        publish(withLibrary = false)
    }

    private fun playSelection(arg: String) {
        val parts = arg.split(Regex("\\s+")).filter { it.isNotEmpty() }
        if (parts.size < 2) return
        val start = parts[0].toIntOrNull() ?: return
        val order = parts.drop(1).mapNotNull { it.toIntOrNull() }
        if (order.isEmpty()) return
        queue = order.toMutableList()
        queuePos = queue.indexOf(start).coerceAtLeast(0)
        playIndex(start, rebuildQueue = false)
    }

    private fun step(direction: Int) {
        if (queue.isEmpty()) return
        val next = when (repeatMode) {
            "shuffle" -> queue.indices.random()
            "one" -> queuePos
            else -> {
                var p = queuePos + direction
                if (p >= queue.size) p = if (repeatMode == "all") 0 else return
                if (p < 0) p = if (repeatMode == "all") queue.size - 1 else return
                p
            }
        }
        if (next !in queue.indices) return
        queuePos = next
        playIndex(queue[next], rebuildQueue = false)
    }

    private fun togglePause() {
        if (index < 0) return
        command("cycle pause")
        publish(withLibrary = false)
    }

    private fun stepVolume(delta: Int) {
        // Read the engine rather than the last snapshot so fast repeats accumulate.
        val current = NativePlayer.property(handle, "volume")?.toDoubleOrNull()?.toInt() ?: 70
        applyVolume((current + delta).coerceIn(0, 100))
    }

    private fun applyVolume(value: Int) {
        command("set volume $value")
        publish(withLibrary = false)
    }

    private fun stopPlayback() {
        command("stop")
        playing = false
        handler.removeCallbacks(ticker)
        PlaybackService.stop(appContext)
    }

    private fun command(text: String): Boolean {
        if (handle == 0L) return false
        val ok = NativePlayer.command(handle, text)
        if (!ok) Log.w(TAG, "mpv rejected: ${text.take(120)}")
        return ok
    }

    // ------------------------------------------------------------- publishing

    private fun publish(withLibrary: Boolean, error: String? = null) {
        val json = JSONObject()
        val pos = if (index >= 0) NativePlayer.property(handle, "time-pos")?.toDoubleOrNull() else null
        val duration = if (index >= 0) NativePlayer.property(handle, "duration")?.toDoubleOrNull() else null
        val paused = index >= 0 && NativePlayer.property(handle, "pause") == "yes"
        val volume = NativePlayer.property(handle, "volume")?.toDoubleOrNull()?.toInt() ?: 70
        val title = if (index >= 0) NativePlayer.property(handle, "media-title") ?: "" else ""

        json.put("index", index)
        json.put("elapsed", pos?.toInt() ?: -1)
        json.put("duration", duration?.toInt() ?: -1)
        json.put("volume", volume)
        json.put("paused", paused)
        json.put("playing", playing && !paused)
        json.put("title", title)
        json.put("repeat", repeatMode)
        json.put("canPrev", queue.size > 1)
        json.put("canNext", queue.size > 1)

        if (withLibrary) {
            val tracks = JSONArray()
            library.all().forEach { track ->
                tracks.put(
                    JSONObject()
                        .put("source", track.source)
                        .put("url", track.url)
                        .put("name", track.name)
                        .put("thumbnail", track.thumbnail)
                )
            }
            json.put("tracks", tracks)
            json.put("sources", sourcesJson())
            json.put("focusPresets", JSONArray())
        }

        if (error != null) json.put("error", error)
        deliver?.invoke(json.toString())
        onState?.invoke(title, json.optBoolean("playing"), json.optBoolean("paused"))
    }

    /** The built-in resolvers presented with the same shape as desktop plugins. */
    private fun sourcesJson(): JSONArray {
        val array = JSONArray()
        array.put(sourceJson("bilibili", "哔哩哔哩", null))
        array.put(sourceJson("netease", "网易云音乐", credentialHelp("网易云音乐")))
        array.put(sourceJson("qqmusic", "QQ 音乐", credentialHelp("QQ 音乐")))
        array.put(sourceJson("fivesing", "5sing 音乐", null))
        return array
    }

    private fun sourceJson(id: String, name: String, credential: JSONObject?): JSONObject {
        val item = JSONObject()
            .put("id", id)
            .put("name", name)
            .put("version", "")
            .put("hasHome", true)
            .put("page", false)
            .put("icon", "")
            .put("revision", "")
            .put("extensions", JSONArray())
        if (credential != null) item.put("credentialSettings", credential)
        return item
    }

    private fun credentialHelp(label: String): JSONObject = JSONObject()
        .put("title", "$label 登录凭据")
        .put("help", "在浏览器登录 $label 网页版，复制请求头里的整行 Cookie 粘贴到下面。凭据只保存在本机应用私有目录。")
        .put("label", "Cookie")
        .put("placeholder", "粘贴 Cookie 或其中的登录字段")

    companion object {
        private const val TAG = "NicoMusicSession"
    }
}
