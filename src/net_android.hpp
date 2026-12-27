// Android HTTP 后端：通过 JNI 桥接 Kotlin OkHttpClient，保持与 WinHTTP/libcurl 相同的业务接口。
// 自动使用系统证书、代理与 TLS 1.2/1.3，并原生支持 WebDAV 全部方法（PROPFIND/MKCOL/PUT/OPTIONS 等）。
#pragma once

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "platform.hpp"

namespace net {

inline std::wstring widen(const std::string& s) { return platform::widen(s); }
inline std::string narrow(const std::wstring& s) { return platform::narrow(s); }

inline std::string url_encode(const std::string& s) {
    const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if ((std::isalnum(c) && c < 128) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += char(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

struct Response {
    int status = 0;
    std::string body, content_type, final_url, error, content_range;
    std::vector<std::string> set_cookies;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string location;
    bool ok() const { return error.empty() && status >= 200 && status < 300; }
};

struct Request {
    std::string url, body;
    std::vector<std::string> headers;
    int timeout_ms = 8000;
    bool follow_redirects = true;
    size_t max_body = 8u * 1024 * 1024;
    std::string method{};
    bool script_transport_compatibility = false;
    std::function<bool(const char*, size_t, long long)> stream{};
};

namespace android_bridge {
using ExecutorFn = std::function<Response(const Request&)>;

inline std::mutex& executor_mutex() {
    static std::mutex mu;
    return mu;
}

inline ExecutorFn& executor_slot() {
    static ExecutorFn fn;
    return fn;
}

inline void set_executor(ExecutorFn fn) {
    std::lock_guard<std::mutex> lock(executor_mutex());
    executor_slot() = std::move(fn);
}

inline ExecutorFn get_executor() {
    std::lock_guard<std::mutex> lock(executor_mutex());
    return executor_slot();
}
}  // namespace android_bridge

inline Response execute(const Request& req) {
    Response out;
    if (net::cancelled()) {
        out.error = "请求已取消";
        return out;
    }
    if (!safe_request_headers(req.url, req.headers, req.script_transport_compatibility)) {
        out.error = "网络请求头不合法或不安全";
        return out;
    }
    const auto fn = android_bridge::get_executor();
    if (!fn) {
        out.error = "Android 网络桥未初始化";
        return out;
    }
    return fn(req);
}

class HttpSession {
public:
    HttpSession() = default;
    HttpSession(const HttpSession&) = delete;
    HttpSession& operator=(const HttpSession&) = delete;
    Response execute(const Request& req) { return net::execute(req); }
};

inline Response get(const std::string& url, const std::vector<std::string>& headers = {}, int timeout_ms = 8000) {
    return execute({url, {}, headers, timeout_ms, true});
}

inline Response post(const std::string& url, const std::string& body,
                     const std::vector<std::string>& headers = {}, int timeout_ms = 8000) {
    Request request{url, body, headers, timeout_ms, true};
    request.method = "POST";
    return execute(request);
}

struct AudioProbe {
    bool playable = false;
    std::string final_url, content_type;
    long long total_bytes = 0;
    int status = 0;
    std::string reason;
};

inline AudioProbe probe_audio(const std::string& url, const std::vector<std::string>& headers,
                              int timeout_ms = 6000, size_t sample_bytes = 12) {
    sample_bytes = std::clamp<size_t>(sample_bytes, 12, 64 * 1024);
    AudioProbe out;
    Request req;
    req.url = url;
    req.headers = headers;
    req.timeout_ms = timeout_ms;
    req.follow_redirects = true;
    req.max_body = sample_bytes;
    req.method = "GET";
    req.script_transport_compatibility = true;
    req.headers.push_back("Range: bytes=0-" + std::to_string(sample_bytes - 1));
    const Response resp = execute(req);
    out.status = resp.status;
    out.content_type = resp.content_type;
    out.final_url = resp.final_url.empty() ? url : resp.final_url;
    const auto slash = resp.content_range.find('/');
    if (slash != std::string::npos) {
        try { out.total_bytes = std::stoll(resp.content_range.substr(slash + 1)); } catch (...) {}
    } else if (resp.status == 200) {
        for (const auto& field : resp.headers) if (field.first == "content-length") {
            try { out.total_bytes = std::max(0LL, std::stoll(field.second)); } catch (...) {}
            break;
        }
    }
    const bool status_ok = resp.status == 200 || resp.status == 206;
    const bool bytes_ok = !resp.body.empty() && audio_prefix(resp.body.data(), resp.body.size());
    out.playable = !net::cancelled() && status_ok && bytes_ok;
    if (!out.playable) {
        if (net::cancelled()) out.reason = "音频加载已取消";
        else if (!resp.error.empty()) out.reason = resp.error;
        else out.reason = "取流失败 HTTP " + std::to_string(out.status);
    }
    return out;
}

inline bool download(const std::string& url, const std::string& path, const std::vector<std::string>& headers,
                     const std::function<void(long long, long long)>& progress, const std::atomic<bool>& cancel,
                     std::string& err, int timeout_ms = 20000,
                     const std::function<bool(const char*, size_t)>& sink = {}) {
    if (cancel.load() || net::cancelled()) {
        err = "已取消";
        return false;
    }
    Request req;
    req.url = url;
    req.headers = headers;
    req.timeout_ms = timeout_ms;
    req.follow_redirects = true;
    err.clear();
    req.max_body = 4096;
    req.method = "GET";
    req.script_transport_compatibility = true;
    // OkHttp 同步回调分块写入，避免将整个音频放进 Java 堆或截断无损文件。
    std::unique_ptr<std::FILE, decltype(&std::fclose)> file(nullptr, &std::fclose);
    if (!sink) {
        file.reset(platform::fopen(path, "wb"));
        if (!file) { err = "无法创建临时文件"; return false; }
    }
    long long received = 0;
    req.stream = [&](const char* data, size_t size, long long total) {
        if (cancel.load() || net::cancelled()) return false;
        if (sink ? !sink(data, size) : std::fwrite(data, 1, size, file.get()) != size) {
            err = "音频流已停止或写入失败";
            return false;
        }
        received += static_cast<long long>(size);
        if (progress) progress(received, std::max(0LL, total));
        return true;
    };
    const Response resp = execute(req);
    const bool closed = !file || std::fclose(file.release()) == 0;
    if (cancel.load() || net::cancelled()) err = "已取消";
    else if (!closed) err = "文件写入失败";
    else if (!resp.error.empty() && err.empty()) err = resp.error;
    else if (!received || (resp.status != 200 && resp.status != 206)) err = "下载失败 HTTP " + std::to_string(resp.status);
    if (!err.empty() && !sink) platform::remove(path);
    return err.empty();
}

}  // namespace net
