package com.aino.player.core

import android.content.Context
import android.os.Environment
import java.io.File
import java.util.concurrent.atomic.AtomicBoolean

object NativeCore {
    private val loaded = AtomicBoolean(false)
    private val initialized = AtomicBoolean(false)

    private fun ensureLoaded() {
        if (loaded.compareAndSet(false, true)) {
            System.loadLibrary("aino_core")
        }
    }

    fun init(context: Context): Boolean {
        ensureLoaded()
        if (initialized.get()) return true
        val configDir = File(context.filesDir, "aino-player").apply { mkdirs() }.absolutePath
        val cacheDir = File(context.cacheDir, "aino-player").apply { mkdirs() }.absolutePath
        val dlDir = (context.getExternalFilesDir(Environment.DIRECTORY_MUSIC)
            ?: File(context.filesDir, "music")).apply { mkdirs() }.absolutePath
        val ok = nativeInit(configDir, cacheDir, dlDir)
        if (ok) initialized.set(true)
        return ok
    }

    fun search(query: String, sourceMask: Int, limit: Int, neCookie: String, qqCookie: String): String =
        nativeSearch(query, sourceMask, limit, neCookie, qqCookie)

    fun resolve(
        trackJson: String,
        quality: Int,
        lanePref: Int,
        smartSwitch: Boolean,
        neCookie: String,
        qqCookie: String
    ): ResolveResult = ResolveResult.fromJson(
        nativeResolve(trackJson, quality, lanePref, smartSwitch, neCookie, qqCookie)
    )

    fun fetchLyrics(trackJson: String, neCookie: String, qqCookie: String): LyricsResult =
        LyricsResult.fromJson(nativeFetchLyrics(trackJson, neCookie, qqCookie))

    fun discover(sourceId: Int, page: Int): Pair<List<DiscoverCard>, String> =
        DiscoverCard.listFromJson(nativeDiscover(sourceId, page))

    fun fetchOnlinePlaylist(sourceId: Int, playlistId: String, cookie: String): String =
        nativeFetchOnlinePlaylist(sourceId, playlistId, cookie)

    fun getLibrary(): LibraryModel = LibraryModel.fromJson(nativeGetLibrary())
    fun toggleFavorite(trackJson: String): Boolean = nativeToggleFavorite(trackJson)
    fun createPlaylist(name: String): ActionResult = ActionResult.fromJson(nativeCreatePlaylist(name))
    fun deletePlaylist(key: String): Boolean = nativeDeletePlaylist(key)
    fun addTrackToPlaylist(key: String, trackJson: String): Boolean = nativeAddTrackToPlaylist(key, trackJson)
    fun removeTrackFromPlaylist(key: String, trackJson: String): Boolean = nativeRemoveTrackFromPlaylist(key, trackJson)
    fun rememberRecent(trackJson: String) = nativeRememberRecent(trackJson)

    fun getSourcesAndSubscriptions(): SourcesSnapshot =
        SourcesSnapshot.fromJson(nativeGetSourcesAndSubscriptions())

    fun importSourceUrl(url: String, subscribe: Boolean): ActionResult =
        ActionResult.fromJson(nativeImportSourceUrl(url, subscribe))

    fun updateSubscription(id: String): ActionResult =
        ActionResult.fromJson(nativeUpdateSubscription(id))

    fun updateAllSubscriptions(): ActionResult =
        ActionResult.fromJson(nativeUpdateAllSubscriptions())

    fun removeSubscription(id: String): ActionResult =
        ActionResult.fromJson(nativeRemoveSubscription(id))

    fun setSubAutoUpdate(enabled: Boolean): Boolean = nativeSetSubAutoUpdate(enabled)
    fun removeSource(file: String): ActionResult = ActionResult.fromJson(nativeRemoveSource(file))

    fun getWebdavConfig(): WebdavConfig = WebdavConfig.fromJson(nativeGetWebdavConfig())
    fun saveWebdavConfig(cfg: WebdavConfig): ActionResult = ActionResult.fromJson(nativeSaveWebdavConfig(cfg.toJson()))
    fun webdavTest(): ActionResult = ActionResult.fromJson(nativeWebdavTest())
    fun webdavUpload(prefsJson: String): ActionResult = ActionResult.fromJson(nativeWebdavUpload(prefsJson))
    fun webdavDownload(): ActionResult = ActionResult.fromJson(nativeWebdavDownload())
    fun webdavSync(prefsJson: String): ActionResult = ActionResult.fromJson(nativeWebdavSync(prefsJson))

    private external fun nativeInit(configDir: String, cacheDir: String, downloadDir: String): Boolean
    private external fun nativeSearch(query: String, sourceMask: Int, limitPerSource: Int, neCookie: String, qqCookie: String): String
    private external fun nativeResolve(trackJson: String, quality: Int, lanePref: Int, smartSwitch: Boolean, neCookie: String, qqCookie: String): String
    private external fun nativeFetchLyrics(trackJson: String, neCookie: String, qqCookie: String): String
    private external fun nativeDiscover(sourceId: Int, page: Int): String
    private external fun nativeFetchOnlinePlaylist(sourceId: Int, playlistId: String, cookie: String): String
    private external fun nativeGetLibrary(): String
    private external fun nativeToggleFavorite(trackJson: String): Boolean
    private external fun nativeCreatePlaylist(name: String): String
    private external fun nativeDeletePlaylist(key: String): Boolean
    private external fun nativeAddTrackToPlaylist(key: String, trackJson: String): Boolean
    private external fun nativeRemoveTrackFromPlaylist(key: String, trackJson: String): Boolean
    private external fun nativeRememberRecent(trackJson: String)
    private external fun nativeGetSourcesAndSubscriptions(): String
    private external fun nativeImportSourceUrl(url: String, subscribe: Boolean): String
    private external fun nativeUpdateSubscription(id: String): String
    private external fun nativeUpdateAllSubscriptions(): String
    private external fun nativeRemoveSubscription(id: String): String
    private external fun nativeSetSubAutoUpdate(enabled: Boolean): Boolean
    private external fun nativeRemoveSource(file: String): String
    private external fun nativeGetWebdavConfig(): String
    private external fun nativeSaveWebdavConfig(configJson: String): String
    private external fun nativeWebdavTest(): String
    private external fun nativeWebdavUpload(prefsJson: String): String
    private external fun nativeWebdavDownload(): String
    private external fun nativeWebdavSync(prefsJson: String): String
}
