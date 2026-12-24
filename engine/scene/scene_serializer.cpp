#include "scene_serializer.h"

#include "../platform/file_io.h"
#include "components.h"

#include <nlohmann/json.hpp>

#include <unordered_map>

namespace engine {

using json = nlohmann::json;

namespace {

json WriteProp(const PropInfo &p, const void *base,
               const std::unordered_map<uint32_t, int> &ordinalBySlot) {
  switch (p.type) {
  case PropType::Bool:
    return p.As<bool>(base);
  case PropType::Int:
    return p.As<int>(base);
  case PropType::Float:
    return p.As<float>(base);
  case PropType::Vec3: {
    const Vector3 &v = p.As<Vector3>(base);
    return json::array({v.x, v.y, v.z});
  }
  case PropType::Color: {
    const ::Color &c = p.As<::Color>(base);
    return json::array({c.r, c.g, c.b, c.a});
  }
  case PropType::String:
    return p.As<std::string>(base);
  case PropType::Asset:
    return p.As<AssetGuid>(base).ToString();
  case PropType::EntityRef: {
    const Entity target = p.As<Entity>(base);
    if (!target.IsValid())
      return -1;
    auto it = ordinalBySlot.find(target.index);
    return (it != ordinalBySlot.end()) ? it->second : -1;
  }
  }
  return nullptr;
}

bool ReadFloat3(const json &j, Vector3 &out) {
  if (!j.is_array() || j.size() != 3)
    return false;
  for (const auto &v : j) {
    if (!v.is_number())
      return false;
  }
  out = Vector3{j[0].get<float>(), j[1].get<float>(), j[2].get<float>()};
  return true;
}

bool ReadColor(const json &j, ::Color &out) {
  if (!j.is_array() || j.size() != 4)
    return false;
  unsigned char c[4];
  for (size_t i = 0; i < 4; ++i) {
    if (!j[i].is_number_integer())
      return false;
    const int v = j[i].get<int>();
    if (v < 0 || v > 255)
      return false;
    c[i] = static_cast<unsigned char>(v);
  }
  out = ::Color{c[0], c[1], c[2], c[3]};
  return true;
}

// Retorna false se o tipo JSON não corresponde ao tipo da propriedade (o valor
// atual é preservado).
bool ReadProp(const PropInfo &p, void *base, const json &j) {
  switch (p.type) {
  case PropType::Bool:
    if (!j.is_boolean())
      return false;
    p.As<bool>(base) = j.get<bool>();
    return true;
  case PropType::Int:
    if (!j.is_number_integer())
      return false;
    p.As<int>(base) = j.get<int>();
    return true;
  case PropType::Float:
    if (!j.is_number())
      return false;
    p.As<float>(base) = j.get<float>();
    return true;
  case PropType::Vec3: {
    Vector3 v;
    if (!ReadFloat3(j, v))
      return false;
    p.As<Vector3>(base) = v;
    return true;
  }
  case PropType::Color: {
    ::Color c;
    if (!ReadColor(j, c))
      return false;
    p.As<::Color>(base) = c;
    return true;
  }
  case PropType::String:
    if (!j.is_string())
      return false;
    p.As<std::string>(base) = j.get<std::string>();
    return true;
  case PropType::Asset: {
    AssetGuid g;
    if (!j.is_string() || !AssetGuid::FromString(j.get<std::string>(), g))
      return false;
    p.As<AssetGuid>(base) = g;
    return true;
  }
  case PropType::EntityRef:
    // Resolvido em 2º passo após todas as entidades existirem.
    return false;
  }
  return false;
}

struct PendingEntityRef {
  Entity owner{};
  const TypeInfo *typeInfo = nullptr;
  const PropInfo *prop = nullptr;
  int targetOrdinal = -1;
};

// Validação estrutural completa ANTES de mutar a cena (garante carregamento
// transacional).
bool ValidateRootAndEntities(const json &root, std::string &outError) {
  if (root.is_discarded()) {
    outError = "JSON malformado";
    return false;
  }
  if (!root.is_object()) {
    outError = "raiz do arquivo não é um objeto";
    return false;
  }

  auto vit = root.find("version");
  if (vit == root.end() || !vit->is_number_integer()) {
    outError = "campo 'version' ausente";
    return false;
  }
  if (vit->get<int>() > SceneSerializer::kVersion) {
    outError = "arquivo criado por uma versão mais nova da engine";
    return false;
  }

  auto eit = root.find("entities");
  if (eit == root.end() || !eit->is_array()) {
    outError = "campo 'entities' ausente ou inválido";
    return false;
  }

  for (const auto &je : *eit) {
    if (!je.is_object()) {
      outError = "entidade não é um objeto";
      return false;
    }
    auto n = je.find("name");
    if (n != je.end() && !n->is_string()) {
      outError = "'name' de entidade não é string";
      return false;
    }
    auto p = je.find("parent");
    if (p != je.end() && !p->is_number_integer()) {
      outError = "'parent' de entidade não é inteiro";
      return false;
    }
    auto c = je.find("components");
    if (c != je.end() && !c->is_object()) {
      outError = "'components' não é um objeto";
      return false;
    }
    if (c != je.end()) {
      for (const auto &[cname, cval] : c->items()) {
        if (!cval.is_object()) {
          outError = "componente '" + cname + "' não é um objeto";
          return false;
        }
      }
    }
  }
  return true;
}

json SerializeEntityList(const Scene &scene, const TypeRegistry &reg,
                         const std::vector<Entity> &ordered,
                         bool stripRootPrefabLink) {
  std::unordered_map<uint32_t, int> ordinalBySlot;
  ordinalBySlot.reserve(ordered.size());
  for (size_t i = 0; i < ordered.size(); ++i) {
    ordinalBySlot[ordered[i].index] = static_cast<int>(i);
  }

  json entities = json::array();
  for (size_t idx = 0; idx < ordered.size(); ++idx) {
    const Entity e = ordered[idx];
    json je;
    je["name"] = scene.Name(e);
    const Entity p = scene.Parent(e);
    if (p.IsValid()) {
      auto it = ordinalBySlot.find(p.index);
      if (it != ordinalBySlot.end())
        je["parent"] = it->second;
    }
    json comps = json::object();
    for (size_t t = 0; t < reg.Count(); ++t) {
      const TypeInfo &ti = reg.At(t);
      if (stripRootPrefabLink && idx == 0 && ti.name == "PrefabInstance")
        continue;
      const void *data = ti.getConst(scene, e);
      if (!data)
        continue;
      json jc = json::object();
      for (const PropInfo &prop : ti.props) {
        jc[prop.name] = WriteProp(prop, data, ordinalBySlot);
      }
      comps[ti.name] = std::move(jc);
    }
    je["components"] = std::move(comps);
    entities.push_back(std::move(je));
  }
  return entities;
}

void DeserializeEntitiesIntoScene(Scene &scene, const TypeRegistry &reg,
                                  const json &entitiesArray,
                                  std::vector<Entity> &created,
                                  std::vector<std::string> &warnings) {
  created.clear();
  created.reserve(entitiesArray.size());
  std::vector<int> parents;
  parents.reserve(entitiesArray.size());
  std::vector<PendingEntityRef> pendingRefs;

  for (const auto &je : entitiesArray) {
    auto n = je.find("name");
    Entity e =
        scene.Create(n != je.end() ? n->get<std::string>() : std::string{});
    created.push_back(e);
    auto pit = je.find("parent");
    parents.push_back(pit != je.end() ? pit->get<int>() : -1);

    auto cit = je.find("components");
    if (cit == je.end())
      continue;
    for (const auto &[cname, cval] : cit->items()) {
      const TypeInfo *ti = reg.Find(cname);
      if (!ti) {
        warnings.push_back("componente desconhecido ignorado: " + cname);
        continue;
      }
      void *data = ti->add(scene, e);
      for (const auto &[pname, pval] : cval.items()) {
        const PropInfo *prop = nullptr;
        for (const PropInfo &p : ti->props) {
          if (p.name == pname) {
            prop = &p;
            break;
          }
        }
        if (!prop) {
          warnings.push_back("propriedade desconhecida ignorada: " + cname +
                             "." + pname);
        } else if (prop->type == PropType::EntityRef) {
          if (pval.is_null()) {
            prop->As<Entity>(data) = Entity{};
          } else if (pval.is_number_integer()) {
            const int ord = pval.get<int>();
            if (ord < 0)
              prop->As<Entity>(data) = Entity{};
            else
              pendingRefs.push_back(PendingEntityRef{e, ti, prop, ord});
          } else {
            warnings.push_back("valor inválido ignorado: " + cname + "." +
                               pname);
          }
        } else if (!ReadProp(*prop, data, pval)) {
          warnings.push_back("valor inválido ignorado: " + cname + "." + pname);
        }
      }
    }
  }

  for (size_t i = 0; i < created.size(); ++i) {
    const int pi = parents[i];
    if (pi < 0)
      continue;
    if (static_cast<size_t>(pi) >= created.size() ||
        !scene.SetParent(created[i], created[static_cast<size_t>(pi)])) {
      warnings.push_back("referência de pai inválida ignorada na entidade #" +
                         std::to_string(i));
    }
  }

  // 2º passo: resolve EntityRef usando ti->get() (nunca ponteiro antigo) após
  // todas as realocações de storage.
  for (const PendingEntityRef &ref : pendingRefs) {
    void *data = ref.typeInfo->get(scene, ref.owner);
    if (!data)
      continue;
    if (ref.targetOrdinal >= 0 &&
        static_cast<size_t>(ref.targetOrdinal) < created.size()) {
      ref.prop->As<Entity>(data) =
          created[static_cast<size_t>(ref.targetOrdinal)];
    } else {
      ref.prop->As<Entity>(data) = Entity{};
      warnings.push_back("referência de entidade fora do intervalo ignorada: " +
                         ref.typeInfo->name + "." + ref.prop->name);
    }
  }
}

void CollectSubtree(const Scene &scene, Entity root, std::vector<Entity> &out) {
  if (!scene.IsAlive(root))
    return;
  out.push_back(root);
  // BFS iterativa (sem risco de estouro de pilha em hierarquias profundas).
  for (size_t i = 0; i < out.size(); ++i) {
    scene.ForEachChild(out[i], [&](Entity c) { out.push_back(c); });
  }
}

SceneLoadResult FailScene(std::string msg) {
  SceneLoadResult r;
  r.error = std::move(msg);
  return r;
}

PrefabInstantiateResult FailPrefab(std::string msg) {
  PrefabInstantiateResult r;
  r.error = std::move(msg);
  return r;
}

} // namespace

std::string SceneSerializer::ToJson(const Scene &scene, const TypeRegistry &reg,
                                    int indent) {
  std::vector<Entity> ordered;
  scene.ForEachEntity([&](Entity e) { ordered.push_back(e); });

  json root;
  root["version"] = kVersion;
  root["entities"] = SerializeEntityList(scene, reg, ordered, false);
  return root.dump(indent);
}

SceneLoadResult SceneSerializer::FromJson(Scene &scene, const TypeRegistry &reg,
                                          std::string_view text) {
  json root = json::parse(text.begin(), text.end(), nullptr, false);
  std::string err;
  if (!ValidateRootAndEntities(root, err))
    return FailScene(std::move(err));

  SceneLoadResult result;
  scene.Clear();
  std::vector<Entity> created;
  DeserializeEntitiesIntoScene(scene, reg, root["entities"], created,
                               result.warnings);
  result.entities = created.size();
  result.ok = true;
  return result;
}

bool SceneSerializer::Save(const Scene &scene, const TypeRegistry &reg,
                           const std::filesystem::path &path,
                           std::string *error) {
  return WriteFileAtomic(path, ToJson(scene, reg), error);
}

SceneLoadResult SceneSerializer::Load(Scene &scene, const TypeRegistry &reg,
                                      const std::filesystem::path &path) {
  std::string text;
  if (!ReadFileToString(path, text))
    return FailScene("não foi possível ler o arquivo: " + path.string());
  return FromJson(scene, reg, text);
}

// ------------------------------------------------------------------ Prefabs

std::string SceneSerializer::ToPrefabJson(const Scene &scene,
                                          const TypeRegistry &reg,
                                          Entity rootEntity, int indent) {
  std::vector<Entity> subtree;
  CollectSubtree(scene, rootEntity, subtree);

  json root;
  root["version"] = kVersion;
  root["type"] = "prefab";
  root["entities"] = SerializeEntityList(scene, reg, subtree, true);
  return root.dump(indent);
}

PrefabInstantiateResult
SceneSerializer::InstantiatePrefabJson(Scene &scene, const TypeRegistry &reg,
                                       std::string_view text, Entity parent,
                                       AssetGuid prefabGuid) {
  json root = json::parse(text.begin(), text.end(), nullptr, false);
  std::string err;
  if (!ValidateRootAndEntities(root, err))
    return FailPrefab(std::move(err));
  if (root["entities"].empty())
    return FailPrefab("prefab vazio (sem entidades)");

  PrefabInstantiateResult result;
  std::vector<Entity> created;
  DeserializeEntitiesIntoScene(scene, reg, root["entities"], created,
                               result.warnings);

  if (!created.empty()) {
    result.root = created[0];
    if (parent.IsValid() && scene.IsAlive(parent)) {
      scene.SetParent(result.root, parent);
    }
    if (prefabGuid.IsValid()) {
      scene.Add<PrefabInstance>(result.root, PrefabInstance{prefabGuid});
    }
  }
  result.entities = created.size();
  result.ok = true;
  return result;
}

bool SceneSerializer::SavePrefab(const Scene &scene, const TypeRegistry &reg,
                                 Entity rootEntity,
                                 const std::filesystem::path &path,
                                 std::string *error) {
  if (!scene.IsAlive(rootEntity)) {
    if (error)
      *error = "entidade raiz inválida";
    return false;
  }
  return WriteFileAtomic(path, ToPrefabJson(scene, reg, rootEntity), error);
}

PrefabInstantiateResult
SceneSerializer::InstantiatePrefab(Scene &scene, const TypeRegistry &reg,
                                   const std::filesystem::path &path,
                                   Entity parent, AssetGuid prefabGuid) {
  std::string text;
  if (!ReadFileToString(path, text))
    return FailPrefab("não foi possível ler o prefab: " + path.string());
  return InstantiatePrefabJson(scene, reg, text, parent, prefabGuid);
}

} // namespace engine