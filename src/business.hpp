// 业务：搜索、播放、登录、下载、歌单、持久化与后台状态；不依赖 aino。
#pragma once
#include "audio.hpp"
#include "background.hpp"
#include "cache.hpp"
#include "cover.hpp"
#include "discover.hpp"
#include "library.hpp"
#include "login.h"
#include "lyrics.hpp"
#include "net.hpp"
#include "netease_api.hpp"
#include "platform.hpp"
#include "qqapi.hpp"
#include "radio.hpp"
#include "sources.hpp"
#include "lx_subscription.hpp"
#if defined(AINO_BUNDLED_LX) && !defined(AINO_PLAYER_INTERFACE)
#include "bundled_lx.hpp"
#endif
#include "webdav.hpp"
#include "tag.hpp"
#include "../assets/aino_icon.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <charconv>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <numeric>
#include <shared_mutex>
#include <string>
#include <thread>
#include <vector>

// 业务：搜索、播放、登录、下载、歌单、持久化与后台状态；不依赖 aino。
// UI 可编辑交互状态，业务结果通过只读快照展示；不暴露锁或播放设备。
namespace player {
enum class PlayState { Idle, Resolving, Buffering, Ready, Playing, Paused, Failed };
enum class PlayMode { Sequential, Shuffle, RepeatAll, RepeatOne };
enum class PlaybackStage { Idle, Resolving, Probing, Buffering, Downloading, Decoding, Recovering, Playing, Paused, Failed };
enum class PlaybackFailure { None, Network, Decoder, Access, Device, Unavailable };
inline PlaybackFailure playback_failure(std::string error) {
    for (auto& c : error) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    for (const auto* word : {"会员", "权限", "vip", "403", "401", "-110"}) if (error.find(word) != std::string::npos) return PlaybackFailure::Access;
    for (const auto* word : {"设备", "device", "wasapi", "alsa", "pulse"}) if (error.find(word) != std::string::npos) return PlaybackFailure::Device;
    for (const auto* word : {"解码", "decode", "ffmpeg", "容器"}) if (error.find(word) != std::string::npos) return PlaybackFailure::Decoder;
    for (const auto* word : {"网络", "连接", "超时", "缓冲", "http", "timeout", "connection", "dns", "传输"}) if (error.find(word) != std::string::npos) return PlaybackFailure::Network;
    return error.empty() ? PlaybackFailure::None : PlaybackFailure::Unavailable;
}
inline const char* playback_failure_name(PlaybackFailure failure) {
    switch (failure) {
        case PlaybackFailure::Network: return "网络或缓冲中断";
        case PlaybackFailure::Decoder: return "解码失败";
        case PlaybackFailure::Access: return "账号权限受限";
        case PlaybackFailure::Device: return "音频设备不可用";
        case PlaybackFailure::Unavailable: return "曲目或音源不可用";
        default: return "—";
    }
}
inline const char* playback_stage_name(PlaybackStage stage) {
    switch (stage) {
        case PlaybackStage::Resolving: return "解析音源";
        case PlaybackStage::Probing: return "验证地址";
        case PlaybackStage::Buffering: return "缓冲音频";
        case PlaybackStage::Downloading: return "下载完整文件";
        case PlaybackStage::Decoding: return "解码音频";
        case PlaybackStage::Recovering: return "恢复播放";
        case PlaybackStage::Playing: return "播放中";
        case PlaybackStage::Paused: return "已暂停";
        case PlaybackStage::Failed: return "播放失败";
        default: return "空闲";
    }
}
inline const char* play_mode_name(PlayMode mode) {
    switch (mode) {
        case PlayMode::Sequential: return "顺序播放";
        case PlayMode::Shuffle: return "随机播放";
        case PlayMode::RepeatOne: return "单曲循环";
        default: return "列表循环";
    }
}
enum class ClearAction { None, Cookies, Library, Queue, Cache };
#ifndef AINO_PLAYER_VERSION
#define AINO_PLAYER_VERSION "0.0.0"
#endif
#ifndef AINO_PLAYER_RELEASE_VERSION
#define AINO_PLAYER_RELEASE_VERSION AINO_PLAYER_VERSION
#endif
inline constexpr const char* kVersion = AINO_PLAYER_VERSION;
namespace project {
inline constexpr const char* author = "sudoevolve";
inline constexpr const char* github = "https://github.com/sudoevolve/aino-player";
inline constexpr const char* license = "Apache-2.0";
}
enum class ProjectLink { Repository, Issues, License, Dependencies };
enum class UpdateStatus { Idle, Checking, Current, Available, Downloading, Installing, Installed, Failed, NoRelease };
struct UpdateView {
    UpdateStatus status = UpdateStatus::Idle;
    std::string version, release_url, asset_url, message, digest, release_notes, package_command;
    long long asset_size = 0;
    bool installer = false;
    int progress = 0;
};

// 只比较正式版，并只接受本仓库的 HTTPS 发布页面和安装包。
namespace updates {
inline constexpr const char* kReleases = "https://github.com/sudoevolve/aino-player/releases";
inline constexpr const char* kApi = "https://api.github.com/repos/sudoevolve/aino-player/releases/latest";
inline bool version_parts(std::string text, std::array<unsigned, 3>& parts) {
    if (!text.empty() && text.front() == 'v') text.erase(0, 1);
    size_t at = 0;
    for (size_t i = 0; i < parts.size(); ++i) {
        const auto start = at;
        unsigned value = 0;
        while (at < text.size() && text[at] >= '0' && text[at] <= '9') {
            if (value > 99999) return false;
            value = value * 10 + unsigned(text[at++] - '0');
        }
        if (at == start || (at - start > 1 && text[start] == '0')) return false;
        parts[i] = value;
        if (i + 1 < parts.size() && (at == text.size() || text[at++] != '.')) return false;
    }
    return at == text.size();
}
inline bool verified_asset(const UpdateView& view) {
    return view.asset_size > 0 && view.asset_size <= 64 * 1024 * 1024 && view.digest.size() == 71 &&
        view.digest.rfind("sha256:", 0) == 0 && view.digest.find_first_not_of("0123456789abcdef", 7) == std::string::npos;
}
inline UpdateView parse_release(const net::Response& response, const std::string& current, const std::string& suffix,
                                bool prefer_installer = true) {
    UpdateView view;
    view.status = UpdateStatus::Failed;
    if (!response.error.empty()) { view.message = "无法连接 GitHub，请检查网络后重试"; return view; }
    if (response.status == 404) { view.status = UpdateStatus::NoRelease; view.message = "GitHub 暂无正式版本"; return view; }
    if (response.status == 403 || response.status == 429) { view.message = "GitHub 请求受限，请稍后重试"; return view; }
    if (!response.ok()) { view.message = "GitHub 检查失败（HTTP " + std::to_string(response.status) + "）"; return view; }
    js::Value release;
    if (response.body.size() > 1024 * 1024 || !js::parse(response.body, release) || !release.is_object()) {
        view.message = "GitHub 返回的版本数据无效"; return view;
    }
    const auto tag = release["tag_name"].str();
    std::array<unsigned, 3> installed{}, latest{};
    const auto release_url = std::string(kReleases) + "/tag/" + tag;
    if (release["draft"].truthy() || release["prerelease"].truthy() ||
        !version_parts(current, installed) || !version_parts(tag, latest) || release["html_url"].str() != release_url) {
        view.message = "GitHub 正式版本信息无效"; return view;
    }
    view.version = tag; view.release_url = release_url;
    view.release_notes = release["body"].str();
    if (view.release_notes.size() > 65536) {
        size_t end = 65536;
        while (end > 0 && (static_cast<unsigned char>(view.release_notes[end]) & 0xc0) == 0x80) --end;
        view.release_notes.resize(end);
        view.release_notes += "\n\n更新说明较长，完整内容请查看发布页。";
    }
    view.status = latest > installed ? UpdateStatus::Available : UpdateStatus::Current;
    view.message = latest > installed ? "发现新版，可下载后更新" : "当前已是最新正式版";
    const auto prefix = std::string(kReleases) + "/download/" + tag + "/";
    const auto version = tag.front() == 'v' ? tag.substr(1) : tag;
    const bool windows = suffix == "windows-x64.exe" || suffix == "-windows-x64.exe";
    const auto installer_name = windows ? "aino-player-" + tag + "-setup-windows-x64.exe" :
        suffix == "_amd64.deb" ? "aino-player_" + version + "_amd64.deb" : std::string();
    const auto download_name = windows ? "aino-player-" + tag + "-windows-x64.exe" :
        suffix == ".x86_64.rpm" ? "aino-player-" + version + "-1.x86_64.rpm" :
        suffix == "-x86_64.pkg.tar.zst" ? "aino-player-" + version + "-1-x86_64.pkg.tar.zst" : std::string();
    for (const auto& asset : release["assets"].array) {
        const auto name = asset["name"].str(), url = asset["browser_download_url"].str();
        const bool installer = !installer_name.empty() && name == installer_name;
        if ((installer || (!download_name.empty() && name == download_name)) && url == prefix + name) {
            if (windows && installer && !prefer_installer) continue;
            if (!view.asset_url.empty() && (!installer || view.installer)) continue;
            view.asset_url = url; view.installer = installer;
            view.digest = asset["digest"].str();
            const double size = asset["size"].num();
            view.asset_size = std::isfinite(size) && size > 0 && size <= 64 * 1024 * 1024 && std::floor(size) == size ? (long long)size : 0;
        }
    }
    if (view.status == UpdateStatus::Available) {
        if (view.asset_url.empty()) view.message = "发现新版，但没有当前平台的安装包，请查看发布页";
        else if (view.installer && !verified_asset(view)) {
            view.installer = false;
            view.message = "发现新版；安装包缺少有效校验信息，请在浏览器中下载并核对";
        } else if (windows && !prefer_installer) view.message = "发现新版便携 EXE；下载后退出播放器并替换原文件，配置和歌单会保留";
    }
    return view;
}
inline const char* asset_suffix() {
#ifdef _WIN32
    return "windows-x64.exe";
#elif defined(__ANDROID__)
    return "";
#elif defined(__x86_64__)
    return platform::package_suffix();
#else
    return "";
#endif
}
} // namespace updates
// 播放状态的唯一数据定义；AsyncState 由 g_mu 保护，Snapshot 发布给 UI 只读访问。
struct PlaybackState {
    int gen = 0, playing = -1;
    PlayState ps = PlayState::Idle;
    PlaybackStage stage = PlaybackStage::Idle;
    music::Track now_track;
    std::string now_uid, now_cover, now_title, now_artist, now_quality = "—", now_short, error;
    int now_source = -1, now_lane = -1, now_origin = -1;
    std::string now_engine, route;
    bool now_swapped = false;
    float buffer = 0;
    long long cached_bytes = 0;
    std::string pending_path;
    long long pending_duration_ms = 0;
    unsigned recovery_attempts = 0;
};
struct Snapshot : PlaybackState {
    bool searching = false, pending_paused = false;
    library::SharedTracks tracks;
    std::vector<music::Track> results;
    std::vector<music::SourceReport> reports;
    int results_version = -1, tracks_version = -1, elapsed_ms = 0;
    long long buffered_ms = 0;
};

struct ForegroundShortcutSettings {
    bool enabled = true;
    // 0 播放/暂停, 1 上一首, 2 下一首, 3 音量+, 4 音量-, 5 快退 5 秒, 6 快进 5 秒, 7 快速搜索
    std::array<int, 8> keys{{0, 3, 4, 1, 2, 3, 4, 5}};
    std::array<int, 8> modifiers{{0, 1, 1, 0, 0, 0, 0, 1}};
    bool operator==(const ForegroundShortcutSettings& o) const {
        return enabled == o.enabled && keys == o.keys && modifiers == o.modifiers;
    }
};
inline const std::vector<std::string>& fg_shortcut_keys() {
    static const std::vector<std::string> names{
        "Space", "Up", "Down", "Left", "Right",
        "S", "K", "F", "P", "L", "J", "M", "N", "B",
        "F2", "F3", "F4", "F6", "F7", "F8", "F9", "停用"
    };
    return names;
}
inline const std::vector<std::string>& fg_shortcut_modifiers() {
    static const std::vector<std::string> names{"无", "Ctrl", "Alt", "Shift", "Ctrl+Shift"};
    return names;
}
inline std::string fg_shortcut_label(const ForegroundShortcutSettings& s, int i) {
    if (i < 0 || i >= int(s.keys.size())) return "停用";
    const auto& keys = fg_shortcut_keys();
    const auto& mods = fg_shortcut_modifiers();
    const int k = std::clamp(s.keys[size_t(i)], 0, int(keys.size()) - 1);
    if (k == int(keys.size()) - 1) return "停用";
    const int m = std::clamp(s.modifiers[size_t(i)], 0, int(mods.size()) - 1);
    return m == 0 ? keys[size_t(k)] : mods[size_t(m)] + "+" + keys[size_t(k)];
}

struct QuickResult { music::Track track; std::string playlist_key; int kind = 0; std::string title, detail; };
struct UiState {
    std::string query = "周杰伦";
    music::Settings settings;
    uint32_t src_mask = 0x3;   // 默认只开网易云 + QQ
    int tab = 1;
    float volume = 70.0f;
    bool normalize_volume = false, gapless = true;
    bool prefer_downloaded = true, smooth_playback = true, sleep_fade = true;
    bool pause_on_disconnect = true, pause_on_suspend = true, resume_after_suspend = false;
    bool auto_backup = true;
    bool shortcuts_open = false, quick_open = false;
    int quick_cursor = 0;
    bool quick_scroll_to_top = true;
    platform::ShortcutSettings shortcuts;
    ForegroundShortcutSettings fg_shortcuts;
    std::string shortcut_error;
    std::string shortcut_status;
    std::string quick_query, download_playlist_key;
    std::vector<QuickResult> quick_results;
    bool quick_loading = false;
    bool restore_favorites = true, restore_playlists = true, restore_settings = false, restore_equalizer = false, restore_sources = false;
    bool restore_preview_open = false, transfer_choosing = false;
    struct RestoreRow { std::string key, name, detail; bool selected = true; };
    std::vector<RestoreRow> restore_rows;
    std::vector<std::pair<std::string, std::string>> backup_files;
    int backup_selected = 0;
    size_t restore_missing = 0;
    std::vector<std::string> restore_missing_paths;
    bool playlist_add_open = false;
    std::vector<music::Track> playlist_add_tracks;
    std::string playlist_add_name, playlist_add_key;
    std::string restore_preview;
    audio::EqualizerSettings equalizer;
    bool audio_effects_open = false;
    float pos_ms = 0.0f;
    float dur_ms = 0.0f;
    float frame_ms = 0.0f;
    int seek_to = -1;
    bool search_scroll_to_top = false, playlist_scroll_to_top = false;
    bool discover_scroll_to_top = true, playlist_search_scroll_to_top = true;
    float playlist_scroll_offset = 0;
    bool playlist_restore_scroll = false;
    bool config_dirty = false;   // 音量 / 音源开关 / Cookie 变了，等合适时机落盘
    double last_save_s = 0.0;

    // 外观
    bool dark = false;
    int ui_font_percent = 100; // 界面字号：100 / 115 / 130，只缩放文本
    bool tray_enabled = true, window_hidden = false;
    int close_behavior = 0; // 0 询问，1 到托盘，2 退出；旧版 bool 仅保留配置兼容。
    bool close_dialog = false, close_remember = false;
    bool media_available = false, tray_available = false;
    platform::LyricOverlaySettings lyric_overlay;
    std::string lyric_overlay_error;
    bool overlay_settings = false;
    std::string output_device, lyric_file_path;
    int download_filter = 0, download_sort = 0;
    bool lyric_tools = false, device_loading = false;
    bool lyric_match_open = false, lyric_match_loading = false, lyric_match_scroll_to_top = true;
    std::string lyric_match_query, lyric_match_uid, lyric_match_error;
    std::vector<music::Variant> lyric_match_candidates;
    int search_kind = 0, playlist_search_site = 0;
    std::vector<audio::OutputDevice> output_devices;
    std::string device_error;
    // 歌词面板（Apple Music 那种右侧抽屉）
    bool lyrics_open = false;
    bool queue_open = false;
    // 账号登录态（cookie 存在 settings 里，uin/uid 单独存）
    std::string qq_uin;
    std::string ne_uid;
    // 歌单页当前看的是哪个账号（0=网易云 1=QQ）
    int pl_site = 2;
    // Android account input is transient. Only validated account data goes into Settings.
    int account_site = -1;
    unsigned account_request = 0;
    bool account_pending = false;
    std::string account_input, account_error;
    int sources_tab = 0;   // 音源页：0 = 第三方音源，1 = 自带接口
    bool sources_show_failed = false;  // 是否展开"没能加载"的脚本
    bool source_sub_open = false;      // 链接导入与订阅管理弹窗
    bool source_sub_save = true;       // 导入链接时默认保存为订阅
    std::string source_sub_url;
    std::string playlist_link;
    std::string local_name;
    std::string local_folder;
    bool scan_recursive = true;
    bool watch_folders = false;
    std::string playlist_filter, playlist_rename, library_transfer_path, keyboard_list_target;
    int playlist_sort = 0;
    bool playlist_manage = false;
    bool importing_playlist = false;
    bool opening_local = false, choosing_local = false, setting_default_player = false;
    int catalog_section = 0;
    int library_add_mode = -1; // 收起 / 文件夹 / 在线链接 / 当前队列
    std::string remove_playlist_key;
    int settings_tab = 0;
    bool update_settings = false;
    ClearAction clear_action = ClearAction::None;
    // 发现页平台（0=网易云，1=QQ）
    int disc_site = 0;   // UI 用索引，配置和 WebDAV 保存稳定的平台编号。
    std::string qishui_topic = "华语流行";
    bool recommendation_loading = false;
    bool radio_active = false, radio_loading = false;
    std::string radio_method;
    PlayMode play_mode = PlayMode::RepeatAll;
    unsigned long long sleep_deadline = 0;
    unsigned sleep_remaining_seconds = 0;
    bool sleep_after_track = false;
    // 下载
    std::string download_dir;    // 空 = 用默认 %USERPROFILE%\Music\aino player
    webdav::Config webdav;
    bool webdav_show_password = false;
    bool webdav_dirty = false;
    // 提示条：底栏不再放长错误文本，一次性消息统一走 toast
    std::string toast;
    unsigned long long toast_undo_id = 0;
    bool notifications_open = false;
};
struct Notification { std::string text; unsigned long long time = 0; int duration_ms = 3600; unsigned long long undo_id = 0; };
const std::deque<Notification>& notifications();
void clear_notifications();

struct DlItem {
    int percent = 0;
    bool done = false;
    bool failed = false;
    bool publishing = false;
    bool queued = true;
    bool preview = false;
    std::string path;
    long long created_at = 0, finished_at = 0, bytes = 0;
    bool cancelled = false, missing = false;
    music::Track track;
    std::string source_key; // 空值表示历史记录来源未经验证。
    std::string name;   // 保存的文件名
    std::string err;
};

struct QqSnap {
    bool logged = false;
    bool loading = false;
    std::string nickname, err, note;
    std::vector<qq::Playlist> playlists;
};

struct NeSnap {
    bool logged = false;
    bool loading = false;
    std::string nickname, err, uid;
    std::vector<ne::Playlist> playlists;
};
struct DiscSnap {
    bool loading = false, more = true;
    std::string query;
    int site = 0;
    int version = -1;
    std::vector<disc::Card> cards;
    std::vector<music::Track> songs;
    disc::Heats heats;
    std::string err;
};

struct LoginView { bool connecting = false; std::string note; };
struct LyricView { std::shared_ptr<const lyr::Doc> doc; std::string uid; bool loading = false; };
struct StoragePaths { std::string config, cache, current_cache; };
struct PlaylistView {
    bool open = false, loading = false, saved = false;
    int return_tab = 3;
    unsigned library_revision = 0;
    library::Playlist playlist;
    std::string error;
    std::vector<int> rows;
    bool catalog_open = false, albums_loaded = false, loading_more = false;
    music::CatalogTarget catalog;
    music::Track catalog_seed;
    int catalog_artist_index = 0;
    std::vector<music::CatalogTarget> albums;
    std::vector<int> album_rows;
    std::string description, albums_error;
    bool tracks_more = false, albums_more = false;
    bool tracks_retry_append = false, albums_retry_append = false;
    int tracks_offset = 0, albums_offset = 0;
    int remote_total = -1;
    std::string more_error;
};
struct ViewModel {
    UiState& ui;
    const Snapshot& playback;
    const library::Library& library;
    const QqSnap& qq;
    const NeSnap& netease;
    const DiscSnap& discovery;
    const DiscSnap& playlist_search;
    const std::map<std::string, DlItem>& downloads;
    const std::array<LoginView, 3>& login;
    const LyricView& lyrics;
    const StoragePaths& paths;
    const UpdateView& update;
    const PlaylistView& playlist;
    int sync_site, sync_index;
    unsigned long long toast_until;
    std::shared_ptr<const library::Library> library_storage;
    unsigned library_revision = 0;
    const library::FavoriteIndex& favorites;
};
inline std::string track_uid(const music::Track& track) {
    const auto& variant = track.current();
    return music::variant_uid(variant);
}
/** @brief 查找队列中真正的当前歌曲；播放游标可能已因移除当前行而指向前一首。 */
inline int current_queue_index(const Snapshot& snapshot) {
    if (snapshot.now_uid.empty()) return -1;
    const auto matches = [&](int index) {
        return index >= 0 && index < int(snapshot.tracks.size()) &&
            !snapshot.tracks[size_t(index)].variants.empty() && track_uid(snapshot.tracks[size_t(index)]) == snapshot.now_uid;
    };
    if (matches(snapshot.playing)) return snapshot.playing;
    for (int i = 0; i < int(snapshot.tracks.size()); ++i) if (matches(i)) return i;
    return -1;
}
} // namespace player

namespace player {
inline std::string fmt_time(long long ms) {
    if (ms < 0) ms = 0;
    const long long total = ms / 1000;
    char buf[32];
    std::snprintf(buf, sizeof buf, "%lld:%02lld", total / 60, total % 60);
    return buf;
}

inline std::string fmt_size(long long bytes) {
    char buf[32];
    if (bytes >= 1024 * 1024) std::snprintf(buf, sizeof buf, "%.1f MB", double(bytes) / (1024.0 * 1024.0));
    else if (bytes >= 1024) std::snprintf(buf, sizeof buf, "%.0f KB", double(bytes) / 1024.0);
    else std::snprintf(buf, sizeof buf, "%lld B", bytes);
    return buf;
}

} // namespace player

// UI 动作与应用生命周期接口；后台资源和互斥锁留在控制器实现中。
namespace player {
struct HostCallbacks { std::function<void()> wake; std::function<void()> activate; std::function<void()> close; std::function<void*()> native_window; std::function<bool()> hide; };
ViewModel view_model();
bool initialize(bool smoke_test);
void start(HostCallbacks host);
void tick();
void bootstrap(bool initial_search, bool smoke_test);
void finish_frame(float frame_ms);
int background_tick_interval_ms();
void shutdown(bool smoke_test);
void cancel_login(int site);
void seek_playback(int milliseconds);
void choose_source(int index, int variant, bool replay);
void library_remove(size_t index);
void library_choose_folder(bool import_now = false);
void open_local_files(std::vector<std::string> paths);
void choose_local_audio();
void configure_default_player();
void playlist_filter_rows();
void playlist_rename_local();
void library_export(bool playlist_only, bool overwrite = false);
void library_restore();
void confirm_library_restore();
void library_relocate();
void queue_move(int from, int to);
void download_current();
void request_current_lyrics(bool force = false);
std::pair<std::string, std::string> floating_lyric_text();
platform::LyricOverlayProgress floating_lyric_progress();
void set_floating_lyrics_enabled(bool enabled);
void open_data_directory(const std::string& path);
std::shared_ptr<const cover::Image> cover_image(const std::string& url);
void start_search();
void search_more();
void retry_search_source(int source);
void start_play(int index);
void play_with_source(const music::Track& track, int lane, std::string source_file);
void toggle_pause();
void media_action(const platform::MediaEvent& event);
void play_step(int delta, bool automatic = false);
void set_play_mode(PlayMode mode);
void set_sleep_timer(int minutes, bool after_track = false);
void queue_play_next(const music::Track& track);
void set_volume(float v);
void toast(const std::string& text, int ms = 3600, unsigned long long undo_id = 0);
void start_download(music::Track track, music::Settings st);
void cancel_download(const std::string& uid);
void cancel_all_downloads();
void retry_failed_downloads();
void clear_finished_downloads();
void retry_download(const std::string& uid);
void reveal_download(const std::string& uid);
void relocate_download(const std::string& uid);
void play_download(const std::string& uid, bool enqueue = false);
void save_download_playlist(const std::string& uid);
void undo_last_action();
std::string undo_action_label(unsigned long long id = 0);
void show_backup_directory();
void choose_backup(bool save);
void list_backups();
void begin_playlist_add(std::vector<music::Track> tracks);
void confirm_playlist_add();
void refresh_quick_search();
void refresh_covers();
void reveal_local_track(const music::Track& track);
void recent_play(size_t index);
void recent_clear();
int lyric_offset();
void change_lyric_offset(int delta, bool reset = false);
void use_local_lyrics(bool reset = false);
void choose_local_lyrics();
void search_lyric_matches();
void select_lyric_match(const std::string& id);
void resolve_window_close(bool to_tray);
void refresh_output_devices();
void set_normalization(bool enabled);
void set_gapless(bool enabled);
void set_equalizer(audio::EqualizerSettings settings);
std::string playback_diagnostics();
std::string playback_route();
inline bool retry_stream(unsigned attempts) { return attempts <= 2; }
void select_output_device(const std::string& id);
void qq_refresh();
void ne_refresh();
void qq_open_playlist(int idx);
void ne_open_playlist(int idx);
void playlist_sync_to(int site, int idx);
bool queue_push(const music::Track& t);
void play_track(const music::Track& track);
void queue_clear();
void queue_remove(int idx);
void disc_refresh(int site);
void disc_more();
void play_discovery_song(int index);
void search_playlists(bool append = false);
void open_playlist_card(const disc::Card& card);
void disc_open(int idx);
void daily_recommendations();
void play_similar(const music::Track& track);
void stop_radio();
void favorite_toggle(const music::Track& track);
enum class BatchAction { Enqueue, Favorite, Download, RemovePlaylist, RemoveQueue };
void batch_tracks(std::vector<music::Track> tracks, BatchAction action, std::string playlist_key = {});
void library_open(size_t index);
void library_save_current();
void playlist_open_remote(library::Playlist playlist);
void playlist_load_more();
void library_fetch(library::Playlist playlist);
void bilibili_open_parts(const music::Track& track);
void open_track_artist(const music::Track& track, int artist_index = 0);
void begin_login(int site);
#ifdef __ANDROID__
void validate_mobile_account();
void close_mobile_account();
#endif
void clear_data(ClearAction action);
void check_updates(bool notify = true);
void open_update(bool download);
void download_update_package();
void cancel_update_download();
void open_project(ProjectLink link);
const cover::Image& brand_icon();
std::string default_download_dir();
} // namespace player

namespace player {
enum class LxTask { None, Import, Fetch, Reload, Subscribe };
struct LxSourceView {
    struct Platform { std::string name, status, detail; int state = 0; }; // 0 未测，1 检测，2 可用，3 失败，4 不支持，5 未完成，6 冷却。
    std::vector<Platform> platforms;
    std::string name, version, error, file;   // file 是磁盘上的完整路径，删除时用它
    std::string subscription_id, subscription_url, subscription_status;
    bool ok = false;
    bool removed = false;
    bool fixed = false;
    bool subscribed = false;
    int health_rank = 1;
    int latency_ms = 300001;
    int selection_position = 100000;
    std::string health;
};
LxTask source_task();
const std::string& source_fetch_progress();
const std::string& source_fetch_summary();
const std::vector<LxSourceView>& lx_source_status();
const std::vector<lx::sub::Subscription>& lx_source_subscriptions();
bool lx_subscriptions_auto_update();
void lx_set_subscriptions_auto_update(bool enabled);
void lx_import_source_url(const std::string& url, bool subscribe);
void lx_update_subscription(const std::string& id);
void lx_update_all_subscriptions(bool silent_if_empty = false);
void lx_remove_subscription(const std::string& id);
bool webdav_busy();
const std::string& webdav_progress();
void webdav_test_connection();
void webdav_upload();
void webdav_download();
void webdav_sync(bool quiet = false);
music::Source source_order_platform();
bool lx_sources_loading();
void lx_import_source();

void lx_fetch_online_sources();
void lx_reload_sources();
void lx_check_sources(bool force = false);
void lx_check_source(const std::string& file);
bool lx_source_check_busy();
bool lx_source_checking(const std::string& file);
void lx_move_source(const std::string& file, const std::string& target);
const std::string& source_check_status();
void set_source_smart_switch(bool enabled);
std::string source_routing_status();
void lx_remove_source(const std::string& path);
void lx_restore_source(const std::string& path);
void request_frame();
void play_search_result(int index);
void playlist_play(int index);
void open_track_album(const music::Track& track);
void playlist_home();
void playlist_choose_source(int index, int variant, bool replay);
void choose_search_source(int index, int variant, bool replay);
void library_save_remote(int site, int index);
void library_import_folder(const std::string& folder, bool recursive);
void playlist_close();
void catalog_load_more();
void catalog_retry();
void catalog_open_album(int index);
void catalog_switch_section(int section);
void playlist_save_view();
void library_import_link();

}
namespace player::config { void load(UiState& state); bool save(UiState& state); }
#ifndef AINO_PLAYER_INTERFACE
namespace player::config {
static std::string config_path() {
    const auto dir = platform::config_dir();
    return dir.empty() ? std::string() : platform::join(dir, "config.ini");
}

static std::string read_line_value(const std::string& line, const char* key) {
    const std::string k(key);
    if (line.rfind(k + "=", 0) != 0) return std::string();
    return line.substr(k.size() + 1);
}

static int config_integer(const std::string& text, int fallback, int low, int high) {
    long long value = 0;
    const auto result = std::from_chars(text.data(), text.data()+text.size(), value);
    if (result.ec != std::errc() || result.ptr != text.data()+text.size()) return fallback;
    return int(std::clamp<long long>(value, low, high));
}
static float config_volume(double value) { return std::isfinite(value) ? float(std::clamp(value, 0.0, 100.0)) : 70.0f; }

void load(UiState& state) {
    const std::string path = config_path();
    if (path.empty()) return;
    std::FILE* f = platform::fopen(path, "rb");  // 用户名可能是中文
    if (!f) return;
    char buf[65536];
    bool has_version = false, has_play_mode = false;
    while (std::fgets(buf, sizeof buf, f)) {
        std::string line(buf);
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::string v = read_line_value(line, "shortcuts_enabled"); if (!v.empty()) state.shortcuts.enabled = v != "0";
        for (int i = 0; i < 4; ++i) {
            v = read_line_value(line, ("shortcut_key_" + std::to_string(i)).c_str()); if (!v.empty()) state.shortcuts.keys[size_t(i)] = config_integer(v, state.shortcuts.keys[size_t(i)], 0, 14);
            v = read_line_value(line, ("shortcut_mod_" + std::to_string(i)).c_str()); if (!v.empty()) state.shortcuts.modifiers[size_t(i)] = config_integer(v, state.shortcuts.modifiers[size_t(i)], 0, 3);
        }
        v = read_line_value(line, "fg_shortcuts_enabled"); if (!v.empty()) state.fg_shortcuts.enabled = v != "0";
        for (int i = 0; i < 8; ++i) {
            v = read_line_value(line, ("fg_shortcut_key_" + std::to_string(i)).c_str()); if (!v.empty()) state.fg_shortcuts.keys[size_t(i)] = config_integer(v, state.fg_shortcuts.keys[size_t(i)], 0, 21);
            v = read_line_value(line, ("fg_shortcut_mod_" + std::to_string(i)).c_str()); if (!v.empty()) state.fg_shortcuts.modifiers[size_t(i)] = config_integer(v, state.fg_shortcuts.modifiers[size_t(i)], 0, 4);
        }
        v = read_line_value(line, "volume");
        if (!v.empty()) { double value = 0; if (js::finite_number(v, value)) state.volume = config_volume(value); }
        v = read_line_value(line, "normalize_volume");
        if (!v.empty()) state.normalize_volume = v != "0";
        v = read_line_value(line, "gapless");
        if (!v.empty()) state.gapless = v != "0";
        for (const auto& flag : {std::make_pair("prefer_downloaded", &state.prefer_downloaded),
            {"smooth_playback", &state.smooth_playback}, {"sleep_fade", &state.sleep_fade},
            {"pause_on_disconnect", &state.pause_on_disconnect}, {"pause_on_suspend", &state.pause_on_suspend},
            {"resume_after_suspend", &state.resume_after_suspend}, {"auto_backup", &state.auto_backup}}) {
            const auto value = read_line_value(line, flag.first); if (!value.empty()) *flag.second = value != "0";
        }
        v = read_line_value(line, "download_playlist_key");
        if (!v.empty()) state.download_playlist_key = v;
        v = read_line_value(line, "eq_enabled");
        if (!v.empty()) state.equalizer.enabled = v != "0";
        v = read_line_value(line, "output_device");
        if (!v.empty()) state.output_device = v;
        v = read_line_value(line, "tray_enabled");
        if (!v.empty()) state.tray_enabled = v != "0";
        v = read_line_value(line, "close_to_tray");
        if (!v.empty()) state.close_behavior = v == "1" ? 1 : 0;
        v = read_line_value(line, "close_behavior");
        if (!v.empty()) state.close_behavior = config_integer(v, state.close_behavior, 0, 2);
        v = read_line_value(line, "discovery_source");
        if (!v.empty()) {
            const int site = music::discovery_site(config_integer(v, -1, -1, music::kSourceCount));
            if (site >= 0) state.disc_site = site;
        }
        v = read_line_value(line, "sources");
        if (!v.empty()) {
            const uint32_t m = uint32_t(std::strtoul(v.c_str(), nullptr, 10));
            // 老配置里可能还开着已删除的平台，这里直接清掉
            uint32_t allowed = 0;
            for (music::Source src : music::kPlatforms) allowed |= 1u << int(src);
            state.src_mask = m & allowed;
            if (!state.src_mask && m) state.src_mask = 0x3u; // 旧配置只启用历史平台时，恢复默认平台。
            if (m != state.src_mask) state.config_dirty = true;
        }
        v = read_line_value(line, "netease_cookie");
        if (!v.empty()) state.settings.netease_cookie = v;
        v = read_line_value(line, "qq_cookie");
        if (!v.empty()) state.settings.qq_cookie = v;
        v = read_line_value(line, "download_dir");
        if (!v.empty()) state.download_dir = v;
        v = read_line_value(line, "qq_uin");
        if (!v.empty()) state.qq_uin = v;
        v = read_line_value(line, "netease_uid");
        if (!v.empty()) state.ne_uid = v;
        v = read_line_value(line, "dark");
        if (!v.empty()) state.dark = (v != "0");
        v = read_line_value(line, "ui_font_percent");
        if (!v.empty()) {
            const int percent = config_integer(v, 100, 100, 130);
            state.ui_font_percent = percent >= 123 ? 130 : percent >= 108 ? 115 : 100;
        }
        auto& overlay = state.lyric_overlay;
        const std::pair<const char*, bool*> overlay_flags[]{{"overlay_enabled", &overlay.enabled}, {"overlay_double_line", &overlay.double_line},
            {"overlay_locked", &overlay.locked}, {"overlay_translation", &overlay.translation}, {"overlay_topmost", &overlay.topmost}, {"overlay_karaoke", &overlay.karaoke}};
        for (const auto& flag : overlay_flags) { v = read_line_value(line, flag.first); if (!v.empty()) *flag.second = v != "0"; }
        const auto integer = [&](const char* key, int& field, int low, int high) {
            const auto value = read_line_value(line, key);
            if (!value.empty()) field = config_integer(value, field, low, high);
        };
        integer("overlay_opacity", overlay.opacity, 10, 100); integer("overlay_background", overlay.background, 0, 90);
        integer("eq_preamp", state.equalizer.preamp_db, -12, 12);
        for (size_t i = 0; i < state.equalizer.gains_db.size(); ++i)
            integer(("eq_band_" + std::to_string(i)).c_str(), state.equalizer.gains_db[i], -12, 12);
        integer("overlay_font", overlay.font_size, 12, 64); integer("overlay_width", overlay.width, 220, 1200);
        integer("overlay_placement", overlay.placement, 0, 1); integer("overlay_offset", overlay.panel_offset, -500, 500);
        integer("overlay_x", overlay.x, -32000, 32000); integer("overlay_y", overlay.y, -32000, 32000);
        for (const auto& color : {std::make_pair("overlay_sung_color", &overlay.sung_color), std::make_pair("overlay_unsung_color", &overlay.unsung_color), std::make_pair("overlay_background_color", &overlay.background_color)}) {
            const auto value = read_line_value(line, color.first);
            char* end = nullptr;
            if (value.size() == 6 && value.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos) {
                const auto rgb = std::strtoul(value.c_str(), &end, 16);
                if (end == value.c_str() + value.size() && rgb <= 0xffffff) *color.second = uint32_t(rgb);
            }
        }
        v = read_line_value(line, "watch_folders");
        if (!v.empty()) state.watch_folders = v != "0";
        v = read_line_value(line, "quality");
        if (!v.empty()) state.settings.quality = config_integer(v, state.settings.quality, 0, 2);
        v = read_line_value(line, "lane_pref");
        if (!v.empty()) state.settings.lane_pref = config_integer(v, state.settings.lane_pref, 0, 1);
        v = read_line_value(line, "source_smart_switch");
        if (!v.empty()) state.settings.source_smart_switch = v != "0";
        v = read_line_value(line, "lane_enable");
        if (!v.empty()) {
            const uint32_t m = uint32_t(std::strtoul(v.c_str(), nullptr, 10));
            for (int i = 0; i < music::kLaneCount; ++i) state.settings.lane_enable[i] = (m >> i) & 1u;
            // 两条都关掉等于听不了歌，至少留一条
            if (!state.settings.lane_enable[0] && !state.settings.lane_enable[1])
                state.settings.lane_enable[1] = true;
        }
        v = read_line_value(line, "embed_cover");
        if (!v.empty()) state.settings.embed_cover = (v != "0");
        v = read_line_value(line, "embed_lyrics");
        if (!v.empty()) state.settings.embed_lyrics = (v != "0");
        v = read_line_value(line, "loop_list");
        if (!v.empty() && !has_play_mode) state.play_mode = v == "0" ? PlayMode::Sequential : PlayMode::RepeatAll;
        v = read_line_value(line, "play_mode");
        if (v == "0" || v == "1" || v == "2" || v == "3") {
            state.play_mode = PlayMode(std::atoi(v.c_str())); has_play_mode = true;
        }
        v = read_line_value(line, "config_version");
        if (!v.empty()) has_version = config_integer(v, 0, 0, INT_MAX) >= 2;
    }
    std::fclose(f);

    // 保留旧配置版本迁移；平台位始终按当前支持列表过滤。
    if (!has_version) state.config_dirty = true;
}

// UI 线程只提取需要保存的字段，后台不读取正在变化的 UiState。
static std::string serialize(const UiState& state) {
    std::string data;
    data.reserve(4096);
    const auto append = [&](const char* format, auto... args) {
        char local[512];
        const int n = std::snprintf(local, sizeof local, format, args...);
        if (n < 0) throw std::runtime_error("配置格式化失败");
        if (size_t(n) < sizeof local) data.append(local, size_t(n));
        else {
            const auto offset = data.size();
            data.resize(offset + size_t(n) + 1);
            std::snprintf(data.data() + offset, size_t(n) + 1, format, args...);
            data.pop_back();
        }
    };
    data.append("# aino player 配置（Cookie 明文放在本机，介意就别填）\n");
    data.append("config_version=2\n");
    append("watch_folders=%d\n", state.watch_folders);
    append("volume=%d\n", int(state.volume));
    append("shortcuts_enabled=%d\n", state.shortcuts.enabled);
    for (int i = 0; i < 4; ++i) append("shortcut_key_%d=%d\nshortcut_mod_%d=%d\n", i, state.shortcuts.keys[size_t(i)], i, state.shortcuts.modifiers[size_t(i)]);
    append("fg_shortcuts_enabled=%d\n", state.fg_shortcuts.enabled);
    for (int i = 0; i < 8; ++i) append("fg_shortcut_key_%d=%d\nfg_shortcut_mod_%d=%d\n", i, state.fg_shortcuts.keys[size_t(i)], i, state.fg_shortcuts.modifiers[size_t(i)]);
    append("normalize_volume=%d\ngapless=%d\n", state.normalize_volume, state.gapless);
    append("eq_enabled=%d\neq_preamp=%d\n", state.equalizer.enabled, state.equalizer.preamp_db);
    for (size_t i = 0; i < state.equalizer.gains_db.size(); ++i) append("eq_band_%zu=%d\n", i, state.equalizer.gains_db[i]);
    append("sources=%u\n", state.src_mask);
    append("discovery_source=%d\n", int(music::discovery_source(state.disc_site)));
    append("netease_cookie=%s\n", state.settings.netease_cookie.c_str());
    append("qq_cookie=%s\n", state.settings.qq_cookie.c_str());
    append("download_dir=%s\n", state.download_dir.c_str());
    append("qq_uin=%s\n", state.qq_uin.c_str());
    append("netease_uid=%s\n", state.ne_uid.c_str());
    append("close_to_tray=%d\ntray_enabled=%d\noutput_device=%s\n", state.close_behavior == 1, state.tray_enabled, state.output_device.c_str());
    append("close_behavior=%d\n", state.close_behavior);
    append("dark=%d\n", state.dark ? 1 : 0);
    append("ui_font_percent=%d\n", state.ui_font_percent);
    append("prefer_downloaded=%d\nsmooth_playback=%d\nsleep_fade=%d\npause_on_disconnect=%d\npause_on_suspend=%d\nresume_after_suspend=%d\nauto_backup=%d\ndownload_playlist_key=%s\n",
        state.prefer_downloaded, state.smooth_playback, state.sleep_fade, state.pause_on_disconnect,
        state.pause_on_suspend, state.resume_after_suspend, state.auto_backup, state.download_playlist_key.c_str());
    const auto& overlay = state.lyric_overlay;
    append("overlay_enabled=%d\noverlay_double_line=%d\noverlay_locked=%d\noverlay_translation=%d\n",
        overlay.enabled, overlay.double_line, overlay.locked, overlay.translation);
    append("overlay_opacity=%d\noverlay_background=%d\noverlay_font=%d\noverlay_width=%d\n",
        overlay.opacity, overlay.background, overlay.font_size, overlay.width);
    append("overlay_placement=%d\noverlay_offset=%d\noverlay_x=%d\noverlay_y=%d\n",
        overlay.placement, overlay.panel_offset, overlay.x, overlay.y);
    append("overlay_topmost=%d\noverlay_karaoke=%d\noverlay_sung_color=%06x\noverlay_unsung_color=%06x\noverlay_background_color=%06x\n",
        overlay.topmost, overlay.karaoke, unsigned(overlay.sung_color), unsigned(overlay.unsung_color), unsigned(overlay.background_color));
    append("quality=%d\n", state.settings.quality);
    append("lane_pref=%d\n", state.settings.lane_pref);
    append("source_smart_switch=%d\n", state.settings.source_smart_switch);
    append("lane_enable=%u\n", unsigned(state.settings.lane_enable[0] ? 1 : 0) |
                                        unsigned(state.settings.lane_enable[1] ? 2 : 0));
    append("embed_cover=%d\n", state.settings.embed_cover ? 1 : 0);
    append("embed_lyrics=%d\n", state.settings.embed_lyrics ? 1 : 0);
    append("play_mode=%d\n", int(state.play_mode));
    append("loop_list=%d\n", state.play_mode == PlayMode::Sequential ? 0 : 1);
    return data;
}

static std::atomic<unsigned long long> save_version{0};
static bool write_config(const std::string& data, unsigned long long version) {
    static std::mutex writer;
    std::lock_guard<std::mutex> lock(writer);
    // 更新的保存请求（包括退出和清除账号）已经接管，不能用旧任务覆盖它。
    if (version != save_version.load()) return true;
    const std::string path = config_path();
    if (path.empty()) return false;
    const auto temporary = path + ".tmp";
    std::FILE* f = platform::fopen(temporary, "wb");
    if (!f) return false;
    const bool written = std::fwrite(data.data(), 1, data.size(), f) == data.size() &&
                         !std::ferror(f) && platform::flush_file(f);
    const bool closed = std::fclose(f) == 0;
    if (!written || !closed || !platform::replace_file(temporary, path)) { platform::remove(temporary); return false; }
    return true;
}

bool save(UiState& state) {
    state.volume = config_volume(state.volume);
    if (!write_config(serialize(state), ++save_version)) {
        state.config_dirty = true;
        return false;
    }
    state.config_dirty = false;
    return true;
}

} // namespace player::config

namespace player {

// 异步区：这些字段由后台线程写，主线程每帧拷快照读
struct AsyncState : PlaybackState {
    bool searching = false;
    int forced_lane = -1;
    std::string forced_source; // 当前歌曲的手动选源；恢复取流与 seek 沿用，不持久化。
    bool queue_cursor_known = false; // 删除队首后 -1 是有效的前驱位置，不等同于丢失当前位置。
    library::SharedTracks tracks; // 读取使用 const；UI、队列保存共享版本，编辑时分离。
    std::vector<music::Track> results;
    std::vector<music::SourceReport> reports;
    int results_version = -1, tracks_version = 0, elapsed_ms = 0;
    long long position_ms = 0, recovery_progress_ms = 0;
};

static AsyncState g_as;
static std::atomic<int> g_play_generation{0};
static std::shared_ptr<audio::Stream> g_pending_stream; // g_mu；仅用于向主线程交接设备数据源。
static audio::StreamSpec g_active_stream_spec; // g_mu；seek 重建使用，不保存 URL 到磁盘。
static bool g_play_ready_paused = false; // g_mu
static int g_track_failure_gen = -1; // g_mu；仅取流/文件失败允许跳歌，设备故障保留现场。
static std::set<std::string> g_failed_tracks; // 主线程；一次连续失败链，手动点播时清空。
static std::mutex g_mu;
struct PlaybackEvent {
    unsigned long long at = 0;
    int generation = 0, source = -1;
    PlaybackStage stage = PlaybackStage::Idle;
    PlaybackFailure failure = PlaybackFailure::None;
    int queue_index = -1, queue_count = 0;
};
static std::deque<PlaybackEvent> g_playback_events; // g_mu；只记录结构化状态，不保存 URL、请求头、Cookie 或路径。
static void playback_stage(int gen, PlaybackStage stage, PlaybackFailure failure = PlaybackFailure::None) {
    std::lock_guard<std::mutex> lock(g_mu);
    if (g_as.gen != gen) return;
    g_as.stage = stage;
    if (!g_playback_events.empty() && g_playback_events.back().generation == gen && g_playback_events.back().stage == stage) return;
    if (g_playback_events.size() >= 64) g_playback_events.pop_front();
    if (stage == PlaybackStage::Failed && failure == PlaybackFailure::None) failure = playback_failure(g_as.error);
    g_playback_events.push_back({platform::ticks(), gen, g_as.now_source, stage, failure,
        g_as.playing, int(g_as.tracks.size())});
}
static std::atomic<bool> g_shutdown{false};
struct SearchRequest {
    std::string keyword; music::Settings settings; int generation = 0; bool append = false;
    std::array<int, music::kSourceCount> pages{};
};
struct SearchState {
    std::atomic<int> generation{0};
    std::string keyword;
    std::array<int, music::kSourceCount> pages{};
    SearchRequest pending;
    bool worker = false;
};
static SearchState g_search; // 请求队列由 g_mu 保护；导航与分页输入仅 UI 线程修改。
// 基础刷新节奏由 tick 设置；歌词滚动另按需请求动画帧。
static std::atomic<int> g_fps_hint{0};
static std::atomic<unsigned long long> g_sleep_deadline{0};
// 与队列共用 g_mu；显式指定的下一首优先于随机和单曲循环。
static std::deque<std::string> g_play_next;
static std::vector<std::string> g_shuffle_remaining;
static std::vector<std::string> g_shuffle_history;
static int g_shuffle_cursor = -1;
static int g_shuffle_version = -1;
static std::mt19937 g_shuffle_random{std::random_device{}()};

static std::string g_temp_dir;
static std::shared_mutex g_play_cache_mutex;
static HostCallbacks g_host;
static HostCallbacks* g_win = nullptr;

// UI 自己的状态：只有主线程碰，不需要锁

static UiState g_ui;
static Snapshot g_snapshot;
enum class PlaybackTrigger { User, Resume, NaturalEnd, FailureSkip, Gapless, DeviceRestore, LocalFiles, QueueReplace, SystemPlay, PriorityNext };
static const char* playback_trigger_name(PlaybackTrigger trigger) {
    switch (trigger) {
        case PlaybackTrigger::Resume: return "恢复播放";
        case PlaybackTrigger::NaturalEnd: return "自然结束";
        case PlaybackTrigger::FailureSkip: return "失败跳过";
        case PlaybackTrigger::Gapless: return "无缝衔接";
        case PlaybackTrigger::DeviceRestore: return "输出设备恢复";
        case PlaybackTrigger::LocalFiles: return "打开本地文件";
        case PlaybackTrigger::QueueReplace: return "替换播放队列";
        case PlaybackTrigger::SystemPlay: return "系统播放命令";
        case PlaybackTrigger::PriorityNext: return "下一首优先项";
        default: return "界面点播或切歌";
    }
}
struct QueueTransition {
    unsigned long long at;
    int generation, from, to, count, revision;
    PlayMode mode;
    PlaybackTrigger trigger;
};
static std::deque<QueueTransition> g_queue_transitions; // g_mu；最多 64 次切歌，不保存曲名、路径或链接。
// 仅 UI 线程的播放入口调用，调用方须持有 g_mu；后台解析不会改写切歌原因。
static void record_queue_transition_locked(int from, int to, PlaybackTrigger trigger) {
    if (g_queue_transitions.size() >= 64) g_queue_transitions.pop_front();
    g_queue_transitions.push_back({platform::ticks(), g_as.gen, from, to, int(g_as.tracks.size()),
        g_as.tracks_version, g_ui.play_mode, trigger});
}
// 只支持网易云(0) / QQ(1)
static login::Site login_site(int site) { return site == 1 ? login::Site::QQ : login::Site::NetEase; }
struct UpdateState { UpdateView view; std::atomic<bool> cancel{false}; };
static UpdateState g_update; // view 仅 UI 线程写，后台结果经 post_ui 发布。
static PlaylistView g_playlist_view;
static std::atomic<unsigned> g_playlist_generation{0};
static unsigned g_library_revision = 0;
struct DetailHistory {
    PlaylistView view;
    std::string filter, rename;
    int sort = 0, section = 0;
    bool manage = false;
    float scroll_offset = 0;
};
static std::vector<DetailHistory> g_detail_history;
static std::atomic<bool> g_folder_cancel{false};
static bool g_folder_selecting = false, g_lyric_selecting = false;
static std::atomic<bool> g_lyric_cancel{false};
static std::atomic<unsigned> g_lyric_match_generation{0};
static std::mutex g_ui_mail_mutex;
static std::deque<std::function<void()>> g_ui_mail;
static void post_ui(std::function<void()> action) {
    if (g_shutdown.load()) return;
    { std::lock_guard<std::mutex> lk(g_ui_mail_mutex); g_ui_mail.push_back(std::move(action)); }
    if (g_win) g_win->wake();
}
static void drain_ui_mail() {
    std::deque<std::function<void()>> actions;
    { std::lock_guard<std::mutex> lk(g_ui_mail_mutex); actions.swap(g_ui_mail); }
    for (auto& action : actions) action();
}
static std::deque<Notification> g_notifications, g_notification_pending;
// 刷新泵跨线程读取提示到期时间。
static std::atomic<unsigned long long> g_toast_until{0};
const std::deque<Notification>& notifications() { return g_notifications; }
void clear_notifications() {
    g_notifications.clear();
    g_notification_pending.clear();
    g_ui.toast.clear();
    g_toast_until.store(0);
}
template<class F> static void run_task(F action, std::function<void()> recover = {}, bool urgent = false) {
    background::guarded(std::move(action), [recover](const char* detail) {
        const std::string error(detail);
        post_ui([recover, error] {
            if (recover) recover();
            toast("操作失败，可重试：" + error, 7000);
        });
    }, urgent);
}
static std::shared_ptr<library::Library> g_library = std::make_shared<library::Library>();
struct LibraryEdit { std::function<void(library::Library&)> apply; std::function<void()> saved; std::string undo_label; unsigned epoch = 0; std::function<void()> failed; };
struct UndoEntry { std::string label; std::function<void()> apply; size_t bytes = 0; unsigned long long expires = 0, id = 0; };
static std::deque<UndoEntry> g_undo;
static unsigned long long g_undo_serial = 0, g_undo_busy = 0;
static thread_local unsigned long long g_toast_undo_context = 0;
static void finish_undo(bool saved) {
    if (saved) g_undo.erase(std::remove_if(g_undo.begin(), g_undo.end(), [](const auto& e) { return e.id == g_undo_busy; }), g_undo.end());
    g_undo_busy = 0;
}
static void undo_toast(const std::string& text, int ms = 10000) {
    toast(text, ms, g_undo.empty() ? 0 : g_undo.back().id);
}
static size_t track_storage_cost(const library::SharedTracks& tracks) {
    size_t bytes = tracks.capacity() * sizeof(music::Track);
    for (const auto& track : tracks) {
        if (bytes > 8 * 1024 * 1024) return bytes;
        bytes += track.title.capacity() + track.artist.capacity() + track.album.capacity() + track.cover_url.capacity();
        bytes += track.variants.capacity() * sizeof(music::Variant);
        for (const auto& v : track.variants) {
            bytes += v.id.capacity() + v.native_id.capacity() + v.title.capacity() + v.artist.capacity() + v.album.capacity() + v.cover_url.capacity() + v.album_id.capacity() + v.album_audio_id.capacity();
            bytes += v.artists.capacity() * sizeof(music::ArtistRef);
            for (const auto& a : v.artists) bytes += a.id.capacity() + a.name.capacity();
            for (const auto& hash : v.quality_hashes) bytes += sizeof(hash) + 4 * sizeof(void*) + hash.first.capacity() + hash.second.capacity();
        }
    }
    return bytes;
}
static void remember_undo(std::string label, std::function<void()> apply, size_t bytes) {
    constexpr size_t budget = 8 * 1024 * 1024;
    bytes += sizeof(UndoEntry) + label.capacity();
    if (bytes > budget) { g_undo.clear(); return; }
    g_undo.push_back({std::move(label), std::move(apply), bytes, platform::ticks() + 600000, ++g_undo_serial});
    size_t total = 0; for (const auto& entry : g_undo) total += entry.bytes;
    while (!g_undo.empty() && (g_undo.size() > 8 || total > budget)) { total -= g_undo.front().bytes; g_undo.pop_front(); }
}
std::string undo_action_label(unsigned long long id) {
    if (g_undo_busy) return {};
    while (!g_undo.empty() && platform::ticks() >= g_undo.front().expires) g_undo.pop_front();
    return g_undo.empty() || (id && id != g_undo.back().id) ? std::string() : g_undo.back().label;
}
void undo_last_action() {
    if (undo_action_label().empty()) { toast("没有可撤销的操作"); return; }
    g_undo_busy = g_undo.back().id;
    auto apply = g_undo.back().apply;
    try { apply(); } catch (...) { finish_undo(false); toast("撤销未完成，记录已保留，可重试"); }
}
static std::mutex g_library_write_mutex;
static std::deque<LibraryEdit> g_library_edits;
static std::shared_ptr<library::Library> g_library_durable;
static bool g_library_writer = false;
static bool g_library_writable = true;
static unsigned g_library_epoch = 0;
static std::string g_backup_preferences;
static std::atomic<bool> g_auto_backup{true};
static std::string library_path() { return platform::join(platform::config_dir(), "library.json"); }
static std::string portable_preferences(bool include_cookies = false) {
    std::string json = "{\"volume\":" + std::to_string(int(g_ui.volume)) + ",\"quality\":" + std::to_string(g_ui.settings.quality) +
        ",\"mode\":" + std::to_string(int(g_ui.play_mode)) + ",\"dark\":" + (g_ui.dark ? "true" : "false");
    for (const auto& flag : {std::make_pair("gapless", g_ui.gapless), {"normalize", g_ui.normalize_volume},
        {"prefer_downloaded", g_ui.prefer_downloaded}, {"smooth_playback", g_ui.smooth_playback},
        {"sleep_fade", g_ui.sleep_fade}, {"pause_on_disconnect", g_ui.pause_on_disconnect},
        {"pause_on_suspend", g_ui.pause_on_suspend}, {"resume_after_suspend", g_ui.resume_after_suspend},
        {"source_smart_switch", g_ui.settings.source_smart_switch},
        {"watch_folders", g_ui.watch_folders},
        {"embed_cover", g_ui.settings.embed_cover}, {"embed_lyrics", g_ui.settings.embed_lyrics},
        {"lane_enable_0", g_ui.settings.lane_enable[0]}, {"lane_enable_1", g_ui.settings.lane_enable[1]},
        {"shortcuts_enabled", g_ui.shortcuts.enabled}, {"fg_shortcuts_enabled", g_ui.fg_shortcuts.enabled}})
        json += "," + library::quote(flag.first) + ":" + (flag.second ? "true" : "false");
    for (const auto& flag : {std::make_pair("tray_enabled", g_ui.tray_enabled), {"auto_backup", g_ui.auto_backup},
        {"overlay_enabled", g_ui.lyric_overlay.enabled}, {"overlay_double", g_ui.lyric_overlay.double_line},
        {"overlay_translation", g_ui.lyric_overlay.translation}, {"overlay_topmost", g_ui.lyric_overlay.topmost},
        {"overlay_karaoke", g_ui.lyric_overlay.karaoke}, {"overlay_locked", g_ui.lyric_overlay.locked}})
        json += "," + library::quote(flag.first) + ":" + (flag.second ? "true" : "false");
    const auto& overlay = g_ui.lyric_overlay;
    for (const auto& number : {std::make_pair("close_behavior", g_ui.close_behavior), {"ui_font_percent", g_ui.ui_font_percent},
        {"src_mask", int(g_ui.src_mask)}, {"lane_pref", g_ui.settings.lane_pref},
        {"discovery_source", int(music::discovery_source(g_ui.disc_site))},
        {"overlay_font", overlay.font_size}, {"overlay_width", overlay.width},
        {"overlay_opacity", overlay.opacity}, {"overlay_background", overlay.background},
        {"overlay_placement", overlay.placement}, {"overlay_offset", overlay.panel_offset},
        {"overlay_x", overlay.x}, {"overlay_y", overlay.y}})
        json += "," + library::quote(number.first) + ":" + std::to_string(number.second);
    json += ",\"overlay_sung\":" + std::to_string(overlay.sung_color) + ",\"overlay_unsung\":" + std::to_string(overlay.unsung_color) + ",\"overlay_bg_color\":" + std::to_string(overlay.background_color);
    json += ",\"shortcuts_keys\":[";
    for (size_t i = 0; i < g_ui.shortcuts.keys.size(); ++i) { if (i) json += ','; json += std::to_string(g_ui.shortcuts.keys[i]); }
    json += "],\"shortcuts_modifiers\":[";
    for (size_t i = 0; i < g_ui.shortcuts.modifiers.size(); ++i) { if (i) json += ','; json += std::to_string(g_ui.shortcuts.modifiers[i]); }
    json += "],\"fg_shortcuts_keys\":[";
    for (size_t i = 0; i < g_ui.fg_shortcuts.keys.size(); ++i) { if (i) json += ','; json += std::to_string(g_ui.fg_shortcuts.keys[i]); }
    json += "],\"fg_shortcuts_modifiers\":[";
    for (size_t i = 0; i < g_ui.fg_shortcuts.modifiers.size(); ++i) { if (i) json += ','; json += std::to_string(g_ui.fg_shortcuts.modifiers[i]); }
    json += "],\"eq_enabled\":" + std::string(g_ui.equalizer.enabled ? "true" : "false") + ",\"eq_preamp\":" + std::to_string(g_ui.equalizer.preamp_db) + ",\"eq\":[";
    for (size_t i = 0; i < g_ui.equalizer.gains_db.size(); ++i) { if (i) json += ','; json += std::to_string(g_ui.equalizer.gains_db[i]); }
    json += "],\"sources\":["; bool first = true;
    for (const auto& file : lx::Engine::instance().manual_order()) { if (!first) json += ','; first = false; json += library::quote(file); }
    json += "]";
    if (include_cookies) {
        json += ",\"netease_cookie\":" + library::quote(g_ui.settings.netease_cookie) +
                ",\"qq_cookie\":" + library::quote(g_ui.settings.qq_cookie) +
                ",\"netease_uid\":" + library::quote(g_ui.ne_uid) +
                ",\"qq_uin\":" + library::quote(g_ui.qq_uin);
    }
    return json + "}";
}
static void backup_library(const library::Library& data, const std::string& preferences, bool force = false) {
    static unsigned long long saved_at = 0;
    if (!g_auto_backup.load() || (!force && platform::ticks() < saved_at + 60000)) return;
    const auto dir = platform::join(platform::config_dir(), "backups");
    if (!platform::make_dirs(dir)) { toast("无法创建自动备份目录", 7000); return; }
    const auto stamp = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const auto path = platform::join(dir, "library-" + std::to_string(stamp) + ".json");
    std::string error;
    if (!data.save(path, error, preferences)) { toast("自动备份失败：" + error, 7000); return; }
    saved_at = platform::ticks();
    std::vector<platform::fs::path> files; std::error_code ec;
    for (platform::fs::directory_iterator it(platform::fs::u8path(dir), ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().u8string();
        if (name.rfind("library-", 0) == 0 && name.size() > 13 && name.substr(name.size() - 5) == ".json" &&
            name.substr(8, name.size() - 13).find_first_not_of("0123456789") == std::string::npos && !it->is_symlink(ec) && it->is_regular_file(ec)) files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());
    for (size_t i = 0; i + 8 < files.size(); ++i) platform::fs::remove(files[i], ec);
}
void show_backup_directory() {
    const auto path = platform::join(platform::config_dir(), "backups");
    run_task([path] { platform::make_dirs(path); platform::open_folder(path); });
}

static audio::Player g_player;
static cover::Store g_covers;

// 歌词：后台线程取，主线程只拿 shared_ptr 读，不加锁看内容
struct LyricState {
    unsigned long long generation = 0;
    std::mutex m;
    std::string for_uid;
    std::shared_ptr<const lyr::Doc> doc;
    bool loading = false;
    unsigned attempts = 0;
    unsigned long long retry_at = 0;
};
static LyricState g_lyr;

// 下载表：uid → 状态。仅修订号变化时发布 UI 快照。

static std::mutex g_dlm;
static std::map<std::string, DlItem> g_dls;
static std::map<std::string, std::shared_ptr<std::atomic<bool>>> g_download_cancel;
static std::deque<std::function<void()>> g_download_pending;
static int g_download_workers = 0;
static unsigned long long g_download_revision = 0, g_download_snapshot_revision = ~0ULL;
static std::map<std::string, DlItem> g_dls_snap;   // 主线程快照
struct DownloadedFile { std::string path; long long bytes = 0; bool exact = false; };
static std::map<std::string, DownloadedFile> g_downloaded_files; // 精确平台 ID；不以文件名猜测歌曲身份。
static unsigned long long g_download_saved_revision = 0, g_download_persist_revision = 0;
static void download_changed() { ++g_download_revision; ++g_download_persist_revision; }
static bool g_download_writable = true;
static std::atomic<bool> g_download_save_running{false};
static std::atomic<unsigned long long> g_download_save_after{0};
static std::atomic<bool> g_prefer_downloaded{true};
static bool atomic_json(const std::string& path, const std::string& text) {
    const auto temporary = path + ".tmp";
    auto* file = platform::fopen(temporary, "wb"); if (!file) return false;
    const bool wrote = std::fwrite(text.data(), 1, text.size(), file) == text.size() && !std::ferror(file) && platform::flush_file(file);
    const bool closed = std::fclose(file) == 0;
    const bool saved = wrote && closed && platform::replace_file(temporary, path);
    if (!saved) platform::remove(temporary);
    return saved;
}
static std::string read_json_file(const std::string& path, long long limit) {
    const auto size = platform::file_size(path);
    if (size <= 0 || size > limit) return {};
    std::ifstream input(platform::fs::u8path(path), std::ios::binary);
    std::string text(size_t(size), '\0'); input.read(text.data(), std::streamsize(size));
    return input && input.gcount() == size ? text : std::string();
}
static long long wall_millis() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }
static long long bounded_integer(const js::Value& value, long long fallback = 0) {
    return value.type == js::Type::Number && std::isfinite(value.number) && value.number >= 0 && value.number < 1e15 ? static_cast<long long>(value.number) : fallback;
}
static void downloads_load() {
    const auto path = platform::join(platform::config_dir(), "downloads.json");
    if (!platform::exists(path)) return;
    js::Value root;
    if (!js::parse(read_json_file(path, 16 * 1024 * 1024), root) || (root["version"].type != js::Type::Number || root["version"].number != 1.0) ||
        !root["tasks"].is_array() || !root["files"].is_array() || root["tasks"].size() > 200 || root["files"].size() > 10000) {
        g_download_writable = false; toast("下载记录损坏，已保护原文件 downloads.json", 8000); return;
    }
    for (const auto& row : root["tasks"].array) {
        DlItem item;
        if (!library::decode_track(row["track"], item.track) || item.track.variants.empty()) continue;
        const auto uid = track_uid(item.track); if (uid.empty()) continue;
        item.path = row["path"].str(); item.name = row["name"].str(); item.preview = row["preview"].truthy();
        if (root["provenance_version"].integer() == 2 && row["source_key"].str() == music::variant_uid(item.track.current()))
            item.source_key = row["source_key"].str();
        item.created_at = bounded_integer(row["created"]); item.finished_at = bounded_integer(row["finished"]);
        item.bytes = bounded_integer(row["bytes"]);
        const auto actual = platform::file_size(item.path);
        item.missing = row["done"].truthy() && (actual <= 0 || (item.bytes > 0 && actual != item.bytes));
        item.done = row["done"].truthy() && !item.missing; item.failed = !item.done; item.queued = false;
        item.cancelled = row["cancelled"].truthy();
        item.percent = item.done ? 100 : 0;
        if (item.done && !item.bytes) item.bytes = actual;
        item.err = item.done ? "" : item.missing ? "下载文件缺失或已改变，可重新定位" : item.cancelled ? "已取消" : row["error"].str("上次下载未完成，可点击重试");
        g_dls.emplace(uid, std::move(item));
    }
    for (const auto& row : root["files"].array) {
        const auto key = row["key"].str(), file = row["path"].str();
        const auto length = row["bytes"].num();
        const auto bytes = std::isfinite(length) && length > 0 && length < 1e15 ? static_cast<long long>(length) : 0;
        if (!key.empty() && key.size() < 8192 && !file.empty() && file.size() < 8192 && bytes > 0)
            g_downloaded_files.emplace(key, DownloadedFile{file, bytes, root["provenance_version"].integer() == 2 && row["exact"].type == js::Type::Bool && row["exact"].boolean});
    }
    if (root["provenance_version"].integer() != 2)
        toast("旧下载记录已保留，可本地播放；来源未经验证的记录不再自动匹配在线曲目", 9000);
    download_changed();
}
static void downloads_save(bool force = false) {
    if (!force && platform::ticks() < g_download_save_after.load()) return;
    std::map<std::string, DlItem> tasks; std::map<std::string, DownloadedFile> files;
    unsigned long long revision;
    { std::lock_guard<std::mutex> lock(g_dlm);
      if (!g_download_writable || g_download_persist_revision == g_download_saved_revision) return;
      tasks = g_dls; files = g_downloaded_files; revision = g_download_persist_revision; }
    std::string text = "{\"version\":1,\"provenance_version\":2,\"tasks\":["; bool first = true;
    for (const auto& row : tasks) {
        if (!first)
            text += ',';
        first = false;
        const auto& item = row.second;
        text += "{\"track\":" + library::encode_track(item.track) + ",\"source_key\":" + library::quote(item.source_key) + ",\"path\":" + library::quote(item.path) +
            ",\"name\":" + library::quote(item.name) + ",\"done\":" + ((item.done || item.missing) ? "true" : "false") +
            ",\"preview\":" + (item.preview ? "true" : "false") + ",\"created\":" + std::to_string(item.created_at) +
            ",\"finished\":" + std::to_string(item.finished_at) + ",\"bytes\":" + std::to_string(item.bytes) +
            ",\"cancelled\":" + (item.cancelled ? "true" : "false") + ",\"error\":" + library::quote(item.err.substr(0, 1024)) + "}";
    }
    text += "],\"files\":["; first = true;
    for (const auto& row : files) {
        if (!first)
            text += ',';
        first = false;
        text += "{\"key\":" + library::quote(row.first) + ",\"path\":" + library::quote(row.second.path) +
            ",\"bytes\":" + std::to_string(row.second.bytes) + ",\"exact\":" + (row.second.exact ? "true" : "false") + "}";
    }
    text += "]}";
    if (text.size() > 16 * 1024 * 1024 || !atomic_json(platform::join(platform::config_dir(), "downloads.json"), text)) {
        g_download_save_after.store(platform::ticks() + 60000);
        static unsigned long long failed_at = 0;
        const auto now = platform::ticks(); if (!failed_at || now - failed_at > 60000) { failed_at = now; toast("下载记录保存失败，原记录及音乐文件保留", 7000); } return;
    }
    g_download_save_after.store(0);
    { std::lock_guard<std::mutex> lock(g_dlm); g_download_saved_revision = revision; }
}
static std::string downloaded_path(const music::Track& track) {
    if (track.variants.empty()) return {};
    DownloadedFile saved;
    { std::lock_guard<std::mutex> lock(g_dlm);
      const auto found = g_downloaded_files.find(music::variant_uid(track.current()));
      if (found == g_downloaded_files.end() || !found->second.exact) return {};
      saved = found->second; }
    return !saved.path.empty() && platform::file_size(saved.path) == saved.bytes ? saved.path : std::string();
}
static void add_download_to_library(const music::Track& track, const std::string& path, const std::string& key);

// ---- 账号 + 歌单（QQ 音乐 / 网易云音乐 各一套）----
struct QqState {
    std::mutex m;
    bool logged = false;
    bool loading = false;
    std::string cookie, uin, nickname, err;
    std::vector<qq::Playlist> playlists;
    unsigned playlists_revision = 1;
};
static QqState g_qq;

// 主线程绘制用的不可变快照（不持锁画界面）

static QqSnap g_qq_snap;

struct NeState {
    std::mutex m;
    bool logged = false;
    bool loading = false;
    std::string cookie, uid, nickname, err;
    std::vector<ne::Playlist> playlists;
    unsigned playlists_revision = 1;
};
static NeState g_ne;

static NeSnap g_ne_snap;

// 同步进行中的目标：(站点, 下标)。站点 0=网易云 1=QQ，-1 = 空闲
static std::atomic<int> g_sync_site{-1};
static std::atomic<int> g_sync_index{-1};
static std::atomic<int> g_wait_login_site{-1};
static std::atomic<int> g_goto_tab{-1};

// 内部后台任务的前向声明；UI 只使用上方的动作接口。

void start_search();
void start_play(int index);
// 队列相关（定义在下面的"后台任务"之后，这里先声明给 do_search / 打开歌单用）
static void queue_mark_dirty();
struct QueueEditState {
    library::SharedTracks tracks;
    std::deque<std::string> priority;
    std::vector<std::string> remaining, history;
    int cursor = -1, version = -1, generation = 0;
    PlayMode mode = PlayMode::Sequential;
    int playing = -1;
    bool cursor_known = false;
};
static QueueEditState queue_edit_state_locked() {
    return {g_as.tracks, g_play_next, g_shuffle_remaining, g_shuffle_history, g_shuffle_cursor, g_shuffle_version, g_as.gen, g_ui.play_mode,
        g_as.playing, g_as.queue_cursor_known};
}
static void remember_queue_edit(QueueEditState before, const std::string& label) {
    QueueEditState after;
    { std::lock_guard<std::mutex> lock(g_mu); after = queue_edit_state_locked(); }
    if (before.tracks.shares_storage_with(after.tracks) && before.priority == after.priority) return;
    size_t cost = track_storage_cost(before.tracks) + track_storage_cost(after.tracks);
    for (const auto* state : {&before, &after}) {
        for (const auto& id : state->priority) cost += sizeof(id) + id.capacity();
        for (const auto* values : {&state->remaining, &state->history}) for (const auto& id : *values) cost += sizeof(id) + id.capacity();
    }
    remember_undo(label, [before, after] {
        {
            std::lock_guard<std::mutex> lock(g_mu);
            if (!g_as.tracks.shares_storage_with(after.tracks)) { finish_undo(true); toast("队列已有新修改，已保留当前内容"); return; }
            g_as.tracks = before.tracks; g_as.playing = -1;
            if (g_as.gen == after.generation) {
                g_as.playing = before.playing; g_as.queue_cursor_known = before.cursor_known;
            } else {
                for (size_t i = 0; i < before.tracks.size(); ++i) if (track_uid(before.tracks[i]) == g_as.now_uid) { g_as.playing = int(i); break; }
                g_as.queue_cursor_known = g_as.playing >= 0;
            }
            ++g_as.tracks_version;
            if (g_as.gen == after.generation && g_ui.play_mode == before.mode) {
                g_play_next = before.priority; g_shuffle_remaining = before.remaining;
                g_shuffle_history = before.history; g_shuffle_cursor = before.cursor;
                g_shuffle_version = int(g_as.tracks_version);
            } else { g_shuffle_remaining.clear(); g_shuffle_version = -1; }
        }
        queue_mark_dirty(); finish_undo(true); toast("已撤销队列操作");
    }, cost);
}
static bool queue_save();
static void queue_load();
void toggle_pause();
void play_step(int delta, bool automatic);
void set_volume(float v);
static bool save_config() { return config::save(g_ui); }
static void schedule_config_save() {
    g_ui.volume = config::config_volume(g_ui.volume);
    auto data = config::serialize(g_ui);
    const auto version = ++config::save_version;
    g_ui.config_dirty = false;
    const auto retry = [version] {
        if (version == config::save_version.load()) g_ui.config_dirty = true;
    };
    run_task([version, data = std::move(data), retry] {
        if (!config::write_config(data, version)) post_ui(retry);
    }, retry);
}

// 搜索结果合并：首次搜索按相关度整体排序；“加载更多”必须保留已有列表的
// 顺序，只对本页新结果排序后追加，否则旧条目会被新分数重新插到中间，
// 列表看起来不再向下增长。新页里与旧结果同曲的 variant 仍原位合并。
static std::vector<music::Track> merge_search_page(const std::vector<music::Track>& base,
                                                   const std::vector<music::Track>& page,
                                                   bool append, const std::string& keyword) {
    std::vector<music::Track> merged;
    std::map<std::string, size_t> index;
    for (const auto& track : base) for (const auto& variant : track.variants)
        music::detail::merge_into(merged, index, variant);
    if (!append) {
        for (const auto& track : page) for (const auto& variant : track.variants)
            music::detail::merge_into(merged, index, variant);
        for (auto& track : merged)
            track.score = music::detail::relevance(track, music::core_title(keyword));
        std::stable_sort(merged.begin(), merged.end(), [](const auto& a, const auto& b) {
            if (std::abs(a.score - b.score) > 0.01) return a.score > b.score;
            if (a.variants.size() != b.variants.size()) return a.variants.size() > b.variants.size();
            return a.duration_ms > b.duration_ms;
        });
        return merged;
    }

    std::vector<music::Track> batch;
    std::map<std::string, size_t> batch_index;
    for (const auto& track : page) for (const auto& variant : track.variants)
        music::detail::merge_into(batch, batch_index, variant);
    for (auto& track : batch)
        track.score = music::detail::relevance(track, music::core_title(keyword));
    std::stable_sort(batch.begin(), batch.end(), [](const auto& a, const auto& b) {
        if (std::abs(a.score - b.score) > 0.01) return a.score > b.score;
        if (a.variants.size() != b.variants.size()) return a.variants.size() > b.variants.size();
        return a.duration_ms > b.duration_ms;
    });
    for (auto& track : batch) {
        bool matched = false;
        for (const auto& variant : track.variants) {
            const auto it = index.find(music::fingerprint(variant.title, variant.artist, variant.duration_ms));
            if (it != index.end() && music::same_song(merged[it->second], variant)) {
                matched = true;
                break;
            }
        }
        if (matched) {
            for (auto& variant : track.variants) music::detail::merge_into(merged, index, std::move(variant));
        } else {
            const size_t slot = merged.size();
            for (const auto& variant : track.variants)
                index[music::fingerprint(variant.title, variant.artist, variant.duration_ms)] = slot;
            merged.push_back(std::move(track));
        }
    }
    return merged;
}

static void do_search(HostCallbacks* win, SearchRequest request) {
    auto st = request.settings;
    const int gen = request.generation;
    st.cancelled = [gen] { return g_shutdown.load() || gen != g_search.generation.load(); };
    net::CancelScope cancellation(st.cancelled);
    if (st.cancelled()) return;
    std::vector<music::Track> base;
    std::vector<music::SourceReport> old_reports;
    { std::lock_guard<std::mutex> lock(g_mu); if (request.append) base = g_as.results; old_reports = g_as.reports; }
    auto publish = [&](const music::SearchResult& result, bool done) {
        if (st.cancelled()) return;
        std::vector<music::Track> merged = merge_search_page(base, result.tracks, request.append, request.keyword);
        std::lock_guard<std::mutex> lock(g_mu);
        if (gen != g_search.generation.load()) return;
        g_as.reports = result.reports;
        if (request.append) for (auto& report : g_as.reports) if (!st.enable[int(report.source)])
            for (const auto& old : old_reports) if (old.source == report.source) { report = old; break; }
        g_as.elapsed_ms = result.elapsed_ms; g_as.searching = !done;
        // 每种变体都可找到其选择和封面，分批结果重排不会重置换源选择。
        std::map<std::string, std::string> selected, covers;
        for (const auto& track : g_as.results) for (const auto& variant : track.variants)
            selected[music::variant_uid(variant)] = music::variant_uid(track.current());
        for (const auto* batch : std::array<const std::vector<music::Track>*, 2>{&base, &result.tracks})
            for (const auto& track : *batch) for (const auto& variant : track.variants)
                if (!track.cover_url.empty()) covers[music::variant_uid(variant)] = track.cover_url;
        for (auto& track : merged) {
            track.score = music::detail::relevance(track, music::core_title(request.keyword));
            for (int i = 0; i < int(track.variants.size()); ++i) if (!track.variants[size_t(i)].needs_login) { track.chosen = i; break; }
            for (const auto& variant : track.variants) {
                const auto key = music::variant_uid(variant);
                if (track.cover_url.empty()) {
                    const auto cover = covers.find(key);
                    if (cover != covers.end()) track.cover_url = cover->second;
                    else if (!variant.cover_url.empty()) track.cover_url = variant.cover_url;
                }
                const auto old = selected.find(key);
                if (old != selected.end()) for (int i = 0; i < int(track.variants.size()); ++i)
                    if (music::variant_uid(track.variants[size_t(i)]) == old->second) { track.chosen = i; break; }
            }
        }
        if (!request.append) std::stable_sort(merged.begin(), merged.end(), [](const auto& a, const auto& b) {
            if (std::abs(a.score - b.score) > 0.01) return a.score > b.score;
            if (a.variants.size() != b.variants.size()) return a.variants.size() > b.variants.size();
            return a.duration_ms > b.duration_ms;
        });
        g_as.results = std::move(merged);
        if (done) for (int i = 0; i < music::kSourceCount; ++i) if (st.enable[i]) {
            g_search.pages[size_t(i)] = request.pages[size_t(i)];
        }
        ++g_as.results_version;
        if (win) win->wake();
    };
    auto result = music::run_search(
        request.keyword, st, 12, 9000, 0, [&](const music::SearchResult &partial) { publish(partial, false); },
        &request.pages);
    if (st.cancelled()) return;
    publish(result, true);
    music::fill_covers(result.tracks, st);
    if (!st.cancelled()) publish(result, true);
}
static void dispatch_search(SearchRequest request) {
    {
        std::lock_guard<std::mutex> lock(g_mu);
        request.generation = ++g_search.generation;
        g_as.searching = true; g_search.pending = std::move(request);
        if (g_search.worker) return;
        g_search.worker = true;
    }
    run_task([] {
        for (;;) {
            SearchRequest request;
            {
                std::lock_guard<std::mutex> lock(g_mu);
                if (g_shutdown.load() || !g_search.pending.generation) { g_search.worker = false; return; }
                request = std::move(g_search.pending); g_search.pending = {};
            }
            do_search(g_win, std::move(request));
        }
    }, [] { std::lock_guard<std::mutex> lock(g_mu); g_search.worker = false; g_as.searching = false; });
}
void start_search() {
    if (music::text::trim(g_ui.query).empty()) { toast("请输入搜索关键词"); return; }
    if (!g_ui.src_mask) { toast("请至少开启一个音源"); return; }
    g_ui.search_scroll_to_top = true;
    SearchRequest request; request.keyword = g_ui.query; request.settings = g_ui.settings;
    for (int i = 0; i < music::kSourceCount; ++i) request.settings.enable[i] = (g_ui.src_mask >> i) & 1u;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        g_search.keyword = request.keyword;
        g_search.pages = {};
    }
    dispatch_search(std::move(request));
}
void search_more() {
    SearchRequest request;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (g_as.searching || g_search.keyword.empty()) return;
        request.keyword = g_search.keyword; request.settings = g_ui.settings; request.append = true;
        bool any = false;
        for (int i = 0; i < music::kSourceCount; ++i) {
            bool more = false;
            for (const auto& report : g_as.reports) if (int(report.source) == i) more = report.has_more && report.ok;
            request.settings.enable[i] = more && ((g_ui.src_mask >> i) & 1u); any |= request.settings.enable[i];
            request.pages[size_t(i)] = g_search.pages[size_t(i)] + 1;
        }
        if (!any) { toast("已经显示全部可用结果"); return; }
    }
    dispatch_search(std::move(request));
}
void retry_search_source(int source) {
    if (source < 0 || source >= music::kSourceCount) return;
    SearchRequest request;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (g_as.searching || g_search.keyword.empty()) return;
        request.keyword = g_search.keyword; request.settings = g_ui.settings; request.append = true;
        request.pages = g_search.pages;
        for (int i = 0; i < music::kSourceCount; ++i) request.settings.enable[i] = i == source;
    }
    dispatch_search(std::move(request));
}

// 按文件头判容器：兼容 MP3、M4A 等响应，不依赖下载地址的扩展名。
// 扩展名与内容一致，供缓存、下载和 AAC 转码选择正确的容器。
static std::string sniff_ext(const std::string& path) {
    std::FILE* f = platform::fopen(path, "rb");
    if (!f) return "mp3";
    unsigned char h[12] = {0};
    const size_t n = std::fread(h, 1, sizeof h, f);
    std::fclose(f);
    if (n >= 8 && std::memcmp(h + 4, "ftyp", 4) == 0) return "m4a";
    if (n >= 4 && std::memcmp(h, "fLaC", 4) == 0) return "flac";
    if (n >= 4 && std::memcmp(h, "RIFF", 4) == 0) return "wav";
    if (n >= 4 && std::memcmp(h, "OggS", 4) == 0) return "ogg";
    if (n >= 4 && h[0] == 0x1a && h[1] == 0x45 && h[2] == 0xdf && h[3] == 0xa3) return "webm";
    if (n >= 3 && std::memcmp(h, "ID3", 3) == 0) return "mp3";
    if (n >= 2 && h[0] == 0xFF && (h[1] & 0xF6) == 0xF0) return "aac";
    if (n >= 2 && h[0] == 0xFF && (h[1] & 0xE0) == 0xE0) return "mp3";
    return "mp3";
}

// 预加载持有本地文件或下一首的有界 PCM 首段，不打开设备、不发布播放状态。
struct PreparedMedia {
    music::Variant variant;
    music::ResolveResult resolved;
    std::string original, playable, converted;
    std::shared_ptr<audio::Stream> stream;
    audio::StreamSpec stream_spec;
    bool owns_original = false;
    ~PreparedMedia() {
        if (owns_original && !original.empty()) platform::remove(original);
        if (!converted.empty()) platform::remove(converted);
    }
};
struct PreloadRequest {
    music::Track track;
    music::Settings settings;
    std::string key;
    std::atomic<bool> cancelled{false};
    unsigned serial = 0;
};
static std::mutex g_preload_mutex;
static std::shared_ptr<PreloadRequest> g_preload_request, g_preload_pending;
static std::shared_ptr<PreparedMedia> g_preload_ready, g_current_media;
struct GaplessState {
    std::shared_ptr<PreparedMedia> media;
    music::Track track;
    std::string key;
    uint64_t token = 0;
    int index = -1, revision = -1;
};
static GaplessState g_gapless; // UI 线程；媒体生命周期至少覆盖音频回调的换段。
static uint64_t g_gapless_serial = 0;
static unsigned long long g_preload_yield_until = 0;
static bool g_preload_worker = false;
static unsigned g_preload_serial = 0;

static std::string preload_key(const music::Track& track, const music::Settings& st) {
    std::string key = library::encode_track(track) + ":" + std::to_string(st.quality);
    key += ":" + std::to_string(st.lane_pref) + ":" + std::to_string(lx::Engine::instance().routing_revision());
    key += st.source_smart_switch ? ":smart" : ":fixed";
    for (bool enabled : st.lane_enable) key += enabled ? '1' : '0';
    for (bool enabled : st.enable) key += enabled ? '1' : '0';
    for (const auto* value : {&st.netease_cookie, &st.qq_cookie}) key += library::quote(*value);
    return key;
}
static void cancel_preload() {
    g_player.cancel_next();
    g_gapless.key.clear();
    std::lock_guard<std::mutex> lock(g_preload_mutex);
    if (g_preload_request) g_preload_request->cancelled.store(true);
    g_preload_request.reset(); g_preload_pending.reset(); g_preload_ready.reset();
}
static std::shared_ptr<PreparedMedia> prepare_next(const std::shared_ptr<PreloadRequest>& request) {
    auto st = request->settings;
    st.cancelled = [request] { return g_shutdown.load() || request->cancelled.load(); };
    net::CancelScope network(st.cancelled);
    std::shared_lock<std::shared_mutex> cache_lock(g_play_cache_mutex);
    const auto& track = request->track;
    if (track.variants.empty() || st.cancelled()) return {};
    auto media = std::make_shared<PreparedMedia>(); media->variant = track.current();
    const auto& variant = media->variant;
    const auto base = g_temp_dir + "preload-" + std::to_string(request->serial);
    std::string error;
    media->original = variant.source == music::Source::Local ? variant.id : g_prefer_downloaded.load() ? downloaded_path(track) : std::string();
    if (!media->original.empty()) {
        media->converted = base + ".pcm.wav";
        if (audio::prepare_file(media->original, media->playable, error, media->converted, st.cancelled) && !st.cancelled()) return media;
        if (variant.source == music::Source::Local || st.cancelled()) return {};
        media->original.clear();
    }
    // 预读是可丢弃的优化：容器暂不支持流式读取不能污染音源的可用性和测速记录。
    const auto result = music::resolve(variant, st);
    if (!result.ok || st.cancelled()) return {};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    net::CancelScope candidate([parent = net::cancel_current, deadline] { return (parent && parent()) || std::chrono::steady_clock::now() >= deadline; });
    const auto probe = net::probe_audio(result.url, result.headers, 5000);
    if (!probe.playable || net::cancelled()) return {};
    if ((variant.source == music::Source::Netease || variant.source == music::Source::QQ) &&
        probe.total_bytes > 0 && variant.duration_ms > 0 && probe.total_bytes * 5 < variant.duration_ms * 16LL * 3) return {};
    audio::StreamSpec spec; spec.url = result.url; spec.headers = result.headers; spec.duration_ms = variant.duration_ms;
    spec.probe = audio::StreamSpec::Probe{probe.status == 206, probe.total_bytes};
    // 最后一个 Stream 引用释放时取消；不能把预加载请求或旧播放代次绑入流的生命周期。
    auto stream = audio::Stream::open(spec, [] { return g_shutdown.load(); }, error, [] { return net::cancelled(); });
    if (!stream || net::cancelled()) return {};
    media->stream = std::move(stream); media->stream_spec = std::move(spec); media->resolved = result;
    return media;
}
static void request_preload(const music::Track& track, const music::Settings& settings) {
    const auto key = preload_key(track, settings);
    {
        std::lock_guard<std::mutex> lock(g_preload_mutex);
        if (g_preload_request && g_preload_request->key == key &&
            (!g_preload_ready || !g_preload_ready->stream || !g_preload_ready->stream->cancelled())) return;
        g_player.cancel_next(); g_gapless.key.clear();
        if (g_preload_request) g_preload_request->cancelled.store(true);
        auto request = std::make_shared<PreloadRequest>();
        request->track = track; request->settings = settings; request->key = key; request->serial = ++g_preload_serial;
        g_preload_request = request; g_preload_pending = request; g_preload_ready.reset();
        if (g_preload_worker) return;
        g_preload_worker = true;
    }
    run_task([] {
        for (;;) {
            std::shared_ptr<PreloadRequest> request;
            {
                std::lock_guard<std::mutex> lock(g_preload_mutex);
                if (!g_preload_pending || g_shutdown.load()) { g_preload_worker = false; return; }
                request = std::move(g_preload_pending);
            }
            auto ready = prepare_next(request);
            {
                std::lock_guard<std::mutex> lock(g_preload_mutex);
                if (g_preload_request == request && !request->cancelled.load()) g_preload_ready = std::move(ready);
            }
        }
    }, [] { std::lock_guard<std::mutex> lock(g_preload_mutex); g_preload_worker = false; g_preload_pending.reset(); });
}
static std::shared_ptr<PreparedMedia> take_preloaded(const music::Track& track, const music::Settings& settings) {
    const auto key = preload_key(track, settings);
    std::lock_guard<std::mutex> lock(g_preload_mutex);
    std::shared_ptr<PreparedMedia> result;
    if (g_preload_request && g_preload_request->key == key && g_preload_ready &&
        (!g_preload_ready->stream || (!g_preload_ready->stream->failed() && !g_preload_ready->stream->cancelled()))) result = std::move(g_preload_ready);
    if (g_preload_request) g_preload_request->cancelled.store(true);
    g_preload_request.reset(); g_preload_pending.reset(); g_preload_ready.reset();
    return result;
}

// 下载完成 → 交给主线程开 miniaudio
static void finish_play(HostCallbacks* win, const music::Variant& v, const std::string& path, int gen,
                        bool is_preview, const std::string& playable = {}) {
    const audio::MediaInfo mi = audio::inspect_mp3(path);
    int kbps = mi.bitrate_kbps;
    if (!mi.valid && v.duration_ms > 0) {
        // m4a 没帧头可读，用 文件大小 / 时长 估平均码率（比"码率未解析"有用）
        const auto sz = platform::file_size(path);
        if (sz > 0) kbps = int(double(sz) * 8.0 / double(v.duration_ms));
    }
    char qbuf[160];
    if (mi.valid)
        std::snprintf(qbuf, sizeof qbuf, "%s · %d kbps · %d Hz · %s", music::source_name(v.source),
                      mi.bitrate_kbps, mi.sample_rate, mi.channels == 1 ? "单声道" : "立体声");
    else if (kbps > 0)
        std::snprintf(qbuf, sizeof qbuf, "%s · %d kbps · %s", music::source_name(v.source), kbps,
                      sniff_ext(path) == "m4a" ? "AAC/m4a" : "未知容器");
    else
        std::snprintf(qbuf, sizeof qbuf, "%s · 码率未能解析", music::source_name(v.source));
    std::string quality = qbuf;
    if (is_preview) quality += " · 试听片段";
    char sbuf[64];
    if (kbps > 0) std::snprintf(sbuf, sizeof sbuf, "%d kbps%s", kbps, is_preview ? " 试听" : "");
    else std::snprintf(sbuf, sizeof sbuf, "%s", music::source_name(v.source));

    std::lock_guard<std::mutex> lk(g_mu);
    if (gen != g_as.gen) return;
    g_as.pending_path = playable.empty() ? path : playable;
    g_as.now_source = int(v.source);
    // 补上"这条流是谁给的"：渠道 · 实现（音源脚本名 / providers 文件名 / 内置）
    std::string via;
    if (g_as.now_lane >= 0) {
        via = std::string(" · ") + music::lane_name(music::Lane(g_as.now_lane));
        if (!g_as.now_engine.empty()) via += " · " + g_as.now_engine;
    }
    g_as.now_quality = quality + via;
    g_as.now_short = sbuf;
    g_as.pending_duration_ms = v.duration_ms;
    g_as.buffer = 1.0f;
    g_as.ps = PlayState::Ready;
    g_as.error = is_preview ? "该曲目可用音源只给试听片段，放的是最长的一段" : std::string();
    win->wake();
}

static void finish_stream(HostCallbacks* win, const music::Variant& variant, const audio::StreamSpec& spec,
                          std::shared_ptr<audio::Stream> stream, int gen, const std::string& detail = {}) {
    std::lock_guard<std::mutex> lock(g_mu);
    if (g_shutdown.load() || gen != g_as.gen) return;
    g_pending_stream = std::move(stream); g_active_stream_spec = spec;
    g_as.pending_path = "stream:"; g_as.pending_duration_ms = spec.duration_ms;
    g_as.now_source = int(variant.source);
    // detail 为空 = 拖动进度条后重开流，此时沿用上一次的音质说明，别把它抹成只剩平台名
    if (!detail.empty()) g_as.now_quality = std::string(music::source_name(variant.source)) + " · " + detail;
    else if (g_as.now_quality.empty()) g_as.now_quality = music::source_name(variant.source);
    g_as.now_short = "边下边播"; g_as.buffer = 1; g_as.ps = PlayState::Ready; g_as.error.clear();
    if (win) win->wake();
}

// 取流和下载只使用用户所选平台；脚本候选由音源引擎在该平台内切换。
//
static void do_play(HostCallbacks* win, music::Track track, music::Settings st, int gen, bool stream_allowed = true) {
    playback_stage(gen, PlaybackStage::Resolving);
    st.cancelled = [gen] { return g_shutdown.load() || gen != g_play_generation.load(); };
    const auto playback_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    net::CancelScope network([cancel = st.cancelled, playback_deadline] {
        return (cancel && cancel()) || std::chrono::steady_clock::now() >= playback_deadline;
    });
    std::shared_lock<std::shared_mutex> cache_write(g_play_cache_mutex);
    if (st.forced_lane < 0 && !track.variants.empty() && track.current().source != music::Source::Local && g_prefer_downloaded.load()) {
        const auto path = downloaded_path(track);
        if (!path.empty()) {
            std::string playable, error;
            if (audio::prepare_file(path, playable, error, g_temp_dir + "track-" + std::to_string(gen) + ".pcm.wav", st.cancelled)) {
                finish_play(win, track.current(), path, gen, false, playable);
                std::lock_guard<std::mutex> lock(g_mu);
                if (gen == g_as.gen) { g_as.now_short = "本地"; g_as.now_quality += " · 已下载，本地播放"; g_as.now_lane = -1; g_as.now_engine.clear(); g_as.route = "已下载完整音频：直接本地播放，未请求在线音源"; }
                return;
            }
            if (st.cancelled()) return;
        }
    }
    if (!track.variants.empty() && track.current().source == music::Source::Local) {
        const auto& v = track.current();
        std::string playable, error;
        const auto cache = g_temp_dir + "track-" + std::to_string(gen) + ".pcm.wav";
        if (stream_allowed && platform::exists(v.id) && !audio::inspect_mp3(v.id).valid) {
            audio::StreamSpec spec; spec.local_path = v.id; spec.duration_ms = v.duration_ms > 0 ? v.duration_ms : track.duration_ms;
            { std::lock_guard<std::mutex> lock(g_mu); spec.start_ms = g_as.position_ms; }
            auto stream = audio::Stream::open(spec, st.cancelled, error, [] { return net::cancelled(); });
            if (stream) { finish_stream(win, v, spec, std::move(stream), gen); return; }
            if (st.cancelled()) return;
        }
        if (platform::exists(v.id) && audio::prepare_file(v.id, playable, error, cache, st.cancelled)) {
            finish_play(win, v, v.id, gen, false, playable); return;
        }
        std::lock_guard<std::mutex> lock(g_mu);
        if (gen != g_as.gen) return;
        g_as.ps = PlayState::Failed; g_track_failure_gen = gen; g_as.now_quality = "本地文件不可用";
        g_as.error = error.empty() ? "本地文件已移动或删除：" + v.id : error;
        win->wake(); return;
    }
    std::vector<int> order;
    if (!track.variants.empty()) {
        const int first = std::clamp(track.chosen, 0, int(track.variants.size()) - 1);
        order.push_back(first);
    }

    std::string reasons;
    auto add_reason = [&](const std::string& s) {
        if (s.empty()) return;
        if (!reasons.empty()) reasons += "；";
        reasons += s;
    };

    // 试听片段兜底：所有源都只有片段时，至少放最长的那一段，并如实标注
    bool have_preview = false;
    music::Variant preview_variant;
    music::ResolveResult preview_rr;
    long long preview_bytes = 0;

    // 一个候选的完整尝试：取流 → 探测完整性 → 缓冲或下载 → 交给播放器。
    // 返回 true = 不必再试别的候选（成功了，或者用户已经切歌）。
    auto attempt = [&](const music::Variant& v) -> bool {
        if (g_shutdown.load()) return true;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (gen != g_as.gen) return true;  // 用户点了别的歌，别抢
            g_as.ps = PlayState::Buffering;
            g_as.buffer = 0.0f;
            g_as.error.clear();
        }
        win->wake();

        const auto result = music::resolve(v, st, [&](const music::ResolveResult& rr, std::string& candidate_error) {
            const auto loading_begin = std::chrono::steady_clock::now();
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
            net::CancelScope candidate([parent = net::cancel_current, deadline] {
                return (parent && parent()) || std::chrono::steady_clock::now() >= deadline;
            });
            {
                std::lock_guard<std::mutex> lk(g_mu);
                if (gen != g_as.gen) return true;
                g_as.now_source = int(v.source);
                g_as.now_lane = int(rr.lane);
                g_as.now_engine = rr.engine;
                // 原曲在哪个平台 vs 这条流实际从哪来：跨源补位时两者不同，界面要如实分开写
                g_as.now_origin = int(track.current().source);
                g_as.now_swapped = v.source != track.current().source;
                g_as.now_quality = rr.detail.empty() ? std::string("取流中") : rr.detail;
            }

            // 探体积：只取 2 字节，代价极小
            playback_stage(gen, PlaybackStage::Probing);
            const net::AudioProbe probe = net::probe_audio(rr.url, rr.headers, 6000);
            if (!probe.playable) {
                candidate_error = probe.reason.empty() ? "音频地址不可用" : probe.reason;
                return false;
            }
            const long long expected = v.duration_ms > 0 ? v.duration_ms * 16LL : 0;  // ms × 128kbps/8/1000
            const bool preview =
                (v.source == music::Source::Netease || v.source == music::Source::QQ) && probe.total_bytes > 0 && expected > 0 && probe.total_bytes * 5 < expected * 3;  // < 60%
            if (preview) {
                if (probe.total_bytes > preview_bytes) {
                    preview_bytes = probe.total_bytes;
                    preview_variant = v;
                    preview_rr = rr;
                    have_preview = true;
                }
                add_reason(std::string(music::source_name(v.source)) + " 仅试听片段");
                return false;
            }

            if (stream_allowed) {
                playback_stage(gen, PlaybackStage::Buffering);
                audio::StreamSpec spec; spec.url = rr.url; spec.headers = rr.headers; spec.duration_ms = v.duration_ms > 0 ? v.duration_ms : track.duration_ms;
                spec.probe = audio::StreamSpec::Probe{probe.status == 206, probe.total_bytes};
                { std::lock_guard<std::mutex> lock(g_mu); spec.start_ms = g_as.position_ms; }
                std::string error;
                auto stream = audio::Stream::open(spec, st.cancelled, error, [] { return net::cancelled(); });
                if (stream && !net::cancelled()) {
                    if (rr.load_timing) rr.load_timing->ready_ms = int(std::clamp<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - loading_begin).count(), 1, 300000));
                    finish_stream(win, v, spec, std::move(stream), gen, rr.detail); return true;
                }
                if (st.cancelled()) return true;
                if (net::cancelled()) { candidate_error = "音源已移除或缓冲超时"; return false; }
                // 尾部 moov 等需要随机访问的容器，退回原有完整下载与文件解码。
            }

            const std::string path = g_temp_dir + "track-" + std::to_string(gen) + ".mp3";
            playback_stage(gen, PlaybackStage::Downloading);
            std::atomic<bool> cancel{false};
            auto last_wake = std::chrono::steady_clock::now();
            std::string err;
            const bool ok = net::download(
                rr.url, path, rr.headers,
                [&](long long got, long long total) {
                    std::lock_guard<std::mutex> lk(g_mu);
                    if (g_shutdown.load() || gen != g_as.gen) { cancel.store(true); return; }
                    g_as.cached_bytes = got;
                    g_as.buffer = total > 0 ? float(double(got) / double(total)) : 0.0f;
                    const auto now = std::chrono::steady_clock::now();
                    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_wake).count() > 80) {
                        last_wake = now;
                        win->wake();
                    }
                },
                cancel, err);

            if (g_shutdown.load()) return true;
            if (!ok) {
                candidate_error = err.empty() ? "下载超时或失败" : err;
                add_reason(std::string(music::source_name(v.source)) + " 下载失败（" + err + "）");
                return false;
            }
            // 缓存保留真实扩展名，AAC 转码和下载共用同一份格式识别结果。
            std::string final_path = path;
            if (const std::string ext = sniff_ext(path); ext != "mp3") {
                final_path = g_temp_dir + "track-" + std::to_string(gen) + "." + ext;
                platform::replace_file(path, final_path);
            }
            std::string playable;
            playback_stage(gen, PlaybackStage::Decoding);
            if (!audio::prepare_file(final_path, playable, err, {}, [] { return net::cancelled(); }) || net::cancelled()) {
                candidate_error = err;
                add_reason(err);
                return false;
            }
            finish_play(win, v, final_path, gen, /*is_preview=*/false, playable);
            return true;
        });
        { std::lock_guard<std::mutex> lock(g_mu); if (gen == g_as.gen) {
            g_as.route = std::string(music::source_name(v.source)) + " · 不跨平台换歌\n";
            if (result.load_timing) for (const auto& line : result.load_timing->route) g_as.route += line + "\n";
        } }
        if (!result.ok && !st.cancelled())
            add_reason(std::string(music::source_name(v.source)) + " " + result.reason);
        return result.ok || st.cancelled();
    };

    // 不把其它平台变体当兜底，保留用户选择的歌曲和平台身份。
    for (int idx : order) {
        if (attempt(track.variants[size_t(idx)])) return;
    }

    // 仅原平台可用的试听片段，仍按既有行为明确标注。
    if (have_preview) {
        const std::string path = g_temp_dir + "track-" + std::to_string(gen) + ".mp3";
        std::atomic<bool> cancel{false};
        std::string err;
        if (net::download(
                preview_rr.url, path, preview_rr.headers,
                [&](long long got, long long total) {
                    std::lock_guard<std::mutex> lk(g_mu);
                    if (g_shutdown.load() || gen != g_as.gen) { cancel.store(true); return; }
                    g_as.cached_bytes = got;
                    g_as.buffer = total > 0 ? float(double(got) / double(total)) : 0.0f;
                },
                cancel, err)) {
            std::string playable;
            if (audio::prepare_file(path, playable, err, {}, st.cancelled)) {
                finish_play(win, preview_variant, path, gen, /*is_preview=*/true, playable);
                return;
            }
        }
        add_reason(err.empty() ? "片段下载失败" : err);
    }

    if (g_shutdown.load()) return;
    std::lock_guard<std::mutex> lk(g_mu);
    if (gen != g_as.gen) return;
    g_as.ps = PlayState::Failed;
    g_track_failure_gen = gen;
    g_as.now_quality = "不可用";
    g_as.error = reasons.empty() ? "没有可用音源"
                                 : ("取流失败 — " + reasons);
    win->wake();
}

// =============================================================================
//  三、歌词 / 下载（都在后台线程跑）
// =============================================================================

void toast(const std::string& text, int ms, unsigned long long undo_id) {
    if (!undo_id) undo_id = g_toast_undo_context;
    post_ui([text, ms, undo_id] {
        if (text.empty()) return;
        const auto now = platform::ticks();
        if (!g_notifications.empty() && g_notifications.front().text == text && now - g_notifications.front().time < 2000) return;
        Notification message{text, now, std::clamp(ms, 1500, 10000), undo_id};
        if (g_notifications.size() == 64) g_notifications.pop_back();
        g_notifications.push_front(message);
        if (g_notification_pending.size() == 16) g_notification_pending.pop_front();
        g_notification_pending.push_back(std::move(message));
    });
}

// ---------------- 歌词 ----------------
// 同一 uid 的有效歌词复用；失败最多自动尝试三轮，切歌或手选后按 generation 丢弃旧结果。
static lyr::Doc fetch_automatic_lyrics(const music::Track& track, const music::Settings& settings,
                                       const std::string& uid, unsigned long long generation) {
    return lyr::fetch(track, settings, 8000, [uid, generation](const lyr::Doc& partial) {
        auto doc = std::make_shared<const lyr::Doc>(partial);
        {
            std::lock_guard<std::mutex> lock(g_lyr.m);
            if (g_lyr.for_uid != uid || g_lyr.generation != generation) return;
            g_lyr.doc = std::move(doc);
        }
        if (g_win) g_win->wake();
    });
}
static void request_lyrics(const music::Track& track, bool force = false) {
    unsigned long long generation = 0;
    const std::string uid = track_uid(track);
    if (uid.empty()) return;
    {
        std::lock_guard<std::mutex> lk(g_lyr.m);
        if (!force && g_lyr.for_uid == uid) {
            if (g_lyr.loading || (g_lyr.doc && !g_lyr.doc->empty()) || g_lyr.attempts >= 3 ||
                platform::ticks() < g_lyr.retry_at)
                return;
        } else
            g_lyr.attempts = 0;
        ++g_lyr.attempts;
        g_lyr.retry_at = 0;
        generation = ++g_lyr.generation;
        g_lyr.for_uid = uid;
        g_lyr.doc.reset();
        g_lyr.loading = true;
    }
    music::Track t = track;
    const auto found = g_library->lyric_preferences.find(uid);
    const std::string local = found == g_library->lyric_preferences.end() ? "" : found->second.path;
    const auto matched = found == g_library->lyric_preferences.end() ? "" : found->second.netease_id;
    music::Settings st = g_ui.settings;
    for (int i = 0; i < music::kSourceCount; ++i)
        st.enable[i] = (g_ui.src_mask >> i) & 1u;
    run_task(
        [t, st, uid, local, matched, generation] {
            net::CancelScope signal([uid, generation] {
                if (g_shutdown.load())
                    return true;
                std::lock_guard<std::mutex> lock(g_lyr.m);
                return g_lyr.for_uid != uid || g_lyr.generation != generation;
            });
            lyr::Doc d;
            if (local.empty() && !matched.empty()) {
                d = lyr::fetch_netease_lyric(matched, st, 8000);
                d.origin = "手动匹配 · " + d.origin;
                if (d.empty() && !net::cancelled())
                    d = fetch_automatic_lyrics(t, st, uid, generation);
            } else if (local.empty())
                d = fetch_automatic_lyrics(t, st, uid, generation);
            else {
                d.origin = "自选本地 LRC";
                const auto size = platform::file_size(local);
                if (size <= 0 || size > 4 * 1024 * 1024)
                    d.error = "本地歌词不存在、为空或超过 4 MiB，可重新选择或恢复默认";
                else {
                    std::ifstream file(platform::fs::u8path(local), std::ios::binary);
                    std::string text(4 * 1024 * 1024 + 1, '\0');
                    file.read(text.data(), std::streamsize(text.size()));
                    text.resize(size_t(file.gcount()));
                    if (text.size() > 4 * 1024 * 1024) {
                        d.error = "本地歌词超过 4 MiB";
                        text.clear();
                    }
                    if (text.rfind("\xef\xbb\xbf", 0) == 0)
                        text.erase(0, 3);
                    d.lines = lyr::parse(text, &d.synced);
                    if (d.lines.empty())
                        d.error = "本地歌词没有可显示内容";
                }
                if (d.empty() && !net::cancelled())
                    d = fetch_automatic_lyrics(t, st, uid, generation);
            }
            if (g_shutdown.load())
                return;
            auto shared = std::make_shared<const lyr::Doc>(std::move(d));
            {
                std::lock_guard<std::mutex> lk(g_lyr.m);
                if (g_lyr.for_uid != uid || g_lyr.generation != generation)
                    return; // 切歌或重选歌词后丢弃旧请求。
                g_lyr.doc = shared;
                g_lyr.loading = false;
                g_lyr.retry_at = shared->empty() ? platform::ticks() + 15000 : 0;
            }
            if (g_win)
                g_win->wake();
        },
        [uid, generation] {
            std::lock_guard<std::mutex> lock(g_lyr.m);
            if (g_lyr.for_uid != uid || g_lyr.generation != generation)
                return;
            // 补译失败不能覆盖已先行发布的有效原文。
            if (g_lyr.doc && !g_lyr.doc->empty()) {
                g_lyr.loading = false;
                g_lyr.retry_at = 0;
                return;
            }
            lyr::Doc failed;
            failed.error = "歌词加载失败，可手动重试";
            g_lyr.doc = std::make_shared<const lyr::Doc>(std::move(failed));
            g_lyr.loading = false;
            g_lyr.retry_at = platform::ticks() + 15000;
        });
}

// ---------------- 下载 ----------------
static std::string sanitize_filename(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (unsigned char c : in) {
        const bool bad = c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' ||
                         c == '>' || c == '|' || c < 0x20;
        out += bad ? '_' : char(c);
    }
    // Windows 会吃掉结尾的点和空格，不清掉的话"保存了却找不到同名文件"
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    // 按 UTF-8 字符边界截断到 100 字节，别把一个汉字切成两半
    if (out.size() > 100) {
        size_t cut = 100;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;
        out = out.substr(0, cut);
    }
    return out.empty() ? std::string("track") : out;
}

static long long file_size_of(const std::string& path) { return platform::file_size(path); }
std::string default_download_dir() { return platform::download_dir(); }
static std::string effective_download_dir() {
    return g_ui.download_dir.empty() ? default_download_dir() : g_ui.download_dir;
}
static void make_dirs(const std::string& dir) { platform::make_dirs(dir); }

static void dl_set(const std::string& uid, int percent, int state, const std::string& err, const std::shared_ptr<std::atomic<bool>>& token) {
    // state: 0 进行中 / 1 完成 / 2 失败
    std::lock_guard<std::mutex> lk(g_dlm);
    const auto active = g_download_cancel.find(uid);
    if (active == g_download_cancel.end() || active->second != token || (token->load() && state != 1)) return;
    auto it = g_dls.find(uid);
    if (it == g_dls.end()) return;
    const bool persistent = it->second.done != (state == 1) || it->second.failed != (state == 2) || (!err.empty() && err != it->second.err);
    if (percent >= 0) it->second.percent = percent;
    it->second.done = (state == 1);
    it->second.failed = (state == 2);
    if (!err.empty()) it->second.err = err;
    if (state == 1 || state == 2) { it->second.finished_at = wall_millis(); if (state == 1) it->second.bytes = platform::file_size(it->second.path); }
    ++g_download_revision; if (persistent) ++g_download_persist_revision;
}

static std::string publish_download(const std::string& part, const std::string& dir,
                                    const std::string& stem, const std::string& extension, std::string& error) {
    for (unsigned suffix = 0; suffix < 100000; ++suffix) {
        const auto name = stem + (suffix ? " (" + std::to_string(suffix + 1) + ")" : "") + "." + extension;
        const auto target = platform::join(dir, name);
        if (platform::move_file_no_replace(part, target)) return target;
        if (!platform::exists(target)) { error = "无法保存下载文件，请检查目录权限或剩余空间"; return {}; }
    }
    error = "同名下载文件过多，请更换目录或歌曲名称";
    return {};
}


void cancel_download(const std::string& uid) {
    std::lock_guard<std::mutex> lock(g_dlm);
    const auto found = g_download_cancel.find(uid);
    if (found == g_download_cancel.end()) return;
    found->second->store(true);
    auto& item = g_dls[uid];
    // 排他发布一旦开始就完成提交；取消只跳过之后的标签，不开放同曲目重试。
    if (!item.done && !item.publishing) { item.failed = true; item.cancelled = true; item.err = "已取消"; item.finished_at = wall_millis(); download_changed(); }
}
// 沿所有源试一遍，第一个"完整曲目"落盘；三源都只有试听片段就把最长的那段存下来并标注
void start_download(music::Track track, music::Settings st) {
    if (track.variants.empty()) return;
    if (track.current().source == music::Source::Local) { toast("该歌曲已在本机：" + track.current().id, 6000); return; }
    const std::string uid = track_uid(track);
    if (uid.empty()) return;
    auto token = std::make_shared<std::atomic<bool>>(false);
    st.cancelled = [token] { return g_shutdown.load() || token->load(); };

    {
        std::lock_guard<std::mutex> lk(g_dlm);
        auto it = g_dls.find(uid);
        if (it != g_dls.end() && it->second.publishing) {
            toast("正在保存文件，请稍候");
            return;
        }
        if (it != g_dls.end() && it->second.done && !platform::exists(it->second.path)) {
            it->second.done = false; it->second.failed = it->second.missing = true; download_changed();
        }
        if (it != g_dls.end() && !it->second.failed) {
            // 已完成 / 正在下载：都不该再起一个线程。失败过的允许重试。
            if (it->second.done) toast("这首已经下载过了：" + it->second.name);
            else {
                const auto cancel = g_download_cancel.find(uid);
                if (cancel != g_download_cancel.end()) cancel->second->store(true);
                it->second.failed = true; it->second.cancelled = true; it->second.err = "已取消"; it->second.finished_at = wall_millis(); download_changed();
                toast("已取消下载：" + track.title);
            }
            return;
        }
        if (g_download_pending.size() >= 32) { toast("下载等待队列已满，请稍后再添加"); return; }
        // 已结束记录最多保留 200 条，运行/保存中的任务不淘汰。
        while (g_dls.size() >= 200) {
            auto oldest = g_dls.end();
            for (auto old = g_dls.begin(); old != g_dls.end(); ++old) if ((old->second.done || old->second.failed) && !g_download_cancel.count(old->first) &&
                (oldest == g_dls.end() || old->second.created_at < oldest->second.created_at)) oldest = old;
            if (oldest == g_dls.end()) { toast("下载任务已满，请等待当前任务完成"); return; }
            g_dls.erase(oldest);
        }
        DlItem item; item.track = track; item.created_at = wall_millis(); download_changed();
        item.name = sanitize_filename(track.artist.empty() ? track.title : track.artist + " - " + track.title) + ".mp3";
        g_dls[uid] = item;
        g_download_cancel[uid] = token;
    }

    const std::string dir = effective_download_dir();
    make_dirs(dir);
    toast("开始下载：" + track.title);

    const auto playlist_key = g_ui.download_playlist_key;
    auto action = [track, st, uid, dir, token, playlist_key] {
        net::CancelScope network(st.cancelled);
        if (st.cancelled()) return;
        std::string name;
        {
            std::lock_guard<std::mutex> lk(g_dlm);
            auto it = g_dls.find(uid);
            if (it == g_dls.end()) return;
            name = it->second.name; it->second.queued = false; download_changed();
        }
        const std::string stem = name.size() > 4 ? name.substr(0, name.size() - 4) : name;
        static std::atomic<unsigned long long> serial{0};
        const std::string part = platform::join(dir, ".aino-download-" + std::to_string(platform::process_id()) +
            "-" + std::to_string(platform::ticks()) + "-" + std::to_string(++serial) + ".part");
        struct PartialFile { std::string path; ~PartialFile() { platform::remove(path); } } partial{part};

        std::string reasons;
        std::string best_url;
        std::vector<std::string> best_headers;
        long long best_bytes = 0;
        bool saved = false;
        bool saved_preview = false;

        auto try_one = [&](const music::Variant& v, bool allow_preview) -> bool {
            const auto result = music::resolve(v, st, [&](const music::ResolveResult& rr, std::string& candidate_error) {
                if (net::cancelled()) { candidate_error = "下载已取消"; return false; }
                if (!allow_preview) {
                    const net::AudioProbe probe = net::probe_audio(rr.url, rr.headers, 8000);
                    if (!probe.playable) { candidate_error = probe.reason; return false; }
                    const long long expected = v.duration_ms > 0 ? v.duration_ms * 16LL : 0;
                    const bool preview =
                        (v.source == music::Source::Netease || v.source == music::Source::QQ) && probe.total_bytes > 0 && expected > 0 && probe.total_bytes * 5 < expected * 3;
                    if (preview) {
                        if (probe.total_bytes > best_bytes) {
                            best_bytes = probe.total_bytes;
                            best_url = rr.url;
                            best_headers = rr.headers;
                        }
                        if (!reasons.empty()) reasons += "；";
                        reasons += std::string(music::source_name(v.source)) + " 仅试听片段";
                        return false;
                    }
                }
                auto& cancel = *token;
                std::string err;
                auto last = std::chrono::steady_clock::now();
                const bool ok = net::download(
                    rr.url, part, rr.headers,
                    [&](long long got, long long total) {
                        if (total <= 0) return;
                        const auto now = std::chrono::steady_clock::now();
                        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last).count() < 120) return;
                        last = now;
                        dl_set(uid, int(double(got) / double(total) * 100.0), 0, std::string(), token);
                        if (g_win) g_win->wake();
                    },
                    cancel, err, 60000);
                if (!ok) {
                    candidate_error = err;
                    if (!reasons.empty()) reasons += "；";
                    reasons += std::string(music::source_name(v.source)) + " 下载失败（" + err + "）";
                    return false;
                }
                // 落盘后按**实际字节数**再复核一次：有些 CDN 用 chunked 编码不给
                // Content-Length，下载前的探测拿不到 total，会漏判成"完整曲目"，
                // 结果用户下到的是一个 11 秒片段还以为是整首。
                const long long got_bytes = file_size_of(part);
                const long long expected2 = (v.duration_ms > 0 ? v.duration_ms : track.duration_ms) * 16LL;
                if ((v.source == music::Source::Netease || v.source == music::Source::QQ) && got_bytes > 0 && expected2 > 0 && got_bytes * 5 < expected2 * 3) {
                    platform::remove(part);
                    if (got_bytes > best_bytes) {
                        best_bytes = got_bytes;
                        best_url = rr.url;
                        best_headers = rr.headers;
                    }
                    if (!reasons.empty()) reasons += "；";
                    reasons += std::string(music::source_name(v.source)) + " 仅试听片段";
                    return false;
                }
                return true;
            });
            if (!result.ok && !st.cancelled()) {
                if (!reasons.empty()) reasons += "; ";
                reasons += result.reason;
            }
            return result.ok;
        };

        for (size_t i = 0; i < track.variants.size(); ++i) {
            if (i != size_t(std::clamp(track.chosen, 0, int(track.variants.size()) - 1))) continue;
            const auto& v = track.variants[i];
            if (st.cancelled()) return;
            if (try_one(v, false)) {
                saved = true;
                break;
            }
        }
        if (!saved && !best_url.empty()) {
            auto& cancel = *token;
            std::string err;
            if (net::download(best_url, part, best_headers,
                              [&](long long got, long long total) {
                                  if (total <= 0) return;
                                  dl_set(uid, int(double(got) / double(total) * 100.0), 0, std::string(), token);
                                  if (g_win) g_win->wake();
                              },
                              cancel, err, 60000)) {
                saved = true;
                saved_preview = true;
            }
        }

        if (st.cancelled()) return;
        if (!saved) {
            platform::remove(part);
            const std::string why = reasons.empty() ? "没有可用音源" : reasons;
            dl_set(uid, 0, 2, why, token);
            if (g_win) {
                // 失败原因必须露出来：行内只有一个警告图标，不说清就只能靠猜
                toast("下载失败：" + why, 7000);
                g_win->wake();
            }
            return;
        }
        if (st.cancelled()) return;
        std::string publish_error;
        std::string final_path;
        {
            std::lock_guard<std::mutex> lock(g_dlm);
            const auto found = g_download_cancel.find(uid);
            if (st.cancelled() || found == g_download_cancel.end() || found->second != token) return;
            g_dls[uid].publishing = true; download_changed();
        }
        // rename 在部分文件系统会退回整文件复制，不能持有界面也会读取的状态锁。
        try {
            final_path = publish_download(part, dir, stem + (saved_preview ? " (试听)" : ""), sniff_ext(part), publish_error);
        } catch (const std::exception& error) {
            publish_error = std::string("无法保存下载文件：") + error.what();
        } catch (...) {
            publish_error = "无法保存下载文件";
        }
        const auto final_name = final_path.empty() ? std::string() : platform::fs::u8path(final_path).filename().u8string();
        {
            std::lock_guard<std::mutex> lock(g_dlm);
            auto& item = g_dls[uid];
            item.publishing = !final_path.empty(); download_changed();
            if (!final_path.empty()) {
                item.name = final_name; item.path = final_path; item.err.clear(); item.preview = saved_preview;
                item.source_key = music::variant_uid(track.current());
                item.percent = 100; item.done = true; item.failed = false;
            } else {
                item.done = false; item.failed = true; item.err = publish_error;
            }
        }
        if (final_path.empty()) {
            toast(publish_error, 7000);
            if (g_win) g_win->wake();
            return;
        }
        // 内嵌封面 / 歌词：先拿素材，再写标签。写失败不影响"文件已经下好了"这个事实，
        // 只额外提示一句，别把一次成功的下载报成失败。
        std::string tag_note;
        if (!st.cancelled() && (st.embed_cover || st.embed_lyrics)) {
            std::string cover_bytes;
            bool is_png = false;
            if (st.embed_cover && !track.cover_url.empty()) {
                const net::Response cr =
                    net::get(track.cover_url, {"User-Agent: Mozilla/5.0", "Referer: https://music.163.com/"},
                             15000);
                if (cr.status == 200 && cr.body.size() > 256) {
                    cover_bytes.assign(cr.body.begin(), cr.body.end());
                    is_png = cover_bytes.size() > 8 && uint8_t(cover_bytes[0]) == 0x89 &&
                             cover_bytes[1] == 'P';
                }
            }
            std::string lrc_text;
            if (st.embed_lyrics && !st.cancelled()) {
                const lyr::Doc d = lyr::fetch(track, st);
                if (!d.lines.empty()) lrc_text = lyr::to_lrc(d);
            }
            std::string terr;
            if (!st.cancelled() && !tag::embed(final_path, cover_bytes, is_png, lrc_text, terr, [&] { return st.cancelled(); }) && !terr.empty())
                tag_note = "（内嵌失败：" + terr + "）";
        }

        if (!saved_preview) {
            const auto bytes = platform::file_size(final_path);
            if (bytes > 0) {
                std::lock_guard<std::mutex> lock(g_dlm);
                const auto key = music::variant_uid(track.current());
                if (g_downloaded_files.count(key) || g_downloaded_files.size() < 10000) g_downloaded_files[key] = {final_path, bytes, true};
                download_changed();
            }
            if (!playlist_key.empty()) add_download_to_library(track, final_path, playlist_key);
        }
        dl_set(uid, 100, 1, std::string(), token);
        if (g_win) {
            std::string shown = final_path;
            const size_t slash = shown.find_last_of("\\/");
            if (slash != std::string::npos) shown = shown.substr(slash + 1);
            toast((saved_preview ? "只拿到试听片段，已另存为：" : "已下载：") + shown + tag_note, 5000);
            g_win->wake();
        }
    };
    int launch = 0;
    {
        std::lock_guard<std::mutex> lock(g_dlm);
        g_download_pending.push_back([action = std::move(action), uid, token]() mutable {
            struct Finished {
                const std::string& uid; const std::shared_ptr<std::atomic<bool>>& token;
                ~Finished() {
                    std::lock_guard<std::mutex> lock(g_dlm);
                    const auto active = g_download_cancel.find(uid);
                    if (active == g_download_cancel.end() || active->second != token) return;
                    const auto found = g_dls.find(uid);
                    if (found != g_dls.end()) {
                        auto& item = found->second;
                        item.publishing = false;
                        if (!item.finished_at) item.finished_at = wall_millis();
                        if (!item.done && !item.failed) { item.failed = true; item.cancelled = token->load(); item.err = token->load() ? "已取消" : "下载中断，可点击重试"; }
                        download_changed();
                    }
                    g_download_cancel.erase(active);
                }
            } finished{uid, token};
            try { action(); }
            catch (const std::exception& error) { dl_set(uid, 0, 2, error.what(), token); }
            catch (...) { dl_set(uid, 0, 2, "下载失败，可点击重试", token); }
        });
        launch = std::min(2 - g_download_workers, int(g_download_pending.size()));
        g_download_workers += launch;
    }
    for (int i = 0; i < launch; ++i) run_task([] {
        for (;;) {
            std::function<void()> next;
            {
                std::lock_guard<std::mutex> lock(g_dlm);
                if (g_shutdown.load() || g_download_pending.empty()) { --g_download_workers; return; }
                next = std::move(g_download_pending.front()); g_download_pending.pop_front();
            }
            next();
        }
    }, [] {
        std::lock_guard<std::mutex> lock(g_dlm);
        if (g_download_workers > 0) --g_download_workers;
        if (!g_download_workers) {
            g_download_pending.clear();
            for (auto& entry : g_dls) if (!entry.second.done && !entry.second.failed && !entry.second.publishing) {
                entry.second.failed = true;
                entry.second.err = "后台下载任务未能启动，请重试";
            }
            download_changed();
        }
    });
}

// =============================================================================
//  四、QQ 音乐（登录 / 歌单 / 同步）
// =============================================================================

static void qq_snapshot() {
    static unsigned revision = 0;
    std::lock_guard<std::mutex> lk(g_qq.m);
    g_qq_snap.logged = g_qq.logged;
    g_qq_snap.loading = g_qq.loading;
    g_qq_snap.nickname = g_qq.nickname;
    g_qq_snap.err = g_qq.err;
    if (revision != g_qq.playlists_revision) {
        g_qq_snap.playlists = g_qq.playlists; revision = g_qq.playlists_revision;
    }
}

void qq_refresh() {
    std::string cookie, uin;
    {
        std::lock_guard<std::mutex> lk(g_qq.m);
        g_qq.loading = true;
        g_qq.err.clear();
        cookie = g_qq.cookie;
        uin = g_qq.uin;
    }
    if (g_win) g_win->wake();
    run_task([cookie, uin] {
        qq::Profile p = qq::fetch_profile(cookie, uin);
        if (g_shutdown.load()) return;
        std::lock_guard<std::mutex> lk(g_qq.m);
        if (g_qq.cookie != cookie || g_qq.uin != uin) return;
        g_qq.loading = false;
        if (!p.ok()) {
            if (p.needs_login) g_qq.logged = false;
            g_qq.err = p.error;
        } else {
            g_qq.logged = true;
            g_qq.nickname = p.nickname;
            g_qq.playlists = std::move(p.playlists);
            ++g_qq.playlists_revision;
            g_qq.err.clear();
        }
        if (g_win) g_win->wake();
    }, [] { std::lock_guard<std::mutex> lock(g_qq.m); g_qq.loading = false; });
}

// 歌单打开只进入详情；用户点播时才建立播放队列。
void qq_open_playlist(int idx) {
    if (idx < 0 || idx >= int(g_qq_snap.playlists.size())) return;
    const auto& p = g_qq_snap.playlists[size_t(idx)];
    library::Playlist playlist;
    playlist.name = p.name; playlist.cover = p.cover; playlist.remote_id = p.dirid;
    playlist.remote_owner = g_ui.qq_uin; playlist.source = music::Source::QQ;
    playlist_open_remote(std::move(playlist));
}

// 把当前列表里属于某个源的歌加进指定歌单。
// site：0 = 网易云，1 = QQ —— 两个站点的写入接口完全不同，但外层流程一模一样
// （取目标 → 挑同源的 id → 后台写 → toast 回显），所以合并成一个函数。
void playlist_sync_to(int site, int idx) {
    if (site != 0 && site != 1) return;
    if (g_sync_site.load() >= 0) { toast("正在同步歌单，请稍候"); return; }
    std::string cookie, uid, pid, name;
    if (site == 1) {
        std::lock_guard<std::mutex> lk(g_qq.m);
        if (idx < 0 || idx >= int(g_qq_snap.playlists.size())) return;
        cookie = g_qq.cookie;
        uid = g_qq.uin;
        pid = g_qq_snap.playlists[size_t(idx)].dirid;
        name = g_qq_snap.playlists[size_t(idx)].name;
    } else {
        std::lock_guard<std::mutex> lk(g_ne.m);
        if (idx < 0 || idx >= int(g_ne_snap.playlists.size())) return;
        cookie = g_ne.cookie;
        uid = g_ne.uid;
        pid = g_ne_snap.playlists[size_t(idx)].id;
        name = g_ne_snap.playlists[size_t(idx)].name;
    }

    const music::Source want = site == 1 ? music::Source::QQ : music::Source::Netease;
    std::vector<std::string> ids;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (const auto& t : std::as_const(g_as.tracks)) {
            for (const auto& v : t.variants) {
                if (v.source != want) continue;
                const std::string id = v.native_id.empty() ? v.id : v.native_id;
                if (!id.empty()) ids.push_back(id);
                break;
            }
        }
    }
    if (ids.empty()) {
        toast(std::string("当前列表里没有") + music::source_name(want) + "音源的歌（先搜一次，再点药丸换源）", 6000);
        return;
    }
    g_sync_site.store(site);
    g_sync_index.store(idx);
    toast("正在同步 " + std::to_string(ids.size()) + " 首到「" + name + "」…");

    run_task([site, cookie, uid, pid, ids, name] {
        std::string err;
        const bool ok = site == 1 ? qq::add_to_playlist(cookie, uid, pid, ids, err)
                                  : ne::add_tracks(cookie, pid, ids, err);
        g_sync_site.store(-1);
        g_sync_index.store(-1);
        if (g_win) {
            toast(ok ? ("已同步 " + std::to_string(ids.size()) + " 首到「" + name + "」")
                     : ("同步失败：" + err),
                  ok ? 5000 : 9000);
            g_win->wake();
        }
    }, [] { g_sync_site.store(-1); });
}

// ---------------- 网易云音乐（和 QQ 那套对称） ----------------

static void ne_snapshot() {
    static unsigned revision = 0;
    std::lock_guard<std::mutex> lk(g_ne.m);
    g_ne_snap.logged = g_ne.logged;
    g_ne_snap.loading = g_ne.loading;
    g_ne_snap.nickname = g_ne.nickname;
    g_ne_snap.err = g_ne.err;
    g_ne_snap.uid = g_ne.uid;
    if (revision != g_ne.playlists_revision) {
        g_ne_snap.playlists = g_ne.playlists; revision = g_ne.playlists_revision;
    }
}

void ne_refresh() {
    std::string cookie, uid;
    {
        std::lock_guard<std::mutex> lk(g_ne.m);
        g_ne.loading = true;
        g_ne.err.clear();
        cookie = g_ne.cookie;
        uid = g_ne.uid;
    }
    if (g_win) g_win->wake();
    run_task([cookie, uid] {
#ifdef __ANDROID__
        // A saved UID may still return public playlists if the account request failed.
        ne::Profile p = ne::fetch_profile(cookie, {});
#else
        ne::Profile p = ne::fetch_profile(cookie, uid);
#endif
        if (g_shutdown.load()) return;
        std::lock_guard<std::mutex> lk(g_ne.m);
        if (g_ne.cookie != cookie || g_ne.uid != uid) return;
        g_ne.loading = false;
        if (!p.ok()) {
            if (p.needs_login) g_ne.logged = false;
            g_ne.err = p.error;
        } else {
            g_ne.logged = true;
            g_ne.nickname = p.nickname;
            g_ne.uid = p.uid;
            g_ne.playlists = std::move(p.playlists);
            ++g_ne.playlists_revision;
            g_ne.err.clear();
        }
        if (g_win) g_win->wake();
    }, [] { std::lock_guard<std::mutex> lock(g_ne.m); g_ne.loading = false; });
}

void ne_open_playlist(int idx) {
    if (idx < 0 || idx >= int(g_ne_snap.playlists.size())) return;
    const auto& p = g_ne_snap.playlists[size_t(idx)];
    library::Playlist playlist;
    playlist.name = p.name; playlist.cover = p.cover; playlist.remote_id = p.id;
    playlist.source = music::Source::Netease;
    playlist_open_remote(std::move(playlist));
}

// ---- 队列编辑由 UI 线程发起，持锁更新后保存；后台结果先通过 post_ui 发布。----
void queue_remove(int idx) {
    QueueEditState before;
    {
        std::lock_guard<std::mutex> lk(g_mu); before = queue_edit_state_locked();
        if (idx < 0 || idx >= int(g_as.tracks.size())) return;
        const auto uid = track_uid(std::as_const(g_as.tracks)[size_t(idx)]);
        g_play_next.erase(std::remove(g_play_next.begin(), g_play_next.end(), uid), g_play_next.end());
        g_as.tracks.erase(g_as.tracks.begin() + idx);
        if (g_as.playing >= idx) { --g_as.playing; g_as.queue_cursor_known = true; } // 继续原来的后一首。
        ++g_as.tracks_version;
    }
    remember_queue_edit(std::move(before), "移除队列歌曲");
    undo_toast("已从队列移除");
    queue_mark_dirty();
}

void queue_clear() {
    stop_radio();
    QueueEditState before;
    {
        std::lock_guard<std::mutex> lk(g_mu); before = queue_edit_state_locked();
        g_as.tracks.clear();
        g_as.playing = -1;
        g_as.queue_cursor_known = false;
        g_play_next.clear();
        g_shuffle_remaining.clear();
        g_shuffle_history.clear(); g_shuffle_cursor = -1;
        ++g_as.tracks_version;
    }
    remember_queue_edit(std::move(before), "清空播放队列");
    undo_toast("已清空队列");
    queue_mark_dirty();
}

// 加进队列末尾：搜索结果的「＋」走这里。同一首（源 + id 相同）不重复加。
bool queue_push(const music::Track& t) {
    if (t.variants.empty()) return false;
    bool dup = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (const auto& x : std::as_const(g_as.tracks)) {
            for (const auto& a : x.variants) {
                for (const auto& b : t.variants) {
                    if (music::same_variant(a, b)) {
                        dup = true;
                        break;
                    }
                }
                if (dup) break;
            }
            if (dup) break;
        }
        if (!dup) {
            g_as.tracks.push_back(t);
            ++g_as.tracks_version;
        }
    }
    if (!dup) queue_mark_dirty();
    return !dup;
}

void play_track(const music::Track& track) {
    if (track.variants.empty()) return;
    queue_push(track); int index = -1;
    { std::lock_guard<std::mutex> lock(g_mu); for (size_t i = 0; i < g_as.tracks.size(); ++i)
        if (library::same_track(std::as_const(g_as.tracks)[i], track)) { index = int(i); break; } }
    if (index >= 0) start_play(index);
}
void queue_play_next(const music::Track& track) {
    if (track.variants.empty()) return;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        auto same_song = [&](const music::Track& item) {
            for (const auto& a : item.variants) for (const auto& b : track.variants)
                if (music::same_variant(a, b)) return true;
            return false;
        };
        auto found = std::find_if(g_as.tracks.cbegin(), g_as.tracks.cend(), same_song);
        if (found != g_as.tracks.cend() && track_uid(*found) == g_as.now_uid) {
            toast("这首歌正在播放"); return;
        }
        music::Track next = found == g_as.tracks.cend() ? track : *found;
        if (found != g_as.tracks.cend()) {
            const int removed = int(found - g_as.tracks.cbegin());
            g_as.tracks.erase(found);
            if (g_as.playing >= removed) --g_as.playing;
        }
        int current = g_as.playing;
        if (!g_as.queue_cursor_known && current < 0)
            for (int i = 0; i < int(g_as.tracks.size()); ++i)
                if (track_uid(std::as_const(g_as.tracks)[size_t(i)]) == g_as.now_uid) { current = i; break; }
        const int insertion = std::clamp(current + 1, 0, int(g_as.tracks.size()));
        const auto uid = track_uid(next);
        g_as.tracks.insert(g_as.tracks.begin() + insertion, std::move(next));
        g_as.playing = current;
        if (current >= 0) g_as.queue_cursor_known = true;
        g_play_next.erase(std::remove(g_play_next.begin(), g_play_next.end(), uid), g_play_next.end());
        g_play_next.push_front(uid);
        ++g_as.tracks_version;
    }
    queue_mark_dirty();
    toast("下一首播放：" + track.title);
}

// =============================================================================
//  发现页（热搜 + 热门歌单）
// =============================================================================
// 发现页与歌单搜索各有独立请求。汽水从 LX 搜索扩展加载主题歌曲。
struct DiscState {
    std::mutex m;
    bool loading = false, more = true;
    int site = 0, request = 0, version = 0, page = 0;
    std::string query, err;
    std::vector<disc::Card> cards;
    std::vector<music::Track> songs;
    disc::Heats heats;
};
static DiscState g_disc, g_playlist_search;
static DiscSnap g_disc_snap, g_playlist_search_snap;
static std::atomic<unsigned> g_recommendation_generation{0};
// 会话由 UI 线程持有；后台只读取 generation 并通过 post_ui 追加推荐。
struct RadioSession {
    bool loading = false, waiting = false, error_shown = false;
    unsigned empty_batches = 0;
    unsigned long long retry_at = 0;
    std::deque<music::Track> seeds, recordings;
    std::unordered_set<std::string> seen;
    std::deque<std::string> seen_order;
    std::deque<std::vector<std::string>> artist_order;
    std::map<std::string, unsigned> recent_artist_counts;
};
static RadioSession g_radio;
static std::atomic<unsigned> g_radio_generation{0};
static void refill_radio();

static void request_cards(DiscState& state, int site, std::string query, bool append, bool with_heats) {
    if (site < 0 || site >= (with_heats ? music::kDiscoveryCount : int(music::kPlaylistPlatforms.size()))) return;
    const auto platform = with_heats ? music::discovery_source(site) : music::kPlaylistPlatforms[site];
    if (platform == music::Source::Qishui) query = g_ui.qishui_topic;
    int request, page;
    {
        std::lock_guard<std::mutex> lock(state.m);
        const bool same = state.site == site && state.query == query;
        if (same && (state.loading || (append && !state.more))) return;
        if (!same) { state.cards.clear(); state.songs.clear(); state.heats = {}; state.more = false; state.page = 0; }
        page = append && same ? state.page : 0;
        state.loading = true; state.site = site; state.query = query; state.err.clear();
        request = ++state.request; ++state.version;
    }
    if (!append) {
        if (with_heats) g_ui.discover_scroll_to_top = true;
        else g_ui.playlist_search_scroll_to_top = true;
    }
    auto* owner = &state;
    const auto settings = g_ui.settings;
    run_task([owner, platform, query, append, with_heats, request, page, settings] {
        prov::Host::instance().set_credentials(settings.netease_cookie, settings.qq_cookie);
        net::CancelScope cancellation([owner, request] {
            if (g_shutdown.load()) return true;
            std::lock_guard<std::mutex> lock(owner->m); return owner->request != request;
        });
        if (platform == music::Source::Qishui) {
            constexpr int page_size = 20;
            std::string error;
            auto songs = music::search_platform(platform, query, page_size, 9000, error, settings, page);
            if (g_shutdown.load()) return;
            {
                std::lock_guard<std::mutex> lock(owner->m);
                if (owner->request != request) return;
                if (error.empty()) {
                    if (!append) owner->songs.clear();
                    const auto before = owner->songs.size();
                    for (auto& song : songs) {
                        if (std::none_of(owner->songs.begin(), owner->songs.end(), [&](const auto& t) {
                            return music::same_variant(t.current(), song);
                        })) owner->songs.push_back(radio::track_from_variant(std::move(song)));
                    }
                    owner->more = songs.size() >= page_size && owner->songs.size() > before;
                    owner->page = page + 1;
                }
                owner->err = std::move(error);
                owner->loading = false;
                ++owner->version;
            }
            if (g_win) g_win->wake();
            return;
        }
        if (with_heats && !append) {
            auto h = disc::heats(platform);
            { std::lock_guard<std::mutex> lock(owner->m);
              if (owner->request != request || g_shutdown.load()) return;
              if (h.err.empty() || owner->heats.words.empty()) owner->heats = std::move(h);
              else owner->heats.err = std::move(h.err);
              ++owner->version; }
            if (g_win) g_win->wake();
        }
        std::string error;
        auto got = disc::playlists(platform, page, 30, query, error);
        if (g_shutdown.load()) return;
        { std::lock_guard<std::mutex> lock(owner->m);
          if (owner->request != request) return;
          if (error.empty()) {
              if (!append) owner->cards.clear();
              size_t added = 0;
              for (auto& card : got.cards) {
                  const bool duplicate = std::any_of(owner->cards.begin(), owner->cards.end(), [&](const auto& old) { return old.id == card.id && old.source == card.source; });
                  if (!duplicate) { owner->cards.push_back(std::move(card)); ++added; }
              }
              owner->page = page + 1; owner->more = got.more && added != 0;
          }
          owner->err = error; owner->loading = false; ++owner->version;
        }
        if (g_win) g_win->wake();
    }, [owner, request] {
        std::lock_guard<std::mutex> lock(owner->m);
        if (owner->request == request) { owner->loading = false; owner->err = "加载失败，请重试；完整原因见通知"; ++owner->version; }
    });
}
void disc_refresh(int site) { request_cards(g_disc, site, {}, false, true); }
void disc_more() { request_cards(g_disc, g_ui.disc_site, {}, true, true); }
void search_playlists(bool append) {
    auto query = music::text::trim(g_ui.query);
    int site = g_ui.playlist_search_site;
    if (append) { std::lock_guard<std::mutex> lock(g_playlist_search.m); query = g_playlist_search.query; site = g_playlist_search.site; }
    if (query.empty()) { toast("请输入歌单关键词"); return; }
    request_cards(g_playlist_search, site, query, append, false);
}
static void disc_snapshot() {
    auto copy = [](DiscState& state, DiscSnap& snap) {
        std::lock_guard<std::mutex> lock(state.m);
        if (snap.version == state.version) return;
        snap.version = state.version; snap.site = state.site; snap.query = state.query;
        snap.loading = state.loading; snap.more = state.more;
        snap.cards = state.cards; snap.songs = state.songs; snap.heats = state.heats; snap.err = state.err;
    };
    copy(g_disc, g_disc_snap); copy(g_playlist_search, g_playlist_search_snap);
}

static void queue_mark_dirty();

// 打开发现页里的歌单：热门歌单 / 官方榜都是公开歌单，不依赖登录态
void open_playlist_card(const disc::Card& p) {
    library::Playlist playlist;
    playlist.name = p.name; playlist.cover = p.cover; playlist.remote_id = p.id; playlist.source = p.source;
    playlist_open_remote(std::move(playlist));
}
void disc_open(int idx) {
    if (idx >= 0 && idx < int(g_disc_snap.cards.size())) open_playlist_card(g_disc_snap.cards[size_t(idx)]);
}

// ---- 落雪音源（界面用） ----
static std::atomic<LxTask> g_lx_task{LxTask::None};
static std::atomic<bool> g_lx_check_running{false};
static std::atomic<unsigned> g_lx_check_generation{0};
// 只消费启动恢复、导入/重载和手动检测请求；完成或失败后都不自动重试。
static bool g_lx_check_requested = false, g_lx_check_reselect = false;
static std::string g_lx_check_note;
static std::string g_lx_check_file, g_lx_check_active_file; // 仅 UI 线程访问；任务捕获副本。
const std::string& source_check_status() { return g_lx_check_note; }
bool lx_source_check_busy() { return g_lx_check_requested || g_lx_check_running.load(); }
bool lx_source_checking(const std::string& file) {
    return (g_lx_check_requested && (g_lx_check_file.empty() || g_lx_check_file == file)) ||
        (g_lx_check_running.load() && (g_lx_check_active_file.empty() || g_lx_check_active_file == file));
}
void lx_check_source(const std::string& file) {
    if (lx_source_check_busy()) { toast("请等待本轮检测结束"); return; }
    g_lx_check_file = file; g_lx_check_requested = true; g_lx_check_reselect = false;
    ++g_lx_check_generation;
    g_lx_check_note = "等待检测所选音源，不检测其它脚本";
    request_frame();
}
void lx_move_source(const std::string& file, const std::string& target) {
    if (g_ui.settings.source_smart_switch || file == target) return;
    auto& engine = lx::Engine::instance();
    auto order = engine.manual_order();
    const auto key = [](const std::string& path) {
        auto name = platform::fs::u8path(path).filename().u8string();
#ifdef _WIN32
        name = music::text::lower_ascii(name);
#endif
        return name;
    };
    auto from = std::find(order.begin(), order.end(), key(file));
    auto to = std::find(order.begin(), order.end(), key(target));
    if (from == order.end() || to == order.end()) return;
    const auto destination = to - order.begin();
    const auto moved = *from; order.erase(from); order.insert(order.begin() + destination, moved);
    std::string error;
    if (!engine.set_manual_order(order, error)) { toast(error, 6000); return; }
    engine.choose_fixed_source(g_ui.settings.quality, true);
    cancel_preload(); request_frame();
}
void lx_check_sources(bool force) {
    post_ui([force] {
        g_lx_check_file.clear();
        g_lx_check_requested = true;
        g_lx_check_reselect = g_lx_check_reselect || force;
        ++g_lx_check_generation;
        g_lx_check_note = "等待本轮静默测速；完成后停止，不会定期重测";
    });
}
void set_source_smart_switch(bool enabled) {
    if (g_ui.settings.source_smart_switch == enabled) return;
    g_ui.settings.source_smart_switch = enabled;
    g_ui.config_dirty = true;
    if (!enabled) lx::Engine::instance().choose_fixed_source(g_ui.settings.quality, true);
    cancel_preload();
    request_frame();
}
std::string source_routing_status() {
    if (g_ui.settings.source_smart_switch) return "同平台优先选已验证、符合音质的音源，结合实际启动速度与近期稳定性排序";
    const auto fixed = lx::Engine::instance().fixed_source();
    if (fixed.file.empty()) return "拖动左侧手柄调整顺序；固定使用首个已加载音源，不自动换源";
    return "固定使用：" + fixed.name + "；拖动左侧手柄调整优先顺序，播放失败不换源";
}
static void maintain_source_checks() {
    auto& engine = lx::Engine::instance();
    if (!g_lx_check_requested || g_shutdown.load() || !g_ui.settings.lane_enable[0] ||
        g_lx_check_running.load() || engine.loading() || g_lx_task.load() != LxTask::None) return;
    g_lx_check_requested = false;
    const auto only_file = g_lx_check_file;
    g_lx_check_active_file = only_file;
    const bool reselect = g_lx_check_reselect;
    g_lx_check_reselect = false;
    const auto generation = g_lx_check_generation.load();
    const auto settings = g_ui.settings;
    const auto priority = source_order_platform();
    g_lx_check_running.store(true);
    g_lx_check_note = "正在进行一次静默测速（最多两个并行，不播放声音）";
    run_task([generation, settings, priority, reselect, only_file] {
        struct Done { ~Done() { g_lx_check_running.store(false); request_frame(); } } done;
        const auto cancelled = [generation] { return g_shutdown.load() || generation != g_lx_check_generation.load(); };
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
        net::CancelScope cancellation([&] { return cancelled() || std::chrono::steady_clock::now() >= deadline; });
        std::vector<music::Source> platforms{priority};
        for (const auto source : music::kPlatforms)
            if (source != priority && music::lx_platform_key(source)) platforms.push_back(source);
        int completed = 0, missing = 0;
        auto& engine = lx::Engine::instance();
        for (const auto source : platforms) {
            if (net::cancelled()) break;
            const auto* key = music::lx_platform_key(source);
            if (!key || !engine.supports(key, only_file)) continue;
            post_ui([generation, source] {
                if (generation == g_lx_check_generation.load()) g_lx_check_note =
                    std::string("本轮静默测速：") + music::source_name(source) + "（完成后停止）";
            });
            music::Variant sample;
            if (source == music::Source::Netease) {
                sample.source = source; sample.id = "347230"; sample.title = "海阔天空"; sample.artist = "Beyond"; sample.duration_ms = 326000;
            } else if (source == music::Source::QQ) {
                sample.source = source; sample.id = "0039MnYb0qxYhV"; sample.title = "晴天"; sample.artist = "周杰伦"; sample.duration_ms = 269000;
            } else {
                std::string error;
                const auto songs = music::search_platform(source, "海阔天空 Beyond", 3, 3000, error, settings);
                if (net::cancelled()) break;
                const auto found = std::find_if(songs.begin(), songs.end(), [source](const auto& song) {
                    return !song.id.empty() && ((source != music::Source::Kugou && source != music::Source::Migu) || !song.native_id.empty());
                });
                if (found == songs.end()) { ++missing; continue; }
                sample = *found;
            }
            const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
            if (remaining <= 0) break;
            struct AlternateSample { std::timed_mutex mutex; bool fetched = false; std::string info; };
            auto alternate = std::make_shared<AlternateSample>();
            lx::Engine::Check check{key, music::lx_music_info(sample, key)};
            // 仅首样本确定失败时反查另一首；同轮不同脚本共享结果，不增加常驻检测任务。
            check.alternate_info = [source, settings, primary_id = sample.id, alternate] {
                std::unique_lock<std::timed_mutex> lock(alternate->mutex, std::defer_lock);
                while (!lock.try_lock_for(std::chrono::milliseconds(20))) if (net::cancelled()) return std::string();
                if (alternate->fetched || net::cancelled()) return alternate->info;
                std::string error;
                const auto songs = music::search_platform(source, "十年 陈奕迅", 3, 2000, error, settings);
                for (const auto& song : songs) {
                    if (song.id.empty() || song.id == primary_id || ((source == music::Source::Kugou || source == music::Source::Migu) && song.native_id.empty())) continue;
                    const auto info = music::lx_music_info(song, music::lx_platform_key(source));
                    alternate->info = info; break;
                }
                if (!net::cancelled()) alternate->fetched = true;
                return alternate->info;
            };
            engine.check_sources({std::move(check)},
                [&] { return cancelled() || std::chrono::steady_clock::now() >= deadline; }, [] { request_frame(); }, settings.quality, int(std::min<long long>(8000, remaining)), only_file);
            ++completed;
        }
        {
            // 检测时间预算已耗尽时也回收临时对象；退出仍取消，忙碌脚本直接跳过。
            net::CancelScope maintenance([] { return g_shutdown.load(); });
            engine.collect_idle();
            if (!g_shutdown.load()) platform::release_unused_memory();
        }
        if (!cancelled()) post_ui([generation, completed, missing, reselect, only_file] {
            if (generation != g_lx_check_generation.load()) return;
            lx::Engine::instance().choose_fixed_source(g_ui.settings.quality, reselect);
            cancel_preload();
            g_lx_check_note = std::string(only_file.empty() ? "本轮测速结束" : "所选音源检测结束") + "，已检查 " + std::to_string(completed) + " 个平台；不会自动复测";
            if (missing) g_lx_check_note += "，" + std::to_string(missing) + " 个平台未取得样本";
            g_lx_check_note += "。未完成项可手动重新检测";
        });
    }, [generation] {
        if (generation != g_lx_check_generation.load()) return;
        g_lx_check_running.store(false);
        g_lx_check_note = "本轮测速失败，已停止；可手动重新检测";
    });
}
static void lx_source_task(LxTask kind, std::function<void()> action) {
    if (g_shutdown.load()) return;
    LxTask expected = LxTask::None;
    if (!g_lx_task.compare_exchange_strong(expected, kind)) { toast("音源任务正在进行，请稍候"); return; }
    run_task([action = std::move(action)] {
        struct Done {
            ~Done() { g_lx_task.store(LxTask::None); if (g_win) g_win->wake(); }
        } done;
        try {
            action();
            lx_check_sources();
            post_ui([] {
                if (music::discovery_source(g_ui.disc_site) == music::Source::Qishui &&
                    !g_disc_snap.err.empty()) disc_refresh(g_ui.disc_site);
            });
        }
        catch (const std::exception& error) { const auto message = std::string("音源操作失败：") + error.what(); post_ui([message] { toast(message, 6000); }); }
        catch (...) { post_ui([] { toast("音源操作失败，请重试", 6000); }); }
        if (!g_shutdown.load()) platform::release_unused_memory();
    }, [] { g_lx_task.store(LxTask::None); });
}


// 音源引擎是否正在后台加载（界面上显示"加载中"，而不是等锁卡住）
bool lx_sources_loading() { return lx::Engine::instance().loading(); }
music::Source source_order_platform() {
    if (g_snapshot.now_source >= 0 && g_snapshot.now_source < music::kSourceCount) {
        const auto source = music::Source(g_snapshot.now_source);
        if (music::lx_platform_key(source)) return source;
    }
    const auto source = music::discovery_source(g_ui.disc_site);
    return music::lx_platform_key(source) ? source : music::Source::Netease;
}

const std::vector<LxSourceView>& lx_source_status() {
    static std::vector<LxSourceView> cached;
    static unsigned cached_revision = ~0u;
    static unsigned cached_sub_revision = ~0u;
    static int cached_platform = -1, cached_quality = -1;
    static bool cached_smart = true;
    static unsigned long long cached_until = 0;
    const auto revision = lx::Engine::instance().revision();
    const auto sub_revision = lx::sub::Store::instance().revision();
    const auto platform = source_order_platform();
    const auto now = platform::ticks();
    if (revision == cached_revision && sub_revision == cached_sub_revision &&
        cached_platform == int(platform) && cached_quality == g_ui.settings.quality &&
        cached_smart == g_ui.settings.source_smart_switch && now < cached_until) return cached;
    cached_smart = g_ui.settings.source_smart_switch;
    cached_platform = int(platform); cached_quality = g_ui.settings.quality; cached_until = now + 60000;
    const auto order = lx::Engine::instance().selection_order(music::lx_platform_key(platform), g_ui.settings.quality);
    if (std::any_of(order.begin(), order.end(), [](const auto& item) { return item.availability == 2 || item.availability == 4 || item.reliability_cost > 0; })) cached_until = now + 1000;
    std::vector<LxSourceView> out;
    const auto errors = lx::Engine::instance().runtime_errors();
    const auto checks = lx::Engine::instance().health();
    const auto timings = lx::Engine::instance().timings();
    const auto subs_by_file = lx::sub::Store::instance().by_file_key();
    std::vector<music::Source> platforms;
    for (auto source : music::kPlatforms) if (music::lx_platform_key(source)) platforms.push_back(source);
    std::vector<std::vector<lx::Engine::Selection>> platform_orders(platforms.size());
    for (size_t i = 0; i < platforms.size(); ++i) {
        platform_orders[i] = lx::Engine::instance().selection_order(music::lx_platform_key(platforms[i]), g_ui.settings.quality);
        if (std::any_of(platform_orders[i].begin(), platform_orders[i].end(), [](const auto& item) { return item.availability == 2 || item.availability == 4 || item.reliability_cost > 0; })) cached_until = now + 1000;
    }
    for (const auto& info : lx::Engine::instance().script_infos()) {
        LxSourceView v;
        v.name = info.name; v.version = info.version; v.file = info.file; v.ok = true;
        const auto key = lx::Engine::canonical_file_key(info.file);
        const auto sub_it = subs_by_file.find(key);
        if (sub_it != subs_by_file.end()) {
            v.subscribed = true;
            v.subscription_id = sub_it->second.id;
            v.subscription_url = sub_it->second.url;
            v.subscription_status = sub_it->second.last_status;
            if (v.version.empty()) v.version = sub_it->second.version;
        }
        const auto error = errors.find(key);
        if (error != errors.end()) {
            for (const auto& item : error->second) {
                if (!v.error.empty()) v.error += "\n";
                std::string name = item.first;
                for (const auto& p : music::kPlatformInfo) if (p.lx_key && item.first == p.lx_key) { name = p.name; break; }
                v.error += name + " 最近一次取流失败（不代表整个音源失效）：" + item.second;
            }
        }
        v.platforms.resize(platforms.size());
        const auto health = checks.find(key);
        for (size_t i = 0; i < platforms.size(); ++i) {
            const auto source = platforms[i];
            const auto *platform_key = music::lx_platform_key(source);
            if (!platform_key)
                continue;
            const lx::Engine::Health* h = nullptr;
            if (health != checks.end()) {
                const auto found = health->second.find(platform_key);
                if (found != health->second.end()) h = &found->second;
            }
            if (!v.health.empty()) v.health += " · ";
            const auto label = std::string(music::source_name(source));
            auto& status = v.platforms[i];
            status.name = label;
            const auto& candidates = platform_orders[i];
            const auto selected = std::find_if(candidates.begin(), candidates.end(), [&](const auto& item) { return item.file == key; });
            status.state = selected == candidates.end() || selected->availability == 3 ? 4 :
                selected->availability == 4 ? 6 : selected->availability == 2 ? 3 :
                selected->availability == 0 ? 2 : h && (h->state == 1 || h->state == 5) ? h->state : 0;
            const bool cooldown_expired = h && h->state == 3 && now >= h->retry_at;
            status.status = status.state == 2 ? "可用" : status.state == 3 ? "样本冷却" : status.state == 4 ? "不支持" :
                status.state == 6 ? "冷却中" : status.state == 1 ? "检测中" : status.state == 5 ? "未完成" : cooldown_expired ? "待验证" : "未检测";
            status.detail = label + " · " + status.status;
            if (selected == candidates.end()) status.detail += "\n脚本未声明支持该平台取流";
            if (selected != candidates.end()) {
                if (selected->quality.empty()) status.detail += "\n未提供当前音质或更低音质";
                if (!selected->quality.empty()) status.detail += " · " + selected->quality;
                if (selected->latency_ms < 300001) status.detail += " · " + std::to_string(selected->latency_ms) + "ms" + (selected->estimated ? "（估算）" : selected->measured_start ? "（实际启动）" : "（样本）");
                if (selected->quality_loss) status.detail += " · 降档";
                if (selected->reliability_cost) status.detail += " · 近期不稳定";
            }
            const auto reason = cooldown_expired ? "之前两个样本失败；冷却已结束，可尝试播放或手动重新检测" : h ? h->reason : std::string();
            if (!reason.empty()) status.detail += "\n" + reason;
            v.health += label + " ";
            v.health += status.status;
            if (h && h->state == 2) {
                if (h->load_ms > 0) {
                    v.health += " " + std::to_string(h->load_ms) + "ms";
                }
            }
            if (!reason.empty()) {
                if (!v.error.empty()) v.error += "\n";
                v.error += label + " 样本：" + reason;
                if (h->state == 2) v.error += "；音质 " + h->quality + "；取址 " + std::to_string(h->resolve_ms) + "ms；取址与样本加载共 " + std::to_string(h->load_ms) + "ms";
            }
        }
        const auto metrics = timings.find(key);
        if (metrics != timings.end())
            for (const auto &platform_metrics : metrics->second)
                for (const auto &quality : platform_metrics.second) {
                    const auto &value = quality.second;
                    if (!value.samples && !value.failures)
                        continue;
                    std::string name = platform_metrics.first;
                    for (const auto &p : music::kPlatformInfo)
                        if (p.lx_key && platform_metrics.first == p.lx_key) {
                            name = p.name;
                            break;
                        }
                    if (!v.error.empty())
                        v.error += "\n";
                    v.error += name + " · " + quality.first + "：平滑取址 " + std::to_string(value.resolve_ms) + "ms";
                    if (value.load_ms)
                        v.error += "，样本加载 " + std::to_string(value.load_ms) + "ms";
                    if (value.ready_ms)
                        v.error += "，实际首段就绪 " + std::to_string(value.ready_ms) + "ms";
                    v.error += "，有效测速 " + std::to_string(value.samples) + " 次";
                    if (value.failures)
                        v.error += "，近期失败 " + std::to_string(value.failures) + " 次";
                }
        const auto rank = std::find_if(order.begin(), order.end(), [&](const auto& item) { return item.file == key; });
        v.health_rank = rank == order.end() ? 3 : rank->availability;
        v.latency_ms = rank == order.end() ? 300001 : rank->latency_ms;
        if (rank != order.end()) v.selection_position = int(rank - order.begin());
        out.push_back(std::move(v));
    }
    const auto fixed = lx::Engine::instance().fixed_source();
    const auto manual = lx::Engine::instance().manual_order();
    if (!g_ui.settings.source_smart_switch) for (auto& item : out) {
        auto file = platform::fs::u8path(item.file).filename().u8string();
#ifdef _WIN32
        file = music::text::lower_ascii(file);
#endif
        item.selection_position = int(std::find(manual.begin(), manual.end(), file) - manual.begin());
        if (file == fixed.file) { item.fixed = true; item.health = "固定使用 · " + item.health; }
    }
    std::stable_sort(out.begin(), out.end(), [&](const auto& a, const auto& b) {
        if (!g_ui.settings.source_smart_switch) return a.selection_position < b.selection_position;
        return std::tie(a.health_rank, a.selection_position, a.file) < std::tie(b.health_rank, b.selection_position, b.file);
    });
    const auto dir = lx::default_dir();
    for (const auto& f : lx::Engine::instance().failures()) {
        LxSourceView v;
        v.file = platform::join(dir, f.first);
        v.name = f.first;   // 失败时引擎只给文件名
        if (v.name.size() > 3 && v.name.compare(v.name.size() - 3, 3, ".js") == 0)
            v.name.erase(v.name.size() - 3);
        v.error = f.second;
        v.ok = false;
        out.push_back(std::move(v));
    }
    for (const auto& file : lx::Engine::instance().removed_files()) {
        LxSourceView v; v.name = file; v.file = platform::join(dir, file); v.removed = true;
        const auto sub_it = subs_by_file.find(lx::Engine::canonical_file_key(file));
        if (sub_it != subs_by_file.end()) {
            v.subscribed = true;
            v.subscription_id = sub_it->second.id;
            v.subscription_url = sub_it->second.url;
            v.subscription_status = sub_it->second.last_status;
        }
        v.error = "已从应用移除 · 源文件保留"; out.push_back(std::move(v));
    }
    cached = std::move(out); cached_revision = revision; cached_sub_revision = sub_revision;
    return cached;
}

void lx_reload_sources() {
    lx_source_task(LxTask::Reload, [] {
        const auto dir = lx::default_dir();
        const int n = lx::Engine::instance().load_dir(dir);
        post_ui([n] { toast(n < 0 ? lx::Engine::instance().preferences_error() :
            n > 0 ? ("已加载 " + std::to_string(n) + " 个音源") : "没有可用的音源脚本"); });
    });
}

// 从应用中移除；磁盘文件保留，重新导入该文件即可恢复。
void lx_remove_source(const std::string& file) {
    const std::string name = platform::fs::u8path(file).filename().u8string();
    run_task([file, name] {
        std::string error;
        const bool removed = lx::Engine::instance().remove_source(file, error);
        post_ui([removed, error, name] { toast(removed ? "已从应用移除 " + name + "，源文件保留，可重新导入" : error, 5000); });
    });
}
void lx_restore_source(const std::string& file) {
    lx_source_task(LxTask::Import, [file] {
        const auto name = platform::fs::u8path(file).filename().u8string();
        const int n = lx::Engine::instance().load_files(lx::default_dir(), {name});
        post_ui([n] { toast(n > 0 ? "音源已恢复，正在后台静默检测" : "恢复失败，请查看初始化原因"); });
    });
}

// 下载与脚本初始化分阶段显示；失败不覆盖本地文件，主动获取恢复成功下载的音源。
LxTask source_task() { return g_lx_task.load(); }
void request_frame() { if (g_host.wake) g_host.wake(); }
std::string g_lx_fetch_summary;
std::string g_lx_fetch_progress; // 仅在 UI 线程读写。
const std::string& source_fetch_progress() { return g_lx_fetch_progress; }
const std::string& source_fetch_summary() { return g_lx_fetch_summary; }
void lx_fetch_online_sources() {
    lx_source_task(LxTask::Fetch, [] {
        post_ui([] { g_lx_fetch_progress = "正在选择下载通路…"; });
        static const char* kSlugs[] = {"changqing", "feichangdao", "fish", "flower", "grass",
            "helloworld", "huanyin", "huibq", "hyw", "ikun", "jiexiang", "juhe", "lx", "qdy",
            "qingliang", "sixyin", "suyin", "xinghai", "xinglan", "yuningxi"};
        constexpr int kCount = int(sizeof(kSlugs) / sizeof(kSlugs[0]));
        constexpr int kProbeIndex = 7;
        static const char* kBases[] = {
            "https://raw.githubusercontent.com/",
            "https://gh-proxy.org/raw.githubusercontent.com/",
            "https://ghproxy.net/raw.githubusercontent.com/",
        };
        constexpr int kBaseCount = int(sizeof(kBases) / sizeof(kBases[0]));
        const auto dir = lx::default_dir();
        if (dir.empty()) throw std::runtime_error("无法访问用户音源目录");
        platform::fs::create_directories(platform::fs::u8path(dir));
        const auto started = std::chrono::steady_clock::now();
        const auto deadline = started + std::chrono::seconds(35);
        const auto valid = [](const net::Response& r) {
            const auto& body = r.body;
            const auto begin = body.find_first_not_of(" \t\r\n");
            if (!r.ok() || r.status != 200 || body.size() < 200 || begin == std::string::npos || body[begin] == '<') return false;
            return body.find("globalThis.lx") != std::string::npos ||
                body.find("lx.request") != std::string::npos || body.find("lx.on") != std::string::npos ||
                body.find("EVENT_NAMES") != std::string::npos || body.find("musicUrl") != std::string::npos;
        };
        const auto url = [&](int base, int file) {
            return std::string(kBases[base]) + "pdone/lx-music-source/main/" + kSlugs[file] + "/latest.js";
        };
        const auto parallel = [](int count, const auto& work) {
            std::vector<std::thread> threads;
            struct Join {
                std::vector<std::thread>& threads;
                ~Join() { for (auto& thread : threads) if (thread.joinable()) thread.join(); }
            } join{threads};
            for (int i = 0; i < count; ++i) threads.emplace_back(work, i);
        };

        // 三条通路同时获取同一个小脚本，首个有效响应获胜，其余请求取消；复用探测内容。
        std::atomic<int> winner{-1};
        std::vector<net::Response> probes(size_t(kBaseCount), net::Response{});
        parallel(kBaseCount, [&](int base) {
            try {
                net::CancelScope network([&] { return winner.load() >= 0 || g_shutdown.load(); });
                auto response = net::get(url(base, kProbeIndex), {"User-Agent: Aino-Player"}, 5000);
                if (!valid(response)) return;
                probes[size_t(base)] = std::move(response);
                int expected = -1;
                winner.compare_exchange_strong(expected, base);
            } catch (...) { /* 单条通路失败不影响其余通路。 */ }
        });
        if (g_shutdown.load()) return;
        // 六源合一有独立的发布地址，主仓库不可达时仍可单独获取。
        const bool mirrors_available = winner.load() >= 0;
        std::atomic<int> preferred{winner.load()};
        constexpr int total = kCount + 1;
        std::set<std::string> loaded;
        for (const auto& entry : lx::Engine::instance().entries())
            loaded.insert(platform::fs::u8path(entry.second).filename().u8string());
        std::atomic<int> next{0};
        int completed = 0, changed = 0, unchanged = 0, failed = 0;
        std::vector<std::string> refresh;
        std::string failed_names;
        std::mutex result_mutex;
        const auto fetch_one = [&](int file, bool& modified) {
            net::CancelScope network([&] {
                return g_shutdown.load() || std::chrono::steady_clock::now() >= deadline;
            });
            std::string body;
            if (file == kProbeIndex) body = std::move(probes[size_t(winner.load())].body);
            else {
                const int first = preferred.load();
                for (int attempt = 0; attempt < kBaseCount && !net::cancelled(); ++attempt) {
                    const int base = (first + attempt) % kBaseCount;
                    auto response = net::get(url(base, file), {"User-Agent: Aino-Player"}, 6000);
                    if (!valid(response)) continue;
                    body = std::move(response.body);
                    preferred.store(base);
                    break;
                }
            }
            if (body.empty() || net::cancelled()) return false;
            const auto dest = platform::join(dir, std::string("lx_") + kSlugs[file] + ".js");
            if (platform::file_size(dest) == static_cast<long long>(body.size())) {
                std::ifstream input(platform::fs::u8path(dest), std::ios::binary);
                const std::string old((std::istreambuf_iterator<char>(input)), {});
                if (input.is_open() && !input.bad() && old == body) return true;
            }
            const auto temporary = dest + ".download";
            auto* output = platform::fopen(temporary, "wb");
            if (!output) return false;
            const bool written = std::fwrite(body.data(), 1, body.size(), output) == body.size() && !std::ferror(output);
            const bool closed = std::fclose(output) == 0;
            const bool saved = written && closed && platform::replace_file(temporary, dest);
            if (!saved) { platform::remove(temporary); return false; }
            modified = true;
            return true;
        };
        const auto worker = [&](int) {
            for (;;) {
                const int file = next.fetch_add(1);
                if (file >= total || g_shutdown.load()) return;
                // 首个工作线程处理独立源，复用订阅校验与原子安装，不隐式开启订阅。
                const bool six = file == 0;
                const int index = file - 1;
                const std::string label = six ? "六源合一" : kSlugs[index];
                bool modified = false, ok = false;
                try {
                    if (six) {
                        net::CancelScope network([&] {
                            return g_shutdown.load() || std::chrono::steady_clock::now() >= deadline;
                        });
                        const auto outcome = lx::sub::pull_and_install(lx::sub::kSixSourceUrl, false, dir,
                            lx::Engine::instance(), lx::sub::Store::instance());
                        ok = outcome.kind != lx::sub::SyncOutcome::Kind::Failed;
                        modified = outcome.kind != lx::sub::SyncOutcome::Kind::Unchanged;
                    } else if (mirrors_available) {
                        ok = fetch_one(index, modified);
                    }
                } catch (...) { /* 保留原文件，纳入失败汇总。 */ }
                std::lock_guard<std::mutex> lock(result_mutex);
                if (ok) {
                    if (modified) ++changed; else ++unchanged;
                    if (!six) {
                        const auto name = "lx_" + label + ".js";
                        if (modified || !loaded.count(name)) refresh.push_back(name);
                    }
                } else {
                    ++failed;
                    if (six) failed_names = label + (failed_names.empty() ? "" : " " + failed_names);
                    else if (failed_names.size() < 120) failed_names += (failed_names.empty() ? "" : " ") + label;
                }
                const auto progress = "正在下载音源 " + std::to_string(++completed) + "/" + std::to_string(total) +
                    " · 更新 " + std::to_string(changed) + " · 未变 " + std::to_string(unchanged) + " · 失败 " + std::to_string(failed);
                post_ui([progress] { g_lx_fetch_progress = progress; });
            }
        };
        parallel(6, worker);
        if (g_shutdown.load()) return;
        const auto count = refresh.size();
        post_ui([count] { g_lx_fetch_progress = "下载完成，正在加载脚本（" + std::to_string(count) + " 个）…"; });
        // 主动在线获取与导入含义一致：恢复这次成功下载的文件。普通重载仍尊重移除记录。
        const int refreshed = refresh.empty() ? 0 : lx::Engine::instance().load_files(dir, refresh);
        const int available = int(lx::Engine::instance().entries().size());
        const auto failures = lx::Engine::instance().failures();
        int init_failed = 0;
        for (const auto& failure : failures)
            if (std::find(refresh.begin(), refresh.end(), failure.first) != refresh.end()) ++init_failed;
        const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started).count();
        post_ui([changed, unchanged, failed, failed_names, refreshed, available, init_failed, seconds] {
            g_lx_fetch_progress.clear();
            g_lx_fetch_summary = "在线获取：更新 " + std::to_string(changed) + " · 未变 " + std::to_string(unchanged);
            if (failed) g_lx_fetch_summary += " · 失败 " + std::to_string(failed) + "（" + failed_names + "），原文件保留";
            if (refreshed < 0) g_lx_fetch_summary += " · " + lx::Engine::instance().preferences_error();
            g_lx_fetch_summary += "；已加载 " + std::to_string(available) + " 个";
            if (init_failed) g_lx_fetch_summary += " · 初始化失败 " + std::to_string(init_failed) + "（查看原因）";
            g_lx_fetch_summary += " · " + std::to_string(seconds) + " 秒";
            toast(g_lx_fetch_summary, 9000);
        });
    });
}

void lx_import_source() {
    void* owner = g_host.native_window ? g_host.native_window() : nullptr;
    lx_source_task(LxTask::Import, [owner] {
        std::string error;
        // 多选：一次可以框选任意多个 .js，不用一个一个点
        const auto paths = platform::choose_js_files(owner, g_shutdown, error);
        if (!error.empty()) { post_ui([error] { toast(error); }); return; }
        if (paths.empty()) return;
        const auto dir = lx::default_dir();
        if (dir.empty()) throw std::runtime_error("无法访问用户音源目录");
        if (!platform::fs::exists(dir)) platform::fs::create_directories(dir);
        int copied = 0;
        std::vector<std::string> imported_files;
        std::string names;
        for (const auto& path : paths) {
            const auto name = platform::fs::u8path(path).filename().u8string();
            if (!lx::script_file(platform::fs::u8path(name))) continue;
            const auto dest = platform::join(dir, name);
            std::error_code ec;
            const bool already_in_directory = platform::fs::equivalent(
                platform::fs::u8path(path), platform::fs::u8path(dest), ec);
            ec.clear();
            if (!already_in_directory)
                platform::fs::copy_file(platform::fs::u8path(path), platform::fs::u8path(dest),
                                        platform::fs::copy_options::overwrite_existing, ec);
            if (ec) continue;
            ++copied;
            imported_files.push_back(name);
            if (names.size() < 60) names += (names.empty() ? "" : " ") + name;
        }
        // 只初始化本次导入的脚本，避免所有旧源重复联网。
        const int n = copied > 0 ? lx::Engine::instance().load_files(dir, std::move(imported_files)) : 0;
        post_ui([copied, names, n] {
            if (copied == 0) { toast("导入失败"); return; }
            if (n < 0) { toast(lx::Engine::instance().preferences_error()); return; }
            std::string msg = "已导入 " + std::to_string(copied) + " 个";
            if (copied > 1 || names.size() < 40) msg += "（" + names + "）";
            msg += "，其中可用 " + std::to_string(n) + " 个";
            toast(msg, 6000);
        });
    });
}

const std::vector<lx::sub::Subscription>& lx_source_subscriptions() {
    static std::vector<lx::sub::Subscription> cached;
    static unsigned cached_revision = ~0u;
    auto& store = lx::sub::Store::instance();
    store.load();
    const unsigned revision = store.revision();
    if (revision != cached_revision) {
        cached = store.list();
        cached_revision = revision;
    }
    return cached;
}

bool lx_subscriptions_auto_update() {
    return lx::sub::Store::instance().auto_update_on_start();
}

void lx_set_subscriptions_auto_update(bool enabled) {
    std::string error;
    if (!lx::sub::Store::instance().set_auto_update_on_start(enabled, error)) {
        toast(error.empty() ? "保存订阅设置失败" : error, 6000);
        return;
    }
    request_frame();
}

static void lx_run_subscriptions_batch(bool silent_if_empty, bool startup_mode) {
    auto& store = lx::sub::Store::instance();
    if (!store.load()) {
        const auto err = store.store_error();
        if (!startup_mode && !err.empty()) post_ui([err] { toast(err, 6000); });
        return;
    }
    auto list = store.list();
    if (startup_mode) {
        const auto removed = lx::Engine::instance().removed_files();
        list.erase(std::remove_if(list.begin(), list.end(), [&](const auto& item) {
            const auto key = lx::Engine::canonical_file_key(item.file);
            return !item.enabled || std::find(removed.begin(), removed.end(), key) != removed.end();
        }), list.end());
    }
    if (list.empty()) {
        if (!silent_if_empty) post_ui([] { toast("暂无已订阅音源，请先通过链接添加订阅"); });
        return;
    }
    const auto dir = lx::default_dir();
    if (dir.empty()) {
        if (!startup_mode) post_ui([] { toast("无法访问用户音源目录", 6000); });
        return;
    }
    const auto started = std::chrono::steady_clock::now();
    const auto deadline = started + std::chrono::seconds(45);
    const size_t total = list.size();
    std::atomic<size_t> next{0};
    std::mutex result_mutex;
    size_t completed = 0;
    int updated = 0, unchanged = 0, failed = 0;
    std::string failed_names;

    if (!startup_mode) {
        post_ui([total] { g_lx_fetch_progress = "正在更新订阅 0/" + std::to_string(total) + "…"; });
    }

    auto worker = [&] {
        net::CancelScope budget([&] {
            return g_shutdown.load() || std::chrono::steady_clock::now() >= deadline;
        });
        for (;;) {
            const size_t idx = next.fetch_add(1);
            if (idx >= total || g_shutdown.load()) return;
            const auto& sub = list[idx];
            lx::sub::SyncOutcome outcome;
            try {
                outcome = lx::sub::pull_and_install(sub.url, true, dir, lx::Engine::instance(), store, &sub);
            } catch (const std::exception& e) {
                outcome.kind = lx::sub::SyncOutcome::Kind::Failed;
                outcome.error = e.what();
            } catch (...) {
                outcome.kind = lx::sub::SyncOutcome::Kind::Failed;
                outcome.error = "更新异常";
            }
            std::lock_guard<std::mutex> lock(result_mutex);
            ++completed;
            if (outcome.kind == lx::sub::SyncOutcome::Kind::Updated || outcome.kind == lx::sub::SyncOutcome::Kind::Imported) {
                ++updated;
            } else if (outcome.kind == lx::sub::SyncOutcome::Kind::Unchanged) {
                ++unchanged;
            } else {
                ++failed;
                if (failed_names.size() < 120) {
                    failed_names += (failed_names.empty() ? "" : " ") + (sub.name.empty() ? sub.file : sub.name);
                }
            }
            if (!startup_mode) {
                const std::string progress = "正在更新订阅 " + std::to_string(completed) + "/" + std::to_string(total) +
                    " · 更新 " + std::to_string(updated) + " · 最新 " + std::to_string(unchanged) +
                    " · 失败 " + std::to_string(failed);
                post_ui([progress] { g_lx_fetch_progress = progress; });
            }
        }
    };

    {
        background::ThreadGroup pool;
        const size_t threads = std::min<size_t>(3, total);
        for (size_t i = 0; i < threads; ++i) pool.emplace_back(worker);
        pool.join();
    }
    if (g_shutdown.load()) return;
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started).count();
    post_ui([updated, unchanged, failed, failed_names, seconds, startup_mode] {
        if (!startup_mode) g_lx_fetch_progress.clear();
        std::string summary = "订阅更新：更新 " + std::to_string(updated) + " · 最新 " + std::to_string(unchanged);
        if (failed) summary += " · 失败 " + std::to_string(failed) + "（" + failed_names + "），已保留原脚本";
        summary += " · " + std::to_string(seconds) + " 秒";
        g_lx_fetch_summary = summary;
        if (!startup_mode || updated > 0 || failed > 0) toast(summary, 7000);
    });
}

void lx_import_source_url(const std::string& raw_url, bool subscribe) {
    std::string normalized, norm_err;
    if (!lx::sub::normalize_url(raw_url, normalized, norm_err)) {
        toast(norm_err, 5000);
        return;
    }
    lx_source_task(LxTask::Subscribe, [normalized, raw_url, subscribe] {
        post_ui([normalized] { g_lx_fetch_progress = "正在从链接拉取音源源码：" + normalized; });
        const auto dir = lx::default_dir();
        net::CancelScope budget([] { return g_shutdown.load(); });
        const auto outcome = lx::sub::pull_and_install(
            normalized, subscribe, dir, lx::Engine::instance(), lx::sub::Store::instance());
        if (g_shutdown.load()) return;
        post_ui([outcome, raw_url] {
            g_lx_fetch_progress.clear();
            if (outcome.kind == lx::sub::SyncOutcome::Kind::Failed) {
                g_lx_fetch_summary = "链接导入失败：" + outcome.error;
                toast(g_lx_fetch_summary, 7000);
                return;
            }
            if (g_ui.source_sub_url == raw_url) g_ui.source_sub_url.clear();
            g_lx_fetch_summary = outcome.message;
            toast(outcome.message, 6000);
        });
    });
}

void lx_update_subscription(const std::string& id) {
    lx::sub::Subscription target;
    if (!lx::sub::Store::instance().find_by_id(id, target)) {
        toast("未找到该订阅记录");
        return;
    }
    lx_source_task(LxTask::Subscribe, [target] {
        const std::string label = target.name.empty() ? target.file : target.name;
        post_ui([label] { g_lx_fetch_progress = "正在更新订阅：" + label + "…"; });
        const auto dir = lx::default_dir();
        net::CancelScope budget([] { return g_shutdown.load(); });
        const auto outcome = lx::sub::pull_and_install(
            target.url, true, dir, lx::Engine::instance(), lx::sub::Store::instance(), &target);
        if (g_shutdown.load()) return;
        post_ui([outcome, label] {
            g_lx_fetch_progress.clear();
            if (outcome.kind == lx::sub::SyncOutcome::Kind::Failed) {
                g_lx_fetch_summary = "更新订阅失败（" + label + "）：" + outcome.error;
                toast(g_lx_fetch_summary, 7000);
                return;
            }
            g_lx_fetch_summary = outcome.message;
            toast(outcome.message, 6000);
        });
    });
}

void lx_update_all_subscriptions(bool silent_if_empty) {
    if (lx_source_subscriptions().empty()) {
        if (!silent_if_empty) toast("暂无已订阅音源，请先通过链接添加订阅");
        return;
    }
    lx_source_task(LxTask::Subscribe, [silent_if_empty] {
        lx_run_subscriptions_batch(silent_if_empty, false);
    });
}

void lx_remove_subscription(const std::string& id) {
    run_task([id] {
        lx::sub::Subscription removed;
        std::string error;
        const bool ok = lx::sub::Store::instance().remove_by_id(id, &removed, error);
        post_ui([ok, removed, error] {
            if (!ok) { toast(error.empty() ? "取消订阅失败" : error, 5000); return; }
            const std::string label = removed.name.empty() ? removed.file : removed.name;
            toast("已取消订阅 " + label + "（本地脚本保留，如需停用请在音源列表移除）", 6000);
        });
    });
}

// =============================================================================
//  播放队列持久化
// =============================================================================
// 队列独立持久化；浏览歌单和执行在线搜索均不修改它，点播或加入队列才修改。
// 文件格式：每行一首，制表符分隔，字段全转义（标题里真出现过制表符）。
static std::string queue_path() {
    const auto dir = platform::config_dir();
    return dir.empty() ? std::string() : platform::join(dir, "queue.txt");
}

static bool g_queue_writable = true; // 损坏的旧文件在用户修改队列前保留。
static long long g_resume_on_start = 0, g_pending_seek = 0; // g_mu
static constexpr size_t kQueueFileLimit = 64u * 1024u * 1024u;

static bool queue_save() {
    static std::mutex file_mutex;
    std::lock_guard<std::mutex> file_lock(file_mutex);
    const std::string path = queue_path();
    if (path.empty()) return false;
    std::string current;
    long long position = 0;
    library::SharedTracks tracks;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_queue_writable) return false;
        current = g_as.now_uid;
        position = g_as.position_ms;
        tracks = g_as.tracks;
    }
    // JSON 编码和文件 I/O 都在播放锁外，避免长歌单阻挡界面和切歌。
    std::string encoded = "{\"version\":2,\"current\":" + library::quote(current) +
        ",\"position_ms\":" + std::to_string(position) + ",\"tracks\":[";
    bool first = true;
    for (const auto& track : std::as_const(tracks)) {
        if (track.variants.empty() || track.variants.size() > 12) return false;
        if (!first) encoded += ',';
        first = false;
        encoded += library::encode_track(track);
        if (encoded.size() > kQueueFileLimit - 2) return false;
    }
    encoded += "]}";
    const auto temporary = path + ".tmp";
    std::FILE* f = platform::fopen(temporary, "wb");
    if (!f) return false;
    const bool ok = std::fwrite(encoded.data(), 1, encoded.size(), f) == encoded.size() && !std::ferror(f);
    const bool closed = std::fclose(f) == 0;
    const bool saved = ok && closed && platform::replace_file(temporary, path);
    if (!saved) platform::remove(temporary);
    return saved;
}

// 队列改了（搜索覆盖 / 打开歌单 / 加队列 / 删除）就标脏，主循环里延时落盘，
// 避免一次批量操作写几十遍文件。
static std::atomic<bool> g_queue_dirty{false};
static std::atomic<int> g_queue_gen{0};
static std::mutex g_queue_writer_mutex;
static std::condition_variable g_queue_writer_changed;
static bool g_queue_writer_started = false; // g_queue_writer_mutex
// 单写入任务合并连续编辑；静止窗口不依赖新帧，退出时可立即唤醒。
static void queue_mark_dirty() {
    if (g_shutdown.load()) return;
    // 队列编辑即撤回已发布的下一曲；后台预加载结果仍可复用，重新按最新队列衔接。
    g_player.cancel_next(); g_gapless.key.clear();
    { std::lock_guard<std::mutex> lock(g_mu); g_queue_writable = true; }
    std::lock_guard<std::mutex> lock(g_queue_writer_mutex);
    ++g_queue_gen;
    g_queue_dirty.store(true);
    g_queue_writer_changed.notify_one();
    if (g_queue_writer_started) return;
    g_queue_writer_started = true;
    try {
    background::service([] {
        std::unique_lock<std::mutex> lock(g_queue_writer_mutex);
        while (!g_shutdown.load()) {
            g_queue_writer_changed.wait(lock, [] { return g_shutdown.load() || g_queue_dirty.load(); });
            if (g_shutdown.load()) break;
            const int revision = g_queue_gen.load();
            if (g_queue_writer_changed.wait_for(lock, std::chrono::milliseconds(1200), [revision] {
                return g_shutdown.load() || revision != g_queue_gen.load();
            })) continue;
            if (!g_queue_dirty.exchange(false)) continue;
            lock.unlock();
            try {
                if (!queue_save()) toast("播放队列保存失败，原文件已保留；请检查目录权限或队列是否超过 64 MiB", 7000);
            } catch (const std::exception& error) { background::report_error(error.what()); }
            catch (...) { background::report_error("Queue persistence failed"); }
            lock.lock();
        }
        g_queue_writer_started = false;
    });
    } catch (const std::exception& error) { g_queue_writer_started = false; toast(error.what(), 7000); }
}

static std::vector<std::string> split_tab(const std::string& line) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (true) {
        const size_t end = line.find('\t', pos);
        if (end == std::string::npos) {
            out.push_back(line.substr(pos));
            break;
        }
        out.push_back(line.substr(pos, end - pos));
        pos = end + 1;
    }
    return out;
}

static void queue_load() {
    const std::string path = queue_path();
    if (path.empty()) return;
    std::ifstream file(platform::fs::u8path(path), std::ios::binary);
    if (!file) return;
    const auto bytes = platform::file_size(path);
    auto corrupt = [] {
        { std::lock_guard<std::mutex> lock(g_mu); g_queue_writable = false; }
        toast("播放队列文件损坏或过大，已保留原文件", 7000);
    };
    if (bytes < 0 || bytes > static_cast<long long>(kQueueFileLimit)) { corrupt(); return; }
    const std::string text((std::istreambuf_iterator<char>(file)), {});
    std::vector<music::Track> tracks;
    std::string current;
    long long position = 0;
    const auto begin = text.find_first_not_of(" \t\r\n");
    if (begin != std::string::npos && text[begin] == '{') {
        js::Value root;
        if (!js::parse(text, root) || root["version"].integer() != 2 || !root["tracks"].is_array()) { corrupt(); return; }
        for (const auto& row : root["tracks"].array) {
            music::Track track;
            if (!library::decode_track(row, track) || track.variants.size() != row["variants"].size()) { corrupt(); return; }
            tracks.push_back(std::move(track));
        }
        current = root["current"].str();
        position = std::clamp(root["position_ms"].integer(), 0LL, 7LL * 24 * 3600 * 1000);
    } else {
    if (text.rfind("# aino queue v1", 0) != 0) { corrupt(); return; }
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const auto f8 = split_tab(line);
        if (f8.size() < 8) { corrupt(); return; }
        music::Variant v;
        v.source = music::Source(std::atoi(f8[0].c_str()));
        v.id = f8[1];
        v.native_id = f8[2];
        if (v.id.empty() || int(v.source) < 0 || int(v.source) > int(music::Source::Local)) { corrupt(); return; }
        music::Track t;
        t.title = f8[3];
        t.artist = f8[4];
        t.album = f8[5];
        t.duration_ms = std::atoi(f8[6].c_str());
        t.cover_url = f8[7];
        v.title = t.title;
        v.artist = t.artist;
        v.album = t.album;
        v.duration_ms = t.duration_ms;
        v.cover_url = t.cover_url;
        t.variants.push_back(v);
        t.chosen = 0;
        tracks.push_back(std::move(t));
    }
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_as.tracks = std::move(tracks);
        g_queue_writable = true;
        g_as.playing = -1;
        g_as.queue_cursor_known = false;
        g_as.ps = PlayState::Idle;
        g_as.now_uid.clear(); g_as.now_track = {};
        g_resume_on_start = 0; g_as.position_ms = 0;
        for (int i = 0; i < int(g_as.tracks.size()); ++i) if (track_uid(std::as_const(g_as.tracks)[size_t(i)]) == current) {
            const auto& track = std::as_const(g_as.tracks)[size_t(i)];
            g_as.playing = i; g_as.now_uid = current; g_as.now_track = track;
            g_as.queue_cursor_known = true;
            g_as.now_title = track.title; g_as.now_artist = track.artist; g_as.now_cover = track.cover_url;
            g_as.now_source = int(track.current().source); g_as.now_quality = "待续播";
            g_as.position_ms = position; g_resume_on_start = position;
            g_ui.pos_ms = float(position); g_ui.dur_ms = float(track.duration_ms);
            break;
        }
        g_as.reports.clear();
        ++g_as.results_version;
        g_as.elapsed_ms = 0;
        g_as.searching = false;
        ++g_as.tracks_version;
    }
}

// 清掉上一首的缓存文件：每首歌一个 track-<gen>.mp3，不清理的话临时目录会一直涨
static void cleanup_temp(int keep_gen) {
    std::unique_lock<std::shared_mutex> cache_write(g_play_cache_mutex, std::try_to_lock);
    if (!cache_write.owns_lock()) return;
    std::error_code ec;
    for (platform::fs::directory_iterator it(platform::fs::u8path(g_temp_dir), ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().u8string();
        if (name.rfind("track-", 0) != 0 || name.rfind("track-" + std::to_string(keep_gen) + ".", 0) == 0) continue;
        platform::remove(it->path().u8string());
    }
}

static void start_play_attempt(int index, bool keep_failures, PlaybackTrigger trigger = PlaybackTrigger::User,
                               const music::Track* restore = nullptr, bool initially_paused = false,
                               int forced_lane = -1, std::string forced_source = {}) {
    music::Track track;
    music::Settings st;
    int gen = 0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (restore) {
            track = *restore;
            const bool retained_cursor = g_as.queue_cursor_known && index == g_as.playing && track_uid(track) == g_as.now_uid;
            if (!retained_cursor && (index < 0 || index >= int(g_as.tracks.size()) ||
                track_uid(std::as_const(g_as.tracks)[size_t(index)]) != track_uid(track))) {
                index = -1;
                for (size_t i = 0; i < g_as.tracks.size(); ++i) if (track_uid(std::as_const(g_as.tracks)[i]) == track_uid(track)) { index = int(i); break; }
            }
        } else {
            if (index < 0 || index >= int(g_as.tracks.size())) return;
            track = std::as_const(g_as.tracks)[size_t(index)];
        }
        if (track.variants.empty()) return;
        g_radio.waiting = false;
        if (!keep_failures) g_failed_tracks.clear();
        if (forced_lane < 0 && (trigger == PlaybackTrigger::Resume || trigger == PlaybackTrigger::SystemPlay) &&
            track_uid(track) == g_as.now_uid) {
            forced_lane = g_as.forced_lane;
            forced_source = g_as.forced_source;
        }
        st = g_ui.settings;
        st.forced_lane = forced_lane;
        st.forced_source = std::move(forced_source);
        g_as.forced_lane = st.forced_lane;
        g_as.forced_source = st.forced_source;
        for (int i = 0; i < music::kSourceCount; ++i) st.enable[i] = (g_ui.src_mask >> i) & 1u;
        gen = ++g_as.gen; g_play_generation.store(gen);
        record_queue_transition_locked(g_as.playing, index, trigger);
        g_pending_seek = g_as.now_uid == track_uid(track) ? g_resume_on_start : 0;
        g_resume_on_start = 0;
        g_as.position_ms = g_pending_seek;
        g_as.recovery_attempts = 0; g_as.recovery_progress_ms = g_pending_seek;
        g_as.playing = index;
        g_as.queue_cursor_known = index >= 0 || (restore && g_as.queue_cursor_known);
        g_as.ps = PlayState::Resolving;
        g_as.stage = PlaybackStage::Resolving;
        g_as.error.clear(); g_as.route = track.current().source == music::Source::Local ? "本地文件：未请求在线音源" : "正在按平台与当前配置选源";
        g_as.buffer = 0.0f;
        g_as.now_uid = track_uid(track);
        if (g_ui.play_mode == PlayMode::Shuffle &&
            (g_shuffle_cursor < 0 || g_shuffle_history[size_t(g_shuffle_cursor)] != g_as.now_uid)) {
            g_shuffle_history.resize(size_t(g_shuffle_cursor + 1));
            if (g_shuffle_history.size() == 256) g_shuffle_history.erase(g_shuffle_history.begin());
            g_shuffle_history.push_back(g_as.now_uid);
            g_shuffle_cursor = int(g_shuffle_history.size()) - 1;
        }
        g_play_next.erase(std::remove(g_play_next.begin(), g_play_next.end(), g_as.now_uid), g_play_next.end());
        g_shuffle_remaining.erase(std::remove(g_shuffle_remaining.begin(), g_shuffle_remaining.end(), g_as.now_uid), g_shuffle_remaining.end());
        g_as.now_track = track;
        g_as.now_cover = track.cover_url;
        g_as.now_title = track.title;
        g_as.now_artist = track.artist;
        g_as.now_source = int(track.current().source);
        g_as.now_origin = g_as.now_source; g_as.now_lane = -1; g_as.now_engine.clear(); g_as.now_swapped = false;
        g_as.now_quality = "解析中";
        g_as.cached_bytes = 0;
        g_as.pending_path.clear(); g_pending_stream.reset(); g_active_stream_spec = {}; g_play_ready_paused = initially_paused;
    }
    g_ui.pos_ms = float(g_pending_seek);
    g_ui.dur_ms = float(track.duration_ms);
    g_player.close();  // 播放设备只由主线程操作。
    g_gapless = {};
    g_current_media = st.forced_lane < 0 ? take_preloaded(track, st) : nullptr;
    cleanup_temp(gen);
    request_lyrics(track);
    if (g_current_media && g_current_media->stream && g_pending_seek > 0) g_current_media.reset();
    if (g_current_media) {
        {
            std::lock_guard<std::mutex> lock(g_mu);
            const auto& resolved = g_current_media->resolved;
            g_as.now_lane = resolved.ok ? int(resolved.lane) : -1;
            g_as.now_engine = resolved.engine;
            g_as.route = resolved.ok ? "采用已就绪的预加载\n" : "本地完整音频预加载：未请求在线音源\n";
            if (resolved.load_timing) for (const auto& line : resolved.load_timing->route) g_as.route += line + "\n";
            g_as.now_origin = int(track.current().source);
            g_as.now_swapped = g_current_media->variant.source != track.current().source;
        }
        if (g_current_media->stream) finish_stream(g_win, g_current_media->variant, g_current_media->stream_spec, g_current_media->stream, gen, g_current_media->resolved.detail + " · 首段已预缓冲");
        else finish_play(g_win, g_current_media->variant, g_current_media->original, gen, false, g_current_media->playable);
        return;
    }
    run_task([=]() mutable { do_play(g_win, track, st, gen, true); }, [gen] { std::lock_guard<std::mutex> lock(g_mu); if (g_as.gen == gen) { g_as.ps = PlayState::Failed; g_track_failure_gen = gen; } }, true);
}

void start_play(int index) { start_play_attempt(index, false); }

void play_with_source(const music::Track& track, int lane, std::string source_file) {
    int index;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (track.variants.empty() || track_uid(track) != g_as.now_uid ||
            (lane != int(music::Lane::Builtin) && lane != int(music::Lane::JsSource)) ||
            (lane == int(music::Lane::JsSource) && source_file.empty())) return;
        index = g_as.playing;
    }
    start_play_attempt(index, false, PlaybackTrigger::User, &track, false, lane, std::move(source_file));
}

// 请求队列仅由 UI 线程持有；一次只扫描一批，标签读取始终留在后台。
struct LocalOpenRequest { std::vector<std::string> paths; unsigned serial; int play_generation; };
static std::deque<LocalOpenRequest> g_local_open_requests;
static unsigned g_local_open_serial = 0;
static void process_local_open() {
    if (g_local_open_requests.empty() || g_shutdown.load()) { g_ui.opening_local = false; return; }
    auto request = std::move(g_local_open_requests.front()); g_local_open_requests.pop_front();
    g_ui.opening_local = true;
    run_task([request = std::move(request)]() mutable {
        std::vector<music::Track> tracks;
        size_t skipped = 0, repeated = 0;
        bool limited = false;
        std::string error;
        std::unordered_set<std::string> seen;
        constexpr size_t limit = 10000;
        auto add = [&](const platform::fs::path& input, bool explicit_file) {
            if (tracks.size() >= limit) { limited = true; return; }
            std::error_code ec;
            auto file = platform::fs::canonical(input, ec);
            if (ec || !platform::fs::is_regular_file(file, ec) || ec) { ++skipped; return; }
            if (!library::local_audio_file(file)) { if (explicit_file) ++skipped; return; }
            if (!seen.insert(library::local_path_key(file)).second) { ++repeated; return; }
            if (platform::fs::file_size(file, ec) == 0 || ec) { ++skipped; return; }
            auto* check = platform::fopen(file.u8string(), "rb");
            if (!check) { ++skipped; return; }
            std::fclose(check);
            try { tracks.push_back(library::local_track(file)); }
            catch (const std::exception&) { ++skipped; }
        };
        for (const auto& value : request.paths) {
            if (g_shutdown.load() || limited) break;
            try {
                const auto decoded = platform::local_file_path(value);
                if (decoded.empty()) { ++skipped; continue; }
                const auto path = platform::fs::u8path(decoded);
                std::error_code ec;
                if (!platform::fs::is_directory(path, ec)) { add(path, true); continue; }
                // 每个文件夹内部按路径排序；跳过无权限目录及目录链接，避免循环遍历。
                std::vector<platform::fs::path> files;
                const auto options = platform::fs::directory_options::skip_permission_denied;
                for (platform::fs::recursive_directory_iterator it(path, options, ec), end; !ec && it != end; it.increment(ec)) {
                    if (g_shutdown.load()) return;
                    std::error_code entry_error;
                    if (!it->is_symlink(entry_error) && it->is_regular_file(entry_error) && !entry_error && library::local_audio_file(it->path())) {
                        files.push_back(it->path());
                        if (files.size() >= limit) { limited = true; break; }
                    }
                }
                if (ec) ++skipped;
                std::sort(files.begin(), files.end());
                for (const auto& file : files) { if (g_shutdown.load()) return; add(file, false); }
            } catch (const std::exception&) { ++skipped; error = "部分路径无法读取"; }
        }
        if (g_shutdown.load()) return;
        post_ui([serial = request.serial, generation = request.play_generation, tracks = std::move(tracks), skipped, repeated, limited, error]() mutable {
            int first = -1;
            size_t added = 0, duplicates = repeated;
            {
                std::lock_guard<std::mutex> lock(g_mu);
                std::unordered_map<std::string, int> existing;
                for (size_t i = 0; i < g_as.tracks.size(); ++i)
                    for (const auto& variant : std::as_const(g_as.tracks)[i].variants)
                        if (variant.source == music::Source::Local) existing.emplace(library::local_path_key(platform::fs::u8path(variant.id)), int(i));
                for (auto& track : tracks) {
                    const auto key = library::local_path_key(platform::fs::u8path(track.current().id));
                    const auto found = existing.find(key);
                    int index = found == existing.end() ? int(g_as.tracks.size()) : found->second;
                    if (found == existing.end()) { existing.emplace(key, index); g_as.tracks.push_back(std::move(track)); ++added; }
                    else ++duplicates;
                    if (first < 0) first = index;
                }
                if (added) ++g_as.tracks_version;
            }
            if (added) queue_mark_dirty();
            if (first >= 0) {
                g_ui.queue_open = true; g_ui.lyrics_open = false;
                // 后台扫描不能覆盖用户刚切换的歌曲；多批拖入只让最新一批自动起播。
                if (serial == g_local_open_serial && generation == g_play_generation.load()) {
                    g_resume_on_start = 0; start_play_attempt(first, false, PlaybackTrigger::LocalFiles);
                }
            }
            std::string message = first < 0 ? "没有可播放的本地音频" : "已加入 " + std::to_string(added) + " 首本地歌曲";
            if (duplicates) message += "，复用 / 忽略重复 " + std::to_string(duplicates) + " 首";
            if (skipped) message += "，跳过失效或不支持的文件 " + std::to_string(skipped) + " 项";
            if (limited) message += "（每批最多 10000 首，请分批打开）";
            if (!error.empty()) message += "，" + error;
            toast(message, 6000);
            process_local_open();
        });
    }, [] { g_ui.opening_local = false; process_local_open(); });
}
void open_local_files(std::vector<std::string> paths) {
    if (paths.empty() || g_shutdown.load()) return;
    if (g_local_open_requests.size() >= 8) { toast("正在处理多批本地文件，请稍候"); return; }
    if (paths.size() > 10000) { paths.resize(10000); toast("一次最多打开 10000 个文件或文件夹", 6000); }
    g_local_open_requests.push_back({std::move(paths), ++g_local_open_serial, g_play_generation.load()});
    if (!g_ui.opening_local) { toast("正在后台读取本地音乐…"); process_local_open(); }
}
void choose_local_audio() {
    if (g_folder_selecting || g_ui.choosing_local || g_shutdown.load()) return;
    g_folder_selecting = true; g_ui.choosing_local = true; g_folder_cancel.store(false);
    void* owner = g_host.native_window ? g_host.native_window() : nullptr;
    run_task([owner] {
        std::string error;
        auto paths = platform::choose_audio_files(owner, g_folder_cancel, error);
        post_ui([paths = std::move(paths), error]() mutable {
            g_folder_selecting = false; g_ui.choosing_local = false;
            if (!error.empty()) toast(error, 6000);
            if (!paths.empty()) open_local_files(std::move(paths));
        });
    }, [] { g_ui.choosing_local = false; g_folder_selecting = false; });
}
void configure_default_player() {
    if (g_ui.setting_default_player || g_shutdown.load()) return;
    g_ui.setting_default_player = true;
    run_task([] {
        std::string error;
        const bool ok = platform::set_default_music_player(error, [] { return g_shutdown.load(); });
        post_ui([ok, error] {
            g_ui.setting_default_player = false;
#ifdef _WIN32
            toast(ok ? "已打开系统默认应用，请选择 Aino Player 并设置音乐文件关联" : error, 8000);
#else
            toast(ok ? "已将 Aino Player 设为默认音乐播放器" : error, 8000);
#endif
        });
    }, [] { g_ui.setting_default_player = false; });
}

void toggle_pause() {
    PlayState ps;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ps = g_as.ps;
        if (ps == PlayState::Playing) g_as.ps = PlayState::Paused;
        else if (ps == PlayState::Paused) g_as.ps = PlayState::Playing;
        else if (ps == PlayState::Resolving || ps == PlayState::Buffering || ps == PlayState::Ready) {
            g_play_ready_paused = !g_play_ready_paused;
            return;
        }
    }
    if (ps == PlayState::Playing) g_player.pause();
    else if (ps == PlayState::Paused) {
        if (!g_player.play()) { std::lock_guard<std::mutex> lock(g_mu); g_as.ps = PlayState::Failed; g_as.error = g_player.error(); }
    }
    else {
        int index;
        { std::lock_guard<std::mutex> lock(g_mu); index = g_as.playing < 0 ? 0 : g_as.playing; }
        start_play_attempt(index, false, PlaybackTrigger::Resume);
    }
}

// 只选择索引，不触碰音频设备；UI 和自然结束共用边界规则。
static int next_queue_index(int delta, bool automatic, bool consume = true, const std::set<std::string>* excluded = nullptr,
                            PlaybackTrigger* trigger = nullptr) {
    std::lock_guard<std::mutex> lock(g_mu);
    const int count = int(g_as.tracks.size());
    if (!count) return -1;
    const auto allowed = [&](int i) {
        return !std::as_const(g_as.tracks)[size_t(i)].variants.empty() &&
            (!excluded || !excluded->count(track_uid(std::as_const(g_as.tracks)[size_t(i)])));
    };
    // 队列位置由起播和队列编辑维护；歌曲 ID 不能区分队列中重复出现的条目。
    // 当前条目被删除时，该位置指向前一项，下一首仍应接着原位置向后走。
    int cur = g_as.playing;
    const bool before_start = g_as.queue_cursor_known && cur == -1;
    if ((cur < 0 && !before_start) || cur >= count) {
        cur = -1;
        for (int i = 0; i < count; ++i)
            if (track_uid(std::as_const(g_as.tracks)[size_t(i)]) == g_as.now_uid) { cur = i; break; }
    }
    // 未开始播放可以从队首开始；已有曲目却丢失位置时不能把它当成全新队列重播。
    if (cur < 0 && !before_start && !g_as.now_uid.empty() && (automatic || excluded)) return -1;
    if (delta > 0) {
        for (auto it = g_play_next.begin(); it != g_play_next.end(); ++it) {
            const auto uid = *it;
            for (int i = 0; i < count; ++i)
                if (track_uid(std::as_const(g_as.tracks)[size_t(i)]) == uid && allowed(i)) {
                    if (consume) {
                        g_play_next.erase(g_play_next.begin(), std::next(it));
                        if (trigger) *trigger = PlaybackTrigger::PriorityNext;
                    }
                    return i;
                }
        }
        if (consume) g_play_next.clear();
    }
    if (g_ui.radio_active) {
        for (int next = cur < 0 ? 0 : cur + delta; next >= 0 && next < count; next += delta)
            if (allowed(next)) return next;
        return -1; // 电台等待新推荐，不循环旧队列。
    }
    if (automatic && g_ui.play_mode == PlayMode::RepeatOne && cur >= 0 && allowed(cur)) return cur;
    if (g_ui.play_mode == PlayMode::Shuffle) {
        if (delta < 0) {
            while (g_shuffle_cursor > 0) {
                const auto& uid = g_shuffle_history[size_t(--g_shuffle_cursor)];
                for (int i = 0; i < count; ++i) if (track_uid(std::as_const(g_as.tracks)[size_t(i)]) == uid && allowed(i)) return i;
            }
            return cur >= 0 && allowed(cur) ? cur : -1;
        }
        int cursor = g_shuffle_cursor;
        while (cursor + 1 < int(g_shuffle_history.size())) {
            const auto& uid = g_shuffle_history[size_t(++cursor)];
            for (int i = 0; i < count; ++i) if (track_uid(std::as_const(g_as.tracks)[size_t(i)]) == uid && allowed(i)) {
                if (consume) g_shuffle_cursor = cursor;
                return i;
            }
        }
        if (g_shuffle_version != g_as.tracks_version) {
            g_shuffle_remaining.clear(); g_shuffle_version = g_as.tracks_version;
        }
        if (excluded) g_shuffle_remaining.erase(std::remove_if(g_shuffle_remaining.begin(), g_shuffle_remaining.end(),
            [&](const auto& uid) { return excluded->count(uid) != 0; }), g_shuffle_remaining.end());
        if (g_shuffle_remaining.empty()) {
            for (int i = 0; i < count; ++i) if (i != cur && allowed(i)) g_shuffle_remaining.push_back(track_uid(std::as_const(g_as.tracks)[size_t(i)]));
            std::shuffle(g_shuffle_remaining.begin(), g_shuffle_remaining.end(), g_shuffle_random);
        }
        if (g_shuffle_remaining.empty()) return cur >= 0 && allowed(cur) ? cur : -1;
        const auto uid = g_shuffle_remaining.back();
        if (consume) g_shuffle_remaining.pop_back();
        for (int i = 0; i < count; ++i) if (track_uid(std::as_const(g_as.tracks)[size_t(i)]) == uid) return i;
    }
    int next = cur < 0 ? 0 : cur + delta;
    for (int tried = 0; tried < count; ++tried, next += delta) {
        if (next < 0) next = g_ui.play_mode == PlayMode::Sequential ? 0 : count - 1;
        if (next >= count) {
            if (g_ui.play_mode == PlayMode::Sequential) return -1;
            next = 0;
        }
        if (allowed(next)) return next;
    }
    return -1;
}
static void refresh_preload() {
    if (g_shutdown.load() || g_ui.sleep_after_track || g_snapshot.ps != PlayState::Playing) {
        if (g_snapshot.ps != PlayState::Paused) cancel_preload();
        return;
    }
    bool streaming;
    { std::lock_guard<std::mutex> lock(g_mu); streaming = !g_active_stream_spec.url.empty() || !g_active_stream_spec.local_path.empty(); }
    if (streaming && (g_player.buffering() || g_player.buffered_ms() < 500)) {
        cancel_preload(); g_preload_yield_until = platform::ticks() + 5000; return;
    }
    if (platform::ticks() < g_preload_yield_until || (streaming && (g_ui.dur_ms <= 0 || g_ui.dur_ms - g_ui.pos_ms > 15000))) { cancel_preload(); return; }
    if (streaming && g_player.buffered_ms() < 1500) return;
    const int next = next_queue_index(1, true, false);
    music::Track track;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (next >= 0 && next < int(g_as.tracks.size())) track = std::as_const(g_as.tracks)[size_t(next)];
        if (!track.variants.empty() && track_uid(track) == g_as.now_uid) track = {};
    }
    if (track.variants.empty()) { cancel_preload(); return; }
    if (track.current().source != music::Source::Local && (g_ui.dur_ms <= 0 || g_ui.dur_ms - g_ui.pos_ms > 15000)) { cancel_preload(); return; }
    auto settings = g_ui.settings;
    for (int i = 0; i < music::kSourceCount; ++i) settings.enable[i] = (g_ui.src_mask >> i) & 1u;
    request_preload(track, settings);
    if (g_ui.gapless) {
        std::shared_ptr<PreparedMedia> ready; std::string key;
        { std::lock_guard<std::mutex> lock(g_preload_mutex);
          if (g_preload_request) { ready = g_preload_ready; key = g_preload_request->key; } }
        if (ready && ready->stream && (ready->stream->failed() || ready->stream->cancelled())) { g_player.cancel_next(); g_gapless.key.clear(); return; }
        if (ready && key != g_gapless.key) {
            const auto token = ++g_gapless_serial;
            if (ready->stream ? g_player.queue_next_stream(ready->stream, token) : g_player.queue_next(ready->playable, token)) {
                int revision;
                { std::lock_guard<std::mutex> lock(g_mu); revision = g_as.tracks_version; }
                g_gapless = {std::move(ready), std::move(track), std::move(key), token, next, revision};
            }
        }
    }
}
static void adopt_gapless_transition() {
    uint64_t token = 0;
    if (!g_player.take_transition(&token)) return;
    if (!g_gapless.media || token != g_gapless.token) {
        g_player.close(); cancel_preload(); g_gapless = {};
        std::lock_guard<std::mutex> lock(g_mu);
        g_as.ps = PlayState::Failed; g_as.stage = PlaybackStage::Failed;
        g_as.error = "无缝衔接曲目标识不一致，已保留播放位置，请重试";
        return;
    }
    const int queued_index = g_gapless.index, queued_revision = g_gapless.revision;
    auto media = std::move(g_gapless.media);
    auto track = std::move(g_gapless.track); g_gapless = {};
    // 消费与预加载相同的队列选择；播放过程中队列被编辑时，以实际已响起的曲目为准。
    const int predicted = next_queue_index(1, true, false);
    bool same = false;
    { std::lock_guard<std::mutex> lock(g_mu);
      same = predicted >= 0 && predicted < int(g_as.tracks.size()) && track_uid(std::as_const(g_as.tracks)[size_t(predicted)]) == track_uid(track); }
    if (same) next_queue_index(1, true, true);
    cancel_preload();
    int gen;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        gen = ++g_as.gen; g_play_generation.store(gen);
        const int previous = g_as.playing;
        const bool original_position = queued_revision == g_as.tracks_version && queued_index >= 0 &&
            queued_index < int(g_as.tracks.size()) && track_uid(std::as_const(g_as.tracks)[size_t(queued_index)]) == track_uid(track);
        g_as.playing = original_position ? queued_index : same ? predicted : -1;
        for (size_t i = 0; g_as.playing < 0 && i < g_as.tracks.size(); ++i)
            if (track_uid(std::as_const(g_as.tracks)[i]) == track_uid(track)) { g_as.playing = int(i); break; }
        g_as.queue_cursor_known = g_as.playing >= 0;
        record_queue_transition_locked(previous, g_as.playing, PlaybackTrigger::Gapless);
        g_as.now_track = track; g_as.now_uid = track_uid(track); g_as.now_title = track.title;
        g_as.forced_lane = -1; g_as.forced_source.clear();
        g_as.now_artist = track.artist; g_as.now_cover = track.cover_url;
        g_as.now_lane = media->resolved.ok ? int(media->resolved.lane) : -1; g_as.now_engine = media->resolved.engine;
        g_as.now_origin = int(track.current().source); g_as.now_swapped = false;
        g_as.route = "采用已就绪的下一首预加载\n";
        if (media->resolved.load_timing) for (const auto& line : media->resolved.load_timing->route) g_as.route += line + "\n";
        g_as.position_ms = g_player.position_ms(); g_pending_seek = 0;
        g_as.recovery_attempts = 0; g_as.recovery_progress_ms = 0;
        g_active_stream_spec = media->stream ? media->stream_spec : audio::StreamSpec{}; g_pending_stream.reset(); g_play_ready_paused = false;
        if (g_ui.play_mode == PlayMode::Shuffle) {
            g_shuffle_history.resize(size_t(g_shuffle_cursor + 1));
            if (g_shuffle_history.size() == 256) g_shuffle_history.erase(g_shuffle_history.begin());
            g_shuffle_history.push_back(g_as.now_uid); g_shuffle_cursor = int(g_shuffle_history.size()) - 1;
        }
    }
    g_current_media = std::move(media);
    if (g_current_media->stream) {
        std::lock_guard<std::mutex> lock(g_mu);
        g_as.now_source = int(g_current_media->variant.source);
        g_as.now_short = "边下边播";
        g_as.now_quality = std::string(music::source_name(g_current_media->variant.source)) + " · " + g_current_media->resolved.detail + " · 首段预缓冲";
        g_as.error.clear(); g_as.buffer = 1;
    } else finish_play(g_win, g_current_media->variant, g_current_media->original, gen, false, g_current_media->playable);
    { std::lock_guard<std::mutex> lock(g_mu); g_as.ps = PlayState::Playing; g_as.pending_path.clear(); }
    playback_stage(gen, PlaybackStage::Playing);
    g_ui.pos_ms = float(g_player.position_ms()); g_ui.dur_ms = float(g_player.duration_ms());
    request_lyrics(track);
    queue_mark_dirty();
}
static void stop_playback() {
    stop_radio();
    {
        std::lock_guard<std::mutex> lock(g_mu);
        ++g_as.gen; g_play_generation.store(g_as.gen); // 拒绝仍在解析/缓冲的旧任务，避免定时停止后重新起播。
        g_as.ps = PlayState::Idle; g_as.stage = PlaybackStage::Idle; g_as.pending_path.clear(); g_as.error.clear();
        g_as.position_ms = 0; g_pending_seek = 0; g_resume_on_start = 0;
        g_pending_stream.reset(); g_active_stream_spec = {}; g_play_ready_paused = false;
    }
    g_failed_tracks.clear();
    g_player.close();
    g_player.release_device();
    cancel_preload(); g_current_media.reset(); g_gapless = {};
    g_ui.pos_ms = 0;
    g_ui.seek_to = -1;
}
void play_step(int delta, bool automatic) {
    auto trigger = automatic ? PlaybackTrigger::NaturalEnd : PlaybackTrigger::User;
    const int next = next_queue_index(delta, automatic, true, nullptr, &trigger);
    if (next >= 0) start_play_attempt(next, false, trigger);
    else if (delta > 0 && g_ui.radio_active) { g_radio.waiting = true; refill_radio(); }
    else if (automatic) stop_playback();
}
void set_play_mode(PlayMode mode) {
    if (int(mode) < 0 || int(mode) > 3) return;
    g_ui.play_mode = mode; g_ui.config_dirty = true;
    cancel_preload();
    { std::lock_guard<std::mutex> lock(g_mu);
      g_shuffle_remaining.clear(); g_shuffle_version = -1; g_shuffle_history.clear(); g_shuffle_cursor = -1; }
}
void set_sleep_timer(int minutes, bool after_track) {
    if (minutes < 0 || minutes > 24 * 60) return;
    if (after_track) {
        std::lock_guard<std::mutex> lock(g_mu);
        if (g_as.ps != PlayState::Playing && g_as.ps != PlayState::Paused && g_as.ps != PlayState::Resolving &&
            g_as.ps != PlayState::Buffering && g_as.ps != PlayState::Ready) { toast("请先播放一首歌曲"); return; }
    }
    g_ui.sleep_after_track = after_track;
    if (after_track) cancel_preload();
    g_ui.sleep_deadline = !after_track && minutes > 0 ? platform::ticks() + (unsigned long long)minutes * 60000 : 0;
    g_ui.sleep_remaining_seconds = after_track ? 0 : unsigned(minutes * 60);
    g_sleep_deadline.store(g_ui.sleep_deadline);
    toast(after_track ? "播完当前歌曲后停止" : minutes > 0 ? std::to_string(minutes) + " 分钟后停止播放" : "已取消定时停止");
}

void set_volume(float v) {
    g_ui.volume = std::min(100.0f, std::max(0.0f, v));
    g_player.set_volume(int(g_ui.volume));
    g_ui.config_dirty = true;
}
void set_normalization(bool enabled) {
    g_ui.normalize_volume = enabled; g_ui.config_dirty = true; g_player.set_normalization(enabled);
}
void set_gapless(bool enabled) {
    g_ui.gapless = enabled; g_ui.config_dirty = true;
    if (!enabled) { g_player.cancel_next(); g_gapless.key.clear(); }
}
void set_equalizer(audio::EqualizerSettings settings) {
    for (auto& value : settings.gains_db) value = std::clamp(value, -12, 12);
    settings.preamp_db = std::clamp(settings.preamp_db, -12, 12);
    g_ui.equalizer = settings; g_ui.config_dirty = true; g_player.set_equalizer(settings);
}
std::string playback_route() {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_as.route.empty() ? "本次播放尚无选源记录；说明只读取已有结果，不会触发联网测速。" : g_as.route + "\n以上仅为本次实际路由；不包含播放链接或登录凭据，未发起额外测速。";
}
std::string playback_diagnostics() {
    // 白名单输出；不复制任意异常文本，避免脚本错误夹带签名链接或账号资料。
    std::lock_guard<std::mutex> lock(g_mu);
    std::string result = std::string("Aino Player ") + kVersion + "\n";
#ifdef _WIN32
    result += "系统：Windows\n";
#elif defined(__ANDROID__)
    result += "系统：Android\n";
#else
    result += "系统：Linux\n";
#endif
    result += std::string("阶段：") + playback_stage_name(g_as.stage) + "\n";
    result += "平台：" + std::string(music::source_name(music::Source(g_as.now_source))) + "\n";
    result += "队列位置：" + std::to_string(g_as.playing + 1) + " / " + std::to_string(g_as.tracks.size()) +
        "\n播放模式：" + play_mode_name(g_ui.play_mode) + "\n";
    result += "播放位置：" + std::to_string(g_player.position_ms()) + " ms\n缓冲：" + std::to_string(g_player.buffered_ms()) + " ms\n";
    result += "连续恢复次数：" + std::to_string(g_as.recovery_attempts) + "\n";
    result += std::string("无缝播放：") + (g_ui.gapless ? "开启" : "关闭") + "\n响度均衡：" + (g_ui.normalize_volume ? "开启" : "关闭") + "\n";
    result += "\n最近播放阶段（相对毫秒 / 播放代次 / 平台 / 阶段 / 错误类别 / 队列位置）\n";
    const auto began = g_playback_events.empty() ? 0 : g_playback_events.front().at;
    for (const auto& event : g_playback_events)
        result += std::to_string(event.at - began) + " / " + std::to_string(event.generation) + " / " +
            music::source_name(music::Source(event.source)) + " / " + playback_stage_name(event.stage) + " / " + playback_failure_name(event.failure) + " / " +
            std::to_string(event.queue_index + 1) + "/" + std::to_string(event.queue_count) + "\n";
    result += "\n最近切歌（相对毫秒 / 播放代次 / 原因 / 原序号→新序号 / 队列长度 / 队列版本 / 当时模式；0 表示不在队列）\n";
    const auto first_transition = g_queue_transitions.empty() ? 0 : g_queue_transitions.front().at;
    for (const auto& event : g_queue_transitions)
        result += std::to_string(event.at - first_transition) + " / " + std::to_string(event.generation) + " / " +
            playback_trigger_name(event.trigger) + " / " + std::to_string(event.from + 1) + "→" + std::to_string(event.to + 1) + " / " +
            std::to_string(event.count) + " / " + std::to_string(event.revision) + " / " + play_mode_name(event.mode) + "\n";
    return result;
}

// 主线程每帧的"抄快照"
static void refresh_snapshot(Snapshot& snap) {
    std::lock_guard<std::mutex> lk(g_mu);
    static_cast<PlaybackState&>(snap) = static_cast<const PlaybackState&>(g_as);
    snap.searching = g_as.searching;
    snap.elapsed_ms = g_as.elapsed_ms;
    snap.pending_paused = g_play_ready_paused;
    snap.buffered_ms = g_player.buffered_ms();
    // 原地保留未变化的容器，版本相同时不再复制整个队列和搜索结果。
    if (snap.results_version != g_as.results_version) {
        snap.results = g_as.results;
        snap.reports = g_as.reports;
        snap.results_version = g_as.results_version;
    }
    if (snap.tracks_version != g_as.tracks_version) {
        snap.tracks = g_as.tracks;
        snap.tracks_version = g_as.tracks_version;
    }
}

// =============================================================================
//  资料库写入与操作
// =============================================================================

// 已发布的资料库只读；所有修改由一个写入任务合并、原子保存后发布。
static bool library_edit(std::function<void(library::Library&)> edit, std::function<void()> saved = {}, bool reset = false, std::string undo_label = {}, std::function<void()> failed = {}) {
    if ((!g_library_writable && !reset) || g_shutdown.load()) {
        toast("资料库加载失败，已保护原文件；请先修复或清除本地资料库", 7000); return false;
    }
    const auto preferences = portable_preferences();
    {
        std::lock_guard<std::mutex> lock(g_library_write_mutex);
        g_backup_preferences = preferences;
        g_library_edits.push_back({std::move(edit), std::move(saved), std::move(undo_label), g_library_epoch, std::move(failed)});
        if (g_library_writer) return true;
        g_library_writer = true;
        if (!g_library_durable) g_library_durable = g_library;
    }
    const auto path = library_path();
    try {
    background::service([path] {
        struct WriterDone { bool active = true; ~WriterDone() { if (!active) return; std::lock_guard<std::mutex> lock(g_library_write_mutex); g_library_writer = false; } } done;
        for (;;) {
            // 短时间内连续收藏只复制和落盘一批；退出仍会排空已接受的修改。
            platform::sleep_ms(80);
            std::deque<LibraryEdit> edits;
            std::shared_ptr<library::Library> base;
            std::string preferences;
            {
                std::lock_guard<std::mutex> lock(g_library_write_mutex);
                if (g_library_edits.empty()) { g_library_writer = false; done.active = false; return; }
                edits.swap(g_library_edits); base = g_library_durable; preferences = g_backup_preferences;
            }
            std::shared_ptr<library::Library> next;
            std::string error;
            bool ok = false;
            try {
                try { backup_library(*base, preferences); } catch (...) { toast("自动备份失败，继续保存资料库", 7000); }
                next = std::make_shared<library::Library>(*base);
                for (auto& action : edits) {
                    if (action.undo_label.empty()) { action.apply(*next); continue; }
                    const auto before = next->playlists;
                    const auto old_lyrics = action.undo_label == "恢复歌单备份" ? next->lyric_preferences : std::map<std::string, library::Library::LyricPreference>{};
                    action.apply(*next);
                    struct LyricDelta { std::string key; std::shared_ptr<library::Library::LyricPreference> before, after; };
                    auto lyrics = std::make_shared<std::vector<LyricDelta>>();
                    if (action.undo_label == "恢复歌单备份") {
                        std::set<std::string> ids; for (const auto& p : old_lyrics) ids.insert(p.first); for (const auto& p : next->lyric_preferences) ids.insert(p.first);
                        for (const auto& id : ids) {
                            const auto a = old_lyrics.find(id); const auto b = next->lyric_preferences.find(id);
                            if (a != old_lyrics.end() && b != next->lyric_preferences.end() && a->second == b->second) continue;
                            LyricDelta d; d.key = id;
                            if (a != old_lyrics.end()) d.before = std::make_shared<library::Library::LyricPreference>(a->second);
                            if (b != next->lyric_preferences.end()) d.after = std::make_shared<library::Library::LyricPreference>(b->second);
                            lyrics->push_back(std::move(d));
                        }
                    }
                    struct Delta { std::string key; std::shared_ptr<library::Playlist> before, after; };
                    auto deltas = std::make_shared<std::vector<Delta>>(); size_t cost = 0;
                    std::set<std::string> keys;
                    for (const auto& p : before) keys.insert(p.key);
                    for (const auto& p : next->playlists) keys.insert(p.key);
                    for (const auto& key : keys) {
                        const auto a = std::find_if(before.begin(), before.end(), [&](const auto& p) { return p.key == key; });
                        const auto b = std::find_if(next->playlists.begin(), next->playlists.end(), [&](const auto& p) { return p.key == key; });
                        if (a != before.end() && b != next->playlists.end() && a->tracks.shares_storage_with(b->tracks) && a->name == b->name && a->local_folder == b->local_folder && a->files == b->files && a->recursive == b->recursive && a->remote_id == b->remote_id && a->remote_owner == b->remote_owner && a->cover == b->cover) continue;
                        Delta delta; delta.key = key;
                        if (a != before.end()) delta.before = std::make_shared<library::Playlist>(*a);
                        if (b != next->playlists.end()) delta.after = std::make_shared<library::Playlist>(*b);
                        for (const auto& p : {delta.before, delta.after}) if (p) {
                            cost += track_storage_cost(p->tracks) + sizeof(library::Playlist) + p->key.capacity() + p->name.capacity() + p->remote_id.capacity() + p->remote_owner.capacity() + p->cover.capacity() + p->local_folder.capacity();
                            for (const auto& file : p->files) cost += file.first.capacity() + file.second.modified.capacity() + sizeof(file) + 4 * sizeof(void*);
                        }
                        if (cost > 8 * 1024 * 1024) { deltas->clear(); break; }
                        deltas->push_back(std::move(delta));
                    }
                    for (const auto& d : *lyrics) { cost += sizeof(d) + d.key.capacity(); for (const auto& p : {d.before, d.after}) if (p) cost += sizeof(*p) + p->path.capacity() + p->netease_id.capacity(); }
                    if (cost > 8 * 1024 * 1024) { deltas->clear(); lyrics->clear(); }
                    if (deltas->empty() && lyrics->empty()) {
                        if (cost > 8 * 1024 * 1024) { const auto saved = action.saved; action.saved = [saved] { g_undo.clear(); if (saved) saved(); }; }
                        continue;
                    }
                    const auto saved = action.saved;
                    action.saved = [saved, deltas, lyrics, cost, label = action.undo_label, epoch = action.epoch] {
                        if (epoch != g_library_epoch) return;
                        remember_undo(label, [deltas, lyrics, epoch] {
                            if (epoch != g_library_epoch) { finish_undo(true); toast("资料库已重置，旧操作不可撤销"); return; }
                            auto applied = std::make_shared<bool>(false);
                            const bool accepted = library_edit([deltas, lyrics, applied](auto& target) {
                                for (const auto& d : *lyrics) {
                                    const auto at = target.lyric_preferences.find(d.key);
                                    if (d.after ? at == target.lyric_preferences.end() || !(at->second == *d.after) : at != target.lyric_preferences.end()) return;
                                }
                                for (const auto& delta : *deltas) {
                                    const auto item = std::find_if(target.playlists.begin(), target.playlists.end(), [&](const auto& p) { return p.key == delta.key; });
                                    if (delta.after ? item == target.playlists.end() || !item->tracks.shares_storage_with(delta.after->tracks) || item->name != delta.after->name || item->local_folder != delta.after->local_folder || item->files != delta.after->files || item->recursive != delta.after->recursive || item->remote_id != delta.after->remote_id || item->remote_owner != delta.after->remote_owner || item->cover != delta.after->cover : item != target.playlists.end()) return;
                                }
                                for (const auto& delta : *deltas) {
                                    if (delta.before) {
                                        if (delta.key == "favorites") target.playlists.front() = *delta.before; else target.upsert(*delta.before);
                                    } else target.playlists.erase(std::remove_if(target.playlists.begin(), target.playlists.end(), [&](const auto& p) { return p.key == delta.key; }), target.playlists.end());
                                }
                                for (const auto& d : *lyrics) { if (d.before) target.lyric_preferences[d.key] = *d.before; else target.lyric_preferences.erase(d.key); }
                                *applied = true;
                            }, [applied] { finish_undo(true); toast(*applied ? "已撤销歌单操作" : "歌单已有新修改，已保留当前内容"); }, false, {}, [] { finish_undo(false); });
                            if (!accepted) finish_undo(false);
                        }, cost);
                        g_toast_undo_context = g_undo.empty() ? 0 : g_undo.back().id;
                        if (saved) saved();
                        g_toast_undo_context = 0;
                    };
                }
                ok = next->save(path, error);
            } catch (...) { error = "资料库保存失败，原文件保留，请重试"; }
            if (!ok) {
                std::fprintf(stderr, "Library save failed: %s\n", error.c_str());
                post_ui([error, edits = std::move(edits)] { for (const auto& action : edits) if (action.failed) action.failed(); toast(error, 8000); });
                continue;
            }
            { std::lock_guard<std::mutex> lock(g_library_write_mutex); g_library_durable = next; }
            try { backup_library(*next, preferences); } catch (...) { toast("自动备份失败，资料库已正常保存", 7000); }
            post_ui([next, edits = std::move(edits)]() mutable {
                g_library = next; ++g_library_revision;
                for (auto& action : edits) if (action.saved) action.saved();
            });
        }
    });
    } catch (const std::exception& error) {
        std::deque<LibraryEdit> rejected;
        { std::lock_guard<std::mutex> lock(g_library_write_mutex); g_library_writer = false; rejected.swap(g_library_edits); }
        for (const auto& action : rejected) if (action.failed) action.failed();
        toast(error.what(), 7000); return false;
    }
    return true;
}
void favorite_toggle(const music::Track& track) {
    if (track.variants.empty()) return;
    auto added = std::make_shared<bool>(false);
    library_edit([track, added](library::Library& next) { *added = next.toggle(track); },
        [title = track.title, added] { toast((*added ? "已收藏：" : "已取消收藏：") + title, 10000); }, false, "收藏操作");
}
void begin_playlist_add(std::vector<music::Track> tracks) {
    if (tracks.empty()) return;
    g_ui.playlist_add_tracks = std::move(tracks); g_ui.playlist_add_name.clear(); g_ui.playlist_add_key.clear(); g_ui.playlist_add_open = true;
}
void confirm_playlist_add() {
    const auto name = music::text::trim(g_ui.playlist_add_name);
    if (g_ui.playlist_add_key.empty() && (name.empty() || name.size() > 1024)) { toast("请填写新歌单名称，或选择已有歌单"); return; }
    const auto key = g_ui.playlist_add_key.empty() ? "local-added-" + std::to_string(wall_millis()) + "-" + std::to_string(++g_undo_serial) : g_ui.playlist_add_key;
    auto tracks = g_ui.playlist_add_tracks; auto counts = std::make_shared<std::pair<size_t, size_t>>(0, 0);
    const bool create = g_ui.playlist_add_key.empty();
    if (!library_edit([key, name, create, tracks = std::move(tracks), counts](auto& lib) {
        auto at = std::find_if(lib.playlists.begin(), lib.playlists.end(), [&](const auto& p) { return p.key == key; });
        if (at == lib.playlists.end()) { if (!create) throw std::runtime_error("目标歌单已被移除"); library::Playlist p; p.key = key; p.name = name; p.source = music::Source::Local; lib.playlists.push_back(std::move(p)); at = lib.playlists.end() - 1; }
        if (!at->local_folder.empty() || at->online()) throw std::runtime_error("请选择可编辑的本地歌单");
        library::FavoriteIndex ids(at->tracks);
        for (const auto& track : tracks) {
            if (track.variants.empty() || ids.contains(track)) { ++counts->second; continue; }
            if (at->tracks.size() >= 10000) throw std::runtime_error("目标歌单超过 10000 首，未保存本次修改");
            at->tracks.push_back(track); ids.add(track); ++counts->first;
        }
    }, [counts] { toast("已添加 " + std::to_string(counts->first) + " 首，跳过重复 " + std::to_string(counts->second) + " 首", 10000); }, false, "添加歌曲到歌单")) return;
    g_ui.playlist_add_open = false; g_ui.playlist_add_tracks.clear();
}
void batch_tracks(std::vector<music::Track> tracks, BatchAction action, std::string playlist_key) {
    if (tracks.empty()) { toast("请先选择歌曲"); return; }
    if (action == BatchAction::Favorite || action == BatchAction::RemovePlaylist) {
        library_edit([tracks = std::move(tracks), action, playlist_key](library::Library& next) {
            if (action == BatchAction::Favorite) {
                library::FavoriteIndex index(next.playlists.front().tracks);
                for (const auto& track : tracks) if (!track.variants.empty() && !index.contains(track)) {
                    next.playlists.front().tracks.push_back(track);
                    index.add(track);
                }
            } else {
                std::set<std::string> ids;
                for (const auto& track : tracks) ids.insert(track_uid(track));
                for (auto& playlist : next.playlists) if (playlist.key == playlist_key)
                    playlist.tracks.erase(std::remove_if(playlist.tracks.begin(), playlist.tracks.end(),
                        [&](const auto& track) { return ids.count(track_uid(track)) != 0; }), playlist.tracks.end());
            }
        }, [] { toast("批量修改已保存，原音乐文件保留", 10000); }, false, "批量歌单编辑");
    } else if (action == BatchAction::Download) {
        size_t online = 0;
        for (const auto& track : tracks) if (!track.variants.empty() && track.current().source != music::Source::Local) { start_download(track, g_ui.settings); ++online; }
        toast(online ? "已将所选在线歌曲加入下载任务，本地歌曲已跳过" : "所选歌曲已在本机，无需下载");
    } else {
        std::set<std::string> ids;
        for (const auto& track : tracks) ids.insert(track_uid(track));
        QueueEditState before;
        {
            std::lock_guard<std::mutex> lock(g_mu);
            before = queue_edit_state_locked();
            if (action == BatchAction::Enqueue) {
                std::set<std::string> existing;
                for (const auto& track : std::as_const(g_as.tracks)) for (const auto& v : track.variants) existing.insert(music::variant_uid(v));
                for (const auto& track : tracks) {
                    bool duplicate = track.variants.empty();
                    for (const auto& v : track.variants) duplicate |= existing.count(music::variant_uid(v)) != 0;
                    if (!duplicate) { g_as.tracks.push_back(track); for (const auto& v : track.variants) existing.insert(music::variant_uid(v)); }
                }
            } else {
                for (int i = int(g_as.tracks.size()) - 1; i >= 0; --i) if (ids.count(track_uid(std::as_const(g_as.tracks)[size_t(i)]))) {
                    g_as.tracks.erase(g_as.tracks.begin() + i);
                    if (g_as.playing >= i) { --g_as.playing; g_as.queue_cursor_known = true; }
                }
                g_play_next.erase(std::remove_if(g_play_next.begin(), g_play_next.end(), [&](const auto& id) { return ids.count(id) != 0; }), g_play_next.end());
            }
            ++g_as.tracks_version;
        }
        remember_queue_edit(std::move(before), "批量队列编辑");
        queue_mark_dirty(); undo_toast(action == BatchAction::Enqueue ? "已将所选歌曲加入队列" : "已从队列移除所选歌曲");
    }
}
void cancel_all_downloads() {
    std::vector<std::string> ids;
    { std::lock_guard<std::mutex> lock(g_dlm); for (const auto& row : g_dls) if (!row.second.done && !row.second.failed) ids.push_back(row.first); }
    for (const auto& uid : ids) cancel_download(uid);
}
void retry_download(const std::string& uid) {
    music::Track track;
    { std::lock_guard<std::mutex> lock(g_dlm); auto it = g_dls.find(uid); if (it == g_dls.end() || !it->second.failed || g_download_cancel.count(uid)) { toast("请等待原任务结束后重试"); return; } track = it->second.track; }
    start_download(std::move(track), g_ui.settings);
}
void retry_failed_downloads() {
    std::vector<std::string> ids;
    { std::lock_guard<std::mutex> lock(g_dlm); for (const auto& row : g_dls) if (row.second.failed && row.second.err != "已取消" && !g_download_cancel.count(row.first)) ids.push_back(row.first); }
    for (const auto& uid : ids) retry_download(uid);
}
void clear_finished_downloads() {
    std::lock_guard<std::mutex> lock(g_dlm);
    for (auto it = g_dls.begin(); it != g_dls.end();) {
        if ((it->second.done || it->second.failed) && !it->second.publishing && !g_download_cancel.count(it->first)) it = g_dls.erase(it); else ++it;
    }
    download_changed();
}
void reveal_download(const std::string& uid) {
    std::string path;
    { std::lock_guard<std::mutex> lock(g_dlm); auto it = g_dls.find(uid); if (it != g_dls.end()) path = it->second.path; }
    if (path.empty() || !platform::exists(path)) { toast("下载文件已移动或删除"); return; }
#ifdef __ANDROID__
    run_task([path] {
        std::string error;
        if (platform::android_export(path, error)) toast("已另存下载文件");
        else if (!error.empty()) toast(error);
    });
#else
    run_task([path] { platform::open_folder(platform::fs::u8path(path).parent_path().u8string()); });
#endif
}
void relocate_download(const std::string& uid) {
    DlItem item;
    { std::lock_guard<std::mutex> lock(g_dlm); const auto it = g_dls.find(uid); if (it == g_dls.end() || g_download_cancel.count(uid)) return; item = it->second; }
    auto* owner = g_host.native_window ? g_host.native_window() : nullptr;
    run_task([uid, item, owner] {
        std::string error; const auto paths = platform::choose_audio_files(owner, g_shutdown, error);
        if (paths.empty()) { if (!error.empty()) toast(error); return; }
        const auto path = paths.front(); const auto bytes = platform::file_size(path);
        if (bytes <= 0 || (item.bytes > 0 && bytes != item.bytes)) { toast("所选文件与原下载的大小不同，未修改关联", 7000); return; }
        post_ui([uid, item, path, bytes] {
            { std::lock_guard<std::mutex> lock(g_dlm); auto found = g_dls.find(uid); if (found == g_dls.end() || g_download_cancel.count(uid) || found->second.path != item.path) return;
              auto& saved = found->second; saved.path = path; saved.bytes = bytes; saved.done = true; saved.failed = saved.missing = saved.cancelled = false; saved.percent = 100; saved.err.clear();
              for (auto& row : g_downloaded_files) if (row.second.path == item.path) row.second.path = path;
              if (!item.preview && !item.source_key.empty() && (g_downloaded_files.count(item.source_key) || g_downloaded_files.size() < 10000))
                  g_downloaded_files[item.source_key] = {path, bytes, true};
              download_changed(); }
            { std::lock_guard<std::mutex> lock(g_mu);
              bool changed = false;
              for (const auto& track : std::as_const(g_as.tracks)) for (const auto& v : track.variants) if (v.source == music::Source::Local && v.id == item.path) changed = true;
              if (changed) { for (auto& track : g_as.tracks) for (auto& v : track.variants) if (v.source == music::Source::Local && v.id == item.path) v.id = path; ++g_as.tracks_version; }
            }
            queue_mark_dirty();
            library_edit([old = item.path, path](auto& lib) {
                for (auto& playlist : lib.playlists) for (auto& track : playlist.tracks) for (auto& v : track.variants)
                    if (v.source == music::Source::Local && v.id == old) v.id = path;
            }, [] { toast("已重新关联下载文件，并更新本地歌单"); });
        });
    });
}
static music::Track local_download_track(music::Track track, const std::string& path) {
    if (track.variants.empty()) return track;
    auto variant = track.current(); variant.source = music::Source::Local; variant.id = path;
    variant.native_id.clear(); variant.album_id.clear(); variant.album_audio_id.clear(); variant.artists.clear();
    track.variants = {std::move(variant)}; track.chosen = 0;
    return track;
}
void play_download(const std::string& uid, bool enqueue) {
    DlItem item;
    { std::lock_guard<std::mutex> lock(g_dlm); const auto found = g_dls.find(uid);
        if (found == g_dls.end() || !found->second.done || found->second.publishing)
            return;
        item = found->second;
    }
    if (item.path.empty() || !platform::exists(item.path)) { toast("下载文件已移动或删除，请重新下载"); return; }
    const auto track = local_download_track(item.track, item.path);
    queue_push(track);
    if (enqueue) { toast("已加入队列"); return; }
    int index = -1;
    { std::lock_guard<std::mutex> lock(g_mu); for (size_t i = 0; i < g_as.tracks.size(); ++i)
      if (library::same_track(std::as_const(g_as.tracks)[i], track)) { index = int(i); break; } }
    if (index >= 0) start_play(index);
}
static void add_download_to_library(const music::Track& track, const std::string& path, const std::string& key) {
    post_ui([track = local_download_track(track, path), key] {
        library_edit([track, key](auto& next) {
            for (auto& p : next.playlists) if (p.key == key) {
                if (!p.local_folder.empty() || p.online()) return;
                if (std::none_of(p.tracks.cbegin(), p.tracks.cend(), [&](const auto& old) { return library::same_track(old, track); })) p.tracks.push_back(track);
                return;
            }
            if (key == "downloads") { library::Playlist p; p.key = key; p.name = "已下载音乐"; p.source = music::Source::Local; p.tracks.push_back(track); next.upsert(std::move(p)); }
        }, {}, false, "添加下载到歌单");
    });
}
void save_download_playlist(const std::string& uid) {
    DlItem item;
    { std::lock_guard<std::mutex> lock(g_dlm); const auto found = g_dls.find(uid);
        if (found == g_dls.end() || !found->second.done || found->second.publishing)
            return;
        item = found->second;
    }
    if (!platform::exists(item.path)) { toast("下载文件已移动或删除"); return; }
    add_download_to_library(item.track, item.path, g_ui.download_playlist_key.empty() ? "downloads" : g_ui.download_playlist_key);
    toast("已提交添加到本地歌单");
}
void reveal_local_track(const music::Track& track) {
    if (track.variants.empty() || track.current().source != music::Source::Local) return;
    const auto path = track.current().id;
    run_task([path] {
        if (!platform::exists(path)) { toast("音乐文件已移动或删除：" + path, 6000); return; }
#ifdef __ANDROID__
        std::string error;
        if (platform::android_export(path, error)) toast("已另存音乐文件");
        else if (!error.empty()) toast(error);
#else
        if (!platform::open_folder(platform::fs::u8path(path).parent_path().u8string())) toast("无法打开音乐文件所在文件夹", 6000);
#endif
    });
}
void recent_play(size_t index) {
    if (index >= g_library->recent.size()) return;
    const auto track = g_library->recent[index];
    queue_push(track);
    int selected = -1;
    { std::lock_guard<std::mutex> lock(g_mu); for (size_t i = 0; i < g_as.tracks.size(); ++i) if (library::same_track(track, std::as_const(g_as.tracks)[i])) { selected = int(i); break; } }
    if (selected >= 0) start_play(selected);
}
void recent_clear() { library_edit([](auto& next) { next.recent.clear(); }, [] { toast("已清空最近播放"); }); }
int lyric_offset() {
    const auto it = g_library->lyric_preferences.find(g_snapshot.now_uid);
    return it == g_library->lyric_preferences.end() ? 0 : it->second.offset_ms;
}
void change_lyric_offset(int delta, bool reset) {
    const auto uid = g_snapshot.now_uid; if (uid.empty()) return;
    library_edit([uid, delta, reset](auto& next) {
        if (!next.lyric_preferences.count(uid) && next.lyric_preferences.size() >= 4096) return;
        auto& pref = next.lyric_preferences[uid]; pref.offset_ms = reset ? 0 : std::clamp(pref.offset_ms + delta, -60000, 60000);
    });
}
void use_local_lyrics(bool reset) {
    const auto uid = g_snapshot.now_uid; if (uid.empty()) { toast("请先播放一首歌"); return; }
    const auto path = reset ? std::string() : music::text::trim(g_ui.lyric_file_path);
    if (!reset && (path.empty() || path.size() > 8192 || !platform::exists(path))) { toast("请输入有效的 UTF-8 LRC 文件完整路径"); return; }
    library_edit([uid, path](auto& next) {
        if (!next.lyric_preferences.count(uid) && next.lyric_preferences.size() >= 4096) return;
        next.lyric_preferences[uid].path = path;
        if (path.empty()) next.lyric_preferences[uid].netease_id.clear();
    }, [uid] {
        { std::lock_guard<std::mutex> lock(g_lyr.m); if (g_lyr.for_uid == uid) { ++g_lyr.generation; g_lyr.doc.reset(); g_lyr.loading = false; } }
        if (g_snapshot.now_uid == uid) request_current_lyrics();
    });
}
void search_lyric_matches() {
    const auto uid = g_snapshot.now_uid;
    if (uid.empty() || (g_ui.lyric_match_loading && g_ui.lyric_match_uid == uid)) return;
    const auto query = music::text::trim(g_ui.lyric_match_query);
    const auto generation = ++g_lyric_match_generation;
    g_ui.lyric_match_uid = uid;
    g_ui.lyric_match_loading = false;
    g_ui.lyric_match_candidates.clear(); g_ui.lyric_match_scroll_to_top = true;
    if (query.empty()) { g_ui.lyric_match_error = "请输入歌名或歌手后搜索"; return; }
    g_ui.lyric_match_loading = true; g_ui.lyric_match_error.clear();
    const auto settings = g_ui.settings;
    run_task([uid, query, settings, generation] {
        net::CancelScope cancel([uid, generation] { std::lock_guard<std::mutex> lock(g_mu); return g_shutdown.load() || generation != g_lyric_match_generation.load() || g_as.now_uid != uid; });
        std::string error; auto candidates = music::search_netease(query, 20, 7000, error, settings);
        post_ui([uid, candidates = std::move(candidates), error, generation]() mutable {
            if (generation != g_lyric_match_generation.load()) return;
            g_ui.lyric_match_loading = false;
            if (g_ui.lyric_match_uid != uid || g_snapshot.now_uid != uid) return;
            g_ui.lyric_match_candidates = std::move(candidates);
            g_ui.lyric_match_error = error.empty() && g_ui.lyric_match_candidates.empty() ? "没有找到匹配版本，请调整歌名或歌手后重试" : error;
        });
    }, [generation] {
        if (generation == g_lyric_match_generation.load()) {
            g_ui.lyric_match_loading = false;
            g_ui.lyric_match_error = "搜索失败，请重试；完整原因见通知";
        }
    });
}
void select_lyric_match(const std::string& id) {
    const auto uid = g_snapshot.now_uid;
    if (uid.empty() || (!id.empty() && g_ui.lyric_match_uid != uid) || id.size() > 32 || id.find_first_not_of("0123456789") != std::string::npos) return;
    library_edit([uid, id](auto& next) {
        if (!next.lyric_preferences.count(uid) && next.lyric_preferences.size() >= 4096) return;
        auto& pref = next.lyric_preferences[uid]; pref.netease_id = id; pref.path.clear();
    }, [uid] { if (uid == g_snapshot.now_uid) request_current_lyrics(true); });
    g_ui.lyric_match_open = false; g_ui.lyric_match_candidates.clear();
}
void choose_local_lyrics() {
    if (g_lyric_selecting || g_snapshot.now_uid.empty()) return;
    g_lyric_selecting = true; g_lyric_cancel.store(false);
    const auto uid = g_snapshot.now_uid;
    auto* owner = g_host.native_window ? g_host.native_window() : nullptr;
    run_task([owner, uid] {
        std::string error;
        const auto path = platform::choose_music_folder(owner, g_lyric_cancel, error, false);
        post_ui([uid, path, error] {
            g_lyric_selecting = false;
            if (!error.empty()) toast(error);
            if (!path.empty() && g_snapshot.now_uid == uid) { g_ui.lyric_file_path = path; use_local_lyrics(false); }
        });
    }, [] { g_lyric_selecting = false; });
}
void media_action(const platform::MediaEvent& event) {
    adopt_gapless_transition();
    static int suspended_generation = -1;
    static bool resume_suspended = false;
    PlayState state;
    {
        std::lock_guard<std::mutex> lock(g_mu); state = g_as.ps;
        if (state == PlayState::Buffering || state == PlayState::Resolving || state == PlayState::Ready) {
            if (event.action == platform::MediaAction::Pause) { g_play_ready_paused = true; return; }
            if (event.action == platform::MediaAction::Play) { g_play_ready_paused = false; return; }
            if (event.action == platform::MediaAction::Toggle) { g_play_ready_paused = !g_play_ready_paused; return; }
        }
    }
    switch (event.action) {
        case platform::MediaAction::ToggleLyrics: set_floating_lyrics_enabled(!g_ui.lyric_overlay.enabled); break;
        case platform::MediaAction::ShortcutError: g_ui.shortcut_error = event.track; g_ui.shortcut_status.clear(); toast(event.track, 7000); break;
        case platform::MediaAction::ShortcutStatus: g_ui.shortcut_status = event.track; g_ui.shortcut_error.clear(); break;
        case platform::MediaAction::Suspend: {
            std::lock_guard<std::mutex> lock(g_mu);
            resume_suspended = g_ui.pause_on_suspend && (state == PlayState::Playing || ((state == PlayState::Resolving || state == PlayState::Buffering || state == PlayState::Ready) && !g_play_ready_paused));
            suspended_generation = g_as.gen;
            if (resume_suspended) { g_player.pause(false); if (state == PlayState::Playing) g_as.ps = PlayState::Paused; else g_play_ready_paused = true; }
            break;
        }
        case platform::MediaAction::ResumeSystem: {
            bool resume;
            { std::lock_guard<std::mutex> lock(g_mu); resume = resume_suspended && g_ui.resume_after_suspend && suspended_generation == g_as.gen;
              if (resume && (state == PlayState::Resolving || state == PlayState::Buffering || state == PlayState::Ready)) { g_play_ready_paused = false; resume = false; } }
            resume_suspended = false;
            if (resume && state == PlayState::Paused) toggle_pause();
            break;
        }
        case platform::MediaAction::Toggle: toggle_pause(); break;
        case platform::MediaAction::Play:
            if (state == PlayState::Paused) toggle_pause();
            else if (state != PlayState::Playing && state != PlayState::Resolving && state != PlayState::Buffering) {
                if (g_snapshot.playing >= 0) start_play_attempt(g_snapshot.playing, false, PlaybackTrigger::SystemPlay);
                else if (!g_snapshot.tracks.empty()) start_play_attempt(0, false, PlaybackTrigger::SystemPlay);
            }
            break;
        case platform::MediaAction::Pause: if (state == PlayState::Playing) toggle_pause(); break;
        case platform::MediaAction::Stop: stop_playback(); break;
        case platform::MediaAction::Next: play_step(1); break;
        case platform::MediaAction::Previous: play_step(-1); break;
        case platform::MediaAction::Volume: set_volume(float(std::clamp(event.value, 0LL, 100LL))); break;
        case platform::MediaAction::SeekAbsolute:
            if (event.track.empty() || event.track == g_snapshot.now_uid) seek_playback(int(std::clamp(event.value, 0LL, 2147483647LL)));
            break;
        case platform::MediaAction::SeekRelative: seek_playback(int(std::clamp(static_cast<long long>(g_ui.pos_ms) + event.value, 0LL, 2147483647LL))); break;
        case platform::MediaAction::Shuffle:
            if (event.value) set_play_mode(PlayMode::Shuffle);
            else if (g_ui.play_mode == PlayMode::Shuffle) set_play_mode(PlayMode::Sequential);
            break;
        case platform::MediaAction::Loop: set_play_mode(event.value == 2 ? PlayMode::RepeatOne : event.value == 1 ? PlayMode::RepeatAll : PlayMode::Sequential); break;
        default: break;
    }
}
void resolve_window_close(bool to_tray) {
    if (to_tray && (!g_ui.tray_enabled || !g_ui.tray_available || !g_host.hide || !g_host.hide())) {
        toast("系统托盘不可用，窗口已保留"); return;
    }
    if (g_ui.close_remember) { g_ui.close_behavior = to_tray ? 1 : 2; g_ui.config_dirty = true; }
    g_ui.close_dialog = false;
    if (!to_tray && g_host.close) g_host.close();
}
void refresh_output_devices() {
    if (g_ui.device_loading) return;
    g_ui.device_loading = true;
    run_task([] {
        std::string error; auto devices = audio::output_devices(error);
        post_ui([devices = std::move(devices), error] { g_ui.output_devices = devices; g_ui.device_error = error; g_ui.device_loading = false; });
    }, [] { g_ui.device_loading = false; });
}
void select_output_device(const std::string& id) {
    music::Track track; bool paused, active; int index; long long position;
    int forced_lane; std::string forced_source;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        track = g_as.now_track; const auto state = g_as.ps; index = g_as.playing;
        forced_lane = g_as.forced_lane; forced_source = g_as.forced_source;
        active = state == PlayState::Playing || state == PlayState::Paused || state == PlayState::Buffering || state == PlayState::Resolving || state == PlayState::Ready;
        paused = state == PlayState::Paused || ((state == PlayState::Buffering || state == PlayState::Resolving || state == PlayState::Ready) && g_play_ready_paused);
        position = (state == PlayState::Playing || state == PlayState::Paused) ? g_player.position_ms() : g_as.position_ms;
    }
    g_ui.device_error.clear();
    g_player.set_device(id); g_ui.output_device = id; g_ui.config_dirty = true;
    if (!track.variants.empty() && active) {
        { std::lock_guard<std::mutex> lock(g_mu); g_resume_on_start = position; }
        start_play_attempt(index, false, PlaybackTrigger::DeviceRestore, &track, paused, forced_lane, std::move(forced_source));
    }
}
void playlist_filter_rows() {
    auto& view = g_playlist_view;
    view.rows.clear();
    view.album_rows.clear();
    if (view.catalog_open) {
        const auto filter = music::text::lower_ascii(music::text::trim(g_ui.playlist_filter));
        for (int i = 0; i < int(view.albums.size()); ++i) {
            const auto& album = view.albums[size_t(i)];
            if (filter.empty() || music::text::lower_ascii(album.name + " " + album.subtitle).find(filter) != std::string::npos)
                view.album_rows.push_back(i);
        }
        if (g_ui.playlist_sort == 1) std::stable_sort(view.album_rows.begin(), view.album_rows.end(),
            [&](int a, int b) { return view.albums[size_t(a)].name < view.albums[size_t(b)].name; });
    }
    const auto needle = music::text::normalize_title(g_ui.playlist_filter);
    for (int i = 0; i < int(view.playlist.tracks.size()); ++i) {
        const auto& t = view.playlist.tracks[size_t(i)];
        if (needle.empty() || music::text::normalize_title(t.title + " " + t.artist + " " + t.album).find(needle) != std::string::npos) view.rows.push_back(i);
    }
    if (g_ui.playlist_sort) std::stable_sort(view.rows.begin(), view.rows.end(), [&](int a, int b) {
        const auto& x = view.playlist.tracks[size_t(a)]; const auto& y = view.playlist.tracks[size_t(b)];
        if (g_ui.playlist_sort == 1) return x.title < y.title;
        if (g_ui.playlist_sort == 2) return x.artist == y.artist ? x.title < y.title : x.artist < y.artist;
        if (g_ui.playlist_sort == 3) return x.album == y.album ? x.title < y.title : x.album < y.album;
        return x.duration_ms < y.duration_ms;
    });
}
void playlist_rename_local() {
    const auto name = music::text::trim(g_ui.playlist_rename);
    if (!g_playlist_view.saved || name.empty() || name.size() > 1024) { toast("请输入有效的歌单名称"); return; }
    const auto key = g_playlist_view.playlist.key;
    library_edit([key, name](library::Library& next) { for (auto& p : next.playlists) if (p.key == key) p.name = name; }, [] { toast("歌单已重命名", 10000); }, false, "歌单重命名");
}

void library_export(bool playlist_only, bool overwrite) {
#ifdef __ANDROID__
    const auto path = platform::join(g_temp_dir, playlist_only ? "aino-playlist.json" : "aino-backup.json");
    overwrite = true;
#else
    const auto path = music::text::trim(g_ui.library_transfer_path);
#endif
    if (path.empty()) { toast("请先填写导出文件路径（JSON）"); return; }
    std::error_code path_error; const bool same_library = platform::fs::equivalent(platform::fs::u8path(path), platform::fs::u8path(library_path()), path_error);
    if (same_library || platform::fs::u8path(path).lexically_normal() == platform::fs::u8path(library_path()).lexically_normal() || (!overwrite && platform::exists(path))) { toast("请选择一个尚不存在的备份文件，避免覆盖原数据"); return; }
    const auto snapshot = g_library;
    const auto selected = playlist_only ? g_playlist_view.playlist.key : std::string();
    const auto preferences = portable_preferences();
    run_task([snapshot, selected, path, preferences, overwrite] {
        library::Library backup;
        if (selected.empty()) backup = *snapshot;
        else for (const auto& p : snapshot->playlists) if (p.key == selected) {
            if (p.key == "favorites") backup.playlists.front() = p; else backup.upsert(p);
        }
        std::string error;
        static std::atomic<unsigned long long> serial{0};
        const auto temporary = path + ".aino-" + std::to_string(platform::process_id()) + "-" + std::to_string(++serial) + ".tmp";
        bool ok;
        if (library::m3u_path(path)) {
            library::Playlist local;
            if (!selected.empty()) {
                for (const auto& playlist : backup.playlists) if (playlist.key == selected) local = playlist;
            } else {
                std::set<std::string> seen;
                for (const auto& playlist : backup.playlists) for (const auto& track : playlist.tracks)
                    if (!track.variants.empty() && seen.insert(track_uid(track)).second) local.tracks.push_back(track);
            }
            ok = library::write_m3u(local, temporary, error);
        } else ok = backup.save(temporary, error, preferences);
        if (ok && !(overwrite ? platform::replace_file(temporary, path) : platform::move_file_no_replace(temporary, path))) { ok = false; error = "备份目标已存在或无法写入，原文件保留"; }
        platform::remove(temporary);
#ifdef __ANDROID__
        if (ok) ok = platform::android_export(path, error);
        platform::remove(path);
        if (ok || !error.empty()) post_ui([ok, error] { toast(ok ? "已导出备份" : error, 7000); });
#else
        post_ui([ok, path, error] { toast(ok ? "已导出：" + path : error, 7000); });
#endif
    });
}
static std::shared_ptr<library::Library> g_restore_library;
static js::Value g_restore_preferences;
static unsigned g_restore_epoch = 0;
static void restore_preferences(const js::Value& prefs, bool settings, bool eq, bool sources, bool include_cookies = false) {
    if (!prefs.is_object()) return;
    if (settings) {
        const auto flag = [&](const char* key, bool& target) { if (prefs[key].type == js::Type::Bool) target = prefs[key].boolean; };
        flag("dark", g_ui.dark); flag("gapless", g_ui.gapless); flag("normalize", g_ui.normalize_volume);
        flag("tray_enabled", g_ui.tray_enabled); flag("auto_backup", g_ui.auto_backup);
        flag("watch_folders", g_ui.watch_folders);
        flag("embed_cover", g_ui.settings.embed_cover); flag("embed_lyrics", g_ui.settings.embed_lyrics);
        flag("lane_enable_0", g_ui.settings.lane_enable[0]); flag("lane_enable_1", g_ui.settings.lane_enable[1]);
        if (!g_ui.settings.lane_enable[0] && !g_ui.settings.lane_enable[1]) g_ui.settings.lane_enable[1] = true;
        flag("overlay_enabled", g_ui.lyric_overlay.enabled); flag("overlay_double", g_ui.lyric_overlay.double_line);
        flag("overlay_translation", g_ui.lyric_overlay.translation); flag("overlay_topmost", g_ui.lyric_overlay.topmost);
        flag("overlay_karaoke", g_ui.lyric_overlay.karaoke); flag("overlay_locked", g_ui.lyric_overlay.locked);
        const auto number = [&](const char* key, int& target, int low, int high) {
            if (prefs[key].type == js::Type::Number && std::isfinite(prefs[key].number)) target = int(std::clamp(prefs[key].number, double(low), double(high)));
        };
        number("close_behavior", g_ui.close_behavior, 0, 2);
        number("lane_pref", g_ui.settings.lane_pref, 0, 1);
        number("ui_font_percent", g_ui.ui_font_percent, 100, 130);
        g_ui.ui_font_percent = g_ui.ui_font_percent >= 123 ? 130 : g_ui.ui_font_percent >= 108 ? 115 : 100;
        if (prefs["src_mask"].type == js::Type::Number && std::isfinite(prefs["src_mask"].number)) {
            uint32_t allowed = 0;
            for (music::Source src : music::kPlatforms) allowed |= 1u << int(src);
            const uint32_t mask = uint32_t(std::clamp(prefs["src_mask"].number, 0.0, double(allowed))) & allowed;
            if (mask) g_ui.src_mask = mask;
        }
        const int site = music::discovery_site(prefs["discovery_source"].integer(-1));
        if (site >= 0 && site != g_ui.disc_site) {
            g_ui.disc_site = site;
            disc_refresh(site);
        }
        auto& overlay = g_ui.lyric_overlay;
        number("overlay_font", overlay.font_size, 14, 64); number("overlay_width", overlay.width, 280, 1600);
        number("overlay_opacity", overlay.opacity, 20, 100); number("overlay_background", overlay.background, 0, 100);
        number("overlay_placement", overlay.placement, 0, 1); number("overlay_offset", overlay.panel_offset, -500, 500);
        number("overlay_x", overlay.x, -32000, 32000); number("overlay_y", overlay.y, -32000, 32000);
        const auto color = [&](const char* key, uint32_t& target) { if (prefs[key].type == js::Type::Number && std::isfinite(prefs[key].number)) target = uint32_t(std::clamp(prefs[key].number, 0.0, 16777215.0)); };
        color("overlay_sung", overlay.sung_color); color("overlay_unsung", overlay.unsung_color); color("overlay_bg_color", overlay.background_color);
        if (overlay.enabled) request_current_lyrics();
        flag("shortcuts_enabled", g_ui.shortcuts.enabled);
        if (prefs["shortcuts_keys"].is_array() && prefs["shortcuts_keys"].size() == g_ui.shortcuts.keys.size()) {
            const int max_key = std::max(0, int(platform::shortcut_keys().size()) - 1);
            for (size_t i = 0; i < g_ui.shortcuts.keys.size(); ++i)
                if (prefs["shortcuts_keys"][i].type == js::Type::Number && std::isfinite(prefs["shortcuts_keys"][i].number))
                    g_ui.shortcuts.keys[i] = int(std::clamp(prefs["shortcuts_keys"][i].number, 0.0, double(max_key)));
        }
        if (prefs["shortcuts_modifiers"].is_array() && prefs["shortcuts_modifiers"].size() == g_ui.shortcuts.modifiers.size()) {
            const int max_mod = std::max(0, int(platform::shortcut_modifiers().size()) - 1);
            for (size_t i = 0; i < g_ui.shortcuts.modifiers.size(); ++i)
                if (prefs["shortcuts_modifiers"][i].type == js::Type::Number && std::isfinite(prefs["shortcuts_modifiers"][i].number))
                    g_ui.shortcuts.modifiers[i] = int(std::clamp(prefs["shortcuts_modifiers"][i].number, 0.0, double(max_mod)));
        }
        flag("fg_shortcuts_enabled", g_ui.fg_shortcuts.enabled);
        if (prefs["fg_shortcuts_keys"].is_array() && prefs["fg_shortcuts_keys"].size() == g_ui.fg_shortcuts.keys.size()) {
            const int max_key = std::max(0, int(fg_shortcut_keys().size()) - 1);
            for (size_t i = 0; i < g_ui.fg_shortcuts.keys.size(); ++i)
                if (prefs["fg_shortcuts_keys"][i].type == js::Type::Number && std::isfinite(prefs["fg_shortcuts_keys"][i].number))
                    g_ui.fg_shortcuts.keys[i] = int(std::clamp(prefs["fg_shortcuts_keys"][i].number, 0.0, double(max_key)));
        }
        if (prefs["fg_shortcuts_modifiers"].is_array() && prefs["fg_shortcuts_modifiers"].size() == g_ui.fg_shortcuts.modifiers.size()) {
            const int max_mod = std::max(0, int(fg_shortcut_modifiers().size()) - 1);
            for (size_t i = 0; i < g_ui.fg_shortcuts.modifiers.size(); ++i)
                if (prefs["fg_shortcuts_modifiers"][i].type == js::Type::Number && std::isfinite(prefs["fg_shortcuts_modifiers"][i].number))
                    g_ui.fg_shortcuts.modifiers[i] = int(std::clamp(prefs["fg_shortcuts_modifiers"][i].number, 0.0, double(max_mod)));
        }
        flag("prefer_downloaded", g_ui.prefer_downloaded); flag("smooth_playback", g_ui.smooth_playback);
        flag("sleep_fade", g_ui.sleep_fade); flag("pause_on_disconnect", g_ui.pause_on_disconnect);
        flag("pause_on_suspend", g_ui.pause_on_suspend); flag("resume_after_suspend", g_ui.resume_after_suspend);
        if (prefs["source_smart_switch"].type == js::Type::Bool) set_source_smart_switch(prefs["source_smart_switch"].boolean);
        if (prefs["quality"].type == js::Type::Number && std::isfinite(prefs["quality"].number)) g_ui.settings.quality = int(std::clamp(prefs["quality"].num(), 0.0, 2.0));
        if (prefs["mode"].type == js::Type::Number && std::isfinite(prefs["mode"].number)) set_play_mode(PlayMode(int(std::clamp(prefs["mode"].num(), 0.0, 3.0))));
        // 恢复备份不能突然提高正在播放的音量。
        if (prefs["volume"].type == js::Type::Number && std::isfinite(prefs["volume"].number)) set_volume(std::min(g_ui.volume, float(std::clamp(prefs["volume"].num(), 0.0, 100.0))));
        if (include_cookies) {
            if (prefs["netease_cookie"].type == js::Type::String && !prefs["netease_cookie"].str().empty()) {
                const auto cookie = prefs["netease_cookie"].str();
                const auto uid = prefs["netease_uid"].str();
                const bool changed = cookie != g_ui.settings.netease_cookie || (!uid.empty() && uid != g_ui.ne_uid);
                g_ui.settings.netease_cookie = cookie;
                if (!uid.empty()) g_ui.ne_uid = uid;
                if (changed) {
                    {
                        std::lock_guard<std::mutex> lk(g_ne.m);
                        g_ne.cookie = g_ui.settings.netease_cookie;
                        g_ne.uid = g_ui.ne_uid;
#ifdef __ANDROID__
                        g_ne.logged = false;
                        g_ne.nickname.clear();
                        g_ne.playlists.clear();
                        ++g_ne.playlists_revision;
#else
                        g_ne.logged = true;
#endif
                        g_ne.err.clear();
                    }
                    ne_refresh();
                }
            }
            if (prefs["qq_cookie"].type == js::Type::String && !prefs["qq_cookie"].str().empty()) {
                const auto cookie = prefs["qq_cookie"].str();
                const auto uin = prefs["qq_uin"].str();
                const bool changed = cookie != g_ui.settings.qq_cookie || (!uin.empty() && uin != g_ui.qq_uin);
                g_ui.settings.qq_cookie = cookie;
                if (!uin.empty()) g_ui.qq_uin = uin;
                if (changed) {
                    {
                        std::lock_guard<std::mutex> lk(g_qq.m);
                        g_qq.cookie = g_ui.settings.qq_cookie;
                        g_qq.uin = g_ui.qq_uin;
#ifdef __ANDROID__
                        g_qq.logged = false;
                        g_qq.nickname.clear();
                        g_qq.playlists.clear();
                        ++g_qq.playlists_revision;
#else
                        g_qq.logged = true;
#endif
                        g_qq.err.clear();
                    }
                    qq_refresh();
                }
            }
        }
        g_player.set_normalization(g_ui.normalize_volume); cancel_preload();
    }
    if (eq && prefs["eq"].is_array() && prefs["eq"].size() == 10) {
        auto value = g_ui.equalizer;
        if (prefs["eq_enabled"].type == js::Type::Bool) value.enabled = prefs["eq_enabled"].boolean;
        if (prefs["eq_preamp"].type == js::Type::Number && std::isfinite(prefs["eq_preamp"].number))
            value.preamp_db = int(std::clamp(prefs["eq_preamp"].number, -12.0, 12.0));
        for (size_t i = 0; i < 10; ++i) if (prefs["eq"][i].type == js::Type::Number && std::isfinite(prefs["eq"][i].number))
            value.gains_db[i] = int(std::clamp(prefs["eq"][i].number, -12.0, 12.0));
        set_equalizer(value);
    }
    if (sources && prefs["sources"].is_array()) {
        auto& engine = lx::Engine::instance(); const auto installed = engine.manual_order();
        std::vector<std::string> order; std::set<std::string> seen;
        for (const auto& item : prefs["sources"].array) if (std::find(installed.begin(), installed.end(), item.str()) != installed.end() && seen.insert(item.str()).second) order.push_back(item.str());
        for (const auto& file : installed) if (seen.insert(file).second) order.push_back(file);
        std::string error; if (!engine.set_manual_order(order, error)) toast(error, 7000);
        if (!g_ui.settings.source_smart_switch) engine.choose_fixed_source(g_ui.settings.quality, true);
        cancel_preload();
    }
    g_ui.config_dirty = true;
}
// =============================================================================
//  WebDAV 云同步（设置 / 歌单 / 收藏 / 订阅）
// =============================================================================

static std::atomic<bool> g_webdav_busy{false};
static std::string g_webdav_progress; // 仅 UI 线程读写

bool webdav_busy() { return g_webdav_busy.load(); }
const std::string& webdav_progress() { return g_webdav_progress; }

static void webdav_apply_subscriptions_worker(const webdav::SyncBundle& remote,
                                              bool prefer_remote,
                                              int& subs_added,
                                              int& subs_pulled,
                                              int& subs_failed) {
    subs_added = subs_pulled = subs_failed = 0;
    if (!remote.has_subscriptions) return;
    auto& sub_store = lx::sub::Store::instance();
    if (!sub_store.load()) return;
    std::string sub_err;
    if (prefer_remote) {
        sub_store.set_auto_update_on_start(remote.sub_auto_update, sub_err);
    }
    const auto local_subs = sub_store.list();
    std::vector<lx::sub::Subscription> added_from_remote;
    auto merged = webdav::merge_subscriptions(local_subs, remote.subscriptions, prefer_remote, &added_from_remote);
    subs_added = int(added_from_remote.size());

    const std::string dir = lx::default_dir();
    if (dir.empty()) return;
    platform::make_dirs(dir);

    std::set<std::string> loaded_keys;
    for (const auto& entry : lx::Engine::instance().entries()) {
        loaded_keys.insert(lx::Engine::canonical_file_key(
            platform::fs::u8path(entry.second).filename().u8string()));
    }

    const auto removed = lx::Engine::instance().removed_files();
    for (auto& sub : merged) {
        if (g_shutdown.load()) break;
        if (std::find(removed.begin(), removed.end(), lx::Engine::canonical_file_key(sub.file)) != removed.end()) continue;
        if (sub.url == lx::sub::kSixSourceUrl && sub_store.bundled_seen() &&
            std::none_of(local_subs.begin(), local_subs.end(), [&](const auto& item) { return item.url == sub.url; })) continue;
        const std::string full = sub.file.empty() ? std::string() : platform::join(dir, sub.file);
        if (!full.empty() && platform::exists(full)) {
            sub_store.upsert(sub, sub_err);
            const std::string key = lx::Engine::canonical_file_key(sub.file);
            if (!loaded_keys.count(key)) {
                if (lx::Engine::instance().load_files(dir, {sub.file}) > 0) {
                    ++subs_pulled;
                    loaded_keys.insert(key);
                } else ++subs_failed;
            }
            continue;
        }
        const std::string label = sub.name.empty() ? sub.url : sub.name;
        post_ui([label] { g_webdav_progress = "正在拉取云端订阅音源：" + label + "…"; });
        lx::sub::SyncOutcome outcome;
        try {
            outcome = lx::sub::pull_and_install(sub.url, true, dir, lx::Engine::instance(), sub_store);
        } catch (const std::exception& e) {
            outcome.kind = lx::sub::SyncOutcome::Kind::Failed;
            outcome.error = e.what();
        } catch (...) {
            outcome.kind = lx::sub::SyncOutcome::Kind::Failed;
            outcome.error = "拉取订阅异常";
        }
        if (outcome.kind == lx::sub::SyncOutcome::Kind::Failed) {
            ++subs_failed;
            if (!sub.file.empty()) {
                sub.last_ok = false;
                sub.last_status = "同步拉取失败：" + outcome.error;
                sub_store.upsert(sub, sub_err);
            }
        } else {
            ++subs_pulled;
        }
    }
}

void webdav_test_connection() {
    if (g_webdav_busy.exchange(true)) { toast("WebDAV 正在执行同步任务，请稍候"); return; }
    std::string norm, norm_err;
    if (!webdav::normalize_base_url(g_ui.webdav.url, norm, norm_err)) {
        g_webdav_busy.store(false);
        toast(norm_err, 6000);
        return;
    }
    auto cfg = g_ui.webdav;
    g_ui.webdav_dirty = false;
    g_webdav_progress = "正在测试 WebDAV 连接…";
    run_task([cfg]() mutable {
        struct Done { ~Done() { g_webdav_busy.store(false); } } done;
        net::CancelScope cancel([] { return g_shutdown.load(); });
        std::string save_err;
        webdav::Store::instance().save(cfg, save_err);
        std::string msg, err;
        const bool ok = webdav::test_connection(cfg, msg, err);
        if (g_shutdown.load()) return;
        cfg.last_ok = ok;
        cfg.last_status = ok ? msg : err;
        webdav::Store::instance().save(cfg, save_err);
        post_ui([ok, status = cfg.last_status] {
            g_webdav_progress.clear();
            g_ui.webdav.last_ok = ok;
            g_ui.webdav.last_status = status;
            toast(status, ok ? 5000 : 7000);
        });
    }, [] { g_webdav_busy.store(false); g_webdav_progress.clear(); });
}

void webdav_upload() {
    if (g_webdav_busy.exchange(true)) { toast("WebDAV 正在执行同步任务，请稍候"); return; }
    std::string norm, norm_err;
    if (!webdav::normalize_base_url(g_ui.webdav.url, norm, norm_err)) {
        g_webdav_busy.store(false);
        toast(norm_err, 6000);
        return;
    }
    auto cfg = g_ui.webdav;
    g_ui.webdav_dirty = false;
    const auto lib_snap = g_library;
    const auto prefs_json = portable_preferences(cfg.sync_cookies);
    g_webdav_progress = "正在打包并上传到 WebDAV…";
    run_task([cfg, lib_snap, prefs_json]() mutable {
        struct Done { ~Done() { g_webdav_busy.store(false); } } done;
        net::CancelScope cancel([] { return g_shutdown.load(); });
        std::string err;
        webdav::Store::instance().save(cfg, err);

        auto& sub_store = lx::sub::Store::instance();
        sub_store.load();
        const auto subs = sub_store.list();
        const bool sub_auto = sub_store.auto_update_on_start();
        const long long now_sec = static_cast<long long>(std::time(nullptr));

        std::string payload;
        if (!webdav::encode_bundle(*lib_snap, prefs_json, sub_auto, subs, kVersion, now_sec, payload, err)) {
            cfg.last_ok = false; cfg.last_status = err;
            std::string ignore; webdav::Store::instance().save(cfg, ignore);
            post_ui([err] { g_webdav_progress.clear(); g_ui.webdav.last_ok = false; g_ui.webdav.last_status = err; toast(err, 7000); });
            return;
        }
        std::string etag;
        if (!webdav::put_bundle(cfg, payload, etag, err)) {
            if (g_shutdown.load()) return;
            cfg.last_ok = false; cfg.last_status = err;
            std::string ignore; webdav::Store::instance().save(cfg, ignore);
            post_ui([err] { g_webdav_progress.clear(); g_ui.webdav.last_ok = false; g_ui.webdav.last_status = err; toast(err, 7000); });
            return;
        }
        if (g_shutdown.load()) return;
        const std::string status = "已上传到云端（" + std::to_string(lib_snap->playlists.size()) + " 个歌单 · " +
                                   std::to_string(subs.size()) + " 个订阅）";
        cfg.last_ok = true;
        cfg.last_sync_at = now_sec;
        if (!etag.empty()) cfg.last_etag = etag;
        cfg.last_status = status;
        std::string ignore;
        webdav::Store::instance().save(cfg, ignore);
        post_ui([status, now_sec, etag] {
            g_webdav_progress.clear();
            g_ui.webdav.last_ok = true;
            g_ui.webdav.last_sync_at = now_sec;
            if (!etag.empty()) g_ui.webdav.last_etag = etag;
            g_ui.webdav.last_status = status;
            toast(status, 6000);
        });
    }, [] { g_webdav_busy.store(false); g_webdav_progress.clear(); });
}

void webdav_download() {
    if (g_webdav_busy.exchange(true)) { toast("WebDAV 正在执行同步任务，请稍候"); return; }
    std::string norm, norm_err;
    if (!webdav::normalize_base_url(g_ui.webdav.url, norm, norm_err)) {
        g_webdav_busy.store(false);
        toast(norm_err, 6000);
        return;
    }
    auto cfg = g_ui.webdav;
    g_ui.webdav_dirty = false;
    const auto lib_snap = g_library;
    const auto backup_prefs = portable_preferences(false);
    const auto epoch = g_library_epoch;
    g_webdav_progress = "正在从 WebDAV 拉取同步包…";
    run_task([cfg, lib_snap, backup_prefs, epoch]() mutable {
        struct Done { ~Done() { g_webdav_busy.store(false); } } done;
        net::CancelScope cancel([] { return g_shutdown.load(); });
        std::string err;
        webdav::Store::instance().save(cfg, err);

        std::string body, etag;
        bool not_found = false;
        const bool got = webdav::get_bundle(cfg, body, etag, not_found, err);
        if (g_shutdown.load()) return;
        if (!got) {
            const std::string msg = not_found ? "云端尚无同步数据，请先上传或执行同步" : err;
            cfg.last_ok = false; cfg.last_status = msg;
            std::string ignore; webdav::Store::instance().save(cfg, ignore);
            post_ui([msg] { g_webdav_progress.clear(); g_ui.webdav.last_ok = false; g_ui.webdav.last_status = msg; toast(msg, 7000); });
            return;
        }
        webdav::SyncBundle remote;
        if (!webdav::decode_bundle(body, remote, err)) {
            cfg.last_ok = false; cfg.last_status = err;
            std::string ignore; webdav::Store::instance().save(cfg, ignore);
            post_ui([err] { g_webdav_progress.clear(); g_ui.webdav.last_ok = false; g_ui.webdav.last_status = err; toast(err, 7000); });
            return;
        }

        try { backup_library(*lib_snap, backup_prefs, true); } catch (...) {}

        int subs_added = 0, subs_pulled = 0, subs_failed = 0;
        webdav_apply_subscriptions_worker(remote, true, subs_added, subs_pulled, subs_failed);
        if (g_shutdown.load()) return;

        auto merged_lib = std::make_shared<library::Library>(
            remote.has_library ? webdav::merge_libraries(*lib_snap, remote.library, true) : *lib_snap);
        const long long now_sec = static_cast<long long>(std::time(nullptr));
        std::string status = "已从云端拉取（" + std::to_string(merged_lib->playlists.size()) + " 个歌单";
        if (subs_added || subs_pulled) {
            status += " · 新增订阅 " + std::to_string(subs_added);
            if (subs_pulled) status += " · 拉取脚本 " + std::to_string(subs_pulled);
        }
        if (subs_failed) status += " · 订阅失败 " + std::to_string(subs_failed);
        status += "）";

        cfg.last_ok = true;
        cfg.last_sync_at = now_sec;
        if (!etag.empty()) cfg.last_etag = etag;
        cfg.last_status = status;
        std::string ignore;
        webdav::Store::instance().save(cfg, ignore);

        post_ui([merged_lib, prefs = std::move(remote.preferences), has_library = remote.has_library,
                 sync_cookies = cfg.sync_cookies, epoch, status, now_sec, etag, subs_pulled]() mutable {
            g_webdav_progress.clear();
            g_ui.webdav.last_ok = true;
            g_ui.webdav.last_sync_at = now_sec;
            if (!etag.empty()) g_ui.webdav.last_etag = etag;
            g_ui.webdav.last_status = status;
            if (prefs.is_object()) {
                restore_preferences(prefs, true, true, true, sync_cookies);
                save_config();
            }
            if (has_library && epoch == g_library_epoch) {
                library_edit([merged_lib](library::Library& next) { next = *merged_lib; }, {}, false, "WebDAV 拉取同步");
            }
            if (subs_pulled > 0) {
                lx_check_sources();
                if (music::discovery_source(g_ui.disc_site) == music::Source::Qishui && !g_disc_snap.err.empty())
                    disc_refresh(g_ui.disc_site);
            }
            toast(status, 7000);
        });
    }, [] { g_webdav_busy.store(false); g_webdav_progress.clear(); });
}

void webdav_sync(bool quiet) {
    if (g_webdav_busy.exchange(true)) {
        if (!quiet) toast("WebDAV 正在执行同步任务，请稍候");
        return;
    }
    std::string norm, norm_err;
    if (!webdav::normalize_base_url(g_ui.webdav.url, norm, norm_err)) {
        g_webdav_busy.store(false);
        if (!quiet) toast(norm_err, 6000);
        return;
    }
    auto cfg = g_ui.webdav;
    g_ui.webdav_dirty = false;
    const auto lib_snap = g_library;
    const auto prefs_json = portable_preferences(cfg.sync_cookies);
    const auto backup_prefs = portable_preferences(false);
    const auto epoch = g_library_epoch;
    g_webdav_progress = "正在连接 WebDAV 同步…";
    run_task([cfg, lib_snap, prefs_json, backup_prefs, epoch, quiet]() mutable {
        bool handed_off = false;
        struct Done {
            bool& handed_off;
            ~Done() { if (!handed_off) g_webdav_busy.store(false); }
        } done{handed_off};
        net::CancelScope cancel([] { return g_shutdown.load(); });
        std::string err;
        webdav::Store::instance().save(cfg, err);

        const auto fail = [&](const std::string& msg) {
            cfg.last_ok = false; cfg.last_status = msg;
            std::string ignore; webdav::Store::instance().save(cfg, ignore);
            post_ui([msg] {
                g_webdav_progress.clear();
                g_ui.webdav.last_ok = false;
                g_ui.webdav.last_status = msg;
                toast("WebDAV 同步失败：" + msg, 8000);
            });
        };

        std::string body, etag;
        bool not_found = false;
        const bool got = webdav::get_bundle(cfg, body, etag, not_found, err);
        if (g_shutdown.load()) return;

        // 云端尚无文件：直接执行首次上传。
        if (not_found) {
            auto& sub_store = lx::sub::Store::instance();
            sub_store.load();
            const auto subs = sub_store.list();
            const bool sub_auto = sub_store.auto_update_on_start();
            const long long now_sec = static_cast<long long>(std::time(nullptr));
            std::string payload;
            if (!webdav::encode_bundle(*lib_snap, prefs_json, sub_auto, subs, kVersion, now_sec, payload, err)) {
                fail(err);
                return;
            }
            std::string put_etag;
            if (!webdav::put_bundle(cfg, payload, put_etag, err)) {
                if (!g_shutdown.load()) fail(err);
                return;
            }
            if (g_shutdown.load()) return;
            const std::string status = "首次同步已上传（" + std::to_string(lib_snap->playlists.size()) +
                                       " 个歌单 · " + std::to_string(subs.size()) + " 个订阅）";
            cfg.last_ok = true;
            cfg.last_sync_at = now_sec;
            if (!put_etag.empty()) cfg.last_etag = put_etag;
            cfg.last_status = status;
            std::string ignore; webdav::Store::instance().save(cfg, ignore);
            post_ui([status, now_sec, put_etag, quiet] {
                g_webdav_progress.clear();
                g_ui.webdav.last_ok = true;
                g_ui.webdav.last_sync_at = now_sec;
                if (!put_etag.empty()) g_ui.webdav.last_etag = put_etag;
                g_ui.webdav.last_status = status;
                if (!quiet) toast(status, 6000);
            });
            return;
        }

        if (!got) { fail(err); return; }

        webdav::SyncBundle remote;
        if (!webdav::decode_bundle(body, remote, err)) { fail(err); return; }

        const bool prefer_remote = remote.updated_at > cfg.last_sync_at;
        try { backup_library(*lib_snap, backup_prefs, true); } catch (...) {}

        int subs_added = 0, subs_pulled = 0, subs_failed = 0;
        webdav_apply_subscriptions_worker(remote, prefer_remote, subs_added, subs_pulled, subs_failed);
        if (g_shutdown.load()) return;

        auto merged_lib = std::make_shared<library::Library>(
            remote.has_library ? webdav::merge_libraries(*lib_snap, remote.library, prefer_remote) : *lib_snap);

        auto& sub_store = lx::sub::Store::instance();
        sub_store.load();
        const auto final_subs = sub_store.list();
        const bool final_sub_auto = sub_store.auto_update_on_start();

        handed_off = true;
        post_ui([cfg, merged_lib, prefs = std::move(remote.preferences), has_library = remote.has_library,
                 prefer_remote, final_subs, final_sub_auto, subs_added, subs_pulled, subs_failed, epoch, quiet]() mutable {
            if (g_shutdown.load()) { g_webdav_busy.store(false); g_webdav_progress.clear(); return; }
            if (prefer_remote && prefs.is_object()) {
                restore_preferences(prefs, true, true, true, cfg.sync_cookies);
                save_config();
            }
            if (has_library && epoch == g_library_epoch) {
                library_edit([merged_lib](library::Library& next) { next = *merged_lib; }, {}, false, "WebDAV 双向同步");
            }
            if (subs_pulled > 0) {
                lx_check_sources();
                if (music::discovery_source(g_ui.disc_site) == music::Source::Qishui && !g_disc_snap.err.empty())
                    disc_refresh(g_ui.disc_site);
            }

            const auto final_prefs = portable_preferences(cfg.sync_cookies);
            g_webdav_progress = "正在回写合并数据到 WebDAV…";
            run_task([cfg, merged_lib, final_prefs, final_subs, final_sub_auto, subs_added, subs_pulled, subs_failed, quiet]() mutable {
                struct Phase2Done { ~Phase2Done() { g_webdav_busy.store(false); } } done2;
                net::CancelScope cancel2([] { return g_shutdown.load(); });
                const long long now_sec = static_cast<long long>(std::time(nullptr));
                std::string payload, err2;
                if (!webdav::encode_bundle(*merged_lib, final_prefs, final_sub_auto, final_subs, kVersion, now_sec, payload, err2)) {
                    cfg.last_ok = false; cfg.last_status = err2;
                    std::string ignore; webdav::Store::instance().save(cfg, ignore);
                    post_ui([err2] { g_webdav_progress.clear(); g_ui.webdav.last_ok = false; g_ui.webdav.last_status = err2; toast("WebDAV 回写失败：" + err2, 8000); });
                    return;
                }
                std::string put_etag;
                if (!webdav::put_bundle(cfg, payload, put_etag, err2)) {
                    if (g_shutdown.load()) return;
                    cfg.last_ok = false; cfg.last_status = err2;
                    std::string ignore; webdav::Store::instance().save(cfg, ignore);
                    post_ui([err2] { g_webdav_progress.clear(); g_ui.webdav.last_ok = false; g_ui.webdav.last_status = err2; toast("WebDAV 回写失败：" + err2, 8000); });
                    return;
                }
                if (g_shutdown.load()) return;
                std::string status = "双向同步完成（" + std::to_string(merged_lib->playlists.size()) + " 个歌单 · " +
                                     std::to_string(final_subs.size()) + " 个订阅";
                if (subs_added) status += " · 新增 " + std::to_string(subs_added);
                if (subs_pulled) status += " · 拉取脚本 " + std::to_string(subs_pulled);
                if (subs_failed) status += " · 订阅拉取失败 " + std::to_string(subs_failed);
                status += "）";
                cfg.last_ok = true;
                cfg.last_sync_at = now_sec;
                if (!put_etag.empty()) cfg.last_etag = put_etag;
                cfg.last_status = status;
                std::string ignore; webdav::Store::instance().save(cfg, ignore);
                post_ui([status, now_sec, put_etag, quiet] {
                    g_webdav_progress.clear();
                    g_ui.webdav.last_ok = true;
                    g_ui.webdav.last_sync_at = now_sec;
                    if (!put_etag.empty()) g_ui.webdav.last_etag = put_etag;
                    g_ui.webdav.last_status = status;
                    if (!quiet) toast(status, 6000);
                });
            }, [] { g_webdav_busy.store(false); g_webdav_progress.clear(); });
        });
    }, [] { g_webdav_busy.store(false); g_webdav_progress.clear(); });
}

void choose_backup(bool save) {
#ifdef __ANDROID__
    if (save) { library_export(false, true); return; }
#endif
    if (g_ui.transfer_choosing) return;
    g_ui.transfer_choosing = true;
    auto* owner = g_host.native_window ? g_host.native_window() : nullptr;
    run_task([owner, save] {
        std::string error; const auto path = platform::choose_music_folder(owner, g_shutdown, error, false, save ? 4 : 3);
        post_ui([save, path, error] { g_ui.transfer_choosing = false; if (!error.empty()) toast(error); if (path.empty()) return; g_ui.library_transfer_path = path; if (save) library_export(false, true); else library_restore(); });
    }, [] { g_ui.transfer_choosing = false; });
}
void list_backups() {
    run_task([] {
        std::vector<std::pair<std::string, std::string>> files; std::error_code ec;
        const auto dir = platform::fs::u8path(platform::join(platform::config_dir(), "backups"));
        for (platform::fs::directory_iterator it(dir, ec), end; !ec && it != end && files.size() < 100; it.increment(ec)) {
            const auto name = it->path().filename().u8string();
            if (name.rfind("library-", 0) == 0 && it->path().extension() == ".json" && !it->is_symlink(ec) && it->is_regular_file(ec)) files.push_back({name, it->path().u8string()});
        }
        std::sort(files.rbegin(), files.rend());
        post_ui([files = std::move(files)]() mutable { g_ui.backup_files = std::move(files); g_ui.backup_selected = 0; });
    });
}
void confirm_library_restore() {
    if (!g_restore_library || g_restore_epoch != g_library_epoch) { g_ui.restore_preview_open = false; return; }
    const auto imported = g_restore_library; const auto prefs = g_restore_preferences;
    const bool favorites = g_ui.restore_favorites, playlists = g_ui.restore_playlists;
    const bool settings = g_ui.restore_settings, eq = g_ui.restore_equalizer, sources = g_ui.restore_sources;
    std::set<std::string> selected;
    for (const auto& row : g_ui.restore_rows) if (row.selected) selected.insert(row.key);
    if (!(favorites || (playlists && !selected.empty()) || settings || eq || sources)) { toast("请至少选择一项恢复内容"); return; }
    struct Counts { size_t added = 0, replaced = 0, favorites = 0; };
    auto counts = std::make_shared<Counts>(); const auto missing = g_ui.restore_missing;
    const bool accepted = library_edit([imported, favorites, playlists, selected, counts](library::Library& next) {
        std::set<std::string> lyric_ids;
        for (const auto& p : imported->playlists) {
            if (p.key == "favorites" && favorites) {
                library::FavoriteIndex index(next.playlists.front().tracks);
                for (const auto& t : p.tracks) { lyric_ids.insert(track_uid(t)); if (!index.contains(t)) { next.playlists.front().tracks.push_back(t); index.add(t); ++counts->favorites; } }
            } else if (p.key != "favorites" && playlists && selected.count(p.key)) {
                const bool exists = std::any_of(next.playlists.begin(), next.playlists.end(), [&](const auto& old) { return old.key == p.key; });
                if (exists) ++counts->replaced; else ++counts->added;
                next.upsert(p); for (const auto& t : p.tracks) lyric_ids.insert(track_uid(t));
            }
        }
        for (const auto& pref : imported->lyric_preferences) if (lyric_ids.count(pref.first) && (next.lyric_preferences.count(pref.first) || next.lyric_preferences.size() < 4096)) next.lyric_preferences[pref.first] = pref.second;
    }, [prefs, settings, eq, sources, counts, missing] {
        restore_preferences(prefs, settings, eq, sources);
        toast("恢复完成：新建 " + std::to_string(counts->added) + " 个歌单，替换 " + std::to_string(counts->replaced) + " 个，新增收藏 " + std::to_string(counts->favorites) + " 首；备份中缺失本地文件 " + std::to_string(missing) + " 个", 10000);
        if (g_toast_undo_context) toast("撤销仅回退歌单、收藏和歌词偏好；设置与音源顺序保留", 6000);
    }, false, "恢复歌单备份");
    if (!accepted) return;
    g_ui.restore_preview_open = false; g_restore_library.reset(); g_restore_preferences = {};
}
void library_restore() {
    const auto path = music::text::trim(g_ui.library_transfer_path);
    if (path.empty()) { toast("请先填写备份文件路径（JSON / M3U）"); return; }
    const auto epoch = g_library_epoch;
    run_task([path, epoch] {
        auto imported = std::make_shared<library::Library>(); std::string error; js::Value preferences;
        bool ok = false;
        if (library::m3u_path(path)) {
            auto playlist = library::read_m3u(path, error, [] { return g_shutdown.load(); });
            ok = error.empty(); if (ok) imported->upsert(std::move(playlist));
        } else {
            ok = platform::exists(path) && imported->load(path, error);
            if (ok) { js::Value root; if (js::parse(read_json_file(path, 64 * 1024 * 1024), root)) preferences = root["aino_preferences"]; }
        }
        std::set<std::string> missing;
        if (ok) for (const auto& p : imported->playlists) for (const auto& track : p.tracks) for (const auto& v : track.variants)
            if (v.source == music::Source::Local && !platform::exists(v.id)) missing.insert(v.id);
        post_ui([imported, preferences = std::move(preferences), ok, error, epoch, missing_paths = std::move(missing)]() mutable {
            const auto missing = missing_paths.size();
            if (epoch != g_library_epoch) return;
            if (!ok) { toast(error.empty() ? "备份文件不存在" : error, 7000); return; }
            g_ui.restore_rows.clear(); g_ui.restore_missing = missing; g_ui.restore_missing_paths.clear();
            for (const auto& path : missing_paths) { if (g_ui.restore_missing_paths.size() >= 1024) break; g_ui.restore_missing_paths.push_back(path); }
            for (const auto& p : imported->playlists) if (p.key != "favorites") {
                const bool exists = std::any_of(g_library->playlists.begin(), g_library->playlists.end(), [&](const auto& old) { return old.key == p.key; });
                g_ui.restore_rows.push_back({p.key, p.name, (exists ? "替换" : "新增") + std::string(" · ") + std::to_string(p.tracks.size()) + " 首", true});
            }
            size_t songs = 0, replacing = 0;
            for (const auto& p : imported->playlists) { songs += p.tracks.size(); for (const auto& old : g_library->playlists) if (p.key != "favorites" && old.key == p.key) ++replacing; }
            g_ui.restore_preview = "备份包含 " + std::to_string(imported->playlists.size()) + " 个歌单、" + std::to_string(songs) + " 首曲目（含收藏），其中 " + std::to_string(replacing) + " 个已有歌单将被替换。收藏始终合并。";
            g_ui.restore_preview += preferences.is_object() ? "\n包含可恢复设置、均衡器及音源顺序；不包含 Cookie 或脚本。" : "\n此备份不包含设置；设置相关选项不会改变当前值。";
            g_ui.restore_preview += "\n缺失本地文件 " + std::to_string(missing) + " 个；恢复不删除音乐文件。";
            g_restore_library = imported; g_restore_preferences = std::move(preferences); g_restore_epoch = epoch;
            g_ui.restore_settings = g_ui.restore_equalizer = g_ui.restore_sources = false;
            g_ui.restore_favorites = g_ui.restore_playlists = true; g_ui.restore_preview_open = true;
        });
    });
}
void queue_move(int from, int to) {
    QueueEditState before;
    {
        std::lock_guard<std::mutex> lock(g_mu); before = queue_edit_state_locked();
        if (from < 0 || to < 0 || from >= int(g_as.tracks.size()) || to >= int(g_as.tracks.size()) || from == to) return;
        auto track = std::move(g_as.tracks[size_t(from)]);
        g_as.tracks.erase(g_as.tracks.begin() + from); g_as.tracks.insert(g_as.tracks.begin() + to, std::move(track));
        if (g_as.playing == from) g_as.playing = to;
        else if (from < g_as.playing && to >= g_as.playing) --g_as.playing;
        else if (from > g_as.playing && to <= g_as.playing) ++g_as.playing;
        ++g_as.tracks_version;
    }
    remember_queue_edit(std::move(before), "调整队列顺序");
    undo_toast("已调整队列顺序");
    queue_mark_dirty();
}
static void detail_begin() {
    const int return_tab = g_ui.tab == 3 && g_playlist_view.open ? g_playlist_view.return_tab : g_ui.tab;
    if (g_ui.tab == 3 && g_playlist_view.open && !g_playlist_view.loading) {
        if (g_detail_history.size() >= 8) g_detail_history.erase(g_detail_history.begin());
        auto old = std::move(g_playlist_view); old.loading_more = false;
        g_detail_history.push_back({std::move(old), g_ui.playlist_filter, g_ui.playlist_rename,
            g_ui.playlist_sort, g_ui.catalog_section, g_ui.playlist_manage, g_ui.playlist_scroll_offset});
    } else if (g_ui.tab != 3 || !g_playlist_view.open) g_detail_history.clear();
    ++g_playlist_generation;
    g_playlist_view = {}; g_playlist_view.open = true; g_playlist_view.return_tab = return_tab;
    g_ui.tab = 3; g_ui.playlist_scroll_to_top = true; g_ui.catalog_section = 0;
    g_ui.playlist_scroll_offset = 0; g_ui.playlist_restore_scroll = false;
    g_ui.playlist_filter.clear(); g_ui.playlist_sort = 0; g_ui.playlist_manage = false;
}

void library_open(size_t index) {
    if (index >= g_library->playlists.size()) return;
    g_detail_history.clear();
    ++g_playlist_generation;
    g_playlist_view = {};
    g_playlist_view.open = true; g_playlist_view.saved = true;
    g_playlist_view.playlist = g_library->playlists[index];
    g_playlist_view.library_revision = g_library_revision;
    g_ui.tab = 3; g_ui.playlist_scroll_to_top = true;
    g_ui.playlist_scroll_offset = 0; g_ui.playlist_restore_scroll = false;
    g_ui.playlist_filter.clear(); g_ui.playlist_rename = g_playlist_view.playlist.name;
    g_ui.playlist_manage = false; g_ui.playlist_sort = 0;
    playlist_filter_rows();
}
void playlist_home() {
    ++g_playlist_generation; g_detail_history.clear(); g_playlist_view = {};
    g_ui.playlist_scroll_to_top = true;
    g_ui.playlist_scroll_offset = 0; g_ui.playlist_restore_scroll = false;
}
void playlist_close() {
    ++g_playlist_generation;
    if (!g_detail_history.empty()) {
        auto old = std::move(g_detail_history.back()); g_detail_history.pop_back();
        g_playlist_view = std::move(old.view); g_ui.playlist_filter = std::move(old.filter);
        g_ui.playlist_rename = std::move(old.rename); g_ui.playlist_sort = old.sort;
        g_ui.catalog_section = old.section; g_ui.playlist_manage = old.manage;
        g_ui.tab = 3; g_ui.playlist_scroll_to_top = false;
        g_ui.playlist_scroll_offset = old.scroll_offset; g_ui.playlist_restore_scroll = true;
        return;
    }
    const auto tab = g_playlist_view.return_tab;
    g_playlist_view = {};
    if (g_ui.tab == 3) g_ui.tab = tab;
}
void playlist_open_remote(library::Playlist playlist) {
    detail_begin();
    const auto generation = g_playlist_generation.load();
    g_playlist_view.loading = true;
    playlist.key = std::string(music::source_key(playlist.source)) + "#" +
        (playlist.remote_owner.empty() ? "" : playlist.remote_owner + "#") + playlist.remote_id;
    g_playlist_view.playlist = playlist; g_ui.tab = 3;
    g_ui.playlist_manage = false; g_ui.playlist_filter.clear(); g_ui.playlist_sort = 0;
    const auto settings = g_ui.settings;
    const auto uin = g_ui.qq_uin;
    run_task([playlist = std::move(playlist), settings, uin, generation]() mutable {
        net::CancelScope cancel([generation] { return g_shutdown.load() || generation != g_playlist_generation.load(); });
        std::string error;
        bool more = false;
        int total = -1;
        if (playlist.source == music::Source::Bilibili) {
            auto parts = music::bilibili_parts(playlist.remote_id, error);
            playlist.tracks = std::move(parts.tracks);
            if (!parts.title.empty()) playlist.name = parts.title;
            if (!parts.cover.empty()) playlist.cover = parts.cover;
        } else if (music::script_platform(playlist.source)) {
            const int size = playlist.source == music::Source::Migu ? 50 : 100;
            playlist.tracks = music::board_track_page(playlist.source, playlist.remote_id, 0, size, more, total, error);
        } else playlist.tracks = playlist.source == music::Source::Netease ?
            ne::fetch_playlist(settings.netease_cookie, playlist.remote_id, error) :
            qq::fetch_playlist(settings.qq_cookie, playlist.remote_id, uin, error, 15000, playlist.remote_owner.empty());
        post_ui([playlist = std::move(playlist), error, generation, more, total]() mutable {
            if (generation != g_playlist_generation) return;
            g_playlist_view.loading = false; g_playlist_view.error = error;
            g_playlist_view.playlist = std::move(playlist);
            g_playlist_view.tracks_more = more;
            g_playlist_view.tracks_offset = 1;
            g_playlist_view.remote_total = total;
            if (!more && total >= 0 && g_playlist_view.playlist.tracks.size() < size_t(total))
                g_playlist_view.more_error = "平台返回曲目不足，保存时会重新读取完整歌单";
            playlist_filter_rows();
            g_ui.playlist_scroll_to_top = true;
        });
    }, [generation] {
        if (generation == g_playlist_generation.load()) { g_playlist_view.loading = false; g_playlist_view.error = "加载失败，请重试；完整原因见通知"; }
    });
}

void playlist_load_more() {
    auto& view = g_playlist_view;
    if (!view.open || view.saved || view.catalog_open || view.loading || view.loading_more || !view.tracks_more) return;
    const auto generation = g_playlist_generation.load();
    const auto playlist = view.playlist;
    const auto page = view.tracks_offset;
    view.loading_more = true;
    view.more_error.clear();
    run_task([playlist, generation, page] {
        net::CancelScope cancel([generation] { return g_shutdown.load() || generation != g_playlist_generation.load(); });
        bool more = false;
        int total = -1;
        std::string error;
        const int size = playlist.source == music::Source::Migu ? 50 : 100;
        auto tracks = music::board_track_page(playlist.source, playlist.remote_id, page, size, more, total, error);
        post_ui([generation, page, more, total, error, tracks = std::move(tracks)]() mutable {
            if (generation != g_playlist_generation) return;
            auto& view = g_playlist_view;
            view.loading_more = false;
            if (!error.empty()) { view.more_error = error; toast(error, 7000); return; }
            std::set<std::string> ids;
            for (const auto& track : static_cast<const std::vector<music::Track>&>(view.playlist.tracks)) ids.insert(track_uid(track));
            std::vector<music::Track> added;
            for (auto& track : tracks) if (ids.insert(track_uid(track)).second) added.push_back(std::move(track));
            if ((more && added.empty()) || view.playlist.tracks.size() + added.size() > 10000) {
                view.more_error = more && added.empty() ? "平台返回重复或空白分页，已保留现有歌曲" : "歌单超过 10000 首安全上限";
                toast(view.more_error, 7000); return;
            }
            for (auto& track : added) view.playlist.tracks.push_back(std::move(track));
            view.tracks_offset = page + 1;
            view.tracks_more = more;
            if (total >= 0) view.remote_total = total;
            if (!more && view.remote_total >= 0 && view.playlist.tracks.size() < size_t(view.remote_total)) {
                view.more_error = "平台返回曲目不足，保存时会重新读取完整歌单";
                toast(view.more_error, 7000);
            }
            playlist_filter_rows();
        });
    }, [generation] {
        if (generation == g_playlist_generation.load()) { g_playlist_view.loading_more = false; g_playlist_view.more_error = "加载失败，请重试；完整原因见通知"; }
    });
}

static music::CatalogPage local_catalog(const music::CatalogTarget& target, const library::Library& saved,
                                       const std::vector<music::Track>& queue, const music::Track& seed, bool albums) {
    music::CatalogPage out; out.target = target;
    std::set<std::string> seen, album_keys;
    const auto equal = [](const auto& a, const auto& b) {
        return music::text::lower_ascii(music::text::trim(a)) == music::text::lower_ascii(music::text::trim(b));
    };
    const auto add = [&](const music::Track& original) {
        if (net::cancelled()) return;
        int local = -1;
        for (int i = 0; i < int(original.variants.size()); ++i) if (original.variants[size_t(i)].source == music::Source::Local) { local = i; break; }
        if (local < 0) return;
        auto track = original; track.chosen = local;
        const auto& variant = track.current();
        const auto folder = platform::fs::u8path(variant.id).parent_path().u8string();
        bool matches = false;
        if (target.kind == music::CatalogKind::Artist) {
            for (const auto& a : music::track_artists(track)) if (equal(a.name, target.name)) { matches = true; break; }
        } else matches = equal(music::track_album(track), target.name) && folder == target.id;
        if (!matches || !seen.insert(track_uid(track)).second) return;
        if (albums) {
            const auto name = music::track_album(track);
            if (name.empty() || !album_keys.insert(folder + "\n" + name).second) return;
            music::CatalogTarget album; album.source = music::Source::Local; album.kind = music::CatalogKind::Album;
            album.id = folder; album.name = name; album.cover = track.cover_url; album.subtitle = track.artist;
            out.albums.push_back(std::move(album));
        } else out.tracks.push_back(std::move(track));
    };
    for (const auto& playlist : saved.playlists) for (const auto& track : playlist.tracks) add(track);
    for (const auto& track : queue) add(track);
    add(seed);
    out.description = "资料库中已导入的本地音乐";
    out.next_offset = int(albums ? out.albums.size() : out.tracks.size());
    return out;
}
static void catalog_request(bool albums, bool append) {
    auto& view = g_playlist_view;
    if (!view.open || !view.catalog_open || view.loading || view.loading_more) return;
    if (albums && view.catalog.kind != music::CatalogKind::Artist) return;
    const auto generation = g_playlist_generation.load();
    const auto target = view.catalog;
    const auto seed = view.catalog_seed;
    const int artist_index = view.catalog_artist_index;
    const int offset = append ? (albums ? view.albums_offset : view.tracks_offset) : 0;
    if (append && !(albums ? view.albums_more : view.tracks_more)) return;
    if (albums || append || !view.playlist.tracks.empty()) view.loading_more = true; else view.loading = true;
    if (albums) { view.albums_error.clear(); view.albums_retry_append = append; }
    else { view.error.clear(); view.tracks_retry_append = append; }
    auto settings = g_ui.settings;
    settings.cancelled = [generation] { return g_shutdown.load() || generation != g_playlist_generation.load(); };
    const auto saved = g_library;
    std::vector<music::Track> queue;
    if (target.source == music::Source::Local) { std::lock_guard<std::mutex> lock(g_mu); queue = g_as.tracks; }
    run_task(
        [generation, target, seed, artist_index, offset, settings, saved, queue = std::move(queue), albums,
         append]() mutable {
            net::CancelScope scope(settings.cancelled);
            music::CatalogPage page;
            page.target = target;
            auto resolved = target;
            if (resolved.id.empty() &&
                !music::catalog_target_from_track(seed, target.kind, artist_index, settings, resolved, page.error)) {
                // Preserve the requested identity so retry resolves this song again.
            } else if (!settings.cancelled()) {
                page = resolved.source == music::Source::Local
                           ? local_catalog(resolved, *saved, queue, seed, albums)
                           : music::fetch_catalog(std::move(resolved), settings, albums, offset);
            }
            if (settings.cancelled())
                return;
            if (page.more && (page.next_offset <= offset || page.next_offset >= 5000))
                page.more = false;
            post_ui([generation, page = std::move(page), albums, append]() mutable {
                if (generation != g_playlist_generation.load() || !g_playlist_view.catalog_open)
                    return;
                auto &view = g_playlist_view;
                view.loading = false;
                view.loading_more = false;
                if (!page.error.empty()) {
                    if (albums)
                        view.albums_error = page.error;
                    else
                        view.error = page.error;
                    toast(page.error, 7000);
                    return;
                }
                view.catalog = std::move(page.target);
                view.playlist.name = view.catalog.name;
                view.playlist.cover = view.catalog.cover;
                view.playlist.source = view.catalog.source;
                view.playlist.key =
                    std::string(view.catalog.kind == music::CatalogKind::Artist ? "artist#" : "album#") +
                    music::source_key(view.catalog.source) + "#" + view.catalog.id +
                    (view.catalog.source == music::Source::Local ? "#" + view.catalog.name : "");
                if (!page.description.empty())
                    view.description = music::providers::strip_tags(page.description);
                if (albums) {
                    if (!append)
                        view.albums.clear();
                    const auto before = view.albums.size();
                    std::set<std::string> ids;
                    const auto key = [](const music::CatalogTarget &album) {
                        return album.source == music::Source::Local ? album.id + "\n" + album.name : album.id;
                    };
                    for (const auto &album : view.albums)
                        ids.insert(key(album));
                    for (auto &album : page.albums)
                        if (ids.insert(key(album)).second)
                            view.albums.push_back(std::move(album));
                    if (append && !page.albums.empty() && view.albums.size() == before) {
                        page.more = false;
                        view.albums_retry_append = false;
                        view.albums_error = "平台分页返回重复内容，已保留现有专辑";
                    }
                    view.albums_loaded = true;
                    view.albums_more = page.more;
                    view.albums_offset = page.next_offset;
                } else {
                    if (!append)
                        view.playlist.tracks.clear();
                    const auto before = view.playlist.tracks.size();
                    std::set<std::string> ids;
                    for (const auto &track : view.playlist.tracks)
                        ids.insert(track_uid(track));
                    for (auto &track : page.tracks)
                        if (ids.insert(track_uid(track)).second)
                            view.playlist.tracks.push_back(std::move(track));
                    if (append && !page.tracks.empty() && view.playlist.tracks.size() == before) {
                        page.more = false;
                        view.tracks_retry_append = false;
                        view.error = "平台分页返回重复内容，已保留现有歌曲";
                    }
                    view.tracks_more = page.more;
                    view.tracks_offset = page.next_offset;
                }
                playlist_filter_rows();
                if (!append && g_ui.catalog_section == (albums ? 1 : 0))
                    g_ui.playlist_scroll_to_top = true;
                if (!albums && g_ui.catalog_section == 1 && !view.albums_loaded && view.albums_error.empty())
                    catalog_request(true, false);
            });
        },
        [generation, albums, append] {
            if (generation != g_playlist_generation.load())
                return;
            g_playlist_view.loading = false;
            g_playlist_view.loading_more = false;
            auto &error = albums ? g_playlist_view.albums_error : g_playlist_view.error;
            error = "加载失败，请重试；完整原因见通知";
        });
}
static void open_catalog(music::CatalogTarget target, music::Track seed = {}, int artist_index = 0) {
    detail_begin();
    g_playlist_view.catalog_open = true; g_playlist_view.catalog = std::move(target);
    g_playlist_view.catalog_seed = std::move(seed); g_playlist_view.catalog_artist_index = artist_index;
    g_playlist_view.playlist.name = g_playlist_view.catalog.name;
    g_playlist_view.playlist.cover = g_playlist_view.catalog.cover;
    g_playlist_view.playlist.source = g_playlist_view.catalog.source;
    catalog_request(false, false);
}
void open_track_artist(const music::Track& track, int artist_index) {
    if (track.variants.empty() || !music::catalog_supported(track.current().source)) { toast("此平台暂不支持歌手目录"); return; }
    const auto artists = music::track_artists(track);
    if (artist_index < 0 || artist_index >= int(artists.size())) { toast("没有歌手信息"); return; }
    music::CatalogTarget target; target.source = track.current().source; target.kind = music::CatalogKind::Artist;
    target.name = artists[size_t(artist_index)].name; target.id = artists[size_t(artist_index)].id;
    open_catalog(std::move(target), track, artist_index);
}
void open_track_album(const music::Track& track) {
    if (track.variants.empty() || !music::catalog_supported(track.current().source)) { toast("此平台暂不支持专辑目录"); return; }
    if (track.variants.empty() || music::track_album(track).empty()) { toast("没有专辑信息"); return; }
    if (track.current().source == music::Source::Bilibili) { bilibili_open_parts(track); return; }
    music::CatalogTarget target; target.source = track.current().source; target.kind = music::CatalogKind::Album;
    target.name = music::track_album(track); target.id = track.current().album_id;
    target.cover = track.current().cover_url.empty() ? track.cover_url : track.current().cover_url;
    target.subtitle = track.current().artist.empty() ? track.artist : track.current().artist;
    if (target.source == music::Source::Local) target.id = platform::fs::u8path(track.current().id).parent_path().u8string();
    open_catalog(std::move(target), track);
}
void catalog_open_album(int index) {
    if (index < 0 || index >= int(g_playlist_view.albums.size())) return;
    open_catalog(g_playlist_view.albums[size_t(index)]);
}
void catalog_switch_section(int section) {
    if (!g_playlist_view.catalog_open || section < 0 || section > 1) return;
    g_ui.catalog_section = section; g_ui.playlist_filter.clear(); g_ui.playlist_sort = 0;
    playlist_filter_rows(); g_ui.playlist_scroll_to_top = true;
    if (section == 1 && !g_playlist_view.albums_loaded) catalog_request(true, false);
}
void catalog_load_more() { catalog_request(g_ui.catalog_section == 1, true); }
void catalog_retry() {
    const bool albums = g_ui.catalog_section == 1;
    const bool failed = !(albums ? g_playlist_view.albums_error : g_playlist_view.error).empty();
    catalog_request(albums, failed && (albums ? g_playlist_view.albums_retry_append : g_playlist_view.tracks_retry_append));
}

void stop_radio() {
    if (g_ui.radio_active) { cancel_preload(); g_gapless = {}; }
    ++g_radio_generation;
    g_radio = {};
    g_ui.radio_active = g_ui.radio_loading = false;
    g_ui.radio_method.clear();
}

static void radio_remember(const std::string& uid) {
    if (!g_radio.seen.insert(uid).second) return;
    g_radio.seen_order.push_back(uid);
    constexpr size_t history_limit = 2048;
    while (g_radio.seen_order.size() > history_limit) {
        g_radio.seen.erase(g_radio.seen_order.front());
        g_radio.seen_order.pop_front();
    }
}

static bool radio_artist_allowed(const music::Track& track) {
    for (const auto& artist : radio::artist_keys(track)) {
        const auto found = g_radio.recent_artist_counts.find(artist);
        if (found != g_radio.recent_artist_counts.end() && found->second >= 2) return false;
    }
    return true;
}
static void radio_remember_artist(const music::Track& track) {
    g_radio.recordings.push_back(track);
    if (g_radio.recordings.size() > 100) g_radio.recordings.pop_front();
    const auto artists = radio::artist_keys(track);
    g_radio.artist_order.push_back(artists);
    for (const auto &artist : artists)
        ++g_radio.recent_artist_counts[artist];
    while (g_radio.artist_order.size() > 12) {
        for (const auto &artist : g_radio.artist_order.front()) {
            const auto found = g_radio.recent_artist_counts.find(artist);
            if (found != g_radio.recent_artist_counts.end() && --found->second == 0)
                g_radio.recent_artist_counts.erase(found);
        }
        g_radio.artist_order.pop_front();
    }
}
// 在线推荐耗尽时，只从实际收录了种子录音的已保存歌单补歌。
static void recommend_saved_neighbors(radio::Recommendations& result, const library::Library& library,
                                      const music::Track& seed, const music::Settings& settings,
                                      const std::function<bool(const music::Track&)>& exclude) {
    std::set<std::string> ids;
    const auto seed_id = radio::identity(seed);
    size_t scanned = 0;
    for (const auto& list : library.playlists) {
        const auto& rows = list.tracks;
        for (size_t center = 0; center < rows.size(); ++center) {
            if (++scanned > 20000 || net::cancelled()) return;
            const auto& item = rows[center];
            if (item.variants.empty() || (radio::identity(item) != seed_id &&
                !music::matches_recording(seed, item.current()))) continue;
            for (int distance = 1; distance <= 8; ++distance) {
                for (int i : {int(center) + distance, int(center) - distance}) {
                    if (i < 0 || size_t(i) >= rows.size()) continue;
                    const auto& track = rows[size_t(i)];
                    if (track.variants.empty() || track.current().id.empty()) continue;
                    const auto source = track.current().source;
                    if (source == music::Source::Local) {
                        if (platform::file_size(track.current().id) <= 0) continue;
                    } else if (!music::is_platform(source) ||
                               (source != seed.current().source && !settings.enable[int(source)])) continue;
                    if (radio::shares_artist(seed, track) || exclude(track) ||
                        !ids.insert(radio::identity(track)).second) continue;
                    result.error.clear();
                    result.method = "本地同歌单推荐";
                    result.tracks.push_back(track);
                    if (result.tracks.size() >= 20) return;
                }
            }
            break;
        }
    }
}
static void refill_radio() {
    constexpr int refill_threshold = 10;
    if (!g_ui.radio_active || g_radio.loading || g_shutdown.load() || platform::ticks() < g_radio.retry_at) return;
    music::Track seed;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (int(g_as.tracks.size()) - g_as.playing - 1 > refill_threshold) return;
        seed = g_as.now_track;
    }
    if (!g_radio.seeds.empty()) { seed = std::move(g_radio.seeds.front()); g_radio.seeds.pop_front(); }
    if (seed.variants.empty()) return;
    const auto generation = g_radio_generation.load();
    auto settings = g_ui.settings;
    for (int i = 0; i < music::kSourceCount; ++i)
        settings.enable[i] = (g_ui.src_mask >> i) & 1u;
    const bool cross_platform_first = g_radio.empty_batches != 0;
    auto seen = g_radio.seen;
    auto recordings = g_radio.recordings;
    g_radio.loading = g_ui.radio_loading = true;
    run_task(
        [seed, generation, settings, cross_platform_first, saved = g_library, seen = std::move(seen), recordings = std::move(recordings)] {
            prov::Host::instance().set_credentials(settings.netease_cookie, settings.qq_cookie);
            net::CancelScope cancel(
                [generation] { return g_shutdown.load() || generation != g_radio_generation.load(); });
            const auto exclude = [&](const music::Track& track) {
                if (seen.count(radio::identity(track))) return true;
                return std::any_of(recordings.begin(), recordings.end(), [&](const auto& previous) {
                    return music::matches_recording(previous, track.current());
                });
            };
            auto result = radio::recommend(seed, settings, cross_platform_first, exclude);
            if (result.tracks.empty() && saved && !net::cancelled())
                recommend_saved_neighbors(result, *saved, seed, settings, exclude);
            if (net::cancelled())
                return;
            post_ui([seed, generation, cross_platform_first, result = std::move(result)]() mutable {
                if (generation != g_radio_generation.load() || !g_ui.radio_active)
                    return;
                g_radio.loading = g_ui.radio_loading = false;
                g_ui.radio_method = result.method;
                if (!result.error.empty()) {
                    g_radio.seeds.push_back(seed);
                    ++g_radio.empty_batches;
                    g_radio.retry_at = platform::ticks() + (g_radio.seeds.size() > 1 ? 1500 : 10000);
                    if (!g_radio.error_shown)
                        toast("漫游电台补歌失败，将稍后重试：" + result.error, 7000);
                    g_radio.error_shown = true;
                    return;
                }
                int added = 0;
                bool queue_changed = false;
                bool paused;
                if (!result.alias.empty())
                    radio_remember(result.alias);
                {
                    std::lock_guard<std::mutex> lock(g_mu);
                    paused = g_as.ps == PlayState::Paused || g_play_ready_paused;
                    std::unordered_set<std::string> queued;
                    for (const auto &track : std::as_const(g_as.tracks))
                        queued.insert(radio::identity(track));
                    std::vector<music::Track> batch;
                    for (auto &track : result.tracks) {
                        if (track.variants.empty() || (track.current().source != music::Source::Local &&
                            !music::is_platform(track.current().source))) continue;
                        const auto uid = radio::identity(track);
                        if (g_radio.seen.count(uid) || !queued.insert(uid).second || !radio_artist_allowed(track))
                            continue;
                        if (std::any_of(batch.begin(), batch.end(), [&](const auto& item) {
                            return music::matches_recording(item, track.current());
                        })) continue;
                        batch.push_back(track);
                        radio_remember(uid);
                        radio_remember_artist(track);
                        g_radio.seeds.push_back(track);
                        g_as.tracks.push_back(std::move(track));
                        ++added;
                    }
                    // 长时间漫游只保留最近 100 首已播队列和有限的去重记录。
                    constexpr int played_history = 100;
                    const int trim = std::max(0, g_as.playing - played_history);
                    if (trim) {
                        g_as.tracks.erase(g_as.tracks.begin(), g_as.tracks.begin() + trim);
                        g_as.playing -= trim;
                    }
                    queue_changed = added || trim;
                    if (queue_changed)
                        ++g_as.tracks_version;
                }
                while (g_radio.seeds.size() > 128)
                    g_radio.seeds.pop_front();
                if (queue_changed)
                    queue_mark_dirty();
                if (added) {
                    g_radio.empty_batches = 0;
                    g_radio.retry_at = 0;
                    g_radio.error_shown = false;
                    if (g_radio.waiting) {
                        g_radio.waiting = false;
                        if (!paused)
                            play_step(1, true);
                    }
                } else {
                    ++g_radio.empty_batches;
                    if (!cross_platform_first)
                        g_radio.seeds.push_back(seed);
                    g_radio.retry_at = platform::ticks() + (g_radio.seeds.empty() ? 30000 : 500);
                    if (g_radio.seeds.empty() && !g_radio.error_shown) {
                        toast("漫游电台暂时没有新的相似歌曲，将稍后重试", 6000);
                        g_radio.error_shown = true;
                    }
                }
            });
        },
        [generation, seed] {
            if (generation != g_radio_generation.load() || !g_ui.radio_active)
                return;
            g_radio.loading = g_ui.radio_loading = false;
            g_radio.seeds.push_back(seed);
            g_radio.retry_at = platform::ticks() + 10000;
            if (!g_radio.error_shown)
                toast("漫游电台补歌失败，将稍后重试", 6000);
            g_radio.error_shown = true;
        });
}

static void replace_queue_and_play(std::vector<music::Track> tracks, int index) {
    if (index < 0 || index >= int(tracks.size())) return;
    stop_radio();
    ++g_recommendation_generation; g_ui.recommendation_loading = false;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        ++g_as.gen; g_play_generation.store(g_as.gen);
        g_as.tracks = std::move(tracks); g_as.playing = -1; g_as.queue_cursor_known = false; ++g_as.tracks_version;
        g_play_next.clear(); g_shuffle_remaining.clear(); g_shuffle_history.clear(); g_shuffle_cursor = -1;
    }
    queue_mark_dirty(); start_play_attempt(index, false, PlaybackTrigger::QueueReplace);
}
static void request_recommendations(const char* method, const std::string& args, std::string label) {
    const auto generation = ++g_recommendation_generation;
    g_ui.recommendation_loading = true;
    const auto settings = g_ui.settings;
    run_task([method = std::string(method), args, label, generation, settings] {
        prov::Host::instance().set_credentials(settings.netease_cookie, settings.qq_cookie);
        net::CancelScope cancel([generation] {
            return g_shutdown.load() || generation != g_recommendation_generation.load();
        });
        std::vector<music::Track> tracks;
        std::string error;
        music::songs_via_provider(music::Source::Netease, method.c_str(), args, tracks, error);
        if (net::cancelled() || g_shutdown.load()) return;
        post_ui([generation, label, tracks = std::move(tracks), error = std::move(error)]() mutable {
            if (generation != g_recommendation_generation.load()) return;
            g_ui.recommendation_loading = false;
            if (!error.empty()) { toast(label + "读取失败：" + error, 7000); return; }
            if (tracks.empty()) { toast(label + "暂无可播放歌曲"); return; }
            toast("开始播放" + label + " · " + std::to_string(tracks.size()) + " 首");
            replace_queue_and_play(std::move(tracks), 0);
        });
    }, [generation, label] {
        if (generation == g_recommendation_generation.load()) {
            g_ui.recommendation_loading = false;
            toast(label + "读取失败，请重试");
        }
    });
}
void daily_recommendations() {
    stop_radio();
    request_recommendations("daily", "{}", "网易云每日推荐");
}
void play_similar(const music::Track& track) {
    if (track.variants.empty()) return;
    if (track.title.empty()) { toast("这首歌曲缺少歌名，无法创建漫游电台"); return; }
    stop_radio();
    ++g_recommendation_generation; g_ui.recommendation_loading = false;
    g_ui.radio_active = true;
    music::Track seed = track;
    bool retained;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        retained = track_uid(track) == g_as.now_uid && g_as.ps != PlayState::Idle && g_as.ps != PlayState::Failed;
        if (retained) seed = g_as.now_track;
        g_as.tracks = std::vector<music::Track>{seed};
        g_as.playing = retained ? 0 : -1; g_as.queue_cursor_known = retained;
        ++g_as.tracks_version;
        g_play_next.clear(); g_shuffle_remaining.clear(); g_shuffle_history.clear(); g_shuffle_cursor = -1;
    }
    cancel_preload(); g_gapless = {};
    radio_remember(radio::identity(seed)); radio_remember_artist(seed); g_radio.seeds.push_back(seed);
    queue_mark_dirty();
    if (!retained) start_play_attempt(0, false, PlaybackTrigger::QueueReplace);
    refill_radio();
    toast(retained ? "漫游电台已开启，当前歌曲继续播放" : "漫游电台已开启，正在补充相似歌曲", 4500);
}
void bilibili_open_parts(const music::Track& track) {
    for (const auto& variant : track.variants) if (variant.source == music::Source::Bilibili) {
        library::Playlist playlist; playlist.source = music::Source::Bilibili;
        playlist.remote_id = variant.id; playlist.name = variant.album.empty() ? variant.title : variant.album;
        playlist.cover = variant.cover_url; playlist_open_remote(std::move(playlist)); return;
    }
}
void playlist_play(int index) {
    std::vector<music::Track> tracks;
    tracks.reserve(g_playlist_view.rows.size());
    int selected = 0;
    for (const int row : g_playlist_view.rows) {
        if (row == index) selected = int(tracks.size());
        tracks.push_back(g_playlist_view.playlist.tracks[size_t(row)]);
    }
    replace_queue_and_play(std::move(tracks), selected);
}
void play_discovery_song(int index) {
    replace_queue_and_play(g_disc_snap.songs, index);
}
void play_search_result(int index) {
    // 点播使用本帧显示的结果，后台新搜索不能把同一索引换成另一首歌。
    replace_queue_and_play(g_snapshot.results, index);
}
void choose_search_source(int index, int variant, bool replay) {
    if (index < 0 || index >= int(g_snapshot.results.size())) return;
    const auto& displayed = g_snapshot.results[size_t(index)];
    if (variant < 0 || variant >= int(displayed.variants.size())) return;
    const auto& selected = displayed.variants[size_t(variant)];
    {
        std::lock_guard<std::mutex> lock(g_mu);
        for (auto& track : g_as.results) {
            if (track_uid(track) != track_uid(displayed)) continue;
            for (size_t i = 0; i < track.variants.size(); ++i) {
                const auto& candidate = track.variants[i];
                if (music::same_variant(candidate, selected)) {
                    track.chosen = int(i); ++g_as.results_version; break;
                }
            }
            break;
        }
    }
    if (replay) {
        auto tracks = g_snapshot.results; tracks[size_t(index)].chosen = variant;
        replace_queue_and_play(std::move(tracks), index);
    }
}
void playlist_choose_source(int index, int variant, bool replay) {
    if (index < 0 || index >= int(g_playlist_view.playlist.tracks.size())) return;
    auto& track = g_playlist_view.playlist.tracks[size_t(index)];
    if (variant < 0 || variant >= int(track.variants.size())) return;
    track.chosen = variant;
    if (replay) playlist_play(index);
}
void playlist_save_view() {
    if (!g_playlist_view.open || g_playlist_view.loading || g_playlist_view.loading_more || !g_playlist_view.error.empty()) return;
    if (music::script_platform(g_playlist_view.playlist.source) &&
        (g_playlist_view.tracks_more || !g_playlist_view.more_error.empty())) {
        library_fetch(g_playlist_view.playlist);
        return;
    }
    const auto generation = g_playlist_generation.load();
    library_edit([playlist = g_playlist_view.playlist](library::Library& next) { next.upsert(playlist); }, [generation] {
        if (generation == g_playlist_generation && !g_playlist_view.catalog_open) {
            g_playlist_view.saved = true;
            g_ui.playlist_rename = g_playlist_view.playlist.name;
        }
        toast("歌单已保存到本地");
    });
}
void library_save_current() {
    library::Playlist playlist;
    playlist.name = music::text::trim(g_ui.local_name);
    if (playlist.name.empty()) { toast("请先输入本地歌单名称"); return; }
    { std::lock_guard<std::mutex> lock(g_mu); playlist.tracks = g_as.tracks; }
    if (playlist.tracks.empty()) { toast("播放队列为空，请先播放歌曲或加入队列"); return; }
    playlist.key = "local#" + std::to_string(platform::ticks());
    library_edit([playlist = std::move(playlist)](library::Library& next) { next.upsert(playlist); },
        [] { g_ui.local_name.clear(); toast("播放队列已保存为本地歌单"); });
}
void library_import_folder(const std::string& folder, bool recursive) {
    if (g_ui.importing_playlist) { toast("正在导入，请稍候"); return; }
    if (music::text::trim(folder).empty()) { toast("请先选择或输入音乐文件夹路径"); return; }
    g_ui.importing_playlist = true;
    const auto epoch = g_library_epoch;
    const auto snapshot = g_library;
    toast("正在扫描音乐文件夹…");
    run_task([folder, recursive, epoch, snapshot] {
        std::string error;
        std::error_code ec;
        const auto canonical = platform::fs::canonical(platform::fs::u8path(folder), ec).u8string();
        const library::Playlist* previous = nullptr;
        for (const auto& item : snapshot->playlists) if (item.local_folder == canonical) { previous = &item; break; }
        auto playlist = library::scan_folder(folder, recursive, error, [] { return g_shutdown.load(); }, previous);
        if (previous) { playlist.key = previous->key; playlist.name = previous->name; }
        if (g_shutdown.load()) return;
        post_ui([playlist = std::move(playlist), error, epoch, snapshot, previous]() mutable {
            if (epoch != g_library_epoch) return;
            g_ui.importing_playlist = false;
            if (!error.empty()) { toast(error, 7000); return; }
            const auto count = playlist.tracks.size();
            auto applied = std::make_shared<bool>(false);
            library_edit([playlist = std::move(playlist), snapshot, previous, applied](library::Library& next) {
                if (!previous) { next.upsert(playlist); *applied = true; return; }
                for (auto& current : next.playlists) if (current.key == previous->key) {
                    if (current.local_folder != previous->local_folder || current.recursive != previous->recursive ||
                        current.files != previous->files || !current.tracks.shares_storage_with(previous->tracks)) return;
                    current.tracks = playlist.tracks; current.files = playlist.files;
                    current.cover = playlist.cover; current.recursive = playlist.recursive;
                    *applied = true; return;
                }
            }, [count, applied] { toast(*applied ? "已导入 " + std::to_string(count) + " 首本地歌曲" : "扫描期间歌单已修改，已保留编辑；可重新扫描"); });
        });
    }, [epoch] { if (epoch == g_library_epoch) g_ui.importing_playlist = false; });
}
void library_relocate() {
    if (!g_playlist_view.saved || g_ui.importing_playlist) return;
    const auto folder = music::text::trim(g_ui.local_folder);
    if (folder.empty()) { toast("请先选择新的音乐文件夹"); return; }
    auto playlist = g_playlist_view.playlist;
    const auto epoch = g_library_epoch;
    g_ui.importing_playlist = true;
    run_task([playlist = std::move(playlist), folder, epoch]() mutable {
        std::string error;
        auto scanned = library::scan_folder(folder, true, error, [] { return g_shutdown.load(); });
        size_t restored = 0, missing = 0;
        if (error.empty()) {
            std::map<std::string, std::vector<const music::Track*>> names;
            std::map<std::string, const music::Track*> paths;
            for (const auto& track : static_cast<const library::SharedTracks&>(scanned.tracks)) {
                names[platform::fs::u8path(track.current().id).filename().u8string()].push_back(&track);
                paths.emplace(library::local_path_key(platform::fs::u8path(track.current().id)), &track);
            }
            for (auto& track : playlist.tracks) {
                if (track.variants.empty() || track.current().source != music::Source::Local || platform::exists(track.current().id)) continue;
                const music::Track* replacement = nullptr;
                if (!playlist.local_folder.empty()) {
                    const auto relative = platform::fs::u8path(track.current().id).lexically_relative(platform::fs::u8path(playlist.local_folder));
                    if (!relative.empty() && *relative.begin() != "..") {
                        const auto wanted = platform::fs::u8path(scanned.local_folder) / relative;
                        const auto found_path = paths.find(library::local_path_key(wanted));
                        if (found_path != paths.end()) replacement = found_path->second;
                    }
                }
                const auto found = names.find(platform::fs::u8path(track.current().id).filename().u8string());
                if (!replacement && found != names.end() && found->second.size() == 1) replacement = found->second.front();
                if (replacement) { track = *replacement; ++restored; } else ++missing;
            }
            if (!missing && !playlist.local_folder.empty()) { playlist.local_folder = scanned.local_folder; playlist.files = std::move(scanned.files); }
        }
        post_ui([playlist = std::move(playlist), error, epoch, restored, missing]() mutable {
            if (epoch != g_library_epoch) return;
            g_ui.importing_playlist = false;
            if (!error.empty()) { toast(error, 7000); return; }
            library_edit([playlist = std::move(playlist)](library::Library& next) {
                if (playlist.key == "favorites") next.playlists.front() = playlist; else next.upsert(playlist);
            }, [restored, missing] {
                toast("已重新关联 " + std::to_string(restored) + " 首；仍有 " + std::to_string(missing) + " 首缺失或重名，保留原条目", 7000);
            });
        });
    }, [epoch] { if (epoch == g_library_epoch) g_ui.importing_playlist = false; });
}
void library_fetch(library::Playlist playlist) {
    if (g_ui.importing_playlist) { toast("正在保存在线歌单，请稍候"); return; }
    if (playlist.source == music::Source::QQ && !playlist.remote_owner.empty() && playlist.remote_owner != g_ui.qq_uin) {
        toast("请登录保存此歌单时使用的 QQ 账号"); return;
    }
    g_ui.importing_playlist = true;
    const auto epoch = g_library_epoch;
    const auto settings = g_ui.settings;
    const auto uin = g_ui.qq_uin;
    toast("正在保存在线歌单…");
    run_task([playlist = std::move(playlist), settings, uin, epoch]() mutable {
        net::CancelScope cancel([] { return g_shutdown.load(); });
        std::string error;
        ne::Playlist ne_metadata;
        qq::Playlist qq_metadata;
        std::vector<music::Track> tracks;
        if (playlist.source == music::Source::Bilibili) {
            auto parts = music::bilibili_parts(playlist.remote_id, error);
            tracks = std::move(parts.tracks);
            if (!parts.title.empty()) playlist.name = parts.title;
            if (!parts.cover.empty()) playlist.cover = parts.cover;
        } else if (music::script_platform(playlist.source)) {
            tracks = music::board_tracks(playlist.source, playlist.remote_id, 10000, error);
        } else tracks = playlist.source == music::Source::Netease ?
            ne::fetch_playlist(settings.netease_cookie, playlist.remote_id, error, 15000, &ne_metadata) :
            qq::fetch_playlist(settings.qq_cookie, playlist.remote_id, uin, error, 15000, playlist.remote_owner.empty(), &qq_metadata);
        const auto name = playlist.source == music::Source::Netease ? ne_metadata.name : qq_metadata.name;
        const auto cover = playlist.source == music::Source::Netease ? ne_metadata.cover : qq_metadata.cover;
        if (!name.empty()) playlist.name = name;
        if (!cover.empty()) playlist.cover = cover;
        if (error.empty() && tracks.empty()) error = "歌单没有可读取的曲目";
        if (error.empty()) {
            playlist.tracks = std::move(tracks);
            if (playlist.cover.empty()) playlist.cover = playlist.tracks.front().cover_url;
        }
        post_ui([playlist = std::move(playlist), error, epoch]() mutable {
            if (epoch != g_library_epoch) return;
            g_ui.importing_playlist = false;
            if (!error.empty()) { toast("保存歌单失败：" + error, 7000); return; }
            const auto key = playlist.key;
            library_edit([playlist = std::move(playlist)](library::Library& next) { next.upsert(playlist); },
                [key] {
                    if (g_playlist_view.open && g_playlist_view.playlist.key == key && !g_playlist_view.catalog_open) {
                        g_playlist_view.saved = true; g_playlist_view.tracks_more = false;
                        g_playlist_view.more_error.clear(); g_playlist_view.library_revision = ~0u;
                    }
                    g_ui.playlist_link.clear(); toast("在线歌单已完整保存到本地");
                });
        });
    }, [epoch] { if (epoch == g_library_epoch) g_ui.importing_playlist = false; });
}
void library_import_link() {
    library::Playlist playlist;
    if (!library::parse_link(g_ui.playlist_link, playlist.source, playlist.remote_id)) {
        toast("支持网易云、QQ、酷我、酷狗、咪咕的官方完整歌单链接；短链接请先在浏览器展开", 6500); return;
    }
    playlist.key = std::string(music::source_key(playlist.source)) + "#" + playlist.remote_id;
    playlist.name = std::string(music::source_name(playlist.source)) + "歌单 " + playlist.remote_id;
    library_fetch(std::move(playlist));
}
void library_save_remote(int site, int index) {
    library::Playlist playlist;
    if (site == 1) {
        if (index < 0 || index >= int(g_qq_snap.playlists.size())) return;
        const auto& p = g_qq_snap.playlists[size_t(index)];
        playlist.source = music::Source::QQ; playlist.remote_id = p.dirid;
        playlist.name = p.name; playlist.cover = p.cover; playlist.remote_owner = g_ui.qq_uin;
    } else {
        if (index < 0 || index >= int(g_ne_snap.playlists.size())) return;
        const auto& p = g_ne_snap.playlists[size_t(index)];
        playlist.source = music::Source::Netease; playlist.remote_id = p.id;
        playlist.name = p.name; playlist.cover = p.cover;
    }
    playlist.key = std::string(music::source_key(playlist.source)) + "#" +
        (playlist.remote_owner.empty() ? "" : playlist.remote_owner + "#") + playlist.remote_id;
    library_fetch(std::move(playlist));
}

#ifdef __ANDROID__
void close_mobile_account() {
    ++g_ui.account_request;
    g_ui.account_site = -1;
    g_ui.account_pending = false;
    g_ui.account_input.clear();
    g_ui.account_error.clear();
}

void validate_mobile_account() {
    const int site = g_ui.account_site;
    if ((site != 0 && site != 1) || g_ui.account_pending) return;
    const auto& input = g_ui.account_input;
    std::string cookie, uid;
    g_ui.account_error.clear();
    if (!login::parse_credentials(login_site(site), "{\"cookie\":" + lx::detail::js_quote(input) + "}",
                                  cookie, uid, g_ui.account_error)) return;
    const auto ticket = ++g_ui.account_request;
    g_ui.account_pending = true;
    const auto failed = [ticket] {
        if (ticket != g_ui.account_request) return;
        g_ui.account_pending = false;
        g_ui.account_error = "未能读取该账号的歌单，请检查网络和登录有效期后重试。";
    };
    run_task([ticket, site, cookie, uid] {
        // Reuse the verified profile and its playlist list. No second fetch is needed.
        qq::Profile qq_profile;
        ne::Profile ne_profile;
        if (site == 1) qq_profile = qq::fetch_profile(cookie, uid, 7000);
        else ne_profile = ne::fetch_profile(cookie, {}, 7000);
        if (g_shutdown.load()) return;
        if (site == 1 ? !qq_profile.ok() : !ne_profile.ok()) {
            // Profile errors are local descriptions only. Never show a server response body.
            post_ui([ticket, message = site == 1 ? qq_profile.error : ne_profile.error] {
                if (ticket != g_ui.account_request) return;
                g_ui.account_pending = false;
                g_ui.account_error = message;
            });
            return;
        }
        post_ui([ticket, site, cookie, qq_data = std::move(qq_profile), ne_data = std::move(ne_profile)]() mutable {
            if (ticket != g_ui.account_request || g_ui.account_site != site) return;
            if (site == 1) {
                std::lock_guard<std::mutex> lock(g_qq.m);
                g_ui.settings.qq_cookie = g_qq.cookie = cookie;
                g_ui.qq_uin = g_qq.uin = qq_data.uin;
                g_qq.nickname = std::move(qq_data.nickname);
                g_qq.playlists = std::move(qq_data.playlists);
                ++g_qq.playlists_revision;
                g_qq.err.clear(); g_qq.loading = false; g_qq.logged = true;
            } else {
                std::lock_guard<std::mutex> lock(g_ne.m);
                g_ui.settings.netease_cookie = g_ne.cookie = cookie;
                g_ui.ne_uid = g_ne.uid = ne_data.uid;
                g_ne.nickname = std::move(ne_data.nickname);
                g_ne.playlists = std::move(ne_data.playlists);
                ++g_ne.playlists_revision;
                g_ne.err.clear(); g_ne.loading = false; g_ne.logged = true;
            }
            close_mobile_account();
            g_ui.config_dirty = true;
            toast(site == 1 ? "已读取 QQ 音乐歌单" : "已读取网易云音乐歌单");
        });
    }, failed);
}
#endif
void begin_login(int site) {
    if (site < 0 || site >= 2) return;
    if (g_wait_login_site.load() >= 0) { toast("已有登录连接正在进行，请先完成或取消"); return; }
#ifdef __ANDROID__
    close_mobile_account();
    g_ui.account_site = site;
#else
    g_wait_login_site.store(site);
    login::start(login_site(site));
#endif
}

void clear_data(ClearAction action) {
    if (action == ClearAction::Cookies) {
#ifdef __ANDROID__
        close_mobile_account();
#endif
        g_wait_login_site.store(-1);
        login::forget(login::Site::QQ); login::forget(login::Site::NetEase);
        {
            std::lock_guard<std::mutex> lock(g_qq.m);
            g_qq.cookie.clear(); g_qq.uin.clear(); g_qq.nickname.clear(); g_qq.playlists.clear();
            ++g_qq.playlists_revision;
            g_qq.err.clear(); g_qq.logged = false; g_qq.loading = false;
        }
        {
            std::lock_guard<std::mutex> lock(g_ne.m);
            g_ne.cookie.clear(); g_ne.uid.clear(); g_ne.nickname.clear(); g_ne.playlists.clear();
            ++g_ne.playlists_revision;
            g_ne.err.clear(); g_ne.logged = false; g_ne.loading = false;
        }
        g_ui.settings.qq_cookie.clear(); g_ui.settings.netease_cookie.clear();
        g_ui.qq_uin.clear(); g_ui.ne_uid.clear();
        g_ui.config_dirty = true;
        toast(save_config() ? "已清除两个账号的登录信息；浏览器中的登录不受影响" : "账号已退出，但配置文件保存失败，请检查配置目录权限", 6500);
    } else if (action == ClearAction::Library) {
        g_undo.clear(); g_ui.restore_preview_open = false;
        ++g_library_epoch; // 先拒绝清理前启动的导入，清理动作仍与已有写入串行。
        library_edit([](library::Library& next) { next.reset(); }, [] {
            g_library_writable = true; playlist_home();
            g_ui.importing_playlist = false; g_ui.playlist_link.clear(); g_ui.local_name.clear();
            toast("已清除本地收藏、保存的歌单及在线快照");
        }, true);
    } else if (action == ClearAction::Queue) {
        queue_clear();
        toast(queue_save() ? "已清空当前列表；正在播放的歌曲可继续播放" : "列表已清空，但保存失败，请检查配置目录权限", 6500);
    } else if (action == ClearAction::Cache) {
        cancel_preload();
        std::unique_lock<std::shared_mutex> cache_write(g_play_cache_mutex, std::try_to_lock);
        std::string keep;
        {
            std::lock_guard<std::mutex> lock(g_mu);
            if (g_as.ps == PlayState::Playing || g_as.ps == PlayState::Paused || g_as.ps == PlayState::Ready)
                keep = "track-" + std::to_string(g_as.gen) + ".";
        }
        if (!keep.empty() && g_current_media) {
            const auto name = platform::fs::u8path(g_current_media->converted).filename().u8string();
            keep = name.substr(0, name.find('.')) + ".";
        }
        const auto result = cache::clear_audio(platform::cache_root(), platform::process_id(), keep, cache_write.owns_lock());
        g_covers.clear();
        toast("已清理 " + std::to_string(result.files) + " 个音频缓存（" + fmt_size((long long)result.bytes) + "）及封面缓存" +
            (result.kept ? "；使用中的文件已保留" : "") + (result.errors ? "；部分文件未能删除" : ""), 7500);
    }
}

void check_updates(bool notify) {
    if (g_update.view.status == UpdateStatus::Installed) { if (notify) toast("新版已安装，请重新启动播放器", 6000); return; }
    if (g_update.view.status == UpdateStatus::Checking || g_update.view.status == UpdateStatus::Downloading ||
        g_update.view.status == UpdateStatus::Installing) return;
    g_update.view.status = UpdateStatus::Checking;
    g_update.view.message = "正在检查 GitHub 正式版…";
    run_task([notify] {
        UpdateView result;
        try {
            net::Request request;
            request.url = updates::kApi;
            request.headers = {"Accept: application/vnd.github+json"};
            request.timeout_ms = 5000; request.follow_redirects = false;
            const auto response = net::execute(request);
#ifdef _WIN32
            result = updates::parse_release(response, AINO_PLAYER_RELEASE_VERSION, updates::asset_suffix(), platform::windows_installed_player());
#elif defined(__linux__) && !defined(__ANDROID__)
            const auto channel = platform::package_channel();
            result = updates::parse_release(response, AINO_PLAYER_RELEASE_VERSION,
                std::string(updates::asset_suffix()).empty() ? "" : platform::package_suffix(channel));
#else
            result = updates::parse_release(response, AINO_PLAYER_RELEASE_VERSION, updates::asset_suffix());
#endif
#if defined(__linux__) && !defined(__ANDROID__)
            result.package_command = platform::package_update_command(channel);
            if (!result.package_command.empty()) {
                result.installer = false;
                if (result.status == UpdateStatus::Available) result.message = "发现新版，请使用系统包管理器升级。未配置软件源或同步未完成时，可直接下载包";
            }
#endif
        } catch (...) { result.status = UpdateStatus::Failed; result.message = "检查更新失败，请稍后重试"; }
        post_ui([result = std::move(result), notify]() mutable {
            g_update.view = std::move(result);
            if (g_update.view.status == UpdateStatus::Available) toast("发现新版本 " + g_update.view.version + "，请在设置 → 通用 → 检查更新中查看升级方式", 7000);
            else if (notify) toast(g_update.view.message, 5000);
        });
    }, [] {
        g_update.view.status = UpdateStatus::Failed;
        g_update.view.message = "检查更新失败，请重试；完整原因见通知";
    });
}
void download_update_package() {
    const auto url = !g_update.view.asset_url.empty() ? g_update.view.asset_url :
        !g_update.view.release_url.empty() ? g_update.view.release_url : std::string(updates::kReleases);
    if (!platform::open_browser(url)) toast("无法打开默认浏览器，请检查浏览器设置");
}
void cancel_update_download() {
    if (g_update.view.status != UpdateStatus::Downloading) return;
    g_update.cancel.store(true);
    g_update.view.message = "正在取消下载，旧版仍可使用…";
}
void open_update(bool download) {
    if (download && !g_update.view.package_command.empty()) {
        toast("请在终端执行：" + g_update.view.package_command, 10000); return;
    }
#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__))
    if (download && g_update.view.installer) {
        if (g_update.view.status != UpdateStatus::Available) return;
#ifdef __linux__
        if (!platform::deb_installer_available()) {
            g_update.view.message = "系统缺少 pkexec 或 apt-get，已改用浏览器下载；请通过系统软件安装工具安装，无需卸载旧版";
            toast(g_update.view.message, 7000); download_update_package(); return;
        }
#endif
        const auto release = g_update.view;
        if (!updates::verified_asset(release)) {
            toast("安装包缺少有效的 SHA-256 信息，请从 GitHub 发布页下载", 6000); return;
        }
        g_update.cancel.store(false);
        g_update.view.status = UpdateStatus::Downloading; g_update.view.progress = 0;
        g_update.view.message = "正在下载安装包并校验 SHA-256…";
        run_task([release] {
            const auto tag = release.version.front() == 'v' ? release.version : "v" + release.version;
#ifdef _WIN32
            const auto path = platform::join(g_temp_dir, "aino-update-" + tag + ".exe");
#else
            const auto path = platform::join(g_temp_dir, "aino-update-" + tag + ".deb");
#endif
            std::string error;
            bool ok = false, too_large = false;
            try {
                int previous = -1;
                ok = net::download(release.asset_url, path, {}, [&](long long received, long long) {
                    if (received > release.asset_size) { too_large = true; g_update.cancel.store(true); return; }
                    const int progress = int(received * 100 / release.asset_size);
                    if (progress != previous) {
                        previous = progress;
                        post_ui([progress] { g_update.view.progress = progress; });
                    }
                }, g_update.cancel, error, 60000);
                if (ok) ok = platform::file_size(path) == release.asset_size &&
                             platform::sha256_file(path) == release.digest.substr(7);
                if (!ok && error.empty()) error = "安装包大小或 SHA-256 校验不符";
            } catch (...) { ok = false; error = "安装包下载失败，请稍后重试"; }
            if (!ok || g_update.cancel.load()) {
                platform::remove(path);
                if (too_large) error = "安装包超过发布声明的大小，已停止下载，请从发布页核对";
                else if (g_update.cancel.load()) error = "已取消更新下载，旧版仍可使用";
                post_ui([error] { g_update.view.status = UpdateStatus::Available; g_update.view.message = error; toast(error, 7000); });
                return;
            }
#ifdef _WIN32
            post_ui([path] {
                if (g_update.cancel.load() || g_shutdown.load()) {
                    platform::remove(path);
                    g_update.view.status = UpdateStatus::Available;
                    g_update.view.message = "已取消更新下载，旧版仍可使用";
                    return;
                }
                if (!g_host.close || !platform::launch_installer(path)) {
                    g_update.view.status = UpdateStatus::Available; g_update.view.message = "无法启动安装器，请重试或从发布页下载";
                    platform::remove(path); return;
                }
                g_update.view.status = UpdateStatus::Installing;
                g_update.view.message = "安装器已启动，正在保存配置并退出…";
                g_host.close();
            });
#else
            post_ui([path] {
                if (g_update.cancel.load() || g_shutdown.load()) {
                    platform::remove(path);
                    g_update.view.status = UpdateStatus::Available;
                    g_update.view.message = "已取消更新下载，旧版仍可使用";
                    return;
                }
                g_update.view.status = UpdateStatus::Installing;
                g_update.view.message = "请完成系统授权窗口，正在覆盖升级。安装期间退出会等待安装结束…";
                // 在 UI 线程结束可取消阶段，再提交安装任务，避免“已取消”之后仍开始系统安装。
                run_task([path] {
                    const auto data_dir = platform::config_dir();
                    const auto log = platform::join(data_dir.empty() ? g_temp_dir : data_dir, "update-install.log");
                    const int code = platform::install_deb(path, log);
                    platform::remove(path);
                    post_ui([code, log] {
                        g_update.view.status = code == 0 ? UpdateStatus::Installed : UpdateStatus::Available;
                        g_update.view.message = code == 0 ? "新版已安装，请从应用菜单启动新版；当前便携文件不会被替换，配置和歌单会保留" :
                            code == 126 ? "已取消系统授权，旧版仍可使用" :
                            "安装未完成（退出码 " + std::to_string(code) + "），无需卸载旧版。详情见 " + log;
                        toast(g_update.view.message, 8000);
                    });
                }, [path] {
                    platform::remove(path);
                    g_update.view.status = UpdateStatus::Available;
                    g_update.view.message = "安装未完成，请重试；完整原因见通知";
                });
            });
#endif
        }, [] {
            g_update.view.status = UpdateStatus::Available;
            g_update.view.message = "更新未完成，请重试或从发布页下载；完整原因见通知";
        });
        return;
    }
#endif
    if (download) { download_update_package(); return; }
    const auto url =
        !g_update.view.release_url.empty() ? g_update.view.release_url : std::string(updates::kReleases);
    if (!platform::open_browser(url)) toast("无法打开默认浏览器，请检查浏览器设置");
}
void open_project(ProjectLink link) {
    std::string url = project::github;
    if (link == ProjectLink::Issues) url += "/issues";
    else if (link == ProjectLink::License) url += "/blob/master/LICENSE";
    else if (link == ProjectLink::Dependencies) url += "/blob/master/vendor/README.md";
    if (!platform::open_browser(url)) toast("无法打开默认浏览器");
}
const cover::Image& brand_icon() {
    static const cover::Image icon = [] {
        cover::Image image;
        cover::detail::decode(std::vector<uint8_t>(std::begin(brand::png), std::end(brand::png)), 64, image);
        return image;
    }();
    return icon;
}

static std::array<LoginView, 3> g_login_view;
static LyricView g_lyric_view;
static StoragePaths g_paths;
ViewModel view_model() {
    static std::shared_ptr<const library::Library> indexed;
    static library::FavoriteIndex favorites;
    static unsigned indexed_revision = ~0u;
    if (indexed != g_library || indexed_revision != g_library_revision) {
        favorites = library::FavoriteIndex(g_library->playlists.front().tracks);
        indexed = g_library;
        indexed_revision = g_library_revision;
    }
    return {g_ui, g_snapshot, *g_library, g_qq_snap, g_ne_snap, g_disc_snap, g_playlist_search_snap, g_dls_snap,
        g_login_view, g_lyric_view, g_paths, g_update.view, g_playlist_view, g_sync_site.load(), g_sync_index.load(), g_toast_until.load(), g_library, g_library_revision, favorites};
}
bool initialize(bool smoke_test) {
#ifdef __ANDROID__
    // A fresh Activity can be created in the same process after shutdown joined all workers.
    if (g_shutdown.exchange(false)) {
        background::accepting = true;
        background::work_queue.closing = false;
        g_folder_cancel.store(false);
        g_lyric_cancel.store(false);
    }
#endif
    net::shutdown_signal = &g_shutdown;
    if (!smoke_test) config::load(g_ui);
    if (!smoke_test) {
        g_ui.webdav = webdav::Store::instance().get();
        if (!webdav::Store::instance().store_error().empty())
            toast(webdav::Store::instance().store_error(), 8000);
    }
    g_prefer_downloaded.store(g_ui.prefer_downloaded);
    g_auto_backup.store(g_ui.auto_backup && !smoke_test);
    if (!smoke_test) downloads_load();
    g_player.set_device(g_ui.output_device);
    g_player.set_volume(int(g_ui.volume));
    g_player.set_normalization(g_ui.normalize_volume);
    g_player.set_smoothing(g_ui.smooth_playback); g_player.set_device_pause(g_ui.pause_on_disconnect);
    g_player.set_equalizer(g_ui.equalizer);
    std::string library_error;
    if (!smoke_test) g_library_writable = g_library->load(library_path(), library_error);
    ++g_library_revision;
    if (!library_error.empty()) toast(library_error, 10000);
    g_temp_dir = platform::temp_dir();
    if (g_temp_dir.empty()) { std::fprintf(stderr, "Cannot create cache directory\n"); return false; }

    g_paths = {platform::config_dir(), platform::cache_root(), g_temp_dir};
    return true;
}
void start(HostCallbacks host) {
    g_host = std::move(host);
    g_win = &g_host;
    g_covers.set_notifier([] { if (g_win) g_win->wake(); });
    // 上次登录过就直接拉歌单（后台，不挡首屏）
    if (!g_ui.settings.qq_cookie.empty()) {
        {
            std::lock_guard<std::mutex> lk(g_qq.m);
            g_qq.cookie = g_ui.settings.qq_cookie;
            g_qq.uin = g_ui.qq_uin;
#ifdef __ANDROID__
            g_qq.logged = false;
#else
            g_qq.logged = true;
#endif
        }
        qq_refresh();
    }
    if (!g_ui.settings.netease_cookie.empty()) {
        {
            std::lock_guard<std::mutex> lk(g_ne.m);
            g_ne.cookie = g_ui.settings.netease_cookie;
            g_ne.uid = g_ui.ne_uid;
#ifdef __ANDROID__
            g_ne.logged = false;
#else
            g_ne.logged = true;
#endif
        }
        ne_refresh();
    }
    // 播放/缓冲/检索期间的刷新泵：只在需要时 wake()，其余时间主循环睡着
    background::service([] {
        unsigned long long toast_seen = 0, timer_seen = 0, memory_seen = platform::ticks(), downloads_seen = 0;
        while (!g_shutdown.load()) {
            bool busy = false;
            {
                std::lock_guard<std::mutex> lk(g_mu);
                busy = background::error_pending.load() || g_wait_login_site.load() >= 0 || login::state(login::Site::QQ).return_requested.load() ||
                       login::state(login::Site::NetEase).return_requested.load() || g_as.searching || g_as.ps == PlayState::Playing || g_as.ps == PlayState::Buffering ||
                       g_as.ps == PlayState::Resolving;
            }
            const unsigned long long now = platform::ticks();
            if (g_covers.retry_due(now) && g_win) g_win->wake();
            if (now > downloads_seen + 2000 && now >= g_download_save_after.load() && !g_download_save_running.load()) {
                downloads_seen = now; bool dirty;
                { std::lock_guard<std::mutex> lock(g_dlm); dirty = g_download_writable && g_download_persist_revision != g_download_saved_revision; }
                if (dirty && !g_download_save_running.exchange(true)) run_task([] {
                    struct Done { ~Done() { g_download_save_running.store(false); } } done;
                    downloads_save();
                }, [] { g_download_save_running.store(false); });
            }
            // 暂停且无输入时也维护缓存；先补一帧更新可见封面的访问时间，再回收离屏资源。
            if (now >= memory_seen + 30000) { if (g_win) g_win->wake(); memory_seen = now; }
            if (g_sleep_deadline.load()) {
                if (now >= timer_seen + 1000) { if (g_win) g_win->wake(); timer_seen = now; }
            } else timer_seen = 0;
            const unsigned long long until = g_toast_until.load();
            if (now < until) {
                busy = true;
                toast_seen = until;
            } else if (toast_seen != 0) {
                toast_seen = 0;
                if (g_win) g_win->wake();   // toast 刚过期，补一帧把它擦掉
            }
            if (busy && g_win) g_win->wake();
            // 歌词滚动保留高帧率；普通进度刷新按实际需要降频。
            const int fps = g_fps_hint.load();
            // 刷新泵和绘制在不同线程，慢帧不应让后台线程反而更频繁地唤醒窗口。
            const int wait = fps > 0 ? 1000 / fps : busy ? 90 : 250;
            platform::sleep_ms(wait);
        }
    });

}
static void refresh_watched_folders() {
    static unsigned long long checked_at = 0;
    static bool running = false;
    static std::map<std::string, std::string> last_errors;
    if (!g_ui.watch_folders || running || g_ui.importing_playlist || platform::ticks() < checked_at + 30000) return;
    checked_at = platform::ticks(); running = true;
    const auto snapshot = g_library;
    const auto epoch = g_library_epoch;
    run_task([snapshot, epoch] {
        std::vector<library::Playlist> updates;
        std::map<std::string, std::string> errors;
        for (const auto& original : snapshot->playlists) {
            if (g_shutdown.load()) return;
            if (original.local_folder.empty()) continue;
            std::string error;
            auto scanned = library::scan_folder(original.local_folder, original.recursive, error, [] { return g_shutdown.load(); }, &original);
            errors[original.key] = error;
            if (error.empty() && (scanned.files != original.files || scanned.tracks.size() != original.tracks.size())) {
                scanned.key = original.key; updates.push_back(std::move(scanned));
            }
        }
        post_ui([snapshot, epoch, updates = std::move(updates), errors = std::move(errors)]() mutable {
            running = false;
            if (epoch != g_library_epoch || !g_ui.watch_folders) return;
            for (const auto& error : errors) {
                if (!error.second.empty() && last_errors[error.first] != error.second) toast("自动刷新：" + error.second, 7000);
                last_errors[error.first] = error.second;
            }
            if (updates.empty()) return;
            library_edit([updates = std::move(updates), snapshot](library::Library& next) {
                for (const auto& update : updates) for (auto& current : next.playlists) if (current.key == update.key) {
                    const auto old = std::find_if(snapshot->playlists.begin(), snapshot->playlists.end(), [&](const auto& p) { return p.key == update.key; });
                    if (old == snapshot->playlists.end() || current.local_folder != old->local_folder ||
                        current.recursive != old->recursive || current.files != old->files ||
                        !current.tracks.shares_storage_with(old->tracks)) break;
                    current.tracks = update.tracks; current.files = update.files; current.cover = update.cover;
                    break;
                }
            });
        });
    }, [] { running = false; });
}
struct QuickIndex {
    struct Entry { const music::Track* track = nullptr; std::string key, title, detail, folded, title_folded; int kind = 0; };
    std::shared_ptr<const library::Library> library;
    library::SharedTracks queue;
    unsigned revision = 0; int queue_revision = -1;
    std::vector<Entry> entries;
};
struct QuickRequest { std::string query; std::shared_ptr<const library::Library> library; library::SharedTracks queue; unsigned revision; int queue_revision; unsigned serial; };
static std::mutex g_quick_mutex;
static std::shared_ptr<QuickRequest> g_quick_pending;
static std::shared_ptr<QuickIndex> g_quick_index;
static std::atomic<unsigned> g_quick_serial{0};
static bool g_quick_worker = false, g_quick_failed = false;
void refresh_quick_search() {
    static std::string last_query; static unsigned last_library = ~0u; static int last_queue = -1; static bool opened = false;
    if (!g_ui.quick_open) {
        if (opened) { ++g_quick_serial; std::lock_guard<std::mutex> lock(g_quick_mutex); g_quick_pending.reset(); g_quick_index.reset(); g_ui.quick_results.clear(); g_ui.quick_loading = false; }
        g_ui.quick_cursor = 0; g_ui.quick_scroll_to_top = true;
        opened = false; return;
    }
    if (opened && last_query == g_ui.quick_query && last_library == g_library_revision && last_queue == g_snapshot.tracks_version && !g_quick_failed) return;
    g_quick_failed = false;
    g_ui.quick_cursor = 0; g_ui.quick_scroll_to_top = true;
    opened = true; last_query = g_ui.quick_query; last_library = g_library_revision; last_queue = g_snapshot.tracks_version;
    auto request = std::make_shared<QuickRequest>(QuickRequest{last_query, g_library, g_snapshot.tracks, last_library, last_queue, ++g_quick_serial});
    g_ui.quick_loading = true;
    { std::lock_guard<std::mutex> lock(g_quick_mutex); g_quick_pending = request; if (g_quick_worker) return; g_quick_worker = true; }
    run_task([] {
        for (;;) {
            std::shared_ptr<QuickRequest> request; std::shared_ptr<QuickIndex> index;
            { std::lock_guard<std::mutex> lock(g_quick_mutex); if (!g_quick_pending) { g_quick_worker = false; return; } request = std::move(g_quick_pending); index = g_quick_index; }
            const auto cancelled = [&] { return g_shutdown.load() || request->serial != g_quick_serial.load(); };
            if (!index || index->revision != request->revision || index->queue_revision != request->queue_revision) {
                index = std::make_shared<QuickIndex>(); index->library = request->library; index->queue = request->queue;
                index->revision = request->revision; index->queue_revision = request->queue_revision;
                std::set<std::string> songs, artists;
                const auto add = [&](const music::Track& t) {
                    if (cancelled() || t.variants.empty()) return;
                    if (songs.insert(track_uid(t)).second) index->entries.push_back({&t, {}, t.title, t.artist + " · " + t.album,
                        music::text::lower_ascii(t.title + " " + t.artist + " " + t.album), music::text::lower_ascii(t.title), 0});
                    if (!t.artist.empty() && music::catalog_supported(t.current().source) && artists.insert(t.artist).second)
                        index->entries.push_back({&t, {}, t.artist, "歌手", music::text::lower_ascii(t.artist), music::text::lower_ascii(t.artist), 2});
                };
                for (const auto& p : index->library->playlists) {
                    if (cancelled()) break;
                    index->entries.push_back({nullptr, p.key, p.name, "本地歌单 · " + std::to_string(p.tracks.size()) + " 首", music::text::lower_ascii(p.name), music::text::lower_ascii(p.name), 1});
                    for (const auto& t : p.tracks) { if (cancelled()) break; add(t); }
                }
                for (const auto& t : std::as_const(index->queue)) { if (cancelled()) break; add(t); }
                for (const auto& t : index->library->recent) add(t);
                { std::lock_guard<std::mutex> lock(g_quick_mutex); if (!cancelled()) g_quick_index = index; }
            }
            if (cancelled()) continue;
            const auto query = music::text::lower_ascii(music::text::trim(request->query));
            std::array<std::vector<std::pair<int, size_t>>, 3> matches;
            for (size_t i = 0; i < index->entries.size() && !cancelled(); ++i) {
                const auto& e = index->entries[i]; if (e.folded.find(query) == std::string::npos) continue;
                const int score = e.title_folded == query ? 0 : e.title_folded.rfind(query, 0) == 0 ? 1 : e.title_folded.find(query) != std::string::npos ? 2 : 3;
                auto& bucket = matches[size_t(e.kind)]; auto at = std::upper_bound(bucket.begin(), bucket.end(), std::make_pair(score, i));
                if (bucket.size() < 20 || at != bucket.end()) { bucket.insert(at, {score, i}); if (bucket.size() > 20) bucket.pop_back(); }
            }
            std::vector<std::pair<int, size_t>> ranked; for (auto& bucket : matches) ranked.insert(ranked.end(), bucket.begin(), bucket.end());
            std::sort(ranked.begin(), ranked.end()); std::vector<QuickResult> results;
            for (const auto& match : ranked) { const auto& e = index->entries[match.second]; results.push_back({e.track ? *e.track : music::Track{}, e.key, e.kind, e.title, e.detail}); }
            post_ui([serial = request->serial, results = std::move(results)]() mutable {
                if (serial != g_quick_serial.load() || !g_ui.quick_open) return;
                g_ui.quick_results = std::move(results); g_ui.quick_loading = false;
                g_ui.quick_cursor = 0; g_ui.quick_scroll_to_top = true;
            });
        }
    }, [] { std::lock_guard<std::mutex> lock(g_quick_mutex); g_quick_worker = false; g_ui.quick_loading = false; g_quick_failed = true; });
}
void refresh_covers() { g_covers.retry_failed(); toast("已重试失败封面"); }
void tick() {
        // 先认领音频线程已完成的衔接，再处理会编辑队列或取消预加载的 UI 消息。
        adopt_gapless_transition();
        refresh_quick_search();
        g_player.set_smoothing(g_ui.smooth_playback);
        g_player.set_device_pause(g_ui.pause_on_disconnect);
        g_prefer_downloaded.store(g_ui.prefer_downloaded);
        g_auto_backup.store(g_ui.auto_backup);
        (void)undo_action_label();
        if (!g_ui.restore_preview_open && g_restore_library) { g_restore_library.reset(); g_restore_preferences = {}; }
        if (!g_ui.lyric_match_open && g_ui.lyric_match_loading) { ++g_lyric_match_generation; g_ui.lyric_match_loading = false; }
        if (!g_ui.lyric_match_open && !g_ui.lyric_match_loading && !g_ui.lyric_match_candidates.empty()) g_ui.lyric_match_candidates.clear();
        background::reap();
        for (const auto& error : background::take_errors()) toast("后台任务失败：" + error, 8000);
        drain_ui_mail();
        g_player.idle_tick();
        maintain_source_checks();
        refresh_watched_folders();
        if (platform::ticks() >= g_toast_until.load()) {
            g_ui.toast.clear();
            if (!g_notification_pending.empty()) {
                auto message = std::move(g_notification_pending.front()); g_notification_pending.pop_front();
                g_ui.toast = std::move(message.text); g_ui.toast_undo_id = message.undo_id;
                g_toast_until.store(platform::ticks() + static_cast<unsigned long long>(message.duration_ms));
            }
        }
        float sleep_level = 1.0f;
        if (g_ui.sleep_fade) {
            if (g_ui.sleep_deadline) { const auto now = platform::ticks(); sleep_level = float(std::min<unsigned long long>(5000, g_ui.sleep_deadline > now ? g_ui.sleep_deadline - now : 0)) / 5000.0f; }
            else if (g_ui.sleep_after_track && g_player.duration_ms() > 0) sleep_level = float(std::clamp(g_player.duration_ms() - g_player.position_ms(), 0LL, 5000LL)) / 5000.0f;
        }
        g_player.set_sleep_gain(sleep_level);
        if (g_ui.sleep_deadline) {
            const auto now = platform::ticks();
            if (now >= g_ui.sleep_deadline) {
                g_ui.sleep_deadline = 0; g_ui.sleep_remaining_seconds = 0; g_sleep_deadline.store(0);
                stop_playback(); toast("定时已到，已停止播放");
            } else g_ui.sleep_remaining_seconds = unsigned((g_ui.sleep_deadline - now + 999) / 1000);
        }
        if (g_playlist_view.open && g_playlist_view.saved && g_playlist_view.library_revision != g_library_revision) {
            const auto key = g_playlist_view.playlist.key;
            for (const auto& playlist : g_library->playlists) if (playlist.key == key) { g_playlist_view.playlist = playlist; break; }
            g_playlist_view.library_revision = g_library_revision;
            playlist_filter_rows();
        }
        refresh_snapshot(g_snapshot);
        auto& snap = g_snapshot;
        {
            // 下载状态变化后才复制，绘制读取只读快照。
            std::lock_guard<std::mutex> lk(g_dlm);
            if (g_download_snapshot_revision != g_download_revision) {
                g_dls_snap = g_dls; g_download_snapshot_revision = g_download_revision;
            }
        }
        qq_snapshot();
        ne_snapshot();
        disc_snapshot();
        // 网易云的 uid 是登录后由账号接口带回来的，回填一次让下次启动不用再查
        if (!g_ne_snap.uid.empty() && g_ui.ne_uid != g_ne_snap.uid) {
            g_ui.ne_uid = g_ne_snap.uid;
            g_ui.config_dirty = true;
        }

        // 官网浏览器回传（QQ / 网易云各一套）：成功就保存 Cookie 并拉取歌单。
        if (const int site = g_wait_login_site.load(); site >= 0) {
            const login::Site ls = login_site(site);
            auto& st = login::state(ls);
            if (st.done.load()) {
                g_wait_login_site.store(-1);
                std::string cookie, uid, note;
                {
                    std::lock_guard<std::mutex> lk(st.m);
                    cookie = st.cookie;
                    uid = st.uid;
                    note = st.note;
                }
                if (!cookie.empty()) {
                    if (site == 1) {
                        {
                            std::lock_guard<std::mutex> lk(g_qq.m);
                            g_qq.cookie = cookie;
                            g_qq.uin = uid;
                            g_qq.logged = true;
                            g_qq.err.clear();
                        }
                        g_ui.settings.qq_cookie = cookie;
                        g_ui.qq_uin = uid;
                        g_ui.config_dirty = true;
                        toast("QQ 音乐登录成功");
                        qq_refresh();
                    } else {
                        {
                            std::lock_guard<std::mutex> lk(g_ne.m);
                            g_ne.cookie = cookie;
                            g_ne.uid = uid;
                            g_ne.logged = true;
                            g_ne.err.clear();
                        }
                        g_ui.settings.netease_cookie = cookie;
                        if (!uid.empty()) g_ui.ne_uid = uid;
                        g_ui.config_dirty = true;
                        toast("网易云音乐登录成功");
                        ne_refresh();
                    }
                } else {
                    toast(note.empty() ? "登录已取消" : note, 6000);
                }
            }
        }
        for (auto site : {login::Site::QQ, login::Site::NetEase})
            if (login::state(site).return_requested.exchange(false)) g_host.activate();
        if (const int goto_tab = g_goto_tab.exchange(-1); goto_tab >= 0) g_ui.tab = goto_tab;

        // ---- 后台交过来的"可以播了"信号，在主线程打开 miniaudio ----
        if (snap.ps == PlayState::Ready && !snap.pending_path.empty()) {
            std::shared_ptr<audio::Stream> stream;
            bool paused;
            { std::lock_guard<std::mutex> lock(g_mu); stream = std::move(g_pending_stream); paused = g_play_ready_paused; }
            const bool streaming = bool(stream);
            g_player.set_volume(int(g_ui.volume));
            g_player.set_normalization(g_ui.normalize_volume);
            if ((streaming ? g_player.open_stream(std::move(stream)) : g_player.open(snap.pending_path)) && (paused || g_player.play())) {
                g_player.set_volume(int(g_ui.volume));
                g_ui.dur_ms = float(g_player.duration_ms());
                if (g_ui.dur_ms <= 0) g_ui.dur_ms = float(snap.pending_duration_ms);
                long long resume;
                { std::lock_guard<std::mutex> lock(g_mu); resume = g_pending_seek; g_pending_seek = 0; }
                resume = std::clamp(resume, 0LL, std::max(0LL, static_cast<long long>(g_ui.dur_ms) - 1));
                if (!streaming && resume) g_player.seek_ms(resume);
                g_ui.pos_ms = float(g_player.position_ms());
                std::lock_guard<std::mutex> lock(g_mu);
                if (g_as.gen == snap.gen) g_as.ps = paused ? PlayState::Paused : PlayState::Playing;
                snap.ps = paused ? PlayState::Paused : PlayState::Playing;
            } else {
                const auto error = g_player.error(); g_player.close();
                std::lock_guard<std::mutex> lock(g_mu);
                if (g_as.gen == snap.gen) { g_as.ps = PlayState::Failed; g_as.error = error; }
                snap.ps = PlayState::Failed;
                snap.error = error;
            }
            playback_stage(snap.gen, snap.ps == PlayState::Failed ? PlaybackStage::Failed : paused ? PlaybackStage::Paused : PlaybackStage::Playing);
        }
        // 起播后的网络或解码失败也有明确恢复路径，不能当作自然结束跳歌。
        if ((snap.ps == PlayState::Playing || snap.ps == PlayState::Paused) && g_player.stream_failed()) {
            const auto position = g_player.position_ms();
            const auto error = g_player.error();
            g_player.close(); cancel_preload(); g_current_media.reset();
            music::Track track; int gen; unsigned attempts;
            auto settings = g_ui.settings;
            {
                std::lock_guard<std::mutex> lock(g_mu);
                track = g_as.now_track; gen = g_as.gen;
                settings.forced_lane = g_as.forced_lane; settings.forced_source = g_as.forced_source;
                g_as.ps = PlayState::Buffering; g_as.pending_path.clear(); g_as.buffer = 0;
                g_as.position_ms = position; g_pending_seek = position; g_play_ready_paused = snap.ps == PlayState::Paused;
                g_active_stream_spec = {}; g_pending_stream.reset();
                if (position >= g_as.recovery_progress_ms + 15000) g_as.recovery_attempts = 0;
                g_as.recovery_progress_ms = position;
                attempts = ++g_as.recovery_attempts;
            }
            playback_stage(gen, PlaybackStage::Recovering, playback_failure(error));
            toast(error + (retry_stream(attempts) ? "，正在刷新播放地址并从断点恢复" : attempts == 3 ? "，正在恢复完整文件播放" : "，恢复失败，已停止重试"), 6000);
            for (int i = 0; i < music::kSourceCount; ++i) settings.enable[i] = (g_ui.src_mask >> i) & 1u;
            if (attempts <= 3) run_task([=]() mutable { do_play(g_win, std::move(track), std::move(settings), gen, retry_stream(attempts)); }, [gen] { std::lock_guard<std::mutex> lock(g_mu); if (g_as.gen == gen) { g_as.ps = PlayState::Failed; g_track_failure_gen = gen; } }, true);
            else { std::lock_guard<std::mutex> lock(g_mu); g_as.ps = PlayState::Failed; g_as.error = error; g_track_failure_gen = gen; }
            snap.ps = attempts <= 3 ? PlayState::Buffering : PlayState::Failed;
            if (attempts > 3) snap.error = error;
        }

        // 每代失败仅处理一次；单曲循环也跳过失败曲，候选耗尽后停止，避免无限重试。
        {
            static int handled_failure = -1;
            if (snap.ps == PlayState::Failed && handled_failure != snap.gen) {
                playback_stage(snap.gen, PlaybackStage::Failed);
                handled_failure = snap.gen;
                bool skip, paused;
                { std::lock_guard<std::mutex> lock(g_mu);
                  skip = g_track_failure_gen == snap.gen && g_as.forced_lane < 0; paused = g_play_ready_paused; }
                if (skip && !paused && !g_ui.sleep_after_track) {
                    g_failed_tracks.insert(snap.now_uid);
                    auto trigger = PlaybackTrigger::FailureSkip;
                    const int next = next_queue_index(1, false, true, &g_failed_tracks, &trigger);
                    if (next >= 0) {
                        toast("已跳过无法播放的歌曲：" + snap.now_title + " · " + snap.error, 6500);
                        start_play_attempt(next, true, trigger);
                    } else {
                        cancel_preload();
                        if (g_ui.radio_active) { g_radio.waiting = true; refill_radio(); }
                        else toast("没有可继续播放的歌曲，已停止。" + snap.error, 9000);
                    }
                } else {
                    if (g_ui.sleep_after_track) g_ui.sleep_after_track = false;
                    toast(snap.error.empty() ? "播放失败，请重试或检查音频设备" : snap.error, 9000);
                }
                refresh_snapshot(g_snapshot);
            }
        }

        refill_radio();
        // ---- 每帧同步播放位置 ----
        if (snap.ps == PlayState::Playing || snap.ps == PlayState::Paused) {
            playback_stage(snap.gen, snap.ps == PlayState::Paused ? PlaybackStage::Paused : g_player.buffering() ? PlaybackStage::Buffering : PlaybackStage::Playing);
            const long long p = g_player.position_ms();
            if (p >= 5000 && !g_player.buffering()) g_failed_tracks.clear();
            g_ui.pos_ms = float(std::max(p, 0LL));
            { std::lock_guard<std::mutex> lock(g_mu); g_as.position_ms = std::max(p, 0LL); }
            const long long d = g_player.duration_ms();
            if (d > 0) g_ui.dur_ms = float(d);
            // 放完了自动下一首
            if (snap.ps == PlayState::Playing && g_player.is_ended()) {
                if (g_ui.sleep_after_track) {
                    g_ui.sleep_after_track = false;
                    stop_playback(); toast("当前歌曲播放结束，已定时停止");
                } else play_step(1, true);
                refresh_snapshot(g_snapshot);
            }
        }

        for (int site = 0; site < 3; ++site) {
            auto& state = login::state(login_site(site));
            g_login_view[size_t(site)].connecting = state.running.load() && !state.done.load();
            std::lock_guard<std::mutex> lock(state.m);
            g_login_view[size_t(site)].note = state.note;
        }
        bool retry_lyrics = false;
        {
            std::lock_guard<std::mutex> lock(g_lyr.m);
            retry_lyrics = !g_lyr.loading && g_lyr.doc && g_lyr.doc->empty() && g_lyr.attempts < 3 &&
                           g_lyr.for_uid == snap.now_uid && platform::ticks() >= g_lyr.retry_at;
            g_lyric_view = {g_lyr.doc, g_lyr.for_uid, g_lyr.loading};
        }
        if (retry_lyrics && (snap.ps == PlayState::Playing || snap.ps == PlayState::Paused))
            request_current_lyrics();
        static int recorded_generation = -1;
        if (snap.ps == PlayState::Playing && g_ui.pos_ms >= 5000 && !snap.now_uid.empty() && recorded_generation != snap.gen) {
            recorded_generation = snap.gen;
            const auto track = snap.now_track;
            library_edit([track](auto& next) { next.remember(track); });
        }
        if (g_player.take_device_fallback()) { g_ui.device_error = "所选设备不可用，当前使用系统默认输出"; toast(g_ui.device_error); }
        static unsigned long long last_device_recovery = 0;
        if ((snap.ps == PlayState::Playing || snap.ps == PlayState::Paused) && platform::ticks() > last_device_recovery + 3000 && g_player.take_device_change()) {
            last_device_recovery = platform::ticks();
            if (g_ui.pause_on_disconnect) {
                g_player.pause(false);
                { std::lock_guard<std::mutex> lock(g_mu); g_as.ps = PlayState::Paused; }
            }
            select_output_device("");
            toast(g_ui.pause_on_disconnect ? "输出设备发生变化，已暂停；确认设备后点击播放" : "输出设备已变化，正在恢复系统默认输出"); refresh_output_devices();
        }
        refresh_preload();
}
void bootstrap(bool initial_search, bool smoke_test) {
    if (!smoke_test) {
        lx::Engine::instance().set_restoring(true);
        lx_source_task(LxTask::Reload, [] {
            struct Done { ~Done() { lx::Engine::instance().set_restoring(false); } } done;
            const auto dir = lx::default_dir();
            if (dir.empty()) throw std::runtime_error("无法访问用户配置目录，不能恢复音源");
            const auto target = platform::fs::u8path(dir);
            platform::fs::create_directories(target);
            std::string migration_error;
#ifdef _WIN32
            // 旧便携版只复制缺失脚本，不覆盖配置目录中的新版，也不删除原文件。
            try {
                if (platform::env("AINO_LX_DIR").empty()) {
                    wchar_t executable[32768]{};
                    if (GetModuleFileNameW(nullptr, executable, 32768)) {
                        const auto legacy = platform::fs::path(executable).parent_path() / "sources";
                        std::error_code ec;
                        if (platform::fs::exists(legacy, ec) && !platform::fs::equivalent(legacy, target)) {
                            for (const auto& entry : platform::fs::directory_iterator(legacy)) {
                                if (!entry.is_regular_file() || !lx::script_file(entry.path())) continue;
                                platform::fs::copy_file(entry.path(), target / entry.path().filename(), platform::fs::copy_options::skip_existing);
                            }
                        }
                        if (ec) throw std::runtime_error("无法读取旧版音源目录：" + ec.message());
                    }
                }
            } catch (const std::exception& error) { migration_error = error.what(); }
#endif
            if (g_shutdown.load()) return;
            if (lx::Engine::instance().load_dir(dir) < 0) throw std::runtime_error(lx::Engine::instance().preferences_error());
            auto& sub_store = lx::sub::Store::instance();
            sub_store.load();
#ifdef AINO_BUNDLED_LX
            std::string bundled_error;
            if (!g_shutdown.load() && !lx::sub::install_bundled(dir, lx::Engine::instance(), sub_store, bundled_error))
                post_ui([bundled_error] { toast("内置六源合一加载失败：" + bundled_error, 7000); });
#endif
            if (!g_shutdown.load() && sub_store.auto_update_on_start()) {
                lx_run_subscriptions_batch(true, true);
            }
            lx::Engine::instance().restore_metrics(platform::network_signature());
            if (!migration_error.empty()) post_ui([migration_error] { toast("部分旧音源未迁移，请重新导入：" + migration_error, 6000); });
            if (!g_shutdown.load()) {
                post_ui([] {
                    if (!g_shutdown.load() && g_ui.webdav.auto_sync_on_start && g_ui.webdav.configured())
                        webdav_sync(true);
                });
            }
        });
    }
    if (!smoke_test) queue_load();
    if (initial_search) start_search();
    if (!smoke_test) { disc_refresh(g_ui.disc_site); check_updates(false); }
}
void finish_frame(float frame_ms) {
    const auto& snap = g_snapshot;
    static unsigned long long last_trim = 0;
    static std::atomic<bool> collecting{false};
    const auto now = platform::ticks();
    if (!g_shutdown.load() && now > last_trim + 60000) {
        last_trim = now;
        g_covers.trim_idle(now);
        if (!lx::Engine::instance().loading() && !collecting.exchange(true)) run_task([] {
            struct Done { ~Done() { collecting.store(false); } } done;
            net::CancelScope cancel([] { return g_shutdown.load(); });
            std::string active_source;
            { std::lock_guard<std::mutex> lock(g_mu); active_source = g_as.now_engine; }
            lx::Engine::instance().collect_idle(active_source);
            lx::Engine::instance().update_network(platform::network_signature());
        }, [] { collecting.store(false); });
    }
        // Cookie / 音量 / 音源开关 / WebDAV 配置变了就落盘，节流到 2 秒一次，别每帧写文件
        if (g_ui.config_dirty || g_ui.webdav_dirty) {
            const double now_s = double(platform::ticks()) / 1000.0;
            if (now_s - g_ui.last_save_s > 2.0) {
                g_ui.last_save_s = now_s;
                if (g_ui.config_dirty) schedule_config_save();
                if (g_ui.webdav_dirty) {
                    g_ui.webdav_dirty = false;
                    const auto cfg = g_ui.webdav;
                    run_task([cfg] { std::string err; webdav::Store::instance().save(cfg, err); });
                }
            }
        }

        {
            int fps = 0;
            if (snap.ps == PlayState::Playing) {
                // 播放时仅定时刷新进度。歌词滚动由 UI 按需请求动画帧，静止时不重画整窗到 60 FPS。
                fps = 10;
            } else if (snap.ps == PlayState::Buffering || snap.ps == PlayState::Resolving) {
                fps = 30;
            }
            if (g_ui.radio_active) fps = std::max(fps, 1); // 暂停或等待推荐时也能按时重试。
            if (g_ui.window_hidden && !(g_ui.lyric_overlay.enabled && snap.ps == PlayState::Playing)) fps = 1;
            g_fps_hint.store(fps);
        }

        g_ui.frame_ms = g_ui.frame_ms * 0.9f + frame_ms * 0.1f;
}
int background_tick_interval_ms() {
    const auto ps = g_snapshot.ps;
    if (ps == PlayState::Playing || ps == PlayState::Resolving || ps == PlayState::Buffering || ps == PlayState::Ready)
        return 250;
    if (g_player.needs_idle_tick()) return 60;
    if (g_ui.sleep_deadline || g_ui.sleep_after_track) return 1000;
    return 0;
}
void shutdown(bool smoke_test) {
#ifdef __ANDROID__
    close_mobile_account();
#endif
    { std::lock_guard<std::mutex> lock(g_queue_writer_mutex); g_shutdown.store(true); }
    g_queue_writer_changed.notify_all();
    g_folder_cancel.store(true); g_lyric_cancel.store(true);
    { std::lock_guard<std::mutex> lock(g_dlm); for (auto& entry : g_download_cancel) entry.second->store(true); g_download_pending.clear(); }
    cancel_preload();
    g_update.cancel.store(true);
    g_covers.clear(); // 退出只等待正在下载的封面，不继续处理积压的队列。
    login::shutdown();
    g_player.shutdown(); // 入口仍持有 UI 线程的 COM apartment，此处先释放音频引擎。
    { std::lock_guard<std::mutex> lock(g_mu); g_pending_stream.reset(); g_active_stream_spec = {}; }
    background::stop();
    if (!smoke_test) downloads_save(true);
    if (!smoke_test && g_library_writable) { try { backup_library(*(g_library_durable ? g_library_durable : g_library), portable_preferences(), true); } catch (...) {} }
    g_gapless = {}; g_current_media.reset();
    audio::wait_for_stream_cleanup();
    if (!smoke_test) lx::Engine::instance().save_metrics(platform::network_signature());
    if (!smoke_test) {
        save_config();
        if (g_ui.webdav_dirty) {
            std::string err;
            webdav::Store::instance().save(g_ui.webdav, err);
            g_ui.webdav_dirty = false;
        }
        queue_save(); // 后台任务全部结束后保存最终队列。
    }
    g_win = nullptr;
}
void cancel_login(int site) { if (site >= 0 && site < 3) login::cancel(login_site(site)); }
void seek_playback(int milliseconds) {
    audio::StreamSpec spec; music::Track track; int gen = 0;
    auto settings = g_ui.settings;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        settings.forced_lane = g_as.forced_lane; settings.forced_source = g_as.forced_source;
        spec = g_active_stream_spec;
        if (!spec.url.empty() || !spec.local_path.empty()) {
            spec.start_ms = std::clamp<long long>(milliseconds, 0, spec.duration_ms > 0 ? spec.duration_ms - 1 : std::max(0,milliseconds));
            const bool paused = g_as.ps == PlayState::Paused || ((g_as.ps == PlayState::Buffering || g_as.ps == PlayState::Ready) && g_play_ready_paused);
            gen = ++g_as.gen; g_play_generation.store(gen);
            track = g_as.now_track; g_pending_stream.reset(); g_as.pending_path.clear();
            g_as.position_ms = spec.start_ms; g_pending_seek = spec.start_ms; g_play_ready_paused = paused;
            g_active_stream_spec = spec; g_as.ps = PlayState::Buffering; g_as.buffer = 0;
        }
    }
    if (!gen) {
        g_player.seek_ms(milliseconds);
        std::lock_guard<std::mutex> lock(g_mu); g_as.position_ms = g_player.position_ms();
        return;
    }
    g_player.close(); cancel_preload(); g_current_media.reset(); g_ui.pos_ms = float(spec.start_ms);
    for (int i = 0; i < music::kSourceCount; ++i) settings.enable[i] = (g_ui.src_mask >> i) & 1u;
    run_task([spec, track, settings, gen]() mutable {
        auto cancelled = [gen] { return g_shutdown.load() || gen != g_play_generation.load(); };
        std::string error; auto stream = audio::Stream::open(spec, cancelled, error);
        if (cancelled()) return;
        if (stream) finish_stream(g_win, track.current(), spec, std::move(stream), gen);
        else {
            { std::lock_guard<std::mutex> lock(g_mu); if (gen != g_as.gen) return; g_active_stream_spec = {}; }
            do_play(g_win, std::move(track), std::move(settings), gen, false);
        }
    }, [gen] { std::lock_guard<std::mutex> lock(g_mu); if (gen == g_as.gen) { g_as.ps = PlayState::Failed; g_track_failure_gen = gen; } } , true);
}

void choose_source(int index, int variant, bool replay) {
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (index < 0 || index >= int(g_as.tracks.size())) return;
        auto& track = g_as.tracks[size_t(index)];
        if (variant < 0 || variant >= int(track.variants.size())) return;
        track.chosen = variant;
        ++g_as.tracks_version;
    }
    queue_mark_dirty();
    if (replay) start_play(index);
}
void library_remove(size_t index) {
    if (!index || index >= g_library->playlists.size()) return;
    const auto key = g_library->playlists[index].key;
    library_edit([key](library::Library& next) {
        auto& rows = next.playlists;
        rows.erase(std::remove_if(rows.begin() + 1, rows.end(), [&](const auto& p) { return p.key == key; }), rows.end());
    }, [] { toast("已从本机移除歌单", 10000); }, false, "移除歌单");
}
void library_choose_folder(bool import_now) {
    if (g_folder_selecting || g_shutdown.load()) return;
    g_folder_selecting = true;
    g_folder_cancel.store(false);
    void* owner = g_host.native_window ? g_host.native_window() : nullptr;
    const auto epoch = g_library_epoch;
    const auto target = !import_now && g_playlist_view.open && g_ui.playlist_manage
        ? g_playlist_view.playlist.key : std::string();
    run_task([owner, epoch, import_now, target, recursive = g_ui.scan_recursive] {
        std::string error;
#ifdef __ANDROID__
        const auto folder = platform::choose_music_folder(owner, g_folder_cancel, error, true, recursive ? 1 : 0);
#else
        (void)recursive;
        const auto folder = platform::choose_music_folder(owner, g_folder_cancel, error);
#endif
        post_ui([folder, error, epoch, recursive, import_now, target] {
            g_folder_selecting = false;
            if (epoch != g_library_epoch) return;
            if (!folder.empty()) {
                g_ui.local_folder = folder;
#ifdef __ANDROID__
                if (import_now) {
                    g_ui.library_add_mode = -1;
                    library_import_folder(folder, recursive);
                } else if (!target.empty() && g_playlist_view.open && g_playlist_view.playlist.key == target) {
                    library_relocate();
                }
#else
                (void)recursive;
#endif
            }
            if (!error.empty()) toast(error, 6000);
        });
    }, [] { g_folder_selecting = false; });
}
void download_current() {
    music::Track track;
    { std::lock_guard<std::mutex> lock(g_mu); track = g_as.now_track; }
    if (!track.variants.empty()) start_download(std::move(track), g_ui.settings);
    else toast("这一首没有可下载的源");
}
void request_current_lyrics(bool force) {
    music::Track track;
    { std::lock_guard<std::mutex> lock(g_mu); track = g_as.now_track; }
    if (!track.variants.empty()) request_lyrics(track, force);
}
void set_floating_lyrics_enabled(bool enabled) {
    if (g_ui.lyric_overlay.enabled == enabled) return;
    g_ui.lyric_overlay.enabled = enabled; g_ui.config_dirty = true;
    if (enabled) request_current_lyrics();
    request_frame();
}
platform::LyricOverlayProgress floating_lyric_progress() {
    platform::LyricOverlayProgress result;
    const auto& view = g_lyric_view;
    if (!g_ui.lyric_overlay.enabled || !g_ui.lyric_overlay.karaoke || view.uid != g_snapshot.now_uid ||
        !view.doc || !view.doc->synced || view.doc->empty()) return result;
    const auto& lines = view.doc->lines;
    const auto position = static_cast<long long>(g_ui.pos_ms) - lyric_offset();
    const int index = lyr::current_line(lines, position);
    if (index < 0 || size_t(index) >= lines.size() || lines[size_t(index)].text.empty()) return result;
    const auto start = lines[size_t(index)].ms;
    const auto next = std::upper_bound(lines.begin() + index + 1, lines.end(), start,
        [](long long time, const auto& line) { return time < line.ms; });
    const auto end = next == lines.end() ? static_cast<long long>(g_ui.dur_ms) : next->ms;
    if (end > start) result.first = std::clamp(float(double(position - start) / double(end - start)), 0.0f, 1.0f);
    if (g_ui.lyric_overlay.double_line && g_ui.lyric_overlay.translation && !lines[size_t(index)].translation.empty()) result.second = result.first;
    return result;
}
std::pair<std::string, std::string> floating_lyric_text() {
    if (!g_ui.lyric_overlay.enabled) return {};
    if (g_snapshot.now_uid.empty()) return {"Aino Player", g_ui.lyric_overlay.double_line ? "播放音乐后显示歌词" : ""};
    const auto& view = g_lyric_view;
    std::pair<std::string, std::string> result{g_snapshot.now_title, g_snapshot.now_artist};
    if (view.uid == g_snapshot.now_uid && view.doc && !view.doc->empty()) {
        const auto& lines = view.doc->lines;
        const int index = view.doc->synced ? lyr::current_line(lines, static_cast<long long>(g_ui.pos_ms) - lyric_offset()) : 0;
        if (index >= 0 && size_t(index) < lines.size()) {
            const auto& line = lines[size_t(index)];
            if (!line.text.empty()) result.first = line.text;
            result.second = g_ui.lyric_overlay.translation && !line.translation.empty() ? line.translation :
                size_t(index + 1) < lines.size() ? lines[size_t(index + 1)].text : "";
        }
    } else if (view.loading && view.uid == g_snapshot.now_uid) result.second = "正在加载歌词…";
    // 脚本歌词可包含极长行；限制浮层测量成本，并保持 UTF-8 边界完整。
    for (auto* text : {&result.first, &result.second}) if (text->size() > 2048) {
        size_t end = 2048; while (end && (static_cast<unsigned char>((*text)[end]) & 0xc0) == 0x80) --end;
        text->resize(end);
    }
    if (!g_ui.lyric_overlay.double_line) result.second.clear();
    return result;
}
void open_data_directory(const std::string& path) {
    if (!platform::open_folder(path)) toast("无法打开目录，请检查目录是否可用");
}
std::shared_ptr<const cover::Image> cover_image(const std::string& url) { return g_covers.get(url); }
} // namespace player

#endif // AINO_PLAYER_INTERFACE
