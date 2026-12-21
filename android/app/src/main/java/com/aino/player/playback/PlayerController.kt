package com.aino.player.playback

import android.content.ComponentName
import android.content.Context
import android.net.Uri
import androidx.core.content.ContextCompat
import androidx.media3.common.MediaItem
import androidx.media3.common.MediaMetadata
import androidx.media3.common.PlaybackException
import androidx.media3.common.Player
import androidx.media3.session.MediaController
import androidx.media3.session.SessionToken
import com.aino.player.core.AppPrefs
import com.aino.player.core.LyricsResult
import com.aino.player.core.NativeCore
import com.aino.player.core.PlayMode
import com.aino.player.core.Track
import com.google.common.util.concurrent.ListenableFuture
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.util.concurrent.atomic.AtomicInteger
import kotlin.random.Random

data class PlaybackUiState(
    val queue: List<Track> = emptyList(),
    val currentIndex: Int = -1,
    val isPlaying: Boolean = false,
    val isLoading: Boolean = false,
    val positionMs: Long = 0L,
    val durationMs: Long = 0L,
    val playMode: PlayMode = PlayMode.RepeatAll,
    val routeInfo: String = "",
    val error: String = "",
    val lyrics: LyricsResult = LyricsResult(),
    val lyricsLoading: Boolean = false
) {
    val currentTrack: Track? get() = queue.getOrNull(currentIndex)
}

class PlayerController(
    private val context: Context,
    private val prefsProvider: () -> AppPrefs,
    private val onTrackPlayed: (Track) -> Unit,
    private val onToast: (String) -> Unit
) {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private val _state = MutableStateFlow(PlaybackUiState())
    val state: StateFlow<PlaybackUiState> = _state.asStateFlow()

    private var controllerFuture: ListenableFuture<MediaController>? = null
    private var controller: MediaController? = null
    private var resolveJob: Job? = null
    private var lyricsJob: Job? = null
    private val generation = AtomicInteger(0)

    private val playerListener = object : Player.Listener {
        override fun onIsPlayingChanged(isPlaying: Boolean) {
            _state.update { it.copy(isPlaying = isPlaying) }
        }

        override fun onPlaybackStateChanged(playbackState: Int) {
            when (playbackState) {
                Player.STATE_BUFFERING -> _state.update { it.copy(isLoading = true) }
                Player.STATE_READY -> {
                    val c = controller
                    val dur = c?.duration?.takeIf { it > 0 } ?: _state.value.currentTrack?.durationMs ?: 0L
                    _state.update { it.copy(isLoading = false, durationMs = dur, isPlaying = c?.isPlaying == true) }
                }
                Player.STATE_ENDED -> {
                    _state.update { it.copy(isPlaying = false) }
                    skip(1, automatic = true)
                }
                Player.STATE_IDLE -> _state.update { it.copy(isLoading = false) }
            }
        }

        override fun onPlayerError(error: PlaybackException) {
            val msg = "播放出错：${error.message ?: error.errorCodeName}"
            _state.update { it.copy(isLoading = false, isPlaying = false, error = msg) }
            onToast(msg)
        }
    }

    init {
        PlaybackService.onSkipCommand = { delta ->
            scope.launch { skip(delta, automatic = false) }
        }
        connect()
        startPositionPoller()
    }

    private fun connect() {
        val token = SessionToken(context, ComponentName(context, PlaybackService::class.java))
        val future = MediaController.Builder(context, token).buildAsync()
        controllerFuture = future
        future.addListener({
            runCatching { future.get() }.onSuccess { mc ->
                controller = mc
                mc.addListener(playerListener)
                _state.update {
                    it.copy(
                        isPlaying = mc.isPlaying,
                        positionMs = mc.currentPosition.coerceAtLeast(0L),
                        durationMs = mc.duration.takeIf { d -> d > 0L } ?: it.durationMs
                    )
                }
            }
        }, ContextCompat.getMainExecutor(context))
    }

    private fun startPositionPoller() {
        scope.launch {
            while (isActive) {
                val c = controller
                if (c != null && (c.isPlaying || _state.value.isLoading)) {
                    val pos = c.currentPosition.coerceAtLeast(0L)
                    val dur = c.duration.takeIf { it > 0L } ?: _state.value.durationMs
                    _state.update { it.copy(positionMs = pos, durationMs = dur) }
                }
                delay(250L)
            }
        }
    }

    fun setPlayMode(mode: PlayMode) {
        _state.update { it.copy(playMode = mode) }
    }

    fun playList(tracks: List<Track>, startIndex: Int) {
        if (tracks.isEmpty()) return
        val idx = startIndex.coerceIn(0, tracks.lastIndex)
        _state.update { it.copy(queue = tracks, currentIndex = idx, error = "") }
        startTrackAt(idx)
    }

    fun playIndex(index: Int) {
        val q = _state.value.queue
        if (index !in q.indices) return
        _state.update { it.copy(currentIndex = index, error = "") }
        startTrackAt(index)
    }

    fun addToQueue(track: Track) {
        val cur = _state.value.queue
        if (cur.any { it.uid == track.uid }) {
            onToast("已在播放队列中")
            return
        }
        _state.update { it.copy(queue = cur + track) }
        onToast("已加入播放队列")
    }

    fun removeFromQueue(index: Int) {
        val st = _state.value
        if (index !in st.queue.indices) return
        val nextQueue = st.queue.toMutableList().apply { removeAt(index) }
        if (nextQueue.isEmpty()) {
            controller?.stop()
            controller?.clearMediaItems()
            _state.update { it.copy(queue = emptyList(), currentIndex = -1, isPlaying = false, isLoading = false, positionMs = 0L, durationMs = 0L) }
            return
        }
        val nextIndex = when {
            index < st.currentIndex -> st.currentIndex - 1
            index == st.currentIndex -> index.coerceAtMost(nextQueue.lastIndex)
            else -> st.currentIndex
        }
        _state.update { it.copy(queue = nextQueue, currentIndex = nextIndex) }
        if (index == st.currentIndex) startTrackAt(nextIndex)
    }

    fun togglePlayPause() {
        val c = controller ?: return
        if (c.mediaItemCount == 0) {
            val st = _state.value
            if (st.queue.isNotEmpty()) {
                startTrackAt(st.currentIndex.coerceIn(0, st.queue.lastIndex))
            }
            return
        }
        if (c.isPlaying) c.pause() else c.play()
    }

    fun seekTo(ms: Long) {
        val c = controller ?: return
        val target = ms.coerceAtLeast(0L)
        c.seekTo(target)
        _state.update { it.copy(positionMs = target) }
    }

    fun skip(delta: Int, automatic: Boolean = false) {
        val st = _state.value
        val q = st.queue
        if (q.isEmpty()) return
        val cur = st.currentIndex.coerceIn(0, q.lastIndex)
        val next = when (st.playMode) {
            PlayMode.RepeatOne -> if (automatic) cur else (cur + delta + q.size) % q.size
            PlayMode.Shuffle -> if (q.size == 1) 0 else {
                var pick = Random.nextInt(q.size)
                if (pick == cur) pick = (cur + 1) % q.size
                pick
            }
            PlayMode.Sequential -> {
                val cand = cur + delta
                if (cand !in q.indices) {
                    if (automatic) return
                    (cand + q.size) % q.size
                } else cand
            }
            PlayMode.RepeatAll -> (cur + delta + q.size) % q.size
        }
        _state.update { it.copy(currentIndex = next, error = "") }
        startTrackAt(next)
    }

    private fun startTrackAt(index: Int) {
        val track = _state.value.queue.getOrNull(index) ?: return
        val gen = generation.incrementAndGet()
        resolveJob?.cancel()
        lyricsJob?.cancel()

        _state.update {
            it.copy(
                currentIndex = index,
                isLoading = true,
                isPlaying = false,
                positionMs = 0L,
                durationMs = track.durationMs,
                routeInfo = "正在解析音源…",
                error = "",
                lyrics = LyricsResult(),
                lyricsLoading = true
            )
        }

        val prefs = prefsProvider()

        // 并发抓取歌词
        lyricsJob = scope.launch {
            val lyr = withContext(Dispatchers.IO) {
                NativeCore.fetchLyrics(track.rawJson, prefs.neteaseCookie, prefs.qqCookie)
            }
            if (generation.get() == gen) {
                _state.update { it.copy(lyrics = lyr, lyricsLoading = false) }
            }
        }

        // 后台解析播放地址
        resolveJob = scope.launch {
            val res = withContext(Dispatchers.IO) {
                NativeCore.resolve(
                    trackJson = track.rawJson,
                    quality = prefs.quality,
                    lanePref = prefs.lanePref,
                    smartSwitch = prefs.smartSwitch,
                    neCookie = prefs.neteaseCookie,
                    qqCookie = prefs.qqCookie
                )
            }
            if (generation.get() != gen) return@launch
            if (!res.ok || res.url.isBlank()) {
                val errMsg = res.reason.ifBlank { "解析播放地址失败" }
                _state.update { it.copy(isLoading = false, isPlaying = false, routeInfo = "", error = errMsg) }
                onToast(errMsg)
                return@launch
            }

            StreamHeaderRegistry.register(res.url, res.headers)
            val routeText = buildString {
                if (res.engine.isNotBlank()) append(res.engine)
                if (res.detail.isNotBlank()) {
                    if (isNotEmpty()) append(" · ")
                    append(res.detail)
                }
            }
            _state.update { it.copy(routeInfo = routeText, error = "") }

            val metadata = MediaMetadata.Builder()
                .setTitle(track.title)
                .setArtist(track.artist)
                .setAlbumTitle(track.album)
                .apply {
                    if (track.coverUrl.isNotBlank()) setArtworkUri(Uri.parse(track.coverUrl))
                }
                .build()
            val mediaItem = MediaItem.Builder()
                .setMediaId(track.uid)
                .setUri(res.url)
                .setMediaMetadata(metadata)
                .build()

            val mc = controller
            if (mc != null) {
                mc.setMediaItem(mediaItem)
                mc.prepare()
                mc.play()
                onTrackPlayed(track)
            } else {
                _state.update { it.copy(isLoading = false, error = "播放服务连接中，请重试") }
                onToast("播放服务正在初始化，请稍后再点一次")
            }
        }
    }

    fun release() {
        PlaybackService.onSkipCommand = null
        controller?.removeListener(playerListener)
        controllerFuture?.let { MediaController.releaseFuture(it) }
        scope.cancel()
    }
}
