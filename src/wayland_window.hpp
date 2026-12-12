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
        // 角色没有销毁；直接允许下一帧 attach 缓冲区并 commit 映射。
        state->configured = true;
        state->completed_frame = false;
        state->resize_pending = true;
        wl::request(state->surface, 6);
    }
    aino::detail::wayland_flush(state);
    window.wake();
}
} // namespace player
#endif
