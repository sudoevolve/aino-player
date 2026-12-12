#pragma once
#include "aino.hpp"

#ifdef AINO_PLATFORM_WAYLAND
namespace player {
/** @brief 重建 xdg 角色；部分合成器（Weston）不会对取消映射后的旧角色重新 configure。 */
inline bool recreate_wayland_role(aino::detail::WaylandState *state) {
    using namespace aino::detail;
    wl::destroy(state->decoration);
    wl::destroy(state->toplevel);
    wl::destroy(state->xdg_surface);
    state->configured = false;
    // 默认保留 32px 客户端标题栏；没有 decoration 协议时清成 0 会让标题栏和拖动区消失。
    state->title_height = 32;
    state->xdg_surface = wl::create(state->shell, 2, wl::xdg_surface, state->surface);
    if (!state->xdg_surface) return false;
    static const struct { void (*configure)(void*, wl::Proxy*, uint32_t); } configure{
        [](void* data, wl::Proxy* object, uint32_t serial) {
            auto* s = static_cast<WaylandState*>(data);
            wl::request(object, 4, serial);
            s->configured = true;
            wayland_scale_changed(s);
        }
    };
    wl::listen(state->xdg_surface, configure, state);
    state->toplevel = wl::create(state->xdg_surface, 1, wl::xdg_toplevel);
    if (!state->toplevel) return false;
    static const struct {
        void (*configure)(void*, wl::Proxy*, int32_t, int32_t, wl::Array*);
        void (*close)(void*, wl::Proxy*);
    } toplevel{
        [](void* data, wl::Proxy*, int32_t width, int32_t height, wl::Array* states) {
            auto* s = static_cast<WaylandState*>(data);
            if (width > 0) s->pending_width = width;
            if (height > 0) s->pending_height = height;
            s->maximized = false;
            if (states) for (size_t i = 0; i < states->size / sizeof(uint32_t); ++i)
                if (static_cast<uint32_t*>(states->data)[i] == 1) s->maximized = true;
        },
        [](void* data, wl::Proxy*) {
            auto* s = static_cast<WaylandState*>(data);
            if (s->owner->cfg.close_requested && !s->owner->cfg.close_requested()) return;
            s->owner->running = false;
        }
    };
    wl::listen(state->toplevel, toplevel, state);
    wl::request(state->toplevel, 2, state->owner->cfg.title.c_str());
    wl::request(state->toplevel, 3, state->owner->cfg.app_id.empty() ? "aino" : state->owner->cfg.app_id.c_str());
    wayland_size_hints(state);
    if (state->decoration_manager) {
        state->decoration = wl::create(state->decoration_manager, 1, wl::zxdg_toplevel_decoration_v1, state->toplevel);
        static const struct { void (*configure)(void*, wl::Proxy*, uint32_t); } decoration{
            [](void* data, wl::Proxy*, uint32_t mode) {
                auto* s = static_cast<WaylandState*>(data);
                const int height = mode == 2 ? 0 : 32;
                if (s->title_height != height) {
                    s->title_height = height;
                    wayland_size_hints(s);
                    wayland_scale_changed(s);
                }
            }
        };
        if (state->decoration) {
            wl::listen(state->decoration, decoration, state);
            wl::request(state->decoration, 1, uint32_t(2));
        }
    }
    return true;
}

/** @brief UI 线程控制主表面的映射；隐藏后停止提交 frame，业务节拍由 Window::run 维持。
 * @note 只操作 aino 当前原生窗口状态；升级库时须对照 WaylandState 字段检查。
 */
inline void set_wayland_visibility(aino::Window &window, bool visible) {
    auto *state = static_cast<aino::detail::WaylandState *>(window.impl->native);
    if (!state || visible == state->visible || state->failed)
        return;
    namespace wl = aino::detail::wl;
    if (!visible) {
        wl::local_destroy(state->frame);
        // attach(NULL) + commit：从合成器解除映射。保留 xdg 角色，恢复时直接重挂缓冲区。
        wl::request(state->surface, 1, static_cast<wl::Proxy *>(nullptr), 0, 0);
        wl::request(state->surface, 6);
        state->visible = false;
        state->configured = false;
        state->completed_frame = false;
    } else {
        state->visible = true;
        state->completed_frame = false;
        state->resize_pending = true;
        if (!recreate_wayland_role(state)) {
            aino::detail::wayland_fail(state, "cannot recreate the player window role");
            return;
        }
        wl::request(state->surface, 6);
    }
    aino::detail::wayland_flush(state);
    window.wake();
}
} // namespace player
#endif
