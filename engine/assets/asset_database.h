#pragma once

#include "asset_guid.h"

#include <cstddef>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine {

// Banco de GUIDs de assets. Cada asset "x.glb" ganha um sidecar "x.glb.meta" ({"guid":"<hex16>"}).
// Mover/renomear o asset JUNTO com o .meta preserva a identidade e todas as referências de cena.
//
// Uso no editor (sem travar a UI):
//   auto fut = std::async(std::launch::async, [root]{ return AssetDatabase::Build(root); });
//   ... quando pronto, na thread principal:  db = fut.get();
// Build() é uma função pura quanto ao estado do programa (só toca no disco) e é seguro rodá-la em worker.
class AssetDatabase {
public:
    struct Entry {
        AssetGuid guid{};
        std::string relPath; // relativo à raiz, separador '/'
    };

    // Varre a raiz recursivamente, cria .meta ausentes/inválidos e regenera GUIDs duplicados (cópias de arquivo).
    static AssetDatabase Build(const std::filesystem::path& root);

    static bool IsAssetExtension(const std::filesystem::path& ext);

    const std::filesystem::path& Root() const { return root_; }
    size_t Count() const { return entries_.size(); }
    const std::vector<Entry>& Entries() const { return entries_; }

    const Entry* Find(AssetGuid guid) const;
    AssetGuid GuidOf(const std::string& relPath) const;

private:
    std::filesystem::path root_;
    std::vector<Entry> entries_;
    std::unordered_map<AssetGuid, size_t> byGuid_;
    std::unordered_map<std::string, size_t> byPath_;
};

} // namespace engine
