#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine {

// Snapshot imutável de timestamps dos assets em disco. Projetado para rodar em thread de trabalho (std::async)
// e fazer diff na thread principal sem I/O nem locks no loop de renderização.
struct AssetSnapshot {
    std::unordered_map<std::string, int64_t> mtimes; // relPath (com '/') -> ticks de last_write_time
};

struct AssetChanges {
    std::vector<std::string> added;
    std::vector<std::string> modified;
    std::vector<std::string> removed;

    bool Empty() const { return added.empty() && modified.empty() && removed.empty(); }
};

class AssetWatcher {
public:
    static AssetSnapshot Scan(const std::filesystem::path& root);
    static AssetChanges Diff(const AssetSnapshot& prev, const AssetSnapshot& next);
};

} // namespace engine
