#pragma once
#include "aino.hpp"

#ifdef AINO_PLATFORM_WAYLAND
namespace player {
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
        // 角色没有销毁；先空提交触发 compositor 重新 configure，确认后再挂缓冲区，
        // 避免在未确认的 xdg_surface 上提交首帧。
        state->configured = false;
        state->completed_frame = false;
        state->resize_pending = true;
        if (state->toplevel) {
            wl::request(state->toplevel, 2, state->owner->cfg.title.c_str());
            wl::request(state->toplevel, 3, state->owner->cfg.app_id.empty() ? "aino" : state->owner->cfg.app_id.c_str());
            aino::detail::wayland_size_hints(state);
        }
        wl::request(state->surface, 6);
    }
    aino::detail::wayland_flush(state);
    window.wake();
}
} // namespace player
#endif
