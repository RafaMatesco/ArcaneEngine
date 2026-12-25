#include "engine/assets/asset_database.h"
#include "engine/assets/project_config.h"
#include "engine/platform/file_io.h"
#include "engine/scene/components.h"
#include "engine/scene/scene_schema.h"
#include "engine/scene/scene_serializer.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;
using namespace engine;

namespace {

std::string LowerExt(const fs::path &p) {
  std::string e = p.extension().string();
  std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return e;
}

// Extrai os nomes dos ossos (joints) diretamente do JSON de um .gltf ou .glb
// em modo 100% headless (sem OpenGL / sem janela).
bool ExtractGltfBoneNames(const fs::path &modelPath,
                          std::set<std::string> &outBones) {
  outBones.clear();
  const std::string ext = LowerExt(modelPath);
  nlohmann::json j;

  if (ext == ".gltf") {
    std::string text;
    if (!ReadFileToString(modelPath, text))
      return false;
    j = nlohmann::json::parse(text, nullptr, false);
  } else if (ext == ".glb") {
    std::ifstream f(modelPath, std::ios::binary);
    if (!f)
      return false;
    uint32_t header[3]{};
    f.read(reinterpret_cast<char *>(header), sizeof(header));
    if (!f || header[0] != 0x46546C67u) // "glTF"
      return false;
    uint32_t chunkHeader[2]{};
    f.read(reinterpret_cast<char *>(chunkHeader), sizeof(chunkHeader));
    if (!f || chunkHeader[1] != 0x4E4F534Au) // "JSON"
      return false;
    std::string jsonBuf(chunkHeader[0], '\0');
    f.read(jsonBuf.data(), static_cast<std::streamsize>(chunkHeader[0]));
    if (!f)
      return false;
    j = nlohmann::json::parse(jsonBuf, nullptr, false);
  } else {
    return false;
  }

  if (j.is_discarded() || !j.is_object())
    return false;
  auto nodesIt = j.find("nodes");
  if (nodesIt == j.end() || !nodesIt->is_array())
    return false;
  const auto &nodes = *nodesIt;

  auto skinsIt = j.find("skins");
  if (skinsIt != j.end() && skinsIt->is_array()) {
    for (const auto &skin : *skinsIt) {
      if (!skin.is_object())
        continue;
      auto jointsIt = skin.find("joints");
      if (jointsIt == skin.end() || !jointsIt->is_array())
        continue;
      for (const auto &ji : *jointsIt) {
        if (!ji.is_number_unsigned())
          continue;
        const size_t idx = ji.get<size_t>();
        if (idx < nodes.size() && nodes[idx].is_object()) {
          auto nit = nodes[idx].find("name");
          if (nit != nodes[idx].end() && nit->is_string()) {
            outBones.insert(nit->get<std::string>());
          }
        }
      }
    }
  }
  return true;
}

fs::path ResolveProjectDir(const std::string &explicitDir) {
  if (!explicitDir.empty())
    return fs::path(explicitDir);
  fs::path p = fs::current_path();
  for (int up = 0; up < 4; ++up) {
    if (fs::exists(p / "project.json") || fs::exists(p / "assets"))
      return p;
    if (!p.has_parent_path())
      break;
    p = p.parent_path();
  }
  return fs::current_path();
}

// ------------------------------------------------------------------
// inspect_scene: resumo compacto da árvore de entidades, componentes e assets

nlohmann::json BuildInspectSceneJson(const fs::path &scenePath,
                                     const AssetDatabase &db,
                                     const TypeRegistry &types,
                                     std::string &outError) {
  Scene scene;
  SceneLoadResult res = SceneSerializer::Load(scene, types, scenePath);
  if (!res.ok) {
    outError = res.error;
    return {};
  }

  std::set<std::string> usedAssets;
  auto describeEntity = [&](auto &&self, Entity e) -> nlohmann::json {
    nlohmann::json node;
    node["name"] = scene.Name(e);
    nlohmann::json comps = nlohmann::json::array();
    for (size_t i = 0; i < types.Count(); ++i) {
      const TypeInfo &ti = types.At(i);
      const void *data = ti.getConst(scene, e);
      if (!data)
        continue;
      comps.push_back(ti.name);
      for (const PropInfo &p : ti.props) {
        if (p.type == PropType::Asset) {
          const AssetGuid g = p.As<AssetGuid>(data);
          if (g.IsValid()) {
            const auto *entry = db.Find(g);
            usedAssets.insert(entry ? entry->relPath
                                    : ("<MISSING:" + g.ToString() + ">"));
          }
        }
      }
    }
    node["components"] = std::move(comps);
    nlohmann::json children = nlohmann::json::array();
    scene.ForEachChild(e, [&](Entity c) { children.push_back(self(self, c)); });
    if (!children.empty())
      node["children"] = std::move(children);
    return node;
  };

  nlohmann::json roots = nlohmann::json::array();
  scene.ForEachEntity([&](Entity e) {
    if (!scene.Parent(e).IsValid())
      roots.push_back(describeEntity(describeEntity, e));
  });

  nlohmann::json out;
  out["scene"] = scenePath.generic_string();
  out["entityCount"] = scene.Count();
  out["warnings"] = res.warnings;
  out["tree"] = std::move(roots);
  out["assets"] = std::vector<std::string>(usedAssets.begin(), usedAssets.end());
  return out;
}

std::string FormatInspectCompactText(const nlohmann::json &j) {
  std::ostringstream os;
  os << "Scene: " << j["scene"].get<std::string>() << " ("
     << j["entityCount"].get<size_t>() << " entities)\n";

  auto printNode = [&](auto &&self, const nlohmann::json &n, int depth) -> void {
    for (int i = 0; i < depth; ++i)
      os << "  ";
    os << "- " << n["name"].get<std::string>() << " [";
    const auto &comps = n["components"];
    for (size_t i = 0; i < comps.size(); ++i) {
      if (i > 0)
        os << ", ";
      os << comps[i].get<std::string>();
    }
    os << "]\n";
    if (n.contains("children")) {
      for (const auto &c : n["children"])
        self(self, c, depth + 1);
    }
  };

  for (const auto &r : j["tree"])
    printNode(printNode, r, 0);

  if (!j["assets"].empty()) {
    os << "Assets (" << j["assets"].size() << "):\n";
    for (const auto &a : j["assets"]) {
      os << "  * " << a.get<std::string>() << "\n";
    }
  }
  return os.str();
}

// ------------------------------------------------------------------
// validate_project: valida todas as .scene e .prefab em modo headless

struct ValidationReport {
  int filesChecked = 0;
  std::vector<std::string> errors;
  std::vector<std::string> warnings;
};

ValidationReport ValidateProject(const fs::path &projectDir,
                                 const TypeRegistry &types) {
  ValidationReport rep;
  const fs::path assetsRoot = projectDir / "assets";
  const AssetDatabase db = AssetDatabase::Build(assetsRoot);
  std::unordered_map<uint64_t, std::set<std::string>> boneCache;

  auto getBonesForGuid = [&](AssetGuid guid) -> const std::set<std::string> * {
    auto it = boneCache.find(guid.value);
    if (it != boneCache.end())
      return &it->second;
    const auto *entry = db.Find(guid);
    if (!entry)
      return nullptr;
    std::set<std::string> bones;
    if (!ExtractGltfBoneNames(assetsRoot / entry->relPath, bones))
      return nullptr;
    auto [ins, _] = boneCache.emplace(guid.value, std::move(bones));
    return &ins->second;
  };

  std::error_code ec;
  if (!fs::is_directory(assetsRoot, ec)) {
    rep.errors.push_back("Pasta assets/ não encontrada em: " +
                         assetsRoot.generic_string());
    return rep;
  }

  for (fs::recursive_directory_iterator it(assetsRoot, ec), end;
       !ec && it != end; it.increment(ec)) {
    if (!it->is_regular_file(ec))
      continue;
    const std::string ext = LowerExt(it->path());
    if (ext != ".scene" && ext != ".prefab")
      continue;

    ++rep.filesChecked;
    const std::string rel =
        fs::relative(it->path(), projectDir, ec).generic_string();

    // 1. Checa JSON bruto para referências fora de faixa
    std::string rawText;
    if (!ReadFileToString(it->path(), rawText)) {
      rep.errors.push_back(rel + ": falha ao ler arquivo");
      continue;
    }
    nlohmann::json rawJson = nlohmann::json::parse(rawText, nullptr, false);
    if (rawJson.is_discarded() || !rawJson.is_object() ||
        !rawJson.contains("entities") || !rawJson["entities"].is_array()) {
      rep.errors.push_back(rel + ": JSON inválido ou sem array 'entities'");
      continue;
    }

    const size_t entCount = rawJson["entities"].size();
    for (size_t ei = 0; ei < entCount; ++ei) {
      const auto &ej = rawJson["entities"][ei];
      const std::string ename =
          ej.contains("name") && ej["name"].is_string()
              ? ej["name"].get<std::string>()
              : ("#" + std::to_string(ei));
      if (ej.contains("parent") && ej["parent"].is_number_integer()) {
        const int p = ej["parent"].get<int>();
        if (p < 0 || static_cast<size_t>(p) >= entCount ||
            static_cast<size_t>(p) == ei) {
          rep.errors.push_back(rel + " [" + ename +
                               "]: parent inválido (" + std::to_string(p) + ")");
        }
      }
      if (ej.contains("components") && ej["components"].is_object()) {
        for (size_t tiIdx = 0; tiIdx < types.Count(); ++tiIdx) {
          const TypeInfo &ti = types.At(tiIdx);
          auto cit = ej["components"].find(ti.name);
          if (cit == ej["components"].end() || !cit->is_object())
            continue;
          for (const PropInfo &p : ti.props) {
            if (p.type != PropType::EntityRef)
              continue;
            auto pit = cit->find(p.name);
            if (pit != cit->end() && pit->is_number_integer()) {
              const int ref = pit->get<int>();
              if (ref < -1 || ref >= static_cast<int>(entCount)) {
                rep.errors.push_back(rel + " [" + ename + "]." + ti.name + "." +
                                     p.name + ": EntityRef fora de faixa (" +
                                     std::to_string(ref) + ")");
              }
            }
          }
        }
      }
    }

    // 2. Carrega na Scene via SceneSerializer
    Scene scene;
    SceneLoadResult lr = SceneSerializer::Load(scene, types, it->path());
    if (!lr.ok) {
      rep.errors.push_back(rel + ": " + lr.error);
      continue;
    }
    for (const auto &w : lr.warnings)
      rep.warnings.push_back(rel + ": " + w);

    // 3. Verifica GUIDs quebrados em todos os componentes
    scene.ForEachEntity([&](Entity e) {
      const std::string ename = scene.Name(e);
      for (size_t tiIdx = 0; tiIdx < types.Count(); ++tiIdx) {
        const TypeInfo &ti = types.At(tiIdx);
        const void *data = ti.getConst(scene, e);
        if (!data)
          continue;
        for (const PropInfo &p : ti.props) {
          if (p.type != PropType::Asset)
            continue;
          const AssetGuid g = p.As<AssetGuid>(data);
          if (!g.IsValid())
            continue;
          const auto *entry = db.Find(g);
          if (!entry || !fs::exists(assetsRoot / entry->relPath, ec)) {
            rep.errors.push_back(rel + " [" + ename + "]." + ti.name + "." +
                                 p.name + ": AssetGuid quebrado (" +
                                 g.ToString() + ")");
          }
        }
      }
    });

    // 4. Verifica ossos inexistentes em BoneAttachment
    scene.ForEach<BoneAttachment>([&](Entity e, const BoneAttachment &ba) {
      const std::string ename = scene.Name(e);
      if (!ba.targetEntity.IsValid() || !scene.IsAlive(ba.targetEntity)) {
        rep.errors.push_back(rel + " [" + ename +
                             "].BoneAttachment: targetEntity inválido");
        return;
      }
      if (ba.boneName.empty()) {
        rep.warnings.push_back(rel + " [" + ename +
                               "].BoneAttachment: boneName vazio");
        return;
      }
      AssetGuid targetModel{};
      if (const SkinnedMeshRenderer *smr =
              scene.Get<SkinnedMeshRenderer>(ba.targetEntity);
          smr && smr->model.IsValid()) {
        targetModel = smr->model;
      } else if (const MeshRenderer *mr =
                     scene.Get<MeshRenderer>(ba.targetEntity);
                 mr && mr->model.IsValid()) {
        targetModel = mr->model;
      }
      if (!targetModel.IsValid()) {
        rep.errors.push_back(
            rel + " [" + ename +
            "].BoneAttachment: targetEntity não possui modelo válido");
        return;
      }
      if (const auto *bones = getBonesForGuid(targetModel)) {
        if (!bones->empty() && bones->count(ba.boneName) == 0) {
          rep.errors.push_back(rel + " [" + ename +
                               "].BoneAttachment: osso inexistente '" +
                               ba.boneName + "' no modelo alvo");
        }
      }
    });
  }

  return rep;
}

// ------------------------------------------------------------------
// Servidor MCP leve (stdio JSON-RPC 2.0)

int RunMcpServer(const fs::path &projectDir, const TypeRegistry &types) {
  std::string line;
  while (std::getline(std::cin, line)) {
    if (line.empty())
      continue;
    nlohmann::json req = nlohmann::json::parse(line, nullptr, false);
    if (req.is_discarded() || !req.is_object())
      continue;

    const std::string method =
        req.contains("method") && req["method"].is_string()
            ? req["method"].get<std::string>()
            : "";
    if (!req.contains("id")) {
      // Notificação JSON-RPC (sem resposta)
      continue;
    }

    nlohmann::json resp;
    resp["jsonrpc"] = "2.0";
    resp["id"] = req["id"];

    if (method == "initialize") {
      resp["result"] = {
          {"protocolVersion", "2024-11-05"},
          {"capabilities", {{"tools", nlohmann::json::object()}}},
          {"serverInfo", {{"name", "arcane-cli-mcp"}, {"version", "1.0.0"}}},
      };
    } else if (method == "tools/list") {
      resp["result"] = {
          {"tools",
           nlohmann::json::array({
               {{"name", "inspect_scene"},
                {"description",
                 "Retorna resumo compacto da árvore de entidades, componentes e "
                 "assets de uma .scene"},
                {"inputSchema",
                 {{"type", "object"},
                  {"properties",
                   {{"scenePath",
                     {{"type", "string"},
                      {"description",
                       "Caminho da cena (relativo ao projeto ou absoluto)"}}}}},
                  {"required", nlohmann::json::array({"scenePath"})}}}},
               {{"name", "validate_project"},
                {"description",
                 "Valida todas as .scene e .prefab do projeto (GUIDs, "
                 "EntityRefs, ossos de BoneAttachment)"},
                {"inputSchema",
                 {{"type", "object"}, {"properties", nlohmann::json::object()}}}},
               {{"name", "get_scene_schema"},
                {"description",
                 "Retorna o JSON Schema gerado automaticamente do TypeRegistry "
                 "para .scene/.prefab"},
                {"inputSchema",
                 {{"type", "object"}, {"properties", nlohmann::json::object()}}}},
           })}};
    } else if (method == "tools/call") {
      const auto params = req.value("params", nlohmann::json::object());
      const std::string tool = params.value("name", "");
      const auto args = params.value("arguments", nlohmann::json::object());
      std::string textOut;
      bool isError = false;

      if (tool == "inspect_scene") {
        fs::path sp = args.value("scenePath", "");
        if (sp.is_relative())
          sp = projectDir / sp;
        const AssetDatabase db = AssetDatabase::Build(projectDir / "assets");
        std::string err;
        nlohmann::json info = BuildInspectSceneJson(sp, db, types, err);
        if (!err.empty()) {
          textOut = "Erro: " + err;
          isError = true;
        } else {
          textOut = FormatInspectCompactText(info);
        }
      } else if (tool == "validate_project") {
        ValidationReport rep = ValidateProject(projectDir, types);
        nlohmann::json rj = {{"filesChecked", rep.filesChecked},
                             {"ok", rep.errors.empty()},
                             {"errors", rep.errors},
                             {"warnings", rep.warnings}};
        textOut = rj.dump(2);
      } else if (tool == "get_scene_schema") {
        textOut = SceneSchemaGenerator::GenerateSceneSchema(types, 2);
      } else {
        textOut = "Tool desconhecida: " + tool;
        isError = true;
      }

      resp["result"] = {
          {"content", nlohmann::json::array(
                          {{{"type", "text"}, {"text", textOut}}})},
          {"isError", isError},
      };
    } else {
      resp["error"] = {{"code", -32601}, {"message", "Method not found"}};
    }

    std::cout << resp.dump() << "\n" << std::flush;
  }
  return 0;
}

void PrintUsage() {
  std::printf(
      "ArcaneEngine CLI & MCP Server\n"
      "Uso:\n"
      "  arcane_cli inspect_scene <cena.scene> [--project <dir>] [--json]\n"
      "  arcane_cli validate_project [--project <dir>] [--json]\n"
      "  arcane_cli schema [--out <arquivo.json>]\n"
      "  arcane_cli mcp [--project <dir>]\n");
}

} // namespace

int main(int argc, char **argv) {
  if (argc < 2) {
    PrintUsage();
    return 1;
  }

  TypeRegistry types;
  RegisterBuiltinComponents(types);

  const std::string cmd = argv[1];
  std::string projectArg;
  std::string outArg;
  bool asJson = false;
  std::vector<std::string> positional;

  for (int i = 2; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--project" && i + 1 < argc) {
      projectArg = argv[++i];
    } else if (a == "--out" && i + 1 < argc) {
      outArg = argv[++i];
    } else if (a == "--json") {
      asJson = true;
    } else {
      positional.push_back(a);
    }
  }

  const fs::path projectDir = ResolveProjectDir(projectArg);

  if (cmd == "schema") {
    const std::string schema = SceneSchemaGenerator::GenerateSceneSchema(types);
    if (!outArg.empty()) {
      if (!WriteFileAtomic(fs::path(outArg), schema)) {
        std::fprintf(stderr, "Erro ao escrever schema em %s\n", outArg.c_str());
        return 1;
      }
      std::printf("Schema salvo em %s\n", outArg.c_str());
    } else {
      std::printf("%s\n", schema.c_str());
    }
    return 0;
  }

  if (cmd == "inspect_scene") {
    if (positional.empty()) {
      std::fprintf(stderr, "Informe o caminho da .scene\n");
      return 1;
    }
    fs::path sp(positional[0]);
    if (sp.is_relative() && !fs::exists(sp))
      sp = projectDir / sp;

    const AssetDatabase db = AssetDatabase::Build(projectDir / "assets");
    std::string err;
    nlohmann::json info = BuildInspectSceneJson(sp, db, types, err);
    if (!err.empty()) {
      std::fprintf(stderr, "Erro: %s\n", err.c_str());
      return 1;
    }
    if (asJson) {
      std::printf("%s\n", info.dump(2).c_str());
    } else {
      std::printf("%s", FormatInspectCompactText(info).c_str());
    }
    return 0;
  }

  if (cmd == "validate_project") {
    const ValidationReport rep = ValidateProject(projectDir, types);
    if (asJson) {
      nlohmann::json j = {{"filesChecked", rep.filesChecked},
                          {"ok", rep.errors.empty()},
                          {"errors", rep.errors},
                          {"warnings", rep.warnings}};
      std::printf("%s\n", j.dump(2).c_str());
    } else {
      std::printf("Arquivos validados: %d | Erros: %zu | Avisos: %zu\n",
                  rep.filesChecked, rep.errors.size(), rep.warnings.size());
      for (const auto &w : rep.warnings)
        std::printf("  [AVISO] %s\n", w.c_str());
      for (const auto &e : rep.errors)
        std::printf("  [ERRO]  %s\n", e.c_str());
    }
    return rep.errors.empty() ? 0 : 1;
  }

  if (cmd == "mcp") {
    return RunMcpServer(projectDir, types);
  }

  PrintUsage();
  return 1;
}
