#pragma once

#include <filesystem>
#include <vector>

namespace engine {

// Abre o seletor de arquivos nativo do SO (sem alterar o diretório de trabalho atual).
// filterDesc: descrição legível (ex: "Assets suportados").
// filterPattern: padrões separados por ';' (ex: "*.glb;*.png;*.wav").
// Retorna lista vazia se o usuário cancelar ou se a plataforma não suportar diálogo nativo.
std::vector<std::filesystem::path> OpenFileDialog(const char* title, const char* filterDesc,
                                                  const char* filterPattern, bool allowMultiple = true);

} // namespace engine
