#pragma once

#include "reflection.h"
#include "scene.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace engine {

struct SceneLoadResult {
  bool ok = false;
  std::string
      error; // preenchido se ok == false (a cena NÃO é alterada nesse caso)
  std::vector<std::string> warnings; // componentes/propriedades desconhecidos
                                     // ou inválidos (ignorados)
  size_t entities = 0;
};

struct PrefabInstantiateResult {
  bool ok = false;
  Entity root{};     // entidade raiz criada na cena
  std::string error; // preenchido se ok == false (a cena NÃO é alterada)
  std::vector<std::string> warnings;
  size_t entities = 0;
};

// Formato JSON versionado e legível por diff:
// { "version":1, "entities":[
// {"name":"x","components":{"Transform":{"position":[0,0,0],...}}} ] }
// Carregar/instanciar é transacional: o JSON é totalmente validado antes de a
// cena ser modificada. Compatibilidade: propriedade ausente mantém o default;
// componente/propriedade desconhecida vira warning.
class SceneSerializer {
public:
  static constexpr int kVersion = 1;

  static std::string ToJson(const Scene &scene, const TypeRegistry &reg,
                            int indent = 2);
  static SceneLoadResult FromJson(Scene &scene, const TypeRegistry &reg,
                                  std::string_view json);

  // Save usa escrita atômica (tmp + rename).
  static bool Save(const Scene &scene, const TypeRegistry &reg,
                   const std::filesystem::path &path,
                   std::string *error = nullptr);
  static SceneLoadResult Load(Scene &scene, const TypeRegistry &reg,
                              const std::filesystem::path &path);

  // --- Prefabs (.prefab): serialização e instanciação de subárvores
  // reutilizáveis ---
  static std::string ToPrefabJson(const Scene &scene, const TypeRegistry &reg,
                                  Entity root, int indent = 2);
  static PrefabInstantiateResult
  InstantiatePrefabJson(Scene &scene, const TypeRegistry &reg,
                        std::string_view json, Entity parent = {},
                        AssetGuid prefabGuid = {});

  static bool SavePrefab(const Scene &scene, const TypeRegistry &reg,
                         Entity root, const std::filesystem::path &path,
                         std::string *error = nullptr);
  static PrefabInstantiateResult
  InstantiatePrefab(Scene &scene, const TypeRegistry &reg,
                    const std::filesystem::path &path, Entity parent = {},
                    AssetGuid prefabGuid = {});
};

} // namespace engine