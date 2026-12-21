package com.aino.player.core

import okhttp3.MediaType.Companion.toMediaTypeOrNull
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody
import okhttp3.RequestBody.Companion.toRequestBody
import java.io.ByteArrayOutputStream
import java.util.Locale
import java.util.concurrent.TimeUnit

class HttpBridgeResponse(
    @JvmField val status: Int = 0,
    @JvmField val body: ByteArray = ByteArray(0),
    @JvmField val contentType: String = "",
    @JvmField val finalUrl: String = "",
    @JvmField val error: String = "",
    @JvmField val contentRange: String = "",
    @JvmField val location: String = "",
    @JvmField val setCookies: Array<String> = emptyArray(),
    @JvmField val headers: Array<String> = emptyArray()
)

object HttpBridge {
    private val baseClient: OkHttpClient = OkHttpClient.Builder()
        .retryOnConnectionFailure(true)
        .connectTimeout(12, TimeUnit.SECONDS)
        .readTimeout(20, TimeUnit.SECONDS)
        .writeTimeout(20, TimeUnit.SECONDS)
        .build()

    @JvmStatic
    fun execute(
        method: String,
        url: String,
        headers: Array<String>,
        body: ByteArray,
        timeoutMs: Int,
        followRedirects: Boolean,
        maxBodyBytes: Int,
        protectCredentials: Boolean
    ): HttpBridgeResponse {
        return try {
            val timeout = timeoutMs.coerceIn(1000, 60000).toLong()
            val client = baseClient.newBuilder()
                .connectTimeout(timeout, TimeUnit.MILLISECONDS)
                .readTimeout(timeout, TimeUnit.MILLISECONDS)
                .writeTimeout(timeout, TimeUnit.MILLISECONDS)
                .callTimeout(timeout + 5000L, TimeUnit.MILLISECONDS)
                .followRedirects(followRedirects)
                .followSslRedirects(followRedirects && !protectCredentials)
                .build()

            val builder = Request.Builder().url(url)
            var explicitContentType: String? = null
            var hasUserAgent = false
            for (rawHeader in headers) {
                val idx = rawHeader.indexOf(':')
                if (idx <= 0) continue
                val key = rawHeader.substring(0, idx).trim()
                val value = rawHeader.substring(idx + 1).trim()
                if (key.isEmpty()) continue
                if (key.equals("Content-Type", ignoreCase = true)) {
                    explicitContentType = value
                } else if (key.equals("User-Agent", ignoreCase = true)) {
                    hasUserAgent = true
                }
                builder.addHeader(key, value)
            }
            if (!hasUserAgent) {
                builder.header("User-Agent", "aino-player/1.0")
            }

            val methodUpper = method.ifBlank { if (body.isEmpty()) "GET" else "POST" }.uppercase(Locale.US)
            val permitsBody = methodUpper != "GET" && methodUpper != "HEAD"
            val requiresBody = methodUpper == "POST" || methodUpper == "PUT" || methodUpper == "PATCH" ||
                methodUpper == "PROPPATCH" || methodUpper == "REPORT"
            val mediaType = explicitContentType?.toMediaTypeOrNull()
            val requestBody: RequestBody? = when {
                !permitsBody -> null
                body.isNotEmpty() -> body.toRequestBody(mediaType)
                requiresBody -> ByteArray(0).toRequestBody(mediaType)
                else -> null
            }
            builder.method(methodUpper, requestBody)

            client.newCall(builder.build()).execute().use { resp ->
                val limit = maxBodyBytes.coerceIn(1024, 32 * 1024 * 1024)
                val outBytes = ByteArrayOutputStream()
                resp.body?.byteStream()?.use { stream ->
                    val buf = ByteArray(16 * 1024)
                    var total = 0
                    while (total < limit) {
                        val toRead = minOf(buf.size, limit - total)
                        val n = stream.read(buf, 0, toRead)
                        if (n <= 0) break
                        outBytes.write(buf, 0, n)
                        total += n
                    }
                }
                val respHeaders = mutableListOf<String>()
                for (i in 0 until resp.headers.size) {
                    val k = resp.headers.name(i).lowercase(Locale.US)
                    val v = resp.headers.value(i)
                    respHeaders.add("$k:$v")
                }
                val cookies = resp.headers("Set-Cookie").toTypedArray()
                HttpBridgeResponse(
                    status = resp.code,
                    body = outBytes.toByteArray(),
                    contentType = resp.header("Content-Type") ?: "",
                    finalUrl = resp.request.url.toString(),
                    error = "",
                    contentRange = resp.header("Content-Range") ?: "",
                    location = resp.header("Location") ?: "",
                    setCookies = cookies,
                    headers = respHeaders.toTypedArray()
                )
            }
        } catch (e: Exception) {
            HttpBridgeResponse(
                status = 0,
                error = e.message?.takeIf { it.isNotBlank() } ?: e.javaClass.simpleName
            )
        }
    }
}
