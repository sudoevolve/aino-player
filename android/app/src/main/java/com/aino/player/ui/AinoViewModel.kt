package com.aino.player.ui

import android.app.Application
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.aino.player.core.AppPrefs
import com.aino.player.core.DiscoverCard
import com.aino.player.core.LibraryModel
import com.aino.player.core.MusicSource
import com.aino.player.core.NativeCore
import com.aino.player.core.PlayMode
import com.aino.player.core.PrefsStore
import com.aino.player.core.SourcesSnapshot
import com.aino.player.core.Track
import com.aino.player.core.WebdavConfig
import com.aino.player.playback.PlaybackUiState
import com.aino.player.playback.PlayerController
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONObject

data class SearchUiState(
    val query: String = "",
    val loading: Boolean = false,
    val tracks: List<Track> = emptyList(),
    val summary: String = ""
)

data class DiscoverUiState(
    val sourceId: Int = MusicSource.Netease.id,
    val loading: Boolean = false,
    val cards: List<DiscoverCard> = emptyList(),
    val error: String = "",
    val openedCard: DiscoverCard? = null,
    val openedLoading: Boolean = false,
    val openedTracks: List<Track> = emptyList(),
    val openedError: String = ""
)

class AinoViewModel(application: Application) : AndroidViewModel(application) {
    private val prefsStore = PrefsStore(application)

    private val _prefs = MutableStateFlow(prefsStore.load())
    val prefs: StateFlow<AppPrefs> = _prefs.asStateFlow()

    private val _ready = MutableStateFlow(false)
    val ready: StateFlow<Boolean> = _ready.asStateFlow()

    private val _search = MutableStateFlow(SearchUiState())
    val search: StateFlow<SearchUiState> = _search.asStateFlow()

    private val _library = MutableStateFlow(LibraryModel())
    val library: StateFlow<LibraryModel> = _library.asStateFlow()

    private val _discover = MutableStateFlow(DiscoverUiState())
    val discover: StateFlow<DiscoverUiState> = _discover.asStateFlow()

    private val _sources = MutableStateFlow(SourcesSnapshot())
    val sources: StateFlow<SourcesSnapshot> = _sources.asStateFlow()

    private val _sourcesBusy = MutableStateFlow(false)
    val sourcesBusy: StateFlow<Boolean> = _sourcesBusy.asStateFlow()

    private val _webdav = MutableStateFlow(WebdavConfig())
    val webdav: StateFlow<WebdavConfig> = _webdav.asStateFlow()

    private val _webdavBusy = MutableStateFlow(false)
    val webdavBusy: StateFlow<Boolean> = _webdavBusy.asStateFlow()

    private val _webdavProgress = MutableStateFlow("")
    val webdavProgress: StateFlow<String> = _webdavProgress.asStateFlow()

    private val _toasts = MutableSharedFlow<String>(extraBufferCapacity = 16)
    val toasts: SharedFlow<String> = _toasts.asSharedFlow()

    val player = PlayerController(
        context = application,
        prefsProvider = { _prefs.value },
        onTrackPlayed = { track ->
            viewModelScope.launch(Dispatchers.IO) {
                NativeCore.rememberRecent(track.rawJson)
                _library.value = NativeCore.getLibrary()
            }
        },
        onToast = { msg -> emitToast(msg) }
    )

    val playback: StateFlow<PlaybackUiState> = player.state

    init {
        player.setPlayMode(_prefs.value.playMode)
        viewModelScope.launch {
            withContext(Dispatchers.IO) {
                NativeCore.init(application)
                _library.value = NativeCore.getLibrary()
                _sources.value = NativeCore.getSourcesAndSubscriptions()
                _webdav.value = NativeCore.getWebdavConfig()
            }
            _ready.value = true
            loadDiscover(_discover.value.sourceId)

            // 启动时自动更新订阅（若已开启）
            if (_sources.value.autoUpdateOnStart && _sources.value.subscriptions.isNotEmpty()) {
                updateAllSubscriptions(silent = true)
            }
            // 启动时自动 WebDAV 同步（若已开启且配置完整）
            if (_webdav.value.autoSyncOnStart && _webdav.value.configured) {
                webdavSync(quiet = true)
            }
        }
    }

    fun emitToast(msg: String) {
        if (msg.isNotBlank()) _toasts.tryEmit(msg)
    }

    // ---- 搜索 ----

    fun updateSearchQuery(q: String) {
        _search.update { it.copy(query = q) }
    }

    fun toggleSearchPlatform(source: MusicSource) {
        val cur = _prefs.value.srcMask
        val bit = 1 shl source.id
        val next = cur xor bit
        if (next == 0) {
            emitToast("至少保留一个搜索平台")
            return
        }
        updatePrefs { it.copy(srcMask = next) }
    }

    fun runSearch() {
        val q = _search.value.query.trim()
        if (q.isEmpty()) {
            emitToast("请输入歌名、歌手或专辑")
            return
        }
        val p = _prefs.value
        _search.update { it.copy(loading = true, summary = "正在搜索…") }
        viewModelScope.launch {
            val raw = withContext(Dispatchers.IO) {
                NativeCore.search(q, p.srcMask, 20, p.neteaseCookie, p.qqCookie)
            }
            val obj = runCatching { JSONObject(raw) }.getOrNull()
            val tracks = Track.listFromJsonArray(obj?.optJSONArray("tracks"))
            val elapsed = obj?.optInt("elapsedMs", 0) ?: 0
            _search.update {
                it.copy(
                    loading = false,
                    tracks = tracks,
                    summary = if (tracks.isEmpty()) "未找到相关歌曲" else "找到 ${tracks.size} 首歌曲 · ${elapsed} ms"
                )
            }
        }
    }

    // ---- 发现页 ----

    fun loadDiscover(sourceId: Int) {
        _discover.update { it.copy(sourceId = sourceId, loading = true, error = "") }
        viewModelScope.launch {
            val (cards, err) = withContext(Dispatchers.IO) { NativeCore.discover(sourceId, 1) }
            _discover.update { it.copy(loading = false, cards = cards, error = err) }
        }
    }

    fun openDiscoverCard(card: DiscoverCard) {
        _discover.update {
            it.copy(openedCard = card, openedLoading = true, openedTracks = emptyList(), openedError = "")
        }
        val p = _prefs.value
        val cookie = if (card.sourceId == MusicSource.QQ.id) p.qqCookie else p.neteaseCookie
        viewModelScope.launch {
            val raw = withContext(Dispatchers.IO) {
                NativeCore.fetchOnlinePlaylist(card.sourceId, card.id, cookie)
            }
            val obj = runCatching { JSONObject(raw) }.getOrNull()
            val tracks = Track.listFromJsonArray(obj?.optJSONArray("tracks"))
            val err = obj?.optString("error") ?: ""
            _discover.update { it.copy(openedLoading = false, openedTracks = tracks, openedError = err) }
        }
    }

    fun closeDiscoverCard() {
        _discover.update { it.copy(openedCard = null, openedTracks = emptyList(), openedError = "") }
    }

    // ---- 乐库（收藏与歌单）----

    fun toggleFavorite(track: Track) {
        viewModelScope.launch {
            val added = withContext(Dispatchers.IO) {
                val res = NativeCore.toggleFavorite(track.rawJson)
                _library.value = NativeCore.getLibrary()
                res
            }
            emitToast(if (added) "已收藏：${track.title}" else "已取消收藏：${track.title}")
        }
    }

    fun createPlaylist(name: String) {
        if (name.trim().isEmpty()) {
            emitToast("请输入歌单名称")
            return
        }
        viewModelScope.launch {
            val res = withContext(Dispatchers.IO) {
                val r = NativeCore.createPlaylist(name.trim())
                _library.value = NativeCore.getLibrary()
                r
            }
            emitToast(if (res.ok) "已创建歌单：${name.trim()}" else res.message.ifBlank { "创建失败" })
        }
    }

    fun deletePlaylist(key: String) {
        viewModelScope.launch {
            val ok = withContext(Dispatchers.IO) {
                val r = NativeCore.deletePlaylist(key)
                _library.value = NativeCore.getLibrary()
                r
            }
            if (ok) emitToast("已删除歌单")
        }
    }

    fun addTrackToPlaylist(playlistKey: String, playlistName: String, track: Track) {
        viewModelScope.launch {
            val ok = withContext(Dispatchers.IO) {
                val r = NativeCore.addTrackToPlaylist(playlistKey, track.rawJson)
                _library.value = NativeCore.getLibrary()
                r
            }
            emitToast(if (ok) "已加入「$playlistName」" else "添加失败")
        }
    }

    fun removeTrackFromPlaylist(playlistKey: String, track: Track) {
        viewModelScope.launch {
            val ok = withContext(Dispatchers.IO) {
                val r = NativeCore.removeTrackFromPlaylist(playlistKey, track.rawJson)
                _library.value = NativeCore.getLibrary()
                r
            }
            if (ok) emitToast("已从歌单移除")
        }
    }

    // ---- 在线音源与订阅 ----

    fun importSourceUrl(url: String, subscribe: Boolean) {
        if (_sourcesBusy.value) {
            emitToast("正在处理音源任务，请稍候")
            return
        }
        _sourcesBusy.value = true
        viewModelScope.launch {
            val res = withContext(Dispatchers.IO) {
                val r = NativeCore.importSourceUrl(url, subscribe)
                _sources.value = NativeCore.getSourcesAndSubscriptions()
                r
            }
            _sourcesBusy.value = false
            emitToast(res.message.ifBlank { if (res.ok) "导入成功" else "导入失败" })
        }
    }

    fun updateSubscription(id: String) {
        if (_sourcesBusy.value) return
        _sourcesBusy.value = true
        viewModelScope.launch {
            val res = withContext(Dispatchers.IO) {
                val r = NativeCore.updateSubscription(id)
                _sources.value = NativeCore.getSourcesAndSubscriptions()
                r
            }
            _sourcesBusy.value = false
            emitToast(res.message)
        }
    }

    fun updateAllSubscriptions(silent: Boolean = false) {
        if (_sourcesBusy.value) return
        _sourcesBusy.value = true
        viewModelScope.launch {
            val res = withContext(Dispatchers.IO) {
                val r = NativeCore.updateAllSubscriptions()
                _sources.value = NativeCore.getSourcesAndSubscriptions()
                r
            }
            _sourcesBusy.value = false
            if (!silent || !res.ok) emitToast(res.message)
        }
    }

    fun removeSubscription(id: String) {
        viewModelScope.launch {
            val res = withContext(Dispatchers.IO) {
                val r = NativeCore.removeSubscription(id)
                _sources.value = NativeCore.getSourcesAndSubscriptions()
                r
            }
            emitToast(res.message)
        }
    }

    fun setSubAutoUpdate(enabled: Boolean) {
        viewModelScope.launch {
            withContext(Dispatchers.IO) {
                NativeCore.setSubAutoUpdate(enabled)
                _sources.value = NativeCore.getSourcesAndSubscriptions()
            }
        }
    }

    fun removeSource(file: String) {
        viewModelScope.launch {
            val res = withContext(Dispatchers.IO) {
                val r = NativeCore.removeSource(file)
                _sources.value = NativeCore.getSourcesAndSubscriptions()
                r
            }
            emitToast(res.message)
        }
    }

    // ---- WebDAV 云同步 ----

    fun updateWebdavDraft(transform: (WebdavConfig) -> WebdavConfig) {
        _webdav.update(transform)
    }

    private suspend fun persistWebdavDraft() {
        val cfg = _webdav.value
        withContext(Dispatchers.IO) { NativeCore.saveWebdavConfig(cfg) }
    }

    fun webdavTest() {
        if (_webdavBusy.value) return
        _webdavBusy.value = true
        _webdavProgress.value = "正在测试 WebDAV 连接…"
        viewModelScope.launch {
            persistWebdavDraft()
            val res = withContext(Dispatchers.IO) {
                val r = NativeCore.webdavTest()
                _webdav.value = NativeCore.getWebdavConfig()
                r
            }
            _webdavProgress.value = ""
            _webdavBusy.value = false
            emitToast(res.message)
        }
    }

    fun webdavUpload() {
        if (_webdavBusy.value) return
        _webdavBusy.value = true
        _webdavProgress.value = "正在打包并上传到 WebDAV…"
        viewModelScope.launch {
            persistWebdavDraft()
            val prefsJson = _prefs.value.toSyncJson(_webdav.value.syncCookies)
            val res = withContext(Dispatchers.IO) {
                val r = NativeCore.webdavUpload(prefsJson)
                _webdav.value = NativeCore.getWebdavConfig()
                r
            }
            _webdavProgress.value = ""
            _webdavBusy.value = false
            emitToast(res.message)
        }
    }

    fun webdavDownload() {
        if (_webdavBusy.value) return
        _webdavBusy.value = true
        _webdavProgress.value = "正在从 WebDAV 拉取并合并…"
        viewModelScope.launch {
            persistWebdavDraft()
            val syncCookies = _webdav.value.syncCookies
            val res = withContext(Dispatchers.IO) {
                val r = NativeCore.webdavDownload()
                _library.value = NativeCore.getLibrary()
                _sources.value = NativeCore.getSourcesAndSubscriptions()
                _webdav.value = NativeCore.getWebdavConfig()
                r
            }
            if (res.ok && res.preferences != null) {
                val next = prefsStore.applySynced(_prefs.value, res.preferences, syncCookies)
                _prefs.value = next
                player.setPlayMode(next.playMode)
            }
            _webdavProgress.value = ""
            _webdavBusy.value = false
            emitToast(res.message)
        }
    }

    fun webdavSync(quiet: Boolean = false) {
        if (_webdavBusy.value) return
        _webdavBusy.value = true
        _webdavProgress.value = "正在双向同步 WebDAV…"
        viewModelScope.launch {
            persistWebdavDraft()
            val syncCookies = _webdav.value.syncCookies
            val prefsJson = _prefs.value.toSyncJson(syncCookies)
            val res = withContext(Dispatchers.IO) {
                val r = NativeCore.webdavSync(prefsJson)
                _library.value = NativeCore.getLibrary()
                _sources.value = NativeCore.getSourcesAndSubscriptions()
                _webdav.value = NativeCore.getWebdavConfig()
                r
            }
            if (res.ok && res.preferRemote && res.preferences != null) {
                val next = prefsStore.applySynced(_prefs.value, res.preferences, syncCookies)
                _prefs.value = next
                player.setPlayMode(next.playMode)
            }
            _webdavProgress.value = ""
            _webdavBusy.value = false
            if (!quiet || !res.ok) emitToast(res.message)
        }
    }

    // ---- 播放与偏好设置 ----

    fun updatePrefs(transform: (AppPrefs) -> AppPrefs) {
        val next = transform(_prefs.value)
        _prefs.value = next
        prefsStore.save(next)
        player.setPlayMode(next.playMode)
    }

    fun cyclePlayMode() {
        val nextMode = _prefs.value.playMode.next()
        updatePrefs { it.copy(playMode = nextMode) }
        emitToast("播放模式：${nextMode.label}")
    }

    override fun onCleared() {
        player.release()
        super.onCleared()
    }
}
