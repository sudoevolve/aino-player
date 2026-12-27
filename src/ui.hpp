// 界面：布局、绘制与输入；业务操作统一调用 business.hpp 的动作。
#pragma once
#include "business.hpp"
#include "touch_layout.hpp"
#include "aino.hpp"
#include "sources.hpp"
#include <algorithm>
#include <array>
#include <functional>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <map>
namespace det {

// 运行时布局尺寸：桌面与手机（窄屏）共用同一套页面代码，由 draw() 按宽度切换。
inline float kSidebar = 216.0f;
inline float kBarHeight = 88.0f;
inline float kPanelWidth = 320.0f;
constexpr float kRowHeight = 64.0f;
inline bool mobile = false, short_screen = false, landscape = false, split_panel = false;
inline float page_margin = 24.0f;
constexpr float kNavHeight = 54.0f;
inline bool roomy_player = false;
// 触摸设备没有常驻悬停指针：依赖 hover 才出现的操作按钮必须常显，否则触摸下不可用。
#ifdef __ANDROID__
inline constexpr bool touch_input = true;
#else
inline constexpr bool touch_input = false;
#endif

inline aino::Color hue_color(float h, float s, float l) {
    // HSL → RGB：封面渐变只需要好看，不需要色彩管理
    h = std::fmod(h, 360.0f);
    if (h < 0) h += 360.0f;
    const float c = (1.0f - std::fabs(2 * l - 1)) * s;
    const float x = c * (1.0f - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
    const float m = l - c * 0.5f;
    float r = 0, g = 0, b = 0;
    if (h < 60) { r = c; g = x; }
    else if (h < 120) { r = x; g = c; }
    else if (h < 180) { g = c; b = x; }
    else if (h < 240) { g = x; b = c; }
    else if (h < 300) { r = x; b = c; }
    else { r = c; b = x; }
    auto to8 = [m](float v) { return uint8_t(std::lround((v + m) * 255.0f)); };
    return aino::Color(to8(r), to8(g), to8(b));
}

inline uint32_t fnv1a(const std::string& s) {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) {
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

inline aino::Color source_color(music::Source s) {
    switch (s) {
        case music::Source::Netease: return aino::Color::hex(0xD93A3A);
        case music::Source::QQ: return aino::Color::hex(0x1F9D6B);
        case music::Source::Qishui: return aino::Color::hex(0x00BFA6);
        case music::Source::Bilibili: return aino::Color::hex(0xD95783);
        default: return aino::Color::hex(0x75808A);
    }
}

// UTF-8 单字符步进
inline size_t utf8_step(const std::string& s, size_t i) {
    if (i >= s.size()) return 1;
    const unsigned char c = (unsigned char)s[i];
    if ((c & 0x80) == 0) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

// 仅在 UTF-8 字符边界上二分，避免长标题逐个前缀重复排版。
inline std::string ellipsize_raw(aino::Ui& ui, const std::string& text, float max_w, float size, int weight) {
    if (ui.text_width(text, size, weight) <= max_w) return text;
    const float available = max_w - ui.text_width("…", size, weight);
    if (available < 0) return {};
    size_t keep = 0, end = text.size();
    while (keep < end) {
        size_t mid = keep + (end - keep) / 2;
        while (mid > keep && (static_cast<unsigned char>(text[mid]) & 0xc0) == 0x80) --mid;
        const size_t next = std::min(end, mid + utf8_step(text, mid));
        if (ui.text_width(text.substr(0, next), size, weight) <= available) keep = next;
        else end = mid;
    }
    return text.substr(0, keep) + "…";
}

// 每个桶保留最近使用的两项。命中时不拼接字符串，滚动时不整表清空。
template<class T, size_t Buckets>
struct TextCache {
    struct Entry {
        std::string text;
        float width = 0, size = 0, dpi = 0, scale = 0;
        int weight = 0;
        T result{};
    };
    struct Bucket { Entry items[2]; int victim = 0; };
    std::array<Bucket, Buckets> buckets{};
    template<class Measure>
    const T& get(aino::Ui& ui, const std::string& text, float width, float size, int weight, Measure measure) {
        const auto hash = std::hash<std::string>{}(text) ^ std::hash<float>{}(width) ^
                          (std::hash<float>{}(size) >> 1) ^ size_t(weight);
        auto& bucket = buckets[hash % Buckets];
        const float dpi = ui.dpi_scale(), scale = ui.text_scale();
        for (int i = 0; i < 2; ++i) {
            const auto& e = bucket.items[i];
            if (e.width == width && e.size == size && e.weight == weight &&
                e.dpi == dpi && e.scale == scale && e.text == text) {
                bucket.victim = 1 - i;
                return e.result;
            }
        }
        auto& e = bucket.items[bucket.victim];
        bucket.victim ^= 1;
        e = {text, width, size, dpi, scale, weight, measure()};
        return e.result;
    }
};

inline float tw_cached(aino::Ui& ui, const std::string& text, float size, int weight = 400) {
    static TextCache<float, 2048> cache;
    return cache.get(ui, text, 0, size, weight, [&] { return ui.text_width(text, size, weight); });
}

inline std::string ellipsize(aino::Ui& ui, const std::string& text, float max_w, float size, int weight = 400) {
    if (text.empty() || max_w <= 0.0f) return {};
    static TextCache<std::string, 1024> cache;
    return cache.get(ui, text, max_w, size, weight, [&] { return ellipsize_raw(ui, text, max_w, size, weight); });
}

// 使用同一组矢量线条绘制轮廓和弧形声波，跨平台不依赖符号字体。
inline void draw_speaker(aino::Ui& ui, const aino::Rect& box, const aino::Color& c, float volume) {
    const float scale = std::min(box.w, box.h) / 24.0f;
    const float ox = box.x + (box.w - scale * 24) * 0.5f;
    const float oy = box.y + (box.h - scale * 24) * 0.5f;
    auto line = [&](float x0, float y0, float x1, float y1) {
        ui.draw_line(ox + x0 * scale, oy + y0 * scale, ox + x1 * scale, oy + y1 * scale, c, 1.7f * scale);
    };
    const float outline[][2] = {{2,8},{6,8},{11,4},{11,20},{6,16},{2,16},{2,8}};
    for (int i = 1; i < 7; ++i) line(outline[i-1][0], outline[i-1][1], outline[i][0], outline[i][1]);
    if (volume <= 0) {
        line(16,9,22,15); line(16,15,22,9);
        return;
    }
    for (int wave = 0; wave < (volume > 50 ? 2 : 1); ++wave) {
        const float radius = wave == 0 ? 6.0f : 10.0f;
        for (int i = 0; i < 12; ++i) {
            const float a = -0.72f + 1.44f * float(i) / 12;
            const float b = -0.72f + 1.44f * float(i + 1) / 12;
            line(11 + radius * std::cos(a), 12 + radius * std::sin(a),
                 11 + radius * std::cos(b), 12 + radius * std::sin(b));
        }
    }
}

// 三根小竖条 = "正在播放"（静态，不做动画，空闲 CPU 才能真是 0）
inline void draw_playing_bars(aino::Ui& ui, const aino::Rect& box, const aino::Color& c) {
    const float w = 2.5f, gap = 2.5f;
    const float hs[3] = {0.5f, 1.0f, 0.72f};
    for (int i = 0; i < 3; ++i) {
        const float h = box.h * hs[i];
        ui.fill_rect({box.x + float(i) * (w + gap), box.y + box.h - h, w, h}, c, 1.2f);
    }
}

} // namespace det
inline unsigned long long ui_ticks() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

namespace player::ui {
using namespace det;

using namespace aino;

struct Ctx {
    Ui& ui;
    const Theme& th;
    float W = 0;
    float H = 0;
    float bar_y = 0;
    const Snapshot& s;
    ViewModel& model;
};

static bool copy_text(Ctx& c, const std::string& text) {
#ifdef __ANDROID__
    if (!platform::android_copy_text(text)) { toast("无法复制到剪贴板"); return false; }
#else
    c.ui.set_clipboard(text);
#endif
    return true;
}

struct ErrorDetails { bool open = false; std::string title, text; };
static ErrorDetails error_details;

// aino 0.5.6 的 Ui::input() 使用 widget_id("input", ..., ptr) 作为焦点标识；
// 统一通过这组辅助函数读写输入框焦点，避免原始指针与哈希 ID 不一致导致 Enter/聚焦失效。
static void* input_focus_token(aino::Ui& ui, const std::string* value) {
    if (!value) return nullptr;
    const uint64_t id = ui.impl
        ? ui.impl->widget_id("input", {}, 0, uint64_t(reinterpret_cast<uintptr_t>(value)))
        : aino::detail::hash_combine(aino::detail::hash_string("input"), uint64_t(reinterpret_cast<uintptr_t>(value)));
    return reinterpret_cast<void*>(static_cast<uintptr_t>(id));
}
static bool input_focused(aino::Ui& ui, const std::string* value) {
    return value && ui.focused_id() == input_focus_token(ui, value);
}
static void focus_input(aino::Ui& ui, std::string* value) {
    if (!value) { ui.set_focus(nullptr); return; }
    ui.set_focus(input_focus_token(ui, value));
    if (ui.impl) {
        ui.impl->caret = aino::utf8_count(*value);
        ui.impl->sel_anchor = 0;
    }
}
static bool input_enter_pressed(aino::Ui& ui, const std::string* value) {
    if (!input_focused(ui, value)) return false;
    if (ui.impl && !ui.impl->ime_comp.empty()) return false;
    const auto& keys = ui.input();
    return keys.key_pressed[aino::KEY_ENTER] && !keys.key_ctrl[aino::KEY_ENTER] &&
           !keys.key_alt[aino::KEY_ENTER] && !keys.key_super[aino::KEY_ENTER];
}

// 平台后端仅在鼠标按下帧（WM_LBUTTONDBLCLK 等）置位 double_click，
// 而 Ui::item() 在松手帧才返回点击；跨帧跟踪同一行的双击状态。
struct RowClickTracker {
    bool press_double_click = false;
    unsigned long long last_press_ms = 0;
    float last_press_x = -1e6f, last_press_y = -1e6f;
    std::string last_row_key;
    unsigned long long last_row_ms = 0;

    void begin_frame(const aino::Input& raw) {
        if (raw.pressed[0]) {
            const auto now = ui_ticks();
            const float dx = raw.mouse.x - last_press_x;
            const float dy = raw.mouse.y - last_press_y;
            const bool rapid = last_press_ms > 0 && now >= last_press_ms && (now - last_press_ms) <= 450 &&
                               (dx * dx + dy * dy) <= 64.0f;
            press_double_click = raw.double_click || rapid;
            last_press_ms = now;
            last_press_x = raw.mouse.x;
            last_press_y = raw.mouse.y;
        }
    }
    bool consume_double_click(const std::string& row_key) {
        const auto now = ui_ticks();
        const bool same_row = !row_key.empty() && last_row_key == row_key &&
                              last_row_ms > 0 && now >= last_row_ms && (now - last_row_ms) <= 550;
        if (press_double_click && same_row) {
            last_row_key.clear();
            last_row_ms = 0;
            press_double_click = false;
            return true;
        }
        last_row_key = row_key;
        last_row_ms = now;
        return false;
    }
    void end_frame(const aino::Input& raw) {
        if (raw.released[0] || !raw.down[0]) press_double_click = false;
    }
};
static RowClickTracker row_clicks;

static int fg_key_code(int key_idx) {
    static constexpr int kCodes[] = {
        aino::KEY_SPACE, aino::KEY_UP, aino::KEY_DOWN, aino::KEY_LEFT, aino::KEY_RIGHT,
        'S', 'K', 'F', 'P', 'L', 'J', 'M', 'N', 'B',
        aino::KEY_F2, aino::KEY_F3, aino::KEY_F4, aino::KEY_F6,
        aino::KEY_F7, aino::KEY_F8, aino::KEY_F9, 0
    };
    return (key_idx >= 0 && key_idx < 21) ? kCodes[key_idx] : 0;
}
static bool fg_shortcut_triggered(const aino::Input& keys, const ForegroundShortcutSettings& cfg,
                                  int action, bool allow_repeat = false) {
    if (!cfg.enabled || action < 0 || action >= int(cfg.keys.size())) return false;
    const int code = fg_key_code(cfg.keys[size_t(action)]);
    if (!code) return false;
    const bool fired = allow_repeat ? keys.key_hit(code) : keys.key_pressed[code];
    if (!fired) return false;
    const int mod = std::clamp(cfg.modifiers[size_t(action)], 0, 4);
    const bool ctrl = keys.key_ctrl[code], shift = keys.key_shift[code],
               alt = keys.key_alt[code], super = keys.key_super[code];
    switch (mod) {
        case 0: return !ctrl && !shift && !alt && !super;
        case 1: return ctrl && !shift && !alt && !super;
        case 2: return !ctrl && !shift && alt && !super;
        case 3: return !ctrl && shift && !alt && !super;
        case 4: return ctrl && shift && !alt && !super;
        default: return false;
    }
}
static std::string error_summary(const std::string& error) {
    const auto end = error.find_first_of("\r\n");
    auto line = error.substr(0, end);
    if (line.rfind("Error: ", 0) == 0) line.erase(0, 7);
    return line.empty() ? "请求失败，请查看详情" : line;
}
static void error_notice(Ctx& c, const std::string& title, const std::string& error, const Rect& box) {
    const auto summary = error_summary(error);
    const Rect message{box.x, box.y, std::max(1.0f, box.w - 68), box.h};
    c.ui.draw_text(ellipsize(c.ui, summary, message.w, 10.5f), message, c.th.label2, Style().font(10.5f));
    c.ui.tooltip(message, summary);
    if (c.ui.button("详情", {box.right() - 58, box.y, 58, box.h}, Style().ghost().font(10.5f)))
        error_details = {true, title, error};
}

static bool panel_open(const Ctx& c) {
    return c.model.ui.lyrics_open || c.model.ui.queue_open;
}
static float right_panel_width(const Ctx& c) {
    return split_panel || (!mobile && panel_open(c)) ? kPanelWidth : 0.f;
}

struct ArtistChooser { bool open = false; music::Track track; };
static ArtistChooser artist_chooser;
static void choose_track_artist(const music::Track& track) {
    const auto artists = music::track_artists(track);
    if (artists.size() <= 1) open_track_artist(track);
    else artist_chooser = {true, track};
}
static bool metadata_link(Ctx& c, const std::string& text, const Rect& box, const std::string& hint, bool enabled = true) {
    const auto shown = ellipsize(c.ui, text, box.w, 10.5f);
    const Rect hit{box.x, box.y, std::min(box.w, c.ui.text_width(shown, 10.5f)), box.h};
    if (shown.empty() || hit.w <= 0) return false;
    if (!enabled) { c.ui.draw_text(shown, hit, c.th.label2, Style().font(10.5f)); return false; }
    const bool hover = c.ui.pointer_available() && hit.contains(c.ui.input().mouse.x, c.ui.input().mouse.y);
    const bool clicked = c.ui.button(shown, hit, Style().link().font(10.5f).weight(400).left().padded(0, 0)
        .color(hover ? c.th.tint : c.th.label2).corner(3));
    c.ui.tooltip(hit, hint);
    return clicked;
}

// 选择只保存稳定歌曲 ID；后台刷新和虚拟列表滚动不会把选择错配到新行。
struct BatchSelection {
    std::string scope, anchor, cursor;
    bool selecting = false;
    std::set<std::string> ids;
    std::vector<std::string> order;
    int revision = -1;
};
static std::map<std::string, BatchSelection> batch_selections;
static BatchSelection* row_selection = nullptr;
static BatchSelection* focused_selection = nullptr;
static bool list_keyboard_blocked = false;
static void select_song(Ctx& c, const std::string& uid) {
    auto& selection = *row_selection;
    focused_selection = row_selection; selection.cursor = uid; c.ui.set_focus(nullptr);
    if (c.ui.input().shift() && !selection.anchor.empty()) {
        auto first = std::find(selection.order.begin(), selection.order.end(), selection.anchor);
        auto last = std::find(selection.order.begin(), selection.order.end(), uid);
        if (first != selection.order.end() && last != selection.order.end()) {
            if (!c.ui.input().ctrl()) selection.ids.clear();
            if (first > last) std::swap(first, last);
            for (; first <= last; ++first) selection.ids.insert(*first);
            return;
        }
    }
    if (selection.selecting || ((touch_input || mobile) && !selection.ids.empty())) {
        if (!selection.ids.erase(uid)) selection.ids.insert(uid);
        return;
    }
    if (!c.ui.input().ctrl() && !c.ui.input().shift()) selection.ids.clear();
    if (c.ui.input().ctrl() && selection.ids.count(uid)) selection.ids.erase(uid);
    else selection.ids.insert(uid);
    selection.anchor = uid;
}
static float batch_toolbar(Ctx& c, const std::string& key, const std::string& scope, int revision,
    const std::vector<music::Track>& tracks, const std::vector<int>* rows, const Rect& box,
    bool remove = false, const std::string& playlist_key = {}) {
    auto& selection = batch_selections[key]; row_selection = &selection;
    if (selection.scope != scope) { selection = {}; selection.scope = scope; }
    if (selection.revision != revision) {
        selection.revision = revision; selection.order.clear();
        auto add = [&](int index) { if (index >= 0 && index < int(tracks.size())) selection.order.push_back(track_uid(tracks[size_t(index)])); };
        if (rows) for (int index : *rows) add(index); else for (int i = 0; i < int(tracks.size()); ++i) add(i);
        std::set<std::string> valid(selection.order.begin(), selection.order.end());
        for (auto it = selection.ids.begin(); it != selection.ids.end();) if (!valid.count(*it)) it = selection.ids.erase(it); else ++it;
    }
    // 键盘快捷键只在列表未聚焦输入框时生效，避免拦截中文输入法和文本编辑。
    const bool keyboard = !list_keyboard_blocked && focused_selection == &selection && c.ui.focused_id() == nullptr && c.ui.pointer_available();
    if (keyboard && !selection.order.empty()) {
        const auto& in = c.ui.input();
        if (in.key_hit(KEY_UP) || in.key_hit(KEY_DOWN) || in.key_hit(KEY_HOME) || in.key_hit(KEY_END)) {
            auto old = std::find(selection.order.begin(), selection.order.end(), selection.cursor);
            int at = old == selection.order.end() ? (in.key_hit(KEY_UP) ? int(selection.order.size()) : -1) : int(old - selection.order.begin());
            int to = in.key_hit(KEY_HOME) ? 0 : in.key_hit(KEY_END) ? int(selection.order.size()) - 1 : std::clamp(at + (in.key_hit(KEY_UP) ? -1 : 1), 0, int(selection.order.size()) - 1);
            if (in.shift() && old != selection.order.end()) {
                if (!in.ctrl()) selection.ids.clear();
                const auto anchor = std::find(selection.order.begin(), selection.order.end(), selection.anchor);
                const int start = anchor == selection.order.end() ? at : int(anchor - selection.order.begin());
                for (int i = std::min(start, to); i <= std::max(start, to); ++i) selection.ids.insert(selection.order[size_t(i)]);
            } else { selection.anchor = selection.order[size_t(to)]; if (!in.ctrl()) { selection.ids.clear(); selection.ids.insert(selection.anchor); } }
            selection.cursor = selection.order[size_t(to)];
            c.model.ui.keyboard_list_target = selection.cursor;
        }
        if (remove && in.key_pressed[KEY_DELETE] && !selection.ids.empty()) {
            std::vector<music::Track> chosen;
            for (const auto& track : tracks) if (selection.ids.count(track_uid(track))) chosen.push_back(track);
            batch_tracks(std::move(chosen), key == "queue" ? BatchAction::RemoveQueue : BatchAction::RemovePlaylist, playlist_key);
            selection.ids.clear(); selection.anchor.clear();
        }
    }
    if (keyboard && c.ui.input().ctrl_of('A')) {
        selection.ids.insert(selection.order.begin(), selection.order.end());
        if (!selection.order.empty()) selection.anchor = selection.order.back();
    }
    if (keyboard && c.ui.input().key_pressed[KEY_ESC]) {
        selection.ids.clear(); selection.anchor.clear();
    }
    if (keyboard && c.ui.input().key_pressed[KEY_ENTER] && !selection.ids.empty()) {
        const auto id = selection.ids.count(selection.cursor) ? selection.cursor : *selection.ids.begin();
        for (int index = 0; index < int(tracks.size()); ++index) if (track_uid(tracks[size_t(index)]) == id) {
            if (key == "queue") start_play(index);
            else if (key == "search") play_search_result(index);
            else if (key == "recent") recent_play(size_t(index));
            else playlist_play(index);
            break;
        }
    }
    // 工具栏高度固定，单击选择后列表不会突然跳动；选择行为与桌面列表一致。
    const float action_w = 100;
    const float action_x = box.right() - action_w;
    if (touch_input) {
        if (selection.order.empty()) { selection.selecting = false; return 0; }
        if (!selection.selecting) {
            if (c.ui.button("多选", {box.right() - 66, box.y, 66, 38}, Style().ghost().font(12)))
                selection.selecting = true;
            return 40;
        }
        const float button = std::min(54.f, (box.w - action_w) / 3);
        if (c.ui.button("完成", {box.x, box.y, button, 38}, Style().ghost().font(12))) {
            selection.selecting = false; selection.ids.clear(); return 40;
        }
        const bool all = selection.ids.size() == selection.order.size();
        if (c.ui.button(all ? "取消全选" : "全选", {box.x + button, box.y, button + 8, 38}, Style().ghost().font(11))) {
            if (all) selection.ids.clear();
            else selection.ids.insert(selection.order.begin(), selection.order.end());
        }
        c.ui.draw_text(std::to_string(selection.ids.size()), {box.x + 2 * button + 8, box.y,
            action_x - box.x - 2 * button - 8, 38}, c.th.tint, Style().font(12).center());
    } else if (selection.ids.empty() && mobile) {
        if (tracks.empty()) return 0;
        if (c.ui.button("全选", {box.right() - 68, box.y, 68, 30}, Style().ghost().font(11)))
            selection.ids.insert(selection.order.begin(), selection.order.end());
        return 34;
    }
    else if (selection.ids.empty()) {
        const std::string hint = "单击选择 · Ctrl 增减 · Shift 连选 · 双击播放 · 全选仅限已加载 / 筛选结果";
        const Rect text{box.x, box.y + 3, box.w, 24};
        c.ui.muted_text(ellipsize(c.ui, hint, text.w, 10), text, Style().font(10));
        c.ui.tooltip(text, hint);
    } else {
        const Rect label{box.x, box.y + 3, std::max(38.0f, box.w - 202), 24};
        const auto count = "已选 " + std::to_string(selection.ids.size()) + " 首";
        c.ui.draw_text(ellipsize(c.ui, count, label.w, 10.5f), label, c.th.tint, Style().font(10.5f).semi_bold());
        c.ui.tooltip(label, count);
        if (c.ui.button("全选", {action_x - 96, box.y + 2, 42, 26}, Style().ghost().font(10.5f))) { focused_selection = &selection; c.ui.set_focus(nullptr); selection.ids.insert(selection.order.begin(), selection.order.end()); }
        if (c.ui.button("清空", {action_x - 48, box.y + 2, 42, 26}, Style().ghost().font(10.5f))) { focused_selection = &selection; c.ui.set_focus(nullptr); selection.ids.clear(); selection.anchor.clear(); }
    }
    std::vector<std::string> items{"加入播放队列", "收藏所选歌曲", "下载所选歌曲", "添加到歌单…"};
    if (remove) items.push_back(key == "queue" ? "从队列移除" : "从本地歌单移除");
    int action = -1; auto style = Style().font(10.5f); style.disabled = selection.ids.empty();
    if ((touch_input || !selection.ids.empty()) && c.ui.menu("批量操作", items, &action, {action_x, box.y + 2, action_w, touch_input ? 36.f : 26.f}, style)) {
        std::vector<music::Track> chosen;
        auto take = [&](const music::Track& track) { if (selection.ids.count(track_uid(track))) chosen.push_back(track); };
        if (rows) for (int i : *rows) take(tracks[size_t(i)]); else for (const auto& track : tracks) take(track);
        if (action == 3) begin_playlist_add(std::move(chosen));
        else batch_tracks(std::move(chosen), action == 0 ? BatchAction::Enqueue : action == 1 ? BatchAction::Favorite : action == 2 ? BatchAction::Download : key == "queue" ? BatchAction::RemoveQueue : BatchAction::RemovePlaylist, playlist_key);
        if (action == 4) { selection.ids.clear(); selection.anchor.clear(); }
    }
    return touch_input ? 40.f : 32.f;
}
static void reveal_list_row(ScrollScope& scroll, int index, float height, bool center = false) {
    if (index < 0) return;
    const float top = float(index) * height;
    if (center) scroll.to(top - std::max(0.0f, (scroll.box.h - height) * 0.5f));
    else if (top < scroll.offset) scroll.to(top);
    else if (top + height > scroll.offset + scroll.box.h) scroll.to(top + height - scroll.box.h);
}
// 先恢复位置或显露目标，再计算可见行；仍由 aino 管理裁剪、滚轮和滚动条。
template<class F>
static void draw_scrolled_rows(ScrollScope& scroll, int count, float height, F&& draw) {
    if (count <= 0 || height <= 0 || scroll.box.h <= 0) return;
    const int first = std::clamp(int(std::floor(scroll.offset / height)), 0, count - 1);
    const int last = std::min(count - 1, int(std::ceil((scroll.offset + scroll.box.h) / height)) - 1);
    for (int i = first; i <= last; ++i)
        draw(i, Rect{scroll.box.x, scroll.box.y + float(i) * height - scroll.offset, scroll.box.w, height});
}
struct ListGeometry {
    Rect box;
    bool valid = false;
    bool changed(const Rect& next) {
        const bool result = valid && (box.x != next.x || box.y != next.y || box.w != next.w || box.h != next.h);
        box = next; valid = true;
        return result;
    }
};
static void scroll_keyboard_selection(Ctx& c, ScrollScope& scroll, float height) {
    auto& target = c.model.ui.keyboard_list_target;
    if (target.empty() || !row_selection || row_selection != focused_selection) return;
    auto at = std::find(row_selection->order.begin(), row_selection->order.end(), target);
    if (at != row_selection->order.end()) reveal_list_row(scroll, int(at - row_selection->order.begin()), height);
    target.clear();
}
static void draw_row_selection(Ctx& c, const music::Track& track, const Rect& box) {
    if (!row_selection || !row_selection->ids.count(track_uid(track))) return;
    c.ui.fill_rect(box, c.th.tint.scaled_alpha(0.20f), 6);
    c.ui.fill_rect({box.x, box.y + 8, 3, box.h - 16}, c.th.tint, 1.5f);
}

struct SongMenuState {
    bool active = false;
    music::Track track;
    Rect anchor;
    Vec2 position;
    std::vector<music::Track> selected;
    int queue_index = -1;
    bool can_remove = false;
    BatchAction removal = BatchAction::RemoveQueue;
    std::string playlist_key;
};
static SongMenuState song_menu;
struct PlaybackSourceOption {
    std::string name, detail, file;
    music::Lane lane = music::Lane::Builtin;
};
struct PlaybackSourceChooser {
    bool open = false;
    music::Track track;
    std::vector<PlaybackSourceOption> options;
};
static PlaybackSourceChooser playback_source_chooser;

static void open_playback_source_chooser(const music::Track& track) {
    playback_source_chooser = {};
    playback_source_chooser.open = true;
    playback_source_chooser.track = track;
    if (track.variants.empty()) return;
    const auto& variant = track.current();
    const bool official = variant.source == music::Source::Netease || variant.source == music::Source::QQ ||
                          variant.source == music::Source::Bilibili;
    if (official) playback_source_chooser.options.push_back({
        std::string(music::source_name(variant.source)) + " · 官方接口", "按当前账号权限和音质播放", {}, music::Lane::Builtin});
    if (const char* key = music::lx_platform_key(variant.source)) {
        auto& engine = lx::Engine::instance();
        for (const auto& entry : engine.entries()) if (engine.supports(key, entry.second)) {
            playback_source_chooser.options.push_back({entry.first + " · 第三方音源", entry.second, entry.second, music::Lane::JsSource});
        }
    }
}

static void capture_song_menu(Ctx& c, const music::Track& track, const Rect& row, const Rect& viewport) {
    const auto& in = c.ui.input();
    const auto visible = row.intersect(viewport);
    if (!song_menu.active && c.ui.pointer_available() && in.pressed[1] && visible.contains(in.mouse.x, in.mouse.y) && !track.variants.empty()) {
        if (row_selection) { focused_selection = row_selection; c.ui.set_focus(nullptr); }
        if (row_selection && row_selection->ids.count(track_uid(track)) == 0) {
            row_selection->ids.clear(); row_selection->anchor = track_uid(track); row_selection->ids.insert(row_selection->anchor);
        }
        // 菜单不依赖虚拟列表的行索引；滚动、搜索刷新后仍操作右键时的歌曲。
        song_menu = {};
        song_menu.active = true;
        song_menu.track = track;
        song_menu.anchor = visible;
        song_menu.position = in.mouse;
        if (row_selection && row_selection->ids.size() > 1 && row_selection->ids.count(track_uid(track))) {
            const bool queue = row_selection == &batch_selections["queue"];
            const bool search = row_selection == &batch_selections["search"];
            const bool recent = row_selection == &batch_selections["recent"];
            const auto& tracks = queue ? static_cast<const std::vector<music::Track>&>(c.s.tracks) : search ? c.s.results : recent ? c.model.library.recent :
                static_cast<const std::vector<music::Track>&>(c.model.playlist.playlist.tracks);
            std::map<std::string, const music::Track*> by_id;
            for (const auto& item : tracks) by_id[track_uid(item)] = &item;
            for (const auto& id : row_selection->order) if (row_selection->ids.count(id)) {
                auto found = by_id.find(id); if (found != by_id.end()) song_menu.selected.push_back(*found->second);
            }
            song_menu.can_remove = queue || (!search && !recent && c.model.playlist.saved);
            song_menu.removal = queue ? BatchAction::RemoveQueue : BatchAction::RemovePlaylist;
            song_menu.playlist_key = c.model.playlist.playlist.key;
        }
    }
}
static void open_touch_menu(Ctx& c, const music::Track& track) {
    if (track.variants.empty()) return;
    c.ui.set_focus(nullptr);
    song_menu = {};
    song_menu.active = true;
    song_menu.track = track;
}

static void draw_song_menu(Ctx& c) {
    if (!song_menu.active) return;
    const auto download = c.model.downloads.find(track_uid(song_menu.track));
    const bool downloading = download != c.model.downloads.end() && !download->second.done && !download->second.failed;
    const bool local = song_menu.track.current().source == music::Source::Local;
    std::vector<std::string> items{"下一首播放", "加入播放队列",
        c.model.favorites.contains(song_menu.track) ? "取消收藏" : "收藏歌曲", local ? (touch_input ? "另存音乐文件" : "打开所在文件夹") : downloading ? "取消下载" : "下载歌曲"};
    const bool group = !song_menu.selected.empty();
    if (group) {
        const auto count = std::to_string(song_menu.selected.size());
        items = {"加入队列（" + count + " 首）", "收藏所选歌曲", "下载所选歌曲"};
        if (song_menu.can_remove) items.push_back(song_menu.removal == BatchAction::RemoveQueue ? "从队列移除" : "从本地歌单移除");
    }
    const bool has_artist = !group && music::catalog_supported(song_menu.track.current().source) && !music::track_artists(song_menu.track).empty();
    const bool has_album = !group && music::catalog_supported(song_menu.track.current().source) && !music::track_album(song_menu.track).empty();
    const bool bili = song_menu.track.current().source == music::Source::Bilibili;
    if (has_artist) items.push_back(bili ? "查看 UP 主" : "查看歌手");
    if (has_album) items.push_back(bili ? "查看视频分 P" : "查看专辑");
    const int add_index = int(items.size()); items.push_back("添加到歌单…");
    const bool has_route = !group && track_uid(song_menu.track) == c.s.now_uid;
    const int route_index = int(items.size()); if (has_route) items.push_back("查看本次路线");
    const int source_picker_index = int(items.size());
    const bool has_source_picker = has_route && !local;
    if (has_source_picker) items.push_back("选择播放音源…");
    const int similar_index = int(items.size());
    const bool has_similar = !group && !song_menu.track.variants.empty();
    if (has_similar) items.push_back("播放相似歌曲");
    const int stop_radio_index = int(items.size());
    const bool can_stop_radio = has_route && c.model.ui.radio_active;
    if (can_stop_radio) items.push_back("停止漫游电台");
    const int move_up = int(items.size());
    const int qi = song_menu.queue_index;
    const bool queued = qi >= 0 && qi < int(c.s.tracks.size()) && track_uid(c.s.tracks[size_t(qi)]) == track_uid(song_menu.track);
    if (queued && qi > 0) items.push_back("在队列中上移");
    const int move_down = int(items.size());
    if (queued && qi + 1 < int(c.s.tracks.size())) items.push_back("在队列中下移");
    const int remove = int(items.size());
    if (queued) items.push_back("从队列移除");
    int chosen = -1;
    const bool use_sheet = mobile || touch_input;
    if (use_sheet) {
        const float width = std::min(440.0f, c.W - 20);
        const float height = std::min(c.H - 16, 86.0f + 44 * float(items.size()));
        const Rect sheet{(c.W - width) / 2, c.H - height - 8, width, height};
        c.ui.dialog(ellipsize(c.ui, song_menu.track.title, width - 84, 13, 600),
                    ellipsize(c.ui, song_menu.track.artist, width - 52, 11), &song_menu.active, sheet);
        if (!song_menu.active) { song_menu = {}; return; }
        c.ui.scroll({sheet.x + 12, sheet.y + 72, width - 24, height - 82}, int(items.size()), 44,
            [&](int i, const Rect& row) {
                if (c.ui.button(items[size_t(i)], row, Style().ghost().font(13).left().padded(12, 0))) chosen = i;
            });
    } else c.ui.context_menu(song_menu.anchor, items, &chosen, Style().font(12));
    const bool picked = chosen >= 0;
    // 与原生菜单使用相同的边界，关闭后释放快照；不在按下菜单项时提前关闭。
    float width = 120;
    for (const auto& item : items) width = std::max(width, c.ui.text_width(item, 12, 500) + 36);
    const float height = 24 * float(items.size()) + 8;
    const Rect menu{std::clamp(song_menu.position.x, 4.0f, std::max(4.0f, c.W - width - 4)),
                    std::clamp(song_menu.position.y, 4.0f, std::max(4.0f, c.H - height - 4)), width, height};
    const auto& in = c.ui.raw_input();
    if (picked) {
        const auto track = song_menu.track;
        if (queued && chosen == remove) queue_remove(qi);
        else if (queued && chosen == move_up && qi > 0) queue_move(qi, qi - 1);
        else if (queued && chosen == move_down && qi + 1 < int(c.s.tracks.size())) queue_move(qi, qi + 1);
        else if (chosen == add_index) begin_playlist_add(group ? song_menu.selected : std::vector<music::Track>{track});
        else if (has_route && chosen == route_index) error_details = {true, "本次路由", playback_route()};
        else {
            if (has_source_picker && chosen == source_picker_index) open_playback_source_chooser(c.s.now_track);
            else if (has_similar && chosen == similar_index) play_similar(track);
            else if (can_stop_radio && chosen == stop_radio_index) { stop_radio(); toast("已停止漫游电台，队列中的歌曲会继续播放"); }
            else if (group) batch_tracks(song_menu.selected, chosen == 0 ? BatchAction::Enqueue : chosen == 1 ? BatchAction::Favorite : chosen == 2 ? BatchAction::Download : song_menu.removal, song_menu.playlist_key);
            else if (chosen == 0) queue_play_next(track);
            else if (chosen == 1) toast(queue_push(track) ? "已添加到播放列表：" + track.title : "播放列表中已有这首歌曲");
            else if (chosen == 2) favorite_toggle(track);
            else if (chosen == 3) { if (local) reveal_local_track(track); else if (downloading) cancel_download(track_uid(track)); else start_download(track, c.model.ui.settings); }
            else if (has_artist && chosen == 4) choose_track_artist(track);
            else if (has_album && chosen == (has_artist ? 5 : 4)) open_track_album(track);
        }
    }
    if (picked || in.key_pressed[KEY_ESC] || (!use_sheet && (in.pressed[0] || in.pressed[1]) && !menu.contains(in.mouse.x, in.mouse.y)))
        song_menu = {};
}

// 没有封面图时的兜底：按歌名哈希生成的渐变 + 首字（纯程序化，零请求）
static void procedural_cover(Ctx& c, const std::string& seed, const Rect& box, float radius) {
    const uint32_t h = fnv1a(seed);
    const Color top = hue_color(float(h % 360), 0.55f, 0.68f);
    const Color bot = hue_color(float(h % 360) + 40.0f, 0.60f, 0.46f);
    c.ui.fill_rect_grad(box, top, bot, radius);
    std::string first;
    if (!seed.empty()) first = seed.substr(0, utf8_step(seed, 0));
    if (!first.empty()) {
        Style st;
        st.font_size = box.w * 0.42f;
        st.font_weight = 700;
        st.align = Align::Center;
        st.valign = VAlign::Middle;
        c.ui.draw_text(first, box, Color(255, 255, 255, 215), st);
    }
}


// ---------- 自绘进度条 / 音量条 ----------
// 为什么不用 ui.slider：它的判定是"这一帧鼠标按住且自己是 active"，按下与松开
// 落在同一帧的快速点击不会触发（合成点击实测无效，真人快点也一样）。
// 播放器最常用的就是"点一下进度条跳到那里"，所以这里自己实现：
// 按下开始拖，松手才提交一次 seek —— 拖动过程中不反复调 MCI。
struct SeekBar {
    bool dragging = false;
    float drag_pos = 0.0f;
};

static bool seek_bar(Ctx& c, float value, float max_value, const Rect& box, SeekBar* st, float* committed, float hit_margin = 6.0f, bool live = false) {
    const auto& in = c.ui.input();
    const bool enabled = max_value > 0.001f;
    const bool available = c.ui.pointer_available();
    const bool inside = available && box.outset(hit_margin).contains(in.mouse.x, in.mouse.y);
    if (!available || !enabled) st->dragging = false;

    // 按下的那一刻就按鼠标位置取值 —— 否则"按下"沿用旧值，
    // 快速点击（按下与松开之间没有拖动）会 seek 回原地，看起来像没反应。
    auto t_at_mouse = [&]() {
        const float half = 7.0f;
        return std::min(1.0f, std::max(0.0f, (in.mouse.x - box.x - half) /
                                                     std::max(box.w - 2.0f * half, 1.0f)));
    };

    bool commit = false;
    if (enabled && inside && in.pressed[0]) {
        st->dragging = true;
        st->drag_pos = max_value * t_at_mouse();
    }
    if (st->dragging) {
        if (in.down[0]) {
            st->drag_pos = max_value * t_at_mouse();
            // 音量需要边拖边生效；进度条仍只在松手时提交，避免拖动中反复 seek。
            if (live && committed) { *committed = st->drag_pos; commit = true; }
        } else {
            commit = in.released[0];
            st->dragging = false;
        }
    }

    // 松手这一帧调用方尚未写回 value，必须显示刚提交的位置，不能画回旧值。
    const float shown = std::min(max_value, std::max(0.0f, st->dragging || commit ? st->drag_pos : value));
    const float t = enabled ? shown / max_value : 0.0f;

    const float track_h = 4.0f;
    const Rect track{box.x + 7.0f, box.cy() - track_h * 0.5f, std::max(box.w - 14.0f, 1.0f), track_h};
    c.ui.fill_rect(track, c.th.track, track_h * 0.5f);
    if (t > 0.0f)
        c.ui.fill_rect({track.x, track.y, std::max(track.w * t, track_h), track.h}, c.th.tint, track_h * 0.5f);

    const float kx = track.x + track.w * t;
    const Rect knob = Rect::centered(kx, box.cy(), st->dragging ? 13.0f : 11.0f, st->dragging ? 13.0f : 11.0f);
    c.ui.drop_shadow(knob, knob.h * 0.5f, 3.0f, Color(0, 0, 0, 60), 0.5f);
    c.ui.fill_circle(knob.cx(), knob.cy(), knob.w * 0.5f, Color(255, 255, 255));

    if (commit) {
        if (committed) *committed = st->drag_pos;
        c.ui.request_animation_frame(); // 补绘一次，显示调用方更新后的音量文字、图标和位置。
    }
    return commit;
}

// 有封面就画封面，没有就画渐变。图片解码与下载都在 cover::Store 里异步进行，
// 这里每帧只是一次 map 查询 —— 没就绪就先显示渐变，到货后自动换过来。
static void cover_art(Ctx& c, const std::string& url, const std::string& seed, const Rect& box, float radius) {
    if (!url.empty()) {
        if (auto img = cover_image(url); img && img->w > 0) {
            c.ui.draw_bitmap(box, img->rgba.data(), img->w, img->h, radius);
            return;
        }
    }
    procedural_cover(c, seed, box, radius);
}

// ---------- 侧栏 ----------
static void draw_brand(Ctx& c, const Rect& box) {
    const auto& icon = brand_icon();
    if (!icon.rgba.empty()) c.ui.draw_bitmap(box, icon.rgba.data(), icon.w, icon.h);
}
static void sidebar(Ctx& c) {
    if (mobile) return;
    const float w = kSidebar;
    c.ui.fill_rect({0, 0, w, c.H}, c.th.sidebar_bg);
    c.ui.fill_rect({w - 1, 0, 1, c.H}, c.th.separator);

    Style logo;
    logo.font_size = 19.0f;
    logo.font_weight = 700;
    draw_brand(c, {18, 17, 34, 34});
    c.ui.draw_text("aino", {60, 20, 80, 26}, c.th.label, logo);
    Style sub;
    sub.font_size = 10.5f;
    sub.font_weight = 600;
    const float lw = c.ui.text_width("aino", 19.0f, 700);
    c.ui.draw_text("PLAYER", {60 + lw + 7, 26, 80, 16}, c.th.label3, sub);

    const char* navs[7] = {"发现", "在线搜索", "歌单", "最近播放", "下载管理", "音源", "设置"};
    const int tabs[7] = {1, 0, 3, 7, 6, 4, 5};
    const SystemIcon icons[7] = {SystemIcon::Star, SystemIcon::Search, SystemIcon::People, SystemIcon::Timer, SystemIcon::Download, SystemIcon::Network, SystemIcon::Settings};
    for (int i = 0; i < 7; ++i) {
        const Rect box{12, 66.0f + float(i) * 32.0f, w - 24, 30};
        if (c.ui.nav_item(navs[i], c.model.ui.tab == tabs[i], box, Style().padded(34, 0))) {
            c.ui.set_focus(nullptr);
            if (tabs[i] == 3 && c.model.ui.tab == 3 && c.model.playlist.open) playlist_home();
            c.model.ui.tab = tabs[i];
        }
        c.ui.system_icon(icons[i], {box.x + 11, box.y + 7, 16, 16}, c.model.ui.tab == tabs[i] ? c.th.tint : c.th.label2);
    }
    if (c.ui.button("通知", {w - 76, 318, 54, 24}, Style().ghost().font(11)))
        c.model.ui.notifications_open = true;

    c.ui.fill_rect({20, 308, w - 40, 1}, c.th.separator);

    Style sec;
    sec.font_size = 10.5f;
    sec.font_weight = 600;
    c.ui.draw_text("音源状态", {22, 324, 120, 16}, c.th.label2, sec);

    // 只列还在的平台（kSourceCount 留着空位是为了资料库里的历史 int）
    for (int slot = 0; slot < music::kPlatformCount; ++slot) {
        const music::Source src = music::kPlatforms[slot];
        const int i = int(src);
        const float y = 346.0f + float(slot) * 26.0f;
        const bool on = (c.model.ui.src_mask >> i) & 1u;
        c.ui.fill_circle(26, y + 8, 3.5f, on ? source_color(src) : c.th.label4);

        Style name;
        name.font_size = 12.0f;
        name.font_weight = 500;
        c.ui.draw_text(music::source_name(src), {38, y, 72, 16}, on ? c.th.label : c.th.label3,
                       name);

        std::string tail;
        for (const auto& r : c.s.reports) {
            if (int(r.source) != i) continue;
            if (r.pending) tail = "搜索中…";
            else if (!r.ok && r.count == 0) {
                // 失败要写清原因（需登录 / 超时 / 关闭），不能只画一道横线
                if (r.err.find("需登录") != std::string::npos) tail = "需登录";
                else if (r.err.find("超时") != std::string::npos) tail = "超时";
                else if (r.err.find("已关闭") != std::string::npos) tail = "关闭";
                else tail = "失败";
            } else {
                tail = std::to_string(r.count);
                if (r.ms > 0) tail += " · " + std::to_string(r.ms) + "ms";
            }
        }
        Style ts;
        ts.font_size = 10.5f;
        ts.align = Align::Right;
        c.ui.draw_text(ellipsize(c.ui, tail, 76, 10.5f), {w - 94, y, 74, 16}, c.th.label3, ts);
    }

    // 自报数字：帧耗时 + 缓存（不写形容词，写数字）
    char buf[128];
    std::snprintf(buf, sizeof buf, "帧 %.1fms · 缓存 %s", c.model.ui.frame_ms, fmt_size(c.s.cached_bytes).c_str());
    Style foot;
    foot.font_size = 10.0f;
    const float foot_y = c.bar_y - 34.0f;   // 必须在播放条上沿之上，否则被它盖住
    c.ui.draw_text("aino player · 多音源", {22, foot_y, w - 44, 14}, c.th.label4, foot);
    c.ui.draw_text(buf, {22, foot_y + 16, w - 44, 14}, c.th.label3, foot);
}

// ---------- 结果行 ----------
static void result_row_mobile(Ctx& c, const music::Track& t, int index, const Rect& box, bool is_playing, bool playlist_mode) {
    const int nvar = int(t.variants.size());
    const int chosen = std::min<int>(t.chosen, std::max(0, nvar - 1));
    const float mid_y = box.y + box.h * 0.5f;
    const Rect more{box.right() - 42, mid_y - 21, 42, 42};
    const Rect favorite{more.x - 40, mid_y - 21, 40, 42};
    const Rect source{favorite.x - 48, mid_y - 20, 48, 40};
    int pill_clicked = -1;
    if (nvar > 1) {
        std::vector<std::string> names;
        for (const auto& variant : t.variants) names.emplace_back(music::source_name(variant.source));
        c.ui.menu("源", names, &pill_clicked, source, Style().font(10.5f));
    }
    const bool saved = c.model.favorites.contains(t);
    const bool favorite_clicked = c.ui.item("", "", "", favorite, Style().corner(6));
    const bool more_clicked = c.ui.item("", "", "", more, Style().corner(6));
    const Rect play_cover{box.x + 8, box.y + 10, 44, 44};
    const bool cover_clicked = c.ui.item("", "", "", play_cover, Style().ghost());
    const bool row_clicked = c.ui.item("", "", "", box, Style().corner(8).padded(0, 0));
    if (is_playing) c.ui.fill_rect(box, c.th.tint.scaled_alpha(0.15f), 8.0f);
    draw_row_selection(c, t, box);

    const Rect cov{box.x + 8, box.y + 10, 44, 44};
    cover_art(c, t.cover_url, t.title, cov, 7.0f);
    if (is_playing) {
        const Rect ind{cov.right() - 17.0f, cov.y + 3.0f, 14.0f, 14.0f};
        c.ui.fill_rect(ind, Color(0, 0, 0, 120), 4.0f);
        draw_playing_bars(c.ui, {ind.x + 2.5f, ind.y + 3.0f, 9.0f, 8.0f}, Color(255, 255, 255, 240));
    }
    const float text_x = cov.right() + 10;
    const float right_x = nvar > 1 ? source.x : favorite.x;
    const float max_text = std::max(20.0f, right_x - text_x - 8);
    Style ts;
    ts.font_size = 13.5f;
    ts.font_weight = 600;
    c.ui.draw_text(ellipsize(c.ui, t.title, max_text, 13.5f, 600), {text_x, box.y + 11, max_text, 18}, c.th.label, ts);
    Style ds;
    ds.font_size = 10.5f;
    std::string sub = t.artist;
    if (nvar > 0) sub += (sub.empty() ? "" : " · ") + std::string(music::source_name(t.variants[size_t(chosen)].source));
    c.ui.draw_text(ellipsize(c.ui, sub, max_text, 10.5f), {text_x, box.y + 34, max_text, 16}, c.th.label2, ds);
    c.ui.fill_rect({box.x + 8, box.bottom() - 1, box.w - 16, 1}, c.th.separator.scaled_alpha(0.6f));

    if (saved) c.ui.fill_rect(favorite, c.th.tint.scaled_alpha(0.12f), 6);
    c.ui.system_icon(SystemIcon::Star, favorite.center(14, 14), saved ? c.th.tint : c.th.label3);
    c.ui.system_icon(SystemIcon::Menu, more.center(13, 13), c.th.label2);

    if (favorite_clicked) { c.ui.set_focus(nullptr); favorite_toggle(t); }
    if (more_clicked) open_touch_menu(c, t);
    if (pill_clicked >= 0 && pill_clicked != chosen) {
        c.ui.set_focus(nullptr);
        if (playlist_mode) playlist_choose_source(index, pill_clicked, is_playing);
        else choose_search_source(index, pill_clicked, is_playing);
    }
    if (!more_clicked && !favorite_clicked && pill_clicked < 0 && (cover_clicked || row_clicked)) {
        c.ui.set_focus(nullptr);
        if (row_selection && (row_selection->selecting || !row_selection->ids.empty())) select_song(c, track_uid(t));
        else if (playlist_mode) playlist_play(index); else play_search_result(index);
    }
}
static void result_row(Ctx& c, const music::Track& t, int index, const Rect& box, bool is_playing, bool playlist_mode = false) {
    if (mobile || touch_input) { result_row_mobile(c, t, index, box, is_playing, playlist_mode); return; }
    const int nvar = int(t.variants.size());
    const float dur_w = 50.0f;
    const float dl_w = 26.0f;
    const float q_w = 26.0f;   // 「加入队列」占位，和下载按钮并排
    const float fav_w = 26.0f;
    const bool has_parts = std::any_of(t.variants.begin(), t.variants.end(), [](const auto& v) {
        return v.source == music::Source::Bilibili && v.native_id.empty();
    });
    const float parts_w = has_parts ? 46.0f : 0.0f;
    const float pill_h = 18.0f;
    const float mid_y = box.y + box.h * 0.5f;

    float pills_w = 0;
    for (const auto& v : t.variants)
        pills_w += tw_cached(c.ui, music::source_name(v.source), 10.5f) + 16.0f + 4.0f;

    const bool compact_sources = box.w - 76 - pills_w - dur_w - dl_w - q_w - fav_w - parts_w - 18 < 120;
    if (compact_sources) pills_w = 44;

    // ---- 1) 先把右侧的小控件"认领"掉，再画整行 ----
    // aino 的按下只属于**第一个**包含指针的控件（press_taken）。整行的 item 若先画，
    // 这些按钮就永远收不到点击 —— 症状是"点下载 / 点药丸，结果重新播放了整行"。
    const Rect dl{box.right() - dur_w - 6 - dl_w + 2, mid_y - 11.0f, 22.0f, 22.0f};
    const Rect qa{dl.x - q_w, mid_y - 11.0f, 22.0f, 22.0f};
    const Rect favorite{qa.x - fav_w, mid_y - 11.0f, 22.0f, 22.0f};
    const bool saved = c.model.favorites.contains(t);
    const bool favorite_clicked = c.ui.item("", "", "", favorite, Style().corner(6));
    const bool parts_clicked = has_parts && c.ui.button("分 P", {favorite.x - parts_w, mid_y - 12, 42, 24}, Style().font(10.5f));
    int pct = -1;
    bool dl_done = false, dl_failed = false;
    const std::string uid = track_uid(t);
    if (auto it = c.model.downloads.find(uid); it != c.model.downloads.end()) {
        pct = it->second.percent;
        dl_done = it->second.done;
        dl_failed = it->second.failed;
    }
    const bool row_hover = c.ui.pointer_available() && box.contains(c.ui.input().mouse.x, c.ui.input().mouse.y);
    const bool dl_show = row_hover || dl_done || dl_failed || pct >= 0;
    bool dl_clicked = false;
    if (dl_show && c.ui.item("", "", "", dl, Style().corner(6))) dl_clicked = true;
    bool qa_clicked = false;
    if (row_hover && c.ui.item("", "", "", qa, Style().corner(6))) qa_clicked = true;

    const int chosen = std::min<int>(t.chosen, std::max(0, nvar - 1));
    Rect pill_rect[6];
    int pill_n = 0;
    {
        float px = box.right() - dur_w - 6 - dl_w - q_w - fav_w - parts_w - pills_w;
        for (int i = 0; !compact_sources && i < nvar && i < 6; ++i) {
            const float w = tw_cached(c.ui, music::source_name(t.variants[size_t(i)].source), 10.5f) + 16.0f;
            pill_rect[pill_n++] = Rect(px, mid_y - pill_h * 0.5f, w, pill_h);
            px += w + 4.0f;
        }
    }
    int pill_clicked = -1;
    if (compact_sources) {
        std::vector<std::string> names;
        for (const auto& variant : t.variants) names.emplace_back(music::source_name(variant.source));
        const Rect source_menu{favorite.x - parts_w - 50, mid_y - 12, 44, 24};
        c.ui.menu("源", names, &pill_clicked, source_menu, Style().font(10.5f));
    }
    for (int i = 0; i < pill_n; ++i)
        if (c.ui.item("", "", "", pill_rect[i], Style().corner(9))) pill_clicked = i;

    const Rect play_cover{box.x + 10, box.y + 10, 44, 44};
    const bool cover_clicked = c.ui.item("", "", "", play_cover, Style().ghost());
    // ---- 2) 整行 ----
    const bool row_clicked = c.ui.item("", "", "", box, Style().corner(8).padded(0, 0));
    if (is_playing) c.ui.fill_rect(box, c.th.tint.scaled_alpha(0.15f), 8.0f);
    draw_row_selection(c, t, box);

    const Rect cov{box.x + 10, box.y + 10, 44, 44};
    cover_art(c, t.cover_url, t.title, cov, 7.0f);
    if (row_hover) { c.ui.fill_rect(cov, Color(0, 0, 0, 95), 7); c.ui.system_icon(SystemIcon::Play, cov.center(18, 18), Color(255, 255, 255)); }
    if (is_playing) {
        // 垫一层暗底：封面底色偏浅时白条会"消失"（七里香那张就是白底图）
        const Rect ind{cov.right() - 17.0f, cov.y + 3.0f, 14.0f, 14.0f};
        c.ui.fill_rect(ind, Color(0, 0, 0, 120), 4.0f);
        draw_playing_bars(c.ui, {ind.x + 2.5f, ind.y + 3.0f, 9.0f, 8.0f}, Color(255, 255, 255, 240));
    }

    const float text_x = cov.right() + 12;
    const float max_text = std::max(20.0f, box.w - (text_x - box.x) - pills_w - dur_w - dl_w - q_w - fav_w - parts_w - 18);

    Style ts;
    ts.font_size = 13.5f;
    ts.font_weight = 600;
    c.ui.draw_text(ellipsize(c.ui, t.title, max_text, 13.5f, 600), {text_x, box.y + 11, max_text, 18}, c.th.label,
                   ts);

    Style ds;
    ds.font_size = 11.0f;
    std::string sub = t.artist;
    if (!t.album.empty()) sub += " · " + t.album;
    c.ui.draw_text(ellipsize(c.ui, sub, max_text, 11.0f), {text_x, box.y + 33, max_text, 16}, c.th.label2, ds);

    // 药丸：每个源一枚，点它切换取流源
    for (int i = 0; i < pill_n; ++i) {
        const music::Variant& v = t.variants[size_t(i)];
        const std::string label = music::source_name(v.source);
        const Rect& pill = pill_rect[i];
        const bool is_chosen = (i == chosen);
        const Color col = source_color(v.source);
        if (is_chosen) {
            c.ui.fill_rect(pill, col.scaled_alpha(0.15f), 9.0f);
            c.ui.stroke_rect(pill, col.scaled_alpha(0.5f), 9.0f, 1.0f);
        } else {
            c.ui.fill_rect(pill, c.th.fill3, 9.0f);
        }
        Style ps;
        ps.font_size = 10.5f;
        ps.font_weight = is_chosen ? 600 : 400;
        ps.align = Align::Center;
        c.ui.draw_text(label, {pill.x, pill.y, pill.w, pill.h}, is_chosen ? col : c.th.label2, ps);
    }

    // 下载按钮：常态不画（行里已经很满），hover 或"下载中 / 已完成 / 失败"时才出现
    if (dl_show) {
        if (dl_done) {
            c.ui.system_icon(SystemIcon::Check, dl.center(13, 13), c.th.tint);
        } else if (dl_failed) {
            c.ui.system_icon(SystemIcon::Warning, dl.center(13, 13), c.th.red);
        } else if (pct >= 0) {
            Style ps;
            ps.font_size = 8.5f;
            ps.align = Align::Center;
            ps.valign = VAlign::Middle;
            c.ui.draw_text(std::to_string(pct), dl, c.th.tint, ps);
        } else {
            c.ui.system_icon(SystemIcon::Download, dl.center(13, 13), c.th.label2);
        }
    }

    if (row_hover) c.ui.system_icon(SystemIcon::Plus, qa.center(13, 13), c.th.label2);
    if (saved) c.ui.fill_rect(favorite, c.th.tint.scaled_alpha(0.12f), 6);
    c.ui.system_icon(SystemIcon::Star, favorite.center(13, 13), saved ? c.th.tint : c.th.label3);

    Style dur;
    dur.font_size = 11.0f;
    dur.align = Align::Right;
    c.ui.draw_text(fmt_time(t.duration_ms), {box.right() - dur_w - 6, box.y, dur_w, box.h}, c.th.label3, dur);

    c.ui.fill_rect({box.x + 10, box.bottom() - 1, box.w - 20, 1}, c.th.separator.scaled_alpha(0.6f));

    c.ui.tooltip({text_x, box.y + 7, max_text, 44}, t.title + (sub.empty() ? "" : "\n" + sub));
    c.ui.tooltip(favorite, saved ? "取消收藏" : "收藏歌曲");
    c.ui.tooltip(qa, "添加到播放队列");
    c.ui.tooltip(dl, dl_failed ? "下载失败，点击重试" : dl_done ? "已下载" : "下载歌曲");
    if (dl_clicked) { c.ui.set_focus(nullptr); start_download(t, c.model.ui.settings); }
    if (favorite_clicked) { c.ui.set_focus(nullptr); favorite_toggle(t); }
    if (parts_clicked) { c.ui.set_focus(nullptr); bilibili_open_parts(t); }
    if (qa_clicked) {
        c.ui.set_focus(nullptr);
        // 「＋」= 追加到队列末尾（不覆盖当前列表）
        if (queue_push(t)) toast("已加入队列：" + t.title, 2600);
        else toast("队列里已经有这首了", 2600);
    }
    if (pill_clicked >= 0 && pill_clicked != chosen) {
        c.ui.set_focus(nullptr);
        if (playlist_mode) playlist_choose_source(index, pill_clicked, is_playing);
        else choose_search_source(index, pill_clicked, is_playing);
    }
    if (cover_clicked) {
        c.ui.set_focus(nullptr);
        if (playlist_mode) playlist_play(index); else play_search_result(index);
    }
    else if (row_clicked) {
        const std::string row_key = std::string(playlist_mode ? "pl:" : "sr:") + std::to_string(index) + ":" + uid;
        if (row_selection) {
            if (row_clicks.consume_double_click(row_key)) {
                c.ui.set_focus(nullptr);
                if (playlist_mode) playlist_play(index); else play_search_result(index);
            } else {
                select_song(c, uid);
            }
            return;
        }
        c.ui.set_focus(nullptr);
        if (playlist_mode) playlist_play(index); else play_search_result(index);
    }
}

// ---------- 歌单页（网易云 / QQ 两个账号共用一套版式） ----------
// site：0 = 网易云，1 = QQ
static void playlist_row(Ctx& c, int site, int index, const Rect& box) {
    std::string name, cover;
    int count = 0;
    if (site == 1) {
        const qq::Playlist& pl = c.model.qq.playlists[size_t(index)];
        name = pl.name;
        cover = pl.cover;
        count = pl.count;
    } else {
        const ne::Playlist& pl = c.model.netease.playlists[size_t(index)];
        name = pl.name;
        cover = pl.cover;
        count = pl.count;
    }
    const bool sync_here = c.model.sync_site == site && c.model.sync_index == index;

    // 同步按钮必须先于整行绘制：aino 的"按下"只归第一个包含指针的控件，
    // 整行先画的话这个按钮永远收不到点击（结果就是"点同步变成了打开歌单"）。
    // 移动端窄屏用紧凑按钮（保存/同步），给标题多留一点宽度。
    const float save_w = mobile ? 46.0f : 80.0f, sync_w = mobile ? 46.0f : 60.0f;
    const Rect sync_btn{box.right() - 8 - sync_w, box.y + box.h * 0.5f - 13, sync_w, 26};
    const Rect save_btn{sync_btn.x - 6 - save_w, sync_btn.y, save_w, 26};
    const bool save_clicked = c.ui.button(mobile ? "保存" : "保存到本地", save_btn, Style().font(10.5f));
    const bool hover = c.ui.pointer_available() && box.contains(c.ui.input().mouse.x, c.ui.input().mouse.y);
    Style sync_style = Style().corner(7);
    sync_style.disabled = c.model.sync_site >= 0;
    const bool sync_clicked = c.ui.item("", "", "", sync_btn, sync_style);
    c.ui.tooltip(sync_btn, "将当前播放队列添加到此在线歌单");

    const bool row_clicked = c.ui.item("", "", "", box, Style().corner(8));

    const Rect cov{box.x + 10, box.y + 10, 44, 44};
    cover_art(c, cover, name, cov, 7.0f);

    Style ts;
    ts.font_size = 13.5f;
    ts.font_weight = 600;
    const float max_w = box.w - 78 - (mobile ? 116.0f : 188.0f);
    c.ui.draw_text(ellipsize(c.ui, name, max_w, 13.5f, 600), {cov.right() + 12, box.y + 11, max_w, 18},
                   c.th.label, ts);
    Style ds;
    ds.font_size = 11.0f;
    c.ui.draw_text(std::to_string(count) + " 首", {cov.right() + 12, box.y + 33, max_w, 16}, c.th.label2, ds);

    // 按钮常显（只悬停才显示的话根本没人知道能同步），悬停时描边加深
    c.ui.stroke_rect(sync_btn, sync_here ? c.th.tint.scaled_alpha(0.6f)
                                        : (hover ? c.th.separator : c.th.separator.scaled_alpha(0.55f)),
                     7.0f, 1.0f);
    Style bs;
    bs.font_size = 10.5f;
    bs.align = Align::Center;
    c.ui.draw_text(sync_here ? (mobile ? "同步中" : "同步中…") : (mobile ? "同步" : "同步到此"), {sync_btn.x, sync_btn.y, sync_btn.w, sync_btn.h},
                   sync_here ? c.th.tint : c.th.label2, bs);

    c.ui.fill_rect({box.x + 10, box.bottom() - 1, box.w - 20, 1}, c.th.separator.scaled_alpha(0.6f));

    if (save_clicked) library_save_remote(site, index);
    else if (sync_clicked) playlist_sync_to(site, index);
    else if (row_clicked && !sync_btn.contains(c.ui.input().mouse.x, c.ui.input().mouse.y)) {
        if (site == 1) qq_open_playlist(index);
        else ne_open_playlist(index);
    }
}

// ---------- 发现页（热搜 + 热门歌单）----------
// 热搜词点一下直接搜；热门歌单点一下直接载入列表（能播能下能出歌词）。
static void discover_chips(Ctx& c, const Rect& box, const disc::Heats& h, float* used_h) {
    float x = box.x;
    float y = box.y;
    const float row_h = touch_input && mobile && !short_screen ? 33.0f : 30.0f;
    const float gap = 8.0f;
    const float max_y = box.y + box.h;

    Style cs;
    cs.font_size = 11.0f;
    cs.valign = VAlign::Middle;
    cs.align = Align::Center;
    const auto source = music::discovery_source(c.model.ui.disc_site);
    const auto title = std::string(music::source_name(source)) + " · 热搜";

    if (h.words.empty()) {
        if (h.err.empty()) c.ui.muted_text("热搜为空", {box.x, box.y, box.w, 24}, Style().font(10.5f));
        else error_notice(c, title, h.err, {box.x, box.y, box.w, 24});
        *used_h = 30.0f;
        return;
    }
    if (!h.err.empty()) {
        error_notice(c, title, "刷新失败，仍显示上次热搜：" + h.err, {box.x, y, box.w, 24});
        y += row_h;
    }
    for (size_t i = 0; i < h.words.size(); ++i) {
        const std::string& w = h.words[i].text;
        const float tw = std::min(box.w, tw_cached(c.ui, w, 11.0f) + 24.0f);
        if (x > box.x && x + tw > box.right()) {
            x = box.x;
            y += row_h;
        }
        if (y + row_h > max_y) break;
        const Rect chip{x, y, tw, row_h - 5};
        const bool hovered = c.ui.pointer_available() && chip.contains(c.ui.input().mouse.x, c.ui.input().mouse.y);
        // 顺序很重要：先画底色和字，最后再交给 item 认领按压。
        // 反过来（item 先、底色后）时按压会被随后绘制的填充层吃掉，点不动。
        c.ui.fill_rect(chip, hovered ? c.th.tint.scaled_alpha(0.18f) : c.th.fill3, 12.0f);
        // 前三名给一点强调色：热榜的味道全在名次上
        const Color fg = (i < 3) ? c.th.tint : c.th.label2;
        c.ui.draw_text(ellipsize(c.ui, w, tw - 16, 11), chip, fg, cs);
        c.ui.tooltip(chip, w);
        const bool hot = c.ui.item("", "", "", chip, Style().corner(12));
        if (hot) {
            c.model.ui.query = w;
            c.model.ui.src_mask = 1u << int(music::discovery_source(c.model.ui.disc_site));
            c.model.ui.config_dirty = true;
            c.model.ui.tab = 0;
            c.model.ui.search_kind = 0;
            start_search();
        }
        x += tw + gap;
    }
    *used_h = (y - box.y) + row_h;
}

static void save_discover_card(const disc::Card& cd) {
    library::Playlist playlist;
    playlist.source = cd.source; playlist.remote_id = cd.id;
    playlist.key = std::string(music::source_key(cd.source)) + "#" + cd.id;
    playlist.name = cd.name; playlist.cover = cd.cover;
    library_fetch(std::move(playlist));
}

static void discover_card_row(Ctx& c, const disc::Card& cd, const Rect& box) {
    const bool save_clicked = c.ui.button("保存", {box.right() - 110, box.y + box.h * 0.5f - 12, 52, 24}, Style().font(10.5f));
    const bool hover = c.ui.pointer_available() && box.contains(c.ui.input().mouse.x, c.ui.input().mouse.y);
    const bool clicked = c.ui.item("", "", "", box, Style().corner(9));
    if (hover) c.ui.fill_rect(box, c.th.fill3.scaled_alpha(0.7f), 9.0f);

    const Rect cov{box.x + 6, box.y + (box.h - 48.0f) * 0.5f, 48, 48};
    cover_art(c, cd.cover, cd.name, cov, 7.0f);

    const float tx = cov.right() + 12;
    const float tw = box.w - (tx - box.x) - 120.0f;

    Style ns;
    ns.font_size = 13.0f;
    ns.font_weight = 600;
    c.ui.draw_text(ellipsize(c.ui, cd.name, tw, 13.0f, 600), {tx, box.y + 10, tw, 18}, c.th.label, ns);

    std::string meta = cd.creator;
    if (cd.plays > 0) meta += (meta.empty() ? "" : " · ") + disc::human_count(cd.plays) + " 播放";
    if (cd.count > 0) meta += " · " + std::to_string(cd.count) + " 首";
    if (meta.empty()) meta = music::source_name(cd.source);
    Style ms;
    ms.font_size = 10.5f;
    c.ui.draw_text(ellipsize(c.ui, meta, tw, 10.5f), {tx, box.y + 32, tw, 16}, c.th.label3, ms);

    if (cd.official) {
        const Rect badge{box.right() - 46, box.y + box.h * 0.5f - 9, 34, 18};
        c.ui.fill_rect(badge, c.th.tint.scaled_alpha(0.16f), 5.0f);
        Style bs;
        bs.font_size = 9.5f;
        bs.align = Align::Center;
        bs.valign = VAlign::Middle;
        c.ui.draw_text("榜", badge, c.th.tint, bs);
    }
    if (save_clicked) save_discover_card(cd);
    else if (clicked) open_playlist_card(cd);
}

// 汽水 LX 提供歌曲搜索。主题来自播放器，列表由脚本按主题实时检索。
static void open_radio(Ctx& c);
static void discover_qishui(Ctx& c, float x, float w) {
    auto& state = c.model.ui;
    const auto& d = c.model.discovery;
    static const std::vector<std::string> topics{"华语流行", "轻音乐", "民谣", "电子", "摇滚", "说唱", "国风", "爵士"};
    const float controls_y = landscape ? 56.f : 98.f;
    const float control_h = landscape ? 42.f : 32.f;
    float y = controls_y + control_h + 10;
    int topic = int(std::find(topics.begin(), topics.end(), state.qishui_topic) - topics.begin());
    if (c.ui.select(topics, &topic, {x, controls_y, std::min(140.0f, w - (landscape ? 230 : 172)), control_h}, Style().font(12))) {
        state.qishui_topic = topics[size_t(topic)];
        disc_refresh(state.disc_site);
    }
    if (c.ui.button("搜索汽水", {x + w - 164, controls_y, 80, control_h}, Style().primary().font(11))) {
        state.src_mask = 1u << int(music::Source::Qishui);
        state.config_dirty = true;
        state.tab = 0;
        state.search_kind = 0;
        if (!music::text::trim(state.query).empty()) start_search();
        focus_input(c.ui, &state.query);
    }
    if (landscape && c.ui.button("电台", {x + w - 222, controls_y, 54, control_h}, Style().font(11))) open_radio(c);
    if (c.ui.button("订阅管理", {x + w - 80, controls_y, 80, control_h}, Style().font(11))) {
        state.source_sub_open = true;
    }
    if (!state.settings.lane_on(music::Lane::JsSource)) {
        if (c.ui.button("启用第三方音源", {x, y, 144, control_h}, Style().font(12))) {
            state.settings.lane_enable[int(music::Lane::JsSource)] = true;
            state.config_dirty = true;
            disc_refresh(state.disc_site);
        }
        return;
    }
    if (d.site != state.disc_site || d.query != state.qishui_topic) {
        c.ui.spinner({x + w / 2 - 10, y + 8, 20, 20});
        return;
    }
    if (!d.err.empty()) {
        error_notice(c, "汽水 · 主题歌曲", d.err, {x, y, w, 28});
        y += 32;
    }
    if (d.songs.empty()) {
        if (d.loading) c.ui.spinner({x + w / 2 - 10, y + 8, 20, 20});
        else c.ui.muted_text(d.err.empty() ? "暂无歌曲，试试其他主题" : "请检查网络，或在「订阅管理」中检查六源合一，再刷新。",
                             {x, y, w, 44}, Style().font(11).wrap_text());
        return;
    }
    const Rect list{x, y, w, c.bar_y - y - 6};
    if (list.h < 36) return;
    auto scroll = c.ui.scroll(list, float(d.songs.size() + 1) * kRowHeight);
    if (state.discover_scroll_to_top) { scroll.to(0); state.discover_scroll_to_top = false; }
    draw_scrolled_rows(scroll, int(d.songs.size()) + 1, kRowHeight, [&](int i, const Rect& row) {
        if (i == int(d.songs.size())) {
            auto style = Style().font(11);
            style.disabled = d.loading || !d.more;
            if (c.ui.button(d.loading ? "加载中…" : d.more ? "加载更多歌曲" : "已显示全部歌曲",
                            row.center(150, 32), style)) disc_more();
            return;
        }
        const auto& track = d.songs[size_t(i)];
        const Rect more{row.right() - 42, row.y + 10, 42, 44};
        const Rect favorite{more.x - 42, more.y, 42, 44};
        const Rect song{row.x, row.y, row.w - 84, row.h};
        capture_song_menu(c, track, song, list);
        const bool current = track_uid(track) == c.s.now_uid;
        if (current) c.ui.fill_rect(row, c.th.tint.scaled_alpha(0.1f), 8);
        if (c.ui.item("", "", "", song, Style().corner(8))) play_discovery_song(i);
        cover_art(c, track.cover_url, track.title, {row.x + 6, row.y + 10, 44, 44}, 6);
        const float width = song.w - 68;
        c.ui.draw_text(ellipsize(c.ui, track.title, width, 13, 600), {row.x + 60, row.y + 10, width, 22},
                       current ? c.th.tint : c.th.label, Style().font(13).weight(600));
        c.ui.muted_text(ellipsize(c.ui, track.artist, width, 11), {row.x + 60, row.y + 33, width, 20}, Style().font(11));
        if (c.ui.icon_button("", favorite, Style().ghost())) favorite_toggle(track);
        c.ui.system_icon(SystemIcon::Star, favorite.center(17, 17), c.model.favorites.contains(track) ? c.th.tint : c.th.label3);
        if (touch_input || mobile) {
            if (c.ui.icon_button("", more, Style().ghost())) open_touch_menu(c, track);
            c.ui.system_icon(SystemIcon::Menu, more.center(16, 16), c.th.label2);
        } else if (c.ui.button("相似", more, Style().ghost().font(11))) play_similar(track);
    });
    scroll.close();
}

static const music::Track* radio_seed(Ctx& c) {
    if (!c.s.now_track.variants.empty()) return &c.s.now_track;
    const auto& recent = c.model.library.recent;
    return recent.empty() ? nullptr : &recent.front();
}

static void open_radio(Ctx& c) {
    if (!c.model.ui.radio_active) {
        const auto* seed = radio_seed(c);
        if (!seed) { c.model.ui.tab = 0; return; }
        play_similar(*seed);
    }
    c.model.ui.queue_open = true;
    c.model.ui.lyrics_open = false;
}

static void radio_banner(Ctx& c, const Rect& box) {
    const auto* seed = radio_seed(c);
    const bool active = c.model.ui.radio_active;
    const Color white = Color::white();
    c.ui.fill_rect_grad(box, Color::hex(0x176C76), Color::hex(0x163D5D), 18);
    const float cx = box.right() - 42;
    const float cy = box.cy();
    // 声波与播放键均用矢量绘制，不依赖安卓符号字体。
    const float peaks[] = {9, 17, 30, 14, 24, 46, 26, 13, 34, 50, 24, 15};
    const int bars = box.w >= 320 ? 12 : 6;
    for (int i = 0; i < bars; ++i) {
        const float h = peaks[i];
        c.ui.fill_rect({cx - 34 - (bars - i) * 5, cy - h / 2, 3, h}, Color(118, 243, 222, 115), 1.5f);
    }
    c.ui.fill_circle(cx, cy, 29, Color(178, 255, 236, 35));
    c.ui.fill_circle(cx, cy, 22, Color::hex(0xAEF7E4));
    c.ui.system_icon(active ? SystemIcon::List : seed ? SystemIcon::Play : SystemIcon::Search,
                     {cx - 10, cy - 10, 20, 20}, Color::hex(0x123C4C));
    const float width = box.w - 98 - bars * 5;
    const auto hint = seed ? seed->title + (seed->artist.empty() ? "" : " · " + seed->artist)
                           : std::string("先搜索一首喜欢的歌");
    c.ui.draw_text(active ? "查看电台" : "漫游电台", {box.x + 17, box.y + 14, width, 27}, white,
                   Style().font(19).weight(700));
    c.ui.draw_text(ellipsize(c.ui, hint, width, 12), {box.x + 17, box.y + 45, width, 21},
                   Color::hex(0xD0F5F1), Style().font(12));
    if (c.ui.item("", "", "", box, Style().ghost().corner(18))) open_radio(c);
}

static void discover_tile(Ctx& c, const disc::Card& card, const Rect& art) {
    cover_art(c, card.cover, card.name, art, 14);
    if (card.plays > 0 || card.official) {
        const auto count = card.plays > 0 ? disc::human_count(card.plays) + " 播放" : std::string("榜单");
        const Rect badge{art.x + 8, art.bottom() - 29, std::min(art.w - 16, tw_cached(c.ui, count, 10) + 16), 21};
        c.ui.fill_rect(badge, Color(8, 19, 28, 182), 10);
        c.ui.draw_text(count, badge, Color::white(), Style().font(10).center());
    }
    const Rect save{art.right() - 44, art.y, 44, 44};
    c.ui.fill_circle(save.cx(), save.cy(), 14, Color(8, 19, 28, 182));
    c.ui.system_icon(SystemIcon::Star, save.center(16, 16), Color::white());
    const auto creator = card.creator.empty() ? std::string(music::source_name(card.source)) : card.creator;
    c.ui.draw_text(ellipsize(c.ui, card.name, art.w, 13, 600), {art.x, art.bottom() + 6, art.w, 21},
                   c.th.label, Style().font(13).weight(600));
    c.ui.draw_text(ellipsize(c.ui, creator, art.w, 11), {art.x, art.bottom() + 27, art.w, 17},
                   c.th.label2, Style().font(11));
    const bool saved = c.ui.icon_button("", save, Style().ghost());
    const bool opened = c.ui.item("", "", "", {art.x, art.y, art.w, art.h + 44}, Style().ghost().corner(14));
    if (saved) save_discover_card(card);
    else if (opened) open_playlist_card(card);
}

// Horizontal windows can scroll recommendations and cover art independently.
static void discover_grid(Ctx& c, const Rect& area, const DiscSnap& d) {
    constexpr float gap = 14;
    const bool columns_layout = landscape && area.w >= 560;
    Rect list = area;
    if (columns_layout) {
        const float rail = std::clamp(area.w * .34f, 218.f, 320.f);
        const Rect left{area.x, area.y, rail, area.h};
        auto side_scroll = c.ui.scroll(left, d.heats.words.empty() ? 186.f : 282.f);
        if (c.model.ui.discover_scroll_to_top) side_scroll.to(0);
        const float y = area.y - side_scroll.offset;
        radio_banner(c, {area.x, y + 4, rail, 82});
        c.ui.subheading("热搜", {area.x, y + 94, rail - 110, 42});
        auto daily = Style().font(12).corner(18);
        daily.disabled = c.model.ui.recommendation_loading;
        if (c.ui.button(daily.disabled ? "读取推荐…" : "每日推荐",
                        {left.right() - 100, y + 94, 100, 42}, daily)) daily_recommendations();
        float used = 0;
        if (d.loading && d.heats.words.empty()) c.ui.spinner({area.x + 8, y + 148, 20, 20});
        else discover_chips(c, {area.x, y + 144, rail, 132}, d.heats, &used);
        list.x += rail + gap;
        list.w -= rail + gap;
    }
    const float tile_width = landscape && list.h < 320 ? 128.f : 155.f;
    const int columns = std::clamp(int((list.w + gap) / tile_width), 2, landscape ? 8 : 5);
    const float side = (list.w - (columns - 1) * gap) / columns;
    const float pitch = side + 58;
    const int n = int(d.cards.size()), rows = (n + columns - 1) / columns;
    const float title_y = columns_layout ? 0.f : 212.f;
    const float header = title_y + (d.err.empty() ? 40.f : 74.f);
    auto scroll = c.ui.scroll(list, header + rows * pitch + 62);
    if (c.model.ui.discover_scroll_to_top) { scroll.to(0); c.model.ui.discover_scroll_to_top = false; }
    const float y = list.y - scroll.offset;
    if (scroll.offset < header) {
        if (!columns_layout) {
            if (scroll.offset < 88) radio_banner(c, {list.x, y + 6, list.w, 82});
            c.ui.subheading("热搜", {list.x, y + 102, 110, 26});
            auto daily = Style().font(12).corner(17);
            daily.disabled = c.model.ui.recommendation_loading;
            if (c.ui.button(daily.disabled ? "读取推荐…" : "每日推荐",
                            {list.right() - 100, y + 98, 100, 34}, daily)) daily_recommendations();
            float used = 0;
            if (d.loading && d.heats.words.empty()) c.ui.spinner({list.x, y + 148, 20, 20});
            else discover_chips(c, {list.x, y + 140, list.w, 66}, d.heats, &used);
        }
        c.ui.subheading(d.site >= 2 ? "歌单与榜单" : "热门歌单", {list.x, y + title_y, list.w - 30, 28});
        if (d.loading) c.ui.spinner({list.right() - 24, y + title_y + 4, 20, 20});
        if (!d.err.empty()) error_notice(c, "发现 · 歌单", d.err, {list.x, y + title_y + 32, list.w, 28});
    }
    const int first = std::max(0, int(std::floor((scroll.offset - header) / pitch)));
    const int end = std::min(rows, int(std::ceil((scroll.offset + list.h - header) / pitch)));
    for (int row = first; row < end; ++row) {
        for (int col = 0; col < columns && row * columns + col < n; ++col) {
            const Rect art{list.x + col * (side + gap), y + header + pitch * row, side, side};
            discover_tile(c, d.cards[size_t(row * columns + col)], art);
        }
    }
    const float bottom = y + header + rows * pitch;
    if (bottom < list.bottom() && n) {
        auto more = Style().font(12).corner(19);
        more.disabled = d.loading || !d.more;
        if (c.ui.button(d.loading ? "加载中…" : d.more ? "加载更多歌单" : "已显示全部歌单",
                        {list.cx() - 76, bottom, 152, 38}, more)) disc_more();
    } else if (!n && !d.loading && d.err.empty()) {
        c.ui.muted_text("暂无歌单，请稍后刷新", {list.x, bottom, list.w, 38}, Style().center());
    }
    scroll.close();
}

static void tab_discover(Ctx& c) {
    const float mx = kSidebar + page_margin;
    const float mw = c.W - mx - page_margin - right_panel_width(c);

    const bool portrait = touch_input && !landscape && mw >= 260 && c.bar_y > 250;
    const bool grid = (portrait || landscape) && music::discovery_source(c.model.ui.disc_site) != music::Source::Qishui;
    if (portrait) c.ui.draw_text("发现", {mx, 10, mw - 176, 36}, c.th.label, Style().font(23).weight(700));
    else if (!landscape) c.ui.heading("发现", {mx, 20, mw - 120, 30});
    if (!grid && !landscape) {
        auto radio_style = Style().font(11.5f);
        radio_style.disabled = !radio_seed(c) && !c.model.ui.radio_active;
        if (c.ui.button(c.model.ui.radio_active ? "查看电台" : "漫游电台",
                        {mx + mw - 104, portrait ? 10.0f : 16.0f, 104, 34}, radio_style)) open_radio(c);
    }
    static const auto labels = [] {
        std::vector<std::string> names;
        for (auto source : music::kDiscoveryPlatforms) names.emplace_back(music::source_name(source));
        return names;
    }();
    const bool narrow = portrait || mw < 420;
    int site = c.model.ui.disc_site;
    const Rect platforms = landscape ? Rect{mx, 6, mw - 72, 42} :
        Rect{mx, portrait ? 52.0f : 58.0f, portrait ? mw : std::min(mw - (narrow ? 0 : 68), 480.0f), portrait ? 38.0f : 32.0f};
    if (c.ui.segmented(labels, &site, platforms,
                       Style().font(mw < 340 ? 10.5f : 11.5f))) {
        c.model.ui.disc_site = site;
        c.model.ui.config_dirty = true;
        disc_refresh(site);
    }
    const DiscSnap& d = c.model.discovery;
    Style refresh = Style().font(11.5f); refresh.disabled = d.loading;
    const Rect refresh_box = landscape ? Rect{mx + mw - 64, 6, 64, 42} : Rect{mx + mw - (narrow && !grid ? 172 : 60), portrait ? 10.0f : narrow ? 16.0f : 58.0f, 60, 34};
    if (c.ui.button(d.loading ? "刷新中…" : "刷新", refresh_box, refresh)) disc_refresh(site);
    if (music::discovery_source(site) == music::Source::Qishui) {
        discover_qishui(c, mx, mw);
        return;
    }
    if (site != d.site) return;

    if (portrait || landscape) {
        const float top = landscape ? 56.f : 96.f;
        discover_grid(c, {mx, top, mw, c.bar_y - top - 4}, d);
        return;
    }
    // ---- 热搜 ----
    c.ui.subheading("热搜", {mx, 100, 120, 22});
    Style daily = Style().font(10.5f); daily.disabled = c.model.ui.recommendation_loading;
    if (c.ui.button(c.model.ui.recommendation_loading ? "读取推荐…" : "每日推荐",
                    {mx + mw - 112, 97, 112, 26}, daily)) daily_recommendations();
    const Rect chip_box{mx, 126, mw, mw < 470 ? 62.0f : 92.0f};
    float used = 0.0f;
    if (d.loading && d.heats.words.empty()) {
        c.ui.spinner({mx + 10, 132, 18, 18});
        used = 34.0f;
    } else {
        discover_chips(c, chip_box, d.heats, &used);
    }

    // ---- 热门歌单 ----
    float y = 126.0f + used + 18.0f;
    c.ui.subheading(site >= 2 ? "歌单与榜单" : "热门歌单", {mx, y, 200, 22});
    y += 28.0f;

    if (!d.err.empty() && d.cards.empty()) {
        error_notice(c, "发现 · 歌单加载失败", d.err, {mx, y, mw, 28});
        return;
    }
    if (d.cards.empty()) {
        if (d.loading) c.ui.spinner({mx + mw * 0.5f - 11, y + 40, 22, 22});
        else c.ui.empty_state("没有拿到歌单", std::string(), {mx, y + 20, mw, 100});
        return;
    }

    if (!d.err.empty()) {
        error_notice(c, "发现 · 歌单刷新失败", "刷新失败，仍显示上次结果：" + d.err, {mx, y, mw, 28});
        y += 30;
    } else if (d.loading) {
        c.ui.muted_text("正在更新，暂时保留上次结果", {mx, y, mw, 22}, Style().font(10.5f));
        y += 24;
    }
    const Rect list{mx, y, mw, c.bar_y - y - 12};
    if (list.h < 60) return;
    const int n = int(d.cards.size());
    static ListGeometry geometry;
    static float saved_offset = 0;
    const bool resized = geometry.changed(list);
    auto scroll = c.ui.scroll(list, float(n + 1) * 60);
    if (c.model.ui.discover_scroll_to_top) { scroll.to(0); c.model.ui.discover_scroll_to_top = false; }
    else if (resized) scroll.to(saved_offset);
    draw_scrolled_rows(scroll, n + 1, 60, [&](int i, const Rect& row) {
        if (i < n) discover_card_row(c, d.cards[size_t(i)], row);
        else {
            auto load = Style().font(11); load.disabled = d.loading || !d.more;
            if (c.ui.button(d.loading ? "加载中…" : d.more ? "加载更多歌单" : "没有更多新歌单", {row.cx() - 80, row.y + 12, 160, 30}, load)) disc_more();
        }
    });
    scroll.close();
    saved_offset = c.ui.scroll_offset(list);
}

static void queue_row(Ctx& c, const music::Track& track, int index, const Rect& box, bool current) {
    const bool hover = c.ui.pointer_available() && box.contains(c.ui.input().mouse.x, c.ui.input().mouse.y);
    // 触摸设备没有常驻 hover：收藏/移除按钮常显，否则点不到
    const bool show_actions = hover && !touch_input;
    const Rect remove{box.right() - 28, box.y + 19, 22, 22};
    const Rect favorite = touch_input ? Rect{box.right() - 44, box.y + 8, 44, 44} : Rect{remove.x - 26, remove.y, 22, 22};
    const bool saved = c.model.favorites.contains(track);
    const bool save_clicked = c.ui.icon_button("", favorite, Style().ghost());
    const bool remove_clicked = show_actions && c.ui.icon_button("", remove, Style().ghost());
    const Rect play_cover{box.x + 8, box.y + 10, 40, 40};
    const bool cover_clicked = c.ui.item("", "", "", play_cover, Style().ghost());
    const bool clicked = c.ui.item("", "", "", box, Style().corner(6));
    if (current) c.ui.fill_rect(box, c.th.tint.scaled_alpha(0.08f), 6);
    draw_row_selection(c, track, box);
    const Rect cover{box.x + 8, box.y + 10, 40, 40};
    cover_art(c, track.cover_url, track.title, cover, 5);
    if (hover) { c.ui.fill_rect(cover, Color(0, 0, 0, 95), 5); c.ui.system_icon(SystemIcon::Play, cover.center(18, 18), Color(255, 255, 255)); }
    const float x = cover.right() + 10, width = std::max(1.0f, favorite.x - x - 6);
    c.ui.draw_text(ellipsize(c.ui, track.title, width, 12, 600), {x, box.y + 10, width, 19}, current ? c.th.tint : c.th.label, Style().font(12).weight(600));
    const auto detail = track.artist + (track.duration_ms > 0 ? " · " + fmt_time(track.duration_ms) : "");
    c.ui.muted_text(ellipsize(c.ui, detail, width, 10.5f), {x, box.y + 33, width, 17}, Style().font(10.5f));
    if (saved || show_actions || touch_input) c.ui.system_icon(SystemIcon::Star, favorite.center(17, 17), saved ? c.th.tint : c.th.label3);
    if (show_actions) c.ui.system_icon(SystemIcon::Close, remove.center(10, 10), c.th.label3);
    if (save_clicked) { c.ui.set_focus(nullptr); favorite_toggle(track); }
    else if (remove_clicked) { c.ui.set_focus(nullptr); queue_remove(index); }
    else if (touch_input && row_selection && row_selection->selecting && (clicked || cover_clicked)) select_song(c, track_uid(track));
    else if (cover_clicked || ((touch_input || mobile) && clicked && (!row_selection || row_selection->ids.empty()))) { c.ui.set_focus(nullptr); start_play(index); }
    else if (clicked) {
        const std::string row_key = "q:" + std::to_string(index) + ":" + track_uid(track);
        if (row_selection) {
            if (row_clicks.consume_double_click(row_key)) { c.ui.set_focus(nullptr); start_play(index); }
            else select_song(c, track_uid(track));
        } else {
            c.ui.set_focus(nullptr);
            start_play(index);
        }
    }
}
struct QueueDrag { std::string uid; int target = -1; float last_scroll = 0; };
static QueueDrag queue_drag;
struct QueueViewport {
    bool visible = false, reveal_current = true;
    std::string uid;
    int revision = -1, playing = -1, current = -1;
    float offset = 0;
    ListGeometry geometry;
};
static QueueViewport queue_viewport;
static void queue_panel(Ctx& c, const Rect& box) {
    const int count = int(c.s.tracks.size());
    auto& viewport = queue_viewport;
    const bool opening = !viewport.visible;
    const bool changed_song = viewport.uid != c.s.now_uid;
    if (opening || changed_song) viewport.reveal_current = true;
    if (opening || changed_song || viewport.revision != c.s.tracks_version || viewport.playing != c.s.playing)
        viewport.current = current_queue_index(c.s);
    viewport.visible = true; viewport.uid = c.s.now_uid;
    viewport.revision = c.s.tracks_version; viewport.playing = c.s.playing;
    if (c.model.ui.radio_active) {
        const auto method = c.model.ui.radio_loading ? "正在补歌…" : c.model.ui.radio_method;
        c.ui.muted_text(ellipsize(c.ui, method, box.w - 215, 11), {box.x + 14, box.y + 7, box.w - 215, 24}, Style().font(11));
        if (c.ui.button("停止电台", {box.right() - 202, box.y + 4, 72, 28}, Style().font(11))) stop_radio();
    } else c.ui.muted_text(std::to_string(count) + " 首 · " + play_mode_name(c.model.ui.play_mode), {box.x + 16, box.y + 8, box.w - 152, 22}, Style().font(10.5f));
    Style locate = Style().ghost().font(10.5f); locate.disabled = viewport.current < 0;
    const Rect locate_button{box.right() - 128, box.y + 5, 52, 26};
    if (c.ui.button("定位", locate_button, locate)) viewport.reveal_current = true;
    c.ui.tooltip(locate_button, "定位正在播放的歌曲");
    Style clear = Style().ghost().font(10.5f); clear.disabled = count == 0;
    if (c.ui.button("清空", {box.right() - 68, box.y + 5, 52, 26}, clear)) queue_clear();
    if (!count) {
        queue_drag = {};
        viewport.offset = 0; viewport.geometry = {}; viewport.reveal_current = true;
        const float empty_y = box.y + (landscape ? std::clamp((box.h - 78.f) / 2, 38.f, 98.f) : 98.f);
        c.ui.draw_text("待播清单为空", {box.x + 24, empty_y, box.w - 48, 24}, c.th.label2, Style().font(13).weight(600).center());
        c.ui.muted_text(touch_input ? "在歌单中打开本地音乐\n或在歌曲菜单中加入队列" : "拖入本地音乐，或按 Ctrl+O 打开\n右键在线歌曲可加入队列", {box.x + 24, empty_y + 28, box.w - 48, 50}, Style().font(11).center().wrap_text());
        return;
    }
    const float batch_h = batch_toolbar(c, "queue", "queue", c.s.tracks_version, c.s.tracks, nullptr, {box.x + 12, box.y + 36, box.w - 24, 32}, true);
    const Rect list{box.x + 8, box.y + 42 + batch_h, box.w - 16, box.h - 50 - batch_h};
    if (list.h < 30) return;
    const bool first_layout = !viewport.geometry.valid;
    const bool resized = viewport.geometry.changed(list);
    const auto& drag_input = c.ui.input();
    const bool drag_available = c.ui.pointer_available();
    if (!queue_drag.uid.empty() && drag_available && drag_input.down[0] && c.ui.time() - queue_drag.last_scroll > 0.09f) {
        const float offset = c.ui.scroll_offset(list);
        const int first = std::max(0, int(offset / 60));
        if (drag_input.mouse.y < list.y + 24) c.ui.scroll_to_index(list, std::max(0, first - 1), 60, count);
        else if (drag_input.mouse.y > list.bottom() - 24) c.ui.scroll_to_index(list, first + 1, 60, count);
        queue_drag.last_scroll = c.ui.time();
    }
    auto scroll = c.ui.scroll(list, float(count) * 60);
    if (first_layout || resized) scroll.to(viewport.offset);
    // 只在打开或换歌时定位，普通重绘不打断手动浏览；拖动期间延后定位。
    if (viewport.reveal_current && viewport.current >= 0 && queue_drag.uid.empty() && !drag_input.down[0] && !song_menu.active) {
        reveal_list_row(scroll, viewport.current, 60, true);
        viewport.reveal_current = false;
    }
    scroll_keyboard_selection(c, scroll, 60);
    draw_scrolled_rows(scroll, count, 60, [&](int index, const Rect& row) {
        const auto& track = c.s.tracks[size_t(index)];
        if (touch_input) {
            const Rect more{row.right() - 44, row.y + 8, 44, 44};
            if (c.ui.icon_button("", more, Style().ghost())) {
                open_touch_menu(c, track);
                song_menu.queue_index = index;
            }
            c.ui.system_icon(SystemIcon::Menu, more.center(18, 18), c.th.label2);
            queue_row(c, track, index, {row.x, row.y, row.w - 44, row.h}, index == viewport.current);
            return;
        }
        const Rect handle{row.x, row.y, 16, row.h};
        c.ui.item("", "", "", handle, Style().corner(4));
        c.ui.system_icon(SystemIcon::Menu, handle.center(10, 12), c.th.label3);
        c.ui.tooltip(handle, "拖动调整队列顺序");
        const auto& input = c.ui.input();
        if (c.ui.pointer_available() && handle.contains(input.mouse.x, input.mouse.y) && input.pressed[0]) queue_drag = {track_uid(track), index};
        if (!queue_drag.uid.empty() && c.ui.pointer_available() && row.contains(input.mouse.x, input.mouse.y)) queue_drag.target = index;
        if (!queue_drag.uid.empty() && queue_drag.target == index) c.ui.fill_rect({row.x, row.y, row.w, 2}, c.th.tint);
        const Rect song{row.x + 16, row.y, row.w - 16, row.h};
        capture_song_menu(c, track, song, list);
        if (touch_input || mobile) {
            const Rect more{song.right() - 40, song.y + 10, 40, 40};
            if (c.ui.icon_button("", more, Style().ghost())) open_touch_menu(c, track);
            c.ui.system_icon(SystemIcon::Menu, more.center(16, 16), c.th.label2);
            queue_row(c, track, index, {song.x, song.y, song.w - 40, song.h}, index == viewport.current);
        } else queue_row(c, track, index, song, index == viewport.current);
    });
    scroll.close();
    viewport.offset = c.ui.scroll_offset(list);
    const auto& input = c.ui.input();
    if (!queue_drag.uid.empty()) {
        if (!c.ui.pointer_available() || (!input.down[0] && !input.released[0])) queue_drag = {};
        else if (input.released[0]) {
            for (int i = 0; i < count; ++i) if (track_uid(c.s.tracks[size_t(i)]) == queue_drag.uid) { queue_move(i, queue_drag.target); break; }
            queue_drag = {};
        }
        else c.ui.request_animation_frame();
    }
}


static void local_playlist_row(Ctx& c, int index, const Rect& box) {
    // 先完成绘制再执行动作；动作可能替换资料库，此后不再访问 playlist。
    const auto& playlist = c.model.library.playlists[size_t(index)];
    const Rect remove = touch_input ? Rect{box.right() - 44, box.y + 10, 44, 44} : Rect{box.right() - 36, box.y + 19, 24, 24};
    const Rect refresh{remove.x - 62, box.y + (touch_input ? 10 : 17), 54, touch_input ? 44.f : 28.f};
    bool remove_clicked = false, refresh_clicked = false;
    if (index > 0) remove_clicked = c.ui.item("", "", "", remove, Style().corner(6));
    Style refresh_style = Style().font(10.5f); refresh_style.disabled = c.model.ui.importing_playlist;
    if (playlist.online() || !playlist.local_folder.empty()) refresh_clicked = c.ui.button("更新", refresh, refresh_style);
    if (index > 0) c.ui.tooltip(remove, "从本机移除歌单");
    const bool open_clicked = c.ui.item("", "", "", box, Style().corner(8));
    const Rect cov{box.x + 10, box.y + 10, 44, 44};
    cover_art(c, playlist.cover, playlist.name, cov, 7);
    const float tx = cov.right() + 12, width = std::max(20.0f, box.right() - tx - 120);
    c.ui.draw_text(ellipsize(c.ui, playlist.name, width, 13.5f, 600), {tx, box.y + 11, width, 18}, c.th.label, Style().font(13.5f).semi_bold());
    const std::string meta = std::to_string(playlist.tracks.size()) + " 首 · " +
        (playlist.online() ? std::string(music::source_name(playlist.source)) + " · 已保存曲目快照" : (!playlist.local_folder.empty() ? "本地文件夹 · 可重新扫描" : "保存在本机"));
    c.ui.draw_text(ellipsize(c.ui, meta, width, 10.5f), {tx, box.y + 34, width, 16}, c.th.label3, Style().font(10.5f));
    if (index > 0) c.ui.system_icon(SystemIcon::Close, remove.center(12, 12), c.th.label3);
    c.ui.fill_rect({box.x + 10, box.bottom() - 1, box.w - 20, 1}, c.th.separator.scaled_alpha(0.6f));
    if (remove_clicked) {
        c.model.ui.remove_playlist_key = playlist.key;
    } else if (refresh_clicked) {
        if (!playlist.local_folder.empty()) library_import_folder(playlist.local_folder, playlist.recursive);
        else library_fetch(playlist);
    }
    else if (open_clicked) library_open(size_t(index));
}

static void catalog_detail(Ctx& c) {
    row_selection = nullptr;
    const float mx = kSidebar + page_margin, mw = c.W - mx - page_margin - right_panel_width(c);
    const auto& view = c.model.playlist;
    const auto& target = view.catalog;
    const bool artist = target.kind == music::CatalogKind::Artist;
    const bool bili = target.source == music::Source::Bilibili;
    if (c.ui.button("返回上一页", {mx, short_screen ? 6.0f : 20.0f, 96, 28}, Style().font(11))) { playlist_close(); return; }
    if (short_screen) {
        const float w = mw - (artist && !bili ? 310 : 112);
        c.ui.draw_text(ellipsize(c.ui, target.name, w, 14, 600), {mx + 108, 6, w, 28}, c.th.label, Style().font(14).weight(600));
    } else {
        const Rect cover{mx, 62, 64, 64};
        cover_art(c, target.cover, target.name, cover, artist ? 32.0f : 8.0f);
        c.ui.heading(ellipsize(c.ui, target.name, mw - 80, 22, 600), {mx + 80, 62, mw - 80, 30});
        const std::string kind = artist ? (bili ? "UP 主" : "歌手") : "专辑";
        c.ui.muted_text(kind + " · " + music::source_name(target.source), {mx + 80, 98, mw - 80, 22}, Style().font(11));
        const auto description = view.description.empty() ? target.subtitle : view.description;
        if (!description.empty()) {
            c.ui.muted_text(ellipsize(c.ui, description, mw, 11), {mx, 138, mw, 20}, Style().font(11));
            c.ui.tooltip({mx, 138, mw, 20}, description.substr(0, 1200));
        }
    }
    if (view.loading) { c.ui.spinner({mx + mw / 2 - 11, c.bar_y / 2, 22, 22}); return; }
    int section = c.model.ui.catalog_section;
    if (artist && !bili) {
        if (c.ui.segmented({target.source == music::Source::Netease ? "热门歌曲" : "歌曲", "专辑"}, &section, {short_screen ? mx + mw - 180 : mx, short_screen ? 6.0f : 170.0f, 180, 28}, Style().font(11.5f))) catalog_switch_section(section);
    } else section = 0;
    const bool albums = section == 1;
    const float action_y = short_screen ? 42.0f : artist && !bili ? 210.0f : 170.0f;
    const auto& error = albums ? view.albums_error : view.error;
    if (!albums) {
        Style play = Style().primary().font(11); play.disabled = view.rows.empty();
        if (c.ui.button(c.model.ui.playlist_filter.empty() ? "播放全部" : "播放筛选结果", {mx, action_y, 112, 30}, play)) playlist_play(-1);
        Style save = Style().font(11); save.disabled = view.playlist.tracks.empty() || !view.error.empty();
        if (c.ui.button("保存歌曲", {mx + 124, action_y, 92, 30}, save)) playlist_save_view();
        c.ui.tooltip({mx + 124, action_y, 92, 30}, "将当前已加载的歌曲保存为本地歌单快照");
    } else {
        c.ui.muted_text(std::to_string(view.albums.size()) + " 张已加载专辑", {mx, action_y, mw - 108, 30}, Style().font(11));
    }
    Style retry = Style().font(11); retry.disabled = view.loading_more;
    if (c.ui.button(view.loading_more ? "加载中…" : error.empty() ? "刷新" : "重试", {mx + mw - 84, action_y, 84, 30}, retry)) catalog_retry();
    const float filter_y = action_y + (short_screen ? 36 : 42);
    bool changed = c.ui.search_field(&c.model.ui.playlist_filter, {mx, filter_y, mw - 126, 28}, Style().font(11).hint(albums ? "筛选已加载的专辑" : "筛选已加载的歌曲"));
    const std::vector<std::string> sorts = albums ? std::vector<std::string>{"原始顺序", "按专辑名"} : std::vector<std::string>{"原始顺序", "按歌名", "按歌手", "按专辑", "按时长"};
    changed |= c.ui.select(sorts, &c.model.ui.playlist_sort, {mx + mw - 118, filter_y, 118, 28}, Style().font(11));
    if (changed) { playlist_filter_rows(); c.model.ui.playlist_scroll_to_top = true; }
    float list_y = filter_y + 40;
    if (!error.empty()) {
        c.ui.draw_text(ellipsize(c.ui, error, mw, 10.5f), {mx, list_y, mw, 22}, c.th.red, Style().font(10.5f));
        c.ui.tooltip({mx, list_y, mw, 22}, error); list_y += 28;
    }
    const auto count = int(albums ? view.album_rows.size() : view.rows.size());
    const bool more = albums ? view.albums_more : view.tracks_more;
    const bool initial_albums = albums && !view.albums_loaded;
    if (!albums) list_y += batch_toolbar(c, "catalog", std::string(music::source_key(target.source)) + "/" + std::to_string(int(target.kind)) + "/" + target.id + "\x01" + c.model.ui.playlist_filter + std::to_string(c.model.ui.playlist_sort), int(view.playlist.tracks.size()), view.playlist.tracks, &view.rows, {mx, list_y, mw, 32});
    const Rect list{mx, list_y, mw, c.bar_y - list_y - 12};
    if (list.h < kRowHeight) return;
    if (count == 0) {
        if (more && !view.loading_more) {
            c.ui.muted_text("当前筛选没有匹配项，仍有更多内容可加载", {mx, list_y + 8, mw, 24}, Style().font(11));
            if (c.ui.button("加载更多", {mx, list_y + 42, 112, 30}, Style().font(11))) catalog_load_more();
        } else if (view.loading_more) c.ui.spinner({list.cx() - 11, list.y + 22, 22, 22});
        else if (initial_albums && error.empty()) {
            if (c.ui.button("加载专辑", {mx, list_y + 16, 112, 30}, Style().font(11))) catalog_retry();
        } else c.ui.empty_state(error.empty() ? (c.model.ui.playlist_filter.empty() ? "暂无内容" : "没有匹配结果") : "暂时无法加载", error.empty() ? "仅筛选当前已加载的内容" : "可点击上方重试", {mx, list_y + 4, mw, 100});
        return;
    }
    const int total = count + (more ? 1 : 0);
    const float row_h = albums ? 72.0f : kRowHeight;
    static ListGeometry geometry;
    const bool resized = geometry.changed(list);
    auto scroll = c.ui.scroll(list, float(total) * row_h);
    if (c.model.ui.playlist_scroll_to_top) scroll.to(0);
    else if (c.model.ui.playlist_restore_scroll || resized) scroll.to(c.model.ui.playlist_scroll_offset);
    c.model.ui.playlist_scroll_to_top = false; c.model.ui.playlist_restore_scroll = false;
    if (!albums) scroll_keyboard_selection(c, scroll, row_h);
    c.model.ui.playlist_scroll_offset = scroll.offset;
    int open_album = -1;
    draw_scrolled_rows(scroll, total, row_h, [&](int visible, const Rect& row) {
        if (view.loading || c.model.ui.playlist_scroll_to_top) return;
        if (visible == count) {
            Style load = Style().font(11); load.disabled = view.loading_more;
            if (c.ui.button(view.loading_more ? "加载中…" : "加载更多", {row.cx() - 70, row.y + 12, 140, 30}, load)) catalog_load_more();
            return;
        }
        if (albums) {
            const int index = view.album_rows[size_t(visible)];
            const auto& album = view.albums[size_t(index)];
            if (c.ui.item("", "", "", row, Style().corner(8))) open_album = index;
            const Rect art{row.x + 8, row.y + 8, 54, 54}; cover_art(c, album.cover, album.name, art, 6);
            c.ui.draw_text(ellipsize(c.ui, album.name, row.w - 88, 13, 600), {art.right() + 12, row.y + 12, row.w - 88, 22}, c.th.label, Style().font(13).semi_bold());
            c.ui.muted_text(ellipsize(c.ui, album.subtitle.empty() ? target.name : album.subtitle, row.w - 88, 10.5f), {art.right() + 12, row.y + 38, row.w - 88, 18}, Style().font(10.5f));
        } else {
            const int index = view.rows[size_t(visible)];
            const auto& track = view.playlist.tracks[size_t(index)];
            capture_song_menu(c, track, row, list);
            result_row(c, track, index, row, track_uid(track) == c.s.now_uid, true);
        }
    });
    scroll.close();
    if (!c.model.ui.playlist_scroll_to_top) c.model.ui.playlist_scroll_offset = c.ui.scroll_offset(list);
    if (open_album >= 0) catalog_open_album(open_album);
}

static void playlist_detail(Ctx& c) {
    if (c.model.playlist.catalog_open) { catalog_detail(c); return; }
    const float mx = kSidebar + page_margin;
    const float mw = c.W - mx - page_margin - right_panel_width(c);
    const auto& view = c.model.playlist;
    const auto& playlist = view.playlist;
    const char* back = touch_input ? "返回" : "返回上一页";
    if (c.ui.button(back, {mx, touch_input ? 2.f : 20.0f, 88, touch_input ? 42.f : 28.f}, Style().font(12))) {
        playlist_close(); return;
    }
    if (touch_input) {
        const float title_w = mw - (short_screen ? 332.f : 100.f);
        c.ui.draw_text(ellipsize(c.ui, playlist.name, title_w, 14, 600), {mx + 100, 6, title_w, 28},
                       c.th.label, Style().font(14).weight(600));
    } else {
        c.ui.heading(ellipsize(c.ui, playlist.name, mw, 22, 600), {mx, 60, mw, 32});
        const auto origin = !playlist.local_folder.empty() ? "本地文件夹" : playlist.online() ?
            std::string(music::source_name(playlist.source)) + (view.saved ? " · 已保存快照" : playlist.source == music::Source::Bilibili ? " · 视频分 P" : " · 在线歌单") : "本地歌单";
        c.ui.muted_text(origin + " · " + (view.tracks_more ? "已加载 " : "") + std::to_string(playlist.tracks.size()) +
            (view.remote_total >= 0 ? " / " + std::to_string(view.remote_total) : "") + " 首", {mx, 98, mw, 18}, Style().font(11));
    }
    if (view.loading) { c.ui.spinner({mx + mw / 2 - 11, c.bar_y / 2, 22, 22}); return; }
    if (!view.error.empty()) {
        c.ui.empty_state("歌单加载失败", view.error, {mx, short_screen ? 40.0f : 158.0f, mw, 110});
        if (!view.saved && c.ui.button("重新加载", {mx + mw / 2 - 48, short_screen ? 156.0f : 306.0f, 96, 30}, Style().font(11))) playlist_open_remote(playlist);
        return;
    }
    const float action_y = short_screen ? 2.f : touch_input ? 54.f : 130.f;
    const float action_x = short_screen ? mx + mw - 224 : mx;
    const float action_h = touch_input ? 40.f : 30.f;
    const float filter_y = action_y + (touch_input ? 44 : 42);
    auto& state = c.model.ui;
    Style play = Style().primary().font(11.5f); play.disabled = view.rows.empty();
    if (c.ui.button(state.playlist_filter.empty() ? (view.tracks_more ? "播放已加载" : "播放全部") : "播放筛选结果", {action_x, action_y, 112, action_h}, play)) playlist_play(-1);
    auto save = Style().font(11.5f); save.disabled = state.importing_playlist || view.loading_more;
    if (!view.saved && c.ui.button(state.importing_playlist ? "完整读取中…" : "保存到本地", {action_x + 124, action_y, 100, action_h}, save)) playlist_save_view();
    if (view.saved && c.ui.button(state.playlist_manage ? "完成管理" : "管理歌单", {mx + mw - 88, action_y, 88, action_h}, Style().font(11)))
        state.playlist_manage = !state.playlist_manage;
    const bool managing = touch_input && view.saved && state.playlist_manage;
    const bool paging = view.tracks_more && !view.saved;
    const float filter_w = mw - (short_screen ? 78.f + (paging ? 110.f : 0.f) : 0.f);
    const float filter_h = touch_input ? 40.f : 28.f;
    bool changed = !managing && c.ui.search_field(&state.playlist_filter, {mx, filter_y, filter_w - 126, filter_h}, Style().font(11).hint("歌单内搜索"));
    changed |= !managing && c.ui.select({"原始顺序", "按歌名", "按歌手", "按专辑", "按时长"}, &state.playlist_sort, {mx + filter_w - 118, filter_y, 118, filter_h}, Style().font(11));
    if (changed) { playlist_filter_rows(); state.playlist_scroll_to_top = true; }
    float list_top = filter_y + (touch_input ? 44 : 40);
    if (managing) {
        const float y = filter_y;
        c.ui.input(&state.playlist_rename, {mx, y, mw - 84, 40}, Style().font(12).hint("歌单名称"));
        if (c.ui.button("重命名", {mx + mw - 76, y, 76, 40}, Style().font(12))) playlist_rename_local();
        const bool local = playlist.source == music::Source::Local || !playlist.local_folder.empty() || playlist.key == "favorites";
        const float button = local ? (mw - 8) / 2 : mw;
        if (c.ui.button("导出歌单", {mx, y + 46, button, 40}, Style().font(12))) library_export(true);
        if (local && c.ui.button("选择新目录并关联", {mx + button + 8, y + 46, button, 40}, save)) library_choose_folder();
        list_top = y + 94;
        if (short_screen) return;
    } else if (view.saved && state.playlist_manage) {
        c.ui.input(&state.playlist_rename, {mx, filter_y + 38, mw - 84, 28}, Style().font(11).hint("歌单名称"));
        if (c.ui.button("重命名", {mx + mw - 76, filter_y + 38, 76, 28}, Style().font(11))) playlist_rename_local();
        if (!touch_input) c.ui.input(&state.library_transfer_path, {mx, filter_y + 74, mw - 94, 28}, Style().font(11).hint("导出 JSON 或 M3U8 文件的完整路径"));
        if (c.ui.button("导出歌单", {mx + mw - 86, filter_y + 74, 86, 28}, Style().font(10.5f))) library_export(true);
        if (playlist.source == music::Source::Local || !playlist.local_folder.empty() || playlist.key == "favorites") {
            if (!touch_input) c.ui.input(&state.local_folder, {mx, filter_y + 110, mw - 204, 28}, Style().font(11).hint("音乐移动后的新文件夹"));
            if (c.ui.button("选择目录", {mx + mw - 196, filter_y + 110, 88, 28}, Style().font(11))) library_choose_folder();
            if (c.ui.button("重新关联", {mx + mw - 100, filter_y + 110, 100, 28}, save)) library_relocate();
            list_top = filter_y + 174;
        } else list_top = filter_y + 138;
    }
    const bool batch_active = short_screen && batch_selections["playlist"].selecting;
    const float toolbar = batch_toolbar(c, "playlist", std::string(music::source_key(playlist.source)) + "/" + playlist.key + "#" + playlist.remote_id + "\x01" + state.playlist_filter + std::to_string(state.playlist_sort), int(view.library_revision) + int(playlist.tracks.size()), playlist.tracks, &view.rows, short_screen && !batch_active ? Rect{mx + mw - 72, filter_y, 72, 40} : Rect{mx, list_top, mw, 32}, view.saved, playlist.key);
    if (!short_screen || batch_active) list_top += toolbar;
    if (paging && short_screen) {
        auto more = Style().font(11);
        more.disabled = view.loading_more;
        if (c.ui.button(view.loading_more ? "加载中…" : view.more_error.empty() ? "加载更多" : "重试下一页",
                        {mx + filter_w + 8, filter_y, 102, 40}, more)) playlist_load_more();
    } else if (paging) {
        auto more = Style().font(11); more.disabled = view.loading_more;
        if (c.ui.button(view.loading_more ? "加载中…" : view.more_error.empty() ? "加载更多" : "重试下一页",
            {mx + mw - 120, c.bar_y - 46, 120, 30}, more)) playlist_load_more();
        const std::string message = view.more_error.empty() ? "保存到本地会读取完整歌单" : view.more_error;
        c.ui.muted_text(ellipsize(c.ui, message, mw - 132, 10.5f), {mx, c.bar_y - 42, mw - 132, 22}, Style().font(10.5f));
        c.ui.tooltip({mx, c.bar_y - 42, mw - 132, 22}, message);
    }
    if (playlist.tracks.empty()) { c.ui.empty_state("歌单是空的", "收藏歌曲或导入音乐文件夹后会显示在这里", {mx, list_top + 12, mw, 120}); return; }
    if (view.rows.empty()) { c.ui.empty_state("没有匹配的歌曲", "试试其他关键词，或清空歌单内搜索", {mx, list_top + 12, mw, 120}); return; }
    const Rect list{mx, list_top, mw, c.bar_y - list_top - 12 - (paging && !short_screen ? 44.0f : 0.0f)};
    if (list.h < (short_screen ? 32.f : kRowHeight)) return;
    static ListGeometry geometry;
    const bool resized = geometry.changed(list);
    auto scroll = c.ui.scroll(list, float(view.rows.size()) * kRowHeight);
    if (state.playlist_scroll_to_top) scroll.to(0);
    else if (state.playlist_restore_scroll || resized) scroll.to(state.playlist_scroll_offset);
    state.playlist_scroll_to_top = false; state.playlist_restore_scroll = false;
    scroll_keyboard_selection(c, scroll, kRowHeight);
    state.playlist_scroll_offset = scroll.offset;
    draw_scrolled_rows(scroll, int(view.rows.size()), kRowHeight, [&](int visible, const Rect& row) {
        if (view.loading || state.playlist_scroll_to_top) return;
        const int i = view.rows[size_t(visible)];
        const auto& track = playlist.tracks[size_t(i)];
        auto song = row;
        capture_song_menu(c, track, song, list);
        result_row(c, track, i, song, track_uid(track) == c.s.now_uid, true);
    });
    scroll.close();
    if (!state.playlist_scroll_to_top) state.playlist_scroll_offset = c.ui.scroll_offset(list);
}

static void tab_playlists(Ctx& c) {
    if (c.model.playlist.open) { playlist_detail(c); return; }
    const float mx = kSidebar + page_margin;
    const float mw = c.W - mx - page_margin - right_panel_width(c);

    if (!short_screen) c.ui.heading("歌单", {mx, 20, mw, 30});
    int site = c.model.ui.pl_site;
    if (c.ui.segmented({"网易云", "QQ", "本地"}, &site, {mx, short_screen ? 6.f : touch_input ? 54.f : 58.f, short_screen ? std::min(mw - 114, 280.f) : touch_input ? mw : std::min(mw, 260.f), touch_input ? 40.f : 28.f}, Style().font(11.5f))) c.model.ui.pl_site = site;

    if (c.model.ui.pl_site == 2) {
        auto& state = c.model.ui;
        Style open_style = Style().font(11); open_style.disabled = state.choosing_local;
        const Rect open_button{mx + mw - 104, short_screen ? 6.f : touch_input ? 10.f : 20.f, 104, touch_input ? 40.f : 30.f};
        if (c.ui.button(state.choosing_local ? "选择中…" : "打开音乐", open_button, open_style)) choose_local_audio();
        c.ui.tooltip(open_button, "Ctrl+O 打开多首音频；也可将文件或文件夹拖入窗口播放");
        const float controls = short_screen ? 52.f : 102.f;
        if (!short_screen || state.library_add_mode < 0)
            c.ui.muted_text(std::to_string(c.model.library.playlists.size()) + " 个本地歌单", {mx, controls, mw - 112, 36}, Style().font(11));
        if (c.ui.button(state.library_add_mode < 0 ? "添加歌单" : "收起", {mx + mw - 104, controls, 104, touch_input ? 40.f : 30.f}, Style().font(11)))
            state.library_add_mode = state.library_add_mode < 0 ? 0 : -1;
        float list_y = short_screen ? 100.f : 170.f;
        if (!short_screen && state.library_add_mode < 0) c.ui.muted_text(state.opening_local ? "正在后台读取本地音乐…" : touch_input ? "所选音乐将复制到应用内，可另存为歌单" : "拖入文件或文件夹即可播放，队列可另存为歌单", {mx, 140, mw, 22}, Style().font(10.5f));
        if (state.library_add_mode >= 0) {
            const float add_y = short_screen ? 52.f : touch_input ? 148.f : 142.f;
            const float input_y = add_y + (touch_input ? 46.f : 38.f);
            c.ui.segmented({"本地文件夹", "在线歌单", "当前队列"}, &state.library_add_mode,
                           {mx, add_y, short_screen ? mw - 112 : std::min(mw, 340.f), touch_input ? 40.f : 28.f}, Style().font(11));
            Style action = Style().primary().font(11); action.disabled = state.importing_playlist;
            if (touch_input && state.library_add_mode == 0) {
                c.ui.checkbox(&state.scan_recursive, "包含子文件夹", {mx, input_y, mw * .48f, 42}, Style().font(11));
                if (c.ui.button(state.importing_playlist ? "导入中…" : "选择并导入文件夹",
                                {mx + mw * .49f, input_y, mw * .51f, 42}, action)) library_choose_folder(true);
                c.ui.muted_text("所选音乐将复制到应用内。", {mx, input_y + 46, mw, 22}, Style().font(11));
                list_y = input_y + 78;
            } else if (state.library_add_mode == 0) {
                c.ui.input(&state.local_folder, {mx, 180, mw - 184, 30}, Style().font(11).hint("本地音乐文件夹路径"));
                if (c.ui.button("选择文件夹", {mx + mw - 176, 180, 92, 30}, Style().font(11))) library_choose_folder();
                if (c.ui.button(state.importing_playlist ? "导入中…" : "导入", {mx + mw - 76, 180, 76, 30}, action)) library_import_folder(state.local_folder, state.scan_recursive);
                c.ui.checkbox(&state.scan_recursive, "包含子文件夹", {mx, 218, 140, 22}, Style().font(11));
                c.ui.muted_text(touch_input ? "将复制到应用内" : "只保存路径，不复制音乐", {mx + 148, 218, mw - 148, 22}, Style().font(10.5f));
                list_y = 254;
            } else {
                const bool online = state.library_add_mode == 1;
                c.ui.input(online ? &state.playlist_link : &state.local_name, {mx, input_y, mw - 100, touch_input ? 42.f : 30.f}, Style().font(11).hint(online ? "粘贴网易云 / QQ 歌单链接" : "输入歌单名称，保存当前队列"));
                if (c.ui.button(state.importing_playlist ? "处理中…" : "保存歌单", {mx + mw - 92, input_y, 92, touch_input ? 42.f : 30.f}, action)) {
                    if (online) library_import_link(); else library_save_current();
                }
                list_y = input_y + (touch_input ? 54.f : 44.f);
            }
        }
        if (short_screen && state.library_add_mode >= 0) return;
        c.ui.fill_rect({mx, list_y - 6, mw, 1}, c.th.separator.scaled_alpha(0.7f));
        const Rect list{mx, list_y, mw, c.bar_y - list_y - 12};
        if (list.h >= 64) {
            const int count = int(c.model.library.playlists.size());
            c.ui.scroll(list, count, 64, [&](int i, const Rect& row) {
                if (i < int(c.model.library.playlists.size())) local_playlist_row(c, i, row);
            });
        }
        return;
    }

    const bool qq_side = (c.model.ui.pl_site == 1);
    const bool logged = qq_side ? c.model.qq.logged : c.model.netease.logged;
    const bool loading = qq_side ? c.model.qq.loading : c.model.netease.loading;
    const std::string err = qq_side ? c.model.qq.err : c.model.netease.err;
    const std::string nickname = qq_side ? c.model.qq.nickname : c.model.netease.nickname;
    const std::string uid = qq_side ? c.model.ui.qq_uin : c.model.ui.ne_uid;
    const int pl_count = int(qq_side ? c.model.qq.playlists.size() : c.model.netease.playlists.size());
    const char* site_name = qq_side ? "QQ 音乐" : "网易云音乐";

    const float profile_y = short_screen ? 54.f : 102.f;
    if (!logged) {
        const Rect card{mx, profile_y, mw, 112};
        const bool retry = touch_input && !loading && !err.empty() &&
            !(qq_side ? c.model.ui.settings.qq_cookie : c.model.ui.settings.netease_cookie).empty();
        c.ui.panel(card, Style().corner(12));
        c.ui.subheading(std::string(loading ? "正在连接 " : retry ? "连接失败 · " : "没有连接 ") + site_name,
                        {card.x + 20, card.y + 12, card.w - 40, 24});
        auto login_style = Style().primary().font(12);
        login_style.disabled = loading;
        if (c.ui.button(loading ? "验证中…" : "登录", {card.x + 20, card.y + 56, 100, 42}, login_style)) {
            if (touch_input) begin_login(qq_side ? 1 : 0);
            else { c.model.ui.tab = 5; c.model.ui.settings_tab = 1; }
        }
        if (retry && c.ui.button("重试", {card.x + 132, card.y + 56, 98, 42}, Style().font(12))) {
            if (qq_side) qq_refresh(); else ne_refresh();
        }
        if (!err.empty()) c.ui.muted_text(ellipsize(c.ui, err, card.w - 40, 10.5f),
            {card.x + 20, card.y + 35, card.w - 40, 20}, Style().font(10.5f));
        return;
    }

    Style nm;
    nm.font_size = 15.0f;
    nm.font_weight = 600;
    c.ui.draw_text(nickname.empty() ? "已登录" : nickname, {mx, profile_y - 2, mw - (touch_input ? 100 : 220), 22}, c.th.label, nm);
    Style meta;
    meta.font_size = 10.5f;
    c.ui.draw_text(((qq_side ? std::string("QQ ") : std::string("uid ")) + uid) + " · " + std::to_string(pl_count) + " 个歌单",
                   {mx, profile_y + 20, mw - (touch_input ? 100 : 220), 16}, c.th.label3, meta);
    Style refresh = Style().font(11.5f); refresh.disabled = loading;
    if (c.ui.button(loading ? "刷新中…" : "刷新", {mx + mw - 92, profile_y, 92, touch_input ? 40.f : 28.f}, refresh)) {
        if (qq_side) qq_refresh();
        else ne_refresh();
    }
    if (!err.empty() && pl_count == 0) {
        Style es;
        es.font_size = 11.0f;
        es.wrap_text();
        c.ui.draw_text(err, {mx, profile_y + 46, mw, 48}, c.th.red, es);
        return;
    }
    if (loading && pl_count == 0) {
        c.ui.spinner({mx + mw * 0.5f - 11, profile_y + 64, 22, 22});
        return;
    }
    if (pl_count == 0) {
        c.ui.empty_state("这个账号下没有歌单", std::string(), {mx, profile_y + 48, mw, 80});
        return;
    }

    float list_y = profile_y + 50;
    if (!err.empty()) {
        c.ui.muted_text("刷新失败，仍显示上次歌单：" + err, {mx, list_y, mw, 28}, Style().font(10.5f).wrap_text().top());
        list_y += 32;
    } else if (loading) {
        c.ui.muted_text("正在更新，暂时保留上次歌单", {mx, list_y, mw, 22}, Style().font(10.5f));
        list_y += 26;
    }
    const Rect list{mx, list_y, mw, c.bar_y - list_y - 12};
    if (list.h < (short_screen ? 32 : 64)) return;
    const int pl_site = c.model.ui.pl_site;
    c.ui.scroll(list, pl_count, 64, [&](int i, const Rect& row) { playlist_row(c, pl_site, i, row); });
}

// ---------- 搜索页 ----------
static void tab_search(Ctx& c) {
    const float mx = kSidebar + page_margin;
    // 歌词面板是从右边盖过来的，列表得让出位置，否则标题会被压在面板底下
    const float right_pad = page_margin + right_panel_width(c);
    const float mw = c.W - mx - right_pad;

    const bool compact = mw < 470.0f;
    if (!short_screen) c.ui.heading(touch_input ? "搜索" : "在线搜索", {mx, 20, compact ? mw - 130 : 108.0f, 30});
    // 类型切换不改动输入框实现，保留已确认正常的 IME 路径。
    if (c.ui.segmented({"歌曲", "歌单"}, &c.model.ui.search_kind, {mx + mw - 126, touch_input ? 8.f : 20.f, 126, touch_input ? 40.f : 28.f}, Style().font(11))) {
        c.ui.set_focus(nullptr);
        song_menu = {};
    }
    const float field_y = short_screen ? 8.f : 58.0f;
    const float field_x = mx;
    const float search_btn = compact ? 76.0f : 84.0f;
    const Rect field{field_x, field_y, std::max(60.0f, mw - (field_x - mx) - search_btn - 8.0f - (short_screen ? 136 : 0)), touch_input ? 42.f : 32.f};
    c.ui.search_field(&c.model.ui.query, field, Style().font(12).hint(c.model.ui.search_kind ? "输入在线歌单名称" : "歌曲 / 歌手 / 专辑"));
    if (c.ui.button((c.model.ui.search_kind ? c.model.playlist_search.loading : c.s.searching) ? "搜索中…" : "搜索", {field.right() + 8.0f, field_y, search_btn, field.h},
                    Style().primary().font(12.5f))) {
        c.ui.set_focus(nullptr);
        if (c.model.ui.search_kind) search_playlists(); else start_search();
    }
    if (input_enter_pressed(c.ui, &c.model.ui.query)) {
        if (touch_input) c.ui.set_focus(nullptr);
        if (c.model.ui.search_kind) search_playlists(); else start_search();
    }
    if (c.model.ui.search_kind) {
        const auto& result = c.model.playlist_search;
        static const auto catalogs = [] {
            std::vector<std::string> names;
            for (auto source : music::kPlaylistPlatforms) names.emplace_back(music::source_name(source));
            return names;
        }();
        if (c.ui.segmented(catalogs, &c.model.ui.playlist_search_site, {mx, field_y + (touch_input ? 50 : 42), std::min(mw, 400.0f), touch_input ? 40.f : 26.f}, Style().font(11)) && !music::text::trim(c.model.ui.query).empty()) search_playlists();
        float y = field_y + (touch_input ? 96 : 82);
        if (!result.err.empty()) { error_notice(c, "歌单搜索失败", result.err, {mx, y, mw, 28}); y += 32; }
        const Rect list{mx, y, mw, c.bar_y - y - 14};
        const int count = int(result.cards.size());
        if (count == 0) {
            if (result.loading) c.ui.spinner({list.cx() - 11, list.y + 40, 22, 22});
            else c.ui.empty_state(result.query.empty() ? "搜索在线歌单" : "没有找到歌单", "支持网易云、QQ、酷我、酷狗和咪咕歌单，可打开、收藏快照和继续加载", {mx, y + 24, mw, 110});
        } else if (list.h >= 60) {
            static ListGeometry geometry;
            static float saved_offset = 0;
            const bool resized = geometry.changed(list);
            auto scroll = c.ui.scroll(list, float(count + 1) * 60);
            if (c.model.ui.playlist_search_scroll_to_top) { scroll.to(0); c.model.ui.playlist_search_scroll_to_top = false; }
            else if (resized) scroll.to(saved_offset);
            draw_scrolled_rows(scroll, count + 1, 60, [&](int i, const Rect& row) {
                if (i < count) discover_card_row(c, result.cards[size_t(i)], row);
                else {
                    auto style = Style().font(11); style.disabled = result.loading || !result.more;
                    if (c.ui.button(result.loading ? "搜索中…" : result.more ? "加载更多歌单" : "已显示全部结果", {row.cx() - 80, row.y + 12, 160, 30}, style)) search_playlists(true);
                }
            });
            scroll.close();
            saved_offset = c.ui.scroll_offset(list);
        }
        return;
    }

    // 平台筛选。
    // 平台编号有历史空位，筛选按钮按显示顺序使用连续的局部位掩码。
    std::uint32_t mask = 0;
    for (int k = 0; k < music::kPlatformCount; ++k)
        if ((c.model.ui.src_mask >> int(music::kPlatforms[k])) & 1u) mask |= 1u << k;
    const float filter_y = field_y + (touch_input ? 50.f : 42.0f);
    const bool inline_select = short_screen && !c.s.results.empty() && !batch_selections["search"].selecting;
    const Rect chips{mx, filter_y, inline_select ? mw - 74 : touch_input ? mw : std::min(mw, 480.0f), touch_input ? 38.f : mobile ? 32.0f : 24.0f};
    static const auto labels = [] {
        std::vector<std::string> names;
        for (auto source : music::kPlatforms) names.emplace_back(music::source_name(source));
        return names;
    }();
    if (c.ui.toggle_group_multi(labels, &mask, chips, Style().font(11.0f))) {
        c.ui.set_focus(nullptr);
        std::uint32_t next = 0;
        for (int k = 0; k < music::kPlatformCount; ++k)
            if ((mask >> k) & 1u) next |= 1u << int(music::kPlatforms[k]);
        c.model.ui.src_mask = next;
        c.model.ui.config_dirty = true;
        if (next != 0 && !music::text::trim(c.model.ui.query).empty()) start_search();
    }

    // 状态行
    Style st;
    st.font_size = 11.0f;
    st.align = Align::Right;
    std::string status;
    if (c.s.searching) status = "并发检索中…";
    else if (!c.s.results.empty()) {
        if (c.s.reports.empty()) {
            // 搜索状态不借用歌单名称或播放队列。
            status = std::to_string(c.s.results.size()) + " 首 · 在线搜索";
        } else {
            int live = 0;
            for (const auto& r : c.s.reports)
                if (r.count > 0) ++live;
            status = std::to_string(c.s.results.size()) + " 首 · " +
                     std::to_string(live) + "/" + std::to_string(c.s.reports.size()) + " 个音源有结果";
        }
    }
    const float toolbar_y = filter_y + (touch_input ? 42.f : 54.f);
    const float toolbar_h = batch_toolbar(c, "search", "search", c.s.results_version, c.s.results, nullptr, inline_select ? Rect{mx + mw - 68, filter_y, 68, 38} : Rect{mx, toolbar_y, mw, 32});
    if (touch_input && !inline_select) {
        if (!row_selection->selecting) c.ui.muted_text(ellipsize(c.ui, status, mw - 72, 11),
            {mx, toolbar_y, mw - 72, 36}, Style().font(11));
    } else if (!touch_input) c.ui.draw_text(status, {mx, filter_y + (mobile ? 34 : 28), mw, 18}, c.th.label3, st);
    const float list_y = inline_select ? toolbar_y : toolbar_y + (touch_input && !status.empty() ? std::max(toolbar_h, 36.f) : toolbar_h);
    const Rect list{mx, list_y, mw, c.bar_y - list_y - 14};
    if (list.h < (short_screen ? 28.f : kRowHeight)) return;

    if (c.s.results.empty()) {
        if (c.s.searching) {
            c.ui.spinner({list.cx() - 11, list.y + list.h * 0.34f, 22, 22});
            Style es;
            es.font_size = 11.5f;
            es.align = Align::Center;
            c.ui.draw_text("正在检索已开启的音源…", {list.x, list.y + list.h * 0.34f + 34, list.w, 18},
                           c.th.label2, es);
        } else {
            const bool searched = !c.s.reports.empty();
            std::vector<const music::SourceReport*> failed;
            for (const auto& report : c.s.reports) {
                if (report.pending || report.ok || report.err.empty() || report.err == "已关闭") continue;
                if ((c.model.ui.src_mask >> int(report.source)) & 1u) failed.push_back(&report);
            }
            if (touch_input && !failed.empty()) {
                c.ui.scroll(list, int(failed.size()), 50, [&](int i, const Rect& row) {
                    const auto* report = failed[size_t(i)];
                    error_notice(c, music::source_name(report->source), report->err, {row.x, row.y, row.w - 72, 44});
                    if (c.ui.button("重试", {row.right() - 66, row.y, 66, 44}, Style().font(12)))
                        retry_search_source(int(report->source));
                });
                return;
            }
            float empty_y = list.y + list.h * 0.26f;
            if (!failed.empty()) {
                float error_y = list.y + 6;
                for (const auto* report : failed) {
                    error_notice(c, std::string(music::source_name(report->source)) + "搜索失败", report->err,
                        {list.x, error_y, std::max(1.0f, list.w - 98), 28});
                    auto retry = Style().font(10.5f); retry.disabled = c.s.searching;
                    if (c.ui.button("重试", {list.right() - 88, error_y, 82, 28}, retry))
                        retry_search_source(int(report->source));
                    error_y += 34;
                }
                empty_y = error_y + 8;
            }
            c.ui.empty_state(mask == 0 ? "请选择音源" : searched ? "没有找到歌曲" : "搜索你想听的音乐",
                mask == 0 ? "开启上方音源后再搜索" : !failed.empty() ? "接口暂时没有返回结果；可查看详情或重试" :
                    searched ? "换个关键词，或在音源页面查看失败原因" : "输入歌曲、歌手或专辑名称",
                {list.x, empty_y, list.w, 120});
        }
        return;
    }

    const int count = int(c.s.results.size());
    auto scroll = c.ui.scroll(list, float(count + 1) * kRowHeight);
    if (c.model.ui.search_scroll_to_top) { scroll.to(0); c.model.ui.search_scroll_to_top = false; }
    scroll_keyboard_selection(c, scroll, kRowHeight);
    draw_scrolled_rows(scroll, count + 1, kRowHeight, [&](int i, const Rect& row) {
        if (i == count) {
            bool more = false;
            for (const auto& report : c.s.reports) more |= report.has_more;
            Style button = Style().font(11); button.disabled = c.s.searching || !more;
            if (c.ui.button(c.s.searching ? "正在检索…" : more ? "加载更多" : "已显示全部结果", {row.x + (row.w - 160) / 2, row.y + 12, 160, 30}, button)) search_more();
            return;
        }
        capture_song_menu(c, c.s.results[size_t(i)], row, list);
        result_row(c, c.s.results[size_t(i)], i, row, track_uid(c.s.results[size_t(i)]) == c.s.now_uid);
    });
}

// ---------- 音源页 ----------
// 落雪音源卡片：已加载哪些、哪几个挂了、导入 / 重新加载
// ============================================================================
//  音源页
//
//  「第三方音源」和「自带接口」在语义上完全是两件事，以前挤在同一个列表里，
//  看起来都是"音源"，但：
//    · 第三方音源（sources/*.js）：免登录，只负责把 (平台, 歌曲 ID) 换成直链。
//      不参与搜索、不参与榜单。能到 320k / 无损，但随时可能失效。
//    · 自带接口（providers/*.js + 内置）：负责搜索、榜单、歌单。
//      登录后音质上限更高（无损、会员独家曲）。
//  平台的登录状态与第三方音源可用性分开显示。
//  所以这里拆成两个页签，各自只说自己的范围。
// ============================================================================

// Cookie 只属于自带接口；音源脚本不需要任何登录态
static std::string* builtin_cookie_slot(UiState& ui, music::Source s) {
    switch (s) {
        case music::Source::Netease: return &ui.settings.netease_cookie;
        case music::Source::QQ: return &ui.settings.qq_cookie;
        default: return nullptr;   // B 站走匿名 session
    }
}

static const char* builtin_cookie_hint(music::Source s) {
    switch (s) {
        case music::Source::Netease: return "MUSIC_U=...";
        case music::Source::QQ: return "qm_keyst=...";
        default: return "";
    }
}

// 渠道开关（影响取流顺序，不影响检索 —— 检索只有自带接口能做）
static bool lane_toggle(Ctx& c, music::Lane lane, const Rect& box) {
    bool on = c.model.ui.settings.lane_enable[int(lane)];
    if (!c.ui.toggle(&on, box)) return on;
    // 两条都关就听不了歌，最后一个开的不能关
    const int other = int(lane) == 0 ? 1 : 0;
    if (!on && !c.model.ui.settings.lane_enable[other]) {
        toast("另一条渠道也关着，至少留一条");
        return true;
    }
    c.model.ui.settings.lane_enable[int(lane)] = on;
    c.model.ui.config_dirty = true;
    return on;
}

// ---------- 页签一：第三方音源 ----------
struct SourceDrag { std::string file, target; float last_scroll = 0; };
static SourceDrag source_drag;
static void source_tab_scripts(Ctx& c, const Rect& area) {
    const auto& all = lx_source_status();
    const auto& subs = lx_source_subscriptions();
    std::vector<const LxSourceView*> good, bad;
    for (const auto& item : all) (item.ok ? good : bad).push_back(&item);
    const bool show_bad = c.model.ui.sources_show_failed;

    const auto task = player::source_task();
    bool smart = c.model.ui.settings.source_smart_switch;
    bool on;
    Rect head;
    if (touch_input) {
        const bool dense = area.h < 280;
        head = {area.x, area.y, area.w, dense ? 92.f : 128.f};
        c.ui.panel(head, Style().corner(14));
        const float x = head.x + 8, w = head.w - 16, y = head.y + 4;
        const float col = (w - 8) / 3;
        if (c.ui.button("订阅管理", {x, y, col, 42}, Style().primary().font(12))) c.model.ui.source_sub_open = true;
        auto check = Style().font(12);
        check.disabled = lx_sources_loading() || lx_source_check_busy() || !c.model.ui.settings.lane_enable[0];
        if (c.ui.button(lx_source_check_busy() ? "检测中…" : "重新检测", {x + col + 4, y, col, 42}, check))
            lx_check_sources(true);
        int action = -1;
        auto more = Style().ghost().font(12);
        more.disabled = task != LxTask::None;
        if (c.ui.menu("更多", {"导入本地脚本", "在线获取", "重新加载"}, &action, {x + w - col, y, col, 42}, more)) {
            if (action == 0) lx_import_source();
            if (action == 1) lx_fetch_online_sources();
            if (action == 2) lx_reload_sources();
        }
        const float half = w * .5f;
        c.ui.draw_text("启用音源", {x + 4, y + 44, half - 56, 40}, c.th.label, Style().font(12));
        on = lane_toggle(c, music::Lane::JsSource, {x + half - 52, y + 51, 44, 26});
        c.ui.draw_text("智能切换", {x + half + 6, y + 44, half - 56, 40}, c.th.label, Style().font(12));
        if (c.ui.toggle(&smart, {x + w - 46, y + 51, 44, 26})) set_source_smart_switch(smart);
        if (!dense) {
            const std::string hint = !on ? "已停用第三方音源" :
                task != LxTask::None ? source_fetch_progress() :
                lx_source_check_busy() ? source_check_status() :
                smart ? std::string(music::source_name(source_order_platform())) + " · " +
                    music::quality_name(c.model.ui.settings.quality) + " · 按音质、启动速度与稳定性排序" :
                    "点「排序」置顶要固定使用的音源";
            c.ui.muted_text(ellipsize(c.ui, hint, w - 8, 11), {x + 4, y + 88, w - 8, 26}, Style().font(11));
        }
    } else {
        const bool compact_head = area.w < 840 && !short_screen;
        const float header_extra = compact_head ? 40.0f : 0.0f;
        head = {area.x, area.y, area.w, 176.0f + header_extra};
        c.ui.panel(head, Style().corner(12));
        c.ui.draw_text("第三方音源", {head.x + 20, head.y + 14, 160, 20}, c.th.label, Style().font(14).weight(600));
        std::string stat = std::to_string(good.size()) + " 个已初始化";
        if (!subs.empty()) stat += " · " + std::to_string(subs.size()) + " 个订阅";
        if (!bad.empty()) stat += " · " + std::to_string(bad.size()) + " 个未加载";
        const float stat_w = std::max(40.0f, compact_head ? head.w - 150 : head.w - 570);
        c.ui.muted_text(ellipsize(c.ui, stat, stat_w, 10.5f), {head.x + 130, head.y + 17, stat_w, 18}, Style().font(10.5f));

        const float by = head.y + 14 + header_extra;
        auto source_action = Style().font(11.0f);
        source_action.disabled = task != LxTask::None;
        const float btn_w = std::min(78.0f, (area.w - 50.0f) / (area.w < 400 ? 4 : 5));
        const float btn_gap = area.w < 480 ? 4.0f : 6.0f;
        const float right_edge = head.right() - 16.0f;
        const float x_reload = right_edge - btn_w;
        const float x_online = x_reload - btn_gap - btn_w;
        const float x_sub = x_online - btn_gap - btn_w;
        const float x_import = x_sub - btn_gap - btn_w;
        const float x_dir = x_import - btn_gap - btn_w;
        if (area.w >= 400 && c.ui.button("打开目录", {x_dir, by, btn_w, 26}, Style().ghost().font(11.0f)))
            open_data_directory(lx::default_dir());
        if (c.ui.button("导入音源", {x_import, by, btn_w, 26}, source_action)) lx_import_source();
        if (c.ui.button("链接订阅", {x_sub, by, btn_w, 26}, Style().primary().font(11.0f))) {
            c.model.ui.source_sub_open = true;
            focus_input(c.ui, &c.model.ui.source_sub_url);
        }
        if (c.ui.button("在线获取", {x_online, by, btn_w, 26}, source_action)) lx_fetch_online_sources();
        c.ui.tooltip({x_online, by, btn_w, 26}, "从推荐仓库下载并加载第三方 LX 脚本，含六源合一（汽水）");
        if (c.ui.button("重新加载", {x_reload, by, btn_w, 26}, source_action.ghost())) lx_reload_sources();

        {
            // 初始化只执行本地脚本；是否请求它自己的接口由脚本决定。
            const std::string note = (task == LxTask::Fetch || task == LxTask::Subscribe) && !source_fetch_progress().empty()
                ? source_fetch_progress()
                : lx_sources_loading()
                ? std::string("正在初始化音源脚本…（部分脚本会访问自身接口）")
                : task == LxTask::Subscribe ? std::string("正在拉取并校验订阅音源源码…")
                : task == LxTask::Fetch ? std::string("正在下载并加载音源脚本；本次获取的脚本会恢复到应用中")
                : task == LxTask::Import ? std::string("正在导入所选脚本，移除的源可通过重新导入恢复")
                : (source_fetch_summary().empty()
                    ? (c.model.ui.settings.source_smart_switch
                        ? std::string("按") + music::source_name(source_order_platform()) + " · " + music::quality_name(c.model.ui.settings.quality) + "排序；各平台独立检测，不自动删除 JS。"
                        : std::string("按手动顺序显示；拖动左侧手柄将想使用的源移到最前面。"))
                    : source_fetch_summary());
            c.ui.muted_text(ellipsize(c.ui, note, head.w - 40, 10.5f),
                            {head.x + 20, head.y + 46 + header_extra, head.w - 40, 18}, Style().font(10.5f));
            c.ui.tooltip({head.x + 20, head.y + 46 + header_extra, head.w - 40, 18}, note);

        }
        const float controls_y = head.y + 74 + header_extra;
        if (!subs.empty()) {
            auto sub_update_style = Style().ghost().font(10.5f);
            sub_update_style.disabled = task != LxTask::None;
            if (c.ui.button("更新订阅", {head.right() - 244, controls_y, 76, 26}, sub_update_style))
                lx_update_all_subscriptions();
        }
        auto check_style = Style().ghost().font(10.5f);
        check_style.disabled = lx_sources_loading() || lx_source_check_busy() || !c.model.ui.settings.lane_enable[0];
        if (c.ui.button("重新检测", {head.right() - 160, controls_y, 76, 26}, check_style)) lx_check_sources(true);
        on = lane_toggle(c, music::Lane::JsSource, {head.right() - 62, controls_y + 2, 40, 22});
        {
            const auto check_note = on && !source_check_status().empty() ? source_check_status() : on ? std::string("启动时静默测速一轮；之后仅手动重新检测") : std::string("已停用：取流只走自带接口");
            const float check_note_w = std::max(40.0f, head.w - (subs.empty() ? 200.0f : 284.0f));
            c.ui.draw_text(ellipsize(c.ui, check_note, check_note_w, 11),
                           {head.x + 20, head.y + 78 + header_extra, check_note_w, 18},
                           on ? c.th.label2 : c.th.red, Style().font(11.0f));
            c.ui.tooltip({head.x + 20, head.y + 78 + header_extra, check_note_w, 18}, check_note);

            c.ui.draw_text("音源智能切换", {head.x + 20, head.y + 112 + header_extra, 160, 20}, c.th.label, Style().font(12).weight(600));
            if (c.ui.toggle(&smart, {head.right() - 62, head.y + 112 + header_extra, 40, 22})) set_source_smart_switch(smart);
            if (smart) source_drag = {};
            const auto routing = source_routing_status();
            c.ui.muted_text(ellipsize(c.ui, routing, head.w - 40, 10.5f),
                            {head.x + 20, head.y + 143 + header_extra, head.w - 40, 18}, Style().font(10.5f));
            c.ui.tooltip({head.x + 20, head.y + 143 + header_extra, head.w - 40, 18}, routing);

        }
    }
    const float footer_h = bad.empty() ? 0.0f : 32.0f;
    const Rect body{area.x, head.bottom() + 12, area.w, area.bottom() - head.bottom() - 12 - footer_h};
    const Rect foot{area.x, body.bottom() + 8, area.w, 24.0f};
    if (body.h < 30) return;

    const int rows = int(good.size()) + (show_bad ? int(bad.size()) : 0);
    if (rows == 0) {
        c.ui.empty_state(good.empty() && bad.empty() ? "还没有音源脚本" : "没有可用的音源脚本",
                         good.empty() && bad.empty() ? "点「链接订阅」输入音源源码链接，或点「导入音源」选择本地 .js"
                                                     : ("有 " + std::to_string(bad.size()) + " 个未加载或已移除，点「查看原因」可恢复或查看详情"),
                         {body.x, body.y + 16, body.w, 100});
    } else {
        const bool compact = touch_input || body.w < 640;
        const float row_h = touch_input ? 136.f : compact ? 120.0f : 84.0f;
        const auto& input = c.ui.input();
        if (!source_drag.file.empty() && c.ui.pointer_available() && input.down[0] && c.ui.time() - source_drag.last_scroll > 0.09f) {
            const int first = std::max(0, int(c.ui.scroll_offset(body) / row_h));
            if (input.mouse.y < body.y + 24) c.ui.scroll_to_index(body, std::max(0, first - 1), row_h, rows);
            else if (input.mouse.y > body.bottom() - 24) c.ui.scroll_to_index(body, first + 1, row_h, rows);
            source_drag.last_scroll = c.ui.time();
        }
        c.ui.scroll(body, rows, row_h, [&](int i, const Rect& row) {
            const bool is_good = i < int(good.size());
            const auto& item = *(is_good ? good[size_t(i)] : bad[size_t(i - int(good.size()))]);
            const float left = !touch_input && !smart && is_good ? 30.0f : 12.0f;
            const float actions_x = row.right() - 190;
            const float action_y = row.y + (compact ? 88 : 30);
            const float text_w = std::max(40.0f, compact ? row.w - left - 12 : actions_x - row.x - left - 20);
            if (compact) c.ui.fill_rect({row.x + left, row.y + 80, text_w, 1}, c.th.separator);
            else c.ui.fill_rect({actions_x, row.y + 12, 1, row.h - 24}, c.th.separator);
            if (touch_input && !smart && is_good) {
                int choice = -1;
                if (c.ui.menu("排序", {"置顶", "上移", "下移"}, &choice, {row.x, action_y, 72, 42}, Style().font(11))) {
                    const int target = choice == 0 ? 0 : std::clamp(i + (choice == 1 ? -1 : 1), 0, int(good.size()) - 1);
                    lx_move_source(item.file, good[size_t(target)]->file);
                }
            } else if (!smart && is_good) {
                const Rect handle{row.x, row.y, 24, row.h};
                c.ui.item("", "", "", handle, Style().corner(4));
                c.ui.system_icon(SystemIcon::Menu, {handle.x + 6, row.y + 11, 12, 12}, c.th.label3);
                c.ui.tooltip(handle, "拖动排序；排在最前面的源将固定使用");
                if (c.ui.pointer_available() && body.contains(input.mouse.x, input.mouse.y) && handle.contains(input.mouse.x, input.mouse.y) && input.pressed[0]) source_drag = {item.file, item.file};
                if (!source_drag.file.empty() && c.ui.pointer_available() && body.contains(input.mouse.x, input.mouse.y) && row.contains(input.mouse.x, input.mouse.y)) source_drag.target = item.file;
                if (!source_drag.file.empty() && source_drag.target == item.file) c.ui.fill_rect({row.x, row.y, row.w, 2}, c.th.tint);
            }
            std::string title = item.name;
            if (!item.version.empty()) title += " v" + item.version;
            const float badges_w = (item.fixed ? 62.0f : 0.0f) + (item.subscribed ? 38.0f : 0.0f);
            const float name_w = std::max(24.0f, text_w - badges_w);
            c.ui.draw_text(ellipsize(c.ui, title, name_w, 12.5f, 600),
                           {row.x + left, row.y + 8, name_w, 18}, is_good ? c.th.label : c.th.label2,
                           Style().font(12.5f).weight(600));
            float badge_x = row.x + left + name_w + 6.0f;
            if (item.subscribed) {
                c.ui.draw_text("订阅", {badge_x, row.y + 10, 32, 16}, c.th.tint, Style().font(10));
                badge_x += 36.0f;
            }
            if (item.fixed) c.ui.draw_text("固定使用", {badge_x, row.y + 10, 56, 16}, c.th.tint, Style().font(10));
            std::string name_tip = title;
            if (item.subscribed) name_tip += " · 订阅源\n" + item.subscription_url;
            if (item.fixed) name_tip += " · 固定使用";
            c.ui.tooltip({row.x + left, row.y + 8, text_w, 18}, name_tip);
            if (is_good) {
                const float cell_w = text_w / float(std::max<size_t>(1, item.platforms.size()));
                for (size_t p = 0; p < item.platforms.size(); ++p) {
                    const auto& state = item.platforms[p];
                    const float x = row.x + left + float(p) * cell_w;
                    const auto color = state.state == 2 ? c.th.tint : state.state == 3 ? c.th.red :
                        state.state == 1 || state.state == 5 || state.state == 6 ? c.th.label2 : c.th.label3;
                    if (touch_input && c.ui.item("", "", "", {x, row.y + 30, cell_w, 48}, Style().ghost()))
                        error_details = {true, item.name, state.detail};
                    if (cell_w < 62) {
                        c.ui.draw_text(state.name, {x, row.y + 33, cell_w, 18}, c.th.label2, Style().font(10).center());
                        c.ui.draw_text(ellipsize(c.ui, state.status, cell_w, 9.5f), {x, row.y + 53, cell_w, 18},
                            color, Style().font(9.5f).center());
                        continue;
                    }
                    c.ui.fill_circle(x + 4, row.y + 43, 3, color);
                    c.ui.draw_text(state.name, {x + 14, row.y + 35, cell_w - 16, 16}, c.th.label2, Style().font(10.5f));
                    c.ui.draw_text(state.status, {x + 14, row.y + 54, cell_w - 16, 16}, color, Style().font(10));
                    c.ui.tooltip({x, row.y + 33, cell_w, 40}, state.detail);
                }
            } else {
                c.ui.muted_text(ellipsize(c.ui, error_summary(item.error), text_w, 10.5f), {row.x + left, row.y + 42, text_w, 18}, Style().font(10.5f));
                c.ui.tooltip({row.x + left, row.y + 40, text_w, 22}, item.error);
            }
            auto action_style = Style().ghost().font(10.5f); action_style.disabled = !source_drag.file.empty();
            auto test_style = action_style; test_style.disabled = test_style.disabled || !is_good || !on || lx_sources_loading() || lx_source_check_busy();
            if (c.ui.button(lx_source_checking(item.file) && is_good ? "检测中" : "检测", {actions_x + 12, action_y, 56, touch_input ? 42.f : 24.f}, test_style)) lx_check_source(item.file);
            if (c.ui.button("详情", {actions_x + 74, action_y, 52, touch_input ? 42.f : 24.f}, action_style)) {
                std::string detail = item.health;
                if (!item.error.empty()) detail += (detail.empty() ? "" : "\n\n") + item.error;
                if (detail.empty()) detail = "脚本已加载，样本尚未检测。";
                if (!item.version.empty()) detail += "\n\n版本：" + item.version;
                if (item.subscribed) {
                    detail += "\n订阅链接：" + item.subscription_url;
                    if (!item.subscription_status.empty()) detail += "\n订阅状态：" + item.subscription_status;
                }
                error_details = {true, item.name, detail + "\n\n文件：" + item.file};
            }
            if (c.ui.button(item.removed ? "恢复" : "移除", {actions_x + 132, action_y, 50, touch_input ? 42.f : 24.f}, action_style)) {
                if (item.removed) lx_restore_source(item.file); else lx_remove_source(item.file);
            }
        });
        if (!source_drag.file.empty()) {
            if (!c.ui.pointer_available() || (!input.down[0] && !input.released[0])) source_drag = {};
            else if (input.released[0]) {
                if (body.contains(input.mouse.x, input.mouse.y)) lx_move_source(source_drag.file, source_drag.target);
                source_drag = {};
            } else c.ui.request_animation_frame();
        }
    }

    if (!bad.empty()) {
        c.ui.muted_text(std::to_string(bad.size()) + " 个未加载或已移除的脚本（可查看原因或恢复）",
                        {foot.x + 4, foot.y + 2, foot.w - 90, 20}, Style().font(10.5f));
        if (c.ui.button(show_bad ? "收起" : "查看原因", {foot.right() - 84, foot.y - 2, 80, 24},
                        Style().ghost().font(10.5f)))
            c.model.ui.sources_show_failed = !show_bad;
    }
}

// ---------- 页签二：自带接口 ----------
static void source_tab_builtin(Ctx& c, const Rect& area) {
    const Rect head{area.x, area.y, area.w, short_screen ? 52.0f : 96.0f};
    c.ui.panel(head, Style().corner(12));
    c.ui.draw_text("自带接口", {head.x + 20, head.y + 14, 160, 20}, c.th.label, Style().font(14).weight(600));
    c.ui.muted_text("搜索 / 榜单 / 平台目录",
                    {head.x + 96, head.y + 17, 220, 18}, Style().font(10.5f));
    if (!short_screen) c.ui.muted_text("网易云、QQ 使用账号权限取流；酷我、酷狗、咪咕、汽水需要第三方音源。",
                    {head.x + 20, head.y + 42, head.w - 120, 34}, Style().font(10.5f).wrap_text());
    const bool on = lane_toggle(c, music::Lane::Builtin, {head.right() - 62, head.y + 20, 40, 22});

    const Rect body{area.x, head.bottom() + 12, area.w, area.bottom() - head.bottom() - 12};
    if (body.h < 60) return;

    static bool editing[music::kSourceCount] = {};
    c.ui.scroll(body, music::kPlatformCount, 128.0f, [&](int i, const Rect& row) {
        const music::Source src = music::kPlatforms[i];
        const int si = int(src);
        std::string* cookie = builtin_cookie_slot(c.model.ui, src);
        const bool has_cookie = cookie != nullptr;
        const Rect card{row.x, row.y, row.w, 116.0f};
        c.ui.panel(card, Style().corner(12));

        c.ui.fill_circle(card.x + 22, card.y + 26, 4.0f, source_color(src));
        c.ui.draw_text(music::source_name(src), {card.x + 34, card.y + 16, 200, 20}, c.th.label,
                       Style().font(14).weight(600));

        bool enabled = (c.model.ui.src_mask >> si) & 1u;
        std::string rep = "未检索";
        for (const auto& r : c.s.reports) {
            if (int(r.source) != si) continue;
            if (r.pending) rep = "搜索中…";
            else if (r.ok) rep = std::to_string(r.count) + " 条 · " + std::to_string(r.ms) + " ms";
            else rep = "失败：" + r.err;
        }
        if (!enabled) rep = "已关闭：不参与检索";
        const bool bad = rep.rfind("失败", 0) == 0;
        const Rect status{card.x + 34, card.y + 38, std::max(40.0f, card.w - 160), 16};
        c.ui.draw_text(ellipsize(c.ui, rep, status.w, 11), status,
                       bad ? c.th.red : c.th.label2, Style().font(11.0f));
        c.ui.tooltip(status, rep);
        if (bad) {
            auto retry = Style().font(10.5f); retry.disabled = c.s.searching;
            if (c.ui.button("重试此音源", {card.right() - 100, card.y + 50, 84, 24}, retry)) retry_search_source(si);
        }

        if (c.ui.toggle(&enabled, {card.right() - 60, card.y + 18, 40, 22})) {
            if (enabled) c.model.ui.src_mask |= (1u << si);
            else c.model.ui.src_mask &= ~(1u << si);
            c.model.ui.config_dirty = true;
        }

        if (touch_input && has_cookie) {
            const bool qq = src == music::Source::QQ;
            const bool logged = qq ? c.model.qq.logged : c.model.netease.logged;
            const auto& name = qq ? c.model.qq.nickname : c.model.netease.nickname;
            c.ui.muted_text(ellipsize(c.ui, logged ? (name.empty() ? "已连接" : name) : "尚未连接账号",
                card.w - 140, 12), {card.x + 20, card.y + 78, card.w - 140, 28}, Style().font(12));
            if (c.ui.button(logged ? "切换账号" : "登录", {card.right() - 102, card.y + 76, 86, 38}, Style().font(12)))
                begin_login(qq ? 1 : 0);
        } else if (has_cookie) {
            c.ui.draw_text("登录 Cookie", {card.x + 20, card.y + 62, 200, 14}, c.th.label3, Style().font(10.5f));
            const Rect in_box{card.x + 20, card.y + 78, card.w - 40, 28};
            if (cookie->empty() || editing[si]) {
                if (c.ui.input(cookie, in_box, Style().hint(builtin_cookie_hint(src)).secret(touch_input).font(11.5f)))
                    c.model.ui.config_dirty = true;
            } else {
                // 整串凭据几百个字符，铺在输入框里既溢出又等于把 token 摆在屏幕上
                if (c.ui.item("", "", "", in_box, Style().corner(6))) editing[si] = true;
                c.ui.fill_rect(in_box, c.th.fill3, 6.0f);
                Style ms;
                ms.font_size = 11.0f;
                ms.valign = VAlign::Middle;
                const std::string masked =
                    std::string(music::text::decode_entities(cookie->substr(0, std::min<size_t>(cookie->size(), 10)))) +
                    "•••••••• （" + std::to_string(cookie->size()) + " 字符，点击编辑）";
                c.ui.draw_text(ellipsize(c.ui, masked, in_box.w - 20, 11.0f),
                               {in_box.x + 10, in_box.y, in_box.w - 20, in_box.h}, c.th.label2, ms);
            }
        } else {
            const char* note = src == music::Source::Bilibili
                ? "公开视频音轨 · 分 P 可单独播放、收藏与下载（无需登录）"
                : src == music::Source::Qishui ? "六源合一 · 支持歌曲搜索，暂不支持账号登录"
                : "目录可直接浏览 · 播放需要声明支持该平台的第三方音源";
            c.ui.muted_text(note, {card.x + 20, card.y + 76, card.w - 40, 24}, Style().font(10.5f));
        }
    });
    (void)on;
}

static void tab_sources(Ctx& c) {
    const float mx = kSidebar + page_margin;
    const float mw = c.W - mx - page_margin - right_panel_width(c);
    if (!touch_input) c.ui.heading("音源", {mx, 20, mw, 30});

    int tab = c.model.ui.sources_tab;
    if (c.ui.segmented({"第三方音源", "自带接口"}, &tab, {mx, touch_input ? 6.0f : 58.0f, touch_input ? mw : std::min(mw, 268.0f), touch_input ? 42.f : 30.f}, Style().font(12.0f))) {
        c.model.ui.sources_tab = tab;
    }
    const float top = touch_input ? 56.0f : 100.0f;
    const Rect area{mx, top, mw, c.bar_y - top - 12};
    if (area.h < 80) return;
    if (c.model.ui.sources_tab == 0) source_tab_scripts(c, area);
    else source_tab_builtin(c, area);
}

// ---------- 设置页 ----------
static void settings_group(Ctx& c, const char* title, const Rect& box) {
    c.ui.draw_text(title, {box.x + 2, box.y - 28, box.w - 4, 20}, c.th.label2, Style().font(11.5f).weight(600));
    c.ui.fill_rect(box, c.th.fill3.scaled_alpha(0.5f), 10);
}
static void settings_rule(Ctx& c, const Rect& box, float y) {
    c.ui.fill_rect({box.x + 16, y, box.w - 32, 1}, c.th.separator.scaled_alpha(0.7f));
}
static void settings_label(Ctx& c, const char* text, const Rect& row) {
    c.ui.draw_text(text, {row.x + 16, row.y, row.w - 32, row.h}, c.th.label, Style().font(12));
}
static void account_card(Ctx& c, int site, const Rect& box) {
    const bool qq = site == 1;
    const bool logged = qq ? c.model.qq.logged : c.model.netease.logged;
    const bool connecting = c.model.login[size_t(site)].connecting || (touch_input && (qq ? c.model.qq.loading : c.model.netease.loading));
    const auto& nickname = qq ? c.model.qq.nickname : c.model.netease.nickname;
    const auto& error = qq ? c.model.qq.err : c.model.netease.err;
    const auto& note = c.model.login[size_t(site)].note;
    const int count = int(qq ? c.model.qq.playlists.size() : c.model.netease.playlists.size());
    const Rect icon{box.x + 16, box.y + 22, 34, 34};
    const auto color = source_color(qq ? music::Source::QQ : music::Source::Netease);
    c.ui.fill_rect(icon, color.scaled_alpha(0.12f), 8);
    c.ui.draw_text(qq ? "Q" : "N", icon, color, Style().font(16).weight(600).center());
    const float text_x = icon.right() + 12;
    const bool retry = touch_input && !logged && !error.empty() &&
        !(qq ? c.model.ui.settings.qq_cookie : c.model.ui.settings.netease_cookie).empty();
    const float action_w = logged || retry ? 138.0f : 82.0f;
    const float text_w = std::max(1.0f, box.right() - action_w - text_x - 12);
    c.ui.draw_text(qq ? "QQ 音乐" : "网易云音乐",
        {text_x, box.y + 17, text_w, 20}, c.th.label, Style().font(12.5f).weight(600));
    const auto status = connecting ? "正在连接…" : logged ? (nickname.empty() ? "已连接" : nickname) + " · " + std::to_string(count) + " 个歌单" : retry ? "连接失败" : "未登录";
    c.ui.muted_text(ellipsize(c.ui, status, text_w, 11), {text_x, box.y + 40, text_w, 18}, Style().font(11));
    const float h = touch_input ? 42.f : 26.f;
    if ((logged || retry) && !connecting && c.ui.button(retry ? "重试" : "刷新", {box.right() - 138, box.y + 40 - h/2, 48, h}, Style().ghost().font(11))) {
        if (qq) qq_refresh(); else ne_refresh();
    }
    auto login_style = Style().font(11);
    login_style.disabled = touch_input && connecting;
    if (c.ui.button(connecting ? (touch_input ? "读取中…" : "取消") : logged ? "重新登录" : "登录",
                    {box.right() - 86, box.y + 40 - h/2, 70, h}, login_style)) {
        if (connecting) cancel_login(site); else begin_login(site);
    }
    if (!error.empty() || !note.empty()) c.ui.draw_text(ellipsize(c.ui, error.empty() ? note : error, box.w - 32, 10.5f),
        {box.x + 16, box.y + 66, box.w - 32, 16}, error.empty() ? c.th.label3 : c.th.red, Style().font(10.5f));
}
static void storage_settings(Ctx& c, float x, float w, float y) {
    auto& cfg = c.model.ui.webdav;
    const float inner_w = std::max(120.0f, w - 32.0f);
    const Rect dav{x, y + 28, w, 404};
    settings_group(c, "WebDAV 云同步", dav);

    // 1. 服务器地址
    float top = dav.y + 14;
    c.ui.draw_text("服务器地址", {x + 16, top, inner_w, 18}, c.th.label2, Style().font(11));
    if (c.ui.input(&cfg.url, {x + 16, top + 22, inner_w, 30}, Style().font(11).hint("https://dav.example.com/dav/")))
        c.model.ui.webdav_dirty = true;

    // 2. 用户名 + 密码
    top = dav.y + 76;
    const float col_gap = 12.0f;
    const float half_w = std::max(60.0f, (inner_w - col_gap) * 0.5f);
    const float right_x = x + 16 + half_w + col_gap;
    c.ui.draw_text("用户名", {x + 16, top, half_w, 18}, c.th.label2, Style().font(11));
    if (c.ui.input(&cfg.username, {x + 16, top + 22, half_w, 30}, Style().font(11).hint("WebDAV 账号（可选）")))
        c.model.ui.webdav_dirty = true;
    c.ui.draw_text("密码 / 应用密码", {right_x, top, half_w, 18}, c.th.label2, Style().font(11));
    const float toggle_pw_w = 48.0f;
    if (c.ui.input(&cfg.password, {right_x, top + 22, std::max(40.0f, half_w - toggle_pw_w - 6.0f), 30},
            Style().font(11).secret(!c.model.ui.webdav_show_password).hint("WebDAV 密码")))
        c.model.ui.webdav_dirty = true;
    if (c.ui.button(c.model.ui.webdav_show_password ? "隐藏" : "显示",
            {right_x + half_w - toggle_pw_w, top + 22, toggle_pw_w, 30}, Style().ghost().font(10.5f)))
        c.model.ui.webdav_show_password = !c.model.ui.webdav_show_password;

    // 3. 远端目录
    top = dav.y + 138;
    c.ui.draw_text("远端目录", {x + 16, top, inner_w, 18}, c.th.label2, Style().font(11));
    if (c.ui.input(&cfg.remote_dir, {x + 16, top + 22, inner_w, 30}, Style().font(11).hint("aino-player（将在目录下保存 sync-bundle.json）")))
        c.model.ui.webdav_dirty = true;

    settings_rule(c, dav, dav.y + 202);

    // 4. 自动同步与 Cookie 同步选项
    c.ui.draw_text("启动时自动同步", {x + 16, dav.y + 210, inner_w - 56, 20}, c.th.label, Style().font(12));
    c.ui.muted_text(ellipsize(c.ui, "启动并加载音源后自动双向合并设置、歌单与订阅", inner_w - 56, 10.5f),
        {x + 16, dav.y + 231, inner_w - 56, 16}, Style().font(10.5f));
    if (c.ui.toggle(&cfg.auto_sync_on_start, {x + w - 54, dav.y + 218, 38, 22}))
        c.model.ui.webdav_dirty = true;

    settings_rule(c, dav, dav.y + 256);

    c.ui.draw_text("同步账号登录 Cookie", {x + 16, dav.y + 264, inner_w - 56, 20}, c.th.label, Style().font(12));
    c.ui.muted_text(ellipsize(c.ui, "包含网易云 / QQ 登录态，仅建议在私人可信 WebDAV 开启", inner_w - 56, 10.5f),
        {x + 16, dav.y + 285, inner_w - 56, 16}, Style().font(10.5f));
    if (c.ui.toggle(&cfg.sync_cookies, {x + w - 54, dav.y + 272, 38, 22}))
        c.model.ui.webdav_dirty = true;

    settings_rule(c, dav, dav.y + 310);

    // 5. 操作按钮
    const bool busy = webdav_busy();
    const float btn_gap = 8.0f;
    const float btn_w = std::min(96.0f, (inner_w - 3 * btn_gap) * 0.25f);
    Style act_primary = Style().primary().font(11); act_primary.disabled = busy;
    Style act = Style().font(11); act.disabled = busy;
    Style act_ghost = Style().ghost().font(11); act_ghost.disabled = busy;
    const float btn_y = dav.y + 322;
    if (c.ui.button(busy ? "同步中…" : "立即同步", {x + 16, btn_y, btn_w, 28}, act_primary)) webdav_sync(false);
    if (c.ui.button(w < 350 ? "上传" : "上传到云端", {x + 16 + (btn_w + btn_gap), btn_y, btn_w, 28}, act)) webdav_upload();
    if (c.ui.button(w < 350 ? "拉取" : "从云端拉取", {x + 16 + 2 * (btn_w + btn_gap), btn_y, btn_w, 28}, act)) webdav_download();
    if (c.ui.button("测试连接", {x + 16 + 3 * (btn_w + btn_gap), btn_y, btn_w, 28}, act_ghost)) webdav_test_connection();

    // 6. 状态栏
    const auto& progress = webdav_progress();
    std::string status_text;
    Color status_color = c.th.label3;
    if (!progress.empty()) {
        status_text = progress;
        status_color = c.th.tint;
    } else if (!cfg.last_status.empty()) {
        status_text = cfg.last_sync_at > 0
            ? ("上次同步 " + lx::sub::format_timestamp(cfg.last_sync_at) + " · " + cfg.last_status)
            : cfg.last_status;
        status_color = cfg.last_ok ? c.th.label2 : c.th.red;
    } else {
        status_text = "同步范围：设置、快捷键、均衡器、收藏与歌单、在线音源订阅列表。";
    }
    c.ui.draw_text(status_text, {x + 16, dav.y + 360, inner_w, 34}, status_color, Style().font(10.5f).wrap_text().top());

    const bool plain_http = music::text::lower_ascii(music::text::trim(cfg.url)).rfind("http://", 0) == 0;
    c.ui.draw_text(
        plain_http ? "提示：当前使用明文 HTTP 连接，建议仅用于局域网或改用 HTTPS。"
                   : "拉取/同步前会自动备份本机歌单；多设备双向同步会自动合并收藏、歌单与订阅。",
        {x + 2, dav.bottom() + 10, w - 4, 30}, plain_http ? c.th.red : c.th.label3, Style().font(10.5f).wrap_text().top());

    const float base_y = dav.bottom() + 48;
    const Rect paths{x, base_y + 28, w, 144};
    settings_group(c, "存储位置", paths);
    auto path_row = [&](const char* name, const std::string& path, float row_top) {
        c.ui.draw_text(name, {x + 16, row_top + 12, w - 112, 20}, c.th.label, Style().font(12));
        c.ui.muted_text(ellipsize(c.ui, path, w - 112, 10.5f), {x + 16, row_top + 37, w - 112, 18}, Style().font(10.5f));
        if (!touch_input && c.ui.button("打开", {x + w - 76, row_top + 22, 60, 26}, Style().font(11))) open_data_directory(path);
    };
    path_row("配置、收藏与歌单", c.model.paths.config, paths.y);
    settings_rule(c, paths, paths.y + 72);
    path_row("播放缓存", c.model.paths.cache, paths.y + 72);
    const Rect data{x, base_y + 220, w, 264};
    settings_group(c, "管理数据", data);
    const char* names[] = {"账号登录信息", "本地收藏与歌单", "当前播放队列", "播放与封面缓存"};
    const char* details[] = {"退出账号，清除本机保存的 Cookie", "收藏、命名歌单与在线歌单快照", "清除队列及其恢复记录", "保留播放中和其他运行实例的文件"};
    const ClearAction actions[] = {ClearAction::Cookies, ClearAction::Library, ClearAction::Queue, ClearAction::Cache};
    for (int i = 0; i < 4; ++i) {
        const float row_top = data.y + i * 66;
        c.ui.draw_text(names[i], {x + 16, row_top + 10, w - 112, 20}, c.th.label, Style().font(12));
        c.ui.muted_text(ellipsize(c.ui, details[i], w - 112, 10.5f), {x + 16, row_top + 34, w - 112, 18}, Style().font(10.5f));
        if (c.ui.button("清除…", {x + w - 80, row_top + 20, 64, 26}, Style().ghost().font(11).color(c.th.red))) c.model.ui.clear_action = actions[i];
        if (i < 3) settings_rule(c, data, row_top + 66);
    }
    c.ui.muted_text("清除前会再次确认。已下载的音乐和本地音频文件会保留。", {x + 2, data.bottom() + 12, w - 4, 36}, Style().font(10.5f).wrap_text());
    c.ui.subheading("收藏与歌单备份", {x, data.bottom() + 64, w, 24});
    if (!touch_input) c.ui.input(&c.model.ui.library_transfer_path, {x, data.bottom() + 102, w, 30}, Style().font(11).hint("JSON 备份或本地 M3U / M3U8 完整路径"));
    auto picker = Style().font(11); picker.disabled = c.model.ui.transfer_choosing;
    if (c.ui.button("导出到…", {x, data.bottom() + 144, 90, 28}, picker)) choose_backup(true);
    if (c.ui.button("选择备份…", {x + 104, data.bottom() + 144, 100, 28}, picker)) choose_backup(false);
    if (!touch_input && c.ui.button("预览此路径", {x + 218, data.bottom() + 144, 100, 28}, picker)) library_restore();
    if (c.ui.toggle(&c.model.ui.watch_folders, {x + w - 42, data.bottom() + 196, 38, 22})) c.model.ui.config_dirty = true;
    c.ui.muted_text("自动刷新文件夹歌单（每 30 秒检查，未变化的标签不重读）", {x, data.bottom() + 196, w - 58, 36}, Style().font(10.5f).wrap_text());
    c.ui.draw_text("自动轮换备份（最多 8 份）", {x, data.bottom() + 250, w - 60, 24}, c.th.label, Style().font(11));
    if (c.ui.toggle(&c.model.ui.auto_backup, {x + w - 42, data.bottom() + 250, 38, 22})) c.model.ui.config_dirty = true;
    if (!touch_input && c.ui.button("打开备份目录", {x, data.bottom() + 286, 120, 28}, Style().font(11))) show_backup_directory();
    c.ui.muted_text("自动备份不包含账号凭据；恢复前可选择内容。", {x, data.bottom() + 324, w, 24}, Style().font(10.5f));
    if (c.ui.button("刷新备份列表", {x, data.bottom() + 364, 120, 28}, Style().font(11))) list_backups();
    if (c.ui.button("重试失败封面", {x + 136, data.bottom() + 364, 120, 28}, Style().font(11))) refresh_covers();
    if (!c.model.ui.backup_files.empty()) {
        std::vector<std::string> backup_names;
        for (const auto &file : c.model.ui.backup_files)
            backup_names.push_back(file.first);
        c.ui.combobox(backup_names, &c.model.ui.backup_selected, {x, data.bottom() + 408, w - 124, 30},
                      Style().font(11));
        if (c.ui.button("预览所选", {x + w - 110, data.bottom() + 408, 110, 30}, picker)) {
            const int i = std::clamp(c.model.ui.backup_selected, 0, int(backup_names.size()) - 1);
            c.model.ui.library_transfer_path = c.model.ui.backup_files[size_t(i)].second; library_restore();
        }
    } else c.ui.muted_text("暂无自动备份", {x, data.bottom() + 408, w, 26}, Style().font(11));
}

static void clear_data_dialog(Ctx& c) {
    if (c.model.ui.clear_action == ClearAction::None) return;
    const auto action = c.model.ui.clear_action;
    const char* title = "清除缓存？";
    const char* detail = "清理临时音频和内存封面。播放中、正在写入及其他运行实例使用的文件会保留。";
    if (action == ClearAction::Cookies) { title = "清除登录信息？"; detail = "退出播放器中的网易云和 QQ 账号，清除本机保存的 Cookie。浏览器登录、本地歌单和其他设置不受影响。"; }
    else if (action == ClearAction::Library) { title = "清除本地收藏与歌单？"; detail = "删除本机全部收藏、命名歌单和保存的在线歌单快照。此操作无法撤销，不会修改音乐平台上的歌单。"; }
    else if (action == ClearAction::Queue) { title = "清空当前列表？"; detail = "清空当前列表及其重启恢复记录。正在播放的歌曲可继续播放，收藏和保存的歌单不受影响。"; }
    bool open = true;
    if (c.ui.alert_dialog(title, detail, "确认清除", "取消", &open,
        Rect::centered(c.W * 0.5f, c.H * 0.5f, std::min(440.0f, c.W - 40), 240), Style().destructive())) clear_data(action);
    if (!open) c.model.ui.clear_action = ClearAction::None;
}

// Release 正文只作为文字显示，不执行其中的 HTML 或自动打开外链。
static float update_notes(Ctx& c, float x, float w, float y, bool draw) {
    const auto& update = c.model.update;
    const std::string title = update.version.empty() ? "更新内容" : update.version + " 更新内容";
    if (draw) c.ui.draw_text(title, {x + 2, y, w - 16, 26}, c.th.label, Style().font(14).weight(600));
    float top = y + 38;
    const std::string empty = update.version.empty() ? "检查更新后，在这里查看 GitHub Release 的更新内容。" : "此版本未填写更新说明，可打开发布页查看。";
    const auto& notes = update.release_notes.empty() ? empty : update.release_notes;
    size_t begin = 0;
    while (begin < notes.size()) {
        const auto end = notes.find('\n', begin);
        auto line = notes.substr(begin, end == std::string::npos ? end : end - begin);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto marker = line.find_first_not_of('#');
        const bool heading = marker > 0 && marker <= 6 && marker < line.size() && line[marker] == ' ';
        if (heading) line.erase(0, marker + 1);
        if (line.rfind("- ", 0) == 0 || line.rfind("* ", 0) == 0) line.replace(0, 2, "• ");
        for (const auto* token : {"**", "`"}) {
            size_t at = 0;
            while ((at = line.find(token, at)) != std::string::npos) line.erase(at, std::strlen(token));
        }
        const Style style = Style().font(heading ? 12.5f : 11.5f).weight(heading ? 600 : 400).wrap_text().top();
        const float height = line.empty() ? 8.0f : c.ui.text_height(line, w - 16, style);
        if (draw && !line.empty()) c.ui.draw_text(line, {x + 2, top, w - 16, height}, heading ? c.th.label : c.th.label2, style);
        top += height + (line.empty() ? 0 : 8);
        if (end == std::string::npos) break;
        begin = end + 1;
    }
    return top - y + 20;
}
static void update_settings(Ctx& c, float x, float w, float y) {
    if (c.ui.button("返回通用", {x, y, 88, 28}, Style().ghost().font(11))) c.model.ui.update_settings = false;
    const Rect card{x, y + 48, w, 252};
    c.ui.fill_rect(card, c.th.fill3.scaled_alpha(0.5f), 10);
    draw_brand(c, {x + 20, card.y + 20, 44, 44});
    c.ui.draw_text("Aino Player", {x + 78, card.y + 20, w - 98, 24}, c.th.label, Style().font(15).weight(600));
    c.ui.muted_text(std::string("版本 ") + kVersion, {x + 78, card.y + 47, w - 98, 18}, Style().font(11));
    const auto& update = c.model.update;
    c.ui.draw_text(update.message.empty() ? "启动时自动检查 GitHub 正式版" : update.message,
        {x + 20, card.y + 87, w - 40, 48}, update.status == UpdateStatus::Failed ? c.th.red : c.th.label2, Style().font(11.5f).wrap_text());
    if (!update.message.empty()) c.ui.tooltip({x + 20, card.y + 87, w - 40, 48}, update.message);
    Style check = Style().font(11);
    check.disabled = update.status == UpdateStatus::Checking || update.status == UpdateStatus::Downloading ||
        update.status == UpdateStatus::Installing || update.status == UpdateStatus::Installed;
    if (c.ui.button(update.status == UpdateStatus::Checking ? "正在检查…" : "检查更新", {x + 20, card.y + 154, 88, 28}, check)) check_updates();
    if (c.ui.button("发布页", {x + 118, card.y + 154, 72, 28}, Style().ghost().font(11))) open_update(false);
    if (update.status == UpdateStatus::Available && c.ui.button(!update.package_command.empty() ? "复制更新命令" : update.asset_url.empty() ? "查看发布页" : update.installer ? "下载并安装" : "下载新版", {x + w - 128, card.y + 154, 108, 28}, Style().primary().font(11))) {
        if (!update.package_command.empty()) { if (copy_text(c, update.package_command)) toast("已复制更新命令，请在终端执行"); }
        else open_update(true);
    }
    if (update.status == UpdateStatus::Available && !update.package_command.empty() && !update.asset_url.empty()) {
        if (c.ui.button("直接下载包", {x + 20, card.y + 196, 108, 28}, Style().font(11))) download_update_package();
        c.ui.muted_text("未配置软件源时使用", {x + 140, card.y + 196, w - 160, 28}, Style().font(10.5f));
    }
    if (update.status == UpdateStatus::Downloading && c.ui.button("取消下载", {x + 20, card.y + 196, 108, 28}, Style().font(11))) cancel_update_download();
    if (update.status == UpdateStatus::Downloading) c.ui.muted_text("下载 " + std::to_string(update.progress) + "%", {x + 20, card.bottom() + 14, w - 40, 20}, Style().font(11));
    c.ui.muted_text(touch_input ? "请到发布页查看适用于设备的 Android 安装包。覆盖安装需要相同签名。" : update.package_command.empty() ? "更新保留配置、收藏和歌单。Linux 便携版下载当前系统对应的软件包。" :
        "通过系统包管理器升级，升级后重启播放器。需要先配置软件源；同步未完成时可直接下载包。\n" + update.package_command,
        {x + 2, card.bottom() + 44, w - 4, 64}, Style().font(11).wrap_text().top());
    update_notes(c, x, w, card.bottom() + 116, true);
}
static void about_settings(Ctx& c, float x, float w, float y) {
    draw_brand(c, {x + w / 2 - 32, y + 6, 64, 64});
    c.ui.draw_text("Aino Player", {x, y + 82, w, 28}, c.th.label, Style().font(21).weight(600).center());
    c.ui.muted_text(std::string("版本 ") + kVersion, {x, y + 116, w, 20}, Style().font(11.5f).center());
    const Rect info{x, y + 172, w, 168};
    settings_group(c, "项目信息", info);
    settings_label(c, "作者", {x, info.y, w, 56});
    c.ui.draw_text(project::author, {x + 90, info.y, w - 106, 56}, c.th.label2, Style().font(12).right());
    settings_rule(c, info, info.y + 56);
    settings_label(c, "开源协议", {x, info.y + 56, w, 56});
    if (c.ui.button(project::license, {x + w - 130, info.y + 70, 114, 28}, Style().ghost().font(11).right())) open_project(ProjectLink::License);
    settings_rule(c, info, info.y + 112);
    settings_label(c, "GitHub", {x, info.y + 112, w, 56});
    if (c.ui.button("sudoevolve/aino-player", {x + w - 208, info.y + 126, 192, 28}, Style().ghost().font(11).right())) open_project(ProjectLink::Repository);
    const float actions_x = x + (w - 200) * 0.5f;
    if (c.ui.button("反馈问题", {actions_x, info.bottom() + 18, 88, 28}, Style().ghost().font(11))) open_project(ProjectLink::Issues);
    if (c.ui.button("第三方许可", {actions_x + 100, info.bottom() + 18, 100, 28}, Style().ghost().font(11))) open_project(ProjectLink::Dependencies);
    c.ui.muted_text(touch_input ?
        "aino · Apache-2.0\nminiaudio · Android MediaCodec\nQuickJS · stb · OkHttp · Okio\nThis software is based in part on the work of the FreeType Team." :
        "aino · Apache-2.0\nminiaudio · Public Domain / MIT-0\nstb · Public Domain / MIT\nFFmpeg · LGPL-2.1-or-later", {x + 4, info.bottom() + 64, w - 8, 96}, Style().font(10.5f).center().wrap_text());
}
static void tab_downloads(Ctx& c) {
    const float x = kSidebar + page_margin, w = c.W - x - page_margin - right_panel_width(c);
    if (touch_input) {
        c.ui.draw_text("下载", {x, 8, w - 136, 40}, c.th.label, Style().font(22).weight(700));
        int action = -1;
        if (c.ui.menu("管理", {"重试失败任务", "清理已结束的记录", "取消全部下载"}, &action,
                      {x + w - 94, 8, 94, 42}, Style().font(13))) {
            if (action == 0) retry_failed_downloads();
            if (action == 1) clear_finished_downloads();
            if (action == 2) cancel_all_downloads();
        }
    } else {
    c.ui.draw_text("下载管理", {x, 24, w, 36}, c.th.label, Style().font(25).weight(700));
    if (c.ui.button("取消全部", {x, 74, 84, 28}, Style().font(11))) cancel_all_downloads();
    if (c.ui.button("重试失败", {x + 94, 74, 84, 28}, Style().font(11))) retry_failed_downloads();
    if (c.ui.button("清理记录", {x + 188, 74, 84, 28}, Style().font(11))) clear_finished_downloads();
    c.ui.tooltip({x + 188, 74, 84, 28}, "仅清理已结束记录，保留音乐文件");
    }
    bool changed = c.ui.segmented({"全部", "等待中", "下载中", "失败", "已完成"}, &c.model.ui.download_filter, {x, touch_input ? 58.f : 118.f, w, touch_input ? 40.f : 30.f}, Style().font(11));
    std::vector<const std::pair<const std::string, DlItem>*> rows;
    for (const auto& entry : c.model.downloads) {
        const auto& d = entry.second; const int f = c.model.ui.download_filter;
        if (f == 1 && (!d.queued || d.done || d.failed)) continue;
        if (f == 2 && (d.queued || d.done || d.failed)) continue;
        if (f == 3 && !d.failed) continue;
        if (f == 4 && !d.done) continue;
        rows.push_back(&entry);
    }
    if (touch_input) changed |= c.ui.select({"最新添加", "最早添加", "名称", "文件大小"}, &c.model.ui.download_sort,
                                            {x + (w - 232) / 2, 8, 124, 42}, Style().font(12));
    else changed |= c.ui.combobox({"最新添加", "最早添加", "名称", "文件大小"}, &c.model.ui.download_sort, {x, 158, std::min(w, 180.0f), 28}, Style().font(11));
    std::stable_sort(rows.begin(), rows.end(), [&](const auto* a, const auto* b) {
        const auto& l = a->second; const auto& r = b->second;
        if (c.model.ui.download_sort == 2) return l.name < r.name;
        if (c.model.ui.download_sort == 3) return l.bytes > r.bytes;
        return c.model.ui.download_sort == 1 ? l.created_at < r.created_at : l.created_at > r.created_at;
    });
    const Rect list = touch_input ? Rect{x, 106, w, c.bar_y - 112} : Rect{x, 200, w, c.bar_y - 216};
    static ListGeometry geometry;
    static float saved_offset = 0;
    const bool resized = geometry.changed(list);
    auto scroll = c.ui.scroll(list, float(rows.size()) * 98);
    if (changed) scroll.to(0);
    else if (resized) scroll.to(saved_offset);
    saved_offset = scroll.offset;
    if (rows.empty()) {
        scroll.close();
        const bool filtered = !c.model.downloads.empty();
        c.ui.empty_state(filtered ? "当前分类没有下载记录" : "暂无下载记录", filtered ? "切换其他分类，或返回全部查看下载任务" : touch_input ? "打开歌曲菜单，选择「下载歌曲」" : "右键歌曲或点击下载按钮添加任务", list);
        if (filtered && c.ui.button("查看全部", {list.x + (list.w - 100) * 0.5f, list.y + list.h * 0.5f + 55, 100, 28}, Style().font(11))) c.model.ui.download_filter = 0;
        return;
    }
    draw_scrolled_rows(scroll, int(rows.size()), 98, [&](int index, const Rect& row) {
        const auto& entry = *rows[size_t(index)]; const auto& d = entry.second;
        const Rect action{row.right() - 76, row.y + 24, 72, touch_input ? 44.f : 28.f};
        if (touch_input && d.done && !d.publishing && !d.missing) {
            int choice = -1;
            if (c.ui.menu("更多", {"加入队列", "保存到歌单", "另存到…"}, &choice, action, Style().font(12))) {
                if (choice == 0) play_download(entry.first, true);
                if (choice == 1) save_download_playlist(entry.first);
                if (choice == 2) reveal_download(entry.first);
            }
            if (c.ui.item("", "", "", {row.x, row.y, row.w - 80, row.h}, Style().corner(9)))
                play_download(entry.first);
        } else if (touch_input && d.missing) {
            if (c.ui.button("重新定位", action, Style().font(11))) relocate_download(entry.first);
        } else if (!touch_input || !d.publishing) {
        if (c.ui.button(d.done ? (touch_input ? "另存到…" : "文件位置") : d.failed ? "重试" : "取消", action, Style().font(10.5f))) {
            if (d.done) reveal_download(entry.first); else if (d.failed) retry_download(entry.first); else cancel_download(entry.first);
        }
        }
        if (!touch_input && d.missing && c.ui.button("重新定位…", {row.x + 4, row.y + 73, 96, 21}, Style().ghost().font(10))) relocate_download(entry.first);
        if (!touch_input && d.done && !d.publishing) {
            const float by = row.y + 73;
            if (c.ui.button("播放", {row.x + 4, by, 52, 21}, Style().ghost().font(10))) { c.ui.set_focus(nullptr); play_download(entry.first); }
            if (c.ui.button("加入队列", {row.x + 62, by, 70, 21}, Style().ghost().font(10))) { c.ui.set_focus(nullptr); play_download(entry.first, true); }
            if (c.ui.button("保存歌单", {row.x + 138, by, 70, 21}, Style().ghost().font(10))) { c.ui.set_focus(nullptr); save_download_playlist(entry.first); }
            if (c.ui.item("", "", "", row, Style().corner(6))) {
                c.ui.set_focus(nullptr);
                if (row_clicks.consume_double_click("dl:" + entry.first)) play_download(entry.first);
            }
        }
        const float tw = std::max(20.0f, row.w - 100);
        c.ui.draw_text(ellipsize(c.ui, d.name, tw, 12), {row.x + 4, row.y + 9, tw, 20}, c.th.label, Style().font(12));
        const std::string status = d.publishing ? "正在保存文件与标签" : d.done ? (d.preview ? "试听片段（不作为完整离线版本）" : "已完成") : d.missing ? "文件已移动或改变" : d.cancelled ? "已取消" : d.failed ? d.err : d.queued ? "等待下载" : "正在下载 " + std::to_string(d.percent) + "%";
        c.ui.draw_text(ellipsize(c.ui, status, tw, 10.5f), {row.x + 4, row.y + 34, tw, 18}, d.failed ? c.th.red : c.th.label2, Style().font(10.5f));
        c.ui.tooltip({row.x, row.y + 30, tw, 23}, status);
        const auto stamp = [](long long value) { if (!value) return std::string("未知时间"); const auto time = static_cast<std::time_t>(value / 1000); std::tm local{};
#ifdef _WIN32
            localtime_s(&local, &time);
#else
            localtime_r(&time, &local);
#endif
            char out[32]; std::strftime(out, sizeof(out), "%m-%d %H:%M", &local); return std::string(out); };
        const auto meta = "添加 " + stamp(d.created_at) + (d.finished_at ? " · 结束 " + stamp(d.finished_at) : "") + (d.bytes ? " · " + std::to_string(d.bytes / 1024) + " KiB" : "");
        c.ui.muted_text(ellipsize(c.ui, meta, tw, 10), {row.x + 4, row.y + 53, tw, 18}, Style().font(10));
        c.ui.tooltip({row.x + 4, row.y + 53, tw, 18}, meta);
        if (!d.done && !d.failed) { c.ui.fill_rect({row.x + 4, row.y + 84, tw, 3}, c.th.fill3, 1); c.ui.fill_rect({row.x + 4, row.y + 84, tw * std::clamp(d.percent, 0, 100) / 100.0f, 3}, c.th.tint, 1); }
        c.ui.fill_rect({row.x, row.bottom() - 1, row.w, 1}, c.th.separator.scaled_alpha(0.5f));
    });
    scroll.close();
    saved_offset = c.ui.scroll_offset(list);
}
static void tab_recent(Ctx& c) {
    const float x = kSidebar + page_margin, w = c.W - x - page_margin - right_panel_width(c);
    c.ui.draw_text("最近播放", {x, short_screen ? 8.f : 24.f, w, 36}, c.th.label, Style().font(short_screen ? 20.f : 25.f).weight(700));
    if (!short_screen) c.ui.muted_text("播放至少 5 秒后记录 · 最近 200 首 · 保存在本机", {x, 70, w - 90, 26}, Style().font(11));
    if (c.ui.button("清空记录", {x + w - 84, short_screen ? 6.f : 68.f, 84, touch_input ? 42.f : 28.f}, Style().font(11))) recent_clear();
    const auto& tracks = c.model.library.recent;
    const float batch_top = short_screen ? 50.f : 108.f;
    const float batch_h = batch_toolbar(c, "recent", "recent", int(c.model.library_revision), tracks, nullptr, {x, batch_top, w, 32});
    const Rect list{x, batch_top + 4 + batch_h, w, c.bar_y - batch_top - 20 - batch_h};
    if (tracks.empty()) { c.ui.empty_state("还没有播放记录", "听过的歌曲会显示在这里", list); return; }
    auto scroll = c.ui.scroll(list, float(tracks.size()) * 64);
    scroll_keyboard_selection(c, scroll, 64);
    draw_scrolled_rows(scroll, int(tracks.size()), 64, [&](int index, const Rect& row) {
        const auto& track = tracks[size_t(index)]; capture_song_menu(c, track, row, list);
        if (touch_input || mobile) {
            const Rect more{row.right() - 44, row.y + 10, 44, 44};
            if (c.ui.icon_button("", more, Style().ghost())) open_touch_menu(c, track);
            c.ui.system_icon(SystemIcon::Menu, more.center(16, 16), c.th.label2);
        }
        const Rect cover{row.x + 8, row.y + 8, 46, 46};
        const bool play = c.ui.item("", "", "", cover, Style().ghost());
        const bool clicked = c.ui.item("", "", "", row, Style().corner(7));
        draw_row_selection(c, track, row);
        cover_art(c, track.cover_url, track.title, cover, 6);
        if (c.ui.pointer_available() && row.contains(c.ui.input().mouse.x, c.ui.input().mouse.y)) {
            c.ui.fill_rect(cover, Color(0, 0, 0, 95), 6); c.ui.system_icon(SystemIcon::Play, cover.center(18, 18), Color(255, 255, 255));
        }
        const float tx = row.x + 66, tw = std::max(20.0f, row.w - (touch_input || mobile ? 116 : 80));
        c.ui.draw_text(ellipsize(c.ui, track.title, tw, 12.5f), {tx, row.y + 10, tw, 20}, c.th.label, Style().font(12.5f));
        c.ui.draw_text(ellipsize(c.ui, track.artist + " · " + track.album, tw, 10.5f), {tx, row.y + 34, tw, 18}, c.th.label2, Style().font(10.5f));
        if (touch_input && row_selection && row_selection->selecting && (play || clicked)) select_song(c, track_uid(track));
        else if (play || ((touch_input || mobile) && clicked && (!row_selection || row_selection->ids.empty()))) { c.ui.set_focus(nullptr); recent_play(size_t(index)); }
        else if (clicked) {
            const std::string row_key = "rc:" + std::to_string(index) + ":" + track_uid(track);
            if (row_clicks.consume_double_click(row_key)) { c.ui.set_focus(nullptr); recent_play(size_t(index)); }
            else select_song(c, track_uid(track));
        }
    });
}
static void floating_lyrics_settings(Ctx& c, float x, float w, float y) {
    if (c.ui.button("返回通用设置", {x, y, 120, 28}, Style().ghost().font(11))) c.model.ui.overlay_settings = false;
    const Rect group{x, y + 62, w, 928};
    settings_group(c, "悬浮歌词", group);
    auto& settings = c.model.ui.lyric_overlay;
    const auto row = [&](int i) { return Rect{x, group.y + i * 58, w, 58}; };
    const auto label = [&](int i, const char* text) { settings_label(c, text, row(i)); if (i) settings_rule(c, group, row(i).y); };
    const auto toggle = [&](int i, const char* text, bool& field) {
        label(i, text); if (c.ui.toggle(&field, {x + w - 54, row(i).y + 18, 38, 22})) c.model.ui.config_dirty = true;
    };
    const auto slider = [&](int i, const char* text, int& field, float low, float high, const char* suffix) {
        label(i, text);
        const float length = std::min(230.0f, w * 0.42f);
        float value = float(field);
        if (c.ui.slider(&value, low, high, {x + w - length - 70, row(i).y + 20, length, 20})) {
            field = int(std::round(value)); c.model.ui.config_dirty = true;
        }
        c.ui.draw_text(std::to_string(field) + suffix, {x + w - 62, row(i).y + 19, 46, 22}, c.th.label2, Style().font(10.5f).right());
    };
    label(0, "显示悬浮歌词"); bool enabled = settings.enabled;
    if (c.ui.toggle(&enabled, {x + w - 54, row(0).y + 18, 38, 22})) set_floating_lyrics_enabled(enabled);
    label(1, "显示行数"); int lines = settings.double_line ? 1 : 0;
    if (c.ui.select({"单行", "双行"}, &lines, {x + w - 146, row(1).y + 15, 130, 28}, Style().font(11))) { settings.double_line = lines == 1; c.model.ui.config_dirty = true; }
    toggle(2, "第二行优先显示译文", settings.translation);
    slider(3, "字号", settings.font_size, 12, 64, "");
    slider(4, "窗口宽度", settings.width, 220, 1200, "");
    slider(5, "整体不透明度", settings.opacity, 10, 100, "%");
    slider(6, "背景不透明度", settings.background, 0, 90, "%");
    label(7, "停靠位置");
#ifdef _WIN32
    const char* dock = "任务栏（可拖入）";
#elif defined(AINO_DESKTOP_WAYLAND)
    const char* dock = "屏幕顶边（需桌面支持）";
#else
    const char* dock = "顶栏（可拖入）";
#endif
    if (c.ui.select({"自由悬浮", dock}, &settings.placement, {x + w - 178, row(7).y + 15, 162, 28}, Style().font(11))) c.model.ui.config_dirty = true;
    slider(8, "停靠水平偏移", settings.panel_offset, -500, 500, "");
    toggle(9, "锁定位置并穿透鼠标", settings.locked);
    label(10, "找回悬浮歌词");
    if (c.ui.button("重置位置", {x + w - 104, row(10).y + 15, 88, 28}, Style().font(11))) {
        settings.x = settings.y = -32000; settings.placement = 0; settings.locked = false; c.model.ui.config_dirty = true;
    }
    toggle(11, "始终置顶", settings.topmost);
    toggle(12, "随播放进度填色", settings.karaoke);
    const auto color_row = [&](int index, const char* title, uint32_t& rgb) {
        label(index, title);
        constexpr uint32_t palette[]{0x31b6ff, 0x52d78b, 0xffcf4a, 0xff7894, 0xc49bff, 0xf5f5f5, 0x121212};
        const float swatch = std::min(24.0f, std::max(17.0f, (w - 260) / 7));
        const float start = x + w - 120 - swatch * 7;
        for (size_t i = 0; i < 7; ++i) {
            const Rect box{start + i * swatch, row(index).y + 20, swatch - 4, 18};
            if (c.ui.color_well(Color::hex(palette[i]), box)) { rgb = palette[i]; c.model.ui.config_dirty = true; }
            if (rgb == palette[i]) c.ui.stroke_rect(box.expand(2), c.th.tint, 4, 1.5f);
        }
        static std::array<std::string, 3> hex;
        static std::array<uint32_t, 3> synced{~0u, ~0u, ~0u};
        const size_t slot = size_t(index - 13);
        if (synced[slot] != rgb) { char value[8]; std::snprintf(value, sizeof value, "%06X", unsigned(rgb)); hex[slot] = value; synced[slot] = rgb; }
        const Rect input{x + w - 108, row(index).y + 15, 92, 28};
        if (c.ui.input(&hex[slot], input, Style().font(11))) {
            const auto& value = hex[slot]; char* end = nullptr;
            const size_t prefix = !value.empty() && value.front() == '#' ? 1 : 0;
            const auto parsed = std::strtoul(value.c_str() + prefix, &end, 16);
            if (value.size() == 6 + prefix && value.find_first_not_of("0123456789abcdefABCDEF", prefix) == std::string::npos &&
                end == value.c_str() + value.size() && parsed <= 0xffffff) {
                rgb = uint32_t(parsed); synced[slot] = rgb; c.model.ui.config_dirty = true;
            }
        }
        c.ui.tooltip(input, "输入六位十六进制颜色，例如 31B6FF；支持 # 前缀");
    };
    color_row(13, "已唱颜色", settings.sung_color);
    color_row(14, "未唱颜色", settings.unsung_color);
    color_row(15, "背景颜色", settings.background_color);
#ifdef AINO_DESKTOP_WAYLAND
    const std::string hint = "桌面支持 layer-shell 时可透明置顶、锁定穿透和拖动；停靠选项将歌词放到屏幕顶边。其他桌面使用普通歌词窗口，位置与堆叠由桌面管理。填色按行时间估算。";
#else
    const std::string hint = "解锁后拖到任务栏／顶栏，松手固定；向外拖可恢复悬浮。停靠时保持置顶。填色按当前行与下一行的时间推进；普通 LRC 不含逐字时间，属于行内估算。";
#endif
    c.ui.muted_text(c.model.ui.lyric_overlay_error.empty() ? hint : c.model.ui.lyric_overlay_error,
        {x + 2, group.bottom() + 14, w - 4, 66}, Style().font(10.5f).wrap_text().top());
}

struct FloatingLyricRaster {
    std::pair<std::string, std::string> lines;
    int width = 0, height = 0, font = 0, placement = 0;
    float scale = 0;
    bool double_line = false;
    std::array<float, 2> left{}, text_width{};
    std::vector<uint8_t> mask, shadow;
};
static FloatingLyricRaster floating_raster;
static void clear_floating_lyric_cache() { if (!floating_raster.mask.empty()) floating_raster = {}; }
// 字形和描边遮罩只在文字 / 布局变化时生成，播放推进仅给既有遮罩着色。
static void paint_floating_lyrics(aino::detail::TextRenderer& text, const platform::LyricOverlaySettings& settings,
    const std::pair<std::string, std::string>& lines, const platform::LyricOverlayProgress& progress,
    uint8_t* pixels, int width, int height, float scale, void* dc) {
    auto& raster = floating_raster;
    const bool rebuild = raster.mask.empty() || raster.lines != lines || raster.width != width || raster.height != height ||
        raster.font != settings.font_size || raster.placement != settings.placement || raster.double_line != settings.double_line || std::abs(raster.scale - scale) > 0.01f;
    aino::detail::Canvas canvas; canvas.px = pixels; canvas.w = width; canvas.h = height; canvas.stride = width * 4; canvas.platform_dc = dc;
    const int rows = settings.double_line ? 2 : 1;
    const float pad = settings.placement ? 1.0f : 6 * scale;
    const float row_h = (height - pad * 2) / rows;
    if (rebuild) {
        std::memset(pixels, 0, size_t(width) * height * 4);
        for (int i = 0; i < rows; ++i) {
            std::string value = i == 0 ? lines.first : lines.second;
            float size = std::min(settings.font_size * scale * (i ? 0.85f : 1.0f), row_h * 0.78f);
            float line_h = text.line_height(size, 600);
            if (line_h > row_h) { size *= row_h / line_h; line_h = text.line_height(size, 600); }
            const float available = std::max(1.0f, width - 20 * scale);
            if (text.measure(value, size, 600) > available) {
                size_t lo = 0, hi = value.size();
                while (lo < hi) {
                    const size_t mid = (lo + hi + 1) / 2;
                    size_t end = mid; while (end && end < value.size() && (static_cast<unsigned char>(value[end]) & 0xc0) == 0x80) --end;
                    if (text.measure(value.substr(0, end) + "…", size, 600) <= available) lo = mid; else hi = mid - 1;
                }
                while (lo && lo < value.size() && (static_cast<unsigned char>(value[lo]) & 0xc0) == 0x80) --lo;
                value = value.substr(0, lo) + "…";
            }
            const float measured = text.measure(value, size, 600);
            const float y = pad + i * row_h + (row_h - line_h) * 0.5f;
            raster.left[size_t(i)] = (width - measured) * 0.5f;
            raster.text_width[size_t(i)] = measured;
            // 透明歌词位图不能使用 ClearType 彩色子像素；alpha 254 让 Windows
            // DirectWrite 走灰度覆盖率，随后按最大通道提取遮罩。
            text.draw(canvas, value, raster.left[size_t(i)], y, size, 600,
                Color(255, 255, 255, 254), {0, pad + i * row_h, float(width), row_h});
        }
#ifdef _WIN32
        GdiFlush(); // GDI 完成文字写入后才读取覆盖率。
#endif
        raster.mask.resize(size_t(width) * height); raster.shadow.resize(raster.mask.size());
        for (size_t i = 0; i < raster.mask.size(); ++i) raster.mask[i] = std::max({pixels[i * 4], pixels[i * 4 + 1], pixels[i * 4 + 2]});
        for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
            int shadow = 0;
            for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx)
                if (x + dx >= 0 && x + dx < width && y + dy >= 0 && y + dy < height) shadow = std::max(shadow, int(raster.mask[size_t(y + dy) * width + x + dx]));
            raster.shadow[size_t(y) * width + x] = uint8_t(shadow / 2);
        }
        raster.lines = lines; raster.width = width; raster.height = height; raster.font = settings.font_size;
        raster.placement = settings.placement; raster.double_line = settings.double_line; raster.scale = scale;
    }
    const int background = std::max(settings.locked ? 0 : 2, settings.background * 255 / 100);
    const int radius = std::min(int(7 * scale), height / 2);
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        const size_t i = size_t(y) * width + x;
        const int cx = x < radius ? radius - x : x >= width - radius ? x - (width - radius - 1) : 0;
        const int cy = y < radius ? radius - y : y >= height - radius ? y - (height - radius - 1) : 0;
        const int bg = cx * cx + cy * cy > radius * radius ? 0 : background;
        const int coverage = raster.mask[i];
        const int under = std::max(bg, int(raster.shadow[i]));
        const int alpha = coverage + under * (255 - coverage) / 255;
        const size_t line = rows == 2 && y >= height / 2 ? 1 : 0;
        const float fraction = line ? progress.second : progress.first;
        const bool sung = settings.karaoke && fraction >= 0 && x < raster.left[line] + raster.text_width[line] * fraction;
        const auto color = sung ? settings.sung_color : settings.unsung_color;
        // 色彩保持预乘 alpha；覆盖率与 RGB 分开，黑色文字同样具有完整字形。
        for (int channel = 0; channel < 3; ++channel) {
            const int shift = channel * 8;
            const int text_value = int(color >> shift & 255);
            const int bg_value = int(settings.background_color >> shift & 255);
            pixels[i * 4 + size_t(channel)] = uint8_t((text_value * coverage + bg_value * bg * (255 - coverage) / 255) / 255);
        }
        pixels[i * 4 + 3] = uint8_t(alpha);
    }
}

static void audio_effects_settings(Ctx& c, float x, float w, float y) {
    if (c.ui.button("返回播放设置", {x, y, 110, 28}, Style().ghost().font(11))) c.model.ui.audio_effects_open = false;
    auto settings = c.model.ui.equalizer;
    c.ui.draw_text("均衡器", {x, y + 52, w - 70, 26}, c.th.label, Style().font(17).weight(600));
    bool changed = c.ui.toggle(&settings.enabled, {x + w - 42, y + 54, 38, 22});
    const std::array<std::array<int, 10>, 5> presets{{{}, {}, {5, 4, 3, 1, 0, 0, 0, 0, 0, 0}, {-2, -1, 0, 2, 3, 3, 2, 0, -1, -2}, {0, 0, 0, 0, -1, -1, -2, -3, -4, -4}}};
    int preset = 0;
    for (int i = 1; i < int(presets.size()); ++i)
        if (settings.preamp_db == 0 && settings.gains_db == presets[size_t(i)]) { preset = i; break; }
    if (c.ui.select({"自定义", "平直", "低音增强", "人声", "柔和"}, &preset, {x, y + 98, 150, 30}, Style().font(11))) {
        if (preset) { settings.gains_db = presets[size_t(preset)]; settings.preamp_db = 0; changed = true; }
    }
    if (c.ui.button("重置", {x + w - 70, y + 98, 70, 30}, Style().font(11))) {
        settings.gains_db.fill(0); settings.preamp_db = 0; preset = 1; changed = true;
    }
    constexpr const char* labels[]{"31 Hz", "63 Hz", "125 Hz", "250 Hz", "500 Hz", "1 kHz", "2 kHz", "4 kHz", "8 kHz", "16 kHz", "前级"};
    static std::array<SeekBar, 11> sliders;
    for (size_t i = 0; i < sliders.size(); ++i) {
        int& gain = i < 10 ? settings.gains_db[i] : settings.preamp_db;
        const float row_y = y + 150 + float(i) * 43;
        c.ui.draw_text(labels[i], {x + 2, row_y, 66, 28}, c.th.label2, Style().font(11));
        float value = 0;
        if (seek_bar(c, float(gain + 12), 24, {x + 80, row_y + 4, w - 152, 20}, &sliders[i], &value)) {
            gain = std::clamp(int(std::round(value)) - 12, -12, 12); changed = true; preset = 0;
        }
        const auto label = (gain > 0 ? "+" : "") + std::to_string(gain) + " dB";
        c.ui.draw_text(label, {x + w - 68, row_y, 66, 28}, c.th.label2, Style().font(11).right());
    }
    if (changed) set_equalizer(settings);
    c.ui.muted_text("自动预留提升频段所需的音量余量，减少失真。均衡器默认关闭，设置保存在本机。", {x + 2, y + 638, w - 4, 48}, Style().font(11).wrap_text().top());
}
static float shortcuts_content_height(float w) { return w < 500 ? 1230.0f : 790.0f; }
static void shortcuts_settings(Ctx& c, const Rect& area) {
    auto& state = c.model.ui;
    const bool compact = area.w < 500;
    const float info_h = compact ? 116.0f : 78.0f;
    c.ui.draw_text("快速查找：Ctrl+K · 跳转搜索：" + fg_shortcut_label(state.fg_shortcuts, 7) + " · 筛选：Ctrl+F · 打开：Ctrl+O · 撤销：Ctrl+Z\n"
                   "列表：单击选中，双击或 Enter 直接播放，↑↓/Home/End 移动，Shift 连选，Ctrl+A 全选，Delete 移除，Esc 取消。\n"
                   "输入框内保留系统文字编辑与输入法快捷键，搜索框按 Enter 直接搜索。",
                   {area.x, area.y, area.w - 16, info_h}, c.th.label2, Style().font(11).wrap_text().top());

    const float row_h = compact ? 72.0f : 40.0f;
    bool changed = false;

    // ---- 前台快捷键（应用内） ----
    const float fg_head_y = area.y + info_h + 10;
    changed |= c.ui.checkbox(&state.fg_shortcuts.enabled, "启用前台快捷键（应用内生效）",
                             {area.x, fg_head_y, std::max(120.0f, area.w - 130), 28}, Style().font(12));
    if (c.ui.button("恢复默认", {area.right() - 112, fg_head_y, 96, 28}, Style().ghost().font(11))) {
        state.fg_shortcuts = {};
        changed = true;
    }
    const char* fg_actions[8] = {"播放 / 暂停", "上一首", "下一首", "音量增加", "音量减小", "快退 5 秒", "快进 5 秒", "快速搜索"};
    const float fg_rows_y = fg_head_y + 38;
    for (int i = 0; i < 8; ++i) {
        const float y = fg_rows_y + float(i) * row_h;
        c.ui.draw_text(fg_actions[i], {area.x, y, 106, 28}, c.th.label, Style().font(11));
        const float controls_x = compact ? area.x : area.x + 110;
        const float controls_y = y + (compact ? 28 : 0);
        const float controls_w = area.right() - controls_x - 16;
        const float modifier_w = (controls_w - 10) * 0.48f;
        changed |= c.ui.combobox(fg_shortcut_modifiers(), &state.fg_shortcuts.modifiers[size_t(i)],
                                 {controls_x, controls_y, modifier_w, 28}, Style().font(11));
        changed |= c.ui.combobox(fg_shortcut_keys(), &state.fg_shortcuts.keys[size_t(i)],
                                 {controls_x + modifier_w + 10, controls_y, controls_w - modifier_w - 10, 28}, Style().font(11));
    }
    bool fg_conflict = false;
    const int fg_disabled_key = int(fg_shortcut_keys().size()) - 1;
    if (state.fg_shortcuts.enabled) {
        for (int i = 0; i < 8 && !fg_conflict; ++i) {
            if (state.fg_shortcuts.keys[size_t(i)] == fg_disabled_key) continue;
            for (int j = i + 1; j < 8; ++j) {
                if (state.fg_shortcuts.keys[size_t(j)] == fg_disabled_key) continue;
                if (state.fg_shortcuts.keys[size_t(i)] == state.fg_shortcuts.keys[size_t(j)] &&
                    state.fg_shortcuts.modifiers[size_t(i)] == state.fg_shortcuts.modifiers[size_t(j)]) {
                    fg_conflict = true;
                    break;
                }
            }
        }
    }
    const float fg_note_y = fg_rows_y + 8 * row_h + 4;
    c.ui.draw_text(fg_conflict ? "提示：部分前台快捷键组合重复，可能只有前一项生效。"
                               : "带修饰键的「快速搜索」（如 Ctrl+S）在任意页面均可直接跳转并聚焦搜索框。",
                   {area.x, fg_note_y, area.w - 16, 22}, fg_conflict ? c.th.red : c.th.label3, Style().font(10.5f));

    const float sep_y = fg_note_y + 30;
    c.ui.fill_rect({area.x, sep_y, area.w - 16, 1}, c.th.separator);

    // ---- 全局快捷键（后台生效） ----
    const float global_head_y = sep_y + 14;
    changed |= c.ui.checkbox(&state.shortcuts.enabled, "启用全局快捷键（后台生效）",
                             {area.x, global_head_y, std::max(120.0f, area.w - 130), 28}, Style().font(12));
#ifdef AINO_DESKTOP_WAYLAND
    c.ui.tooltip(
        {area.x, global_head_y, std::max(120.0f, area.w - 130), 28},
        "由桌面 Portal 授权和分配快捷键；实际组合键以桌面确认结果为准。不支持该 Portal 时仍可使用系统媒体控制。");
#endif
    if (c.ui.button("恢复默认", {area.right() - 112, global_head_y, 96, 28}, Style().ghost().font(11))) {
        state.shortcuts = {};
        changed = true;
    }
    const char* actions[] = {"播放 / 暂停", "上一首", "下一首", "悬浮歌词"};
    const float rows_y = global_head_y + 38;
    for (int i = 0; i < 4; ++i) {
        const float y = rows_y + float(i) * row_h;
        c.ui.draw_text(actions[i], {area.x, y, 106, 28}, c.th.label, Style().font(11));
        const float controls_x = compact ? area.x : area.x + 110;
        const float controls_y = y + (compact ? 28 : 0);
        const float controls_w = area.right() - controls_x - 16;
        const float modifier_w = (controls_w - 10) * 0.6f;
        changed |= c.ui.combobox(platform::shortcut_modifiers(), &state.shortcuts.modifiers[size_t(i)], {controls_x, controls_y, modifier_w, 28}, Style().font(11));
        changed |= c.ui.combobox(platform::shortcut_keys(), &state.shortcuts.keys[size_t(i)], {controls_x + modifier_w + 10, controls_y, controls_w - modifier_w - 10, 28}, Style().font(11));
    }
    if (changed) { state.config_dirty = true; state.shortcut_error.clear(); }
    const float detail_y = rows_y + 4 * row_h + 8;
    const auto detail = !state.shortcut_error.empty() ? state.shortcut_error : !state.shortcut_status.empty() ? state.shortcut_status :
        "若组合键被占用会在这里提示。Wayland 需要桌面 Portal 授权，实际组合键以桌面确认结果为准。";
    c.ui.draw_text(detail, {area.x, detail_y, area.w - 16, compact ? 96.0f : 60.0f}, state.shortcut_error.empty() ? c.th.label2 : c.th.red, Style().font(11).wrap_text().top());
}
static void tab_settings(Ctx& c) {
    const float available = c.W - kSidebar - right_panel_width(c);
    // 内容在视口内留出焦点环的空间，首行按钮与左右边缘控件都不能贴着裁剪边界。
    constexpr float focus_padding = 4.0f;
    const float w = std::min(680.0f, available - page_margin * 2) - 2 * focus_padding;
    const float x = kSidebar + (available - w) * 0.5f;
    if (!short_screen) c.ui.draw_text("设置", {x, 26, w, 34}, c.th.label, Style().font(25).weight(700));
    auto& selected = c.model.ui.settings_tab;
    std::vector<std::string> categories{"通用", "账号", "播放", "下载", "数据", "关于"};
    if (!touch_input) categories.emplace_back("快捷键");
    selected = std::clamp(selected, 0, int(categories.size()) - 1);
    const Rect tabs{x, short_screen ? 6.f : 78.f, w, touch_input ? 42.f : 32.f};
    const bool changed = w < 540
        ? c.ui.select(categories, &selected, tabs, Style().font(11.5f))
        : c.ui.segmented(categories, &selected, tabs, Style().font(11.5f));
    if (changed) {
        c.model.ui.update_settings = c.model.ui.overlay_settings = c.model.ui.audio_effects_open = false;
        if (selected == 4) list_backups();
    }
    const float content_height = selected == 6 ? shortcuts_content_height(w) : selected == 4 ? 1560.0f : selected == 5 ? 510.0f : selected == 3 ? 500.0f : selected == 2 ? (c.model.ui.audio_effects_open ? 720.0f : 1210.0f) : selected == 1 ? 360.0f : c.model.ui.overlay_settings ? 1090.0f : c.model.ui.update_settings ? 454.0f + update_notes(c, x, w, 0, false) : touch_input ? 410.0f : 814.0f;
    const float settings_top = short_screen ? 58.f : 132.f;
    const Rect viewport{x - focus_padding, settings_top, w + 2 * focus_padding, c.bar_y - settings_top - 16};
    const int page = selected == 0 ? (c.model.ui.overlay_settings ? 10 : c.model.ui.update_settings ? 11 : 0)
        : selected == 2 && c.model.ui.audio_effects_open ? 12 : selected;
    static int previous_page = -1;
    static ListGeometry geometry;
    static float saved_offset = 0;
    const bool resized = geometry.changed(viewport);
    auto scroll = c.ui.scroll(viewport, content_height + 2 * focus_padding);
    if (changed || page != previous_page) { scroll.to(0); c.ui.set_focus(nullptr); }
    else if (resized) scroll.to(saved_offset);
    previous_page = page;
    saved_offset = scroll.offset;
    const auto draw_page = [&] {
        const float y = viewport.y + focus_padding - scroll.offset;
        if (selected == 6) { shortcuts_settings(c, {x, y, w, content_height}); return; }
        if (selected == 4) { storage_settings(c, x, w, y); return; }
        if (selected == 5) { about_settings(c, x, w, y); return; }
        if (selected == 1) {
            const Rect group{x, y + 28, w, touch_input ? 278.f : 188.f};
            settings_group(c, "音乐账户", group);
            for (int i = 0; i < 2; ++i) {
                account_card(c, i, {x, group.y + i * 92, w, 92});
                if (i < 1) settings_rule(c, group, group.y + (i + 1) * 92);
            }
            if (touch_input) {
                const float sy = group.y + 184;
                settings_rule(c, group, sy);
                c.ui.draw_text("汽水音乐", {x + 16, sy + 13, w - 116, 22}, c.th.label, Style().font(13).weight(600));
                c.ui.muted_text("当前音源不支持账号登录，可直接搜索歌曲。", {x + 16, sy + 38, w - 122, 42},
                                Style().font(11).wrap_text());
                if (c.ui.button("去发现", {group.right() - 92, sy + 24, 76, 44}, Style().font(12))) {
                    c.model.ui.tab = 1;
                    c.model.ui.disc_site = music::discovery_site(int(music::Source::Qishui));
                    c.model.ui.config_dirty = true;
                    disc_refresh(c.model.ui.disc_site);
                }
            } else c.ui.muted_text("在系统默认浏览器中完成官网登录。", {x + 2, group.bottom() + 14, w - 4, 20}, Style().font(11));
            return;
        }
        if (selected == 3) {
            const Rect directory{x, y + 28, w, 104};
            settings_group(c, "存储位置", directory);
            settings_label(c, "下载目录", {x, directory.y + 4, w, 36});
            if (touch_input) c.ui.muted_text("保存在应用内，可从下载管理另存到系统目录", {x + 16, directory.y + 48, w - 32, 38}, Style().font(11).wrap_text());
            else if (c.ui.input(&c.model.ui.download_dir, {x + 16, directory.y + 48, w - 32, 32}, Style().hint(default_download_dir()).font(11))) c.model.ui.config_dirty = true;
            const Rect metadata{x, y + 180, w, 124};
            settings_group(c, "写入音乐文件", metadata);
            settings_label(c, "内嵌封面", {x, metadata.y, w, 62});
            if (c.ui.toggle(&c.model.ui.settings.embed_cover, {x + w - 54, metadata.y + 20, 38, 22})) c.model.ui.config_dirty = true;
            settings_rule(c, metadata, metadata.y + 62);
            settings_label(c, "内嵌歌词", {x, metadata.y + 62, w, 62});
            if (c.ui.toggle(&c.model.ui.settings.embed_lyrics, {x + w - 54, metadata.y + 82, 38, 22})) c.model.ui.config_dirty = true;
            const float target_y = metadata.bottom() + 40;
            c.ui.draw_text("下载完成后保存到", {x, target_y, 150, 28}, c.th.label, Style().font(12));
            std::vector<std::string> names{"不自动保存", "已下载音乐"}, keys{"", "downloads"};
            for (const auto& playlist : c.model.library.playlists)
                if (playlist.key != "favorites" && playlist.key != "downloads" && playlist.local_folder.empty() && !playlist.online()) { names.push_back(playlist.name); keys.push_back(playlist.key); }
            int target = 0;
            for (size_t i = 0; i < keys.size(); ++i) if (keys[i] == c.model.ui.download_playlist_key) target = int(i);
            if (c.ui.select(names, &target, {x + w - 200, target_y, 184, 28}, Style().font(11))) { c.model.ui.download_playlist_key = keys[size_t(target)]; c.model.ui.config_dirty = true; }
            if (c.ui.toggle(&c.model.ui.prefer_downloaded, {x + w - 54, target_y + 58, 38, 22})) c.model.ui.config_dirty = true;
            c.ui.draw_text("在线播放优先使用已下载的完整文件", {x + 16, target_y + 54, w - 82, 30}, c.th.label, Style().font(11));
            return;
        }
        if (selected == 2) {
            if (c.model.ui.audio_effects_open) { audio_effects_settings(c, x, w, y); return; }
            const Rect group{x, y + 28, w, 320};
            settings_group(c, "播放", group);
            const bool compact = w < 450;
            settings_label(c, "音质", {x, group.y, w, 64});
            const Rect qrect{x + w - 196, group.y + 18, 180, 28};
            if (c.ui.segmented({"128k", "320k", "无损"}, &c.model.ui.settings.quality, qrect, Style().font(11))) c.model.ui.config_dirty = true;
            c.ui.tooltip(qrect, "取流档位：128k / 320k / 无损。自带接口与第三方音源都按这一档去要链接。");
            settings_rule(c, group, group.y + 64);
            settings_label(c, "音量", {x, group.y + 64, w, 64});
            const float slider_w = compact ? 140.0f : 200.0f;
            static SeekBar volume;
            float value = 0;
            if (seek_bar(c, c.model.ui.volume, 100, {x + w - slider_w - 56, group.y + 86, slider_w, 20}, &volume, &value, 6.0f, true)) set_volume(value);
            c.ui.draw_text(std::to_string(int(c.model.ui.volume)), {x + w - 46, group.y + 64, 30, 64}, c.th.label2, Style().font(11).right());
            settings_rule(c, group, group.y + 128);
            settings_label(c, "播放模式", {x, group.y + 128, w, 64});
            int mode = int(c.model.ui.play_mode);
            if (c.ui.select({"顺序播放", "随机播放", "列表循环", "单曲循环"}, &mode, {x + w - 130, group.y + 146, 114, 28}, Style().font(11))) set_play_mode(PlayMode(mode));
            settings_rule(c, group, group.y + 192);
            settings_label(c, "无缝播放", {x, group.y + 192, w, 64});
            bool gapless = c.model.ui.gapless;
            if (c.ui.toggle(&gapless, {x + w - 54, group.y + 213, 38, 22})) set_gapless(gapless);
            c.ui.tooltip({x, group.y + 192, w - 64, 64}, "下一曲准备好后连续衔接；预加载未完成时正常切歌。");
            settings_rule(c, group, group.y + 256);
            settings_label(c, "响度均衡", {x, group.y + 256, w, 64});
            bool normalize = c.model.ui.normalize_volume;
            if (c.ui.toggle(&normalize, {x + w - 54, group.y + 277, 38, 22})) set_normalization(normalize);
            c.ui.tooltip({x, group.y + 256, w - 64, 64}, "实时平滑音量差异并限制峰值，最多提升 6 dB。默认关闭，不修改音乐文件。");
            if (c.ui.button("均衡器", {x, group.bottom() + 18, 130, 30}, Style().font(11))) c.model.ui.audio_effects_open = true;
            const float dy = group.bottom() + 70;
            c.ui.draw_text("输出设备", {x + 2, dy, w - 110, 24}, c.th.label2, Style().font(12).weight(600));
            Style refresh_style = Style().font(11); refresh_style.disabled = c.model.ui.device_loading;
            if (c.ui.button(c.model.ui.device_loading ? "读取中…" : "刷新设备", {x + w - 100, dy, 98, 26}, refresh_style)) refresh_output_devices();
            std::vector<std::string> names{"跟随系统默认"}, ids{""}; int device = 0;
            for (const auto& entry : c.model.ui.output_devices) { ids.push_back(entry.id); names.push_back(entry.name + (entry.is_default ? "（默认）" : "")); if (entry.id == c.model.ui.output_device) device = int(ids.size()) - 1; }
            if (!c.model.ui.output_device.empty() && device == 0) { ids.push_back(c.model.ui.output_device); names.push_back("已保存的设备（请刷新确认）"); device = int(ids.size()) - 1; }
            if (c.ui.select(names, &device, {x, dy + 40, w, 30}, Style().font(11))) select_output_device(ids[size_t(device)]);
            c.ui.muted_text(c.model.ui.device_error.empty() ? "切换时保留播放位置与暂停状态；设备不可用时回退默认输出。" : c.model.ui.device_error, {x, dy + 80, w, 36}, Style().font(10.5f).wrap_text().top());
            c.ui.draw_text("音频解码", {x + 2, dy + 126, w - 4, 20}, c.th.label2, Style().font(11.5f).weight(600));
            c.ui.muted_text(audio::decoder_info(), {x + 2, dy + 152, w - 4, 36}, Style().font(10.5f).wrap_text().top());
            if (c.ui.button("播放诊断", {x, dy + 210, 94, 30}, Style().font(11))) error_details = {true, "播放诊断", playback_diagnostics()};
            c.ui.muted_text("查看播放阶段和缓冲情况，可复制用于反馈。报告不含链接、Cookie 或本地路径。", {x + 110, dy + 210, w - 110, 40}, Style().font(10.5f).wrap_text().top());
            const Rect font_group{x, y + 700, w, 62};
            settings_group(c, "界面字号", font_group);
            settings_label(c, "字号", {x, font_group.y, w, 62});
            int font_level = c.model.ui.ui_font_percent >= 123 ? 2 : c.model.ui.ui_font_percent >= 108 ? 1 : 0;
            if (c.ui.segmented({"标准", "较大", "特大"}, &font_level, {x + w - 196, font_group.y + 18, 180, 28}, Style().font(11))) {
                c.model.ui.ui_font_percent = font_level == 2 ? 130 : font_level == 1 ? 115 : 100;
                c.model.ui.config_dirty = true;
                c.ui.request_animation_frame();
            }
            c.ui.tooltip({x, font_group.y, w - 64, 62}, "只放大界面文字，不改变窗口布局；对高分屏或小尺寸屏幕更易读。");
            const Rect behavior{x, y + 792, w, 372};
            settings_group(c, "播放行为", behavior);
            bool* fields[]{&c.model.ui.smooth_playback, &c.model.ui.sleep_fade, &c.model.ui.pause_on_disconnect, &c.model.ui.pause_on_suspend, &c.model.ui.resume_after_suspend};
            const char* labels[]{"播放 / 暂停短淡入淡出（100 毫秒）", "定时停止前 5 秒淡出", "耳机断开或输出变化时暂停", "系统休眠时暂停", "唤醒后恢复此前的播放"};
            for (int i = 0; i < (touch_input ? 3 : 5); ++i) {
                const float top = behavior.y + i * 62;
                settings_label(c, labels[i], {x, top, w - 60, 62});
                if (c.ui.toggle(fields[i], {x + w - 54, top + 20, 38, 22})) c.model.ui.config_dirty = true;
                settings_rule(c, behavior, top + 62);
            }
            if (!touch_input && c.ui.button("快捷键设置", {x + 16, behavior.y + 326, 118, 28}, Style().font(11))) selected = 6;
            return;
        }
        if (c.model.ui.overlay_settings) { floating_lyrics_settings(c, x, w, y); return; }
        if (c.model.ui.update_settings) { update_settings(c, x, w, y); return; }
        const Rect appearance{x, y + 28, w, 124};
        settings_group(c, "外观", appearance);
        settings_label(c, "深色外观", {x, appearance.y, w, 62});
        if (c.ui.toggle(&c.model.ui.dark, {x + w - 54, appearance.y + 20, 38, 22})) c.model.ui.config_dirty = true;
        settings_rule(c, appearance, appearance.y + 62);
        if (touch_input) {
            settings_label(c, "播放时显示歌词", {x, appearance.y + 62, w, 62});
            if (c.ui.button("打开", {x + w - 90, appearance.y + 76, 74, 34}, Style().font(12))) {
                c.model.ui.lyrics_open = true;
                c.model.ui.queue_open = false;
                request_current_lyrics();
            }
        } else {
        settings_label(c, "悬浮歌词", {x, appearance.y + 62, w, 62});
        if (c.ui.button("配置", {x + w - 124, appearance.y + 79, 54, 28}, Style().ghost().font(11))) c.model.ui.overlay_settings = true;
        bool overlay = c.model.ui.lyric_overlay.enabled;
        if (c.ui.toggle(&overlay, {x + w - 54, appearance.y + 82, 38, 22})) set_floating_lyrics_enabled(overlay);
        }
        const Rect version{x, y + 200, w, 72};
        settings_group(c, "软件更新", version);
        c.ui.draw_text("Aino Player", {x + 16, version.y + 13, w - 140, 20}, c.th.label, Style().font(12));
        c.ui.muted_text(std::string("版本 ") + kVersion, {x + 16, version.y + 38, w - 140, 18}, Style().font(11));
        if (c.ui.button(c.model.update.status == UpdateStatus::Available ? "发现新版" : "检查更新", {x + w - 104, version.y + 22, 88, 28}, Style().font(11))) c.model.ui.update_settings = true;
        c.ui.muted_text("启动时自动检查新版本。", {x + 2, version.bottom() + 14, w - 4, 20}, Style().font(10.5f));
        if (touch_input) {
            c.ui.muted_text("播放时可从锁屏和系统通知控制歌曲。返回首页后再按返回键可继续后台播放。",
                {x + 2, version.bottom() + 56, w - 4, 70}, Style().font(12).wrap_text());
            return;
        }
        const Rect desktop{x, version.bottom() + 70, w, 124};
        settings_group(c, "后台播放", desktop);
        settings_label(c, "显示系统托盘", {x, desktop.y, w, 62});
        if (c.ui.toggle(&c.model.ui.tray_enabled, {x + w - 54, desktop.y + 20, 38, 22})) c.model.ui.config_dirty = true;
        settings_rule(c, desktop, desktop.y + 62);
        settings_label(c, "关闭窗口时", {x, desktop.y + 62, w, 62});
        if (c.ui.select({"每次询问", "最小化到托盘", "直接退出"}, &c.model.ui.close_behavior, {x + w - 178, desktop.y + 79, 162, 28}, Style().font(11))) c.model.ui.config_dirty = true;
        c.ui.muted_text(std::string(c.model.ui.media_available ? "系统媒体控制已连接。" : "系统媒体控制暂不可用。") + (c.model.ui.tray_available ? "托盘已就绪。" : "托盘不可用时，最小化到托盘会先询问。"), {x + 2, desktop.bottom() + 14, w - 4, 42}, Style().font(10.5f).wrap_text());
        const Rect local{x, desktop.bottom() + 102, w, 62};
        settings_group(c, "本地播放", local);
        settings_label(c, "默认音乐播放器", local);
        Style association = Style().font(11); association.disabled = c.model.ui.setting_default_player;
        if (c.ui.button(c.model.ui.setting_default_player ? "处理中…" : "设置默认", {x + w - 104, local.y + 17, 88, 28}, association)) configure_default_player();
#ifdef _WIN32
        const char* local_hint = "在系统设置中选择 Aino Player，完成音乐文件关联。Ctrl+O 或拖入文件即可播放。";
#else
        const char* local_hint = "为当前用户关联支持的音频文件。Ctrl+O 或拖入文件、文件夹即可播放。";
#endif
        c.ui.muted_text(local_hint, {x + 2, local.bottom() + 12, w - 4, 42}, Style().font(10.5f).wrap_text().top());
    };
    draw_page();
    scroll.close();
    saved_offset = c.ui.scroll_offset(viewport);
}


static void draw_lyric_icon(aino::Ui& ui, const aino::Rect& box, const aino::Color& col) {
    const float h = 2.0f;
    const float gaps[3] = {1.0f, 0.78f, 0.55f};
    for (int i = 0; i < 3; ++i) {
        const float w = box.w * gaps[i];
        ui.fill_rect({box.x, box.y + float(i) * (h + 3.5f), w, h}, col, h * 0.5f);
    }
}

static SystemIcon play_mode_icon(PlayMode mode) {
    switch (mode) {
        case PlayMode::Shuffle: return SystemIcon::Shuffle;
        case PlayMode::RepeatAll: return SystemIcon::RepeatAll;
        case PlayMode::RepeatOne: return SystemIcon::RepeatOne;
        default: return SystemIcon::List;
    }
}

static std::string sleep_timer_status(const UiState& state) {
    if (state.sleep_after_track) return "当前歌曲结束后停止";
    if (state.sleep_deadline) return "剩余 " + fmt_time(static_cast<long long>(state.sleep_remaining_seconds) * 1000);
    return "未启用";
}

static void playback_options(Ctx& c, const Rect& mode, const Rect& timer) {
    auto* state = &c.model.ui;
    const Style trigger = Style().ghost().font(12).indicator(false);
    MenuOptions modes; modes.selected = int(state->play_mode);
    int picked = -1;
    if (c.ui.menu("", {"顺序播放", "随机播放", "列表循环", "单曲循环"}, &picked, mode, trigger, modes))
        set_play_mode(PlayMode(picked));
    const bool timed = state->sleep_after_track || state->sleep_deadline;
    MenuOptions timers; timers.disabled = timed ? std::vector<int>{0} : std::vector<int>{0, 8};
    if (state->sleep_after_track) timers.selected = 6;
    picked = -1;
    if (c.ui.menu("", {"睡眠定时 · " + sleep_timer_status(*state), "", "15 分钟后停止", "30 分钟后停止",
            "60 分钟后停止", "90 分钟后停止", "播完当前歌曲", "", "取消定时"}, &picked, timer, trigger, timers)) {
        constexpr int minutes[] = {15, 30, 60, 90};
        if (picked >= 2 && picked <= 5) set_sleep_timer(minutes[picked - 2]);
        else if (picked == 6) set_sleep_timer(0, true);
        else if (picked == 8) set_sleep_timer(0);
    }
    c.ui.system_icon(play_mode_icon(state->play_mode), mode.center(20, 20),
        state->play_mode == PlayMode::Sequential ? c.th.label2 : c.th.tint);
    c.ui.system_icon(SystemIcon::Timer, timer.center(20, 20), timed ? c.th.tint : c.th.label2);
    c.ui.tooltip(mode, std::string("播放模式：") + play_mode_name(state->play_mode));
    c.ui.tooltip(timer, "睡眠定时：" + sleep_timer_status(*state));
}

// ---------- 移动端底部导航 / 播放条 ----------
// 底部导航：4 个常用入口 + 更多菜单，窄屏下均分宽度，图标在上文字在下。
static void mobile_nav(Ctx& c) {
    const float y = landscape ? 0 : c.H - kNavHeight;
    const float w = landscape ? kSidebar : c.W;
    const float h = landscape ? c.H : kNavHeight;
    const float step = std::min(84.f, h / 5);
    const float origin = (h - 5 * step) / 2;
    c.ui.fill_rect({0, y, w, h}, c.th.sidebar_bg);
    c.ui.fill_rect(landscape ? Rect{w - 1, 0, 1, h} : Rect{0, y, w, 1}, c.th.separator);
    const int tabs[] = {1, 0, 3, 4, 5};
    const char* labels[] = {"发现", "搜索", "歌单", "音源", "更多"};
    const SystemIcon icons[] = {SystemIcon::Star, SystemIcon::Search, SystemIcon::People,
        SystemIcon::Network, SystemIcon::Menu};
    for (int i = 0; i < 5; ++i) {
        const Rect box = landscape ? Rect{0, origin + step * i, w, step} : Rect{w * i / 5, y, w / 5, h};
        const bool active = c.model.ui.tab == tabs[i] || (i == 4 && c.model.ui.tab >= 5);
        int target = tabs[i];
        bool clicked;
        if (i == 4) {
            int choice = -1;
            clicked = c.ui.menu("", {"最近播放", "下载管理", "通知", "设置"}, &choice, box,
                                Style().ghost().indicator(false).font(13));
            if (clicked && choice >= 0 && choice < 4) target = std::array<int, 4>{7, 6, -1, 5}[size_t(choice)];
        } else clicked = c.ui.item("", "", "", box, Style().corner(8));
        if (active) c.ui.fill_rect({box.cx() - 23, box.cy() - 23, 46, 28}, c.th.tint.scaled_alpha(0.15f), 14);
        const auto color = active ? c.th.tint : c.th.label2;
        c.ui.system_icon(icons[i], {box.cx() - 10, box.cy() - 19, 20, 20}, color);
        c.ui.draw_text(labels[i], {box.x, box.cy() + 4, box.w, 16}, color, Style().font(11).weight(active ? 650 : 400).center());
        if (!clicked) continue;
        c.ui.set_focus(nullptr);
        if (target < 0) { c.model.ui.notifications_open = true; continue; }
        if (target == 3 && c.model.ui.tab == 3 && c.model.playlist.open) playlist_home();
        if (!split_panel) c.model.ui.queue_open = c.model.ui.lyrics_open = false;
        c.model.ui.tab = target;
    }
}

// 横屏在播放键和工具之间放进度条，紧凑横屏将进度放在歌名下方。
static void player_bar_mobile(Ctx& c) {
    const float y = c.bar_y;
    if (landscape) {
        c.ui.fill_rect({kSidebar, y, c.W - kSidebar, kBarHeight}, c.th.control_bg);
        c.ui.fill_rect({kSidebar, y, c.W - kSidebar, 1}, c.th.separator);
    } else if (roomy_player) {
        c.ui.fill_rect({0, y, c.W, kBarHeight}, c.th.window_bg);
        c.ui.fill_rect({9, y + 4, c.W - 18, 96}, c.th.separator, 19);
        c.ui.fill_rect({9, y + 2, c.W - 18, 96}, c.th.control_bg, 19);
    } else {
        c.ui.fill_rect({0, y, c.W, kBarHeight}, c.th.control_bg);
        c.ui.fill_rect({0, y, c.W, 1}, c.th.separator.scaled_alpha(0.7f));
    }
    const bool playing = c.s.ps == PlayState::Playing;
    const bool busy = c.s.ps == PlayState::Resolving || c.s.ps == PlayState::Buffering;

    // 第一行：封面（点按开关歌词面板）+ 标题/歌手 + 上一首/播放/下一首
    const float r1 = y + (landscape ? 10 : roomy_player ? 11 : 3);
    const Rect cover = landscape ? Rect{kSidebar + 8, r1, 44, 44} :
        roomy_player ? Rect{19, r1, 44, 44} : Rect{10, r1 + 2, 36, 36};
    const float button = landscape || roomy_player ? 44.f : 40.f;
    const float tool = landscape ? 44.f : roomy_player ? 38.f : 30.f;
    const float pad = landscape ? 6.f : roomy_player ? 13.f : 4.f;
    const bool stacked_seek = landscape && c.W < 664;
    const float tools_x = c.W - pad - 4 * tool;
    const float controls = stacked_seek ? tools_x - 134 :
        std::min(tools_x - 134 - 100, cover.right() + std::clamp(c.W * .235f, 146.f, 296.f));
    const Rect prev{landscape ? controls : std::max(54.0f, c.W - (roomy_player ? 146.0f : 124.0f)), r1, button - 2, button};
    const Rect play{prev.right() + 2, r1, button, button};
    const Rect next{play.right() + 2, r1, button - 2, button};
    if (c.ui.icon_button("", cover, Style().ghost())) {
        c.ui.set_focus(nullptr);
        c.model.ui.lyrics_open = !c.model.ui.lyrics_open; c.model.ui.queue_open = false;
        if (c.model.ui.lyrics_open) request_current_lyrics();
    }
    if (!c.s.now_title.empty()) cover_art(c, c.s.now_cover, c.s.now_title, cover, landscape || roomy_player ? 11.0f : 5.0f);
    else draw_brand(c, cover);

    const float tx = cover.right() + 10, tw = std::max(40.0f, prev.x - tx - 6);
    const auto title = c.s.now_title.empty() ? "Aino Player" : c.s.now_title;
    const float title_y = stacked_seek ? y + 1 : r1;
    const Rect song{tx - 4, title_y, tw + 8, stacked_seek ? 30.f : 42.f};
    if (c.ui.item("", "", "", song, Style().ghost())) {
        if (touch_input && !panel_open(c)) {
            c.model.ui.lyrics_open = true;
            request_current_lyrics();
        } else open_touch_menu(c, c.s.now_track);
    }
    c.ui.draw_text(ellipsize(c.ui, title, tw, 13.5f, 600), {tx, title_y + 4, tw, 18},
                   c.s.now_title.empty() ? c.th.label2 : c.th.label, Style().font(13.5f).weight(600));
    const auto& track = c.s.now_track;
    std::string sub = track.current().artist.empty() ? c.s.now_artist : track.current().artist;
    if (busy) sub = c.s.pending_paused ? "已暂停" : std::string(playback_stage_name(c.s.stage)) +
        (c.s.stage == PlaybackStage::Downloading ? " " + std::to_string(int(c.s.buffer * 100)) + "%" : "…");
    else if (c.s.ps == PlayState::Failed) sub = "播放失败 · " + c.s.error;
    else if (c.model.ui.radio_active) sub = std::string(c.model.ui.radio_loading ? "漫游电台 · 正在补充相似歌曲" : "漫游电台") + (sub.empty() ? "" : " · " + sub);
    if (sub.empty()) sub = c.s.now_title.empty() ? "选择一首歌曲开始播放" : "";
    if (!stacked_seek) c.ui.muted_text(ellipsize(c.ui, sub, tw, 10.5f), {tx, r1 + 23, tw, 16}, Style().font(10.5f));

    if (c.ui.icon_button("", prev, Style().ghost())) { c.ui.set_focus(nullptr); play_step(-1); }
    c.ui.system_icon(SystemIcon::PreviousTrack, prev.center(20, 20), c.th.label2);
    const bool spinning = busy && !c.s.pending_paused;
    if (!spinning) c.ui.fill_circle(play.cx(), play.cy(), 19, c.th.tint);
    if (c.ui.icon_button("", play, Style().ghost().corner(21))) { c.ui.set_focus(nullptr); toggle_pause(); }
    if (spinning) c.ui.spinner(play.center(19, 19));
    else c.ui.system_icon(playing ? SystemIcon::Pause : SystemIcon::Play, play.center(20, 20), c.th.tint_foreground);
    if (c.ui.icon_button("", next, Style().ghost())) { c.ui.set_focus(nullptr); play_step(1); }
    c.ui.system_icon(SystemIcon::NextTrack, next.center(20, 20), c.th.label2);

    // 第二行：播放模式 / 歌词 / 进度与时间 / 待播清单 / 定时
    const float r2 = y + (landscape ? (stacked_seek ? 32 : 17) : roomy_player ? 62 : 44);
    const float top = landscape ? r1 : r2 + (30 - tool) / 2;
    const Rect mode{landscape ? tools_x : pad, top, tool, tool};
    const Rect lyrics{mode.right(), top, tool, tool};
    const Rect timer{c.W - pad - tool, top, tool, tool};
    const Rect queue{timer.x - tool, top, tool, tool};
    playback_options(c, mode, timer);
    if (c.ui.icon_button("", lyrics, Style().ghost())) {
        c.model.ui.lyrics_open = !c.model.ui.lyrics_open; c.model.ui.queue_open = false;
        if (c.model.ui.lyrics_open) request_current_lyrics();
    }
    if (c.model.ui.lyrics_open) c.ui.fill_rect(lyrics, c.th.tint.scaled_alpha(0.1f), 6);
    draw_lyric_icon(c.ui, lyrics.center(16, 13), c.model.ui.lyrics_open ? c.th.tint : c.th.label2);
    if (c.ui.icon_button("", queue, Style().ghost())) { c.model.ui.queue_open = !c.model.ui.queue_open; c.model.ui.lyrics_open = false; }
    if (c.model.ui.queue_open) c.ui.fill_rect(queue, c.th.tint.scaled_alpha(0.1f), 6);
    c.ui.system_icon(SystemIcon::List, queue.center(17, 17), c.model.ui.queue_open ? c.th.tint : c.th.label2);
    const float x0 = landscape ? (stacked_seek ? tx - 3 : next.right() + 6) : lyrics.right() + 3;
    const float x1 = landscape ? (stacked_seek ? prev.x - 4 : mode.x - 6) : queue.x - 3;
    const float mid_w = std::max(40.0f, x1 - x0);
    const float duration = std::max(1.0f, c.model.ui.dur_ms);
    const bool narrow_seek = touch_input && mid_w < 158;
    const Rect progress{x0 + (narrow_seek ? 0 : 32), r2, std::max(1.0f, mid_w - (narrow_seek ? 0 : 64)), 30};
    static SeekBar seek_m;
    float value = 0;
    if (seek_bar(c, std::min(c.model.ui.pos_ms, duration), c.model.ui.dur_ms, progress, &seek_m, &value, 0)) {
        seek_playback(int(value)); c.model.ui.pos_ms = value;
    }
    if (narrow_seek) return;
    c.ui.draw_text(fmt_time((long long)c.model.ui.pos_ms), {x0, r2 + 7, 30, 16}, c.th.label3, Style().font(9.0f));
    c.ui.draw_text(fmt_time((long long)c.model.ui.dur_ms), {x1 - 32, r2 + 7, 32, 16}, c.th.label3, Style().font(9.0f).right());
}

// 三组互不重叠：播放控制、曲目信息与进度、音量及侧栏工具。
static void player_bar(Ctx& c) {
    if (mobile) { player_bar_mobile(c); return; }
    const float y = c.bar_y, cy = y + 40;
    c.ui.fill_rect({0, y, c.W, kBarHeight}, c.th.control_bg);
    c.ui.fill_rect({0, y, c.W, 1}, c.th.separator.scaled_alpha(0.7f));
    const bool playing = c.s.ps == PlayState::Playing;
    const bool busy = c.s.ps == PlayState::Resolving || c.s.ps == PlayState::Buffering;
    const Rect mode{26, cy - 15, 30, 30}, prev{70, cy - 16, 32, 32};
    const Rect play{111, cy - 20, 40, 40}, next{160, cy - 16, 32, 32}, timer{204, cy - 15, 30, 30};
    playback_options(c, mode, timer);
    if (c.ui.icon_button("", prev, Style().ghost())) { c.ui.set_focus(nullptr); play_step(-1); }
    c.ui.system_icon(SystemIcon::PreviousTrack, prev.center(20, 20), c.th.label2);
    if (c.ui.icon_button("", play, Style().ghost().corner(20))) { c.ui.set_focus(nullptr); toggle_pause(); }
    if (busy && !c.s.pending_paused) c.ui.spinner(play.center(19, 19));
    else c.ui.system_icon(playing ? SystemIcon::Pause : SystemIcon::Play, play.center(23, 23), c.th.label);
    if (c.ui.icon_button("", next, Style().ghost())) { c.ui.set_focus(nullptr); play_step(1); }
    c.ui.system_icon(SystemIcon::NextTrack, next.center(20, 20), c.th.label2);
    c.ui.tooltip(prev, "上一首"); c.ui.tooltip(play, playing || (busy && !c.s.pending_paused) ? "暂停" : "播放"); c.ui.tooltip(next, "下一首");
    const bool timed = c.model.ui.sleep_after_track || c.model.ui.sleep_deadline;
    if (timed) {
        const auto seconds = c.model.ui.sleep_remaining_seconds;
        const auto label = c.model.ui.sleep_after_track ? std::string("本首结束") : std::to_string(seconds / 60) + ":" + (seconds % 60 < 10 ? "0" : "") + std::to_string(seconds % 60);
        c.ui.draw_text(label, {timer.cx() - 32, y + 65, 64, 14}, c.th.tint, Style().font(9).center());
    }

    const float width = std::min(560.0f, c.W - 560.0f), x = (c.W - width) * 0.5f;
    const Rect song{x, y + 9, width, 70};
    c.ui.fill_rect(song, c.th.fill3.scaled_alpha(0.45f), 8);
    const Rect cover{x + 12, y + 20, 44, 44};
    if (!c.s.now_title.empty()) cover_art(c, c.s.now_cover, c.s.now_title, cover, 5);
    else draw_brand(c, cover);
    const float tx = cover.right() + 12, tw = song.right() - tx - 16;
    const auto title = c.s.now_title.empty() ? "Aino Player" : c.s.now_title;
    const bool state_badge = busy || c.s.ps == PlayState::Failed;
    // 播放来源：这个平台 + 这条渠道（音源 / 自带）是这条流真正的出处。
    // 跨源补位时实际平台会和列表里的不一样，所以前面挂 "⇄"，并在 tooltip 里
    // 写清「原曲在哪 → 实际从哪播」——用户看到平台跳变是在换源，不是显示错乱。
    const bool has_lane = c.s.now_lane >= 0 && !c.s.now_title.empty();
    const int lane_src = c.s.now_source >= 0 ? c.s.now_source : int(music::Source::Local);
    const bool by_source = c.s.now_lane == int(music::Lane::JsSource);
    std::string lane_badge;
    float lane_w = 0.0f;
    if (has_lane) {
        lane_badge = (c.s.now_swapped ? "\u21c4 " : "") +
                     std::string(music::source_name(music::Source(lane_src))) + (by_source ? "·音源" : "·自带");
        lane_w = std::min(tw * 0.55f, c.ui.text_width(lane_badge, 9.0f) + 12.0f);
    }
    const float title_w = tw - (state_badge ? 78.0f : 0.0f) - lane_w;
    c.ui.draw_text(ellipsize(c.ui, title, title_w, 12.5f, 600), {tx, y + 14, title_w, 19}, c.s.now_title.empty() ? c.th.label2 : c.th.label, Style().font(12.5f).weight(600));
    if (state_badge) {
        const std::string state = c.s.ps == PlayState::Failed ? "播放失败" : c.s.pending_paused ? "已暂停" : playback_stage_name(c.s.stage);
        c.ui.draw_text(state, {tx + tw - lane_w - 72, y + 14, 72, 19}, c.s.ps == PlayState::Failed ? c.th.red : c.th.tint, Style().font(9.5f).right());
    }
    if (has_lane) {
        const Rect chip{tx + tw - lane_w + 2, y + 15, lane_w - 4, 17};
        c.ui.fill_rect(chip, (by_source ? c.th.tint : c.th.label3).scaled_alpha(0.14f), 4);
        c.ui.draw_text(lane_badge, chip, by_source ? c.th.tint : c.th.label2, Style().font(9).center());
        std::string tip;
        if (c.s.now_swapped && c.s.now_origin >= 0) {
            tip = std::string("原曲在 ") + music::source_name(music::Source(c.s.now_origin)) +
                  "，实际从 " + music::source_name(music::Source(lane_src)) +
                  " 播放（本源取不到可用直链，自动换源）｜";
        }
        tip += c.s.now_quality;
        c.ui.tooltip(chip, tip);
    }
    const auto& track = c.s.now_track;
    const auto artists = music::track_artists(track);
    const auto artist = track.current().artist.empty() ? c.s.now_artist : track.current().artist;
    const auto album = music::track_album(track);
    const bool has_artist = !artists.empty();
    const bool has_album = !album.empty();
    const float artist_w = has_artist ? (has_album ? std::min(tw * 0.48f, c.ui.text_width(artist, 10.5f)) : tw) : 0;
    if (has_artist && metadata_link(c, artist, {tx, y + 32, artist_w, 20}, "查看歌手：" + artist, music::catalog_supported(track.current().source))) choose_track_artist(track);
    if (has_album) {
        const float ax = tx + (has_artist ? artist_w + 14 : 0);
        if (has_artist) c.ui.muted_text("·", {tx + artist_w + 4, y + 32, 8, 22}, Style().font(10.5f));
        if (metadata_link(c, album, {ax, y + 32, std::max(1.0f, tx + tw - ax), 20}, "查看专辑：" + album, music::catalog_supported(track.current().source))) open_track_album(track);
    }
    if (!has_artist && !has_album) c.ui.muted_text("选择一首歌曲开始播放", {tx, y + 35, tw, 16}, Style().font(10.5f));
    std::string status = c.s.now_quality;
    if (busy) status = c.s.pending_paused ? "已暂停，准备完成后等待播放" : std::string(playback_stage_name(c.s.stage)) +
        (c.s.stage == PlaybackStage::Downloading ? " " + std::to_string(int(c.s.buffer * 100)) + "%" : "…");
    else if (c.s.ps == PlayState::Playing && c.s.stage == PlaybackStage::Buffering) status = "正在缓冲 · 已缓冲 " + std::to_string(c.s.buffered_ms) + " ms";
    else if (c.s.ps == PlayState::Failed) status = "播放失败 · 点击播放重试：" + c.s.error;
    if (c.model.ui.radio_active) status = std::string(c.model.ui.radio_loading ? "漫游电台 · 正在补充相似歌曲 · " : "漫游电台 · ") + status;
    if (c.model.ui.radio_active && !c.model.ui.radio_method.empty()) status += " · " + c.model.ui.radio_method;
    c.ui.tooltip(cover, status);
    auto* selection = row_selection; row_selection = nullptr;
    if (touch_input && c.ui.item("", "", "", song, Style().ghost())) open_touch_menu(c, track);
    else capture_song_menu(c, track, song, song);
    row_selection = selection;
    const float duration = std::max(1.0f, c.model.ui.dur_ms);
    const Rect progress{tx + 39, y + 54, std::max(1.0f, tw - 78), 18};
    static SeekBar seek;
    float value = 0;
    if (seek_bar(c, std::min(c.model.ui.pos_ms, duration), c.model.ui.dur_ms, progress, &seek, &value, 0)) { seek_playback(int(value)); c.model.ui.pos_ms = value; }
    c.ui.draw_text(fmt_time((long long)c.model.ui.pos_ms), {tx, y + 55, 32, 16}, c.th.label3, Style().font(9.5f));
    c.ui.draw_text(fmt_time((long long)c.model.ui.dur_ms), {song.right() - 48, y + 55, 32, 16}, c.th.label3, Style().font(9.5f).right());

    const float tools = c.W - 272;
    const Rect speaker{tools, cy - 12, 20, 24};
    draw_speaker(c.ui, speaker, c.th.label2, c.model.ui.volume);
    c.ui.tooltip(speaker, "音量 " + std::to_string(int(c.model.ui.volume)) + "%");
    static SeekBar volume;
    static float wheel_acc = 0;
    const auto& bar_input = c.ui.input();
    if (c.ui.pointer_available() && std::fabs(bar_input.wheel) > 0.001f &&
        Rect{tools, cy - 14, 102, 28}.contains(bar_input.mouse)) {
        // 高精度滚轮/触控板会给出小于 1 的增量，累积到一格再调，避免丢步。
        wheel_acc += bar_input.wheel;
        const float steps = std::trunc(wheel_acc);
        if (steps != 0) {
            wheel_acc -= steps;
            const float step = std::clamp(steps * 5.0f, -15.0f, 15.0f);
            set_volume(c.model.ui.volume + step);
            c.ui.request_animation_frame();
        }
    }
    if (seek_bar(c, c.model.ui.volume, 100, {tools + 26, cy - 10, 72, 20}, &volume, &value, 6.0f, true)) set_volume(value);
    c.ui.fill_rect({tools + 111, cy - 10, 1, 20}, c.th.separator.scaled_alpha(0.7f));
    const Rect download{tools + 124, cy - 14, 28, 28}, favorite{tools + 156, cy - 14, 28, 28};
    const Rect lyrics{tools + 188, cy - 14, 28, 28}, queue{tools + 220, cy - 14, 28, 28};
    Style track_action = Style().ghost(); track_action.disabled = c.s.now_uid.empty();
    if (c.ui.icon_button("", download, track_action)) download_current();
    const auto dl = c.model.downloads.find(c.s.now_uid);
    if (dl != c.model.downloads.end() && !dl->second.done && !dl->second.failed)
        c.ui.draw_text(std::to_string(dl->second.percent), download, c.th.tint, Style().font(9).center());
    else c.ui.system_icon(dl != c.model.downloads.end() && dl->second.done ? SystemIcon::Check : dl != c.model.downloads.end() && dl->second.failed ? SystemIcon::Warning : SystemIcon::Download,
        download.center(15, 15), dl != c.model.downloads.end() && dl->second.failed ? c.th.red : c.th.label2);
    const bool saved = !c.s.now_track.variants.empty() && c.model.favorites.contains(c.s.now_track);
    if (c.ui.icon_button("", favorite, track_action)) favorite_toggle(c.s.now_track);
    if (saved) c.ui.fill_rect(favorite, c.th.tint.scaled_alpha(0.1f), 6);
    c.ui.system_icon(SystemIcon::Star, favorite.center(16, 16), saved ? c.th.tint : c.th.label2);
    if (c.ui.icon_button("", lyrics, Style().ghost())) {
        c.model.ui.lyrics_open = !c.model.ui.lyrics_open; c.model.ui.queue_open = false;
        if (c.model.ui.lyrics_open) request_current_lyrics();
    }
    if (c.model.ui.lyrics_open) c.ui.fill_rect(lyrics, c.th.tint.scaled_alpha(0.1f), 6);
    draw_lyric_icon(c.ui, lyrics.center(16, 13), c.model.ui.lyrics_open ? c.th.tint : c.th.label2);
    if (c.ui.icon_button("", queue, Style().ghost())) { c.model.ui.queue_open = !c.model.ui.queue_open; c.model.ui.lyrics_open = false; }
    if (c.model.ui.queue_open) c.ui.fill_rect(queue, c.th.tint.scaled_alpha(0.1f), 6);
    c.ui.system_icon(SystemIcon::List, queue.center(17, 17), c.model.ui.queue_open ? c.th.tint : c.th.label2);
    c.ui.tooltip(download, "下载当前歌曲"); c.ui.tooltip(favorite, saved ? "取消收藏" : "收藏歌曲");
    c.ui.tooltip(lyrics, "歌词"); c.ui.tooltip(queue, "待播清单");
}


static void draw_toast(Ctx& c) {
    if (c.model.ui.toast.empty()) return;
    const unsigned long long now = ui_ticks();
    if (now >= c.model.toast_until) {
        c.model.ui.toast.clear();
        return;
    }
    Style s;
    s.font_size = 11.5f;
    const auto undo = c.model.ui.toast_undo_id ? undo_action_label(c.model.ui.toast_undo_id) : std::string();
    const float action_w = undo.empty() ? 0.0f : touch_input ? 78.f : std::min(220.0f, c.ui.text_width("撤销" + undo, 11) + 24.0f);
    const float max_w = std::max(60.0f, std::min(560.0f, c.W - 72.0f - action_w));
    const float tw = std::min(max_w, c.ui.text_width(c.model.ui.toast, 11.5f));
    const float w = tw + 32.0f + action_w;
    const Rect box{c.W * 0.5f - w * 0.5f, c.bar_y - 52.0f, w, 34.0f};
    c.ui.drop_shadow(box, 8.0f, 6.0f, Color(0, 0, 0, 60), 0.5f);
    const bool dk = c.model.ui.dark;
    c.ui.fill_rect(box, dk ? Color(236, 236, 240, 242) : Color(28, 28, 30, 235), 8.0f);
    s.align = Align::Center;
    s.valign = VAlign::Middle;
    c.ui.draw_text(ellipsize(c.ui, c.model.ui.toast, max_w, 11.5f), {box.x, box.y, box.w - action_w, box.h},
                   dk ? Color(24, 24, 26, 245) : Color(255, 255, 255, 240), s);
    if (!undo.empty()) {
        const Rect action{box.right() - action_w, box.y + 4, action_w - 8, 26};
        if (c.ui.button(touch_input ? "撤销" : ellipsize(c.ui, "撤销" + undo, action.w - 12, 11), action, Style().font(11))) undo_last_action();
        c.ui.tooltip(action, undo + " · Ctrl+Z");
    }
}

// =============================================================================
//  歌词面板（右侧抽屉，Apple Music 那种）
// =============================================================================

// 折行结果缓存：只有歌词或宽度变了才重算。60 行的歌词每字宽度都量一遍是
// 千把次 text_width，每帧都做会把帧时间顶上去。
struct LyricLayout {
    std::shared_ptr<const lyr::Doc> owner;
    bool translated = true;
    float width = -1.0f;
    std::vector<int> src;          // 显示行 → 原行下标
    std::vector<int> first_display; // 原行 → 首个显示行，空行记 -1。
    std::vector<std::string> text;
    std::vector<bool> translation;
    std::vector<float> top;        // 相对内容顶部的 y
    float total = 0.0f;
};
static LyricLayout g_lyr_layout;
static float g_lyr_scroll = 0.0f;
static int g_lyr_cur = -2;

static void build_lyric_layout(aino::Ui& ui, const std::shared_ptr<const lyr::Doc>& doc, float width, bool translated) {
    g_lyr_layout = {};
    g_lyr_layout.owner = doc;
    g_lyr_layout.width = width;
    g_lyr_layout.translated = translated;
    g_lyr_layout.first_display.assign(doc->lines.size(), -1);
    float y = 0;
    auto append = [&](const std::string& text, int source, bool translation) {
        const float font = translation ? 11.0f : 13.0f;
        const float height = translation ? 20.0f : 23.0f;
        auto emit = [&](const std::string& line) {
            g_lyr_layout.src.push_back(source); g_lyr_layout.text.push_back(line);
            g_lyr_layout.translation.push_back(translation); g_lyr_layout.top.push_back(y); y += height;
        };
        if (ui.text_width(text, font) <= width) { emit(text); return; }
        std::string line;
        for (size_t k = 0; k < text.size();) {
            const auto step = utf8_step(text, k);
            auto probe = line + text.substr(k, step);
            if (!line.empty() && ui.text_width(probe, font) > width) { emit(line); line = text.substr(k, step); }
            else line = std::move(probe);
            k += step;
        }
        if (!line.empty()) emit(line);
    };
    for (int i = 0; i < int(doc->lines.size()); ++i) {
        const auto& line = doc->lines[size_t(i)];
        if (line.text.empty()) continue;
        if (!g_lyr_layout.text.empty()) y += 9;
        g_lyr_layout.first_display[size_t(i)] = int(g_lyr_layout.text.size());
        append(line.text, i, false);
        if (translated && !line.translation.empty()) append(line.translation, i, true);
    }
    g_lyr_layout.total = y;
}

static void lyrics_panel(Ctx& c, const Rect& box) {
    const auto& doc = c.model.lyrics.doc;
    const auto& uid = c.model.lyrics.uid;
    const bool loading = c.model.lyrics.loading;
    if (touch_input) {
        const auto title = c.s.now_artist.empty() ? c.s.now_title : c.s.now_title + " · " + c.s.now_artist;
        c.ui.draw_text(ellipsize(c.ui, title, box.w - 32, 13, 600), {box.x + 16, box.y + 2, box.w - 32, 30},
                       c.th.label, Style().font(13).weight(600).center());
    } else {
        c.ui.draw_text("桌面歌词", {box.x + 16, box.y + 2, box.w - 90, 28}, c.th.label2, Style().font(11));
        bool floating = c.model.ui.lyric_overlay.enabled;
        if (c.ui.toggle(&floating, {box.right() - 54, box.y + 5, 38, 22})) set_floating_lyrics_enabled(floating);
    }

    static bool show_translation = true;
    bool has_translation = doc && std::any_of(doc->lines.begin(), doc->lines.end(), [](const auto& line) { return !line.translation.empty(); });
    const float tool_h = touch_input ? 44.f : 24.f;
    if (has_translation && c.ui.button(show_translation ? "译文：开" : "译文：关", {box.right() - 140, box.bottom() - tool_h - 4, 72, tool_h}, Style().ghost().font(touch_input ? 12.f : 10.f))) show_translation = !show_translation;
    const Rect tools_button{box.right() - 64, box.bottom() - tool_h - 4, 54, tool_h};
    if (c.ui.button(c.model.ui.lyric_tools ? "收起" : "校准", tools_button, Style().ghost().font(10))) c.model.ui.lyric_tools = !c.model.ui.lyric_tools;
    const float extra = touch_input ? 20.f : c.model.ui.lyric_tools ? 162.0f : 0.0f;
    const Rect area{box.x + 8, box.y + 38, box.w - 16, std::max(20.0f, box.h - 70 - extra)};
    const int offset = lyric_offset();
    if (touch_input && c.model.ui.lyric_tools) {
        auto scroll = c.ui.scroll(area, 194.f);
        const float x = area.x + 8, w = area.w - 16, y = area.y - scroll.offset, col = (w - 12) / 3;
        char label[80];
        std::snprintf(label, sizeof label, "歌词偏移 %+.1f 秒（正数延后）", offset / 1000.0);
        c.ui.muted_text(label, {x, y, w, 32}, Style().font(12).center());
        const auto btn = Style().font(12);
        if (c.ui.button("提前", {x, y + 36, col, 44}, btn)) change_lyric_offset(-500);
        if (c.ui.button("归零", {x + col + 6, y + 36, col, 44}, btn)) change_lyric_offset(0, true);
        if (c.ui.button("延后", {x + 2 * col + 12, y + 36, col, 44}, btn)) change_lyric_offset(500);
        if (c.ui.button("选择 LRC", {x, y + 88, col, 44}, btn)) choose_local_lyrics();
        if (c.ui.button("恢复默认", {x + col + 6, y + 88, col, 44}, btn)) use_local_lyrics(true);
        auto refresh = btn;
        refresh.disabled = loading;
        if (c.ui.button("重新获取", {x + 2 * col + 12, y + 88, col, 44}, refresh)) request_current_lyrics(true);
        if (c.ui.button("搜索并匹配歌词", {x, y + 140, w, 44}, Style().font(12).primary())) {
            c.model.ui.lyric_match_open = true;
            c.model.ui.lyric_match_query = c.s.now_title + " " + c.s.now_artist;
            c.model.ui.lyric_match_candidates.clear();
            search_lyric_matches();
        }
        return;
    }
    if (c.model.ui.lyric_tools) {
        const float x = box.x + 16, y = box.bottom() - 186, w = box.w - 32;
        char label[80]; std::snprintf(label, sizeof label, "歌词偏移 %+.1f 秒（正数延后）", offset / 1000.0);
        c.ui.muted_text(label, {x, y, w, 20}, Style().font(10));
        if (c.ui.button("提前", {x, y + 26, 62, 25}, Style().font(10))) change_lyric_offset(-500);
        if (c.ui.button("延后", {x + 70, y + 26, 62, 25}, Style().font(10))) change_lyric_offset(500);
        if (c.ui.button("归零", {x + 140, y + 26, 62, 25}, Style().font(10))) change_lyric_offset(0, true);
        c.ui.input(&c.model.ui.lyric_file_path, {x, y + 60, w - 66, 27}, Style().font(10).hint("UTF-8 LRC 文件完整路径"));
        if (c.ui.button("选择…", {x + w - 60, y + 60, 60, 27}, Style().font(10))) choose_local_lyrics();
        if (c.ui.button("使用本地歌词", {x, y + 94, 110, 25}, Style().font(10))) use_local_lyrics();
        if (c.ui.button("恢复默认", {x + 118, y + 94, 80, 25}, Style().font(10))) use_local_lyrics(true);
        auto refresh = Style().ghost().font(10); refresh.disabled = loading;
        if (c.ui.button("刷新", {x + 206, y + 94, w - 206, 25}, refresh)) request_current_lyrics(true);
        if (c.ui.button("搜索并匹配歌词…", {x, y + 128, w, 25}, Style().font(10))) {
            c.model.ui.lyric_match_open = true; c.model.ui.lyric_match_query = c.s.now_title + " " + c.s.now_artist;
            c.model.ui.lyric_match_candidates.clear(); search_lyric_matches();
        }
    }

    // 歌词属于"当前正在播的这首"才算数；切歌瞬间新旧对不上时先显示加载态
    const bool usable = doc && !uid.empty() && uid == c.s.now_uid;

    if (!usable) {
        Style s;
        s.font_size = 11.5f;
        s.align = Align::Center;
        s.wrap_text();
        std::string msg;
        if (c.s.now_uid.empty()) msg = "播放一首歌，歌词会显示在这里";
        else if (loading || !doc) msg = "正在取歌词…";
        else msg = doc->error.empty() ? "这首歌没有歌词" : doc->error;
        c.ui.draw_text(msg, {area.x + 14, area.y + area.h * 0.3f, area.w - 28, 60}, c.th.label3, s);
        return;
    }
    if (!doc->error.empty()) {
        Style s;
        s.font_size = 11.5f;
        s.align = Align::Center;
        s.wrap_text();
        c.ui.draw_text(doc->error, {area.x + 14, area.y + area.h * 0.3f, area.w - 28, 70}, c.th.label2, s);
        auto retry = Style().font(11); retry.disabled = loading;
        if (c.ui.button(loading ? "正在重试…" : "重新获取歌词", {area.cx() - 56, area.y + area.h * 0.3f + 82, 112, 30}, retry)) request_current_lyrics(true);
        return;
    }

    const float text_w = area.w - 26.0f;
    static double follow_at = 0;
    if (touch_input && g_lyr_layout.owner != doc) {
        follow_at = 0;
        g_lyr_scroll = 0;
    }
    if (g_lyr_layout.owner != doc || g_lyr_layout.translated != show_translation || std::fabs(g_lyr_layout.width - text_w) > 0.5f)
        build_lyric_layout(c.ui, doc, text_w, show_translation);

    const int cur_line = doc->synced ? lyr::current_line(doc->lines, (long long)c.model.ui.pos_ms - offset) : -1;
    int disp_cur = -1;
    if (cur_line >= 0 && size_t(cur_line) < g_lyr_layout.first_display.size())
        disp_cur = g_lyr_layout.first_display[size_t(cur_line)];

    const float total = g_lyr_layout.total;
    const float max_scroll = std::max(0.0f, total - area.h + 40.0f);
    if (touch_input) {
        // Use the same scroll ownership and inertia as the queue.
        auto scroll = c.ui.scroll(area, total + 40.f);
        if (c.ui.input().wheel && area.contains(c.ui.input().mouse) && c.ui.pointer_available()) {
            g_lyr_scroll = scroll.offset;
            follow_at = double(ui_ticks()) + 4000;
        } else scroll.to(g_lyr_scroll);
    }
    float target = g_lyr_scroll;
    // 当前行放**正中间**：之前是 area.h * 0.34（贴上方），看着像没对准。
    if (disp_cur >= 0 && (!touch_input || double(ui_ticks()) >= follow_at)) target = g_lyr_layout.top[size_t(disp_cur)] - (area.h - 23.0f) * 0.5f;
    target = std::min(std::max(target, 0.0f), max_scroll);

    // 缓动按**时间**算，不按帧数：30fps 和 60fps 下的手感必须一致。
    // 之前写死 "每帧靠近 25%"，帧率一掉就变成"一格一格跳"，这就是卡顿感的来源。
    static double last_ms = 0.0;
    const double now_ms = double(ui_ticks());
    float dt = last_ms > 0.0 ? float((now_ms - last_ms) / 1000.0) : 0.016f;
    last_ms = now_ms;
    if (dt > 0.06f) dt = 0.06f;   // 卡了一帧也别让歌词瞬移
    if (dt < 0.001f) dt = 0.001f;

    if (g_lyr_cur != cur_line) {
        g_lyr_cur = cur_line;
    }
    // 时间常数：切行瞬间 55ms（跟得紧），平常用 130ms（顺滑不抖）
    const float tau = (std::fabs(target - g_lyr_scroll) > area.h * 0.5f) ? 0.055f : 0.13f;
    const float k = 1.0f - std::exp(-dt / tau);
    g_lyr_scroll += (target - g_lyr_scroll) * k;
    if (std::fabs(target - g_lyr_scroll) < 0.5f) g_lyr_scroll = target;
    else c.ui.request_animation_frame();

    c.ui.push_clip(area);
    const float base_y = area.y - g_lyr_scroll;
    const int nline = int(g_lyr_layout.text.size());
    // 点歌词行的按下位置。用"按下与松手落在同一行"判定，而不是 ui.item()：
    // item 的 widget_id 含矩形位置，歌词每帧都在滚动 → id 每帧都变，
    // 点击后 active 常常清不掉，表现为"点十次能中一次"。
    static int press_line = -1;
    const bool can_seek = c.ui.pointer_available() && !c.ui.input().touch_scrolling && area.contains(c.ui.input().mouse);
    if (!can_seek) press_line = -1;
    const auto& tops = g_lyr_layout.top;
    // 留出原有最小行高和向上 3px 的点击边界，保持可见行行为不变。
    const int first_visible = std::max(0, int(std::lower_bound(tops.begin(), tops.end(), g_lyr_scroll - 30.0f) - tops.begin()) - 1);
    const int end_visible = std::min(nline, int(std::upper_bound(tops.begin(), tops.end(), g_lyr_scroll + area.h) - tops.begin()));
    for (int i = first_visible; i < end_visible; ++i) {
        const float ty = base_y + g_lyr_layout.top[size_t(i)];
        // 行高取到下一行的顶部：整段行距都可点，不用瞄准文字那一条
        const float next_top = (i + 1 < nline) ? g_lyr_layout.top[size_t(i + 1)] : g_lyr_layout.total;
        const float row_h = std::max(26.0f, next_top - g_lyr_layout.top[size_t(i)]);
        if (ty + row_h < area.y || ty > area.bottom()) continue;

        const int sline = g_lyr_layout.src[size_t(i)];
        const bool active = (sline == cur_line);
        const Rect row{area.x + 4, ty - 3.0f, area.w - 8, row_h};
        const bool row_hover = can_seek && row.contains(c.ui.input().mouse.x, c.ui.input().mouse.y);
        if (row_hover && !active) c.ui.fill_rect(row, c.th.fill3, 7.0f);

        const bool has_time = doc->lines[size_t(sline)].ms >= 0;
        if (row_hover && c.ui.input().pressed[0]) press_line = i;
        if (row_hover && c.ui.input().released[0] && press_line == i && has_time) {
            seek_playback(int(std::max(0LL, doc->lines[size_t(sline)].ms + offset)));
            c.model.ui.pos_ms = float(std::max(0LL, doc->lines[size_t(sline)].ms + offset));
            g_lyr_cur = -2;
            follow_at = 0;
            press_line = -1;
        }
        Style s;
        const bool translation = g_lyr_layout.translation[size_t(i)];
        s.font_size = translation ? 11.0f : active ? 13.5f : 12.5f;
        s.font_weight = active && !translation ? 600 : 400;
        s.align = Align::Center;   // 歌词居中，左对齐在抽屉里很难看
        c.ui.draw_text(g_lyr_layout.text[size_t(i)], {area.x, ty, area.w, 22},
                       active ? c.th.tint : translation ? c.th.label3 : c.th.label2, s);
    }
    if (c.ui.input().released[0]) press_line = -1;
    c.ui.pop_clip();

    // 上下渐隐：滚动时行会被 clip 硬切成半截字，用十几条渐变把边缘化掉。
    // 纯色 + alpha 叠加，不依赖任何混合模式，成本约 24 个矩形。
    {
        const int steps = 10;
        const float fh = 26.0f;
        const float sh = fh / float(steps);
        for (int i = 0; i < steps; ++i) {
            const float a = 0.92f * (1.0f - float(i) / float(steps));
            c.ui.fill_rect({area.x, area.y + float(i) * sh, area.w, sh + 0.6f},
                           c.th.control_bg.scaled_alpha(a));
            c.ui.fill_rect({area.x, area.bottom() - float(i + 1) * sh, area.w, sh + 0.6f},
                           c.th.control_bg.scaled_alpha(a));
        }
    }

    // 底部来源小字
    Style f;
    f.font_size = 9.5f;
    f.valign = VAlign::Middle;
    const std::string origin = loading ? "正在补充译文…" : doc->origin.empty() ? "" : "歌词来自 " + doc->origin;
    const Rect source{box.x + 16, box.bottom() - 26, box.w - (has_translation ? 164 : 88), 18};
    c.ui.draw_text(ellipsize(c.ui, origin, source.w, 9.5f), source, c.th.label3, f);
    c.ui.tooltip(source, origin);
}

static void listening_panel(Ctx& c, const Rect& box) {
    c.ui.fill_rect(box, c.th.control_bg);
    c.ui.fill_rect({box.x, box.y, 1, box.h}, c.th.separator.scaled_alpha(0.7f));
    int selected = c.model.ui.lyrics_open ? 1 : 0;
    if (c.ui.segmented({c.model.ui.radio_active ? "漫游电台" : "待播清单", "歌词"}, &selected, {box.x + 16, box.y + 16, box.w - 68, 30}, Style().font(11.5f))) {
        c.model.ui.lyrics_open = selected == 1; c.model.ui.queue_open = selected == 0;
        if (selected == 1) request_current_lyrics();
    }
    const Rect close = touch_input ? Rect{box.right() - 50, box.y + 6, 44, 44} : Rect{box.right() - 40, box.y + 18, 24, 26};
    if (c.ui.icon_button("", close, Style().ghost())) { c.model.ui.lyrics_open = false; c.model.ui.queue_open = false; }
    c.ui.system_icon(SystemIcon::Close, close.center(15, 15), c.th.label2);
    const Rect content{box.x, box.y + 62, box.w, box.h - 62};
    if (selected == 1) lyrics_panel(c, content); else queue_panel(c, content);
}

static void artist_chooser_dialog(Ctx& c) {
    if (!artist_chooser.open) return;
    const auto artists = music::track_artists(artist_chooser.track);
    const float height = std::min(c.H - 80, 116.0f + std::min(8.0f, float(artists.size())) * 38);
    const Rect box = Rect::centered(c.W / 2, c.H / 2, std::min(400.0f, c.W - 24), height);
    c.ui.dialog("选择歌手", "分别查看这首歌的参与者", &artist_chooser.open, box);
    if (!artist_chooser.open) return;
    int picked = -1;
    c.ui.scroll({box.x + 20, box.y + 88, box.w - 40, box.h - 108}, int(artists.size()), 38, [&](int i, const Rect& row) {
        if (c.ui.item(artists[size_t(i)].name, "", "", row, Style().font(12))) picked = i;
    });
    if (picked >= 0) { artist_chooser.open = false; open_track_artist(artist_chooser.track, picked); }
}

#ifdef __ANDROID__
static void mobile_account_dialog(Ctx& c) {
    auto& state = c.model.ui;
    const bool qq = state.account_site == 1;
    const float width = std::min(c.W - 24, 440.f);
    const Rect sheet = Rect::centered(c.W / 2, c.H / 2, width, std::min(c.H - 16, 286.f));
    bool open = true;
    c.ui.dialog(qq ? "连接 QQ 音乐" : "连接网易云音乐", "", &open, sheet, Style().font(16).corner(18));
    const float x = sheet.x + 18, w = sheet.w - 36;
    const float input_y = sheet.y + 54;
    auto field = Style().font(13).secret(true).hint("输入本人账号的官网 Cookie");
    field.disabled = state.account_pending;
    if (c.ui.input(&state.account_input, {x, input_y, w, 44}, field)) state.account_error.clear();
    const auto message = state.account_pending ? "正在读取账号歌单…" : !state.account_error.empty() ?
        state.account_error : "仅支持手动连接。成功后登录信息将明文保存在本机。开启账号同步后也会同步至 WebDAV。";
    c.ui.draw_text(message, {x, input_y + 54, w, sheet.h - 174},
        state.account_error.empty() ? c.th.label2 : c.th.red, Style().font(12).wrap_text().top());
    const float y = sheet.bottom() - 60;
    if (c.ui.button("取消", {x, y, w * .36f, 44}, Style().ghost().font(13))) open = false;
    auto accept = Style().primary().font(13);
    accept.disabled = state.account_pending || state.account_input.empty();
    if (open && c.ui.button(state.account_pending ? "读取中…" : "验证并连接",
                            {x + w * .4f, y, w * .6f, 44}, accept)) {
        c.ui.set_focus(nullptr);
        validate_mobile_account();
    }
    if (!open) { c.ui.set_focus(nullptr); close_mobile_account(); }
}
#endif

static void mobile_subscriptions(Ctx& c) {
    auto& state = c.model.ui;
    const auto& subs = lx_source_subscriptions();
    const auto task = player::source_task();
    const bool busy = task != LxTask::None;
    const Rect sheet = Rect::centered(c.W / 2, c.H / 2, std::min(540.f, c.W - 16), std::min(640.f, c.H - 16));
    c.ui.dialog("音源订阅", "", &state.source_sub_open, sheet, Style().font(16).corner(18));
    if (!state.source_sub_open) return;
    const float x = sheet.x + 14, w = sheet.w - 28;
    if (c.ui.button("关闭", {sheet.right() - 72, sheet.y + 4, 64, 44}, Style().ghost().font(13))) {
        state.source_sub_open = false;
        c.ui.set_focus(nullptr);
        return;
    }
    static int page = 0;
    if (c.ui.segmented({"已订阅", "添加链接"}, &page, {x, sheet.y + 54, w, 42}, Style().font(13)))
        c.ui.set_focus(nullptr);
    const Rect view{x, sheet.y + 104, w, sheet.h - 116};
    const auto status = busy ? source_fetch_progress() : source_fetch_summary();
    auto action = Style().font(12);
    action.disabled = busy;
    bool automatic = lx_subscriptions_auto_update();
    if (page == 0) {
        std::string update, remove, copy;
        c.ui.scroll(view, int(subs.size()) + 1, 108, [&](int i, const Rect& row) {
            if (!i) {
                if (c.ui.checkbox(&automatic, "启动时自动更新", {row.x, row.y, row.w - 96, 44}, Style().font(12)))
                    lx_set_subscriptions_auto_update(automatic);
                auto all = action;
                all.disabled = busy || subs.empty();
                if (c.ui.button("全部更新", {row.right() - 90, row.y, 90, 44}, all)) lx_update_all_subscriptions();
                const auto note = subs.empty() ? "暂无订阅，可在「添加链接」中导入。" :
                    status.empty() ? "退订后保留本地脚本，可在音源列表移除。" : status;
                c.ui.muted_text(note, {row.x, row.y + 48, row.w, 54}, Style().font(11).wrap_text().top());
                return;
            }
            const auto& sub = subs[size_t(i - 1)];
            c.ui.fill_rect({row.x, row.y, row.w, 102}, c.th.fill3, 12);
            const auto title = (sub.name.empty() ? sub.file : sub.name) + (sub.version.empty() ? "" : " v" + sub.version);
            c.ui.draw_text(ellipsize(c.ui, title, row.w - 24, 13, 600), {row.x + 12, row.y + 6, row.w - 24, 24},
                           c.th.label, Style().font(13).weight(600));
            const auto detail = sub.last_status.empty() ? sub.url : sub.last_status;
            c.ui.draw_text(ellipsize(c.ui, detail, row.w - 24, 11), {row.x + 12, row.y + 30, row.w - 24, 20},
                           sub.last_ok || sub.last_status.empty() ? c.th.label2 : c.th.red, Style().font(11));
            const float col = row.w / 3;
            if (c.ui.button("更新", {row.x, row.y + 54, col, 44}, action.ghost())) update = sub.id;
            if (c.ui.button("复制链接", {row.x + col, row.y + 54, col, 44}, Style().font(12).ghost())) copy = sub.url;
            if (c.ui.button("退订", {row.x + 2 * col, row.y + 54, col, 44}, action.ghost())) remove = sub.id;
        });
        if (!update.empty()) lx_update_subscription(update);
        if (!copy.empty() && copy_text(c, copy)) toast("已复制订阅链接");
        if (!remove.empty()) lx_remove_subscription(remove);
        return;
    }
    auto scroll = c.ui.scroll(view, 310.f);
    const float y = view.y - scroll.offset;
    c.ui.muted_text("LX 脚本可联网，请只导入可信来源。", {x, y, w, 32}, Style().font(12));
    c.ui.input(&state.source_sub_url, {x, y + 36, w, 46}, Style().font(13).hint("LX 单文件 JS 链接"));
    if (c.ui.button("填入六源合一 · 含汽水", {x, y + 88, w - 92, 44}, Style().font(12))) {
        state.source_sub_url = lx::sub::kSixSourceUrl;
        c.ui.set_focus(nullptr);
    }
    if (c.ui.button("查看项目", {x + w - 88, y + 88, 88, 44}, Style().ghost().font(12)))
        platform::open_browser("https://github.com/hebijunge/musicfree-plugins");
    c.ui.checkbox(&state.source_sub_save, "导入并加入订阅", {x, y + 136, w, 44}, Style().font(12));
    action.disabled = busy || lx::sub::trim_ascii(state.source_sub_url).empty();
    if (c.ui.button(busy ? "处理中…" : "拉取并导入", {x, y + 184, w, 46}, action.primary())) {
        c.ui.set_focus(nullptr);
        lx_import_source_url(state.source_sub_url, state.source_sub_save);
    }
    c.ui.muted_text(status, {x, y + 238, w, 68}, Style().font(11).wrap_text().top());
}

static void source_subscription_dialog(Ctx& c) {
    if (touch_input) return mobile_subscriptions(c);
    auto& state = c.model.ui;
    const Rect box = Rect::centered(c.W / 2, c.H / 2,
        std::min(680.0f, c.W - 40.0f), std::min(560.0f, c.H - 44.0f));
    c.ui.dialog("LX 音源订阅", "脚本会联网，请仅导入可信来源。", &state.source_sub_open, box);
    if (!state.source_sub_open) return;

    const auto task = player::source_task();
    const bool busy = task != LxTask::None;

    const Rect url_box{box.x + 16, box.y + 78, box.w - 126, 34};
    if (c.ui.button("填入六源合一 · 含汽水", {box.x + 16, box.y + 118, 154, 30}, Style().font(11))) {
        state.source_sub_url = lx::sub::kSixSourceUrl;
        c.ui.set_focus(nullptr);
    }
    if (c.ui.button("查看项目", {box.right() - 100, box.y + 118, 84, 30}, Style().ghost().font(11)))
        platform::open_browser("https://github.com/hebijunge/musicfree-plugins");
    c.ui.input(&state.source_sub_url, url_box, Style().font(11.5f).hint("LX 单文件 JS 链接"));
    auto import_btn = Style().primary().font(11.5f);
    import_btn.disabled = busy || lx::sub::trim_ascii(state.source_sub_url).empty();
    const bool enter = input_enter_pressed(c.ui, &state.source_sub_url);
    if (c.ui.button(task == LxTask::Subscribe ? "拉取中…" : "拉取并导入",
                    {box.right() - 102, box.y + 78, 86, 34}, import_btn) ||
        (enter && !import_btn.disabled)) {
        lx_import_source_url(state.source_sub_url, state.source_sub_save);
    }

    c.ui.checkbox(&state.source_sub_save, "加入订阅",
                  {box.x + 16, box.y + 151, 104, 28}, Style().font(11));
    bool auto_update = lx_subscriptions_auto_update();
    if (c.ui.checkbox(&auto_update, "启动时自动更新",
                      {box.x + 126, box.y + 151, box.w - 138, 28}, Style().font(11))) {
        lx_set_subscriptions_auto_update(auto_update);
    }

    const std::string status_line = (task == LxTask::Subscribe && !source_fetch_progress().empty())
        ? source_fetch_progress()
        : (!source_fetch_summary().empty()
            ? source_fetch_summary()
            : std::string("支持返回 LX 音源 JS 的 http/https 链接（含无 .js 后缀接口），支持 ETag 增量更新"));
    const Rect status_rect{box.x + 20, box.y + 182, box.w - 40, 18};
    c.ui.muted_text(ellipsize(c.ui, status_line, status_rect.w, 10.5f), status_rect, Style().font(10.5f));
    c.ui.tooltip(status_rect, status_line);

    c.ui.fill_rect({box.x + 20, box.y + 205, box.w - 40, 1}, c.th.separator);

    const auto& subs = lx_source_subscriptions();
    c.ui.draw_text("已订阅音源（" + std::to_string(subs.size()) + "）",
                   {box.x + 20, box.y + 218, box.w - 150, 22}, c.th.label, Style().font(12.5f).weight(600));
    auto update_all_style = Style().font(11);
    update_all_style.disabled = busy || subs.empty();
    if (c.ui.button("全部更新", {box.right() - 108, box.y + 213, 88, 26}, update_all_style)) {
        lx_update_all_subscriptions();
    }

    const Rect list_area{box.x + 20, box.y + 246, box.w - 40, std::max(40.0f, box.h - (short_screen ? 250 : 298))};
    if (subs.empty()) {
        c.ui.empty_state("暂无已订阅音源",
                         "在上方粘贴音源源码链接并勾选「加入订阅列表」，即可在此管理与一键更新",
                         {list_area.x, list_area.y + 12, list_area.w, std::min(120.0f, list_area.h)});
    } else {
        std::string update_id, remove_id, copy_url;
        c.ui.scroll(list_area, int(subs.size()), 72.0f, [&](int i, const Rect& row) {
            const auto& sub = subs[size_t(i)];
            const Rect card{row.x, row.y + 2, row.w, row.h - 6};
            c.ui.fill_rect(card, c.th.fill3.scaled_alpha(0.55f), 8.0f);
            const float right_actions = box.w < 460 ? 116.0f : 178.0f;
            const float text_w = std::max(40.0f, card.w - right_actions - 24.0f);

            std::string heading = sub.name.empty() ? sub.file : sub.name;
            if (!sub.version.empty()) heading += " v" + sub.version;
            const std::string badge = box.w < 460 || sub.last_status.empty() ? std::string() : sub.last_status;
            const float badge_w = badge.empty() ? 0.0f : std::min(140.0f, c.ui.text_width(badge, 10.0f) + 8.0f);
            const float title_w = std::max(30.0f, text_w - badge_w - (badge.empty() ? 0.0f : 8.0f));
            c.ui.draw_text(ellipsize(c.ui, heading, title_w, 12.0f, 600),
                           {card.x + 12, card.y + 8, title_w, 18}, c.th.label, Style().font(12.0f).weight(600));
            if (!badge.empty()) {
                c.ui.draw_text(ellipsize(c.ui, badge, badge_w, 10.0f),
                               {card.x + 12 + title_w + 8, card.y + 10, badge_w, 16},
                               sub.last_ok ? c.th.tint : c.th.red, Style().font(10.0f));
            }
            c.ui.muted_text(ellipsize(c.ui, sub.url, text_w, 10.5f),
                            {card.x + 12, card.y + 28, text_w, 16}, Style().font(10.5f));
            const std::string meta = "更新于 " + lx::sub::format_timestamp(sub.updated_at) + " · " + sub.file;
            c.ui.draw_text(ellipsize(c.ui, meta, text_w, 10.0f),
                           {card.x + 12, card.y + 46, text_w, 14}, c.th.label3, Style().font(10.0f));

            std::string tip = heading + "\n链接：" + sub.url + "\n文件：" + sub.file +
                "\n更新于：" + lx::sub::format_timestamp(sub.updated_at);
            if (!sub.author.empty()) tip += "\n作者：" + sub.author;
            if (!sub.description.empty()) tip += "\n说明：" + sub.description;
            if (!sub.last_status.empty()) tip += "\n状态：" + sub.last_status;
            c.ui.tooltip({card.x + 8, card.y + 4, text_w + 8, card.h - 8}, tip);

            const float ay = card.cy() - 19;
            auto row_btn = Style().ghost().font(10.5f);
            auto upd_btn = row_btn;
            upd_btn.disabled = busy;
            if (c.ui.button("更新", {card.right() - right_actions + 6, ay, 50, 38}, upd_btn)) update_id = sub.id;
            if (box.w >= 460 && c.ui.button("复制", {card.right() - 114, ay, 50, 38}, row_btn)) copy_url = sub.url;
            if (c.ui.button("退订", {card.right() - 58, ay, 50, 38}, row_btn)) remove_id = sub.id;
        });
        if (!update_id.empty()) lx_update_subscription(update_id);
        if (!copy_url.empty()) { if (copy_text(c, copy_url)) toast("已复制订阅链接"); }
        if (!remove_id.empty()) lx_remove_subscription(remove_id);
    }

    if (short_screen) return;
    const float foot_y = box.bottom() - 44.0f;
    c.ui.muted_text(ellipsize(c.ui, "退订会保留本地 .js 脚本；如需停用请在音源列表移除", box.w - 130, 10.0f),
                    {box.x + 20, foot_y + 6, box.w - 130, 18}, Style().font(10.0f));
    if (c.ui.button("关闭", {box.right() - 100, foot_y, 80, 28}, Style().ghost().font(11))) {
        state.source_sub_open = false;
    }
}

static void playback_source_dialog(Ctx& c) {
    auto& state = playback_source_chooser;
    if (!state.open) return;
    if (track_uid(state.track) != c.s.now_uid) { state.open = false; return; }
    const float height = std::min(c.H - 40.0f, 152.0f + std::min(7.0f, float(state.options.size())) * 50.0f);
    const Rect box = Rect::centered(c.W / 2, c.H / 2, std::min(560.0f, c.W - 40.0f), height);
    c.ui.dialog("选择播放音源", state.track.title + " · " + state.track.artist, &state.open, box);
    if (!state.open) return;
    const Rect content{box.x + 20, box.y + 82, box.w - 40, std::max(30.0f, box.h - 138)};
    if (state.options.empty()) {
        c.ui.empty_state("没有可用音源", "当前歌曲平台没有可用的官方接口或已加载的第三方音源", content);
    } else {
        int picked = -1;
        c.ui.scroll(content, int(state.options.size()), 50, [&](int i, const Rect& row) {
            const auto& option = state.options[size_t(i)];
            if (c.ui.item(option.name, option.detail, "", row, Style().font(11.5f))) picked = i;
        });
        if (picked >= 0) {
            const auto option = state.options[size_t(picked)];
            state.open = false;
            play_with_source(state.track, int(option.lane), option.file);
        }
    }
    if (c.ui.button("关闭", {box.right() - 100, box.bottom() - 42, 80, 28}, Style().ghost().font(11))) state.open = false;
}

static void remove_playlist_dialog(Ctx& c) {
    auto& key = c.model.ui.remove_playlist_key;
    if (key.empty()) return;
    int index = -1;
    for (int i = 1; i < int(c.model.library.playlists.size()); ++i)
        if (c.model.library.playlists[size_t(i)].key == key) { index = i; break; }
    if (index < 0) { key.clear(); return; }
    bool open = true;
    const auto name = c.model.library.playlists[size_t(index)].name;
    if (c.ui.alert_dialog("移除歌单？", "从本机移除「" + name + "」。原音乐文件和平台上的歌单会保留。", "移除", "取消", &open,
        Rect::centered(c.W * 0.5f, c.H * 0.5f, std::min(420.0f, c.W - 40), 230), Style().destructive())) {
        library_remove(size_t(index)); key.clear();
    }
    if (!open) key.clear();
}

static void close_window_dialog(Ctx& c) {
    if (!c.model.ui.close_dialog) return;
    const Rect box = Rect::centered(c.W * 0.5f, c.H * 0.5f, 420, 212);
    const bool tray = c.model.ui.tray_enabled && c.model.ui.tray_available;
    c.ui.dialog("关闭播放器", "最小化到托盘可继续播放，退出会停止播放。", &c.model.ui.close_dialog, box);
    if (!c.model.ui.close_dialog) return;
    c.ui.checkbox(&c.model.ui.close_remember, "记住选择", {box.x + 20, box.y + 91, 130, 24}, Style().font(11));
    if (!tray) c.ui.muted_text("系统托盘当前不可用", {box.x + 164, box.y + 91, 236, 24}, Style().font(10.5f));
    const float y = box.bottom() - 52;
    Style minimize = Style().primary().font(11); minimize.disabled = !tray;
    if (c.ui.button("到托盘", {box.x + 20, y, 120, 30}, minimize)) resolve_window_close(true);
    if (c.ui.button("退出", {box.x + 150, y, 120, 30}, Style().font(11))) resolve_window_close(false);
    if (c.ui.button("取消", {box.x + 280, y, 120, 30}, Style().ghost().font(11))) c.model.ui.close_dialog = false;
}

static void error_details_dialog(Ctx& c) {
    const Rect box = Rect::centered(c.W * 0.5f, c.H * 0.5f,
        std::min(680.0f, c.W - 40), std::min(460.0f, c.H - 48));
    c.ui.dialog("详细信息", error_details.title, &error_details.open, box);
    if (!error_details.open) return;
    const Rect content{box.x + 20, box.y + 88, box.w - 40, std::max(24.0f, box.h - 152)};
    auto style = Style().font(11.5f).wrap_text().top().left();
    const float height = std::max(content.h, c.ui.text_height(error_details.text, content.w - 16, style) + 8);
    c.ui.scroll(content, 1, height, [&](int, const Rect& row) {
        c.ui.draw_text(error_details.text, {row.x, row.y, row.w - 16, row.h}, c.th.label, style);
    });
    const float y = box.bottom() - 48;
    if (c.ui.button("复制全部", {box.x + 20, y, 92, 28}, Style().font(11))) copy_text(c, error_details.text);
    if (c.ui.button("关闭", {box.right() - 100, y, 80, 28}, Style().primary().font(11))) error_details.open = false;
}
static void notifications_dialog(Ctx& c) {
    const auto box = Rect::centered(c.W / 2, c.H / 2, std::min(680.0f, c.W - 40), std::min(500.0f, c.H - 48));
    c.ui.dialog("通知", "最近 64 条，关闭应用后清空；点击一条可查看完整内容", &c.model.ui.notifications_open, box);
    if (!c.model.ui.notifications_open) return;
    std::string selected;
    const auto& history = notifications();
    c.ui.scroll({box.x + 20, box.y + 88, box.w - 40, box.h - 148}, int(history.size()), 54, [&](int i, const Rect& row) {
        const auto& message = history[size_t(i)];
        if (c.ui.item(ellipsize(c.ui, message.text, row.w - 24, 12), "点击查看详情 / 复制", "", row, Style().font(12))) selected = message.text;
    });
    if (!selected.empty()) { c.model.ui.notifications_open = false; error_details = {true, "通知详情", std::move(selected)}; }
    if (c.ui.button("复制全部", {box.x + 20, box.bottom() - 44, 88, 28}, Style().font(11))) {
        std::string text;
        for (const auto& message : history) text += message.text + "\n\n";
        copy_text(c, text);
    }
    if (c.ui.button("清空", {box.right() - 96, box.bottom() - 44, 76, 28}, Style().ghost().font(11))) clear_notifications();
}

static void lyric_match_dialog(Ctx& c) {
    auto& state = c.model.ui;
    const Rect box = Rect::centered(c.W / 2, c.H / 2, std::min(620.0f, c.W - 40), std::min(520.0f, c.H - 44));
    c.ui.dialog("手动匹配歌词", "选择正确录音版本；此选择保存在当前歌曲上", &state.lyric_match_open, box);
    if (!state.lyric_match_open) return;
    if (state.lyric_match_uid != c.s.now_uid) { state.lyric_match_open = false; return; }
    c.ui.search_field(&state.lyric_match_query, {box.x + 20, box.y + 84, box.w - 124, 30}, Style().font(11));
    auto search = Style().font(11); search.disabled = state.lyric_match_loading;
    const bool enter = input_enter_pressed(c.ui, &state.lyric_match_query);
    if (c.ui.button("搜索", {box.right() - 96, box.y + 84, 76, 30}, search) || (enter && !state.lyric_match_loading)) search_lyric_matches();
    if (!state.lyric_match_error.empty()) {
        const Rect error{box.x + 20, box.y + 120, box.w - 40, 24};
        c.ui.muted_text(ellipsize(c.ui, state.lyric_match_error, error.w, 10.5f), error, Style().font(10.5f));
        c.ui.tooltip(error, state.lyric_match_error);
    }
    std::string chosen;
    const Rect list{box.x + 20, box.y + 148, box.w - 40, box.h - 210};
    auto scroll = c.ui.scroll(list, float(state.lyric_match_candidates.size()) * 54);
    if (state.lyric_match_scroll_to_top) { scroll.to(0); state.lyric_match_scroll_to_top = false; }
    if (state.lyric_match_candidates.empty()) c.ui.empty_state(state.lyric_match_loading ? "正在搜索歌词版本…" : "暂无可选版本", "输入歌名或歌手，搜索后选择正确录音版本", {list.x, list.y + 20, list.w, 110});
    draw_scrolled_rows(scroll, int(state.lyric_match_candidates.size()), 54, [&](int i, const Rect& row) {
        const auto& v = state.lyric_match_candidates[size_t(i)];
        const auto detail = v.artist + " · " + v.album + " · " + music::version_label(v.title) + " · " + std::to_string(v.duration_ms / 1000) + " 秒";
        if (c.ui.item(ellipsize(c.ui, v.title, row.w - 20, 12), ellipsize(c.ui, detail, row.w - 20, 10), "", row, Style().font(12))) chosen = v.id;
        c.ui.tooltip(row, v.title + "\n" + detail);
    });
    scroll.close();
    if (!chosen.empty()) select_lyric_match(chosen);
    if (c.ui.button("恢复自动匹配", {box.x + 20, box.bottom() - 46, 128, 28}, Style().font(11))) select_lyric_match("");
    if (state.lyric_match_loading) c.ui.spinner({box.right() - 44, box.bottom() - 44, 22, 22});
}
static void playlist_add_dialog(Ctx& c) {
    auto& state = c.model.ui;
    const Rect box = Rect::centered(c.W / 2, c.H / 2, std::min(540.0f, c.W - 40), std::min(490.0f, c.H - 40));
    c.ui.dialog("添加到歌单", "所选 " + std::to_string(state.playlist_add_tracks.size()) + " 首 · 自动跳过重复歌曲", &state.playlist_add_open, box);
    if (!state.playlist_add_open) { state.playlist_add_tracks.clear(); return; }
    c.ui.input(&state.playlist_add_name, {box.x + 20, box.y + 84, box.w - 40, 30}, Style().font(12).hint("新歌单名称（或在下方选择已有歌单）"));
    if (!state.playlist_add_name.empty()) state.playlist_add_key.clear();
    std::vector<const library::Playlist*> lists;
    for (const auto& list : c.model.library.playlists) if (list.key != "favorites" && list.remote_id.empty() && list.local_folder.empty()) lists.push_back(&list);
    c.ui.scroll({box.x + 20, box.y + 128, box.w - 40, box.h - 194}, int(lists.size()), 48, [&](int i, const Rect& row) {
        const auto& list = *lists[size_t(i)];
        if (list.key == state.playlist_add_key) c.ui.fill_rect(row, c.th.tint.scaled_alpha(0.16f), 6);
        if (c.ui.item(ellipsize(c.ui, list.name, row.w - 24, 12), std::to_string(list.tracks.size()) + " 首", "", row, Style().font(12))) { state.playlist_add_key = list.key; state.playlist_add_name.clear(); }
    });
    if (c.ui.button("取消", {box.x + 20, box.bottom() - 46, 80, 28}, Style().font(11))) { state.playlist_add_open = false; state.playlist_add_tracks.clear(); }
    if (c.ui.button(state.playlist_add_key.empty() ? "创建并添加" : "添加到所选歌单", {box.right() - 160, box.bottom() - 46, 140, 28}, Style().primary().font(11))) confirm_playlist_add();
}
static void restore_preview_dialog(Ctx& c) {
    auto& state = c.model.ui;
    const Rect box = Rect::centered(c.W / 2, c.H / 2, std::min(620.0f, c.W - 40), std::min(650.0f, c.H - 40));
    c.ui.dialog("恢复备份", "选择内容后再写入本机资料库", &state.restore_preview_open, box);
    if (!state.restore_preview_open) return;
    const Rect body{box.x + 20, box.y + 82, box.w - 40, box.h - 146};
    const float header = 106, flags_h = 150;
    const float content_h = header + flags_h + (state.restore_playlists ? 34.0f + float(state.restore_rows.size()) * 38 : 0.0f);
    c.ui.scroll(body, 1, std::max(body.h, content_h), [&](int, const Rect& area) {
        c.ui.draw_text(state.restore_preview, {area.x, area.y, area.w - 16, header}, c.th.label2, Style().font(11).wrap_text().top());
        bool* flags[] = {&state.restore_favorites, &state.restore_playlists, &state.restore_settings, &state.restore_equalizer, &state.restore_sources};
        const char* labels[] = {"收藏（与现有内容合并）", "所选歌单及对应歌词偏好", "播放与界面设置", "均衡器", "已安装音源的手动顺序"};
        for (int i = 0; i < 5; ++i) c.ui.checkbox(flags[i], labels[i], {area.x, area.y + header + i * 30, area.w - 16, 26}, Style().font(11));
        if (state.restore_playlists) {
            const float y = area.y + header + flags_h;
            if (!state.restore_missing_paths.empty() && c.ui.button("查看缺失文件", {area.right() - 140, y, 120, 26}, Style().ghost().font(11))) {
                std::string paths = "备份中缺失的本地文件（最多显示 1024 个）：\n";
                for (const auto& path : state.restore_missing_paths) paths += path + "\n";
                error_details = {true, "缺失文件", std::move(paths)};
            }
            if (c.ui.button("全选歌单", {area.x, y, 90, 26}, Style().ghost().font(11))) for (auto& row : state.restore_rows) row.selected = true;
            if (c.ui.button("取消全选", {area.x + 104, y, 90, 26}, Style().ghost().font(11))) for (auto& row : state.restore_rows) row.selected = false;
            for (size_t i = 0; i < state.restore_rows.size(); ++i) {
                auto& row = state.restore_rows[i]; const Rect r{area.x, y + 34 + float(i) * 38, area.w - 16, 32};
                c.ui.checkbox(&row.selected, ellipsize(c.ui, row.name + " · " + row.detail, r.w - 32, 11), r, Style().font(11));
                c.ui.tooltip(r, row.name + " · " + row.detail);
            }
        }
    });
    if (c.ui.button("确认恢复", {box.right() - 124, box.bottom() - 48, 104, 30}, Style().primary().font(11))) confirm_library_restore();
    if (c.ui.button("取消", {box.x + 20, box.bottom() - 48, 80, 30}, Style().font(11))) state.restore_preview_open = false;
}
static void shortcuts_dialog(Ctx& c) {
    auto& state = c.model.ui;
    const Rect box = Rect::centered(c.W / 2, c.H / 2, std::min(650.0f, c.W - 40), std::min(590.0f, c.H - 40));
    c.ui.dialog("快捷键", "输入框内保留系统文字编辑快捷键", &state.shortcuts_open, box);
    if (!state.shortcuts_open) return;
    c.ui.scroll({box.x + 20, box.y + 82, box.w - 40, box.h - 142}, 1, shortcuts_content_height(box.w - 40),
        [&](int, const Rect& area) { shortcuts_settings(c, area); });
    if (c.ui.button("关闭", {box.right() - 100, box.bottom() - 44, 80, 28}, Style().font(11))) state.shortcuts_open = false;
}
static void quick_search_dialog(Ctx& c) {
    auto& state = c.model.ui;
    const Rect box = Rect::centered(c.W / 2, c.H / 2, std::min(620.0f, c.W - 40), std::min(520.0f, c.H - 44));
    c.ui.dialog("快速查找", "↑↓ 选择，Enter 打开；Ctrl+Enter 搜索在线歌曲", &state.quick_open, box);
    if (!state.quick_open) return;
    c.ui.search_field(&state.quick_query, {box.x + 20, box.y + 84, box.w - 40, 32}, Style().font(12).hint("歌曲、歌单或歌手"));
    refresh_quick_search();
    const auto& results = state.quick_results;
    auto& cursor = state.quick_cursor;
    cursor = std::clamp(cursor, 0, std::max(0, int(results.size()) - 1));
    if (state.quick_loading) c.ui.spinner({box.right() - 44, box.y + 120, 20, 20});
    int chosen = -1;
    const Rect list{box.x + 20, box.y + 128, box.w - 40, box.h - 190};
    if (!state.quick_loading && results.empty()) c.ui.empty_state("没有找到本地匹配项", "可调整关键词，或使用下方按钮搜索在线歌曲与歌单", {list.x, list.y + 30, list.w, 110});
    int reveal = -1;
    if (!state.quick_loading && !results.empty() && input_focused(c.ui, &state.quick_query)) {
        const auto& input = c.ui.input();
        if (input.key_hit(KEY_DOWN) || input.key_hit(KEY_UP)) {
            cursor = std::clamp(cursor + (input.key_hit(KEY_DOWN) ? 1 : -1), 0, int(results.size()) - 1);
            reveal = cursor;
        }
        if (input.key_pressed[KEY_ENTER] && !input.ctrl_of(KEY_ENTER) && (!c.ui.impl || c.ui.impl->ime_comp.empty())) chosen = cursor;
    }
    auto scroll = c.ui.scroll(list, float(results.size()) * 48);
    if (state.quick_scroll_to_top) { scroll.to(0); state.quick_scroll_to_top = false; }
    reveal_list_row(scroll, reveal, 48);
    draw_scrolled_rows(scroll, int(results.size()), 48, [&](int i, const Rect& row) {
        const auto& item = results[size_t(i)];
        if (i == cursor) c.ui.fill_rect(row, c.th.tint.scaled_alpha(0.10f), 6);
        if (c.ui.item(ellipsize(c.ui, item.title, row.w - 16, 12), ellipsize(c.ui, item.detail, row.w - 16, 10.5f), "", row, Style().font(12)) && !state.quick_loading) chosen = i;
    });
    scroll.close();
    if (chosen >= 0) {
        const auto item = results[size_t(chosen)]; state.quick_open = false; c.ui.set_focus(nullptr);
        if (item.kind == 1) { for (size_t i = 0; i < c.model.library.playlists.size(); ++i) if (c.model.library.playlists[i].key == item.playlist_key) { library_open(i); break; } }
        else if (item.kind == 2) open_track_artist(item.track);
        else play_track(item.track);
        return;
    }
    const auto online = [&] { state.query = state.quick_query; state.tab = 0; state.quick_open = false; focus_input(c.ui, &state.query); if (state.search_kind) search_playlists(); else start_search(); };
    if (c.ui.button("搜索在线歌曲", {box.x + 20, box.bottom() - 46, 132, 30}, Style().primary().font(11))) { state.search_kind = 0; online(); }
    if (c.ui.button("搜索在线歌单", {box.x + 164, box.bottom() - 46, 132, 30}, Style().font(11))) { state.search_kind = 1; online(); }
    if (input_focused(c.ui, &state.quick_query) && (!c.ui.impl || c.ui.impl->ime_comp.empty()) && c.ui.input().key_pressed[KEY_ENTER] && ((!state.quick_loading && results.empty()) || c.ui.input().ctrl_of(KEY_ENTER))) { state.search_kind = 0; online(); }
}

static void compose(aino::Ui& ui, Ctx& c) {
    row_selection = nullptr;
    row_clicks.begin_frame(ui.raw_input());
    static std::string previous_scope;
    const auto current_scope = std::to_string(c.model.ui.tab) + "/" + c.model.playlist.playlist.key + "/" + c.model.playlist.catalog.id + (c.model.ui.queue_open ? "/queue" : "");
    if (previous_scope != current_scope) {
        if (touch_input) for (auto& pair : batch_selections) {
            pair.second.selecting = false;
            pair.second.ids.clear();
        }
        focused_selection = nullptr; c.model.ui.keyboard_list_target.clear(); previous_scope = current_scope; }
    const bool modal = c.model.ui.account_site >= 0 || c.model.ui.close_dialog || artist_chooser.open || playback_source_chooser.open || error_details.open || c.model.ui.notifications_open || c.model.ui.restore_preview_open || c.model.ui.lyric_match_open || c.model.ui.shortcuts_open || c.model.ui.playlist_add_open || c.model.ui.source_sub_open || !c.model.ui.remove_playlist_key.empty() || c.model.ui.clear_action != ClearAction::None;
    // 浮层在本帧关闭、或按钮在本帧清掉焦点时，不能把同一批按键再交给播放快捷键。
    const bool had_focus_at_start = ui.focused_id() != nullptr;
    const bool shortcuts_blocked_at_start = modal || c.model.ui.quick_open || song_menu.active ||
        had_focus_at_start || ui.input().key_hit(KEY_TAB);
    const bool escape_focus = !modal && !c.model.ui.quick_open && ui.input().key_pressed[KEY_ESC] && ui.focused_id();
    list_keyboard_blocked = modal || c.model.ui.quick_open || song_menu.active || escape_focus;
    if (escape_focus) ui.set_focus(nullptr);
    // 前台快速搜索快捷键（默认 Ctrl+S）：直接跳转到「在线搜索」并聚焦搜索框。
    {
        const int search_mod = std::clamp(c.model.ui.fg_shortcuts.modifiers[7], 0, 4);
        const bool allow_search_jump = !modal && !song_menu.active &&
            (search_mod != 0 || (!had_focus_at_start && !c.model.ui.quick_open));
        if (allow_search_jump && fg_shortcut_triggered(ui.input(), c.model.ui.fg_shortcuts, 7)) {
            c.model.ui.quick_open = false;
            c.model.ui.tab = 0;
            focus_input(ui, &c.model.ui.query);
            ui.request_animation_frame();
        }
    }
    if (!modal && !song_menu.active && ui.input().ctrl_of('K')) {
        c.model.ui.quick_open = true; c.model.ui.quick_cursor = 0; c.model.ui.quick_scroll_to_top = true;
        focus_input(ui, &c.model.ui.quick_query);
    }
    if (!modal && !c.model.ui.quick_open && !song_menu.active) {
        if (ui.input().ctrl_of('F')) { if (c.model.ui.tab == 3 && c.model.playlist.open) focus_input(ui, &c.model.ui.playlist_filter); else { c.model.ui.tab = 0; focus_input(ui, &c.model.ui.query); } }
        if (!ui.focused_id() && ui.input().ctrl_of('Z')) undo_last_action();
        if (!ui.focused_id() && ui.input().key_pressed[KEY_F1]) c.model.ui.shortcuts_open = true;
        if (!escape_focus && !ui.focused_id() && ui.input().key_pressed[KEY_ESC] && (!focused_selection || focused_selection->ids.empty())) {
            if (c.model.ui.queue_open || c.model.ui.lyrics_open) c.model.ui.queue_open = c.model.ui.lyrics_open = false;
            else if (c.model.ui.tab == 3 && c.model.playlist.open) playlist_close();
        }
    }
    if (!modal && !c.model.ui.quick_open && ui.pointer_available() && !song_menu.active && ui.input().ctrl_of('O')) choose_local_audio();
    if (!c.model.ui.lyrics_open && g_lyr_layout.owner) { g_lyr_layout = {}; g_lyr_scroll = 0; g_lyr_cur = -1; }
    if (c.model.ui.tab == 2) { c.model.ui.tab = 1; c.model.ui.queue_open = true; c.model.ui.lyrics_open = false; }
    ui.fill_rect({0, 0, c.W, c.H}, c.th.window_bg);
    sidebar(c);

    if (!mobile || split_panel || !panel_open(c)) switch (c.model.ui.tab) {
        case 0: tab_search(c); break;
        case 1: tab_discover(c); break;
        case 3: tab_playlists(c); break;
        case 4: tab_sources(c); break;
        case 6: tab_downloads(c); break;
        case 7: tab_recent(c); break;
        default: tab_settings(c); break;
    }
    if (panel_open(c)) {
        auto* page_selection = row_selection;
        row_selection = nullptr;
        listening_panel(c, {c.W - kPanelWidth, 0, kPanelWidth, c.bar_y});
        if ((!mobile || split_panel) && (!row_selection || !row_selection->selecting)) row_selection = page_selection;
    }
    player_bar(c);
    if (mobile) mobile_nav(c);
    if (touch_input && (modal || song_menu.active)) ui.fill_rect({0, 0, c.W, c.H}, Color(0, 0, 0, 90));
    draw_song_menu(c);
    draw_toast(c);
#ifdef __ANDROID__
    if (c.model.ui.account_site >= 0) mobile_account_dialog(c);
    else
#endif
    if (c.model.ui.close_dialog) close_window_dialog(c);
    else if (c.model.ui.lyric_match_open) lyric_match_dialog(c);
    else if (c.model.ui.restore_preview_open && !error_details.open) restore_preview_dialog(c);
    else if (playback_source_chooser.open) playback_source_dialog(c);
    else if (c.model.ui.source_sub_open && !error_details.open) source_subscription_dialog(c);
    else if (c.model.ui.playlist_add_open) playlist_add_dialog(c);
    else if (c.model.ui.quick_open) quick_search_dialog(c);
    else if (c.model.ui.shortcuts_open) shortcuts_dialog(c);
    else if (artist_chooser.open) artist_chooser_dialog(c);
    else if (!c.model.ui.remove_playlist_key.empty()) remove_playlist_dialog(c);
    else if (error_details.open) error_details_dialog(c);
    else if (c.model.ui.notifications_open) notifications_dialog(c);
    else clear_data_dialog(c);
    // 播放快捷键放在控件处理之后：点击搜索框与空格同帧到达时，搜索框已拿到焦点，
    // 这里的 focused_id() 会阻止空格同时切换播放。
    if (!shortcuts_blocked_at_start && !song_menu.active && !ui.focused_id()) {
        const auto& keys = ui.input();
        const auto& fg = c.model.ui.fg_shortcuts;
        const bool list_owns_vertical = focused_selection && !focused_selection->order.empty();
        bool handled = false;
        if (fg_shortcut_triggered(keys, fg, 0, false)) {
            toggle_pause(); handled = true;
        }
        if (!handled && fg_shortcut_triggered(keys, fg, 1, false)) {
            play_step(-1); handled = true;
        }
        if (!handled && fg_shortcut_triggered(keys, fg, 2, false)) {
            play_step(1); handled = true;
        }
        const bool vol_up_plain_arrow = fg.modifiers[3] == 0 && (fg.keys[3] == 1 || fg.keys[3] == 2);
        if (!handled && !(list_owns_vertical && vol_up_plain_arrow) && fg_shortcut_triggered(keys, fg, 3, true)) {
            set_volume(c.model.ui.volume + 5.0f); handled = true;
        }
        const bool vol_dn_plain_arrow = fg.modifiers[4] == 0 && (fg.keys[4] == 1 || fg.keys[4] == 2);
        if (!handled && !(list_owns_vertical && vol_dn_plain_arrow) && fg_shortcut_triggered(keys, fg, 4, true)) {
            set_volume(c.model.ui.volume - 5.0f); handled = true;
        }
        const bool can_seek = !c.model.playback.now_uid.empty() && c.model.ui.dur_ms > 0;
        if (!handled && can_seek && fg_shortcut_triggered(keys, fg, 5, true)) {
            seek_playback(int(c.model.ui.pos_ms) - 5000); handled = true;
        }
        if (!handled && can_seek && fg_shortcut_triggered(keys, fg, 6, true)) {
            seek_playback(int(c.model.ui.pos_ms) + 5000); handled = true;
        }
        if (handled) ui.request_animation_frame();
    }
    row_clicks.end_frame(ui.raw_input());
    if (!c.model.ui.queue_open) { queue_viewport.visible = false; queue_drag = {}; }
}

#ifdef __ANDROID__
static bool android_back(ViewModel model, aino::Ui& ui) {
    auto& s = model.ui;
    if (ui.dismiss_touch_popup()) return true;
    if (s.account_site >= 0) close_mobile_account();
    else if (song_menu.active) song_menu = {};
    else if (error_details.open) error_details = {};
    else if (artist_chooser.open) artist_chooser = {};
    else if (playback_source_chooser.open) playback_source_chooser = {};
    else if (s.source_sub_open) s.source_sub_open = false;
    else if (s.notifications_open) s.notifications_open = false;
    else if (s.lyric_match_open) s.lyric_match_open = false;
    else if (s.restore_preview_open) s.restore_preview_open = false;
    else if (s.playlist_add_open) s.playlist_add_open = false;
    else if (s.quick_open) s.quick_open = false;
    else if (!s.remove_playlist_key.empty()) s.remove_playlist_key.clear();
    else if (s.clear_action != ClearAction::None) s.clear_action = ClearAction::None;
    else if (row_selection && (row_selection->selecting || !row_selection->ids.empty())) {
        row_selection->selecting = false;
        row_selection->ids.clear();
    }
    else if (s.lyrics_open && s.lyric_tools) s.lyric_tools = false;
    else if (s.queue_open || s.lyrics_open) s.queue_open = s.lyrics_open = false;
    else if (s.tab == 3 && model.playlist.open && s.playlist_manage) s.playlist_manage = false;
    else if (s.tab == 3 && !model.playlist.open && s.library_add_mode >= 0) s.library_add_mode = -1;
    else if (s.tab == 3 && model.playlist.open) playlist_close();
    else if (s.tab == 5 && (s.audio_effects_open || s.update_settings)) s.audio_effects_open = s.update_settings = false;
    else if (s.tab != 1) s.tab = 1;
    else return false;
    ui.set_focus(nullptr);
    return true;
}
#endif

void draw(aino::Ui& ui, ViewModel& model) {
    const float W = ui.width(), H = ui.height();
    // Touch interaction, navigation orientation and header density are independent.
    const auto layout = touch_layout(W, H, model.ui.lyrics_open || model.ui.queue_open);
    landscape = touch_input && layout.landscape;
    split_panel = touch_input && layout.split;
    short_screen = touch_input && layout.compact;
    mobile = touch_input || W < 720.0f;
    page_margin = mobile ? 14.0f : 24.0f;
    kSidebar = touch_input ? layout.rail : mobile ? 0.f : 216.f;
    roomy_player = touch_input && layout.roomy;
    kBarHeight = touch_input ? layout.bar : mobile ? 78.f + kNavHeight : 88.f;
    kPanelWidth = touch_input ? layout.panel : mobile ? W : 320.f;
    Ctx context{ui, ui.theme(), W, H, H - kBarHeight, model.playback, model};
    compose(ui, context);
}
} // namespace player::ui
