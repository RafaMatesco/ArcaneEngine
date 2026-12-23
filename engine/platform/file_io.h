#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace engine {

// Lê o arquivo inteiro (binário). Retorna false se não existir ou falhar a leitura.
bool ReadFileToString(const std::filesystem::path& path, std::string& out);

// Escrita atômica: grava em "<path>.tmp", faz flush e renomeia sobre o destino.
// Um crash no meio da escrita deixa o arquivo original intacto (no pior caso sobra o .tmp).
bool WriteFileAtomic(const std::filesystem::path& path, std::string_view data, std::string* error = nullptr);

} // namespace engine
