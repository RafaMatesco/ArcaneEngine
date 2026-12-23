#include "scene_serializer.h"

#include "../platform/file_io.h"

#include <nlohmann/json.hpp>

#include <unordered_map>

namespace engine {

using json = nlohmann::json;

namespace {

json WriteProp(const PropInfo& p, const void* base) {
    switch (p.type) {
        case PropType::Bool:   return p.As<bool>(base);
        case PropType::Int:    return p.As<int>(base);
        case PropType::Float:  return p.As<float>(base);
        case PropType::Vec3: {
            const Vector3& v = p.As<Vector3>(base);
            return json::array({ v.x, v.y, v.z });
        }
        case PropType::Color: {
            const ::Color& c = p.As<::Color>(base);
            return json::array({ c.r, c.g, c.b, c.a });
        }
        case PropType::String: return p.As<std::string>(base);
        case PropType::Asset:  return p.As<AssetGuid>(base).ToString();
    }
    return nullptr;
}

bool ReadFloat3(const json& j, Vector3& out) {
    if (!j.is_array() || j.size() != 3) return false;
    for (const auto& v : j) {
        if (!v.is_number()) return false;
    }
    out = Vector3{ j[0].get<float>(), j[1].get<float>(), j[2].get<float>() };
    return true;
}

bool ReadColor(const json& j, ::Color& out) {
    if (!j.is_array() || j.size() != 4) return false;
    unsigned char c[4];
    for (size_t i = 0; i < 4; ++i) {
        if (!j[i].is_number_integer()) return false;
        const int v = j[i].get<int>();
        if (v < 0 || v > 255) return false;
        c[i] = static_cast<unsigned char>(v);
    }
    out = ::Color{ c[0], c[1], c[2], c[3] };
    return true;
}

// Retorna false se o tipo JSON não corresponde ao tipo da propriedade (o valor atual é preservado).
bool ReadProp(const PropInfo& p, void* base, const json& j) {
    switch (p.type) {
        case PropType::Bool:
            if (!j.is_boolean()) return false;
            p.As<bool>(base) = j.get<bool>();
            return true;
        case PropType::Int:
            if (!j.is_number_integer()) return false;
            p.As<int>(base) = j.get<int>();
            return true;
        case PropType::Float:
            if (!j.is_number()) return false;
            p.As<float>(base) = j.get<float>();
            return true;
        case PropType::Vec3: {
            Vector3 v;
            if (!ReadFloat3(j, v)) return false;
            p.As<Vector3>(base) = v;
            return true;
        }
        case PropType::Color: {
            ::Color c;
            if (!ReadColor(j, c)) return false;
            p.As<::Color>(base) = c;
            return true;
        }
        case PropType::String:
            if (!j.is_string()) return false;
            p.As<std::string>(base) = j.get<std::string>();
            return true;
        case PropType::Asset: {
            AssetGuid g;
            if (!j.is_string() || !AssetGuid::FromString(j.get<std::string>(), g)) return false;
            p.As<AssetGuid>(base) = g;
            return true;
        }
    }
    return false;
}

SceneLoadResult Fail(std::string msg) {
    SceneLoadResult r;
    r.error = std::move(msg);
    return r;
}

} // namespace

std::string SceneSerializer::ToJson(const Scene& scene, const TypeRegistry& reg, int indent) {
    json root;
    root["version"] = kVersion;
    json entities = json::array();

    // Mapeia Entity.index -> ordinal na lista serializada para persistir referências de pai de forma estável.
    std::vector<Entity> ordered;
    std::unordered_map<uint32_t, int> ordinalBySlot;
    scene.ForEachEntity([&](Entity e) {
        ordinalBySlot[e.index] = static_cast<int>(ordered.size());
        ordered.push_back(e);
    });

    for (Entity e : ordered) {
        json je;
        je["name"] = scene.Name(e);
        const Entity p = scene.Parent(e);
        if (p.IsValid()) {
            auto it = ordinalBySlot.find(p.index);
            if (it != ordinalBySlot.end()) je["parent"] = it->second;
        }
        json comps = json::object();
        for (size_t t = 0; t < reg.Count(); ++t) {
            const TypeInfo& ti = reg.At(t);
            const void* data = ti.getConst(scene, e);
            if (!data) continue;
            json jc = json::object();
            for (const PropInfo& p : ti.props) {
                jc[p.name] = WriteProp(p, data);
            }
            comps[ti.name] = std::move(jc);
        }
        je["components"] = std::move(comps);
        entities.push_back(std::move(je));
    }

    root["entities"] = std::move(entities);
    return root.dump(indent);
}

SceneLoadResult SceneSerializer::FromJson(Scene& scene, const TypeRegistry& reg, std::string_view text) {
    json root = json::parse(text.begin(), text.end(), nullptr, false);
    if (root.is_discarded()) return Fail("JSON malformado");
    if (!root.is_object()) return Fail("raiz do arquivo de cena não é um objeto");

    auto vit = root.find("version");
    if (vit == root.end() || !vit->is_number_integer()) return Fail("campo 'version' ausente");
    if (vit->get<int>() > kVersion) return Fail("cena criada por uma versão mais nova da engine");

    auto eit = root.find("entities");
    if (eit == root.end() || !eit->is_array()) return Fail("campo 'entities' ausente ou inválido");

    // Validação estrutural completa ANTES de modificar a cena (carregamento transacional).
    for (const auto& je : *eit) {
        if (!je.is_object()) return Fail("entidade não é um objeto");
        auto n = je.find("name");
        if (n != je.end() && !n->is_string()) return Fail("'name' de entidade não é string");
        auto p = je.find("parent");
        if (p != je.end() && !p->is_number_integer()) return Fail("'parent' de entidade não é inteiro");
        auto c = je.find("components");
        if (c != je.end() && !c->is_object()) return Fail("'components' não é um objeto");
        if (c != je.end()) {
            for (const auto& [cname, cval] : c->items()) {
                if (!cval.is_object()) return Fail("componente '" + cname + "' não é um objeto");
            }
        }
    }

    SceneLoadResult result;
    scene.Clear();

    std::vector<Entity> created;
    created.reserve(eit->size());
    std::vector<int> parents;
    parents.reserve(eit->size());

    for (const auto& je : *eit) {
        auto n = je.find("name");
        Entity e = scene.Create(n != je.end() ? n->get<std::string>() : std::string{});
        created.push_back(e);
        auto pit = je.find("parent");
        parents.push_back(pit != je.end() ? pit->get<int>() : -1);
        ++result.entities;

        auto cit = je.find("components");
        if (cit == je.end()) continue;
        for (const auto& [cname, cval] : cit->items()) {
            const TypeInfo* ti = reg.Find(cname);
            if (!ti) {
                result.warnings.push_back("componente desconhecido ignorado: " + cname);
                continue;
            }
            void* data = ti->add(scene, e);
            for (const auto& [pname, pval] : cval.items()) {
                const PropInfo* prop = nullptr;
                for (const PropInfo& p : ti->props) {
                    if (p.name == pname) { prop = &p; break; }
                }
                if (!prop) {
                    result.warnings.push_back("propriedade desconhecida ignorada: " + cname + "." + pname);
                } else if (!ReadProp(*prop, data, pval)) {
                    result.warnings.push_back("valor inválido ignorado: " + cname + "." + pname);
                }
            }
        }
    }

    for (size_t i = 0; i < created.size(); ++i) {
        const int pi = parents[i];
        if (pi < 0) continue;
        if (static_cast<size_t>(pi) >= created.size() || !scene.SetParent(created[i], created[static_cast<size_t>(pi)])) {
            result.warnings.push_back("referência de pai inválida ignorada na entidade #" + std::to_string(i));
        }
    }

    result.ok = true;
    return result;
}

bool SceneSerializer::Save(const Scene& scene, const TypeRegistry& reg, const std::filesystem::path& path,
                           std::string* error) {
    return WriteFileAtomic(path, ToJson(scene, reg), error);
}

SceneLoadResult SceneSerializer::Load(Scene& scene, const TypeRegistry& reg, const std::filesystem::path& path) {
    std::string text;
    if (!ReadFileToString(path, text)) return Fail("não foi possível ler o arquivo: " + path.string());
    return FromJson(scene, reg, text);
}

} // namespace engine
