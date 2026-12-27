#pragma once
#include <algorithm>

namespace player::ui {
// Logical content bounds after removing system bars and display cutouts.
struct TouchLayout {
    bool landscape, compact, roomy;
    float rail, bar, panel;
    bool split;
};
inline TouchLayout touch_layout(float w, float h, bool panel_open) {
    const bool landscape = w > h && w >= 480;
    const bool roomy = !landscape && h >= 560 && w >= 300;
    const float rail = landscape ? (w >= 960 ? 80.f : 64.f) : 0.f;
    const float bar = landscape ? 64.f : roomy ? 156.f : 132.f;
    // Reserve enough space for playlist controls, navigation and the six source tabs.
    const float remaining = w - rail;
    const bool split = landscape && panel_open && remaining >= 720;
    const float panel = split ? std::clamp(remaining * .39f, 300.f, 420.f) : remaining;
    return {landscape, landscape && h < 500, roomy, rail, bar, panel, split};
}
} // namespace player::ui
