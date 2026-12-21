// android_bridge.cpp —— Android JNI 核心桥接，直接复用桌面端 C++ 业务模块：
//   * providers/*.js + sources.hpp 多平台聚合搜索与取流
//   * lxsource.hpp + lx_subscription.hpp 落雪音源脚本引擎与在线订阅管理
//   * lyrics.hpp 歌词抓取与解析
//   * discover.hpp + netease_api.hpp + qqapi.hpp 发现页与在线歌单
//   * library.hpp 收藏 / 歌单 / 最近播放持久化
//   * webdav.hpp 与桌面端完全互通的 WebDAV 云同步
#include <jni.h>
#include <android/log.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "aino_platforms.hpp"
#include "platform.hpp"
#include "net.hpp"
#include "json.hpp"
#include "lxsource.hpp"
#include "lx_subscription.hpp"
#include "provider.hpp"
#include "sources.hpp"
#include "lyrics.hpp"
#include "discover.hpp"
#include "netease_api.hpp"
#include "qqapi.hpp"
#include "library.hpp"
#include "webdav.hpp"

#define AINO_LOGI(...) __android_log_print(ANDROID_LOG_INFO, "AinoCore", __VA_ARGS__)
#define AINO_LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "AinoCore", __VA_ARGS__)

// Android 端无 desktop.cpp，提供 platform.hpp 中声明的轻量平台接口实现。
namespace platform {
std::string network_signature() { return "android"; }
void release_unused_memory() {}
std::string local_file_path(const std::string& value) { return value; }
std::vector<std::string> local_uri_list(const std::string&) { return {}; }
bool set_default_music_player(std::string&, const std::function<bool()>&) { return false; }
bool forward_local_files(const std::vector<std::string>&) { return false; }
bool forward_search(const std::string&) { return false; }
}  // namespace platform

namespace {

JavaVM* g_vm = nullptr;

struct HttpBridgeIds {
    jclass bridge_cls = nullptr;
    jmethodID execute_mid = nullptr;
    jclass resp_cls = nullptr;
    jfieldID f_status = nullptr;
    jfieldID f_body = nullptr;
    jfieldID f_content_type = nullptr;
    jfieldID f_final_url = nullptr;
    jfieldID f_error = nullptr;
    jfieldID f_content_range = nullptr;
    jfieldID f_location = nullptr;
    jfieldID f_set_cookies = nullptr;
    jfieldID f_headers = nullptr;
};
HttpBridgeIds g_http;

std::mutex g_lib_mu;
library::Library g_library;
bool g_initialized = false;

struct JniEnvGuard {
    JNIEnv* env = nullptr;
    bool attached = false;
    JniEnvGuard() {
        if (!g_vm) return;
        const jint st = g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
        if (st == JNI_EDETACHED) {
            if (g_vm->AttachCurrentThread(&env, nullptr) == JNI_OK) attached = true;
        }
    }
    ~JniEnvGuard() {
        if (attached && g_vm) g_vm->DetachCurrentThread();
    }
};

std::string from_jstring(JNIEnv* env, jstring js) {
    if (!js) return {};
    const char* utf = env->GetStringUTFChars(js, nullptr);
    if (!utf) return {};
    std::string out(utf);
    env->ReleaseStringUTFChars(js, utf);
    return out;
}

jstring to_jstring(JNIEnv* env, const std::string& s) {
    return env->NewStringUTF(s.c_str());
}

std::string library_file_path() {
    const std::string dir = platform::config_dir();
    return dir.empty() ? std::string() : platform::join(dir, "library.json");
}

bool save_library_locked(std::string& err) {
    const std::string path = library_file_path();
    if (path.empty()) { err = "无法访问配置目录"; return false; }
    return g_library.save(path, err);
}

void append_js_value(const js::Value& v, std::string& out) {
    switch (v.type) {
        case js::Type::Null: out += "null"; break;
        case js::Type::Bool: out += (v.boolean ? "true" : "false"); break;
        case js::Type::Number: {
            if (!std::isfinite(v.number)) { out += "0"; break; }
            if (std::floor(v.number) == v.number && std::abs(v.number) < 9e15) {
                out += std::to_string(static_cast<long long>(v.number));
            } else {
                char buf[64];
                std::snprintf(buf, sizeof buf, "%.10g", v.number);
                out += buf;
            }
            break;
        }
        case js::Type::String: out += js::quote(v.string); break;
        case js::Type::Array: {
            out += '[';
            for (size_t i = 0; i < v.array.size(); ++i) {
                if (i) out += ',';
                append_js_value(v.array[i], out);
            }
            out += ']';
            break;
        }
        case js::Type::Object: {
            out += '{';
            bool first = true;
            for (const auto& kv : v.object) {
                if (!first) out += ',';
                first = false;
                out += js::quote(kv.first) + ":";
                append_js_value(kv.second, out);
            }
            out += '}';
            break;
        }
    }
}

std::string merge_preferences_json(const js::Value& remote_prefs,
                                   const std::string& local_prefs_json,
                                   bool prefer_remote) {
    std::map<std::string, js::Value> table;
    js::Value local_prefs;
    const bool has_local = !local_prefs_json.empty() && js::parse(local_prefs_json, local_prefs) && local_prefs.is_object();
    if (remote_prefs.is_object()) {
        for (const auto& kv : remote_prefs.object) table[kv.first] = kv.second;
    }
    if (has_local) {
        for (const auto& kv : local_prefs.object) {
            if (!prefer_remote || table.find(kv.first) == table.end()) {
                table[kv.first] = kv.second;
            }
        }
    }
    js::Value merged;
    merged.type = js::Type::Object;
    merged.object.reserve(table.size());
    for (auto& kv : table) merged.object.emplace_back(kv.first, std::move(kv.second));
    std::string out;
    append_js_value(merged, out);
    return out;
}

net::Response jni_http_execute(const net::Request& req) {
    net::Response out;
    JniEnvGuard guard;
    JNIEnv* env = guard.env;
    if (!env || !g_http.bridge_cls || !g_http.execute_mid) {
        out.error = "JNI HTTP 桥不可用";
        return out;
    }
    if (env->PushLocalFrame(64) < 0) {
        out.error = "JNI 内存帧不足";
        return out;
    }

    jclass str_cls = env->FindClass("java/lang/String");
    const std::string method = req.method.empty() ? (req.body.empty() ? "GET" : "POST") : req.method;
    jstring j_method = env->NewStringUTF(method.c_str());
    jstring j_url = env->NewStringUTF(req.url.c_str());
    jobjectArray j_headers = env->NewObjectArray(jsize(req.headers.size()), str_cls, nullptr);
    for (size_t i = 0; i < req.headers.size(); ++i) {
        jstring h = env->NewStringUTF(req.headers[i].c_str());
        env->SetObjectArrayElement(j_headers, jsize(i), h);
        env->DeleteLocalRef(h);
    }
    jbyteArray j_body = env->NewByteArray(jsize(req.body.size()));
    if (!req.body.empty()) {
        env->SetByteArrayRegion(j_body, 0, jsize(req.body.size()),
                                reinterpret_cast<const jbyte*>(req.body.data()));
    }
    const bool protect_creds = !req.script_transport_compatibility && net::sensitive_request_headers(req.headers);
    const jint max_body = static_cast<jint>(std::min<size_t>(req.max_body, 32u * 1024u * 1024u));

    jobject j_resp = env->CallStaticObjectMethod(
        g_http.bridge_cls, g_http.execute_mid,
        j_method, j_url, j_headers, j_body,
        static_cast<jint>(req.timeout_ms),
        static_cast<jboolean>(req.follow_redirects ? JNI_TRUE : JNI_FALSE),
        max_body,
        static_cast<jboolean>(protect_creds ? JNI_TRUE : JNI_FALSE));

    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        out.error = "Android HTTP 执行异常";
        env->PopLocalFrame(nullptr);
        return out;
    }

    if (!j_resp) {
        out.error = "Android HTTP 无返回";
        env->PopLocalFrame(nullptr);
        return out;
    }

    out.status = static_cast<int>(env->GetIntField(j_resp, g_http.f_status));
    if (auto j_rb = static_cast<jbyteArray>(env->GetObjectField(j_resp, g_http.f_body))) {
        const jsize len = env->GetArrayLength(j_rb);
        if (len > 0) {
            out.body.resize(size_t(len));
            env->GetByteArrayRegion(j_rb, 0, len, reinterpret_cast<jbyte*>(out.body.data()));
        }
    }
    out.content_type = from_jstring(env, static_cast<jstring>(env->GetObjectField(j_resp, g_http.f_content_type)));
    out.final_url = from_jstring(env, static_cast<jstring>(env->GetObjectField(j_resp, g_http.f_final_url)));
    out.error = from_jstring(env, static_cast<jstring>(env->GetObjectField(j_resp, g_http.f_error)));
    out.content_range = from_jstring(env, static_cast<jstring>(env->GetObjectField(j_resp, g_http.f_content_range)));
    out.location = from_jstring(env, static_cast<jstring>(env->GetObjectField(j_resp, g_http.f_location)));

    if (auto j_cookies = static_cast<jobjectArray>(env->GetObjectField(j_resp, g_http.f_set_cookies))) {
        const jsize n = env->GetArrayLength(j_cookies);
        for (jsize i = 0; i < n; ++i) {
            auto s = static_cast<jstring>(env->GetObjectArrayElement(j_cookies, i));
            out.set_cookies.push_back(from_jstring(env, s));
            env->DeleteLocalRef(s);
        }
    }
    if (auto j_hdrs = static_cast<jobjectArray>(env->GetObjectField(j_resp, g_http.f_headers))) {
        const jsize n = env->GetArrayLength(j_hdrs);
        for (jsize i = 0; i < n; ++i) {
            auto s = static_cast<jstring>(env->GetObjectArrayElement(j_hdrs, i));
            const std::string line = from_jstring(env, s);
            env->DeleteLocalRef(s);
            const auto colon = line.find(':');
            if (colon != std::string::npos) {
                out.headers.emplace_back(line.substr(0, colon), line.substr(colon + 1));
            }
        }
    }

    env->PopLocalFrame(nullptr);
    return out;
}

std::string encode_track_list_json(const std::vector<music::Track>& tracks) {
    std::string out = "[";
    for (size_t i = 0; i < tracks.size(); ++i) {
        if (i) out += ',';
        out += library::encode_track(tracks[i]);
    }
    out += "]";
    return out;
}

bool decode_track_json(const std::string& json_text, music::Track& out) {
    js::Value v;
    if (!js::parse(json_text, v) || !v.is_object()) return false;
    return library::decode_track(v, out) && !out.variants.empty();
}

void apply_remote_subscriptions(const webdav::SyncBundle& remote, bool prefer_remote,
                                int& subs_added, int& subs_pulled, int& subs_failed) {
    subs_added = subs_pulled = subs_failed = 0;
    if (!remote.has_subscriptions) return;
    auto& sub_store = lx::sub::Store::instance();
    if (!sub_store.load()) return;
    std::string sub_err;
    if (prefer_remote) sub_store.set_auto_update_on_start(remote.sub_auto_update, sub_err);
    const auto local_subs = sub_store.list();
    std::vector<lx::sub::Subscription> added;
    auto merged = webdav::merge_subscriptions(local_subs, remote.subscriptions, prefer_remote, &added);
    subs_added = int(added.size());

    const std::string dir = lx::default_dir();
    if (dir.empty()) return;
    platform::make_dirs(dir);

    std::set<std::string> loaded_keys;
    for (const auto& entry : lx::Engine::instance().entries()) {
        loaded_keys.insert(lx::Engine::canonical_file_key(
            platform::fs::u8path(entry.second).filename().u8string()));
    }

    for (auto& sub : merged) {
        const std::string full = sub.file.empty() ? std::string() : platform::join(dir, sub.file);
        if (!full.empty() && platform::exists(full)) {
            sub_store.upsert(sub, sub_err);
            const std::string key = lx::Engine::canonical_file_key(sub.file);
            if (!loaded_keys.count(key)) {
                lx::Engine::instance().load_files(dir, {sub.file});
                loaded_keys.insert(key);
            }
            continue;
        }
        lx::sub::SyncOutcome outcome;
        try {
            outcome = lx::sub::pull_and_install(sub.url, true, dir, lx::Engine::instance(), sub_store);
        } catch (const std::exception& e) {
            outcome.kind = lx::sub::SyncOutcome::Kind::Failed;
            outcome.error = e.what();
        } catch (...) {
            outcome.kind = lx::sub::SyncOutcome::Kind::Failed;
            outcome.error = "拉取订阅异常";
        }
        if (outcome.kind == lx::sub::SyncOutcome::Kind::Failed) {
            ++subs_failed;
            if (!sub.file.empty()) {
                sub.last_ok = false;
                sub.last_status = "同步拉取失败：" + outcome.error;
                sub_store.upsert(sub, sub_err);
            }
        } else {
            ++subs_pulled;
        }
    }
}

std::string encode_webdav_config_json(const webdav::Config& cfg) {
    return "{\"url\":" + js::quote(cfg.url) +
           ",\"username\":" + js::quote(cfg.username) +
           ",\"password\":" + js::quote(cfg.password) +
           ",\"remoteDir\":" + js::quote(cfg.remote_dir) +
           ",\"syncCookies\":" + std::string(cfg.sync_cookies ? "true" : "false") +
           ",\"autoSyncOnStart\":" + std::string(cfg.auto_sync_on_start ? "true" : "false") +
           ",\"lastSyncAt\":" + std::to_string(cfg.last_sync_at) +
           ",\"lastEtag\":" + js::quote(cfg.last_etag) +
           ",\"lastStatus\":" + js::quote(cfg.last_status) +
           ",\"lastOk\":" + std::string(cfg.last_ok ? "true" : "false") + "}";
}

// 从已解码的 bundle JSON 原文提取 preferences 字段（供 Kotlin 侧应用外观/音质/Cookie）
std::string extract_preferences_raw(const std::string& bundle_body) {
    // 轻量定位 "preferences":{...}，由 js::parse 校验对象完整性后重新读取子串或回传已解析的子集。
    js::Value root;
    if (!js::parse(bundle_body, root) || !root.is_object() || !root["preferences"].is_object()) return "{}";
    const auto& p = root["preferences"];
    std::string out = "{";
    bool first = true;
    const auto add_kv = [&](const std::string& k, const std::string& val_json) {
        if (!first) out += ',';
        first = false;
        out += js::quote(k) + ":" + val_json;
    };
    if (p["dark"].type == js::Type::Bool) add_kv("dark", p["dark"].boolean ? "true" : "false");
    if (p["quality"].type == js::Type::Number) add_kv("quality", std::to_string(int(p["quality"].number)));
    if (p["mode"].type == js::Type::Number) add_kv("mode", std::to_string(int(p["mode"].number)));
    if (p["lane_pref"].type == js::Type::Number) add_kv("lane_pref", std::to_string(int(p["lane_pref"].number)));
    if (p["source_smart_switch"].type == js::Type::Bool) add_kv("source_smart_switch", p["source_smart_switch"].boolean ? "true" : "false");
    if (p["src_mask"].type == js::Type::Number) add_kv("src_mask", std::to_string(int(p["src_mask"].number)));
    if (p["netease_cookie"].type == js::Type::String) add_kv("netease_cookie", js::quote(p["netease_cookie"].str()));
    if (p["qq_cookie"].type == js::Type::String) add_kv("qq_cookie", js::quote(p["qq_cookie"].str()));
    if (p["netease_uid"].type == js::Type::String) add_kv("netease_uid", js::quote(p["netease_uid"].str()));
    if (p["qq_uin"].type == js::Type::String) add_kv("qq_uin", js::quote(p["qq_uin"].str()));
    out += "}";
    return out;
}

}  // namespace

extern "C" {

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    g_vm = vm;
    return JNI_VERSION_1_6;
}

JNIEXPORT jboolean JNICALL Java_com_aino_player_core_NativeCore_nativeInit(
    JNIEnv* env, jobject,
    jstring j_config_dir, jstring j_cache_dir, jstring j_download_dir) {
    const std::string cfg_dir = from_jstring(env, j_config_dir);
    const std::string cache_dir = from_jstring(env, j_cache_dir);
    const std::string dl_dir = from_jstring(env, j_download_dir);
    platform::set_android_dirs(cfg_dir, cache_dir, dl_dir);

    jclass bridge_local = env->FindClass("com/aino/player/core/HttpBridge");
    jclass resp_local = env->FindClass("com/aino/player/core/HttpBridgeResponse");
    if (!bridge_local || !resp_local) {
        AINO_LOGE("Failed to locate HttpBridge classes");
        return JNI_FALSE;
    }
    g_http.bridge_cls = static_cast<jclass>(env->NewGlobalRef(bridge_local));
    g_http.resp_cls = static_cast<jclass>(env->NewGlobalRef(resp_local));
    g_http.execute_mid = env->GetStaticMethodID(
        g_http.bridge_cls, "execute",
        "(Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;[BIZIZ)Lcom/aino/player/core/HttpBridgeResponse;");
    g_http.f_status = env->GetFieldID(g_http.resp_cls, "status", "I");
    g_http.f_body = env->GetFieldID(g_http.resp_cls, "body", "[B");
    g_http.f_content_type = env->GetFieldID(g_http.resp_cls, "contentType", "Ljava/lang/String;");
    g_http.f_final_url = env->GetFieldID(g_http.resp_cls, "finalUrl", "Ljava/lang/String;");
    g_http.f_error = env->GetFieldID(g_http.resp_cls, "error", "Ljava/lang/String;");
    g_http.f_content_range = env->GetFieldID(g_http.resp_cls, "contentRange", "Ljava/lang/String;");
    g_http.f_location = env->GetFieldID(g_http.resp_cls, "location", "Ljava/lang/String;");
    g_http.f_set_cookies = env->GetFieldID(g_http.resp_cls, "setCookies", "[Ljava/lang/String;");
    g_http.f_headers = env->GetFieldID(g_http.resp_cls, "headers", "[Ljava/lang/String;");

    if (!g_http.execute_mid || !g_http.f_status || !g_http.f_body) {
        AINO_LOGE("Failed to resolve HttpBridge JNI field/method IDs");
        return JNI_FALSE;
    }

    net::android_bridge::set_executor(jni_http_execute);

    // 加载内嵌多平台适配器（providers/*.js）
    prov::Host::instance().load_dir(platform::join(cfg_dir, "providers"), false);

    // 加载本地资料库（收藏、歌单、最近播放）
    {
        std::lock_guard<std::mutex> lock(g_lib_mu);
        std::string lib_err;
        g_library.load(library_file_path(), lib_err);
        if (!lib_err.empty()) AINO_LOGE("Library load note: %s", lib_err.c_str());
    }

    // 加载已安装的落雪音源脚本与订阅存储
    const std::string lx_dir = lx::default_dir();
    if (!lx_dir.empty()) {
        platform::make_dirs(lx_dir);
        lx::Engine::instance().load_dir(lx_dir);
    }
    lx::sub::Store::instance().load();
    webdav::Store::instance().load();

    g_initialized = true;
    AINO_LOGI("AinoCore initialized: providers=%zu sources=%zu",
              prov::Host::instance().keys().size(),
              lx::Engine::instance().entries().size());
    return JNI_TRUE;
}

JNIEXPORT jstring JNICALL Java_com_aino_player_core_NativeCore_nativeSearch(
    JNIEnv* env, jobject,
    jstring j_query, jint source_mask, jint limit_per_source,
    jstring j_ne_cookie, jstring j_qq_cookie) {
    const std::string query = from_jstring(env, j_query);
    music::Settings st;
    st.netease_cookie = from_jstring(env, j_ne_cookie);
    st.qq_cookie = from_jstring(env, j_qq_cookie);
    bool any = false;
    for (int i = 0; i < music::kSourceCount; ++i) {
        st.enable[i] = ((unsigned(source_mask) >> i) & 1u) != 0;
        if (st.enable[i]) any = true;
    }
    if (!any) { st.enable[0] = true; st.enable[1] = true; }
    prov::Host::instance().set_credentials(st.netease_cookie, st.qq_cookie);

    auto res = music::run_search(query, st, std::clamp<int>(limit_per_source, 5, 30));
    music::fill_covers(res.tracks, st);

    std::string out = "{\"elapsedMs\":" + std::to_string(res.elapsed_ms) +
                      ",\"tracks\":" + encode_track_list_json(res.tracks) + ",\"reports\":[";
    for (size_t i = 0; i < res.reports.size(); ++i) {
        if (i) out += ',';
        const auto& r = res.reports[i];
        out += "{\"source\":" + std::to_string(int(r.source)) +
               ",\"name\":" + js::quote(music::source_name(r.source)) +
               ",\"ok\":" + std::string(r.ok ? "true" : "false") +
               ",\"count\":" + std::to_string(r.count) +
               ",\"error\":" + js::quote(r.err) + "}";
    }
    out += "]}";
    return to_jstring(env, out);
}

JNIEXPORT jstring JNICALL Java_com_aino_player_core_NativeCore_nativeResolve(
    JNIEnv* env, jobject,
    jstring j_track_json, jint quality, jint lane_pref, jboolean smart_switch,
    jstring j_ne_cookie, jstring j_qq_cookie) {
    music::Track track;
    if (!decode_track_json(from_jstring(env, j_track_json), track)) {
        return to_jstring(env, "{\"ok\":false,\"reason\":\"曲目数据无效\"}");
    }
    music::Settings st;
    st.quality = std::clamp<int>(quality, 0, 2);
    st.lane_pref = std::clamp<int>(lane_pref, 0, 1);
    st.source_smart_switch = (smart_switch == JNI_TRUE);
    st.netease_cookie = from_jstring(env, j_ne_cookie);
    st.qq_cookie = from_jstring(env, j_qq_cookie);
    prov::Host::instance().set_credentials(st.netease_cookie, st.qq_cookie);

    // 依次尝试曲目的所有可用平台变体（当前选中优先）
    std::vector<size_t> order;
    const size_t primary = size_t(std::clamp(track.chosen, 0, int(track.variants.size()) - 1));
    order.push_back(primary);
    for (size_t i = 0; i < track.variants.size(); ++i) {
        if (i != primary) order.push_back(i);
    }

    music::ResolveResult best;
    std::string last_reason;
    for (size_t idx : order) {
        const auto rr = music::resolve(track.variants[idx], st);
        if (rr.ok && !rr.url.empty()) {
            best = rr;
            break;
        }
        if (!rr.reason.empty()) last_reason = rr.reason;
    }

    if (!best.ok) {
        return to_jstring(env, "{\"ok\":false,\"reason\":" +
                          js::quote(last_reason.empty() ? "未能解析到可播放地址，请先在设置中导入在线音源" : last_reason) + "}");
    }

    std::string out = "{\"ok\":true,\"url\":" + js::quote(best.url) +
                      ",\"engine\":" + js::quote(best.engine) +
                      ",\"detail\":" + js::quote(best.detail) +
                      ",\"lane\":" + std::to_string(int(best.lane)) + ",\"headers\":[";
    for (size_t i = 0; i < best.headers.size(); ++i) {
        if (i) out += ',';
        out += js::quote(best.headers[i]);
    }
    out += "]}";
    return to_jstring(env, out);
}

JNIEXPORT jstring JNICALL Java_com_aino_player_core_NativeCore_nativeFetchLyrics(
    JNIEnv* env, jobject, jstring j_track_json, jstring j_ne_cookie, jstring j_qq_cookie) {
    music::Track track;
    if (!decode_track_json(from_jstring(env, j_track_json), track)) {
        return to_jstring(env, "{\"ok\":false,\"error\":\"曲目无效\",\"lines\":[]}");
    }
    music::Settings st;
    st.netease_cookie = from_jstring(env, j_ne_cookie);
    st.qq_cookie = from_jstring(env, j_qq_cookie);
    for (music::Source s : music::kPlatforms) st.enable[int(s)] = true;
    const auto doc = lyr::fetch(track, st, 8000);
    std::string out = "{\"ok\":" + std::string(!doc.empty() ? "true" : "false") +
                      ",\"synced\":" + std::string(doc.synced ? "true" : "false") +
                      ",\"origin\":" + js::quote(doc.origin) +
                      ",\"error\":" + js::quote(doc.error) + ",\"lines\":[";
    for (size_t i = 0; i < doc.lines.size(); ++i) {
        if (i) out += ',';
        out += "{\"ms\":" + std::to_string(doc.lines[i].ms) +
               ",\"text\":" + js::quote(doc.lines[i].text) +
               ",\"translation\":" + js::quote(doc.lines[i].translation) + "}";
    }
    out += "]}";
    return to_jstring(env, out);
}

JNIEXPORT jstring JNICALL Java_com_aino_player_core_NativeCore_nativeDiscover(
    JNIEnv* env, jobject, jint source_id, jint page) {
    const auto src = static_cast<music::Source>(source_id);
    std::string err;
    const auto p = disc::playlists(src, std::max(1, int(page)), 18, {}, err, 10000);
    std::string out = "{\"error\":" + js::quote(err) +
                      ",\"more\":" + std::string(p.more ? "true" : "false") + ",\"cards\":[";
    for (size_t i = 0; i < p.cards.size(); ++i) {
        if (i) out += ',';
        const auto& c = p.cards[i];
        out += "{\"source\":" + std::to_string(int(c.source)) +
               ",\"id\":" + js::quote(c.id) +
               ",\"name\":" + js::quote(c.name) +
               ",\"cover\":" + js::quote(c.cover) +
               ",\"creator\":" + js::quote(c.creator) +
               ",\"plays\":" + std::to_string(c.plays) +
               ",\"playsText\":" + js::quote(disc::human_count(c.plays)) +
               ",\"count\":" + std::to_string(c.count) +
               ",\"official\":" + std::string(c.official ? "true" : "false") + "}";
    }
    out += "]}";
    return to_jstring(env, out);
}

JNIEXPORT jstring JNICALL Java_com_aino_player_core_NativeCore_nativeFetchOnlinePlaylist(
    JNIEnv* env, jobject, jint source_id, jstring j_playlist_id, jstring j_cookie) {
    const auto src = static_cast<music::Source>(source_id);
    const std::string pid = from_jstring(env, j_playlist_id);
    const std::string cookie = from_jstring(env, j_cookie);
    std::string err;
    std::vector<music::Track> tracks;
    if (src == music::Source::Netease) {
        tracks = ne::fetch_playlist(cookie, pid, err, 10000);
    } else if (src == music::Source::QQ) {
        tracks = qq::fetch_playlist(cookie, pid, "", err, 10000, /*plaza=*/true);
    } else {
        err = "该平台暂不支持直接拉取歌单";
    }
    const std::string out = "{\"error\":" + js::quote(err) +
                            ",\"tracks\":" + encode_track_list_json(tracks) + "}";
    return to_jstring(env, out);
}

// ---------------------------------------------------------------- 本地资料库（收藏/歌单/最近播放）

JNIEXPORT jstring JNICALL Java_com_aino_player_core_NativeCore_nativeGetLibrary(JNIEnv* env, jobject) {
    std::lock_guard<std::mutex> lock(g_lib_mu);
    std::string json, err;
    if (!g_library.encode_json(json, err)) {
        return to_jstring(env, "{\"playlists\":[],\"recent\":[]}");
    }
    return to_jstring(env, json);
}

JNIEXPORT jboolean JNICALL Java_com_aino_player_core_NativeCore_nativeToggleFavorite(
    JNIEnv* env, jobject, jstring j_track_json) {
    music::Track track;
    if (!decode_track_json(from_jstring(env, j_track_json), track)) return JNI_FALSE;
    std::lock_guard<std::mutex> lock(g_lib_mu);
    const bool added = g_library.toggle(track);
    std::string err;
    save_library_locked(err);
    return added ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL Java_com_aino_player_core_NativeCore_nativeCreatePlaylist(
    JNIEnv* env, jobject, jstring j_name) {
    const std::string name = music::text::trim(from_jstring(env, j_name));
    if (name.empty()) return to_jstring(env, "{\"ok\":false,\"error\":\"歌单名称不能为空\"}");
    std::lock_guard<std::mutex> lock(g_lib_mu);
    library::Playlist pl;
    const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    pl.key = "local#" + std::to_string(now_ms);
    pl.name = name;
    pl.source = music::Source::Local;
    g_library.upsert(pl);
    std::string err;
    const bool ok = save_library_locked(err);
    return to_jstring(env, "{\"ok\":" + std::string(ok ? "true" : "false") +
                      ",\"key\":" + js::quote(pl.key) +
                      ",\"error\":" + js::quote(err) + "}");
}

JNIEXPORT jboolean JNICALL Java_com_aino_player_core_NativeCore_nativeDeletePlaylist(
    JNIEnv* env, jobject, jstring j_key) {
    const std::string key = from_jstring(env, j_key);
    if (key.empty() || key == "favorites") return JNI_FALSE;
    std::lock_guard<std::mutex> lock(g_lib_mu);
    auto& list = g_library.playlists;
    const auto before = list.size();
    list.erase(std::remove_if(list.begin(), list.end(), [&](const library::Playlist& p) {
        return p.key == key;
    }), list.end());
    if (list.size() == before) return JNI_FALSE;
    std::string err;
    save_library_locked(err);
    return JNI_TRUE;
}

JNIEXPORT jboolean JNICALL Java_com_aino_player_core_NativeCore_nativeAddTrackToPlaylist(
    JNIEnv* env, jobject, jstring j_key, jstring j_track_json) {
    const std::string key = from_jstring(env, j_key);
    music::Track track;
    if (key.empty() || !decode_track_json(from_jstring(env, j_track_json), track)) return JNI_FALSE;
    std::lock_guard<std::mutex> lock(g_lib_mu);
    for (auto& pl : g_library.playlists) {
        if (pl.key != key) continue;
        const bool exists = std::any_of(pl.tracks.begin(), pl.tracks.end(), [&](const music::Track& t) {
            return library::same_track(t, track);
        });
        if (!exists) {
            pl.tracks.push_back(track);
            if (pl.cover.empty() && !track.cover_url.empty()) pl.cover = track.cover_url;
            std::string err;
            save_library_locked(err);
        }
        return JNI_TRUE;
    }
    return JNI_FALSE;
}

JNIEXPORT jboolean JNICALL Java_com_aino_player_core_NativeCore_nativeRemoveTrackFromPlaylist(
    JNIEnv* env, jobject, jstring j_key, jstring j_track_json) {
    const std::string key = from_jstring(env, j_key);
    music::Track track;
    if (key.empty() || !decode_track_json(from_jstring(env, j_track_json), track)) return JNI_FALSE;
    std::lock_guard<std::mutex> lock(g_lib_mu);
    for (auto& pl : g_library.playlists) {
        if (pl.key != key) continue;
        auto& tracks = pl.tracks;
        for (auto it = tracks.begin(); it != tracks.end(); ++it) {
            if (library::same_track(*it, track)) {
                tracks.erase(it);
                std::string err;
                save_library_locked(err);
                return JNI_TRUE;
            }
        }
    }
    return JNI_FALSE;
}

JNIEXPORT void JNICALL Java_com_aino_player_core_NativeCore_nativeRememberRecent(
    JNIEnv* env, jobject, jstring j_track_json) {
    music::Track track;
    if (!decode_track_json(from_jstring(env, j_track_json), track)) return;
    std::lock_guard<std::mutex> lock(g_lib_mu);
    g_library.remember(track);
    std::string err;
    save_library_locked(err);
}

// ---------------------------------------------------------------- 落雪音源与在线订阅

JNIEXPORT jstring JNICALL Java_com_aino_player_core_NativeCore_nativeGetSourcesAndSubscriptions(
    JNIEnv* env, jobject) {
    auto& engine = lx::Engine::instance();
    auto& store = lx::sub::Store::instance();
    store.load();
    const auto infos = engine.script_infos();
    const auto failures = engine.failures();
    const auto subs = store.list();
    const auto subs_by_file = store.by_file_key();

    std::string out = "{\"autoUpdateOnStart\":" + std::string(store.auto_update_on_start() ? "true" : "false") +
                      ",\"sources\":[";
    for (size_t i = 0; i < infos.size(); ++i) {
        if (i) out += ',';
        const auto& info = infos[i];
        const std::string fname = platform::fs::u8path(info.file).filename().u8string();
        const auto sub_it = subs_by_file.find(lx::Engine::canonical_file_key(fname));
        const bool subscribed = sub_it != subs_by_file.end();
        out += "{\"file\":" + js::quote(info.file) +
               ",\"filename\":" + js::quote(fname) +
               ",\"name\":" + js::quote(info.name) +
               ",\"version\":" + js::quote(info.version) +
               ",\"author\":" + js::quote(info.author) +
               ",\"description\":" + js::quote(info.description) +
               ",\"ok\":true" +
               ",\"subscribed\":" + std::string(subscribed ? "true" : "false") +
               ",\"subscriptionId\":" + js::quote(subscribed ? sub_it->second.id : "") +
               ",\"subscriptionUrl\":" + js::quote(subscribed ? sub_it->second.url : "") + "}";
    }
    for (size_t i = 0; i < failures.size(); ++i) {
        if (!infos.empty() || i) out += ',';
        out += "{\"file\":" + js::quote(failures[i].first) +
               ",\"filename\":" + js::quote(failures[i].first) +
               ",\"name\":" + js::quote(failures[i].first) +
               ",\"version\":\"\",\"author\":\"\",\"description\":\"\",\"ok\":false" +
               ",\"error\":" + js::quote(failures[i].second) +
               ",\"subscribed\":false,\"subscriptionId\":\"\",\"subscriptionUrl\":\"\"}";
    }
    out += "],\"subscriptions\":[";
    for (size_t i = 0; i < subs.size(); ++i) {
        if (i) out += ',';
        const auto& s = subs[i];
        out += "{\"id\":" + js::quote(s.id) +
               ",\"url\":" + js::quote(s.url) +
               ",\"name\":" + js::quote(s.name) +
               ",\"version\":" + js::quote(s.version) +
               ",\"author\":" + js::quote(s.author) +
               ",\"file\":" + js::quote(s.file) +
               ",\"updatedAt\":" + std::to_string(s.updated_at) +
               ",\"updatedText\":" + js::quote(lx::sub::format_timestamp(s.updated_at)) +
               ",\"lastStatus\":" + js::quote(s.last_status) +
               ",\"lastOk\":" + std::string(s.last_ok ? "true" : "false") + "}";
    }
    out += "]}";
    return to_jstring(env, out);
}

JNIEXPORT jstring JNICALL Java_com_aino_player_core_NativeCore_nativeImportSourceUrl(
    JNIEnv* env, jobject, jstring j_url, jboolean subscribe) {
    std::string normalized, err;
    if (!lx::sub::normalize_url(from_jstring(env, j_url), normalized, err)) {
        return to_jstring(env, "{\"ok\":false,\"message\":" + js::quote(err) + "}");
    }
    const std::string dir = lx::default_dir();
    if (dir.empty()) return to_jstring(env, "{\"ok\":false,\"message\":\"无法访问音源目录\"}");
    platform::make_dirs(dir);
    const auto outcome = lx::sub::pull_and_install(
        normalized, subscribe == JNI_TRUE, dir, lx::Engine::instance(), lx::sub::Store::instance());
    const bool ok = outcome.kind != lx::sub::SyncOutcome::Kind::Failed;
    return to_jstring(env, "{\"ok\":" + std::string(ok ? "true" : "false") +
                      ",\"message\":" + js::quote(ok ? outcome.message : outcome.error) + "}");
}

JNIEXPORT jstring JNICALL Java_com_aino_player_core_NativeCore_nativeUpdateSubscription(
    JNIEnv* env, jobject, jstring j_id) {
    lx::sub::Subscription target;
    auto& store = lx::sub::Store::instance();
    if (!store.find_by_id(from_jstring(env, j_id), target)) {
        return to_jstring(env, "{\"ok\":false,\"message\":\"未找到该订阅记录\"}");
    }
    const std::string dir = lx::default_dir();
    platform::make_dirs(dir);
    const auto outcome = lx::sub::pull_and_install(target.url, true, dir, lx::Engine::instance(), store, &target);
    const bool ok = outcome.kind != lx::sub::SyncOutcome::Kind::Failed;
    return to_jstring(env, "{\"ok\":" + std::string(ok ? "true" : "false") +
                      ",\"message\":" + js::quote(ok ? outcome.message : outcome.error) + "}");
}

JNIEXPORT jstring JNICALL Java_com_aino_player_core_NativeCore_nativeUpdateAllSubscriptions(JNIEnv* env, jobject) {
    auto& store = lx::sub::Store::instance();
    store.load();
    const auto list = store.list();
    if (list.empty()) {
        return to_jstring(env, "{\"ok\":true,\"message\":\"暂无已订阅音源\"}");
    }
    const std::string dir = lx::default_dir();
    platform::make_dirs(dir);
    int updated = 0, unchanged = 0, failed = 0;
    for (const auto& sub : list) {
        const auto outcome = lx::sub::pull_and_install(sub.url, true, dir, lx::Engine::instance(), store, &sub);
        if (outcome.kind == lx::sub::SyncOutcome::Kind::Updated || outcome.kind == lx::sub::SyncOutcome::Kind::Imported)
            ++updated;
        else if (outcome.kind == lx::sub::SyncOutcome::Kind::Unchanged)
            ++unchanged;
        else
            ++failed;
    }
    std::string msg = "订阅更新完成：更新 " + std::to_string(updated) + " · 最新 " + std::to_string(unchanged);
    if (failed) msg += " · 失败 " + std::to_string(failed);
    return to_jstring(env, "{\"ok\":" + std::string(failed == 0 ? "true" : "false") +
                      ",\"message\":" + js::quote(msg) + "}");
}

JNIEXPORT jstring JNICALL Java_com_aino_player_core_NativeCore_nativeRemoveSubscription(
    JNIEnv* env, jobject, jstring j_id) {
    lx::sub::Subscription removed;
    std::string err;
    const bool ok = lx::sub::Store::instance().remove_by_id(from_jstring(env, j_id), &removed, err);
    return to_jstring(env, "{\"ok\":" + std::string(ok ? "true" : "false") +
                      ",\"message\":" + js::quote(ok ? ("已取消订阅 " + (removed.name.empty() ? removed.file : removed.name)) : err) + "}");
}

JNIEXPORT jboolean JNICALL Java_com_aino_player_core_NativeCore_nativeSetSubAutoUpdate(
    JNIEnv*, jobject, jboolean enabled) {
    std::string err;
    return lx::sub::Store::instance().set_auto_update_on_start(enabled == JNI_TRUE, err) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL Java_com_aino_player_core_NativeCore_nativeRemoveSource(
    JNIEnv* env, jobject, jstring j_file) {
    std::string err;
    const bool ok = lx::Engine::instance().remove_source(from_jstring(env, j_file), err);
    return to_jstring(env, "{\"ok\":" + std::string(ok ? "true" : "false") +
                      ",\"message\":" + js::quote(ok ? "已移除音源" : err) + "}");
}

// ---------------------------------------------------------------- WebDAV 云同步（与 PC 端 sync-bundle.json 完全互通）

JNIEXPORT jstring JNICALL Java_com_aino_player_core_NativeCore_nativeGetWebdavConfig(JNIEnv* env, jobject) {
    return to_jstring(env, encode_webdav_config_json(webdav::Store::instance().get()));
}

JNIEXPORT jstring JNICALL Java_com_aino_player_core_NativeCore_nativeSaveWebdavConfig(
    JNIEnv* env, jobject, jstring j_config_json) {
    js::Value root;
    if (!js::parse(from_jstring(env, j_config_json), root) || !root.is_object()) {
        return to_jstring(env, "{\"ok\":false,\"message\":\"WebDAV 配置格式无效\"}");
    }
    webdav::Config cfg = webdav::Store::instance().get();
    cfg.url = root["url"].str();
    cfg.username = root["username"].str();
    cfg.password = root["password"].str();
    cfg.remote_dir = root["remoteDir"].str("aino-player");
    cfg.sync_cookies = root["syncCookies"].truthy();
    cfg.auto_sync_on_start = root["autoSyncOnStart"].truthy();
    std::string err;
    const bool ok = webdav::Store::instance().save(cfg, err);
    return to_jstring(env, "{\"ok\":" + std::string(ok ? "true" : "false") +
                      ",\"message\":" + js::quote(ok ? "已保存" : err) + "}");
}

JNIEXPORT jstring JNICALL Java_com_aino_player_core_NativeCore_nativeWebdavTest(JNIEnv* env, jobject) {
    auto cfg = webdav::Store::instance().get();
    std::string msg, err;
    const bool ok = webdav::test_connection(cfg, msg, err);
    cfg.last_ok = ok;
    cfg.last_status = ok ? msg : err;
    std::string ignore;
    webdav::Store::instance().save(cfg, ignore);
    return to_jstring(env, "{\"ok\":" + std::string(ok ? "true" : "false") +
                      ",\"message\":" + js::quote(cfg.last_status) + "}");
}

JNIEXPORT jstring JNICALL Java_com_aino_player_core_NativeCore_nativeWebdavUpload(
    JNIEnv* env, jobject, jstring j_prefs_json) {
    auto cfg = webdav::Store::instance().get();
    library::Library lib_copy;
    {
        std::lock_guard<std::mutex> lock(g_lib_mu);
        lib_copy = g_library;
    }
    auto& sub_store = lx::sub::Store::instance();
    sub_store.load();
    const auto subs = sub_store.list();
    const bool sub_auto = sub_store.auto_update_on_start();
    const long long now_sec = static_cast<long long>(std::time(nullptr));

    std::string payload, etag, err;
    const std::string prefs = from_jstring(env, j_prefs_json);
    if (!webdav::encode_bundle(lib_copy, prefs.empty() ? "{}" : prefs, sub_auto, subs, AINO_PLAYER_VERSION, now_sec, payload, err) ||
        !webdav::put_bundle(cfg, payload, etag, err)) {
        cfg.last_ok = false; cfg.last_status = err;
        std::string ignore; webdav::Store::instance().save(cfg, ignore);
        return to_jstring(env, "{\"ok\":false,\"message\":" + js::quote(err) + "}");
    }
    const std::string status = "已上传到云端（" + std::to_string(lib_copy.playlists.size()) +
                               " 个歌单 · " + std::to_string(subs.size()) + " 个订阅）";
    cfg.last_ok = true;
    cfg.last_sync_at = now_sec;
    if (!etag.empty()) cfg.last_etag = etag;
    cfg.last_status = status;
    std::string ignore; webdav::Store::instance().save(cfg, ignore);
    return to_jstring(env, "{\"ok\":true,\"message\":" + js::quote(status) +
                      ",\"lastSyncAt\":" + std::to_string(now_sec) + "}");
}

JNIEXPORT jstring JNICALL Java_com_aino_player_core_NativeCore_nativeWebdavDownload(JNIEnv* env, jobject) {
    auto cfg = webdav::Store::instance().get();
    std::string body, etag, err;
    bool not_found = false;
    if (!webdav::get_bundle(cfg, body, etag, not_found, err)) {
        const std::string msg = not_found ? "云端尚无同步数据，请先上传" : err;
        cfg.last_ok = false; cfg.last_status = msg;
        std::string ignore; webdav::Store::instance().save(cfg, ignore);
        return to_jstring(env, "{\"ok\":false,\"message\":" + js::quote(msg) + "}");
    }
    webdav::SyncBundle remote;
    if (!webdav::decode_bundle(body, remote, err)) {
        cfg.last_ok = false; cfg.last_status = err;
        std::string ignore; webdav::Store::instance().save(cfg, ignore);
        return to_jstring(env, "{\"ok\":false,\"message\":" + js::quote(err) + "}");
    }
    int subs_added = 0, subs_pulled = 0, subs_failed = 0;
    apply_remote_subscriptions(remote, true, subs_added, subs_pulled, subs_failed);

    size_t playlist_count = 0;
    {
        std::lock_guard<std::mutex> lock(g_lib_mu);
        if (remote.has_library) {
            g_library = webdav::merge_libraries(g_library, remote.library, true);
            std::string save_err;
            save_library_locked(save_err);
        }
        playlist_count = g_library.playlists.size();
    }
    const long long now_sec = static_cast<long long>(std::time(nullptr));
    std::string status = "已从云端拉取（" + std::to_string(playlist_count) + " 个歌单";
    if (subs_added || subs_pulled) status += " · 订阅新增 " + std::to_string(subs_added) + " / 拉取 " + std::to_string(subs_pulled);
    if (subs_failed) status += " · 失败 " + std::to_string(subs_failed);
    status += "）";

    cfg.last_ok = true; cfg.last_sync_at = now_sec;
    if (!etag.empty()) cfg.last_etag = etag;
    cfg.last_status = status;
    std::string ignore; webdav::Store::instance().save(cfg, ignore);
    return to_jstring(env, "{\"ok\":true,\"message\":" + js::quote(status) +
                      ",\"lastSyncAt\":" + std::to_string(now_sec) +
                      ",\"preferences\":" + extract_preferences_raw(body) + "}");
}

JNIEXPORT jstring JNICALL Java_com_aino_player_core_NativeCore_nativeWebdavSync(
    JNIEnv* env, jobject, jstring j_prefs_json) {
    auto cfg = webdav::Store::instance().get();
    const std::string local_prefs = from_jstring(env, j_prefs_json);
    std::string body, etag, err;
    bool not_found = false;
    const bool got = webdav::get_bundle(cfg, body, etag, not_found, err);

    if (not_found) {
        return Java_com_aino_player_core_NativeCore_nativeWebdavUpload(env, nullptr, j_prefs_json);
    }
    if (!got) {
        cfg.last_ok = false; cfg.last_status = err;
        std::string ignore; webdav::Store::instance().save(cfg, ignore);
        return to_jstring(env, "{\"ok\":false,\"message\":" + js::quote(err) + "}");
    }

    webdav::SyncBundle remote;
    if (!webdav::decode_bundle(body, remote, err)) {
        cfg.last_ok = false; cfg.last_status = err;
        std::string ignore; webdav::Store::instance().save(cfg, ignore);
        return to_jstring(env, "{\"ok\":false,\"message\":" + js::quote(err) + "}");
    }

    const bool prefer_remote = remote.updated_at > cfg.last_sync_at;
    int subs_added = 0, subs_pulled = 0, subs_failed = 0;
    apply_remote_subscriptions(remote, prefer_remote, subs_added, subs_pulled, subs_failed);

    library::Library merged_lib;
    {
        std::lock_guard<std::mutex> lock(g_lib_mu);
        merged_lib = remote.has_library ? webdav::merge_libraries(g_library, remote.library, prefer_remote) : g_library;
        g_library = merged_lib;
        std::string save_err;
        save_library_locked(save_err);
    }

    auto& sub_store = lx::sub::Store::instance();
    sub_store.load();
    const auto final_subs = sub_store.list();
    const bool final_sub_auto = sub_store.auto_update_on_start();
    const long long now_sec = static_cast<long long>(std::time(nullptr));

    const std::string effective_prefs = merge_preferences_json(remote.preferences, local_prefs, prefer_remote);
    std::string payload, put_etag;
    if (!webdav::encode_bundle(merged_lib, effective_prefs, final_sub_auto, final_subs, AINO_PLAYER_VERSION, now_sec, payload, err) ||
        !webdav::put_bundle(cfg, payload, put_etag, err)) {
        cfg.last_ok = false; cfg.last_status = err;
        std::string ignore; webdav::Store::instance().save(cfg, ignore);
        return to_jstring(env, "{\"ok\":false,\"message\":" + js::quote("合并后回写失败：" + err) + "}");
    }

    std::string status = "双向同步完成（" + std::to_string(merged_lib.playlists.size()) +
                         " 个歌单 · " + std::to_string(final_subs.size()) + " 个订阅";
    if (subs_added) status += " · 新增 " + std::to_string(subs_added);
    if (subs_pulled) status += " · 拉取脚本 " + std::to_string(subs_pulled);
    if (subs_failed) status += " · 失败 " + std::to_string(subs_failed);
    status += "）";

    cfg.last_ok = true; cfg.last_sync_at = now_sec;
    if (!put_etag.empty()) cfg.last_etag = put_etag;
    cfg.last_status = status;
    std::string ignore; webdav::Store::instance().save(cfg, ignore);
    return to_jstring(env, "{\"ok\":true,\"message\":" + js::quote(status) +
                      ",\"lastSyncAt\":" + std::to_string(now_sec) +
                      ",\"preferRemote\":" + std::string(prefer_remote ? "true" : "false") +
                      ",\"preferences\":" + extract_preferences_raw(body) + "}");
}

}  // extern "C"
