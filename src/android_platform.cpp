// Android 平台层：JNI 网络执行器（OkHttp 桥）、系统 Intent、文件选择、媒体会话。
// 桌面版由 desktop.cpp 提供实现；Android 不依赖 X11/D-Bus，这里给出轻量等价物。
#include "platform.hpp"
#include <jni.h>
#include <android/log.h>
#include <android/native_activity.h>
#include <cstring>
#include <sstream>
#include "net.hpp"

namespace {

std::mutex event_mutex;
std::vector<platform::MediaEvent> events;
std::function<void()> notify;
JavaVM* g_vm = nullptr;
jobject g_activity = nullptr;  // android.app.Activity 全局引用（NativeActivity 实例）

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

struct EnvGuard {
    JNIEnv* env = nullptr;
    bool attached = false;
    EnvGuard() {
        if (!g_vm) return;
        if (g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_EDETACHED) {
            if (g_vm->AttachCurrentThread(&env, nullptr) == JNI_OK) attached = true;
        }
    }
    ~EnvGuard() {
        if (attached && g_vm) g_vm->DetachCurrentThread();
    }
};

std::string from_jstring(JNIEnv* env, jstring value) {
    if (!value) return {};
    auto utf = env->GetStringChars(value, nullptr);
    if (!utf) return {};
    std::string out;
    try {
        std::u16string text(utf, utf + env->GetStringLength(value));
        out = std::wstring_convert<std::codecvt_utf8_utf16<char16_t>, char16_t>{}.to_bytes(text);
    } catch (...) {}
    env->ReleaseStringChars(value, utf);
    return out;
}

jstring java_string(JNIEnv* env, const std::string& value) {
    try {
        auto u16 = std::wstring_convert<std::codecvt_utf8_utf16<char16_t>, char16_t>{}.from_bytes(value);
        return env->NewString(reinterpret_cast<const jchar*>(u16.data()), jsize(u16.size()));
    } catch (...) { return env->NewStringUTF(""); }
}

// 通过 Activity 的 ClassLoader 查找应用类（原生线程的 FindClass 只能看到系统类）。
jclass find_app_class(JNIEnv* env, const char* name) {
    if (!g_activity) return nullptr;
    jclass activity_cls = env->GetObjectClass(g_activity);
    if (!activity_cls) { env->ExceptionClear(); return nullptr; }
    jmethodID get_loader = env->GetMethodID(activity_cls, "getClassLoader", "()Ljava/lang/ClassLoader;");
    env->DeleteLocalRef(activity_cls);
    if (!get_loader) { env->ExceptionClear(); return nullptr; }
    jobject loader = env->CallObjectMethod(g_activity, get_loader);
    if (!loader) { env->ExceptionClear(); return nullptr; }
    jclass loader_cls = env->GetObjectClass(loader);
    jmethodID load_class = env->GetMethodID(loader_cls, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    env->DeleteLocalRef(loader_cls);
    if (!load_class) { env->ExceptionClear(); env->DeleteLocalRef(loader); return nullptr; }
    jstring jname = env->NewStringUTF(name);
    jclass cls = jname ? static_cast<jclass>(env->CallObjectMethod(loader, load_class, jname)) : nullptr;
    if (jname) env->DeleteLocalRef(jname);
    env->DeleteLocalRef(loader);
    if (!cls) env->ExceptionClear();
    return cls;
}

thread_local const net::Request* current_request = nullptr;

net::Response jni_http_execute(const net::Request& req) {
    net::Response out;
    EnvGuard guard;
    JNIEnv* env = guard.env;
    if (!env || !g_http.bridge_cls || !g_http.execute_mid) {
        out.error = "JNI HTTP 桥不可用";
        return out;
    }
    if (env->PushLocalFrame(96) < 0) {
        out.error = "JNI 内存帧不足";
        return out;
    }
    jclass str_cls = env->FindClass("java/lang/String");
    const std::string method = req.method.empty() ? (req.body.empty() ? "GET" : "POST") : req.method;
    jstring j_method = env->NewStringUTF(method.c_str());
    jstring j_url = java_string(env, req.url);
    jobjectArray j_headers = env->NewObjectArray(jsize(req.headers.size()), str_cls, nullptr);
    for (size_t i = 0; i < req.headers.size(); ++i) {
        jstring h = java_string(env, req.headers[i]);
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

    auto* previous = current_request;
    current_request = &req;
    jobject j_resp = env->CallStaticObjectMethod(
        g_http.bridge_cls, g_http.execute_mid,
        j_method, j_url, j_headers, j_body,
        static_cast<jint>(req.timeout_ms),
        static_cast<jboolean>(req.follow_redirects ? JNI_TRUE : JNI_FALSE),
        max_body,
        static_cast<jboolean>(protect_creds),
        static_cast<jboolean>(bool(req.stream)));
    current_request = previous;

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
        env->DeleteLocalRef(j_rb);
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
            if (s) env->DeleteLocalRef(s);
        }
        env->DeleteLocalRef(j_cookies);
    }
    if (auto j_hdrs = static_cast<jobjectArray>(env->GetObjectField(j_resp, g_http.f_headers))) {
        const jsize n = env->GetArrayLength(j_hdrs);
        for (jsize i = 0; i < n; ++i) {
            auto s = static_cast<jstring>(env->GetObjectArrayElement(j_hdrs, i));
            const std::string line = from_jstring(env, s);
            if (s) env->DeleteLocalRef(s);
            const auto colon = line.find(':');
            if (colon != std::string::npos) {
                out.headers.emplace_back(line.substr(0, colon), line.substr(colon + 1));
            }
        }
        env->DeleteLocalRef(j_hdrs);
    }

    env->PopLocalFrame(nullptr);
    return out;
}

}  // namespace

extern "C" JNIEXPORT jboolean JNICALL Java_com_aino_player_core_HttpBridge_chunk(
        JNIEnv* env, jclass, jbyteArray bytes, jint count, jlong length) {
    if (!current_request || !current_request->stream || count <= 0 || count > 16384 ||
        !bytes || count > env->GetArrayLength(bytes)) return JNI_FALSE;
    char buffer[16384];
    env->GetByteArrayRegion(bytes, 0, count, reinterpret_cast<jbyte*>(buffer));
    if (env->ExceptionCheck()) return JNI_FALSE;
    try { return current_request->stream(buffer, size_t(count), length); }
    catch (...) { return JNI_FALSE; }
}

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    g_vm = vm;
    return JNI_VERSION_1_6;
}

namespace platform {

void android_initialize(void* raw_activity) {
    auto* activity = static_cast<ANativeActivity*>(raw_activity);
    if (activity && activity->vm) g_vm = activity->vm;
    if (!g_vm) return;
    EnvGuard guard;
    JNIEnv* env = guard.env;
    if (!env) return;
    if (activity && activity->clazz && !g_activity) {
        g_activity = env->NewGlobalRef(activity->clazz);
    }
    jclass bridge = find_app_class(env, "com.aino.player.core.HttpBridge");
    jclass response = find_app_class(env, "com.aino.player.core.HttpBridgeResponse");
    if (!bridge || !response) {
        __android_log_print(ANDROID_LOG_ERROR, "AinoPlayer", "找不到 HttpBridge 类，网络功能不可用");
        if (env->ExceptionCheck()) env->ExceptionClear();
        return;
    }
    g_http.bridge_cls = static_cast<jclass>(env->NewGlobalRef(bridge));
    g_http.resp_cls = static_cast<jclass>(env->NewGlobalRef(response));
    g_http.execute_mid = env->GetStaticMethodID(
        g_http.bridge_cls, "execute",
        "(Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;[BIZIZZ)Lcom/aino/player/core/HttpBridgeResponse;");
    g_http.f_status = env->GetFieldID(g_http.resp_cls, "status", "I");
    g_http.f_body = env->GetFieldID(g_http.resp_cls, "body", "[B");
    g_http.f_content_type = env->GetFieldID(g_http.resp_cls, "contentType", "Ljava/lang/String;");
    g_http.f_final_url = env->GetFieldID(g_http.resp_cls, "finalUrl", "Ljava/lang/String;");
    g_http.f_error = env->GetFieldID(g_http.resp_cls, "error", "Ljava/lang/String;");
    g_http.f_content_range = env->GetFieldID(g_http.resp_cls, "contentRange", "Ljava/lang/String;");
    g_http.f_location = env->GetFieldID(g_http.resp_cls, "location", "Ljava/lang/String;");
    g_http.f_set_cookies = env->GetFieldID(g_http.resp_cls, "setCookies", "[Ljava/lang/String;");
    g_http.f_headers = env->GetFieldID(g_http.resp_cls, "headers", "[Ljava/lang/String;");
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (!g_http.execute_mid || !g_http.f_status || !g_http.f_body) {
        __android_log_print(ANDROID_LOG_ERROR, "AinoPlayer", "HttpBridge JNI 字段/方法解析失败");
        return;
    }
    net::android_bridge::set_executor(jni_http_execute);
    __android_log_print(ANDROID_LOG_INFO, "AinoPlayer", "Android HTTP 桥初始化完成");
}

bool android_open_url(const std::string& url) {
    if (!g_activity) return false;
    EnvGuard guard;
    JNIEnv* env = guard.env;
    if (!env) return false;
    if (env->PushLocalFrame(24) < 0) return false;
    bool ok = false;
    jclass uri_cls = env->FindClass("android/net/Uri");
    jclass intent_cls = env->FindClass("android/content/Intent");
    if (uri_cls && intent_cls) {
        jmethodID parse = env->GetStaticMethodID(uri_cls, "parse", "(Ljava/lang/String;)Landroid/net/Uri;");
        jmethodID ctor = env->GetMethodID(intent_cls, "<init>", "(Ljava/lang/String;Landroid/net/Uri;)V");
        jclass activity_cls = env->GetObjectClass(g_activity);
        jmethodID start = env->GetMethodID(activity_cls, "startActivity", "(Landroid/content/Intent;)V");
        jstring jurl = java_string(env, url);
        jobject uri = (parse && jurl) ? env->CallStaticObjectMethod(uri_cls, parse, jurl) : nullptr;
        jobject intent = nullptr;
        if (ctor && uri) {
            jstring action = env->NewStringUTF("android.intent.action.VIEW");
            intent = env->NewObject(intent_cls, ctor, action, uri);
        }
        if (intent && start) {
            env->CallVoidMethod(g_activity, start, intent);
            ok = !env->ExceptionCheck();
        }
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->PopLocalFrame(nullptr);
    return ok;
}

void release_unused_memory() {}
static std::atomic<long long> network_handle{0};
extern "C" JNIEXPORT void JNICALL Java_com_aino_player_MainActivity_networkChanged(
        JNIEnv*, jclass, jlong handle) {
    if (network_handle.exchange(handle) == handle) return;
    std::lock_guard<std::mutex> lock(event_mutex);
    if (notify) notify();
}
std::string network_signature() {
    const auto handle = network_handle.load();
    return handle ? "android:" + std::to_string(handle) : std::string();
}
bool android_network_changed() {
    static long long previous = 0;
    const auto current = network_handle.load();
    if (current == previous) return false;
    previous = current;
    return current != 0;
}

std::string local_file_path(const std::string& value) {
    if (value.empty() || value.find('\0') != std::string::npos) return {};
    if (value.rfind("file:", 0) != 0) {
        if (value.find("://") != std::string::npos) return {};
        return value;
    }
    size_t begin = 5;
    if (value.compare(begin, 2, "//") == 0) {
        begin += 2;
        const auto end = value.find('/', begin);
        if (end == std::string::npos) return {};
        const auto host = value.substr(begin, end - begin);
        if (!host.empty() && host != "localhost") return {};
        begin = end;
    }
    if (begin >= value.size() || value[begin] != '/' || value.find_first_of("?#", begin) != std::string::npos) return {};
    std::string path;
    const auto nibble = [](unsigned char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = begin; i < value.size(); ++i) {
        if (value[i] != '%') { path += value[i]; continue; }
        if (i + 2 >= value.size()) return {};
        const int hi = nibble(value[i + 1]), lo = nibble(value[i + 2]);
        if (hi < 0 || lo < 0 || (hi == 0 && lo == 0)) return {};
        path += char(hi * 16 + lo); i += 2;
    }
    return path;
}

std::vector<std::string> local_uri_list(const std::string& value) {
    std::vector<std::string> paths;
    if (value.size() > 2 * 1024 * 1024) return paths;
    std::istringstream lines(value);
    std::string line;
    while (paths.size() < 10000 && std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#' || line.rfind("file:", 0) != 0) continue;
        auto path = local_file_path(line);
        if (!path.empty()) paths.push_back(std::move(path));
    }
    return paths;
}

bool set_default_music_player(std::string& error, const std::function<bool()>&) {
    error = "Android 请在系统设置中管理默认应用";
    return false;
}
bool forward_local_files(const std::vector<std::string>&) { return false; }
bool forward_search(const std::string&) { return false; }

static std::array<int, 4> system_insets{};
extern "C" JNIEXPORT void JNICALL Java_com_aino_player_MainActivity_systemInsets(
        JNIEnv*, jclass, jint left, jint top, jint right, jint bottom) {
    std::lock_guard<std::mutex> lock(event_mutex);
    const std::array<int, 4> next{left, top, right, bottom};
    if (system_insets == next) return;
    system_insets = next;
    if (notify) notify();
}

std::array<int, 4> android_system_insets() {
    std::lock_guard<std::mutex> lock(event_mutex);
    return system_insets;
}

void android_set_wake(std::function<void()> wake) {
    std::lock_guard<std::mutex> lock(event_mutex);
    notify = std::move(wake);
    if (!notify) { events.clear(); system_insets = {}; }
}

extern "C" JNIEXPORT void JNICALL Java_com_aino_player_MainActivity_command(
        JNIEnv* env, jclass, jstring name, jlong value) {
    const auto key = from_jstring(env, name);
    MediaAction action;
    if (key == "play") action = MediaAction::Play;
    else if (key == "pause") action = MediaAction::Pause;
    else if (key == "stop") action = MediaAction::Stop;
    else if (key == "next") action = MediaAction::Next;
    else if (key == "previous") action = MediaAction::Previous;
    else if (key == "seek") action = MediaAction::SeekAbsolute;
    else if (key == "back") action = MediaAction::Quit;
    else return;
    std::lock_guard<std::mutex> lock(event_mutex);
    if (notify && events.size() < 64) {
        events.push_back({action, value});
        notify();
    }
}

std::vector<MediaEvent> android_events() {
    std::lock_guard<std::mutex> lock(event_mutex);
    std::vector<MediaEvent> pending;
    events.swap(pending);
    return pending;
}

struct ActivityCall : EnvGuard {
    jmethodID method = nullptr;
    bool frame = false;
    ActivityCall(const char* name, const char* signature) {
        if (!env || !g_activity || env->PushLocalFrame(16) != JNI_OK) return;
        frame = true;
        auto cls = env->GetObjectClass(g_activity);
        if (cls) method = env->GetMethodID(cls, name, signature);
    }
    ~ActivityCall() {
        if (env && env->ExceptionCheck()) env->ExceptionClear();
        if (frame) env->PopLocalFrame(nullptr);
    }
};

void android_publish(const std::string& title, const std::string& artist, long long position, long long duration, int state) {
    ActivityCall call("publish", "(Ljava/lang/String;Ljava/lang/String;JJI)V");
    if (call.method) call.env->CallVoidMethod(g_activity, call.method, java_string(call.env, title),
        java_string(call.env, artist), jlong(position), jlong(duration), jint(state));
}
std::string android_legacy_preferences() {
    ActivityCall call("legacyPreferences", "()Ljava/lang/String;");
    if (!call.method) return {};
    auto value = static_cast<jstring>(call.env->CallObjectMethod(g_activity, call.method));
    return call.env->ExceptionCheck() ? std::string() : from_jstring(call.env, value);
}
bool android_copy_text(const std::string& text) {
    ActivityCall call("copyText", "(Ljava/lang/String;)V");
    if (!call.method) return false;
    call.env->CallVoidMethod(g_activity, call.method, java_string(call.env, text));
    return !call.env->ExceptionCheck();
}
void android_minimize() {
    ActivityCall call("minimize", "()V");
    if (call.method) call.env->CallVoidMethod(g_activity, call.method);
}

static std::string documents(int kind, const std::string& option, std::vector<std::string>* paths, std::string& error) {
    ActivityCall call("documents", "(IZLjava/lang/String;)[Ljava/lang/String;");
    JNIEnv* env = call.env;
    if (!call.method) { error = "文件选择器不可用"; return {}; }
    auto result = static_cast<jobjectArray>(env->CallObjectMethod(g_activity, call.method,
        jint(kind), jboolean(paths != nullptr), java_string(env, option)));
    if (env->ExceptionCheck() || !result) {
        error = "文件操作失败，请检查文件格式、空间和访问权限";
        return {};
    }
    std::string first;
    for (jsize i = 0; i < env->GetArrayLength(result); ++i) {
        auto text = static_cast<jstring>(env->GetObjectArrayElement(result, i));
        auto path = from_jstring(env, text);
        env->DeleteLocalRef(text);
        if (!i) first = path;
        if (paths) paths->push_back(std::move(path));
    }
    return first;
}

std::string choose_desktop_file(bool folder, const std::atomic<bool>& cancelled, std::string& error,
                                int kind, std::vector<std::string>* multi) {
    if (cancelled.load()) return {};
    const auto path = documents(folder ? -1 : kind, folder && kind ? "recursive" : "", multi, error);
    if (cancelled.load()) { if (multi) multi->clear(); return {}; }
    return path;
}

bool android_export(const std::string& path, std::string& error) {
    return !documents(4, path, nullptr, error).empty();
}

void android_release() {
    net::android_bridge::set_executor({});
    EnvGuard guard;
    if (!guard.env) return;
    if (g_activity) guard.env->DeleteGlobalRef(g_activity);
    if (g_http.bridge_cls) guard.env->DeleteGlobalRef(g_http.bridge_cls);
    if (g_http.resp_cls) guard.env->DeleteGlobalRef(g_http.resp_cls);
    g_activity = nullptr;
    g_http = {};
}

} // namespace platform
