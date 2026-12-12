// 播放由 miniaudio 单头库完成；网络与 AAC 转码在后台执行。
#pragma once
#include <memory>
#include <functional>
#include <string>
#include <vector>
#include <cstddef>
#include <array>
#include <optional>
#include <cstdint>
namespace audio {
struct EqualizerSettings {
    bool enabled = false;
    std::array<int, 10> gains_db{};
    int preamp_db = 0;
};
struct MediaInfo {
    bool valid = false;
    int bitrate_kbps = 0;
    int sample_rate = 0;
    int channels = 0;
    long long duration_ms = 0;
};
MediaInfo inspect_mp3(const std::string& path);
/** @brief 返回内置解码器的版本、体积和许可概况，未内置时明确说明。 */
std::string decoder_info();
/** @brief 返回随内置解码器提供的完整许可、来源校验值及构建信息。 */
std::string decoder_license();
bool prepare_file(const std::string& path, std::string& playable, std::string& err, const std::string& conversion_path = {}, const std::function<bool()>& cancelled = {});
struct StreamSpec {
    struct Probe { bool range_supported = false; long long total_bytes = 0; };
    std::string url, local_path;
    std::vector<std::string> headers;
    long long duration_ms = 0, start_ms = 0;
    bool range_allowed = true;
    std::optional<Probe> probe;
};
struct OutputDevice { std::string id, name; bool is_default = false; };
/** @brief 枚举系统播放设备；应在后台执行，返回的 ID 可供 Player 选择。 */
std::vector<OutputDevice> output_devices(std::string& error);
/**
 * @brief 后台网络/解码管线，PCM 容量固定为三秒，音频回调只读取原子环形缓冲。
 *
 * open 在工作线程预缓冲；不能流式读取的容器返回失败，调用方可退回完整文件。
 * cancel 立即发出停止信号；最后一个共享引用释放后交由有界回收线程销毁。
 */
class Stream {
public:
    static std::shared_ptr<Stream> open(StreamSpec spec, std::function<bool()> cancelled, std::string& error,
                                      const std::function<bool()>& startup_cancelled = {});
    ~Stream();
    void cancel();
    bool failed() const;
    /** @brief 已取消的管线不能重新打开；取消与解码失败分别记录。 */
    bool cancelled() const;
    bool buffering() const;
    long long buffered_ms() const;
    std::string error() const;
private:
    Stream();
    struct Impl;
    std::unique_ptr<Impl> impl_;
    friend class Player;
};
/** @brief 退出时等待已取消的流完成回收；须先停止提交播放任务并解除设备对流的引用。 */
void wait_for_stream_cleanup();
/**
 * @brief 持有播放设备、当前音频段及下一曲，设备操作由调用方串行执行。
 *
 * 播放器业务在 UI 线程使用此对象；后台先准备文件或 Stream，再投递给 UI 打开。
 * 音频回调读取内部发布的音频段，不得直接操作业务队列。此类不提供通用的跨线程调用保证。
 */
class Player {
public:
    explicit Player(bool offline = false);
    ~Player();
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;
    bool open(const std::string& path);
    bool open_stream(std::shared_ptr<Stream> stream);
    /** @brief 预备下一曲；非零 token 由 take_transition 原样返回，未认领换段前拒绝覆盖。 */
    bool queue_next(const std::string& path, uint64_t token = 1);
    bool queue_next_stream(std::shared_ptr<Stream> stream, uint64_t token = 1);
    void cancel_next();
    /** @brief 认领实际发生的换段；返回 false 时输出 token 为零。 */
    bool take_transition(uint64_t* token = nullptr);
    void close();
    /** @brief 在所属线程退出 COM 前释放声音及音频引擎；普通切歌仍使用 close。 */
    void shutdown();
    bool play();
    void pause(bool fade = true);
    void resume();
    /** @brief 主线程节拍：淡出结束后释放 WASAPI 设备，避免暂停时常驻 ACTIVE 会话。 */
    void idle_tick();
    /** @brief 是否还有待执行的延迟停设备动作（供后台 tick 决定是否继续唤醒）。 */
    bool needs_idle_tick() const;
    /** @brief 立即停止音频设备但保留引擎与声音，供停止播放/切设备前调用。 */
    void release_device();
    bool is_playing() const;
    bool is_ended() const;
    bool stream_failed() const;
    bool buffering() const;
    long long buffered_ms() const;
    long long position_ms() const;
    long long duration_ms() const;
    void seek_ms(long long ms);
    void set_volume(int volume);
    void set_normalization(bool enabled);
    void set_smoothing(bool enabled);
    void set_sleep_gain(float gain);
    void set_device_pause(bool enabled);
    void set_equalizer(const EqualizerSettings& settings);
    /** @brief 离线引擎按 48 kHz 双声道 float 输出；普通设备模式不能调用。 */
    bool render(float* samples, size_t frames);
    /** @brief 关闭当前引擎并选择设备；空 ID 跟随系统默认，下次 open 时初始化。 */
    void set_device(const std::string& id);
    /** @brief 读取设备通知，UI 线程据此恢复播放，音频回调不接触业务状态。 */
    bool take_device_change();
    bool take_device_fallback();
    /** @brief 返回对象内部错误文本的引用；后续操作或再次读取可更新文本，需要保留时请复制。 */
    const std::string& error() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace audio
