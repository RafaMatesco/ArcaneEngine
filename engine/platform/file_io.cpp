#include "file_io.h"

#include <fstream>
#include <system_error>

namespace engine {

bool ReadFileToString(const std::filesystem::path& path, std::string& out) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const std::streamoff size = in.tellg();
    if (size < 0) return false;
    in.seekg(0);
    out.resize(static_cast<size_t>(size));
    if (size > 0 && !in.read(out.data(), size)) return false;
    return true;
}

bool WriteFileAtomic(const std::filesystem::path& path, std::string_view data, std::string* error) {
    auto fail = [&](const char* msg) {
        if (error) *error = msg;
        return false;
    };

    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }

    std::filesystem::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return fail("não foi possível criar o arquivo temporário");
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        out.flush();
        if (!out) {
            out.close();
            std::filesystem::remove(tmp, ec);
            return fail("falha ao gravar o arquivo temporário");
        }
    }

    // No MSVC/Windows, rename substitui o destino existente atomicamente (MoveFileEx REPLACE_EXISTING).
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return fail("falha ao renomear o temporário sobre o destino");
    }
    return true;
}

} // namespace engine
