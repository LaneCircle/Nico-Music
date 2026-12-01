package com.nicomusic

import java.net.HttpURLConnection
import java.net.URL

/**
 * HTTP bridge for the native resolvers (see src/resolvers/http_android.cpp).
 *
 * Returns { status, location, body }. Any transport failure returns status 0 so
 * the resolver maps it to "network" the same way the desktop build does.
 */
object NativeHttp {
    private const val USER_AGENT =
        "Mozilla/5.0 (Windows NT 10.0; Win64; x64) NicoMusic"

    @JvmStatic
    fun get(
        url: String,
        referer: String?,
        cookie: String?,
        range: String?,
        timeoutMs: Int,
        body: String?,
        contentType: String?
    ): Array<String> {
        var connection: HttpURLConnection? = null
        return try {
            connection = (URL(url).openConnection() as HttpURLConnection).apply {
                instanceFollowRedirects = false
                connectTimeout = timeoutMs
                readTimeout = timeoutMs
                setRequestProperty("User-Agent", USER_AGENT)
                setRequestProperty("Accept", "*/*")
                if (!referer.isNullOrEmpty()) setRequestProperty("Referer", referer)
                if (!cookie.isNullOrEmpty()) setRequestProperty("Cookie", cookie)
                if (!range.isNullOrEmpty()) setRequestProperty("Range", "bytes=$range")
                if (!body.isNullOrEmpty()) {
                    requestMethod = "POST"
                    doOutput = true
                    setRequestProperty("Content-Type", contentType ?: "application/json")
                    outputStream.use { it.write(body.toByteArray(Charsets.UTF_8)) }
                }
            }
            val code = connection.responseCode
            val stream = if (code in 200..299) connection.inputStream else connection.errorStream
            val text = stream?.bufferedReader(Charsets.UTF_8)?.use { it.readText() } ?: ""
            arrayOf(code.toString(), connection.getHeaderField("Location") ?: "", text)
        } catch (e: Exception) {
            arrayOf("0", "", "")
        } finally {
            connection?.disconnect()
        }
    }
}
