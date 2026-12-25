#include "scene_schema.h"

#include <nlohmann/json.hpp>

namespace engine {

namespace {

nlohmann::json PropToSchema(const PropInfo &p) {
  nlohmann::json s = nlohmann::json::object();
  switch (p.type) {
  case PropType::Bool:
    s["type"] = "boolean";
    break;
  case PropType::Int:
    s["type"] = "integer";
    if (p.min != p.max) {
      s["minimum"] = static_cast<int>(p.min);
      s["maximum"] = static_cast<int>(p.max);
    }
    break;
  case PropType::Float:
    s["type"] = "number";
    if (p.min != p.max) {
      s["minimum"] = p.min;
      s["maximum"] = p.max;
    }
    break;
  case PropType::Vec3:
    s["type"] = "array";
    s["items"] = {{"type", "number"}};
    s["minItems"] = 3;
    s["maxItems"] = 3;
    break;
  case PropType::Color:
    s["type"] = "array";
    s["items"] = {{"type", "integer"}, {"minimum", 0}, {"maximum", 255}};
    s["minItems"] = 4;
    s["maxItems"] = 4;
    break;
  case PropType::String:
    s["type"] = "string";
    break;
  case PropType::Asset:
    s["type"] = "string";
    s["pattern"] = "^(|[0-9a-fA-F]{16})$";
    s["description"] = "AssetGuid em hexadecimal de 16 dígitos (ou vazio)";
    break;
  case PropType::EntityRef:
    s["type"] = "integer";
    s["minimum"] = -1;
    s["description"] =
        "Índice da entidade no array 'entities' (-1 = nenhuma referência)";
    break;
  }
  return s;
}

} // namespace

std::string SceneSchemaGenerator::GenerateSceneSchema(const TypeRegistry &reg,
                                                      int indent) {
  nlohmann::json compDefs = nlohmann::json::object();
  nlohmann::json compProps = nlohmann::json::object();

  for (size_t i = 0; i < reg.Count(); ++i) {
    const TypeInfo &ti = reg.At(i);
    nlohmann::json props = nlohmann::json::object();
    for (const PropInfo &p : ti.props) {
      props[p.name] = PropToSchema(p);
    }
    compDefs[ti.name] = {
        {"type", "object"},
        {"properties", std::move(props)},
        {"additionalProperties", false},
    };
    compProps[ti.name] = {{"$ref", "#/$defs/" + ti.name}};
  }

  nlohmann::json entitySchema = {
      {"type", "object"},
      {"required", nlohmann::json::array({"name", "components"})},
      {"properties",
       {
           {"name", {{"type", "string"}}},
           {"parent",
            {{"type", "integer"},
             {"minimum", 0},
             {"description", "Índice da entidade pai em 'entities'"}}},
           {"components",
            {{"type", "object"},
             {"properties", std::move(compProps)},
             {"additionalProperties", false}}},
       }},
      {"additionalProperties", false},
  };

  nlohmann::json root = {
      {"$schema", "https://json-schema.org/draft/2020-12/schema"},
      {"title", "ArcaneEngine Scene / Prefab Schema"},
      {"type", "object"},
      {"required", nlohmann::json::array({"version", "entities"})},
      {"properties",
       {
           {"version", {{"type", "integer"}, {"const", 1}}},
           {"entities", {{"type", "array"}, {"items", std::move(entitySchema)}}},
       }},
      {"additionalProperties", false},
      {"$defs", std::move(compDefs)},
  };

  return root.dump(indent);
}

} // namespace engine
