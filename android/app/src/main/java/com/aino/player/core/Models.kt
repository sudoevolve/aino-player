package com.aino.player.core

import org.json.JSONArray
import org.json.JSONObject

enum class MusicSource(val id: Int, val label: String) {
    Netease(0, "网易云"),
    QQ(1, "QQ"),
    Kuwo(2, "酷我"),
    Bilibili(4, "B站"),
    Local(5, "本地"),
    Kugou(6, "酷狗"),
    Migu(7, "咪咕");

    companion object {
        val searchPlatforms = listOf(Netease, QQ, Kuwo, Kugou, Migu, Bilibili)
        fun fromId(id: Int): MusicSource = entries.firstOrNull { it.id == id } ?: Netease
    }
}

enum class PlayMode(val id: Int, val label: String) {
    Sequential(0, "顺序播放"),
    RepeatAll(1, "列表循环"),
    RepeatOne(2, "单曲循环"),
    Shuffle(3, "随机播放");

    fun next(): PlayMode = entries[(ordinal + 1) % entries.size]

    companion object {
        fun fromId(id: Int): PlayMode = entries.firstOrNull { it.id == id } ?: RepeatAll
    }
}

data class Track(
    val title: String,
    val artist: String,
    val album: String,
    val durationMs: Long,
    val coverUrl: String,
    val sourceId: Int,
    val primaryId: String,
    val rawJson: String
) {
    val uid: String get() = "$sourceId:$primaryId"
    val sourceLabel: String get() = MusicSource.fromId(sourceId).label

    companion object {
        fun fromJson(obj: JSONObject): Track? {
            val variants = obj.optJSONArray("variants") ?: return null
            if (variants.length() == 0) return null
            val chosen = obj.optInt("chosen", 0).coerceIn(0, variants.length() - 1)
            val v = variants.optJSONObject(chosen) ?: variants.optJSONObject(0) ?: return null
            return Track(
                title = obj.optString("title").ifBlank { v.optString("title") },
                artist = obj.optString("artist").ifBlank { v.optString("artist") },
                album = obj.optString("album").ifBlank { v.optString("album") },
                durationMs = obj.optLong("duration_ms", v.optLong("duration_ms", 0L)),
                coverUrl = obj.optString("cover").ifBlank { v.optString("cover") },
                sourceId = v.optInt("source", 0),
                primaryId = v.optString("id"),
                rawJson = obj.toString()
            )
        }

        fun listFromJsonArray(arr: JSONArray?): List<Track> {
            if (arr == null) return emptyList()
            val out = ArrayList<Track>(arr.length())
            for (i in 0 until arr.length()) {
                val item = arr.optJSONObject(i) ?: continue
                fromJson(item)?.let { out.add(it) }
            }
            return out
        }
    }
}

data class ResolveResult(
    val ok: Boolean,
    val url: String = "",
    val engine: String = "",
    val detail: String = "",
    val lane: Int = 0,
    val headers: Map<String, String> = emptyMap(),
    val reason: String = ""
) {
    companion object {
        fun fromJson(text: String): ResolveResult {
            val obj = runCatching { JSONObject(text) }.getOrNull()
                ?: return ResolveResult(false, reason = "解析响应格式异常")
            val hdrs = mutableMapOf<String, String>()
            val arr = obj.optJSONArray("headers")
            if (arr != null) {
                for (i in 0 until arr.length()) {
                    val line = arr.optString(i)
                    val idx = line.indexOf(':')
                    if (idx > 0) {
                        hdrs[line.substring(0, idx).trim()] = line.substring(idx + 1).trim()
                    }
                }
            }
            return ResolveResult(
                ok = obj.optBoolean("ok", false),
                url = obj.optString("url"),
                engine = obj.optString("engine"),
                detail = obj.optString("detail"),
                lane = obj.optInt("lane", 0),
                headers = hdrs,
                reason = obj.optString("reason")
            )
        }
    }
}

data class LyricLine(
    val ms: Long,
    val text: String,
    val translation: String
)

data class LyricsResult(
    val ok: Boolean = false,
    val synced: Boolean = true,
    val origin: String = "",
    val error: String = "",
    val lines: List<LyricLine> = emptyList()
) {
    companion object {
        fun fromJson(text: String): LyricsResult {
            val obj = runCatching { JSONObject(text) }.getOrNull() ?: return LyricsResult()
            val arr = obj.optJSONArray("lines")
            val list = ArrayList<LyricLine>(arr?.length() ?: 0)
            if (arr != null) {
                for (i in 0 until arr.length()) {
                    val row = arr.optJSONObject(i) ?: continue
                    list.add(
                        LyricLine(
                            ms = row.optLong("ms", -1L),
                            text = row.optString("text"),
                            translation = row.optString("translation")
                        )
                    )
                }
            }
            return LyricsResult(
                ok = obj.optBoolean("ok", false),
                synced = obj.optBoolean("synced", true),
                origin = obj.optString("origin"),
                error = obj.optString("error"),
                lines = list
            )
        }
    }
}

data class PlaylistModel(
    val key: String,
    val name: String,
    val cover: String,
    val tracks: List<Track>
)

data class LibraryModel(
    val favorites: List<Track> = emptyList(),
    val playlists: List<PlaylistModel> = emptyList(),
    val recent: List<Track> = emptyList()
) {
    val favoriteUids: Set<String> = favorites.map { it.uid }.toSet()

    companion object {
        fun fromJson(text: String): LibraryModel {
            val obj = runCatching { JSONObject(text) }.getOrNull() ?: return LibraryModel()
            var favs = emptyList<Track>()
            val pls = mutableListOf<PlaylistModel>()
            val arr = obj.optJSONArray("playlists")
            if (arr != null) {
                for (i in 0 until arr.length()) {
                    val row = arr.optJSONObject(i) ?: continue
                    val key = row.optString("key")
                    val tracks = Track.listFromJsonArray(row.optJSONArray("tracks"))
                    if (key == "favorites") {
                        favs = tracks
                    } else if (key.isNotBlank()) {
                        pls.add(
                            PlaylistModel(
                                key = key,
                                name = row.optString("name", "未命名歌单"),
                                cover = row.optString("cover").ifBlank { tracks.firstOrNull()?.coverUrl ?: "" },
                                tracks = tracks
                            )
                        )
                    }
                }
            }
            val recent = Track.listFromJsonArray(obj.optJSONArray("recent"))
            return LibraryModel(favorites = favs, playlists = pls, recent = recent)
        }
    }
}

data class DiscoverCard(
    val sourceId: Int,
    val id: String,
    val name: String,
    val cover: String,
    val creator: String,
    val playsText: String,
    val count: Int,
    val official: Boolean
) {
    companion object {
        fun listFromJson(text: String): Pair<List<DiscoverCard>, String> {
            val obj = runCatching { JSONObject(text) }.getOrNull() ?: return emptyList<DiscoverCard>() to "响应无效"
            val err = obj.optString("error")
            val arr = obj.optJSONArray("cards")
            val out = mutableListOf<DiscoverCard>()
            if (arr != null) {
                for (i in 0 until arr.length()) {
                    val row = arr.optJSONObject(i) ?: continue
                    out.add(
                        DiscoverCard(
                            sourceId = row.optInt("source", 0),
                            id = row.optString("id"),
                            name = row.optString("name"),
                            cover = row.optString("cover"),
                            creator = row.optString("creator"),
                            playsText = row.optString("playsText"),
                            count = row.optInt("count", 0),
                            official = row.optBoolean("official", false)
                        )
                    )
                }
            }
            return out to err
        }
    }
}

data class SourceInfo(
    val file: String,
    val filename: String,
    val name: String,
    val version: String,
    val author: String,
    val description: String,
    val ok: Boolean,
    val error: String,
    val subscribed: Boolean,
    val subscriptionId: String,
    val subscriptionUrl: String
)

data class SubscriptionInfo(
    val id: String,
    val url: String,
    val name: String,
    val version: String,
    val author: String,
    val file: String,
    val updatedAt: Long,
    val updatedText: String,
    val lastStatus: String,
    val lastOk: Boolean
)

data class SourcesSnapshot(
    val autoUpdateOnStart: Boolean = false,
    val sources: List<SourceInfo> = emptyList(),
    val subscriptions: List<SubscriptionInfo> = emptyList()
) {
    companion object {
        fun fromJson(text: String): SourcesSnapshot {
            val obj = runCatching { JSONObject(text) }.getOrNull() ?: return SourcesSnapshot()
            val sources = mutableListOf<SourceInfo>()
            val sArr = obj.optJSONArray("sources")
            if (sArr != null) {
                for (i in 0 until sArr.length()) {
                    val r = sArr.optJSONObject(i) ?: continue
                    sources.add(
                        SourceInfo(
                            file = r.optString("file"),
                            filename = r.optString("filename"),
                            name = r.optString("name"),
                            version = r.optString("version"),
                            author = r.optString("author"),
                            description = r.optString("description"),
                            ok = r.optBoolean("ok", true),
                            error = r.optString("error"),
                            subscribed = r.optBoolean("subscribed", false),
                            subscriptionId = r.optString("subscriptionId"),
                            subscriptionUrl = r.optString("subscriptionUrl")
                        )
                    )
                }
            }
            val subs = mutableListOf<SubscriptionInfo>()
            val subArr = obj.optJSONArray("subscriptions")
            if (subArr != null) {
                for (i in 0 until subArr.length()) {
                    val r = subArr.optJSONObject(i) ?: continue
                    subs.add(
                        SubscriptionInfo(
                            id = r.optString("id"),
                            url = r.optString("url"),
                            name = r.optString("name"),
                            version = r.optString("version"),
                            author = r.optString("author"),
                            file = r.optString("file"),
                            updatedAt = r.optLong("updatedAt", 0L),
                            updatedText = r.optString("updatedText"),
                            lastStatus = r.optString("lastStatus"),
                            lastOk = r.optBoolean("lastOk", true)
                        )
                    )
                }
            }
            return SourcesSnapshot(
                autoUpdateOnStart = obj.optBoolean("autoUpdateOnStart", false),
                sources = sources,
                subscriptions = subs
            )
        }
    }
}

data class WebdavConfig(
    val url: String = "",
    val username: String = "",
    val password: String = "",
    val remoteDir: String = "aino-player",
    val syncCookies: Boolean = false,
    val autoSyncOnStart: Boolean = false,
    val lastSyncAt: Long = 0L,
    val lastStatus: String = "",
    val lastOk: Boolean = true
) {
    val configured: Boolean get() = url.trim().isNotEmpty()

    fun toJson(): String = JSONObject().apply {
        put("url", url)
        put("username", username)
        put("password", password)
        put("remoteDir", remoteDir.ifBlank { "aino-player" })
        put("syncCookies", syncCookies)
        put("autoSyncOnStart", autoSyncOnStart)
    }.toString()

    companion object {
        fun fromJson(text: String): WebdavConfig {
            val obj = runCatching { JSONObject(text) }.getOrNull() ?: return WebdavConfig()
            return WebdavConfig(
                url = obj.optString("url"),
                username = obj.optString("username"),
                password = obj.optString("password"),
                remoteDir = obj.optString("remoteDir", "aino-player"),
                syncCookies = obj.optBoolean("syncCookies", false),
                autoSyncOnStart = obj.optBoolean("autoSyncOnStart", false),
                lastSyncAt = obj.optLong("lastSyncAt", 0L),
                lastStatus = obj.optString("lastStatus"),
                lastOk = obj.optBoolean("lastOk", true)
            )
        }
    }
}

data class ActionResult(
    val ok: Boolean,
    val message: String,
    val lastSyncAt: Long = 0L,
    val preferRemote: Boolean = false,
    val preferences: JSONObject? = null
) {
    companion object {
        fun fromJson(text: String): ActionResult {
            val obj = runCatching { JSONObject(text) }.getOrNull()
                ?: return ActionResult(false, "操作响应格式无效")
            return ActionResult(
                ok = obj.optBoolean("ok", false),
                message = obj.optString("message"),
                lastSyncAt = obj.optLong("lastSyncAt", 0L),
                preferRemote = obj.optBoolean("preferRemote", false),
                preferences = obj.optJSONObject("preferences")
            )
        }
    }
}

fun formatDuration(ms: Long): String {
    if (ms <= 0L) return "0:00"
    val totalSec = ms / 1000L
    val m = totalSec / 60L
    val s = totalSec % 60L
    return "%d:%02d".format(m, s)
}
