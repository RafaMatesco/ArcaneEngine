#pragma once

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <string_view>

namespace engine {

// Identidade estável de um asset (sobrevive a renomear/mover o arquivo junto com seu .meta).
// 0 = "sem asset".
struct AssetGuid {
    uint64_t value = 0;

    bool IsValid() const { return value != 0; }
    friend bool operator==(AssetGuid a, AssetGuid b) { return a.value == b.value; }
    friend bool operator<(AssetGuid a, AssetGuid b) { return a.value < b.value; }

    std::string ToString() const {
        char buf[17];
        std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(value));
        return buf;
    }

    static bool FromString(std::string_view s, AssetGuid& out) {
        if (s.empty() || s.size() > 16) return false;
        uint64_t v = 0;
        const auto res = std::from_chars(s.data(), s.data() + s.size(), v, 16);
        if (res.ec != std::errc{} || res.ptr != s.data() + s.size()) return false;
        out.value = v;
        return true;
    }
};

} // namespace engine

template <>
struct std::hash<engine::AssetGuid> {
    size_t operator()(engine::AssetGuid g) const noexcept { return std::hash<uint64_t>{}(g.value); }
};
