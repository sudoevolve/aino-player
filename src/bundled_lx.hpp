#pragma once
#include "lx_subscription.hpp"
#include "aino_lx_bundle.hpp"

namespace lx::sub {
// Called on the source worker after load_dir has read the local order and removal list.
inline bool install_bundled(const std::string& dir, Engine& engine, Store& store, std::string& error) {
    if (!store.load()) { error = store.store_error(); return false; }
    if (store.bundled_seen()) return true;
    const auto key = Engine::canonical_file_key("lx_hebijunge.js");
    const auto removed = engine.removed_files();
    if (std::find(removed.begin(), removed.end(), key) != removed.end() ||
        store.claimed_file_keys().count(key)) return true;
    for (const auto& script : engine.script_infos()) {
        if (script.author == "hebijunge" && script.name == "六源合一" &&
            Engine::canonical_file_key(script.file) != key) return true;
    }
    const auto result = pull_and_install(kSixSourceUrl, true, dir, engine, store, nullptr,
        reinterpret_cast<const char*>(bundled_script), sizeof bundled_script);
    error = result.error;
    return result.kind != SyncOutcome::Kind::Failed;
}
} // namespace lx::sub
