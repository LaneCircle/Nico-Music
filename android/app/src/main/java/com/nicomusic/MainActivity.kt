package com.nicomusic

import android.annotation.SuppressLint
import android.app.Activity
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

        web.addJavascriptInterface(Bridge(), "NativeBridge")
        WebViewCompat.addDocumentStartJavaScript(web, SHIM, setOf("*"))
        web.loadUrl("https://appassets.androidplatform.net/assets/ui/index.html")
    }

    override fun onDestroy() {
        web.destroy()
        super.onDestroy()
    }

    /** Receives messages from the page and pushes replies back into it. */
    inner class Bridge {
        @JavascriptInterface
        fun post(message: String) {
            runOnUiThread {
                // The 52-command protocol is wired up in the next step; for now
                // log arrivals so the shell can be exercised without crashing.
                Log.d(TAG, "native <- ${message.take(160)}")
                when {
                    message.startsWith("source-") -> deliver(sourceError(message))
                    message == "ready" || message.isEmpty() -> Unit
                }
            }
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
        val quoted = JSONObject.quote(json)
        web.evaluateJavascript("window.__nicomusicDeliver && window.__nicomusicDeliver($quoted)", null)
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
