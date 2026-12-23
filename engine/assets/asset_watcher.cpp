#include "asset_watcher.h"
#include "asset_database.h"

namespace engine {

AssetSnapshot AssetWatcher::Scan(const std::filesystem::path& root) {
    AssetSnapshot snap;
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec)) return snap;

    for (std::filesystem::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        if (!AssetDatabase::IsAssetExtension(it->path().extension())) continue;
        const auto mtime = it->last_write_time(ec);
        if (ec) {
            ec.clear();
            continue;
        }
        const std::string rel = std::filesystem::relative(it->path(), root, ec).generic_string();
        if (!ec && !rel.empty()) {
            snap.mtimes.emplace(rel, static_cast<int64_t>(mtime.time_since_epoch().count()));
        }
    }
    return snap;
}

AssetChanges AssetWatcher::Diff(const AssetSnapshot& prev, const AssetSnapshot& next) {
    AssetChanges out;
    for (const auto& [path, t] : next.mtimes) {
        auto it = prev.mtimes.find(path);
        if (it == prev.mtimes.end()) out.added.push_back(path);
        else if (it->second != t) out.modified.push_back(path);
    }
    for (const auto& [path, _] : prev.mtimes) {
        if (next.mtimes.find(path) == next.mtimes.end()) out.removed.push_back(path);
    }
    return out;
}

} // namespace engine
