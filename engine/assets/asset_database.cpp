#include "asset_database.h"

#include "../platform/file_io.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <random>

namespace engine {

namespace {

AssetGuid GenerateGuid() {
    thread_local std::mt19937_64 rng{ std::random_device{}() ^ (static_cast<uint64_t>(std::random_device{}()) << 32) };
    uint64_t v = 0;
    while (v == 0) v = rng();
    return AssetGuid{ v };
}

bool ReadMeta(const std::filesystem::path& metaPath, AssetGuid& out) {
    std::string text;
    if (!ReadFileToString(metaPath, text)) return false;
    nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return false;
    auto it = j.find("guid");
    if (it == j.end() || !it->is_string()) return false;
    AssetGuid g;
    if (!AssetGuid::FromString(it->get<std::string>(), g) || !g.IsValid()) return false;
    out = g;
    return true;
}

bool WriteMeta(const std::filesystem::path& metaPath, AssetGuid guid) {
    nlohmann::json j;
    j["guid"] = guid.ToString();
    return WriteFileAtomic(metaPath, j.dump(2));
}

} // namespace

bool AssetDatabase::IsAssetExtension(const std::filesystem::path& ext) {
    std::string e = ext.string();
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    static const char* kExts[] = { ".glb", ".gltf", ".obj", ".iqm", ".png", ".jpg", ".jpeg", ".tga", ".bmp",
                                   ".wav", ".ogg", ".mp3", ".flac", ".ttf", ".otf", ".fs", ".vs", ".glsl",
                                   ".scene" };
    for (const char* k : kExts) {
        if (e == k) return true;
    }
    return false;
}

AssetDatabase AssetDatabase::Build(const std::filesystem::path& root) {
    AssetDatabase db;
    db.root_ = root;

    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec)) return db;

    // Ordem determinística: em caso de GUID duplicado, o caminho lexicograficamente menor mantém o original.
    std::vector<std::filesystem::path> files;
    for (std::filesystem::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec) && IsAssetExtension(it->path().extension())) {
            files.push_back(it->path());
        }
    }
    std::sort(files.begin(), files.end());

    for (const auto& file : files) {
        std::filesystem::path meta = file;
        meta += ".meta";

        AssetGuid guid;
        bool needsWrite = !ReadMeta(meta, guid);
        if (needsWrite || db.byGuid_.count(guid) != 0) {
            do { guid = GenerateGuid(); } while (db.byGuid_.count(guid) != 0);
            needsWrite = true;
        }
        if (needsWrite && !WriteMeta(meta, guid)) {
            continue; // sem identidade persistida o asset não pode ser referenciado de forma estável
        }

        Entry e;
        e.guid = guid;
        e.relPath = std::filesystem::relative(file, root, ec).generic_string();
        db.byGuid_[guid] = db.entries_.size();
        db.byPath_[e.relPath] = db.entries_.size();
        db.entries_.push_back(std::move(e));
    }
    return db;
}

const AssetDatabase::Entry* AssetDatabase::Find(AssetGuid guid) const {
    auto it = byGuid_.find(guid);
    return it == byGuid_.end() ? nullptr : &entries_[it->second];
}

AssetGuid AssetDatabase::GuidOf(const std::string& relPath) const {
    auto it = byPath_.find(relPath);
    return it == byPath_.end() ? AssetGuid{} : entries_[it->second].guid;
}

} // namespace engine
