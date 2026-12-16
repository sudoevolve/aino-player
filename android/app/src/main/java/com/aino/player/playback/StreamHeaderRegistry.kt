package com.aino.player.playback

import androidx.annotation.OptIn
import androidx.media3.common.util.UnstableApi
import androidx.media3.datasource.DataSource
import androidx.media3.datasource.DataSpec
import androidx.media3.datasource.okhttp.OkHttpDataSource
import okhttp3.OkHttpClient
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.TimeUnit

object StreamHeaderRegistry {
    private val headersByUrl = ConcurrentHashMap<String, Map<String, String>>()

    fun register(url: String, headers: Map<String, String>) {
        if (headersByUrl.size > 64) headersByUrl.clear()
        headersByUrl[url] = headers
    }

    fun headersFor(url: String): Map<String, String> = headersByUrl[url] ?: emptyMap()
}

@OptIn(UnstableApi::class)
class DynamicHeaderDataSourceFactory : DataSource.Factory {
    private val client = OkHttpClient.Builder()
        .followRedirects(true)
        .followSslRedirects(true)
        .connectTimeout(15, TimeUnit.SECONDS)
        .readTimeout(30, TimeUnit.SECONDS)
        .build()

    private val delegate = OkHttpDataSource.Factory(client)
        .setUserAgent("Mozilla/5.0 (Linux; Android 14) AppleWebKit/537.36 Chrome/126.0 Mobile Safari/537.36")

    override fun createDataSource(): DataSource {
        val inner = delegate.createDataSource()
        return object : DataSource by inner {
            override fun open(dataSpec: DataSpec): Long {
                val url = dataSpec.uri.toString()
                val extra = StreamHeaderRegistry.headersFor(url)
                if (extra.isEmpty()) return inner.open(dataSpec)
                val merged = LinkedHashMap<String, String>(dataSpec.httpRequestHeaders)
                merged.putAll(extra)
                val nextSpec = dataSpec.buildUpon().setHttpRequestHeaders(merged).build()
                return inner.open(nextSpec)
            }
        }
    }
}
