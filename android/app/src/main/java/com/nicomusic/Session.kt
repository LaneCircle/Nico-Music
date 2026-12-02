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
    /** Shows the per-source help sheet; the UI's source entries otherwise do nothing. */
    var onSourceInfo: ((sourceId: String) -> Unit)? = null

    private val library = Library(context)
    private val eqPath = java.io.File(context.filesDir, "equalizer.txt").absolutePath
    private var eqCatalog: String? = null
    // Library edit history for the UI's undo/redo buttons.
    private data class Edit(
        val id: String,
        val kind: String,
        val count: Int,
        val before: List<Track>,
        val after: List<Track>
    )
    private val history = mutableListOf<Edit>()
    private var editSeq = 0
    private var editBefore: List<Track>? = null
    private var editKind = ""
    private var editCount = 1
    private var pendingEdit: JSONObject? = null
    private var pendingHistory: JSONObject? = null
    private var pendingCollection: List<Pair<String, String>>? = null
    private var collectionId = 0
    private var collectionSource = ""
    private val caBundle = prepareCaBundle(context)
    private val handle = NativePlayer.create()
    private val worker = Executors.newSingleThreadExecutor()
    private val handler = Handler(Looper.getMainLooper())

    private var index = -1
    private var repeatMode = "off"
    private var queue: MutableList<Int> = mutableListOf()
    private var queuePos = -1
    // Shuffle bag: every track once before any repeats, like the desktop client.
    private var shuffleOrder: MutableList<Int> = mutableListOf()
    private var shufflePos = -1
    // Audio focus: pause when another app or a call takes over, resume afterwards.
    private val audioManager =
        appContext.getSystemService(android.content.Context.AUDIO_SERVICE) as android.media.AudioManager
    private var focusRequest: android.media.AudioFocusRequest? = null
    private var resumeOnGain = false
    private var duckedVolume: Int? = null
    private var noisyReceiver: android.content.BroadcastReceiver? = null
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
        registerNoisyReceiver()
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
        abandonFocus()
        noisyReceiver?.let { runCatching { appContext.unregisterReceiver(it) } }
        noisyReceiver = null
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
                beginEdit("import", 1)
                importUrls(arg, startPlaying = false)
                endEdit()
                publish(withLibrary = true)
            }
            "start" -> {
                beginEdit("import", 1)
                importUrls(arg, startPlaying = true)
                endEdit()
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
                beginEdit("delete", 1)
                val i = arg.toIntOrNull()
                if (i != null && library.removeAt(i)) {
                    if (i == index) stopPlayback()
                    index = -1
                    queue.clear()
                    queuePos = -1
                }
                endEdit()
                publish(withLibrary = true)
            }
            "removeurls" -> {
                val urls = arg.split(Regex("\\s+")).filter { it.isNotEmpty() }.toSet()
                beginEdit("delete", urls.size)
                if (library.removeUrls(urls)) stopPlayback()
                index = -1
                endEdit()
                publish(withLibrary = true)
            }
            "source" -> {
                val id = arg.trim()
                if (id.isNotEmpty()) handler.post { onSourceInfo?.invoke(id) }
            }
            "project" -> Unit
            "source-credential" -> handleCredential(arg)
            // Debug-only path (reachable through the `cmd:` share hook) that skips
            // the UI confirmation so the import pipeline can be tested on device.
            "import-force" -> forceImport(arg)
            "source-collection" -> beginCollection(arg)
            "collection-decision" -> decideCollection(arg)
            "history-apply" -> applyHistory(arg)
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

    /** 20 = saved, 21 = empty, other = unsupported. */
    fun credentialStatus(source: String): Int =
        if (source == "netease" || source == "qqmusic")
            NativeResolver.credentialAction(source, "status", "") else -1

    private fun storedStatus(source: String): String =
        if (NativeResolver.credentialAction(source, "status", "") == 20) "saved" else "empty"

    private fun replyCredential(request: String, status: String) {
        deliver?.invoke("{\"sourceCredential\":{\"id\":\"$request\",\"status\":\"$status\"}}")
    }

    private fun registerNoisyReceiver() {
        // Fires when headphones are unplugged or a Bluetooth sink disconnects.
        val receiver = object : android.content.BroadcastReceiver() {
            override fun onReceive(context: android.content.Context?, intent: android.content.Intent?) {
                if (intent?.action != android.media.AudioManager.ACTION_AUDIO_BECOMING_NOISY) return
                Log.d(TAG, "audio becoming noisy: pausing")
                if (index >= 0) {
                    command("set pause yes")
                    playing = false
                    handler.removeCallbacks(ticker)
                    publish(withLibrary = false)
                }
            }
        }
        noisyReceiver = receiver
        val filter = android.content.IntentFilter(android.media.AudioManager.ACTION_AUDIO_BECOMING_NOISY)
        if (android.os.Build.VERSION.SDK_INT >= 33) {
            appContext.registerReceiver(receiver, filter, android.content.Context.RECEIVER_NOT_EXPORTED)
        } else {
            @Suppress("UnspecifiedRegisterReceiverFlag")
            appContext.registerReceiver(receiver, filter)
        }
    }

    private fun requestFocus() {
        if (focusRequest != null) return
        val attributes = android.media.AudioAttributes.Builder()
            .setUsage(android.media.AudioAttributes.USAGE_MEDIA)
            .setContentType(android.media.AudioAttributes.CONTENT_TYPE_MUSIC)
            .build()
        val request = android.media.AudioFocusRequest.Builder(android.media.AudioManager.AUDIOFOCUS_GAIN)
            .setAudioAttributes(attributes)
            .setOnAudioFocusChangeListener { change -> onFocusChange(change) }
            .build()
        val result = audioManager.requestAudioFocus(request)
        focusRequest = request
        Log.d(TAG, "audio focus request -> $result")
    }

    private fun abandonFocus() {
        focusRequest?.let { audioManager.abandonAudioFocusRequest(it) }
        focusRequest = null
        resumeOnGain = false
    }

    private fun onFocusChange(change: Int) {
        Log.d(TAG, "audio focus change: $change")
        when (change) {
            android.media.AudioManager.AUDIOFOCUS_LOSS -> {
                resumeOnGain = false
                pauseForFocus()
            }
            android.media.AudioManager.AUDIOFOCUS_LOSS_TRANSIENT -> {
                resumeOnGain = true
                pauseForFocus()
            }
            android.media.AudioManager.AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK -> {
                // Duck instead of stopping: a notification sound should not interrupt playback.
                if (duckedVolume == null) {
                    val current = NativePlayer.property(handle, "volume")?.toDoubleOrNull()?.toInt() ?: 70
                    duckedVolume = current
                    command("set volume ${(current / 4).coerceAtLeast(5)}")
                }
            }
            android.media.AudioManager.AUDIOFOCUS_GAIN -> {
                duckedVolume?.let {
                    command("set volume $it")
                    duckedVolume = null
                }
                if (resumeOnGain && index >= 0) {
                    resumeOnGain = false
                    command("set pause no")
                    playing = true
                    handler.removeCallbacks(ticker)
                    handler.post(ticker)
                    publish(withLibrary = false)
                }
            }
        }
    }

    private fun pauseForFocus() {
        if (index < 0) return
        command("set pause yes")
        playing = false
        handler.removeCallbacks(ticker)
        publish(withLibrary = false)
    }

    private fun beginEdit(kind: String, count: Int) {
        editBefore = library.all().toList()
        editKind = kind
        editCount = count
    }

    private fun endEdit() {
        val before = editBefore ?: return
        editBefore = null
        val after = library.all().toList()
        if (before == after) return
        val id = "a${++editSeq}"
        history.add(Edit(id, editKind, editCount, before, after))
        if (history.size > 20) history.removeAt(0)
        pendingEdit = JSONObject().put("id", id).put("kind", editKind).put("count", editCount)
    }

    private fun applyHistory(arg: String) {
        val parts = arg.split(" ")
        val id = parts.getOrNull(0) ?: return
        val direction = parts.getOrNull(1) ?: return
        if (direction != "undo" && direction != "redo") return
        val edit = history.firstOrNull { it.id == id }
        val result = JSONObject().put("id", id).put("direction", direction)
        if (edit == null) {
            result.put("ok", false).put("error", "找不到可撤销的操作")
        } else {
            library.replaceAll(if (direction == "undo") edit.before else edit.after)
            index = -1
            queue.clear()
            queuePos = -1
            result.put("ok", true).put("error", "")
        }
        pendingHistory = result
        publish(withLibrary = true)
    }

    /** Resolves a source playlist and asks the UI to confirm the import. */
    private fun beginCollection(arg: String) {
        val space = arg.indexOf(' ')
        if (space <= 0) return
        val source = arg.substring(0, space)
        val url = arg.substring(space + 1).trim()
        val reply = NativeResolver.run(source, arrayOf("collection", url))
        val json = runCatching { JSONObject(reply) }.getOrNull() ?: return
        if (json.has("error")) {
            publish(withLibrary = false, error = json.optString("message"))
            return
        }
        val rows = json.optString("rows")
        if (rows.isBlank()) {
            publish(withLibrary = false, error = "这个歌单还没有歌曲")
            return
        }
        val tracks = rows.split('\n').mapNotNull { line ->
            val tab = line.indexOf('\t')
            if (tab <= 0) null else line.substring(0, tab) to line.substring(tab + 1)
        }
        if (tracks.isEmpty()) return
        Log.d(TAG, "collection $source -> ${tracks.size} tracks")
        pendingCollection = tracks
        collectionId += 1
        collectionSource = source
        pendingEdit = null
        deliver?.invoke("{\"collectionPreview\":{\"id\":\"$collectionId\","
                + "\"source\":" + JSONObject.quote(Sources.nameOf(tracks.first().first))
                + ",\"count\":" + tracks.size + ",\"play\":false}}")
    }

    private fun forceImport(arg: String) {
        val space = arg.indexOf(' ')
        if (space <= 0) return
        val source = arg.substring(0, space)
        val url = arg.substring(space + 1).trim()
        val reply = NativeResolver.run(source, arrayOf("collection", url))
        val json = runCatching { JSONObject(reply) }.getOrNull() ?: return
        if (json.has("error")) {
            Log.w(TAG, "import-force failed: $reply")
            return
        }
        val tracks = json.optString("rows").split('\n').mapNotNull { line ->
            val tab = line.indexOf('\t')
            if (tab <= 0) null else line.substring(0, tab) to line.substring(tab + 1)
        }
        if (tracks.isEmpty()) return
        beginEdit("collection", tracks.size)
        val name = Sources.nameOf(tracks.first().first)
        tracks.forEach { (trackUrl, title) -> library.add(Track(trackUrl, title, "", name)) }
        endEdit()
        Log.d(TAG, "import-force added ${tracks.size}, library=${library.size}")
        publish(withLibrary = true)
    }

    private fun decideCollection(arg: String) {
        val parts = arg.split(" ")
        val id = parts.getOrNull(0)?.toIntOrNull() ?: return
        val choice = parts.getOrNull(1) ?: return
        val pending = pendingCollection ?: return
        Log.d(TAG, "collection decision id=$id choice=$choice pending=${pending.size}")
        if (id != collectionId) return
        pendingCollection = null
        if (choice != "accept") return
        beginEdit("collection", pending.size)
        val source = Sources.nameOf(pending.first().first)
        pending.forEach { (url, title) -> library.add(Track(url, title, "", source)) }
        endEdit()
        publish(withLibrary = true)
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
        requestFocus()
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
        if (repeatMode == "one") {
            playIndex(queue[queuePos.coerceIn(0, queue.lastIndex)], rebuildQueue = false)
            return
        }
        if (repeatMode == "shuffle") {
            stepShuffled(direction)
            return
        }
        var p = queuePos + direction
        if (p >= queue.size) p = if (repeatMode == "all") 0 else return
        if (p < 0) p = if (repeatMode == "all") queue.size - 1 else return
        queuePos = p
        playIndex(queue[p], rebuildQueue = false)
    }

    /** Draws from a shuffled bag so nothing repeats until the queue is exhausted. */
    private fun stepShuffled(direction: Int) {
        if (shuffleOrder.size != queue.size) {
            shuffleOrder = queue.indices.toMutableList().also { it.shuffle() }
            shufflePos = -1
        }
        if (shufflePos < 0) {
            shufflePos = 0
        } else if (direction > 0) {
            if (++shufflePos >= shuffleOrder.size) {
                shuffleOrder.shuffle()
                shufflePos = 0
            }
        } else {
            if (--shufflePos < 0) {
                shuffleOrder.shuffle()
                shufflePos = shuffleOrder.lastIndex
            }
        }
        queuePos = shuffleOrder[shufflePos]
        playIndex(queue[queuePos], rebuildQueue = false)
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
        abandonFocus()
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

        pendingEdit?.let { json.put("libraryEdit", it); pendingEdit = null }
        pendingHistory?.let { json.put("historyResult", it); pendingHistory = null }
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
