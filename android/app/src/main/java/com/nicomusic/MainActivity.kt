package com.nicomusic

import android.annotation.SuppressLint
import android.app.Activity
import android.content.Intent
import android.os.Bundle
import android.view.WindowManager
import android.util.Log
import android.webkit.JavascriptInterface
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebView
import androidx.webkit.WebViewAssetLoader
import androidx.webkit.WebViewClientCompat
import androidx.webkit.WebViewCompat
import org.json.JSONObject

/**
 * Hosts the shared desktop UI in a WebView.
 *
 * The desktop build talks to its C++ shell through window.chrome.webview; this
 * activity installs a small shim with the same shape so ui/ works unchanged.
 */
class MainActivity : Activity() {

    private lateinit var web: WebView
    private var session: Session? = null

    @SuppressLint("SetJavaScriptEnabled")
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        web = WebView(this)
        setContentView(web)
        // A player screen should not sleep while the user is reading it.
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)

        web.settings.apply {
            javaScriptEnabled = true
            domStorageEnabled = true
            allowFileAccess = false
            mediaPlaybackRequiresUserGesture = false
        }

        val loader = WebViewAssetLoader.Builder()
            .addPathHandler("/assets/", WebViewAssetLoader.AssetsPathHandler(this))
            .build()

        web.webViewClient = object : WebViewClientCompat() {
            override fun shouldInterceptRequest(
                view: WebView,
                request: WebResourceRequest
            ): WebResourceResponse? = loader.shouldInterceptRequest(request.url)

            override fun onPageFinished(view: WebView, url: String) {
                Log.i(TAG, "ui loaded: $url")
            }
        }

        val existing = SessionHolder.instance
        session = existing ?: Session(this) { json -> deliver(json) }.also { SessionHolder.instance = it }
        session?.deliver = { json -> deliver(json) }
        session?.onState = { title, playing, paused ->
            SessionHolder.service?.update(title, playing, paused)
        }
        session?.onSourceInfo = { id -> showSourceInfo(id) }
        web.addJavascriptInterface(Bridge(), "NativeBridge")
        WebViewCompat.addDocumentStartJavaScript(web, SHIM, setOf("*"))
        web.loadUrl("https://appassets.androidplatform.net/assets/ui/index.html")
        handleShare(intent)
    }

    override fun onNewIntent(intent: Intent?) {
        super.onNewIntent(intent)
        if (intent != null) handleShare(intent)
    }

    /**
     * Explains what a source entry is and how to import from it. Without this the
     * sidebar icons look clickable but do nothing on Android (there are no plugin
     * pages to browse).
     */
    private fun showSourceInfo(id: String) {
        val name = when (id) {
            "netease" -> "网易云音乐"
            "qqmusic" -> "QQ 音乐"
            "fivesing" -> "5sing 音乐"
            "bilibili" -> "哔哩哔哩"
            else -> id
        }
        val needsLogin = id == "netease" || id == "qqmusic"
        val loggedIn = SessionHolder.instance?.credentialStatus(id) == 20
        val steps = buildString {
            append("导入方式（任选其一）：\n")
            append("· 点右上角的 ＋（或空列表的「添加链接」）粘贴地址\n")
            append("· 在别的 App 里分享链接到 NicoMusic\n\n")
            if (needsLogin) {
                append(if (loggedIn) "登录状态：已登录" else "登录状态：未登录（会员曲目需要登录）")
            } else {
                append("此音源无需登录")
            }
        }
        val builder = android.app.AlertDialog.Builder(this)
            .setTitle(name)
            .setMessage(steps)
            .setPositiveButton("知道了", null)
        if (needsLogin && !loggedIn) {
            builder.setNeutralButton("去登录") { _, _ -> openLogin(id) }
        }
        builder.show()
    }

    private fun openLogin(source: String) {
        startActivity(
            Intent(this, LoginActivity::class.java).putExtra(LoginActivity.EXTRA_SOURCE, source)
        )
    }

    /** Accepts ACTION_SEND links so other apps can push a song here. */
    private fun handleShare(intent: Intent) {
        if (intent.action != Intent.ACTION_SEND) return
        val text = intent.getStringExtra(Intent.EXTRA_TEXT)?.trim().orEmpty()
        // Hidden command entry, used instead of adb tap injection (MIUI blocks it).
        // Debug builds accept plain "cmd:"; release builds need the token that
        // only this machine's local.properties carries.
        val token = BuildConfig.DEBUG_TOKEN
        val command = when {
            BuildConfig.DEBUG && text.startsWith("cmd:") -> text.removePrefix("cmd:")
            token.isNotEmpty() && text.startsWith("cmd:$token:") ->
                text.removePrefix("cmd:$token:")
            else -> null
        }
        if (command != null) {
            session?.handle(command)
            return
        }
        val url = Regex("https?://\\S+").find(text)?.value ?: return
        session?.handle("start $url")
    }

    override fun onDestroy() {
        // Keep playing in the background; the service owns the player now.
        session?.deliver = null
        session?.onState = null
        if (session?.isPlaying != true) session?.close()
        web.destroy()
        super.onDestroy()
    }

    /** Receives messages from the page and pushes replies back into it. */
    inner class Bridge {
        @JavascriptInterface
        fun post(message: String) {
            Log.d(TAG, "native <- ${message.take(160)}")
            session?.handle(message)
        }

        @JavascriptInterface
        fun postObjects(name: String, count: Int) {
            Log.d(TAG, "native <- $name ($count objects) unsupported on Android yet")
        }

        private fun sourceError(message: String): String {
            val id = message.substringAfter(' ', "").substringBefore(' ')
            return JSONObject()
                .put("type", "source-response")
                .put("id", id)
                .put("error", "安卓端音源解析尚未接入")
                .toString()
        }
    }

    private fun deliver(json: String) {
        // Commands run on a worker thread; WebView calls must hop to the UI thread.
        val quoted = JSONObject.quote(json)
        web.post {
            web.evaluateJavascript("window.__nicomusicDeliver && window.__nicomusicDeliver($quoted)", null)
        }
    }

    companion object {
        private const val TAG = "NicoMusic"

        /**
         * Mirrors window.chrome.webview from WebView2 so the shared UI can post
         * messages and listen for native replies without changes.
         */
        private val SHIM = """
            (function () {
              document.documentElement.classList.add('platform-android');
              const listeners = [];
              window.chrome = window.chrome || {};
              window.chrome.webview = {
                postMessage: function (message) {
                  NativeBridge.post(typeof message === 'string' ? message : JSON.stringify(message));
                },
                postMessageWithAdditionalObjects: function (name, objects) {
                  NativeBridge.postObjects(name, (objects || []).length);
                },
                addEventListener: function (type, callback) {
                  if (type === 'message') listeners.push(callback);
                },
                removeEventListener: function (type, callback) {
                  const index = listeners.indexOf(callback);
                  if (type === 'message' && index >= 0) listeners.splice(index, 1);
                }
              };
              window.__nicomusicDeliver = function (json) {
                let data;
                try { data = JSON.parse(json); } catch (e) { return; }
                listeners.forEach(function (callback) {
                  try { callback({ data: data }); } catch (e) { console.error(e); }
                });
              };
            })();
        """.trimIndent()
    }
}
