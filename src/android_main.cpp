// Android 原生入口：NativeActivity 直接运行 aino 播放器界面（CPU 像素写入 ANativeWindow），
// 复用桌面版同一套业务、音源、歌词、下载与 WebDAV 模块。
#define AINO_IMPLEMENTATION
#include "aino.hpp"
#define AINO_PLAYER_INTERFACE
#include "business.hpp"
#include "ui.hpp"
#include <android/log.h>
#include <chrono>
#include <cstdio>

namespace {
constexpr const char* kLogTag = "AinoPlayer";

aino::Theme player_theme(bool dark) {
    auto theme = dark ? aino::Theme::dark() : aino::Theme::light();
    using aino::Color;
    theme.window_bg = Color::hex(dark ? 0x10151C : 0xF5F8FA);
    theme.control_bg = Color::hex(dark ? 0x202A36 : 0xFFFFFF);
    theme.sidebar_bg = theme.window_bg;
    theme.label2 = Color::hex(dark ? 0xB4C3D3 : 0x495D70);
    theme.label3 = Color::hex(dark ? 0x92A6B8 : 0x627487);
    theme.set_tint(Color::hex(dark ? 0x65E0CD : 0x007569));
    return theme;
}

// Older Android builds saved playback preferences outside the shared library directory.
void migrate_preferences(player::UiState& state) {
    std::error_code ec;
    const auto ini = platform::fs::u8path(platform::config_dir()) / "config.ini";
    if (platform::fs::exists(ini, ec) || ec) return;
    js::Value prefs;
    if (!js::parse(platform::android_legacy_preferences(), prefs) || !prefs.is_object() || prefs.object.empty()) return;
    using player::PlayMode;
    constexpr PlayMode modes[] = {PlayMode::Sequential, PlayMode::RepeatAll, PlayMode::RepeatOne, PlayMode::Shuffle};
    state.play_mode = modes[std::clamp(prefs["play_mode"].integer(1), 0LL, 3LL)];
    if (prefs["dark"].type == js::Type::Bool) state.dark = prefs["dark"].boolean;
    if (prefs["smart_switch"].type == js::Type::Bool) state.settings.source_smart_switch = prefs["smart_switch"].boolean;
    state.settings.quality = int(std::clamp(prefs["quality"].integer(1), 0LL, 2LL));
    state.settings.lane_pref = int(std::clamp(prefs["lane_pref"].integer(0), 0LL, 1LL));
    uint32_t allowed = 0;
    for (auto source : music::kPlatforms) allowed |= 1u << int(source);
    const auto mask = uint32_t(prefs["src_mask"].integer()) & allowed;
    if (mask) state.src_mask = mask;
    const auto field = [&](const char* name) {
        auto value = prefs[name].str();
        return value.size() < 64000 && value.find_first_of("\r\n\0", 0, 3) == std::string::npos ? value : std::string();
    };
    state.settings.netease_cookie = field("netease_cookie");
    state.settings.qq_cookie = field("qq_cookie");
    state.ne_uid = field("netease_uid");
    state.qq_uin = field("qq_uin");
    state.config_dirty = true;
}
}

static void android_player_main(aino::detail::AndroidApp* app) {
    using namespace player;
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    auto& startup_ui = view_model().ui;

    // 应用私有目录：files 存配置/音源/歌单，cache 存音频与封面缓存，Music 存下载文件。
    std::string config_dir, cache_dir, download_dir;
    if (app->activity && app->activity->internalDataPath) {
        const auto files = platform::fs::u8path(app->activity->internalDataPath);
        config_dir = platform::path_utf8(files / "aino-player");
        cache_dir = platform::path_utf8(files.parent_path() / "cache" / "aino-player");
        download_dir = platform::path_utf8(files / "Music");
    }
    if (config_dir.empty()) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "无法获取应用私有目录");
        return;
    }
    platform::set_android_dirs(config_dir, cache_dir, download_dir);
    platform::android_initialize(app->activity);
    struct BridgeLifetime { ~BridgeLifetime() { platform::android_release(); } } bridge;

    migrate_preferences(startup_ui);
    if (!initialize(false)) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "业务初始化失败");
        shutdown(true);
        return;
    }

    aino::WindowConfig cfg;
    cfg.native_surface = app->window;
    cfg.android_safe_area = [](int& left, int& top, int& right, int& bottom) {
        const auto bars = platform::android_system_insets();
        left = bars[0]; top = bars[1]; right = bars[2]; bottom = bars[3];
    };
    cfg.ime_java_class = "dev.aino.bridge.AinoImeView";
    cfg.title = "aino player";
    cfg.app_id = "aino-player";
    cfg.width = 1180;
    cfg.height = 760;
    // aino CPU 后端：高分屏限制像素填充量，逻辑布局和触控坐标仍由 aino 映射。
    if (app->window) {
        const float area = float(ANativeWindow_getWidth(app->window)) * ANativeWindow_getHeight(app->window);
        if (area > 2200000.0f) cfg.render_scale = std::max(0.75f, std::sqrt(2200000.0f / area));
    }
    cfg.close_requested = [] { return true; };
    aino::Window win(cfg);
    if (!win.ok()) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "无法创建 aino 窗口");
        shutdown(true);
        return;
    }

    struct ApplicationLifetime {
        ~ApplicationLifetime() { platform::android_set_wake({}); shutdown(false); }
    } lifetime;

    bool theme_dark = startup_ui.dark;
    win.set_theme(player_theme(theme_dark));
    // 使用 aino 的自动刷新率，触控和滚动动画跟随显示器。

    background::start([] { prov::Host::instance().ensure_loaded(); });
    start({[&win] { win.wake(); }, [] {}, [&win] { win.close(); }, []() -> void* { return nullptr; }, [] { return false; }});

    platform::android_set_wake([&win] { win.wake(); });
    bool autostart = true;
    std::string last_title, last_artist;
    int last_state = 0;
    long long last_pos = 0, last_duration = 0;
    auto publish_time = platform::ticks();
    auto advance = [&] {
        for (const auto& event : platform::android_events()) {
            if (event.action != platform::MediaAction::Quit) media_action(event);
            else if (!ui::android_back(view_model(), win.ui())) platform::android_minimize();
        }
        if (platform::android_network_changed())
            lx::Engine::instance().update_network(platform::network_signature());
        tick();
        auto model = view_model();
        const auto& song = model.playback;
        const int state = song.ps == PlayState::Playing ? 1 : song.ps == PlayState::Paused ? 2 :
            (song.ps == PlayState::Failed || song.ps == PlayState::Idle ? 0 : last_state);
        const auto now = platform::ticks();
        const long long position = static_cast<long long>(model.ui.pos_ms);
        const long long duration = static_cast<long long>(model.ui.dur_ms);
        const auto expected = last_pos + (last_state == 1 ? static_cast<long long>(now - publish_time) : 0);
        if (state != last_state || (state && (song.now_title != last_title || song.now_artist != last_artist ||
            duration != last_duration || std::abs(expected - position) > 1500))) {
            platform::android_publish(song.now_title, song.now_artist, position, duration, state);
            last_title = song.now_title;
            last_artist = song.now_artist;
            last_pos = position;
            last_duration = duration;
            publish_time = now;
            last_state = state;
        }
        return model;
    };
    win.set_tick_callback([&] {
        advance();
        return background_tick_interval_ms();
    });
    win.run([&](aino::Ui& ui) {
        const auto begin = std::chrono::steady_clock::now();
        startup_ui.window_hidden = false;
        startup_ui.media_available = true;
        startup_ui.tray_available = false;
        auto model = advance();
        win.schedule_tick(background_tick_interval_ms());
        if (model.ui.dark != theme_dark) {
            theme_dark = model.ui.dark;
            ui.set_theme(player_theme(theme_dark));
        }
        if (autostart) {
            autostart = false;
            bootstrap(false, false);
        }
        ui.set_text_scale(float(model.ui.ui_font_percent) / 100.0f);
        ui::draw(ui, model);
        const float elapsed = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - begin).count();
        finish_frame(elapsed);
    });
}

AINO_ANDROID_MAIN(android_player_main)
