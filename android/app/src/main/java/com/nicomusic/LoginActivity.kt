package com.nicomusic

import android.app.Activity
import android.os.Bundle
import android.view.ViewGroup
import android.webkit.CookieManager
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.Button
import android.widget.FrameLayout
import android.widget.Toast

/**
 * In-app login: opens the source's own web page so the user signs in normally,
 * then reads the cookie straight out of WebView's cookie store.
 *
 * This replaces the "copy the Cookie header from a desktop browser" step, which
 * is painful on a phone. HttpOnly cookies (MUSIC_U, qm_keyst) are visible here
 * because we read the store itself rather than document.cookie.
 */
class LoginActivity : Activity() {

    private lateinit var web: WebView
    private var source = "netease"

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        source = intent.getStringExtra(EXTRA_SOURCE) ?: "netease"

        val root = FrameLayout(this)
        web = WebView(this).apply {
            settings.javaScriptEnabled = true
            settings.domStorageEnabled = true
            settings.databaseEnabled = true
            // Desktop UA: the mobile pages push app installs instead of signing in.
            settings.userAgentString = DESKTOP_UA
            webViewClient = WebViewClient()
        }
        val cookies = CookieManager.getInstance()
        cookies.setAcceptCookie(true)
        cookies.setAcceptThirdPartyCookies(web, true)

        root.addView(
            web,
            FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT
            )
        )

        val done = Button(this).apply {
            text = "完成登录"
            setOnClickListener { finishLogin() }
        }
        root.addView(
            done,
            FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
                android.view.Gravity.BOTTOM or android.view.Gravity.CENTER_HORIZONTAL
            ).apply { bottomMargin = 80 }
        )
        setContentView(root)
        web.loadUrl(loginUrl())
    }

    private fun loginUrl(): String = when (source) {
        "qqmusic" -> "https://y.qq.com/"
        else -> "https://music.163.com/"
    }

    private fun cookieUrl(): String = when (source) {
        "qqmusic" -> "https://y.qq.com"
        else -> "https://music.163.com"
    }

    private fun finishLogin() {
        val cookie = CookieManager.getInstance().getCookie(cookieUrl())
        if (cookie.isNullOrBlank()) {
            Toast.makeText(this, "没有读到登录凭据，请确认已经登录", Toast.LENGTH_LONG).show()
            SessionHolder.instance?.loginFinished(source, null)
        } else {
            SessionHolder.instance?.loginFinished(source, cookie)
        }
        finish()
    }

    override fun onDestroy() {
        web.destroy()
        super.onDestroy()
    }

    companion object {
        const val EXTRA_SOURCE = "source"
        private const val DESKTOP_UA =
            "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) " +
                "Chrome/120.0.0.0 Safari/537.36"
    }
}
