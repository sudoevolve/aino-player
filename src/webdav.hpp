// webdav.hpp —— WebDAV 云同步客户端、配置持久化与同步包编解码
//
// 支持标准 WebDAV 服务（坚果云 / Nextcloud / OwnCloud / Alist / NAS 等）：
//   * 同步完整设置（通用、外观、悬浮歌词、播放、均衡器、音源偏好、全局/前台快捷键、可选 Cookie）
//   * 同步完整资料库（收藏、自定义/在线歌单、最近播放、歌词偏好）
//   * 同步在线音源订阅列表（拉取新订阅后由业务层自动拉取并启用对应脚本）
//   * 配置文件持久化到 <config_dir>/webdav.json，原子写入并保护损坏文件
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "json.hpp"
#include "library.hpp"
#include "lx_subscription.hpp"
#include "lxsource.hpp"
#include "net.hpp"
#include "platform.hpp"

namespace webdav {

constexpr size_t kMaxBundleBytes = 32u * 1024u * 1024u;
constexpr size_t kMaxConfigBytes = 256u * 1024u;
inline constexpr const char* kBundleFilename = "sync-bundle.json";

struct Config {
    std::string url;
    std::string username;
    std::string password;
    std::string remote_dir = "aino-player";
    bool sync_cookies = false;
    bool auto_sync_on_start = false;
    long long last_sync_at = 0;   // Unix 秒
    std::string last_etag;
    std::string last_status;
    bool last_ok = true;

    bool configured() const { return !lx::sub::trim_ascii(url).empty(); }
};

struct SyncBundle {
    long long updated_at = 0;
    std::string app_version;
    js::Value preferences;
    bool has_subscriptions = false;
    bool sub_auto_update = false;
    std::vector<lx::sub::Subscription> subscriptions;
    bool has_library = false;
    library::Library library;
};

struct MergeStats {
    size_t playlists = 0;
    size_t favorites = 0;
    size_t subscriptions = 0;
    size_t new_subscriptions = 0;
};

inline bool normalize_base_url(const std::string& raw, std::string& out, std::string& error) {
    std::string normalized;
    if (!lx::sub::normalize_url(raw, normalized, error)) {
        if (error == "请输入音源源码链接") error = "请输入 WebDAV 服务器地址";
        else if (error.find("音源链接") != std::string::npos) error = "WebDAV 服务器地址格式无效";
        return false;
    }
    const auto q = normalized.find_first_of("?#");
    if (q != std::string::npos) normalized.resize(q);
    while (normalized.size() > 8 && normalized.back() == '/') normalized.pop_back();
    out = std::move(normalized);
    return true;
}

inline std::string normalize_remote_dir(const std::string& raw) {
    std::string trimmed = lx::sub::trim_ascii(raw);
    std::replace(trimmed.begin(), trimmed.end(), '\\', '/');
    std::vector<std::string> parts;
    size_t pos = 0;
    while (pos < trimmed.size()) {
        const auto slash = trimmed.find('/', pos);
        const std::string seg = trimmed.substr(pos, slash == std::string::npos ? std::string::npos : slash - pos);
        if (!seg.empty() && seg != "." && seg != "..") {
            std::string clean;
            for (unsigned char ch : seg) {
                if (ch >= 0x20 && ch != 0x7F && ch != ':' && ch != '?' && ch != '#' && ch != '*' && ch != '"' && ch != '<' && ch != '>' && ch != '|')
                    clean += char(ch);
            }
            if (!clean.empty()) parts.push_back(std::move(clean));
        }
        if (slash == std::string::npos) break;
        pos = slash + 1;
    }
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out += '/';
        out += parts[i];
    }
    return out;
}

inline std::string encode_path_segments(const std::string& rel_path) {
    std::string out;
    size_t pos = 0;
    while (pos < rel_path.size()) {
        const auto slash = rel_path.find('/', pos);
        const std::string seg = rel_path.substr(pos, slash == std::string::npos ? std::string::npos : slash - pos);
        if (!seg.empty()) {
            if (!out.empty()) out += '/';
            out += net::url_encode(seg);
        }
        if (slash == std::string::npos) break;
        pos = slash + 1;
    }
    return out;
}

inline std::string join_url(const std::string& base_url, const std::string& rel_path) {
    const std::string encoded = encode_path_segments(rel_path);
    if (encoded.empty()) return base_url;
    return base_url + "/" + encoded;
}

inline std::string bundle_url_of(const std::string& base_url, const std::string& remote_dir) {
    const std::string dir = normalize_remote_dir(remote_dir);
    return dir.empty() ? join_url(base_url, kBundleFilename)
                       : join_url(base_url, dir + "/" + kBundleFilename);
}

inline bool build_headers(const Config& cfg, std::vector<std::string>& headers, std::string& error) {
    headers.clear();
    headers.push_back("User-Agent: Aino-Player");
    if (!cfg.username.empty() || !cfg.password.empty()) {
        if (cfg.username.find_first_of("\r\n") != std::string::npos || cfg.username.find('\0') != std::string::npos ||
            cfg.password.find_first_of("\r\n") != std::string::npos || cfg.password.find('\0') != std::string::npos) {
            error = "用户名或密码包含非法控制字符";
            return false;
        }
        headers.push_back("Authorization: Basic " + lx::detail::base64_encode(cfg.username + ":" + cfg.password));
    }
    return true;
}

inline std::string describe_http_error(int status, const std::string& transport_error) {
    if (!transport_error.empty()) return "网络请求失败：" + transport_error;
    if (status == 401) return "身份验证失败（HTTP 401），请检查用户名和应用密码";
    if (status == 403) return "无权限访问该目录（HTTP 403），请检查账号权限或远端路径";
    if (status == 404) return "远端路径不存在（HTTP 404）";
    if (status == 405) return "服务器拒绝该方法（HTTP 405），请确认 WebDAV 地址正确";
    if (status == 409) return "远端父目录不存在（HTTP 409）";
    if (status == 413) return "同步文件超出服务器大小限制（HTTP 413）";
    if (status == 423) return "远端资源已锁定（HTTP 423）";
    if (status == 429) return "请求过于频繁（HTTP 429），请稍后重试";
    if (status == 507) return "云端存储空间不足（HTTP 507）";
    return "WebDAV 请求失败（HTTP " + std::to_string(status) + "）";
}

inline net::Response dav_request(const Config& cfg, const std::string& method,
                                 const std::string& url, const std::string& body,
                                 const std::vector<std::string>& extra_headers,
                                 int timeout_ms, size_t max_body = kMaxBundleBytes) {
    net::Response response;
    std::vector<std::string> headers;
    std::string header_err;
    if (!build_headers(cfg, headers, header_err)) {
        response.error = header_err;
        return response;
    }
    for (const auto& h : extra_headers) headers.push_back(h);
    net::Request req;
    req.url = url;
    req.method = method;
    req.body = body;
    req.headers = std::move(headers);
    req.timeout_ms = timeout_ms;
    req.follow_redirects = true;
    req.max_body = max_body;
    // 局域网 NAS / Alist 常用 http:// WebDAV；公网 https:// 仍保持严格防降级。
    req.script_transport_compatibility = !net::secure_url(url);
    return net::execute(req);
}

inline bool ensure_remote_dir(const Config& cfg, const std::string& base_url, std::string& error) {
    const std::string dir = normalize_remote_dir(cfg.remote_dir);
    if (dir.empty()) return true;
    std::string prefix;
    size_t pos = 0;
    while (pos < dir.size()) {
        const auto slash = dir.find('/', pos);
        const std::string seg = dir.substr(pos, slash == std::string::npos ? std::string::npos : slash - pos);
        if (!seg.empty()) {
            if (!prefix.empty()) prefix += '/';
            prefix += seg;
            const std::string col_url = join_url(base_url, prefix) + "/";
            const auto r = dav_request(cfg, "MKCOL", col_url, {}, {}, 12000, 64 * 1024);
            if (!r.error.empty()) {
                error = describe_http_error(r.status, r.error);
                return false;
            }
            // 201 创建成功，405/200/204/301/302 表示目录已存在；401/403/409/5xx 视为错误。
            if (r.status != 200 && r.status != 201 && r.status != 204 &&
                r.status != 301 && r.status != 302 && r.status != 405) {
                error = describe_http_error(r.status, r.error);
                return false;
            }
        }
        if (slash == std::string::npos) break;
        pos = slash + 1;
    }
    return true;
}

inline bool test_connection(const Config& cfg, std::string& message, std::string& error) {
    std::string base_url;
    if (!normalize_base_url(cfg.url, base_url, error)) return false;

    auto r = dav_request(cfg, "PROPFIND", base_url + "/", {}, {"Depth: 0"}, 12000, 256 * 1024);
    if (r.error.empty() && (r.status == 405 || r.status == 501)) {
        r = dav_request(cfg, "OPTIONS", base_url + "/", {}, {}, 12000, 64 * 1024);
    }
    if (!r.error.empty()) {
        error = describe_http_error(r.status, r.error);
        return false;
    }
    if (r.status < 200 || r.status >= 300) {
        error = describe_http_error(r.status, r.error);
        return false;
    }

    const std::string target = bundle_url_of(base_url, cfg.remote_dir);
    const auto probe = dav_request(cfg, "HEAD", target, {}, {}, 10000, 64 * 1024);
    if (probe.error.empty() && probe.status >= 200 && probe.status < 300) {
        const std::string lm = lx::sub::response_header(probe, "last-modified");
        message = "WebDAV 连接成功（云端已有同步文件" + (lm.empty() ? std::string() : " · " + lm) + "）";
    } else if (probe.error.empty() && probe.status == 404) {
        message = "WebDAV 连接成功（云端尚无同步文件，点击「立即同步」或「上传到云端」即可创建）";
    } else {
        message = "WebDAV 连接成功";
    }
    return true;
}

inline bool put_bundle(const Config& cfg, const std::string& payload, std::string& etag_out, std::string& error) {
    if (payload.size() > kMaxBundleBytes) {
        error = "同步数据包超过 32 MiB 上限";
        return false;
    }
    std::string base_url;
    if (!normalize_base_url(cfg.url, base_url, error)) return false;
    if (!ensure_remote_dir(cfg, base_url, error)) return false;
    const std::string target = bundle_url_of(base_url, cfg.remote_dir);
    const auto r = dav_request(cfg, "PUT", target, payload,
                               {"Content-Type: application/json; charset=utf-8"}, 30000, 256 * 1024);
    if (!r.error.empty() || (r.status != 200 && r.status != 201 && r.status != 204)) {
        error = describe_http_error(r.status, r.error);
        return false;
    }
    etag_out = lx::sub::response_header(r, "etag");
    return true;
}

inline bool get_bundle(const Config& cfg, std::string& body_out, std::string& etag_out,
                       bool& not_found, std::string& error) {
    not_found = false;
    body_out.clear();
    etag_out.clear();
    std::string base_url;
    if (!normalize_base_url(cfg.url, base_url, error)) return false;
    const std::string target = bundle_url_of(base_url, cfg.remote_dir);
    const auto r = dav_request(cfg, "GET", target, {},
                               {"Accept: application/json", "Cache-Control: no-cache"}, 30000, kMaxBundleBytes);
    if (!r.error.empty()) {
        error = describe_http_error(r.status, r.error);
        return false;
    }
    if (r.status == 404 || r.status == 410) {
        not_found = true;
        error = "云端尚无同步文件";
        return false;
    }
    if (r.status < 200 || r.status >= 300) {
        error = describe_http_error(r.status, r.error);
        return false;
    }
    if (r.body.empty()) {
        error = "云端同步文件为空";
        return false;
    }
    etag_out = lx::sub::response_header(r, "etag");
    body_out = r.body;
    return true;
}

// ---------------------------------------------------------------- 同步包编解码与合并

inline bool encode_bundle(const library::Library& lib,
                          const std::string& preferences_json,
                          bool sub_auto_update,
                          const std::vector<lx::sub::Subscription>& subscriptions,
                          const std::string& app_version,
                          long long updated_at,
                          std::string& out,
                          std::string& error) {
    std::string lib_json;
    if (!lib.encode_json(lib_json, error)) return false;
    while (!lib_json.empty() && (lib_json.back() == '\n' || lib_json.back() == '\r')) lib_json.pop_back();

    js::Value pref_check;
    if (preferences_json.empty() || !js::parse(preferences_json, pref_check) || !pref_check.is_object()) {
        error = "同步设置格式无效";
        return false;
    }

    out.clear();
    out.reserve(lib_json.size() + preferences_json.size() + 4096);
    out += "{\"schema\":\"aino-webdav-sync\",\"version\":1,\"updated_at\":" + std::to_string(updated_at) +
           ",\"app_version\":" + lx::detail::js_quote(app_version) +
           ",\"preferences\":" + preferences_json +
           ",\"subscriptions\":{\"auto_update_on_start\":" + std::string(sub_auto_update ? "true" : "false") +
           ",\"items\":[";
    for (size_t i = 0; i < subscriptions.size(); ++i) {
        if (i) out += ',';
        const auto& s = subscriptions[i];
        out += "{\"id\":" + lx::detail::js_quote(s.id) +
               ",\"url\":" + lx::detail::js_quote(s.url) +
               ",\"name\":" + lx::detail::js_quote(s.name) +
               ",\"version\":" + lx::detail::js_quote(s.version) +
               ",\"author\":" + lx::detail::js_quote(s.author) +
               ",\"description\":" + lx::detail::js_quote(s.description) +
               ",\"homepage\":" + lx::detail::js_quote(s.homepage) +
               ",\"file\":" + lx::detail::js_quote(s.file) +
               ",\"added_at\":" + std::to_string(s.added_at) +
               ",\"updated_at\":" + std::to_string(s.updated_at) +
               ",\"enabled\":" + std::string(s.enabled ? "true" : "false") + "}";
    }
    out += "]},\"library\":" + lib_json + "}\n";
    if (out.size() > kMaxBundleBytes) {
        error = "同步数据包超过 32 MiB 上限";
        return false;
    }
    return true;
}

inline bool decode_bundle(const std::string& json_text, SyncBundle& bundle, std::string& error) {
    js::Value root;
    if (json_text.size() > kMaxBundleBytes || !js::parse(json_text, root) || !root.is_object()) {
        error = "云端同步文件不是有效的 JSON";
        return false;
    }
    if (root["schema"].str() != "aino-webdav-sync" || root["version"].integer() != 1) {
        error = "云端文件不是有效的 Aino Player WebDAV 同步包";
        return false;
    }
    SyncBundle parsed;
    parsed.updated_at = root["updated_at"].integer();
    parsed.app_version = root["app_version"].str();
    if (root["preferences"].is_object()) parsed.preferences = root["preferences"];

    const auto& subs = root["subscriptions"];
    if (subs.is_object()) {
        parsed.has_subscriptions = true;
        parsed.sub_auto_update = subs["auto_update_on_start"].truthy();
        if (subs["items"].is_array() && subs["items"].size() <= lx::sub::kMaxSubscriptions) {
            for (const auto& row : subs["items"].array) {
                if (!row.is_object()) continue;
                std::string clean_url, url_err;
                if (!lx::sub::normalize_url(row["url"].str(), clean_url, url_err)) continue;
                lx::sub::Subscription s;
                s.url = std::move(clean_url);
                s.id = row["id"].str();
                if (s.id.empty()) s.id = lx::detail::md5_hex(s.url).substr(0, 16);
                s.name = row["name"].str();
                s.version = row["version"].str();
                s.author = row["author"].str();
                s.description = row["description"].str();
                s.homepage = row["homepage"].str();
                const std::string raw_file = row["file"].str();
                const auto fp = std::filesystem::u8path(raw_file);
                if (!raw_file.empty() && !fp.has_root_path() && fp.filename() == fp && lx::script_file(fp)) {
                    s.file = raw_file;
                }
                s.added_at = row["added_at"].integer();
                s.updated_at = row["updated_at"].integer();
                s.enabled = row["enabled"].is_null() ? true : row["enabled"].truthy();
                s.last_ok = true;
                s.last_status = "来自云端同步";
                parsed.subscriptions.push_back(std::move(s));
            }
        }
    }

    if (root["library"].is_object()) {
        if (!parsed.library.decode_json(root["library"], error)) return false;
        parsed.has_library = true;
    }

    bundle = std::move(parsed);
    return true;
}

inline library::Library merge_libraries(const library::Library& local,
                                        const library::Library& remote,
                                        bool prefer_remote) {
    library::Library out = prefer_remote ? remote : local;
    const library::Library& other = prefer_remote ? local : remote;

    // 收藏始终并集去重，不丢失任意一端收藏的歌曲。
    if (!out.playlists.empty() && !other.playlists.empty()) {
        library::FavoriteIndex index(out.playlists.front().tracks);
        for (const auto& track : other.playlists.front().tracks) {
            if (!track.variants.empty() && !index.contains(track)) {
                out.playlists.front().tracks.push_back(track);
                index.add(track);
            }
        }
    }
    // 歌单：两端都存在的键以主侧为准；仅另一端存在的歌单保留下来。
    for (const auto& pl : other.playlists) {
        if (pl.key.empty() || pl.key == "favorites") continue;
        const bool exists = std::any_of(out.playlists.begin(), out.playlists.end(),
                                        [&](const library::Playlist& p) { return p.key == pl.key; });
        if (!exists) out.upsert(pl);
    }
    // 最近播放：保留主侧顺序，并补充另一端未重复记录（上限 200）。
    for (const auto& track : other.recent) {
        if (out.recent.size() >= 200) break;
        const bool dup = std::any_of(out.recent.begin(), out.recent.end(),
                                     [&](const music::Track& t) { return library::same_track(t, track); });
        if (!dup) out.recent.push_back(track);
    }
    // 歌词偏好：并集，同 uid 以主侧为准。
    for (const auto& pref : other.lyric_preferences) {
        if (out.lyric_preferences.count(pref.first) || out.lyric_preferences.size() >= 4096) continue;
        out.lyric_preferences.emplace(pref.first, pref.second);
    }
    return out;
}

inline std::vector<lx::sub::Subscription> merge_subscriptions(
    const std::vector<lx::sub::Subscription>& local,
    const std::vector<lx::sub::Subscription>& remote,
    bool prefer_remote,
    std::vector<lx::sub::Subscription>* added_from_remote = nullptr) {
    std::vector<lx::sub::Subscription> out;
    std::map<std::string, size_t> url_index;
    for (const auto& s : local) {
        if (url_index.count(s.url)) continue;
        url_index[s.url] = out.size();
        out.push_back(s);
    }
    for (const auto& rs : remote) {
        const auto found = url_index.find(rs.url);
        if (found == url_index.end()) {
            if (out.size() >= lx::sub::kMaxSubscriptions) break;
            url_index[rs.url] = out.size();
            out.push_back(rs);
            if (added_from_remote) added_from_remote->push_back(rs);
        } else {
            auto& cur = out[found->second];
            if (prefer_remote || rs.updated_at > cur.updated_at) {
                // 保留本地已绑定文件名与 ETag/指纹，避免产生重复 .js 文件。
                const std::string keep_file = cur.file;
                const std::string keep_etag = cur.etag;
                const std::string keep_lm = cur.last_modified;
                const std::string keep_fp = cur.fingerprint;
                cur.name = !rs.name.empty() ? rs.name : cur.name;
                cur.version = !rs.version.empty() ? rs.version : cur.version;
                cur.author = !rs.author.empty() ? rs.author : cur.author;
                cur.description = !rs.description.empty() ? rs.description : cur.description;
                cur.homepage = !rs.homepage.empty() ? rs.homepage : cur.homepage;
                cur.enabled = rs.enabled;
                if (!keep_file.empty()) {
                    cur.file = keep_file;
                    cur.etag = keep_etag;
                    cur.last_modified = keep_lm;
                    cur.fingerprint = keep_fp;
                }
            }
        }
    }
    return out;
}

// ---------------------------------------------------------------- WebDAV 配置存储

class Store {
public:
    explicit Store(std::string custom_path = {}) : custom_path_(std::move(custom_path)) {}

    static Store& instance() {
        static Store store;
        return store;
    }

    unsigned revision() const { return revision_.load(); }

    bool load() {
        std::call_once(load_once_, [this] { load_initial(); });
        std::lock_guard<std::mutex> lock(mu_);
        return writable_;
    }

    std::string store_error() const {
        std::lock_guard<std::mutex> lock(mu_);
        return error_;
    }

    Config get() {
        load();
        std::lock_guard<std::mutex> lock(mu_);
        return config_;
    }

    bool save(const Config& next, std::string& error) {
        if (!load()) { error = store_error(); return false; }
        std::lock_guard<std::mutex> io_lock(io_mu_);
        if (!write_disk(next, error)) return false;
        {
            std::lock_guard<std::mutex> lock(mu_);
            config_ = next;
            ++revision_;
        }
        return true;
    }

private:
    std::string file_path() const {
        if (!custom_path_.empty()) return custom_path_;
        const std::string dir = platform::config_dir();
        return dir.empty() ? std::string() : platform::join(dir, "webdav.json");
    }

    void load_initial() {
        const std::string path = file_path();
        if (path.empty()) {
            std::lock_guard<std::mutex> lock(mu_);
            writable_ = false;
            error_ = "无法访问配置目录，不能读取 WebDAV 配置";
            return;
        }
        if (!platform::exists(path)) return;
        const long long size = platform::file_size(path);
        if (size <= 0 || size > static_cast<long long>(kMaxConfigBytes)) {
            std::lock_guard<std::mutex> lock(mu_);
            writable_ = false;
            error_ = "WebDAV 配置文件损坏或过大，已保留原文件 webdav.json";
            return;
        }
        std::ifstream input(std::filesystem::u8path(path), std::ios::binary);
        std::string text(size_t(size), '\0');
        input.read(text.data(), std::streamsize(size));
        js::Value root;
        if (!input || input.gcount() != size || !js::parse(text, root) || !root.is_object() ||
            root["version"].integer() != 1) {
            std::lock_guard<std::mutex> lock(mu_);
            writable_ = false;
            error_ = "WebDAV 配置格式无效，已保留原文件 webdav.json";
            return;
        }
        Config loaded;
        loaded.url = root["url"].str();
        loaded.username = root["username"].str();
        loaded.password = root["password"].str();
        loaded.remote_dir = root["remote_dir"].str("aino-player");
        loaded.sync_cookies = root["sync_cookies"].truthy();
        loaded.auto_sync_on_start = root["auto_sync_on_start"].truthy();
        loaded.last_sync_at = root["last_sync_at"].integer();
        loaded.last_etag = root["last_etag"].str();
        loaded.last_status = root["last_status"].str();
        loaded.last_ok = root["last_ok"].is_null() ? true : root["last_ok"].truthy();
        std::lock_guard<std::mutex> lock(mu_);
        config_ = std::move(loaded);
        ++revision_;
    }

    bool write_disk(const Config& cfg, std::string& error) const {
        const std::string path = file_path();
        if (path.empty()) { error = "无法访问配置目录"; return false; }
        std::string json = "{\"version\":1"
            ",\"url\":" + lx::detail::js_quote(cfg.url) +
            ",\"username\":" + lx::detail::js_quote(cfg.username) +
            ",\"password\":" + lx::detail::js_quote(cfg.password) +
            ",\"remote_dir\":" + lx::detail::js_quote(cfg.remote_dir) +
            ",\"sync_cookies\":" + std::string(cfg.sync_cookies ? "true" : "false") +
            ",\"auto_sync_on_start\":" + std::string(cfg.auto_sync_on_start ? "true" : "false") +
            ",\"last_sync_at\":" + std::to_string(cfg.last_sync_at) +
            ",\"last_etag\":" + lx::detail::js_quote(cfg.last_etag) +
            ",\"last_status\":" + lx::detail::js_quote(cfg.last_status) +
            ",\"last_ok\":" + std::string(cfg.last_ok ? "true" : "false") + "}\n";
        const std::string tmp = path + ".tmp";
        std::FILE* f = platform::fopen(tmp, "wb");
        bool ok = false;
        if (f) {
            const bool written = std::fwrite(json.data(), 1, json.size(), f) == json.size() &&
                                 !std::ferror(f) && platform::flush_file(f);
            const bool closed = std::fclose(f) == 0;
            ok = written && closed && platform::replace_file(tmp, path);
        }
        if (!ok) {
            platform::remove(tmp);
            error = "保存 WebDAV 配置失败，原文件已保留";
            return false;
        }
        return true;
    }

    std::string custom_path_;
    mutable std::mutex mu_;
    std::mutex io_mu_;
    std::once_flag load_once_;
    Config config_;
    bool writable_ = true;
    std::string error_;
    std::atomic<unsigned> revision_{0};
};

}  // namespace webdav
