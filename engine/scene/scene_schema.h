#pragma once

#include "reflection.h"

#include <string>

namespace engine {

// Gera JSON Schema (Draft 2020-12) automaticamente a partir do TypeRegistry
// para validação e edição assistida por IA de arquivos .scene e .prefab.
class SceneSchemaGenerator {
public:
  static std::string GenerateSceneSchema(const TypeRegistry &reg,
                                         int indent = 2);
};

} // namespace engine
