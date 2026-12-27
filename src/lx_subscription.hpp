// lx_subscription.hpp —— 第三方音源在线源码链接拉取与订阅管理
//
// 支持任意返回落雪（LX Music）音源 JS 的 HTTP(S) 直链（含无 .js 后缀接口，如 /script）：
//   * 校验链接协议与响应内容，拒绝 HTML 页面或 JSON 错误报文，不覆盖已有正常脚本
//   * 支持 ETag / Last-Modified 条件请求（304 Not Modified）避免重复拉取与初始化
//   * 写入磁盘前先用 QuickJS（lx::Script）完成加载与初始化验证，再原子落盘并热替换
//   * 持久化到配置目录 source-subscriptions.json，保留原文件防损坏语义
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "json.hpp"
#include "lxsource.hpp"
#include "net.hpp"
#include "platform.hpp"

namespace lx::sub {

inline constexpr char kSixSourceUrl[] = "https://hebijunge.github.io/musicfree-plugins/plugins/lx.plugin.js";

constexpr size_t kMaxScriptBytes = 8u * 1024u * 1024u;
constexpr size_t kMaxStoreBytes = 2u * 1024u * 1024u;
constexpr size_t kMaxSubscriptions = 256;

struct Subscription {
    std::string id;
    std::string url;
    std::string name;
    std::string version;
    std::string author;
    std::string description;
    std::string homepage;
    std::string file;          // 仅文件名（位于 lx::default_dir() 下）
    std::string etag;
    std::string last_modified;
    std::string fingerprint;   // 本地脚本内容 MD5
    long long added_at = 0;    // Unix 秒
    long long updated_at = 0;  // 最近一次内容写入时间（Unix 秒）
    long long checked_at = 0;  // 最近一次检查时间（Unix 秒）
    std::string last_status;
    bool last_ok = true;
    bool enabled = true;
};

struct FetchResult {
    enum class Status { Updated, Unchanged, Failed };
    Status status = Status::Failed;
    std::string body;
    std::string etag;
    std::string last_modified;
    std::string content_disposition;
    std::string final_url;
    std::string error;
    int http_status = 0;
};

struct SyncOutcome {
    enum class Kind { Imported, Updated, Unchanged, Failed };
    Kind kind = Kind::Failed;
    Subscription entry;
    std::string message;
    std::string error;
    int platform_count = 0;
};

inline long long now_seconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

inline std::string format_timestamp(long long epoch_seconds) {
    if (epoch_seconds <= 0) return "尚未更新";
    const std::time_t tt = static_cast<std::time_t>(epoch_seconds);
    std::tm tm_val{};
#ifdef _WIN32
    if (localtime_s(&tm_val, &tt) != 0) return "未知时间";
#else
    if (!localtime_r(&tt, &tm_val)) return "未知时间";
#endif
    char buf[64];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02d %02d:%02d",
                  tm_val.tm_year + 1900, tm_val.tm_mon + 1, tm_val.tm_mday,
                  tm_val.tm_hour, tm_val.tm_min);
    return buf;
}

inline std::string trim_ascii(const std::string& input) {
    size_t begin = 0, end = input.size();
    while (begin < end && (input[begin] == ' ' || input[begin] == '\t' || input[begin] == '\r' || input[begin] == '\n'))
        ++begin;
    while (end > begin && (input[end - 1] == ' ' || input[end - 1] == '\t' || input[end - 1] == '\r' || input[end - 1] == '\n'))
        --end;
    return input.substr(begin, end - begin);
}

inline std::string lower_ascii(std::string text) {
    for (char& ch : text)
        if (ch >= 'A' && ch <= 'Z') ch = char(ch - 'A' + 'a');
    return text;
}

inline bool safe_header_value(const std::string& value) {
    if (value.empty() || value.size() > 512) return false;
    for (unsigned char ch : value)
        if (ch == '\r' || ch == '\n' || ch == '\0') return false;
    return true;
}

inline bool normalize_url(const std::string& raw, std::string& out, std::string& error) {
    std::string trimmed = trim_ascii(raw);
    if (trimmed.empty()) { error = "请输入音源源码链接"; return false; }
    if (trimmed.size() > 2048) { error = "音源链接过长（最多 2048 字符）"; return false; }
    for (unsigned char ch : trimmed) {
        if (ch <= 0x20 || ch == 0x7F) {
            error = "音源链接不能包含空白或控制字符";
            return false;
        }
    }
    const auto scheme_end = trimmed.find("://");
    if (scheme_end == std::string::npos) {
        error = "链接须以 http:// 或 https:// 开头";
        return false;
    }
    const std::string scheme = lower_ascii(trimmed.substr(0, scheme_end));
    if (scheme != "http" && scheme != "https") {
        error = "仅支持 http:// 或 https:// 音源链接";
        return false;
    }
    const size_t host_begin = scheme_end + 3;
    const size_t host_end = trimmed.find_first_of("/?#", host_begin);
    const std::string authority = trimmed.substr(host_begin,
        host_end == std::string::npos ? std::string::npos : host_end - host_begin);
    if (authority.empty() || authority.front() == ':' || authority.front() == '.') {
        error = "音源链接缺少有效域名或主机地址";
        return false;
    }
    out = scheme + trimmed.substr(scheme_end);
    return true;
}

inline std::string response_header(const net::Response& response, const char* lower_key) {
    std::string found;
    for (const auto& kv : response.headers) {
        if (lower_ascii(kv.first) == lower_key) found = kv.second;
    }
    return trim_ascii(found);
}

inline std::string extract_disposition_filename(const std::string& header) {
    if (header.empty()) return {};
    const std::string lower = lower_ascii(header);
    size_t pos = lower.find("filename*=");
    if (pos != std::string::npos) {
        std::string val = header.substr(pos + 10);
        const auto semi = val.find(';');
        if (semi != std::string::npos) val.resize(semi);
        val = trim_ascii(val);
        const auto quote2 = val.rfind("''");
        if (quote2 != std::string::npos) val = val.substr(quote2 + 2);
        if (val.size() >= 2 && val.front() == '"' && val.back() == '"') val = val.substr(1, val.size() - 2);
        // 简单解码 %XX（UTF-8 文件名）
        std::string decoded;
        for (size_t i = 0; i < val.size(); ++i) {
            if (val[i] == '%' && i + 2 < val.size()) {
                auto hex = [](char c) -> int {
                    if (c >= '0' && c <= '9') return c - '0';
                    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                    return -1;
                };
                const int hi = hex(val[i + 1]), lo = hex(val[i + 2]);
                if (hi >= 0 && lo >= 0) {
                    decoded += char((hi << 4) | lo);
                    i += 2;
                    continue;
                }
            }
            decoded += val[i];
        }
        if (!decoded.empty()) return decoded;
    }
    pos = lower.find("filename=");
    if (pos != std::string::npos) {
        std::string val = header.substr(pos + 9);
        const auto semi = val.find(';');
        if (semi != std::string::npos) val.resize(semi);
        val = trim_ascii(val);
        if (val.size() >= 2 && val.front() == '"' && val.back() == '"') val = val.substr(1, val.size() - 2);
        return val;
    }
    return {};
}

inline void extract_url_parts(const std::string& url, std::string& host, std::string& leaf) {
    host.clear();
    leaf.clear();
    const auto scheme_end = url.find("://");
    if (scheme_end == std::string::npos) return;
    const size_t host_begin = scheme_end + 3;
    const size_t path_begin = url.find('/', host_begin);
    const size_t query_begin = url.find_first_of("?#", host_begin);
    const size_t host_end = std::min(path_begin, query_begin);
    host = url.substr(host_begin, host_end == std::string::npos ? std::string::npos : host_end - host_begin);
    const auto colon = host.find(':');
    if (colon != std::string::npos) host.resize(colon);
    if (path_begin != std::string::npos && path_begin < query_begin) {
        const std::string path = url.substr(path_begin,
            query_begin == std::string::npos ? std::string::npos : query_begin - path_begin);
        const auto slash = path.rfind('/');
        if (slash != std::string::npos && slash + 1 < path.size()) leaf = path.substr(slash + 1);
    }
}

inline std::string sanitize_stem(const std::string& raw) {
    std::string out;
    out.reserve(std::min<size_t>(raw.size(), 64));
    bool last_sep = false;
    for (unsigned char ch : raw) {
        if (ch < 0x20 || ch == 0x7F || ch == '<' || ch == '>' || ch == ':' || ch == '"' ||
            ch == '/' || ch == '\\' || ch == '|' || ch == '?' || ch == '*') {
            if (!last_sep && !out.empty()) { out += '_'; last_sep = true; }
            continue;
        }
        if (ch == ' ' || ch == '\t') {
            if (!last_sep && !out.empty()) { out += '_'; last_sep = true; }
            continue;
        }
        out += char(ch);
        last_sep = (ch == '_');
    }
    while (!out.empty() && (out.front() == '.' || out.front() == '_' || out.front() == '-')) out.erase(out.begin());
    while (!out.empty() && (out.back() == '.' || out.back() == '_' || out.back() == ' ')) out.pop_back();
    if (out.size() > 60) {
        size_t cut = 60;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;
        out.resize(cut);
        while (!out.empty() && (out.back() == '.' || out.back() == '_')) out.pop_back();
    }
    if (out.empty()) return "source";
    const std::string low = lower_ascii(out);
    if (low == "con" || low == "prn" || low == "aux" || low == "nul" ||
        (low.size() == 4 && (low.rfind("com", 0) == 0 || low.rfind("lpt", 0) == 0) &&
         low[3] >= '1' && low[3] <= '9')) {
        return "sub_" + out;
    }
    return out;
}

inline std::string strip_js_ext(std::string name) {
    if (name.size() > 3 && lower_ascii(name.substr(name.size() - 3)) == ".js")
        name.resize(name.size() - 3);
    return name;
}

inline bool is_generic_leaf(const std::string& stem) {
    const std::string low = lower_ascii(stem);
    return low.empty() || low == "script" || low == "index" || low == "latest" ||
           low == "source" || low == "raw" || low == "download" || low == "music";
}

inline std::string choose_filename(const std::string& dir, const std::string& url,
                                   const std::string& header_name, const std::string& disposition,
                                   const std::string& content_md5,
                                   const std::set<std::string>& claimed_keys) {
    std::string candidate_stem;
    if (!header_name.empty()) {
        candidate_stem = sanitize_stem(strip_js_ext(header_name));
    }
    if (candidate_stem.empty() || candidate_stem == "source") {
        const std::string disp_name = extract_disposition_filename(disposition);
        if (!disp_name.empty()) candidate_stem = sanitize_stem(strip_js_ext(disp_name));
    }
    if (candidate_stem.empty() || candidate_stem == "source") {
        std::string host, leaf;
        extract_url_parts(url, host, leaf);
        const std::string leaf_stem = sanitize_stem(strip_js_ext(leaf));
        if (!is_generic_leaf(leaf_stem)) candidate_stem = leaf_stem;
        else if (!host.empty()) candidate_stem = sanitize_stem(host + "_" + (leaf_stem.empty() ? "script" : leaf_stem));
        else candidate_stem = "source";
    }
    const auto can_use = [&](const std::string& filename) -> bool {
        const std::string key = lx::Engine::canonical_file_key(filename);
        if (claimed_keys.count(key)) return false;
        const std::string full = platform::join(dir, filename);
        if (!platform::exists(full)) return true;
        // 若磁盘上已有同名文件且内容完全一致、又未被其他订阅占用，直接复用避免产生重复副本。
        if (!content_md5.empty()) {
            std::ifstream in(std::filesystem::u8path(full), std::ios::binary);
            if (in) {
                std::string existing;
                char buf[8192];
                while (in && existing.size() <= kMaxScriptBytes) {
                    in.read(buf, sizeof buf);
                    existing.append(buf, size_t(in.gcount()));
                }
                if (!in.bad() && lx::detail::md5_hex(existing) == content_md5) return true;
            }
        }
        return false;
    };
    const std::string base = candidate_stem + ".js";
    if (can_use(base)) return base;
    const std::string short_hash = lx::detail::md5_hex(url).substr(0, 8);
    const std::string hashed = candidate_stem + "_" + short_hash + ".js";
    if (can_use(hashed)) return hashed;
    for (int i = 2; i <= 99; ++i) {
        const std::string numbered = candidate_stem + "_" + short_hash + "_" + std::to_string(i) + ".js";
        if (can_use(numbered)) return numbered;
    }
    return "sub_" + short_hash + ".js";
}

inline bool validate_script_payload(const net::Response& response, std::string& clean_body, std::string& error) {
    if (!response.error.empty()) {
        error = "网络请求失败：" + response.error;
        return false;
    }
    if (response.status != 200) {
        error = "服务器返回 HTTP " + std::to_string(response.status);
        if (response.status == 401 || response.status == 403) error += "（可能需要鉴权参数或链接已失效）";
        else if (response.status == 404) error += "（链接不存在）";
        else if (response.status == 429) error += "（请求过于频繁，请稍后重试）";
        return false;
    }
    if (response.body.empty()) {
        error = "链接返回内容为空";
        return false;
    }
    if (response.body.size() > kMaxScriptBytes) {
        error = "音源脚本超过 8 MiB 上限";
        return false;
    }
    const std::string ct = lower_ascii(response.content_type);
    if (ct.find("text/html") != std::string::npos || ct.find("application/xhtml") != std::string::npos) {
        error = "链接返回的是 HTML 网页而非音源源码，请填写 JS 直链";
        return false;
    }
    size_t offset = 0;
    while (offset + 3 <= response.body.size() &&
           response.body.compare(offset, 3, "\xEF\xBB\xBF") == 0) {
        offset += 3;
    }
    const std::string stripped = offset > 0 ? response.body.substr(offset) : response.body;
    const size_t first = stripped.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        error = "链接返回内容为空白";
        return false;
    }
    if (stripped[first] == '<') {
        error = "链接返回的是 HTML/XML 内容而非音源脚本";
        return false;
    }
    if (stripped[first] == '{' || stripped[first] == '[') {
        js::Value parsed;
        if (js::parse(stripped, parsed, false)) {
            if (parsed["plugins"].is_array()) {
                error = "这是插件清单，请改用 LX 单文件 JS 链接。MusicFree 插件格式不兼容";
                return false;
            }
            std::string detail;
            if (parsed.is_object()) {
                detail = parsed["message"].str(parsed["msg"].str(parsed["error"].str()));
            }
            error = "链接返回了 JSON 响应而非音源脚本" + (detail.empty() ? std::string() : ("：" + detail));
            return false;
        }
    }
    clean_body = stripped;
    return true;
}

inline FetchResult fetch_script(const std::string& url,
                                const std::string& etag = {},
                                const std::string& last_modified = {},
                                bool allow_conditional = false,
                                int timeout_ms = 15000) {
    FetchResult result;
    net::Request req;
    req.url = url;
    req.timeout_ms = timeout_ms;
    req.follow_redirects = true;
    req.max_body = kMaxScriptBytes;
    req.headers = {
        "User-Agent: Aino-Player",
        "Accept: application/javascript, text/javascript, text/plain, */*",
        "Cache-Control: no-cache"
    };
    if (allow_conditional) {
        if (safe_header_value(etag)) req.headers.push_back("If-None-Match: " + etag);
        if (safe_header_value(last_modified)) req.headers.push_back("If-Modified-Since: " + last_modified);
    }
    const net::Response response = net::execute(req);
    result.http_status = response.status;
    result.final_url = response.final_url;
    result.etag = response_header(response, "etag");
    result.last_modified = response_header(response, "last-modified");
    result.content_disposition = response_header(response, "content-disposition");

    if (allow_conditional && response.error.empty() && response.status == 304) {
        result.status = FetchResult::Status::Unchanged;
        return result;
    }
    std::string clean_body, err;
    if (!validate_script_payload(response, clean_body, err)) {
        result.status = FetchResult::Status::Failed;
        result.error = std::move(err);
        return result;
    }
    result.status = FetchResult::Status::Updated;
    result.body = std::move(clean_body);
    return result;
}

inline bool write_file_atomic(const std::string& path, const std::string& bytes, std::string& error) {
    const std::string temporary = path + ".download";
    std::FILE* out = platform::fopen(temporary, "wb");
    if (!out) {
        error = "无法写入目标文件";
        return false;
    }
    const bool written = std::fwrite(bytes.data(), 1, bytes.size(), out) == bytes.size() &&
                         !std::ferror(out) && platform::flush_file(out);
    const bool closed = std::fclose(out) == 0;
    const bool replaced = written && closed && platform::replace_file(temporary, path);
    if (!replaced) {
        platform::remove(temporary);
        error = "保存文件失败";
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- 订阅持久化存储

class Store {
public:
    explicit Store(std::string file_path = {}) : custom_path_(std::move(file_path)) {}

    static Store& instance() {
        static Store store;
        return store;
    }

    unsigned revision() const { return revision_.load(); }

    bool load() {
        std::call_once(load_once_, [this] { load_locked_initial(); });
        std::lock_guard<std::mutex> lock(mu_);
        return writable_;
    }

    std::string store_error() const {
        std::lock_guard<std::mutex> lock(mu_);
        return error_;
    }

    std::vector<Subscription> list() {
        load();
        std::lock_guard<std::mutex> lock(mu_);
        return items_;
    }

    bool bundled_seen() {
        load();
        std::lock_guard<std::mutex> lock(mu_);
        return bundled_seen_;
    }

    bool auto_update_on_start() {
        load();
        std::lock_guard<std::mutex> lock(mu_);
        return auto_update_on_start_;
    }

    bool set_auto_update_on_start(bool enabled, std::string& error) {
        if (!load()) { error = store_error(); return false; }
        std::lock_guard<std::mutex> io_lock(io_mu_);
        std::vector<Subscription> snapshot;
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (auto_update_on_start_ == enabled) return true;
            snapshot = items_;
        }
        if (!save_disk(snapshot, enabled, error)) return false;
        {
            std::lock_guard<std::mutex> lock(mu_);
            auto_update_on_start_ = enabled;
            ++revision_;
        }
        return true;
    }

    bool find_by_url(const std::string& url, Subscription& out) {
        load();
        std::lock_guard<std::mutex> lock(mu_);
        for (const auto& item : items_) {
            if (item.url == url) { out = item; return true; }
        }
        return false;
    }

    bool find_by_id(const std::string& id, Subscription& out) {
        load();
        std::lock_guard<std::mutex> lock(mu_);
        for (const auto& item : items_) {
            if (item.id == id) { out = item; return true; }
        }
        return false;
    }

    std::set<std::string> claimed_file_keys(const std::string& exclude_id = {}) {
        load();
        std::lock_guard<std::mutex> lock(mu_);
        std::set<std::string> out;
        for (const auto& item : items_) {
            if (!exclude_id.empty() && item.id == exclude_id) continue;
            if (!item.file.empty()) out.insert(lx::Engine::canonical_file_key(item.file));
        }
        return out;
    }

    std::map<std::string, Subscription> by_file_key() {
        load();
        std::lock_guard<std::mutex> lock(mu_);
        std::map<std::string, Subscription> out;
        for (const auto& item : items_) {
            if (!item.file.empty()) out[lx::Engine::canonical_file_key(item.file)] = item;
        }
        return out;
    }

    bool upsert(const Subscription& entry, std::string& error) {
        if (!load()) { error = store_error(); return false; }
        std::lock_guard<std::mutex> io_lock(io_mu_);
        std::vector<Subscription> next;
        bool auto_update = false;
        {
            std::lock_guard<std::mutex> lock(mu_);
            next = items_;
            auto_update = auto_update_on_start_;
        }
        bool replaced = false;
        for (auto& item : next) {
            if ((!entry.id.empty() && item.id == entry.id) || item.url == entry.url) {
                item = entry;
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            if (next.size() >= kMaxSubscriptions) {
                error = "订阅数量已达到上限（256 个）";
                return false;
            }
            next.push_back(entry);
        }
        const bool seen = bundled_seen() || entry.url == kSixSourceUrl;
        if (!save_disk(next, auto_update, error, seen)) return false;
        {
            std::lock_guard<std::mutex> lock(mu_);
            items_ = std::move(next);
            bundled_seen_ = seen;
            ++revision_;
        }
        return true;
    }

    bool remove_by_id(const std::string& id, Subscription* removed, std::string& error) {
        if (!load()) { error = store_error(); return false; }
        std::lock_guard<std::mutex> io_lock(io_mu_);
        std::vector<Subscription> next;
        bool auto_update = false;
        {
            std::lock_guard<std::mutex> lock(mu_);
            next = items_;
            auto_update = auto_update_on_start_;
        }
        auto it = std::find_if(next.begin(), next.end(), [&](const Subscription& s) { return s.id == id; });
        if (it == next.end()) {
            error = "未找到该订阅记录";
            return false;
        }
        Subscription copy = *it;
        next.erase(it);
        if (!save_disk(next, auto_update, error)) return false;
        {
            std::lock_guard<std::mutex> lock(mu_);
            items_ = std::move(next);
            ++revision_;
        }
        if (removed) *removed = std::move(copy);
        return true;
    }

private:
    std::string store_path() const {
        if (!custom_path_.empty()) return custom_path_;
        const std::string dir = platform::config_dir();
        return dir.empty() ? std::string() : platform::join(dir, "source-subscriptions.json");
    }

    void load_locked_initial() {
        const std::string path = store_path();
        if (path.empty()) {
            std::lock_guard<std::mutex> lock(mu_);
            writable_ = false;
            error_ = "无法访问配置目录，不能读取订阅列表";
            return;
        }
        if (!platform::exists(path)) return;
        const long long size = platform::file_size(path);
        if (size <= 0 || size > static_cast<long long>(kMaxStoreBytes)) {
            std::lock_guard<std::mutex> lock(mu_);
            writable_ = false;
            error_ = "订阅记录文件损坏或过大，已保留原文件 source-subscriptions.json";
            return;
        }
        std::ifstream input(std::filesystem::u8path(path), std::ios::binary);
        std::string text(size_t(size), '\0');
        input.read(text.data(), std::streamsize(size));
        js::Value root;
        if (!input || input.gcount() != size || !js::parse(text, root) || !root.is_object() ||
            root["version"].integer() != 1 || !root["subscriptions"].is_array() ||
            root["subscriptions"].size() > kMaxSubscriptions) {
            std::lock_guard<std::mutex> lock(mu_);
            writable_ = false;
            error_ = "订阅记录格式无效，已保留原文件 source-subscriptions.json";
            return;
        }
        std::vector<Subscription> loaded;
        for (const auto& row : root["subscriptions"].array) {
            if (!row.is_object()) continue;
            Subscription s;
            s.id = row["id"].str();
            s.url = row["url"].str();
            s.name = row["name"].str();
            s.version = row["version"].str();
            s.author = row["author"].str();
            s.description = row["description"].str();
            s.homepage = row["homepage"].str();
            s.file = row["file"].str();
            s.etag = row["etag"].str();
            s.last_modified = row["last_modified"].str();
            s.fingerprint = row["fingerprint"].str();
            s.added_at = row["added_at"].integer();
            s.updated_at = row["updated_at"].integer();
            s.checked_at = row["checked_at"].integer();
            s.last_status = row["last_status"].str();
            s.last_ok = row["last_ok"].is_null() ? true : row["last_ok"].truthy();
            s.enabled = row["enabled"].is_null() ? true : row["enabled"].truthy();
            // 仅接受安全文件名与有效链接，忽略脏条目
            const auto fpath = std::filesystem::u8path(s.file);
            std::string clean_url, url_err;
            if (!normalize_url(s.url, clean_url, url_err) || s.file.empty() || fpath.has_root_path() ||
                fpath.filename() != fpath || !lx::script_file(fpath))
                continue;
            s.url = std::move(clean_url);
            if (s.id.empty()) s.id = lx::detail::md5_hex(s.url).substr(0, 16);
            if (s.name.empty()) s.name = strip_js_ext(s.file);
            loaded.push_back(std::move(s));
        }
        std::lock_guard<std::mutex> lock(mu_);
        auto_update_on_start_ = root["auto_update_on_start"].truthy();
        // An explicit unsubscribe must survive a restart, including after upgrading an old store.
        bundled_seen_ = root["hebijunge_seen"].truthy() || std::any_of(loaded.begin(), loaded.end(),
            [](const auto& item) { return item.url == kSixSourceUrl; });
        items_ = std::move(loaded);
        ++revision_;
    }

    bool save_disk(const std::vector<Subscription>& entries, bool auto_update, std::string& error, bool seen = false) const {
        const std::string path = store_path();
        if (path.empty()) {
            error = "无法访问配置目录";
            return false;
        }
        std::string json = "{\"version\":1,\"auto_update_on_start\":";
        json += auto_update ? "true" : "false";
        if (seen || bundled_seen_) json += ",\"hebijunge_seen\":true";
        json += ",\"subscriptions\":[";
        for (size_t i = 0; i < entries.size(); ++i) {
            if (i) json += ',';
            const auto& s = entries[i];
            json += "{\"id\":" + lx::detail::js_quote(s.id) +
                    ",\"url\":" + lx::detail::js_quote(s.url) +
                    ",\"name\":" + lx::detail::js_quote(s.name) +
                    ",\"version\":" + lx::detail::js_quote(s.version) +
                    ",\"author\":" + lx::detail::js_quote(s.author) +
                    ",\"description\":" + lx::detail::js_quote(s.description) +
                    ",\"homepage\":" + lx::detail::js_quote(s.homepage) +
                    ",\"file\":" + lx::detail::js_quote(s.file) +
                    ",\"etag\":" + lx::detail::js_quote(s.etag) +
                    ",\"last_modified\":" + lx::detail::js_quote(s.last_modified) +
                    ",\"fingerprint\":" + lx::detail::js_quote(s.fingerprint) +
                    ",\"added_at\":" + std::to_string(s.added_at) +
                    ",\"updated_at\":" + std::to_string(s.updated_at) +
                    ",\"checked_at\":" + std::to_string(s.checked_at) +
                    ",\"last_status\":" + lx::detail::js_quote(s.last_status) +
                    ",\"last_ok\":" + std::string(s.last_ok ? "true" : "false") +
                    ",\"enabled\":" + std::string(s.enabled ? "true" : "false") + "}";
        }
        json += "]}\n";
        if (json.size() > kMaxStoreBytes) {
            error = "订阅列表数据超过 2 MiB 上限";
            return false;
        }
        const std::string temporary = path + ".tmp";
        std::FILE* output = platform::fopen(temporary, "wb");
        bool ok = false;
        if (output) {
            const bool written = std::fwrite(json.data(), 1, json.size(), output) == json.size() &&
                                 !std::ferror(output) && platform::flush_file(output);
            const bool closed = std::fclose(output) == 0;
            ok = written && closed && platform::replace_file(temporary, path);
        }
        if (!ok) {
            platform::remove(temporary);
            error = "保存订阅列表失败，原文件已保留";
            return false;
        }
        return true;
    }

    std::string custom_path_;
    mutable std::mutex mu_;
    std::mutex io_mu_;
    std::once_flag load_once_;
    std::vector<Subscription> items_;
    bool auto_update_on_start_ = false;
    bool bundled_seen_ = false;
    bool writable_ = true;
    std::string error_;
    std::atomic<unsigned> revision_{0};
};

// 从单个链接拉取、校验、原子写入并热加载到 lx::Engine。
// 若 existing 非空，则按更新订阅模式执行（复用原文件名与条件请求头）；
// 若 existing 为空，则按新链接导入执行（save_subscription=true 时写入订阅表）。
inline SyncOutcome pull_and_install(const std::string& raw_url,
                                    bool save_subscription,
                                    const std::string& dir,
                                    lx::Engine& engine,
                                    Store& store,
                                    const Subscription* existing = nullptr,
                                    const char* bundled = nullptr, size_t bundled_size = 0) {
    SyncOutcome out;
    if (dir.empty()) {
        out.error = "无法访问用户音源目录";
        return out;
    }
    if (!platform::make_dirs(dir)) {
        out.error = "无法创建用户音源目录";
        return out;
    }

    std::string url, norm_err;
    if (!normalize_url(raw_url, url, norm_err)) {
        out.error = norm_err;
        return out;
    }

    Subscription sub;
    bool is_existing = false;
    if (existing) {
        sub = *existing;
        is_existing = true;
    } else if (store.find_by_url(url, sub)) {
        is_existing = true;
    } else {
        sub.id = lx::detail::md5_hex(url).substr(0, 16);
        sub.url = url;
        sub.added_at = now_seconds();
    }

    const long long now = now_seconds();
    const std::string existing_path = !sub.file.empty() ? platform::join(dir, sub.file) : std::string();
    const bool local_exists = !existing_path.empty() && platform::exists(existing_path);
    const std::string loaded_fp = !sub.file.empty() ? engine.script_fingerprint(sub.file) : std::string();

    const bool use_conditional = is_existing && local_exists &&
        (!sub.etag.empty() || !sub.last_modified.empty());
    FetchResult fetched;
    if (bundled) {
        if (url != kSixSourceUrl || is_existing) { out.error = "该订阅已存在或链接不匹配"; return out; }
        fetched.body.assign(bundled, bundled_size);
        fetched.status = FetchResult::Status::Updated;
    } else {
        fetched = fetch_script(url, sub.etag, sub.last_modified, use_conditional);
    }

    auto record_failure = [&](const std::string& reason) {
        out.kind = SyncOutcome::Kind::Failed;
        out.error = reason;
        if (is_existing) {
            sub.checked_at = now;
            sub.last_ok = false;
            sub.last_status = "失败：" + reason;
            std::string save_err;
            store.upsert(sub, save_err);
            out.entry = sub;
        }
    };

    if (fetched.status == FetchResult::Status::Failed) {
        record_failure(fetched.error.empty() ? "拉取音源源码失败" : fetched.error);
        return out;
    }

    if (fetched.status == FetchResult::Status::Unchanged) {
        // 304 Not Modified：本地文件仍在，但若未加载到引擎（例如被移除或之前失败），帮用户重新加载。
        if (loaded_fp.empty() && local_exists) {
            const int loaded = engine.load_files(dir, {sub.file});
            if (loaded <= 0) {
                record_failure("远端无更新，但本地脚本重新初始化失败");
                return out;
            }
        }
        sub.checked_at = now;
        sub.last_ok = true;
        sub.last_status = "已是最新";
        if (!fetched.etag.empty()) sub.etag = fetched.etag;
        if (!fetched.last_modified.empty()) sub.last_modified = fetched.last_modified;
        if (is_existing || save_subscription) {
            std::string save_err;
            if (!store.upsert(sub, save_err)) {
                out.kind = SyncOutcome::Kind::Failed;
                out.error = save_err;
                return out;
            }
        }
        out.kind = SyncOutcome::Kind::Unchanged;
        out.entry = sub;
        out.message = "已是最新：" + (sub.name.empty() ? sub.file : sub.name);
        return out;
    }

    const std::string body_md5 = lx::detail::md5_hex(fetched.body);
    const auto head = lx::parse_header(fetched.body);
    const auto head_str = [&](const char* key) -> std::string {
        const auto it = head.find(key);
        return it == head.end() ? std::string() : it->second;
    };
    const std::string header_name = head_str("name");
    const std::string header_ver = head_str("version");
    const std::string header_author = head_str("author");
    const std::string header_desc = head_str("description");
    const std::string header_home = head_str("homepage");

    // 确定目标文件名（已订阅条目保持原文件名，不产生副本）
    std::string target_file = sub.file;
    // 在线获取保留独立的固定文件名，之后转为订阅时沿用同一份文件。
    if (bundled) target_file = "lx_hebijunge.js";
    if (target_file.empty() && url == kSixSourceUrl) {
        const std::string bundled_file = "lx_hebijunge.js";
        const auto path = platform::join(dir, bundled_file);
        const auto claimed = store.claimed_file_keys({});
        if (!claimed.count(lx::Engine::canonical_file_key(bundled_file)) &&
            (!platform::exists(path) || engine.script_fingerprint(bundled_file) == body_md5))
            target_file = bundled_file;
        else if (!claimed.count(lx::Engine::canonical_file_key(bundled_file))) {
            std::ifstream old(platform::fs::u8path(path), std::ios::binary);
            std::string prefix(4096, '\0');
            old.read(prefix.data(), std::streamsize(prefix.size()));
            prefix.resize(size_t(old.gcount()));
            const auto header = lx::parse_header(prefix);
            const auto author = header.find("author"), name = header.find("name");
            if (author != header.end() && author->second == "hebijunge" &&
                name != header.end() && name->second == "六源合一") target_file = bundled_file;
        }
    }
    if (target_file.empty()) {
        const auto claimed = store.claimed_file_keys(is_existing ? sub.id : std::string());
        target_file = choose_filename(dir, url, header_name, fetched.content_disposition, body_md5, claimed);
    }
    const std::string dest_path = platform::join(dir, target_file);
    const bool target_exists = platform::exists(dest_path);
    const std::string target_loaded_fp = engine.script_fingerprint(target_file);
    if (bundled && target_exists && target_loaded_fp != body_md5) {
        out.error = "保留本地同名音源，未覆盖";
        return out;
    }

    // 若内容与当前已加载脚本完全一致，无需重复 QuickJS 初始化和重写磁盘。
    if (target_exists && !target_loaded_fp.empty() && target_loaded_fp == body_md5) {
        sub.file = target_file;
        if (!header_name.empty()) sub.name = header_name;
        else if (sub.name.empty()) sub.name = strip_js_ext(target_file);
        sub.version = header_ver;
        sub.author = header_author;
        sub.description = header_desc;
        sub.homepage = header_home;
        if (!fetched.etag.empty()) sub.etag = fetched.etag;
        if (!fetched.last_modified.empty()) sub.last_modified = fetched.last_modified;
        sub.fingerprint = body_md5;
        sub.checked_at = now;
        if (sub.updated_at <= 0) sub.updated_at = now;
        sub.last_ok = true;
        sub.last_status = is_existing ? "已是最新" : "已订阅";
        if (is_existing || save_subscription) {
            std::string save_err;
            if (!store.upsert(sub, save_err)) {
                out.kind = SyncOutcome::Kind::Failed;
                out.error = save_err;
                return out;
            }
        }
        out.kind = (!is_existing && save_subscription) ? SyncOutcome::Kind::Imported : SyncOutcome::Kind::Unchanged;
        out.entry = sub;
        out.message = (!is_existing && save_subscription)
            ? ("已加入订阅（本地脚本已是最新）：" + sub.name)
            : ("已是最新：" + sub.name);
        return out;
    }

    // 写入磁盘前先用 QuickJS 实测加载和初始化，防止坏脚本覆盖本地正常文件。
    auto script = std::make_shared<lx::Script>();
    std::string js_err;
    if (!script->load(dest_path, fetched.body, js_err) || !script->init(js_err)) {
        record_failure("脚本校验失败：" + (js_err.empty() ? std::string("初始化未就绪") : js_err));
        return out;
    }
    const int platforms = int(script->sources().size());

    std::string write_err;
    if (!write_file_atomic(dest_path, fetched.body, write_err)) {
        record_failure(write_err);
        return out;
    }

    std::string adopt_err;
    if (!engine.adopt_script(std::move(script), adopt_err)) {
        record_failure(adopt_err.empty() ? "接入音源引擎失败" : adopt_err);
        return out;
    }

    const bool content_changed = !sub.fingerprint.empty() && sub.fingerprint != body_md5;
    sub.file = target_file;
    sub.name = !header_name.empty() ? header_name : strip_js_ext(target_file);
    sub.version = header_ver;
    sub.author = header_author;
    sub.description = header_desc;
    sub.homepage = header_home;
    sub.etag = fetched.etag;
    sub.last_modified = fetched.last_modified;
    sub.fingerprint = body_md5;
    sub.checked_at = now;
    sub.updated_at = now;
    sub.last_ok = true;
    sub.last_status = bundled ? "内置音源" : is_existing ? (content_changed ? "已更新" : "已同步") : "导入成功";

    if (is_existing || save_subscription) {
        std::string save_err;
        if (!store.upsert(sub, save_err)) {
            out.kind = SyncOutcome::Kind::Failed;
            out.error = "脚本已导入，但保存订阅记录失败：" + save_err;
            out.entry = sub;
            return out;
        }
    }

    out.kind = is_existing ? SyncOutcome::Kind::Updated : SyncOutcome::Kind::Imported;
    out.entry = sub;
    out.platform_count = platforms;
    std::string label = sub.name;
    if (!sub.version.empty()) label += " (v" + sub.version + ")";
    if (is_existing) {
        out.message = (content_changed ? "订阅已更新：" : "订阅已同步：") + label;
    } else if (save_subscription) {
        out.message = "已拉取并订阅：" + label + "（支持 " + std::to_string(platforms) + " 个平台）";
    } else {
        out.message = "已从链接导入：" + label + "（支持 " + std::to_string(platforms) + " 个平台）";
    }
    return out;
}

}  // namespace lx::sub
