package com.aino.player.core

import android.content.Context
import org.json.JSONObject

data class AppPrefs(
    val darkTheme: Boolean = true,
    val quality: Int = 1,          // 0 标准, 1 高, 2 无损
    val lanePref: Int = 0,         // 0 第三方音源优先, 1 自带接口优先
    val smartSwitch: Boolean = true,
    val srcMask: Int = 0x3,        // 默认网易云 + QQ
    val playMode: PlayMode = PlayMode.RepeatAll,
    val neteaseCookie: String = "",
    val qqCookie: String = "",
    val neteaseUid: String = "",
    val qqUin: String = ""
) {
    fun toSyncJson(includeCookies: Boolean): String = JSONObject().apply {
        put("dark", darkTheme)
        put("quality", quality)
        put("mode", playMode.id)
        put("lane_pref", lanePref)
        put("source_smart_switch", smartSwitch)
        put("src_mask", srcMask)
        if (includeCookies) {
            put("netease_cookie", neteaseCookie)
            put("qq_cookie", qqCookie)
            put("netease_uid", neteaseUid)
            put("qq_uin", qqUin)
        }
    }.toString()
}

class PrefsStore(context: Context) {
    private val sp = context.getSharedPreferences("aino_prefs", Context.MODE_PRIVATE)

    fun load(): AppPrefs = AppPrefs(
        darkTheme = sp.getBoolean("dark", true),
        quality = sp.getInt("quality", 1).coerceIn(0, 2),
        lanePref = sp.getInt("lane_pref", 0).coerceIn(0, 1),
        smartSwitch = sp.getBoolean("smart_switch", true),
        srcMask = sp.getInt("src_mask", 0x3).takeIf { it != 0 } ?: 0x3,
        playMode = PlayMode.fromId(sp.getInt("play_mode", PlayMode.RepeatAll.id)),
        neteaseCookie = sp.getString("netease_cookie", "") ?: "",
        qqCookie = sp.getString("qq_cookie", "") ?: "",
        neteaseUid = sp.getString("netease_uid", "") ?: "",
        qqUin = sp.getString("qq_uin", "") ?: ""
    )

    fun save(p: AppPrefs) {
        sp.edit()
            .putBoolean("dark", p.darkTheme)
            .putInt("quality", p.quality)
            .putInt("lane_pref", p.lanePref)
            .putBoolean("smart_switch", p.smartSwitch)
            .putInt("src_mask", p.srcMask)
            .putInt("play_mode", p.playMode.id)
            .putString("netease_cookie", p.neteaseCookie)
            .putString("qq_cookie", p.qqCookie)
            .putString("netease_uid", p.neteaseUid)
            .putString("qq_uin", p.qqUin)
            .apply()
    }

    fun applySynced(current: AppPrefs, synced: JSONObject?, includeCookies: Boolean): AppPrefs {
        if (synced == null) return current
        var next = current
        if (synced.has("dark")) next = next.copy(darkTheme = synced.optBoolean("dark", next.darkTheme))
        if (synced.has("quality")) next = next.copy(quality = synced.optInt("quality", next.quality).coerceIn(0, 2))
        if (synced.has("mode")) next = next.copy(playMode = PlayMode.fromId(synced.optInt("mode", next.playMode.id)))
        if (synced.has("lane_pref")) next = next.copy(lanePref = synced.optInt("lane_pref", next.lanePref).coerceIn(0, 1))
        if (synced.has("source_smart_switch")) next = next.copy(smartSwitch = synced.optBoolean("source_smart_switch", next.smartSwitch))
        if (synced.has("src_mask")) {
            val mask = synced.optInt("src_mask", next.srcMask)
            if (mask != 0) next = next.copy(srcMask = mask)
        }
        if (includeCookies) {
            val ne = synced.optString("netease_cookie")
            if (ne.isNotBlank()) {
                next = next.copy(
                    neteaseCookie = ne,
                    neteaseUid = synced.optString("netease_uid").ifBlank { next.neteaseUid }
                )
            }
            val qq = synced.optString("qq_cookie")
            if (qq.isNotBlank()) {
                next = next.copy(
                    qqCookie = qq,
                    qqUin = synced.optString("qq_uin").ifBlank { next.qqUin }
                )
            }
        }
        save(next)
        return next
    }
}
