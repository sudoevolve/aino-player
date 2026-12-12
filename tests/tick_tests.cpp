// 独立验证 Window::run 的后台业务节拍：没有持续绘制时仍会按间隔调用 tick。
#define AINO_IMPLEMENTATION
#include "../src/aino.hpp"

#include <cstdio>

int main() {
#ifdef AINO_PLATFORM_X11
    aino::WindowConfig config;
    config.width = 180;
    config.height = 100;
    aino::Window window(config);
    if (!window.ok()) {
        std::fprintf(stderr, "cannot create X11 test window\n");
        return 2;
    }
    int ticks = 0;
    window.set_tick_callback([&] {
        ++ticks;
        if (ticks >= 2) {
            window.close();
            return 0;
        }
        // 第一次返回正间隔，必须依赖 run() 重新排期才能等到第二次。
        return 30;
    });
    window.run([](aino::Ui&) {});
    if (ticks != 2) {
        std::fprintf(stderr, "expected two background ticks, got %d\n", ticks);
        return 1;
    }
    return 0;
#else
    return 0;
#endif
}
