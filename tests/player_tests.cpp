#include "../src/library.hpp"
#include "../src/touch_layout.hpp"
#include "../src/lx_subscription.hpp"
#include "../src/webdav.hpp"
#include "../src/login.h"
#include "../src/audio.hpp"
#include "../src/tag.hpp"
#include "../src/cache.hpp"
#include <iostream>
#include <stdexcept>

static void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
#include "audit_safety.hpp"
int main(int argc, char** argv) {
    try {
        if (argc > 1 && std::string(argv[1]) == "--codec-info") {
            std::cout << audio::decoder_info() << std::endl; return 0;
        }
        if (argc > 1 && std::string(argv[1]) == "--child-sleep") { platform::sleep_ms(3000); return 0; }
        if (argc > 2 && std::string(argv[1]) == "--bilibili-parts-probe") {
            std::string error;
            auto parts = music::bilibili_parts(argv[2], error);
            check(parts.tracks.size() >= 2, error.empty() ? "live video needs at least two parts" : error.c_str());
            std::string previous;
            for (size_t i = 0; i < 2; ++i) {
                const auto& part = parts.tracks[i];
                const auto stream = music::resolve_bilibili(part.current(), {});
                check(stream.ok, stream.reason.c_str());
                const auto probe = net::probe_audio(stream.url, stream.headers, 6000);
                check(probe.playable, probe.reason.c_str());
                check(stream.url != previous, "different selected cids resolve to different audio"); previous = stream.url;
                std::cout << "part=" << i + 1 << " cid=" << part.current().native_id << " duration_ms=" << part.duration_ms
                          << " bytes=" << probe.total_bytes << '\n';
                if (i == 1 && argc > 3) {
                    std::atomic<bool> cancel{false};
                    check(net::download(stream.url, argv[3], stream.headers, [](long long, long long) {}, cancel, error, 30000), error.c_str());
                    std::string playable;
                    check(audio::prepare_file(argv[3], playable, error, std::string(argv[3]) + ".pcm.wav"), error.c_str());
                    const auto info = audio::inspect_mp3(playable);
                    check(info.valid && std::abs(info.duration_ms - part.duration_ms) < 3000, "selected second part decoded at expected duration");
                    std::cout << "decoded_second_part_ms=" << info.duration_ms << '\n';
                }
            }
            return 0;
        }
        if (argc > 3 && std::string(argv[1]) == "--source-response") {
            net::Response response;
            {
                std::string error;
                const auto session = music::providers::bili_session(3000, error);
                check(!session.key.empty(), error.c_str());
                const auto query = music::providers::wbi_query({{"keyword", "Hello Adele"}, {"search_type", "video"}, {"page", "1"}, {"page_size", "3"}}, session.key, std::time(nullptr));
                response = net::get("https://api.bilibili.com/x/web-interface/wbi/search/type?" + query,
                    {"User-Agent: Mozilla/5.0", "Referer: https://www.bilibili.com/", "Cookie: " + session.cookie}, 6000);
            }
            auto* file = platform::fopen(argv[3], "wb"); check(file != nullptr, "diagnostic output file");
            std::fwrite(response.body.data(), 1, response.body.size(), file); std::fclose(file);
            std::cout << "status=" << response.status << " bytes=" << response.body.size() << " error=" << response.error << std::endl;
            return 0;
        }
        if (argc > 2 && std::string(argv[1]) == "--source-probe") {
            std::string error;
            const std::string source = argv[2];
            music::Settings settings;
            const auto tracks = music::search_bilibili("Hello Adele", 3, 12000, error);
            std::cout << "source=" << source << " count=" << tracks.size() << " error=" << error << std::endl;
            if (tracks.empty()) return 2;
            auto stream = music::resolve(tracks.front(), settings);
            std::cout << "resolve=" << stream.ok << " reason=" << stream.reason << " detail=" << stream.detail << std::endl;
            if (!stream.ok) return 3;
            const auto probe = net::probe_audio(stream.url, stream.headers, 6000);
            std::cout << "probe=" << probe.playable << " bytes=" << probe.total_bytes << " reason=" << probe.reason << std::endl;
            if (!probe.playable) return 4;
            if (argc > 3) {
                std::atomic<bool> cancel{false};
                check(net::download(stream.url, argv[3], stream.headers, [](long long, long long) {}, cancel, error, 30000), error.c_str());
                std::string playable;
                check(audio::prepare_file(argv[3], playable, error, std::string(argv[3]) + ".pcm.wav"), error.c_str());
                const auto info = audio::inspect_mp3(playable);
                check(info.valid && info.duration_ms > 0, "live source downloaded and decoded");
                std::cout << "decoded_ms=" << info.duration_ms << " rate=" << info.sample_rate << std::endl;
            }
            return 0;
        }
        {
        using namespace music::providers;
        {
            std::unique_ptr<JSRuntime, decltype(&JS_FreeRuntime)> runtime(JS_NewRuntime(), JS_FreeRuntime);
            check(runtime != nullptr, "HTTP bridge runtime");
            std::unique_ptr<JSContext, decltype(&JS_FreeContext)> context(JS_NewContext(runtime.get()), JS_FreeContext);
            check(context != nullptr, "HTTP bridge context");
            const std::pair<std::string, std::string> bodies[]{
                {R"({"title":"译文","items":[1,true,null]})", R"({"title":"译文","items":[1,true,null]})"},
                {"{'code':200,'title':'译文'}", R"({"code":200,"title":"译文"})"},
                {"plain response", R"("plain response")"},
                {"  plain response  ", R"("  plain response  ")"},
                {"译文 plain response", R"("译文 plain response")"},
                {"  {'code':200,'title':'译文'}", R"({"code":200,"title":"译文"})"},
                {"\xEF\xBB\xBF {'code':200}", R"({"code":200})"}
            };
            for (const auto& sample : bodies) {
                net::Response response; response.status = 200; response.body = sample.first;
                prov::detail::JsValueOwner result(context.get(), lx::detail::http_response(context.get(), response));
                check(!JS_IsException(result.value), "HTTP bridge accepts JSON, lenient JSON and text");
                prov::detail::JsValueOwner body(context.get(), JS_GetPropertyStr(context.get(), result.value, "body"));
                prov::detail::JsValueOwner json(context.get(), JS_JSONStringify(context.get(), body.value, JS_UNDEFINED, JS_UNDEFINED));
                const auto encoded = lx::detail::from_js(context.get(), json.value);
                check(encoded == sample.second, ("HTTP bridge body mismatch: expected " + sample.second + "; got " + encoded).c_str());
                prov::detail::JsValueOwner raw(context.get(), JS_GetPropertyStr(context.get(), result.value, "raw"));
                size_t size = 0; const auto* bytes = JS_GetUint8Array(context.get(), &size, raw.value);
                check(bytes && size == sample.first.size() && std::memcmp(bytes, sample.first.data(), size) == 0,
                    "HTTP bridge preserves original response bytes");
            }
        }
        const auto child_start = platform::ticks();
        check(platform::run_process({argv[0], "--child-sleep"}, 100) == 124 && platform::ticks() - child_start < 2500,
            "optional source tool timeout terminates and reaps child");
        check(net::audio_prefix("\0\0\0\x20" "ftypisom", 12) && net::audio_prefix("fLaC", 4) &&
            net::audio_prefix("RIFF1234WAVE", 12) && net::audio_prefix("OggS", 4) &&
            net::audio_prefix("\x1a\x45\xdf\xa3", 4) && !net::audio_prefix("<html>login", 11), "audio container signatures reject login pages");
        static_assert(int(music::Source::Netease) == 0 && int(music::Source::QQ) == 1 &&
            int(music::Source::Bilibili) == 4 && int(music::Source::Local) == 5,
            "source ids keep their historical values so old playlists do not switch platforms");
        static_assert(int(music::Source::Local) < music::kSourceCount, "Local must stay a valid array index");
        static_assert(music::kDiscoveryCount == 6 && music::kPlaylistPlatforms.size() == 5 &&
            music::discovery_site(8) >= 0 && music::discovery_source(music::discovery_site(8)) == music::Source::Qishui &&
            music::discovery_site(3) < 0, "Discovery stores stable IDs independently of playlist support");
        static_assert(music::kPlatformCount == 7 && int(music::Source::Kuwo) == 2 && int(music::Source::Kugou) == 6 &&
            int(music::Source::Migu) == 7 && int(music::Source::Qishui) == 8, "platform IDs remain stable when restoring and extending catalogs");
        check(Md5Hex("") == "d41d8cd98f00b204e9800998ecf8427e" && Md5Hex("abc") == "900150983cd24fb0d6963f7d28e17f72", "MD5 protocol vectors");
        const auto signed_query = wbi_query({{"foo", "a!b(c)*'"}, {"bar", "空 格"}}, "key", 123);
        check(signed_query.rfind("bar=%E7%A9%BA%20%E6%A0%BC&foo=abc&wts=123&w_rid=", 0) == 0, "WBI sorting encoding and character filtering");
        check(wbi_key("bad", "keys").empty(), "invalid WBI key rejected");
        js::Value fixture;
        check(js::parse(R"({"code":200,"data":[{"code":200,"url":"https://cdn.test/song.mp3","br":128000,"type":"mp3"}]})", fixture), "NetEase playback fixture");
        auto netease_audio = music::parse_netease_audio(fixture);
        check(netease_audio.ok && netease_audio.url == "https://cdn.test/song.mp3" && netease_audio.detail == "128kbps mp3", "NetEase authenticated playback address");
        check(js::parse(R"({"code":200,"data":[{"code":-110,"url":null,"br":0}]})", fixture), "NetEase refused address fixture");
        netease_audio = music::parse_netease_audio(fixture);
        check(!netease_audio.ok && netease_audio.reason.find("-110") != std::string::npos, "NetEase preserves service refusal instead of guessing membership");
        check(js::parse(R"({"code":301,"data":[]})", fixture) && !music::parse_netease_audio(fixture).ok, "NetEase rejects expired session response");
        check(js::parse(R"({"code":200,"data":[]})", fixture) && !music::parse_netease_audio(fixture).ok, "NetEase rejects missing audio data");
        check(js::parse(R"({"code":200,"data":[{"code":200,"url":"https://cdn.test/song.flac","br":0,"type":"flac"}]})", fixture) && music::parse_netease_audio(fixture).ok, "NetEase accepts address when bitrate metadata is unknown");
        check(js::parse(R"({"code":200,"data":[{"code":200,"url":"file:///untrusted"}]})", fixture) && !music::parse_netease_audio(fixture).ok, "NetEase only accepts network playback addresses");
        check(js::parse(R"({"id":12,"name":"Song","ar":[{"id":1,"name":"AC/DC"},{"id":2,"name":"Guest"}],"al":{"id":22,"name":"Album","picUrl":"https://cdn.test/cover"},"dt":120000})", fixture), "catalog song fixture");
        const auto catalog_song = music::catalog_track(music::Source::Netease, fixture);
        check(catalog_song.current().artists.size() == 2 && catalog_song.current().artists[0].name == "AC/DC" &&
            catalog_song.current().artists[1].id == "2" && catalog_song.current().album_id == "22", "catalog retains exact artist and album identities");
        js::Value catalog_saved; music::Track catalog_restored;
        check(js::parse(library::encode_track(catalog_song), catalog_saved) && library::decode_track(catalog_saved, catalog_restored) &&
            catalog_restored.current().artists[0].id == "1" && catalog_restored.current().album_id == "22", "catalog metadata survives library and queue persistence");
        check(music::track_artists(catalog_restored)[0].name == "AC/DC", "structured artist names are not split on punctuation");
        {
            music::Track track; music::Variant v; v.source = music::Source::Kugou;
            v.id = "audio-id"; v.native_id = "mp3-hash"; v.album_audio_id = "mix-song-id";
            v.title = "Hash fixture"; v.quality_hashes = {{"128k", "mp3-hash"}, {"flac", "flac-hash"}};
            track.variants.push_back(v);
            js::Value saved; music::Track restored;
            check(js::parse(library::encode_track(track), saved) && library::decode_track(saved, restored) &&
                restored.current().album_audio_id == "mix-song-id" && restored.current().quality_hashes.at("flac") == "flac-hash",
                "Kugou quality identity survives library and queue serialization");
            js::Value payload;
            check(js::parse(music::lx_music_info(restored.current(), "kg"), payload) &&
                payload["songmid"].str() == "audio-id" && payload["hash"].str() == "mp3-hash" &&
                payload["albumAudioId"].str() == "mix-song-id" && payload["_types"]["flac"]["hash"].str() == "flac-hash",
                "LX receives distinct Audioid, MixSongID and quality hash");
        }
        check(js::parse(R"({"mid":"songMid","name":"QQ Song","singer":[{"mid":"artistMid","name":"Singer"}],"album":{"mid":"albumMid","name":"Album"},"interval":90})", fixture), "QQ catalog fixture");
        const auto qq_catalog_song = music::catalog_track(music::Source::QQ, fixture);
        check(qq_catalog_song.current().artists[0].id == "artistMid" && qq_catalog_song.current().album_id == "albumMid" &&
            qq_catalog_song.duration_ms == 90000, "QQ catalog keeps mids and duration units");
        check(music::valid_catalog_id("UC_artist-123") && !music::valid_catalog_id("../../artist") &&
            !music::numeric_catalog_id("12&offset=0"), "catalog IDs cannot inject paths or query parameters");
        check(js::parse(R"({"data":{"result":[{"bvid":"BV1fixture01","title":"<em>Hello</em> &amp; world","author":"Artist","pic":"//cdn.test/a.jpg","duration":"1:02:03"}]}})", fixture), "Bilibili fixture JSON");
        auto videos = parse_bilibili_search(fixture, 2);
        check(videos.size() == 1 && videos[0].title == "Hello & world" && videos[0].duration_ms == 3723000 &&
            videos[0].cover_url == "https://cdn.test/a.jpg", "Bilibili title cover and duration parsing");
        check(js::parse(R"({"data":{"dash":{"audio":[{"baseUrl":"https://cdn.test/low","bandwidth":64000},{"base_url":"https://cdn.test/high","bandwidth":192000}]}}})", fixture), "DASH fixture");
        check(parse_bilibili_audio(fixture, 0).url == "https://cdn.test/low" && parse_bilibili_audio(fixture, 1).url == "https://cdn.test/high", "Bilibili quality selection and URL aliases");
        check(js::parse(R"({"code":0,"data":{"title":"Video collection","pic":"https://cdn.test/cover.jpg","owner":{"name":"Author"},"pages":[{"page":1,"cid":101,"part":"First","duration":60},{"page":2,"cid":202,"part":"Second","duration":90},{"page":3,"cid":202,"part":"Duplicate"},{"page":4,"cid":0}]}})", fixture), "multipart fixture");
        std::string parts_error;
        const auto parts = parse_bilibili_parts(fixture, "BV1fixture01", parts_error);
        check(parts_error.empty() && parts.tracks.size() == 2 && parts.tracks[1].duration_ms == 90000 &&
            parts.tracks[1].title == "P2 · Second" && parts.tracks[1].current().native_id == "202", "multipart metadata and cid deduplication");
        check(!library::same_track(parts.tracks[0], parts.tracks[1]) &&
            music::variant_uid(parts.tracks[0].current()) != music::variant_uid(parts.tracks[1].current()), "same BV different cid has independent identity");
        check(bili_playurl(parts.tracks[1].current(), "202").find("&cid=202&") != std::string::npos &&
            bili_playurl(parts.tracks[1].current(), "202&cid=101").empty(), "selected part request uses validated cid");
        library::Library part_library;
        check(part_library.toggle(parts.tracks[0]) && part_library.toggle(parts.tracks[1]) &&
            part_library.playlists.front().tracks.size() == 2, "multipart favorites do not overwrite each other");
        music::Track restored_part; js::Value saved_part;
        check(js::parse(library::encode_track(parts.tracks[1]), saved_part) && library::decode_track(saved_part, restored_part) &&
            music::same_variant(restored_part.current(), parts.tracks[1].current()), "multipart cid persistence");
        auto qq_a = parts.tracks[0].current(), qq_b = qq_a; qq_a.source = qq_b.source = music::Source::QQ; qq_b.native_id = "other";
        check(music::same_variant(qq_a, qq_b), "other sources retain existing identity semantics");
        auto default_part = parts.tracks[0].current(); default_part.native_id.clear();
        check(!music::same_variant(default_part, parts.tracks[1].current()), "legacy default video does not match another part");
        }
        if (argc > 1 && std::string(argv[1]) == "--login-probe") {
            const auto site = argc > 2 && std::string(argv[2]) == "qq" ? login::Site::QQ : login::Site::NetEase;
            login::start(site, false);
            const auto deadline = platform::ticks() + 30000;
            std::string url;
            while (url.empty() && platform::ticks() < deadline) {
                { std::lock_guard<std::mutex> lock(login::state(site).m); url = login::state(site).portal_url; }
                platform::sleep_ms(10);
            }
            check(!url.empty(), "login portal startup");
            std::cout << url << std::endl;
            while (!login::state(site).done.load() && platform::ticks() < deadline) platform::sleep_ms(20);
            login::shutdown(); return 0;
        }
        if (argc > 3 && std::string(argv[1]) == "--browser-probe") {
            const auto site = argc > 2 && std::string(argv[2]) == "qq" ? login::Site::QQ : login::Site::NetEase;
            login::BrowserOptions options;
            options.executable = std::string(argv[3]) == "default" ? "" : argv[3];
            options.headless = argc <= 4 || std::string(argv[4]) != "visible";
            options.on_ready = [](const std::string& endpoint) { std::cout << endpoint << std::endl; };
            login::start_browser(site, std::move(options));
            auto& state = login::state(site);
            auto report = [&] {
                std::lock_guard<std::mutex> lock(state.m);
                std::cout << "{\"done\":" << (state.done.load() ? "true" : "false")
                          << ",\"return_requested\":" << (state.return_requested.load() ? "true" : "false")
                          << ",\"cookie\":" << library::quote(state.cookie)
                          << ",\"uid\":" << library::quote(state.uid)
                          << ",\"note\":" << library::quote(state.note) << "}" << std::endl;
            };
            for (std::string command; std::getline(std::cin, command);) {
                if (command == "status") { report(); continue; }
                if (command == "cancel") login::cancel(site);
                if (command == "forget") login::forget(site);
                const auto deadline = platform::ticks() + 10000;
                while (!state.done.load() && platform::ticks() < deadline) platform::sleep_ms(20);
                login::shutdown(); report(); return 0;
            }
            login::shutdown(); return 0;
        }
        if (argc > 2 && std::string(argv[1]) == "--audio-stream") {
            audio::StreamSpec spec; spec.local_path = argv[2]; spec.duration_ms = 1000;
#ifdef _WIN32
            int count = 0; auto args = CommandLineToArgvW(GetCommandLineW(), &count);
            check(args && count > 2, "native stream file argument"); spec.local_path = platform::narrow(args[2]); LocalFree(args);
#endif
            std::string error; std::atomic<bool> cancelled{false};
            struct DrainStreams { ~DrainStreams() { audio::wait_for_stream_cleanup(); } } drain;
            for (const int offset : {0, 350}) {
                spec.start_ms = offset;
                auto stream = audio::Stream::open(spec, [&] { return cancelled.load(); }, error);
                check(stream && !stream->failed(), error.c_str());
                audio::Player player(true);
                if (offset == 0) {
                    check(player.open_stream(stream), "preloaded stream attaches before release");
                    player.close();
                    check(!stream->cancelled(), "releasing a segment cannot cancel a stream retained by the preload cache");
                }
                check(player.open_stream(stream) && player.play(), "decoded stream attaches to offline engine");
                std::array<float, 960> pcm{};
                const auto playback_deadline = platform::ticks() + 5000;
                while (!player.is_ended() && !player.stream_failed() && platform::ticks() < playback_deadline) {
                    check(player.render(pcm.data(), 480), "decoded stream produces PCM frames"); platform::sleep_ms(1);
                }
                check(player.is_ended() && !player.stream_failed() && player.position_ms() >= 900, "stream consumes complete decoded audio including offset");
                player.close();
                const auto began = platform::ticks(); stream->cancel();
                check(stream->cancelled() && !player.open_stream(stream), "cancelled cached stream cannot be reopened as valid audio");
                stream.reset();
                check(platform::ticks() - began < 2500, "cancel hands off a full or partially full ring without joining on the caller");
                audio::wait_for_stream_cleanup();
            }
            cancelled.store(true);
            check(!audio::Stream::open(spec, [&] { return cancelled.load(); }, error) && !error.empty(), "cancelled stream cannot publish media");
            audio::wait_for_stream_cleanup();
            std::cout << "Stream prebuffer, seek rebuild and cancellation checks passed\n"; return 0;
        }
        if (argc > 2 && (std::string(argv[1]) == "--audio-device" || std::string(argv[1]) == "--audio-decode" ||
                         std::string(argv[1]) == "--audio-reject")) {
            std::string playable, error;
            std::string path = argv[2];
            std::string conversion = argc > 3 ? argv[3] : "";
#ifdef _WIN32
            int count = 0;
            auto args = CommandLineToArgvW(GetCommandLineW(), &count);
            check(args && count > 2, "native audio command line");
            path = platform::narrow(args[2]);
            if (count > 3) conversion = platform::narrow(args[3]);
            LocalFree(args);
#endif
            const bool prepared = audio::prepare_file(path, playable, error, conversion);
            if (std::string(argv[1]) == "--audio-reject") {
                check(!prepared && !error.empty(), "corrupt audio must report decode failure");
                check(!platform::exists(conversion + ".part.wav"), "failed conversion cleaned up");
                std::cout << "Invalid audio rejected\n"; return 0;
            }
            check(prepared, error.c_str());
            const auto info = audio::inspect_mp3(playable);
            check(info.valid && info.sample_rate > 0 && info.duration_ms >= 900, "audio decoded with duration");
            if (std::string(argv[1]) == "--audio-decode") {
                std::cout << "Audio decode checks passed\n"; return 0;
            }
            audio::Player player;
            const bool opened = player.open(playable);
            check(opened, player.error().c_str());
            check(player.duration_ms() >= 900, "audio duration");
            player.set_volume(35);
            check(player.play(), "audio play");
            platform::sleep_ms(180);
            check(player.is_playing() && player.position_ms() > 50, "audio playback advances");
            player.pause();
            const auto paused = player.position_ms();
            platform::sleep_ms(100);
            check(!player.is_playing() && std::abs(player.position_ms() - paused) < 40, "audio pause");
            player.seek_ms(600); player.resume();
            platform::sleep_ms(180);
            check(player.position_ms() >= 600, "audio seek and resume");
            platform::sleep_ms(700);
            check(player.is_ended(), "audio natural end");
            player.close(); check(!player.is_playing(), "audio close");
            std::cout << "Audio device checks passed\n"; return 0;
        }
        {
            check(music::version_signature("Song (Live)") != music::version_signature("Song"), "live versions remain distinct");
            check(music::version_signature("Song (Instrumental)") == music::version_signature("Song【伴奏】"), "English and Chinese instrumental markers agree");
            check(music::version_signature("Alive") == 0 && music::version_signature("Covergirl") == 0, "version markers respect word boundaries");
            check(music::fingerprint("Song (Remastered)", "Artist", 180000) != music::fingerprint("Song", "Artist", 180000), "remastered version has separate fingerprint");
            music::Track studio; studio.title = "Song"; studio.artist = "Artist"; studio.duration_ms = 180000;
            music::Variant live; live.title = "Song (Live)"; live.artist = "Artist"; live.duration_ms = 180000;
            check(!music::same_song(studio, live), "same artist and duration cannot merge live and studio");
        }
        music::Track track;
        track.title = "中文标题\t\"引号\"\n换行"; track.artist = "歌手"; track.duration_ms = 1000;
        music::Variant v; v.id = "123"; v.source = music::Source::Netease; v.title = track.title;
        track.variants.push_back(v);
        auto second = v; second.id = "mid"; second.source = music::Source::QQ;
        track.variants.push_back(second); track.chosen = 1;
        {
            lx::Engine::Health health;
            health.state = 3; health.quality = "320k"; health.checked_revision = 20;
            lx::Engine::Timing timing;
            timing.verified = true; timing.verified_revision = 10; timing.load_ms = 80;
            auto score = lx::Engine::selection_score("320k", &health, &timing, nullptr, 1000);
            check(score.availability == 0, "one failed sample cannot invalidate historical source success");
            health.failed_samples = 2; health.retry_at = 2000;
            score = lx::Engine::selection_score("320k", &health, &timing, nullptr, 1000);
            check(score.availability == 2, "two failed samples temporarily override historical source success");
            check(lx::Engine::selection_score("320k", &health, &timing, nullptr, 2000).availability == 1,
                "expired sample cooldown permits a fresh playback attempt without claiming verified health");
            check(lx::Engine::selection_score("128k", &health, nullptr, nullptr, 1000).availability == 1,
                "failed samples only cool down the tested quality");
            timing.verified_revision = 21;
            check(lx::Engine::selection_score("320k", &health, &timing, nullptr, 1000).availability == 0,
                "new audio verification recovers a previously failed source");
            timing.failures = 1; timing.failed_at = 900;
            check(lx::Engine::selection_score("320k", nullptr, &timing, nullptr, 1000).availability == 0,
                "single song failure does not invalidate verified platform health");
            health.state = 5;
            check(lx::Engine::selection_score("320k", &health, &timing, nullptr, 1000).availability == 0,
                "unfinished sample check does not invalidate verified platform health");
            health.state = 2; health.load_ms = 135;
            score = lx::Engine::selection_score("flac", &health, nullptr, nullptr, 1000);
            check(score.availability == 1 && score.latency_ms == 135 && score.estimated,
                "lower quality success estimates latency without verifying an unmeasured quality");

            timing.ready_ms = 610;
            auto actual = lx::Engine::selection_score("320k", nullptr, &timing, nullptr, 1000);
            check(actual.measured_start && actual.latency_ms == 610 && !actual.estimated,
                "verified playback startup replaces a quicker probe for ranking");
            auto alternate = actual;
            alternate.latency_ms = 800;
            timing.failed_songs.insert("one");
            const auto degraded = lx::Engine::selection_score("320k", nullptr, &timing, nullptr, 1000);
            check(lx::Engine::prefer_source(alternate, degraded) && degraded.latency_ms == 610,
                "a recent failure changes priority without changing displayed timing");
            const auto recovered = lx::Engine::selection_score("320k", nullptr, &timing, nullptr, 60900);
            check(lx::Engine::prefer_source(recovered, alternate), "stability penalty expires after one minute");
            alternate.quality_loss = 1;
            alternate.latency_ms = 40;
            check(lx::Engine::prefer_source(actual, alternate), "verified matching quality beats a faster downgrade");
            alternate.quality_loss = 0;
            alternate.estimated = true;
            alternate.latency_ms = 590;
            check(lx::Engine::prefer_source(actual, alternate), "a close estimate cannot displace measured startup");
            timing.cached = true;
            timing.verified = false;
            const auto cached = lx::Engine::selection_score("320k", nullptr, &timing, nullptr, 61000);
            check(cached.estimated && !cached.measured_start && cached.availability == 1,
                "restored timing does not count as a verified playback on the current network");
        }
        {
            using player::ui::touch_layout;
            const auto portrait = touch_layout(390, 780, true);
            check(!portrait.landscape && portrait.rail == 0 && !portrait.split && portrait.roomy,
                  "portrait retains bottom navigation and full-width listening panel");
            for (float height : {320.f, 499.f, 500.f, 600.f, 780.f}) {
                const auto wide = touch_layout(840, height, true);
                check(wide.landscape && wide.rail >= 60 && wide.bar == 64 && wide.split,
                      "a tall Android landscape window still gets the landscape player");
                check(wide.panel >= 300 && 840 - wide.panel - wide.rail >= 420,
                      "side-by-side controls keep a usable content width");
                check(wide.compact == (height < 500), "only header density depends on height");
            }
            const auto narrow = touch_layout(640, 332, true);
            check(narrow.landscape && !narrow.split && narrow.panel + narrow.rail == 640,
                  "narrow landscape keeps the rail without squeezing two panels together");
            check(!touch_layout(840, 420, false).split && !touch_layout(450, 580, true).landscape,
                  "closing a panel or resizing into portrait releases the second column");
        }
        library::Library lib;
        {
            check(music::Settings{}.source_smart_switch, "smart routing defaults on");
            const lx::Engine::FixedSource broad{"broad.js", "Broad", 3, 5, 600};
            const lx::Engine::FixedSource single{"single.js", "Single", 1, 1, 50};
            const lx::Engine::FixedSource faster{"fast.js", "Fast", 3, 5, 200};
            check(lx::Engine::fixed_source_better(broad, single), "fixed source prefers verified platform coverage");
            check(lx::Engine::fixed_source_better(faster, broad), "equal coverage prefers lower loading latency");
        }
        {
            prov::Provider provider;
            std::string error;
            const std::string code = "globalThis.provider={key:'pages',name:'Pages',search(){return []},"
                "board(id,page,limit){return {items:[{id:String(page),title:'Song'}],more:page===0,total:2}}}";
            check(provider.load("pages.js", code, error), "paged provider fixture loads");
            std::vector<prov::Song> songs;
            bool more = false; int total = -1;
            check(provider.board("playlist:1", 0, 100, songs, error, &more, &total) && more && total == 2 && songs.size() == 1,
                "provider preserves explicit pagination metadata on a short page");
            check(provider.board("playlist:1", 1, 100, songs, error, &more, &total) && !more && songs.front().id == "1",
                "provider passes subsequent page and explicit end to the caller");
            check(provider.board("playlist:1", 1, 100, songs, error), "legacy board callers accept paged objects");
        }
        check(lib.toggle(track), "favorite add");
        check(lib.contains(track), "favorite membership");
        {
            library::Library copy = lib;
            const auto& original_tracks = static_cast<const std::vector<music::Track>&>(lib.playlists.front().tracks);
            const auto& copied_tracks = static_cast<const std::vector<music::Track>&>(copy.playlists.front().tracks);
            check(original_tracks.data() == copied_tracks.data(), "unchanged library versions share track storage");
            copy.playlists.front().tracks.front().title = "Changed";
            check(lib.playlists.front().tracks.front().title == track.title &&
                copy.playlists.front().tracks.front().title != track.title, "editing a library copy preserves the published version");
            library::FavoriteIndex index(original_tracks);
            music::Track alternative; alternative.variants.push_back(second);
            check(index.contains(alternative), "favorite index matches any platform variant");
            alternative.variants.front().source = music::Source::Bilibili;
            check(!index.contains(alternative), "favorite index preserves platform identity");
        }
        const auto dir = platform::join(platform::temp_dir(), "test-" + std::to_string(platform::ticks()));
        check(platform::make_dirs(dir), "test directory");
        {
            auto wave = [&](const char* name, int16_t value, unsigned frames, double frequency = 0) {
                const auto path = platform::join(dir, name);
                std::string bytes = "RIFF";
                auto u16 = [&](unsigned n) { bytes += char(n); bytes += char(n >> 8); };
                auto u32 = [&](unsigned n) { u16(n); u16(n >> 16); };
                u32(36 + frames * 4); bytes += "WAVEfmt "; u32(16); u16(1); u16(2); u32(48000); u32(192000); u16(4); u16(16);
                bytes += "data"; u32(frames * 4);
                for (unsigned i = 0; i < frames * 2; ++i)
                    u16(uint16_t(frequency ? int16_t(value * std::sin(6.283185307179586 * frequency * (i / 2) / 48000)) : value));
                auto* output = platform::fopen(path, "wb"); check(output != nullptr, "gapless wave fixture");
                check(std::fwrite(bytes.data(), 1, bytes.size(), output) == bytes.size(), "gapless wave contents"); std::fclose(output);
                return path;
            };
            const auto first = wave("first.wav", 8192, 4800), second = wave("second.wav", -8192, 4800);
            audio::Player player(true);
            check(player.open(first) && player.queue_next(second, 581) && player.play(), player.error().c_str());
            std::vector<float> samples(9600 * 2);
            for (size_t at = 0; at < 9600;) {
                const size_t count = std::min<size_t>(137, 9600 - at);
                check(player.render(samples.data() + at * 2, count), "offline gapless rendering"); at += count;
            }
            for (size_t i = 0; i < 9600; ++i) if (samples[i * 2] < -0.20f) { std::cout << "Gapless boundary frame: " << i << '\n'; break; }
            for (size_t i = 100; i < 9500; ++i) {
                check(std::abs(samples[i * 2]) > 0.20f, "no silent frames between preloaded tracks");
                check((i < 4800 ? samples[i * 2] > 0 : samples[i * 2] < 0), "transition stays on exact PCM boundary");
            }
            uint64_t transition = 0;
            player.cancel_next();
            check(!player.is_ended(), "unacknowledged boundary is not the previous track ending");
            check(!player.queue_next(first, 582), "unacknowledged audio boundary cannot be overwritten by a different queued track");
            check(player.take_transition(&transition) && transition == 581 && !player.take_transition(), "audio boundary preserves the exact queued track token once");
            check(player.position_ms() == 100, "position belongs to next track without UI polling");
            check(player.open(first) && player.queue_next(second), "queue cancellation fixture");
            player.cancel_next(); check(player.play() && player.render(samples.data(), 9600), "cancelled queue renders current only");
            check(!player.take_transition() && std::none_of(samples.begin(), samples.end(), [](float v) { return v < -0.01f; }), "cancelled next track never plays");
            check(player.is_ended() && player.queue_next(second) && player.is_ended(),
                "queuing after EOF cannot hide natural completion or stall queue advancement");
            const auto loud = wave("loud.wav", 30000, 96000);
            player.set_normalization(true);
            check(player.open(loud) && player.play(), "normalization fixture");
            for (int i = 0; i < 10; ++i) check(player.render(samples.data(), 4800), "normalized blocks render");
            const auto full = std::abs(samples[4700 * 2]);
            check(std::abs(full - 0.25f * 30000 / 32768) < 0.01f && std::all_of(samples.begin(), samples.begin() + 9600, [](float v) { return std::abs(v) <= 0.981f; }), "normalization respects maximum attenuation and bounded peaks");
            player.set_volume(25);
            check(player.render(samples.data(), 4800), "normalized volume render");
            check(std::abs(samples[4700 * 2]) < full * 0.30f, "normalization cannot compensate user volume reduction");
            player.pause(); const auto paused = player.position_ms();
            check(player.render(samples.data(), 137) && player.position_ms() == paused, "offline pause preserves position");
            player.shutdown();
            const auto tone = wave("tone.wav", 4000, 48000, 1000);
            audio::Player flat(true), equalized(true);
            audio::EqualizerSettings eq; eq.enabled = true; eq.gains_db[5] = -12;
            equalized.set_equalizer(eq);
            check(flat.open(tone) && equalized.open(tone) && flat.play() && equalized.play(), "equalizer tone fixture");
            std::vector<float> reference(9600);
            double reference_power = 0, equalized_power = 0;
            for (int block = 0; block < 4; ++block) {
                check(flat.render(reference.data(), 4800) && equalized.render(samples.data(), 4800), "equalizer tone renders");
                if (block == 3) for (size_t i = 0; i < reference.size(); ++i) { reference_power += reference[i] * reference[i]; equalized_power += samples[i] * samples[i]; }
            }
            const auto ratio = std::sqrt(equalized_power / reference_power);
            check(ratio > 0.23 && ratio < 0.28, "1 kHz band applies twelve decibel cut at its center frequency");
            eq.gains_db.fill(0); equalized.set_equalizer(eq);
            check(flat.render(reference.data(), 4800) && equalized.render(samples.data(), 4800), "flat reset renders");
            check(std::abs(samples[8000] - reference[8000]) < 0.001f, "reset equalizer is transparent after transition");
            audio::Player smooth(true); smooth.set_smoothing(true);
            check(smooth.open(loud) && smooth.play(), "smooth playback fixture");
            check(smooth.render(samples.data(), 4800), "fade-in renders");
            check(std::abs(samples[20]) < std::abs(samples[9000]) * 0.15f, "fade-in rises over initial hundred milliseconds");
            smooth.pause(); const auto before_fade = smooth.position_ms();
            check(smooth.render(samples.data(), 9600), "fade-out renders");
            check(smooth.position_ms() >= before_fade && smooth.position_ms() <= before_fade + 120, "fade-out stops without consuming the rest of the song");
            check(std::all_of(samples.end() - 1000, samples.end(), [](float value) { return std::abs(value) < 0.001f; }), "scheduled pause ends in silence");
            smooth.resume(); smooth.set_sleep_gain(0);
            check(smooth.render(samples.data(), 4800) && smooth.render(samples.data(), 4800), "independent timer gain renders");
            check(std::abs(samples[9000]) < 0.001f, "timer fade does not require changing stored volume");
            smooth.set_sleep_gain(1); smooth.pause(false);
            const auto stopped_at = smooth.position_ms();
            check(smooth.render(samples.data(), 4800) && smooth.position_ms() == stopped_at, "device safety pause is immediate");
        }
        const auto file = platform::join(dir, "资料库.json");
        std::string err;
        lib.remember(track); lib.remember(track);
        lib.lyric_preferences["test-song"] = {1250, "中文歌词.lrc", "123456"};
        check(lib.save(file, err), "library save");
        library::Library loaded;
        check(loaded.load(file, err), "library load");
        const auto& saved = loaded.playlists.front().tracks.front();
        check(saved.title == track.title && saved.chosen == 1 && saved.variants.size() == 2, "roundtrip metadata");
        check(loaded.recent.size() == 1 && loaded.recent.front().chosen == 1, "recent history deduplicates and preserves variants");
        check(loaded.lyric_preferences.at("test-song").offset_ms == 1250 &&
            loaded.lyric_preferences.at("test-song").path == "中文歌词.lrc" && loaded.lyric_preferences.at("test-song").netease_id == "123456", "lyric preferences persist with history");
        check(lib.save(file, err, "{\"dark\":true,\"eq\":[0,0,0,0,0,0,0,0,0,0]}"), "backup includes portable preferences");
        check(loaded.load(file, err) && loaded.playlists.front().tracks.size() == 1, "preferences do not change library compatibility");
        check(!lib.save(file, err, "[]") && loaded.load(file, err) && loaded.playlists.front().tracks.size() == 1, "invalid backup metadata preserves original file");
        check(!loaded.toggle(track) && loaded.playlists.front().tracks.empty(), "favorite remove");
        library::Playlist playlist;
        playlist.key = "netease#99"; playlist.name = "在线歌单"; playlist.remote_id = "99"; playlist.tracks.push_back(track);
        lib.upsert(playlist); lib.upsert(playlist);
        check(lib.playlists.size() == 2, "playlist deduplication");
        check(lib.save(file, err) && loaded.load(file, err), "remote playlist roundtrip");
        check(loaded.playlists[1].remote_id == "99", "remote id persistence");
        auto* broken = platform::fopen(file, "wb"); std::fputs("{broken", broken); std::fclose(broken);
        check(!loaded.load(file, err) && loaded.playlists.size() == 2, "corrupt file preserves state");
        auto write_library = [&](const char* text) { auto* output = platform::fopen(file, "wb"); check(output != nullptr, "open library fixture"); std::fputs(text, output); std::fclose(output); };
        write_library("{\"version\":1,\"playlists\":[],\"recent\":{}}");
        check(!loaded.load(file, err) && loaded.recent.size() == 1, "invalid optional records preserve prior library");
        write_library("{\"version\":1,\"playlists\":[],\"lyrics\":[{\"uid\":\"large-offset\",\"offset\":1e100,\"path\":\"\"}]}");
        check(loaded.load(file, err) && loaded.lyric_preferences.at("large-offset").offset_ms == 60000, "lyric offset clamps before integer conversion");
        write_library("{\"version\":1,\"playlists\":[]}");
        check(loaded.load(file, err) && loaded.recent.empty() && loaded.lyric_preferences.empty(), "legacy library without optional records remains readable");
        music::Source source; std::string id;
        check(library::parse_link("https://music.163.com/#/playlist?id=123&userid=456", source, id) && id == "123" && source == music::Source::Netease, "netease url");
        check(library::parse_link("https://y.qq.com/n/ryqq/playlist/123", source, id) && source == music::Source::QQ, "qq url");
        check(library::parse_link("https://i.y.qq.com/n2/m/share/details/taoge.html?id=123&foo=bar", source, id) && id == "123", "qq mobile url");
        check(!library::parse_link("https://music.163.com.evil.test/playlist?id=1", source, id), "host confusion rejected");
        check(!library::parse_link("https://evil.test/playlist?id=1", source, id), "untrusted playlist host");
        check(!library::parse_link("https://music.163.com/playlist?id=0", source, id), "invalid playlist id");
        std::string cookie, uid;
        check(login::parse_credentials(login::Site::NetEase, "{\"cookie\":\"MUSIC_U=test; __csrf=x\"}", cookie, uid, err), "netease credentials");
        check(!login::parse_credentials(login::Site::NetEase, "{\"cookie\":\"foo=bar\"}", cookie, uid, err), "missing netease credentials");
        check(login::parse_credentials(login::Site::QQ, "{\"cookie\":\"uin=o001234; qm_keyst=test\"}", cookie, uid, err) && uid == "1234", "qq credentials");
        check(!login::parse_credentials(login::Site::QQ, "{\"cookie\":\"uin=12\\r\\nInjected: yes; qm_keyst=x\"}", cookie, uid, err), "cookie header injection rejected");
        check(!login::parse_credentials(login::Site::QQ, "not json", cookie, uid, err), "malformed credentials rejected");
        auto& login_state = login::state(login::Site::NetEase);
        { std::lock_guard<std::mutex> lock(login_state.m); login_state.cookie = "MUSIC_U=fixture"; login_state.uid = "123"; }
        login_state.return_requested.store(true);
        login::forget(login::Site::NetEase);
        { std::lock_guard<std::mutex> lock(login_state.m); check(login_state.cookie.empty() && login_state.uid.empty(), "logout clears login credentials"); }
        check(!login_state.return_requested.load(), "logout clears pending return request");
        const auto cache_root = platform::join(dir, "cache");
        for (const auto& child : {"7", "8", "9", "outside"}) check(platform::make_dirs(platform::join(cache_root, child)), "cache fixture directory");
        auto fixture = [&](const std::string& relative) {
            auto* handle = platform::fopen(platform::join(cache_root, relative), "wb");
            check(handle != nullptr, "cache fixture file"); std::fputs("fixture", handle); std::fclose(handle);
        };
        for (const auto& relative : {"track-1.mp3", "7/track-2.m4a", "7/track-2.m4a.pcm.wav", "7/track-3.mp3", "8/track-4.flac", "9/track-5.wav", "outside/keep.txt", "library.json",
                                    "7/ffmpeg-0123456789abcdef.exe", "8/ffmpeg-0123456789abcdef.exe.part", "9/ffmpeg-0123456789abcdef.exe",
                                    "7/aino-update-v2.0.0.exe", "8/aino-update-v2.0.0.exe", "9/aino-update-v2.0.0.exe", "8/unrelated.exe"}) fixture(relative);
        const auto cleaned = cache::clear_audio(cache_root, 7, "track-2.", true, [](uint32_t pid) { return pid == 9; });
        check(cleaned.files == 5 && cleaned.errors == 0, "cache cleanup removes legacy, stale audio and abandoned decoder/installer");
        for (const auto& relative : {"7/ffmpeg-0123456789abcdef.exe", "9/ffmpeg-0123456789abcdef.exe"})
            check(platform::exists(platform::join(cache_root, relative)), "cache cleanup preserves live decoder executables");
        check(!cache::codec_file("ffmpeg-unrelated.exe") && !cache::codec_file("ffmpeg-0123456789abcdef.txt"), "codec cleanup recognizes only owned names");
        check(cache::update_file("aino-update-v2.0.0.exe") && cache::update_file("aino-update-v2.0.0.deb") &&
              !cache::update_file("aino-update-v2.0.0.deb.extra") && !cache::update_file("aino-update-v2..0.exe") &&
              !cache::update_file("aino-update-v2.0.0.exe.extra"), "installer cleanup recognizes only owned names");
        for (const auto& relative : {"7/aino-update-v2.0.0.exe", "9/aino-update-v2.0.0.exe", "8/unrelated.exe"})
            check(platform::exists(platform::join(cache_root, relative)), "installer cleanup preserves live instances and unknown files");
        for (const auto& relative : {"7/track-2.m4a", "7/track-2.m4a.pcm.wav", "9/track-5.wav", "outside/keep.txt", "library.json"})
            check(platform::exists(platform::join(cache_root, relative)), "cache cleanup preserves active playback, other processes and unrelated data");
        fixture("7/track-6.mp3");
        cache::clear_audio(cache_root, 7, {}, false, [](uint32_t) { return true; });
        check(platform::exists(platform::join(cache_root, "7/track-6.mp3")), "active writer blocks current cache cleanup");
        check(!cache::audio_file("track-not-a-number.mp3") && !cache::audio_file("track-1.json"), "cache deletion uses owned filenames only");
        check(cache::audio_file("preload-42.m4a") && cache::audio_file("preload-42.pcm.wav") &&
              !cache::audio_file("preload-owned-by-user.mp3"), "preload cache cleanup recognizes only generated filenames");
        std::error_code link_error;
        const auto linked = platform::join(cache_root, "10");
        platform::fs::create_directory_symlink(platform::fs::u8path(platform::join(cache_root, "outside")), platform::fs::u8path(linked), link_error);
        if (!link_error) {
            fixture("outside/track-10.mp3");
            cache::clear_audio(cache_root, 7, "track-2.", false, [](uint32_t pid) { return pid == 9; });
            check(platform::exists(platform::join(cache_root, "outside/keep.txt")), "cache cleanup does not traverse directory links");
            check(platform::exists(platform::join(cache_root, "outside/track-10.mp3")), "linked owned filenames remain untouched");
            platform::remove(platform::join(cache_root, "outside/track-10.mp3"));
            platform::remove(linked);
        }
        for (const auto& relative : {"7/track-2.m4a", "7/track-2.m4a.pcm.wav", "7/track-6.mp3", "9/track-5.wav", "outside/keep.txt", "library.json",
                                    "7/ffmpeg-0123456789abcdef.exe", "9/ffmpeg-0123456789abcdef.exe", "7", "8", "9", "outside"})
            platform::remove(platform::join(cache_root, relative));
        platform::remove(cache_root);
        const auto utf16 = tag::utf16le_bom("中😀");
        check(utf16.size() == 8 && uint8_t(utf16[2]) == 0x2d && uint8_t(utf16[3]) == 0x4e, "UTF16 tags and surrogate pairs");
        audit_safety_checks(dir);
        {
            auto write_metadata = [&](const std::string& name, const std::string& bytes) {
                const auto path = platform::join(dir, name);
                auto* output = platform::fopen(path, "wb"); check(output != nullptr, "metadata fixture file");
                check(std::fwrite(bytes.data(),1,bytes.size(),output) == bytes.size(), "metadata fixture write"); std::fclose(output);
                // 扫描器使用 canonical 目录；Windows 的混合分隔符也要使用同一口径。
                return platform::fs::canonical(platform::fs::u8path(path)).u8string();
            };
            const auto title = tag::id3_frame("TIT2", std::string(1,char(1)) + tag::utf16le_bom("中文标题"));
            const auto artist = tag::id3_frame("TPE1", std::string(1,char(3)) + "Artist");
            const auto image = tag::id3_frame("APIC", std::string(1,char(0)) + std::string("image/png\0\x03\0",12) + "PNG-data");
            const auto size = title.size() + artist.size() + image.size();
            std::string id3("ID3\x03\0\0",6);
            for (int shift : {21,14,7,0}) id3 += char(size >> shift & 127);
            id3 += title + artist + image;
            const auto id3_path = write_metadata("tagged.mp3", id3);
            const auto metadata = tag::read_metadata(id3_path);
            check(metadata.title == "中文标题" && metadata.artist == "Artist" && metadata.cover == "PNG-data", "ID3 text encoding and embedded front cover");
            check(tag::read_metadata(id3_path,false).cover.empty(), "cover extraction can be disabled");
            {
                std::string error;
                auto scanned = library::scan_folder(dir, false, error);
                check(error.empty() && scanned.files.count(id3_path), "incremental scan records file stamp");
                for (auto& track : scanned.tracks) if (track.current().id == id3_path) track.title = "cached metadata";
                auto unchanged = library::scan_folder(dir, false, error, {}, &scanned);
                auto found = std::find_if(unchanged.tracks.begin(), unchanged.tracks.end(), [&](const auto& track) { return track.current().id == id3_path; });
                check(error.empty() && found != unchanged.tracks.end() && found->title == "cached metadata", "unchanged scan reuses metadata");
                write_metadata("tagged.mp3", id3 + "changed-size");
                auto changed = library::scan_folder(dir, false, error, {}, &scanned);
                auto updated = std::find_if(changed.tracks.begin(), changed.tracks.end(), [&](const auto& track) { return track.current().id == id3_path; });
                check(error.empty() && updated != changed.tracks.end() && updated->title == metadata.title, "changed file invalidates cached metadata");
                check(found->title == "cached metadata", "rescan preserves previous snapshot");
                const auto extra_path = write_metadata("order-extra.mp3", id3);
                auto ordered = library::scan_folder(dir, false, error, {}, &changed);
                std::reverse(ordered.tracks.begin(), ordered.tracks.end());
                auto shared = ordered.tracks;
                check(shared.shares_storage_with(ordered.tracks), "playlist snapshots share immutable storage");
                const auto first_path = ordered.tracks.front().current().id;
                check(!shared.shares_storage_with(ordered.tracks), "editable access changes the playlist revision");
                auto reordered = library::scan_folder(dir, false, error, {}, &ordered);
                check(error.empty() && reordered.tracks.front().current().id == first_path,
                    "folder refresh preserves manual song order");
                ordered.tracks.erase(std::remove_if(ordered.tracks.begin(), ordered.tracks.end(),
                    [&](const auto& track) { return track.current().id == id3_path; }), ordered.tracks.end());
                auto excluded = library::scan_folder(dir, false, error, {}, &ordered);
                check(error.empty() && excluded.files.count(id3_path) &&
                    std::none_of(excluded.tracks.begin(), excluded.tracks.end(), [&](const auto& track) { return track.current().id == id3_path; }),
                    "folder refresh keeps manually excluded files indexed without resurrecting songs");
                platform::remove(extra_path);
                const auto empty_folder = platform::join(dir, "empty-scan");
                check(platform::make_dirs(empty_folder), "empty folder fixture");
                check(library::scan_folder(empty_folder, false, error).tracks.empty() && !error.empty(), "initial empty import is rejected");
                const auto empty_song = platform::join(empty_folder, "song.mp3");
                auto* song_file = platform::fopen(empty_song, "wb"); check(song_file != nullptr, "removable song fixture");
                std::fwrite(id3.data(), 1, id3.size(), song_file); std::fclose(song_file);
                auto before_empty = library::scan_folder(empty_folder, false, error);
                check(error.empty() && before_empty.tracks.size() == 1, "folder contains removable song before refresh");
                platform::remove(empty_song);
                auto empty = library::scan_folder(empty_folder, false, error, {}, &before_empty);
                check(error.empty() && empty.tracks.empty() && empty.files.empty(), "existing readable folder may become empty");
                platform::remove(empty_folder);
                library::scan_folder(empty_folder, false, error, {}, &before_empty);
                check(!error.empty(), "missing folder is an error rather than a valid empty refresh");
            }
            std::string comments;
            auto le = [](std::string& bytes,uint32_t n) { for (int i=0;i<4;++i) bytes += char(n >> (i*8)); };
            le(comments,0); le(comments,2);
            const auto value = std::string("TITLE=") + std::string(300,'x');
            le(comments,uint32_t(value.size())); comments += value;
            le(comments,13); comments += "ARTIST=Artist";
            const auto packet = std::string("OpusTags") + comments;
            auto page = [&](unsigned flags,unsigned sequence,const std::string& sizes,const std::string& payload) {
                std::string header("OggS",4); header += char(0); header += char(flags); header.append(8,'\0');
                le(header,1); le(header,sequence); le(header,0); header += char(sizes.size()); return header + sizes + payload;
            };
            const auto ogg_path = write_metadata("tags.opus",page(2,0,std::string(1,char(255)),packet.substr(0,255)) +
                page(1,1,std::string(1,char(packet.size()-255)),packet.substr(255)));
            const auto ogg = tag::read_metadata(ogg_path);
            check(ogg.title == std::string(300,'x') && ogg.artist == "Artist", "Ogg lacing reconstructs metadata packet across pages");
            const auto truncated = write_metadata("broken.mp3",id3.substr(0,14));
            check(tag::read_metadata(truncated).title.empty(), "truncated metadata is ignored safely");
            for (const auto& path : {id3_path,ogg_path,truncated}) platform::remove(path);
        }
        {
            // 离线脚本夹具；仅发版时执行，不访问真实音源或用户配置目录。
            const auto scripts = platform::join(dir, "script-fixtures");
            check(platform::make_dirs(scripts), "script fixture directory");
            const auto preferences = platform::join(scripts, "removed.json");
            const auto bad = platform::join(scripts, "01-bad.js");
            const auto good = platform::join(scripts, "02-good.js");
            const auto code = [](const char* suffix) {
                return std::string("const lx = globalThis.lx; lx.send('inited', {sources:{wy:{actions:['musicUrl'],qualitys:['128k']}}});") +
                    "lx.on('request', () => Promise.resolve('https://example.invalid/" + suffix + "'));";
            };
            for (const auto& entry : {std::make_pair(bad, code("bad")), std::make_pair(good, code("good"))}) {
                auto* file = platform::fopen(entry.first, "wb"); check(file != nullptr, "script fixture file");
                const bool written = std::fwrite(entry.second.data(), 1, entry.second.size(), file) == entry.second.size();
                const bool closed = std::fclose(file) == 0;
                check(written && closed, "script fixture contents");
            }
            {
                lx::Engine engine(preferences);
                check(engine.load_dir(scripts) == 2, "load isolated script fixtures");
                std::string url, error;
                int candidates = 0;
                const auto fixed = engine.choose_fixed_source(1);
                check(!engine.resolve("wy", "320k", "{}", url, error, nullptr,
                    [&](const auto&, const auto&, const auto&, auto& reason) {
                        ++candidates; reason = "fixture rejects fixed source"; return false;
                    }, nullptr, false) && candidates == 1, "fixed mode never tries another script after failure");
                check(engine.choose_fixed_source(1).file == fixed.file, "playback failure preserves pinned source");
                candidates = 0;
                check(engine.load_dir(scripts) == 2, "reset fixture outcomes before smart routing");
                const auto routing_revision = engine.routing_revision();
                const auto view_revision = engine.revision();
                lx::Engine::LoadTiming route;
                check(engine.resolve("wy", "320k", "{}", url, error, nullptr,
                    [&](const auto& candidate, const auto&, const auto& quality, auto& reason) {
                        ++candidates;
                        check(quality == "128k", "script advertised quality fallback");
                        if (candidate.find("/bad") != std::string::npos) { reason = "fixture rejects https://secret.invalid/?cookie=PRIVATE"; return false; }
                        return true;
                    }, &route) && candidates == 2 && url == "https://example.invalid/good", "rejected media advances to next script");
                std::string route_text; for (const auto& line : route.route) route_text += line;
                check(route_text.find("采用 02-good.js") != std::string::npos && route_text.find("PRIVATE") == std::string::npos && route_text.find("https://") == std::string::npos && route_text.find(scripts) == std::string::npos,
                    "actual routing trace records accepted source without raw errors, URLs, credentials or full paths");
                for (int i = 0; i < 100; ++i) route.add("bounded " + std::to_string(i));
                check(route.route.size() == 24 && route.route.back() == "bounded 99", "routing trace is bounded and preserves final outcomes");
                check(engine.routing_revision() == routing_revision && engine.revision() != view_revision,
                    "playback timing updates refresh source UI without invalidating next-song preload");
                check(engine.load_dir(scripts) == 2, "reset fixture outcomes before per-song checks");
                check(engine.routing_revision() != routing_revision, "source reload invalidates prepared routing");
                candidates = 0;
                check(!engine.resolve("wy", "320k", "{\"id\":\"missing\"}", url, error, nullptr,
                    [&](const auto&, const auto&, const auto&, auto& reason) {
                        ++candidates; reason = "song unavailable"; return false;
                    }) && candidates == 2, "unavailable song tries each unknown candidate once");
                check(!engine.resolve("wy", "320k", "{\"id\":\"missing\"}", url, error, nullptr,
                    [&](const auto&, const auto&, const auto&, auto&) { ++candidates; return true; }) && candidates == 2,
                    "same unavailable song skips cached failed candidates");
                check(engine.resolve("wy", "320k", "{\"id\":\"another\"}", url, error, nullptr,
                    [&](const auto&, const auto&, const auto&, auto&) { ++candidates; return true; }) && candidates == 3,
                    "another song still uses a source that rejected the unavailable song");
                candidates = 0;
                check(!engine.resolve("tx", "320k", "{}", url, error, nullptr,
                    [&](const auto&, const auto&, const auto&, auto&) { ++candidates; return true; }) && candidates == 0,
                    "QQ request never falls back to a Netease-only fixture");
                check(engine.entries().size() == 2 && platform::exists(bad) && platform::exists(good),
                    "playback failures never delete loaded script files");
                candidates = 0;
                check(!engine.resolve("wy", "320k", "{\"id\":\"network\"}", url, error, nullptr,
                    [&](const auto&, const auto&, const auto&, auto& reason) {
                        ++candidates; reason = "connection timeout"; return false;
                    }) && candidates == 2, "temporary network errors finish the current candidate set");
                const auto cooling = engine.selection_order("wy", 1);
                check(cooling.size() == 2 && std::all_of(cooling.begin(), cooling.end(), [](const auto& item) {
                    return item.availability == 4;
                }), "network errors use temporary cooldown rather than failed sample health");
                check(!engine.resolve("wy", "320k", "{\"id\":\"during-cooldown\"}", url, error, nullptr,
                    [&](const auto&, const auto&, const auto&, auto&) { ++candidates; return true; }) && candidates == 2,
                    "next song skips temporarily cooling sources without background probes");
                engine.check_sources({{"tx", "{}"}}, {}, {}, 1, 6000, good);
                const auto targeted = engine.health();
                check(targeted.count("02-good.js") && targeted.at("02-good.js").count("tx") &&
                    !targeted.count("01-bad.js"), "single script check does not publish health for other scripts");
                const auto after_targeted = engine.selection_order("wy", 1);
                check(std::all_of(after_targeted.begin(), after_targeted.end(), [](const auto& item) { return item.availability == 4; }),
                    "checking a different platform preserves existing cooldowns");
                const auto before_order = engine.routing_revision();
                check(engine.set_manual_order({good, bad}, error), "manual source order saved");
                check(engine.routing_revision() != before_order, "manual source order invalidates prepared routing");
                check(engine.choose_fixed_source(1, true).file == "02-good.js", "manual order selects first loaded source even during cooldown");
                {
                    lx::Engine ordered(preferences);
                    check(ordered.load_dir(scripts) == 2 && ordered.manual_order().front() == "02-good.js" &&
                        ordered.choose_fixed_source(1, true).file == "02-good.js", "manual source order survives restart");
                    check(ordered.set_manual_order({bad, good}, error) && ordered.choose_fixed_source(1, true).file == "01-bad.js",
                        "manual reorder replaces the pinned source");
                    ordered.check_sources({{"tx", "{}"}}, {}, {}, 1, 6000, good);
                    check(!ordered.health().count("01-bad.js"), "targeted check leaves unrelated source untested");
                }
                check(engine.remove_source(bad, error) && platform::exists(bad), "app removal preserves source file");
                check(engine.entries().size() == 1 && engine.load_dir(scripts) == 1, "reload does not restore removed script");
                check(engine.refresh_files(scripts, {"01-bad.js", "02-good.js"}) == 1 && engine.entries().size() == 1,
                      "ordinary refresh preserves removed script and refreshes active script");
                const auto revision = engine.revision();
                check(engine.refresh_files(scripts, {}) == 0 && engine.revision() == revision,
                      "empty online refresh preserves loaded runtimes");
                lx::Engine restarted(preferences);
                check(restarted.load_dir(scripts) == 1, "removed script survives application restart");
                check(engine.load_files(scripts, {"01-bad.js"}) == 1 && engine.entries().size() == 2, "explicit import or online fetch restores selected script");
                lx::Script script;
                check(script.load(good, code("good"), error) && script.init(error), "standalone script fixture");
                check(script.debug_eval("lx.currentScriptInfo.rawScript") == code("good"), "script info keeps exact original source without JSON roundtrip");
                {
                    net::CancelScope cancelled([] { return true; });
                    check(!script.music_url("wy", "128k", "{}", url, error), "cancelled script request returns promptly");
                }
                check(script.music_url("wy", "128k", "{}", url, error), "cancelled request does not poison later calls");
                const auto memory_before = script.runtime_bytes();
                check(memory_before > 0 && script.resident(), "loaded source runtime is measurable");
                script.collect_idle(true, 0);
                check(!script.resident() && script.runtime_bytes() == 0 && script.supports("wy", "musicUrl"), "idle release retains published source capabilities");
                check(script.music_url("wy", "128k", "{}", url, error) && script.resident() && url == "https://example.invalid/good", "dormant source reinitializes and resolves normally");
                std::cout << "Idle source runtime: " << memory_before << " -> 0 live JS bytes; wake passed\n";
                {
                    lx::Script deferred;
                    const std::string startup = "const lx = globalThis.lx;"
                        "const token = new Promise(resolve=>setTimeout(()=>resolve('https://example.invalid/startup'),10));"
                        "lx.send('inited',{sources:{wy:{actions:['musicUrl'],qualitys:['128k']}}})"
                        ".then(()=>lx.on('request',()=>token));";
                    check(deferred.load("startup-fixture.js", startup, error) && deferred.init(error),
                        "Promise-based send and on finish registering before initialization completes");
                    check(deferred.music_url("wy", "128k", "{}", url, error) && url == "https://example.invalid/startup",
                        "playback preserves initialization tasks needed by its handler");
                    check(deferred.debug_eval("lx.version") == "2.0.0", "LX API version is independent of application version");
                    check(deferred.debug_eval("lx.utils.buffer.bufToString(new Uint8Array([255,128,0]),'base64')") == "/4AA",
                        "binary base64 preserves high bytes without UTF-8 conversion");
                }
                {
                    lx::Script timed;
                    const std::string delayed = "const lx = globalThis.lx; lx.send('inited',{sources:{wy:{actions:['musicUrl'],qualitys:['128k']}}});"
                        "lx.on('request',()=>new Promise((resolve,reject)=>{"
                        "const fail=setTimeout(()=>reject(new Error('timer ran early')),80);"
                        "setTimeout(()=>{clearTimeout(fail);resolve('https://example.invalid/timer');},5); }));";
                    check(timed.load("timer-fixture.js", delayed, error) && timed.init(error) &&
                        timed.music_url("wy", "128k", "{}", url, error) && url == "https://example.invalid/timer",
                        "timers run in due order and cancellation prevents premature script failure");
                }
                std::atomic<bool> concurrent_ok{true};
                auto request = [&] {
                    std::string result, why;
                    for (int i = 0; i < 20; ++i)
                        if (!script.music_url("wy", "128k", "{}", result, why)) concurrent_ok.store(false);
                };
                std::thread first(request), second(request); first.join(); second.join();
                check(concurrent_ok.load(), "concurrent consumers serialize the QuickJS runtime");
                script.retire();
                check(!script.music_url("wy", "128k", "{}", url, error), "removed script rejects new requests");
            }
            for (const auto& path : {bad, good, preferences, preferences + ".order.json"}) platform::remove(path);
            platform::remove(scripts);
        }
        const auto missing = platform::join(dir, "missing.wav");
        check(!audio::inspect_mp3(missing).valid, "missing audio rejected");
        {
            std::atomic<int> completed{0};
            try {
                background::ThreadGroup workers;
                workers.emplace_back([&] { ++completed; });
                throw std::runtime_error("leave partially constructed group");
            } catch (const std::runtime_error&) {}
            check(completed == 1, "worker group joins during exceptional exit");
            music::Source source; std::string id;
            check(library::parse_link("https://www.kuwo.cn/playlist_detail/12345", source, id) && source == music::Source::Kuwo && id == "playlist:12345", "kuwo playlist URL identity");
            check(library::parse_link("https://www.kugou.com/yy/special/single/12345.html", source, id) && source == music::Source::Kugou, "kugou playlist URL identity");
            check(library::parse_link("https://music.migu.cn/v3/music/playlist/12345", source, id) && source == music::Source::Migu, "migu playlist URL identity");
            check(!library::parse_link("https://www.kuwo.cn.evil.test/playlist_detail/12345", source, id), "playlist official host boundary");
            lx::Engine::Timing cached; cached.load_ms = 42; cached.samples = 1; cached.cached = true;
            const auto score = lx::Engine::selection_score("320k", nullptr, &cached, nullptr, 1000);
            check(score.availability == 1 && score.estimated && score.latency_ms == 42, "restored metrics estimate without claiming audio verification");
            const auto m3u = platform::join(dir, "local.m3u8");
            const auto audio_file = platform::join(dir, "missing track.mp3");
            library::Playlist local; local.tracks.push_back(library::local_track(platform::fs::u8path(audio_file)));
            std::string error;
            check(library::write_m3u(local, m3u, error), "write relative local M3U8");
            auto restored = library::read_m3u(m3u, error);
            check(error.empty() && restored.tracks.size() == 1 && library::local_path_key(platform::fs::u8path(restored.tracks.front().current().id)) == library::local_path_key(platform::fs::absolute(platform::fs::u8path(audio_file))), "relative M3U8 roundtrip");
            auto* unsafe = platform::fopen(m3u, "wb");
            check(unsafe != nullptr, "M3U URL fixture"); std::fputs("#EXTM3U\nhttps://example.test/music.mp3\n", unsafe); std::fclose(unsafe);
            check(library::read_m3u(m3u, error).tracks.empty() && !error.empty(), "M3U import rejects remote audio");
            platform::remove(m3u);
        }
        {
            std::string normalized, sub_err;
            check(lx::sub::normalize_url("  HTTPS://m-api.ceseet.me/script?key=abc  ", normalized, sub_err) &&
                  normalized == "https://m-api.ceseet.me/script?key=abc",
                  "subscription URL normalization preserves path and query");
            check(!lx::sub::normalize_url("", normalized, sub_err), "empty subscription URL rejected");
            check(!lx::sub::normalize_url("file:///tmp/a.js", normalized, sub_err), "non-HTTP subscription scheme rejected");
            check(!lx::sub::normalize_url("https://example.com/a b.js", normalized, sub_err), "whitespace inside subscription URL rejected");
            check(!lx::sub::normalize_url("https://", normalized, sub_err), "missing host rejected");

            check(lx::sub::extract_disposition_filename("attachment; filename=\"fish_music.js\"") == "fish_music.js",
                  "Content-Disposition filename extraction");
            check(lx::sub::extract_disposition_filename("attachment; filename*=UTF-8''my%20source.js") == "my source.js",
                  "Content-Disposition RFC 5987 filename* extraction");

            const std::string sub_dir = platform::join(dir, "sub-scripts");
            platform::make_dirs(sub_dir);
            std::set<std::string> claimed;
            check(lx::sub::choose_filename(sub_dir, "https://m-api.ceseet.me/script", "fish_music", "", "", claimed) == "fish_music.js",
                  "header @name derives clean script filename");
            check(lx::sub::choose_filename(sub_dir, "https://m-api.ceseet.me/script", "", "", "", claimed) == "m-api.ceseet.me_script.js",
                  "extensionless /script URL falls back to host + leaf");
            check(lx::sub::choose_filename(sub_dir, "https://example.test/s", "CON", "", "", claimed) == "sub_CON.js",
                  "Windows reserved device name is sanitized");
            claimed.insert(lx::Engine::canonical_file_key("fish_music.js"));
            const std::string dedup = lx::sub::choose_filename(sub_dir, "https://m-api.ceseet.me/script", "fish_music", "", "", claimed);
            check(dedup != "fish_music.js" && dedup.rfind("fish_music_", 0) == 0 && dedup.size() > 14,
                  "claimed filename appends URL hash to avoid collision");

            net::Response resp;
            resp.status = 200;
            resp.content_type = "application/javascript; charset=utf-8";
            resp.body = "\xEF\xBB\xBF/* @name fish_music\n * @version 1.10.0 */\n(function(){})();";
            std::string clean_body;
            check(lx::sub::validate_script_payload(resp, clean_body, sub_err) && clean_body.rfind("/*", 0) == 0,
                  "UTF-8 BOM stripped from valid JS payload");

            net::Response html_resp;
            html_resp.status = 200;
            html_resp.content_type = "text/html; charset=utf-8";
            html_resp.body = "<!doctype html><html><body>not a script</body></html>";
            check(!lx::sub::validate_script_payload(html_resp, clean_body, sub_err), "HTML page rejected as script");

            net::Response json_resp;
            json_resp.status = 200;
            json_resp.content_type = "application/json";
            json_resp.body = "{\"code\":403,\"message\":\"invalid key\"}";
            check(!lx::sub::validate_script_payload(json_resp, clean_body, sub_err) &&
                  sub_err.find("invalid key") != std::string::npos,
                  "JSON error payload rejected with server message");

            const std::string sub_store_file = platform::join(dir, "source-subscriptions.json");
            platform::remove(sub_store_file);
            {
                lx::sub::Store store(sub_store_file);
                lx::sub::Subscription item;
                item.id = "sub1";
                item.url = "https://m-api.ceseet.me/script";
                item.name = "fish_music";
                item.version = "1.10.0";
                item.file = "fish_music.js";
                item.etag = "\"abc123\"";
                item.updated_at = 1700000000;
                item.last_status = "导入成功";
                check(store.upsert(item, sub_err), "subscription store upsert succeeds");
                check(store.set_auto_update_on_start(true, sub_err) && store.auto_update_on_start(),
                      "subscription auto-update preference persists");
            }
            {
                lx::sub::Store reloaded(sub_store_file);
                lx::sub::Subscription found;
                check(reloaded.auto_update_on_start(), "auto-update flag survives reload");
                check(reloaded.find_by_url("https://m-api.ceseet.me/script", found) &&
                      found.name == "fish_music" && found.version == "1.10.0" && found.etag == "\"abc123\"",
                      "subscription metadata survives restart");
                lx::sub::Subscription removed;
                check(reloaded.remove_by_id("sub1", &removed, sub_err) && removed.file == "fish_music.js",
                      "subscription removal persists");
                check(reloaded.list().empty(), "removed subscription no longer listed");
            }
            {
                const std::string sub_prefs = platform::join(dir, "sub-removed.json");
                const std::string sub_js = platform::join(sub_dir, "fish_music.js");
                const std::string v1 = "/*\n * @name fish_music\n * @version 1.0.0\n */\n"
                    "const lx = globalThis.lx; lx.send('inited',{sources:{wy:{actions:['musicUrl'],qualitys:['128k']}}});"
                    "lx.on('request',()=>Promise.resolve('https://example.invalid/v1'));";
                const std::string v2 = "/*\n * @name fish_music\n * @version 1.10.0\n */\n"
                    "const lx = globalThis.lx; lx.send('inited',{sources:{wy:{actions:['musicUrl'],qualitys:['128k','320k']}}});"
                    "lx.on('request',()=>Promise.resolve('https://example.invalid/v2'));";
                check(lx::sub::write_file_atomic(sub_js, v1, sub_err), "write v1 script");
                lx::Engine eng(sub_prefs);
                check(eng.load_dir(sub_dir) == 1, "initial script loaded");
                check(eng.remove_source(sub_js, sub_err), "remove source before adopt");
                auto s2 = std::make_shared<lx::Script>();
                check(s2->load(sub_js, v2, sub_err) && s2->init(sub_err), "validate v2 script before adopt");
                check(lx::sub::write_file_atomic(sub_js, v2, sub_err), "atomically replace with v2");
                check(eng.adopt_script(std::move(s2), sub_err), "adopt_script hot-replaces and restores removed source");
                const auto infos = eng.script_infos();
                check(infos.size() == 1 && infos.front().version == "1.10.0", "adopted script publishes updated version");
                std::string resolved_url;
                check(eng.resolve("wy", "320k", "{}", resolved_url, sub_err) && resolved_url == "https://example.invalid/v2",
                      "adopted script serves updated playback URL");
                platform::remove(sub_js);
                platform::remove(sub_prefs);
            }
            platform::remove(sub_store_file);
            platform::remove(sub_dir);
        }
        {
            // WebDAV 云同步单元测试（URL 规范化、配置持久化、同步包编解码、资料库与订阅合并）
            std::string dav_url, dav_err;
            check(webdav::normalize_base_url("  HTTPS://dav.jianguoyun.com/dav///?foo=1#bar  ", dav_url, dav_err) &&
                  dav_url == "https://dav.jianguoyun.com/dav",
                  "WebDAV base URL trims query, fragment and trailing slashes");
            check(webdav::normalize_base_url("http://192.168.1.2:5244/dav/", dav_url, dav_err) &&
                  dav_url == "http://192.168.1.2:5244/dav",
                  "WebDAV LAN http URL accepted");
            check(!webdav::normalize_base_url("", dav_url, dav_err), "empty WebDAV URL rejected");
            check(!webdav::normalize_base_url("ftp://example.com/dav", dav_url, dav_err), "non-HTTP WebDAV URL rejected");

            check(webdav::normalize_remote_dir("/aino-player/../backup/./music\\sync/") == "aino-player/backup/music/sync",
                  "WebDAV remote dir removes dot segments and normalizes slashes");
            check(webdav::bundle_url_of("https://dav.example.com/dav", "aino player/sync") ==
                  "https://dav.example.com/dav/aino%20player/sync/sync-bundle.json",
                  "WebDAV bundle URL encodes path segments");

            webdav::Config hdr_cfg;
            hdr_cfg.username = "alice";
            hdr_cfg.password = "s3cr3t";
            std::vector<std::string> headers;
            check(webdav::build_headers(hdr_cfg, headers, dav_err) && headers.size() == 2 &&
                  headers[1] == "Authorization: Basic YWxpY2U6czNjcjN0",
                  "WebDAV Basic Auth header encoded correctly");
            hdr_cfg.password = "bad\r\npass";
            check(!webdav::build_headers(hdr_cfg, headers, dav_err), "WebDAV rejects CRLF in credentials");
            hdr_cfg.password = std::string("bad\0pass", 8);
            check(!webdav::build_headers(hdr_cfg, headers, dav_err), "WebDAV rejects NUL in credentials");

            const std::string dav_cfg_file = platform::join(dir, "webdav.json");
            platform::remove(dav_cfg_file);
            {
                webdav::Store store(dav_cfg_file);
                webdav::Config cfg;
                cfg.url = "https://dav.example.com/dav";
                cfg.username = "alice";
                cfg.password = "app-pass-123";
                cfg.remote_dir = "aino-player";
                cfg.sync_cookies = true;
                cfg.auto_sync_on_start = true;
                cfg.last_sync_at = 1710000000;
                cfg.last_etag = "\"etag-1\"";
                cfg.last_status = "双向同步完成";
                cfg.last_ok = true;
                check(store.save(cfg, dav_err), "WebDAV config save succeeds");
            }
            {
                webdav::Store reloaded(dav_cfg_file);
                const auto got = reloaded.get();
                check(got.url == "https://dav.example.com/dav" && got.username == "alice" &&
                      got.password == "app-pass-123" && got.remote_dir == "aino-player" &&
                      got.sync_cookies && got.auto_sync_on_start && got.last_sync_at == 1710000000 &&
                      got.last_etag == "\"etag-1\"" && got.last_status == "双向同步完成" && got.last_ok,
                      "WebDAV config survives restart");
            }
            platform::remove(dav_cfg_file);

            // 同步包编码/解码与合并验证
            const auto make_track = [](const std::string& id, const std::string& title) {
                music::Track t;
                t.title = title;
                t.artist = "Artist";
                t.album = "Album";
                t.duration_ms = 180000;
                music::Variant v;
                v.source = music::Source::Netease;
                v.id = id;
                v.title = title;
                v.artist = "Artist";
                v.album = "Album";
                v.duration_ms = 180000;
                t.variants.push_back(std::move(v));
                return t;
            };

            library::Library local_lib, remote_lib;
            local_lib.playlists.front().tracks.push_back(make_track("101", "Local Fav"));
            local_lib.playlists.front().tracks.push_back(make_track("102", "Shared Fav"));
            library::Playlist p_local;
            p_local.key = "pl-local"; p_local.name = "Local Only"; p_local.tracks.push_back(make_track("201", "L1"));
            local_lib.upsert(p_local);
            library::Playlist p_conflict_local;
            p_conflict_local.key = "pl-shared"; p_conflict_local.name = "Shared Local"; p_conflict_local.tracks.push_back(make_track("301", "Old"));
            local_lib.upsert(p_conflict_local);
            local_lib.lyric_preferences["uid-a"] = {150, "", "111111"};

            remote_lib.playlists.front().tracks.push_back(make_track("102", "Shared Fav"));
            remote_lib.playlists.front().tracks.push_back(make_track("103", "Remote Fav"));
            library::Playlist p_remote;
            p_remote.key = "pl-remote"; p_remote.name = "Remote Only"; p_remote.tracks.push_back(make_track("202", "R1"));
            remote_lib.upsert(p_remote);
            library::Playlist p_conflict_remote;
            p_conflict_remote.key = "pl-shared"; p_conflict_remote.name = "Shared Remote"; p_conflict_remote.tracks.push_back(make_track("302", "New"));
            remote_lib.upsert(p_conflict_remote);
            remote_lib.lyric_preferences["uid-a"] = {-200, "", "222222"};
            remote_lib.lyric_preferences["uid-b"] = {0, "/tmp/b.lrc", "333333"};

            lx::sub::Subscription s_local;
            s_local.id = "s1"; s_local.url = "https://m-api.ceseet.me/script"; s_local.name = "fish_music";
            s_local.file = "fish_music.js"; s_local.etag = "\"local-etag\""; s_local.updated_at = 100;
            lx::sub::Subscription s_remote_same = s_local;
            s_remote_same.version = "2.0.0"; s_remote_same.file = "other.js"; s_remote_same.updated_at = 200;
            lx::sub::Subscription s_remote_new;
            s_remote_new.id = "s2"; s_remote_new.url = "https://example.test/extra.js"; s_remote_new.name = "extra";
            s_remote_new.file = "extra.js"; s_remote_new.updated_at = 250;

            std::string bundle_json;
            check(webdav::encode_bundle(remote_lib, "{\"dark\":true,\"fg_shortcuts_enabled\":false}", true,
                                        {s_remote_same, s_remote_new}, "1.4.0", 1710000123, bundle_json, dav_err),
                  "WebDAV bundle encode succeeds");

            webdav::SyncBundle decoded;
            check(webdav::decode_bundle(bundle_json, decoded, dav_err) && decoded.updated_at == 1710000123 &&
                  decoded.app_version == "1.4.0" && decoded.has_library && decoded.has_subscriptions &&
                  decoded.sub_auto_update && decoded.subscriptions.size() == 2 &&
                  decoded.preferences["dark"].truthy() && !decoded.preferences["fg_shortcuts_enabled"].truthy(),
                  "WebDAV bundle decode roundtrips all sections");

            const auto merged_lib = webdav::merge_libraries(local_lib, decoded.library, true);
            check(merged_lib.playlists.front().tracks.size() == 3, "merged favorites union without duplicates");
            bool has_local_only = false, has_remote_only = false, shared_is_remote = false;
            for (const auto& pl : merged_lib.playlists) {
                if (pl.key == "pl-local") has_local_only = true;
                if (pl.key == "pl-remote") has_remote_only = true;
                if (pl.key == "pl-shared") shared_is_remote = (pl.name == "Shared Remote");
            }
            check(has_local_only && has_remote_only && shared_is_remote,
                  "merged playlists keep unique from both sides and honor prefer_remote");
            check(merged_lib.lyric_preferences.at("uid-a").netease_id == "222222" &&
                  merged_lib.lyric_preferences.at("uid-a").offset_ms == -200 &&
                  merged_lib.lyric_preferences.at("uid-b").netease_id == "333333",
                  "merged lyric preferences combine both sides");

            std::vector<lx::sub::Subscription> added;
            const auto merged_subs = webdav::merge_subscriptions({s_local}, decoded.subscriptions, true, &added);
            check(merged_subs.size() == 2 && added.size() == 1 && added.front().url == "https://example.test/extra.js",
                  "merged subscriptions union by URL and report newly added");
            check(merged_subs.front().file == "fish_music.js" && merged_subs.front().etag == "\"local-etag\"" &&
                  merged_subs.front().version == "2.0.0",
                  "merged existing subscription preserves local file/etag while updating metadata");
        }
        platform::remove(file); platform::remove(dir);
        std::cout << "All player regression checks passed\n";
        login::shutdown(); return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; login::shutdown(); return 1; }
}
