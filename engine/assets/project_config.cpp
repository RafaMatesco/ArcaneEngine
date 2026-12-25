#include "project_config.h"

#include "../platform/file_io.h"

#include <nlohmann/json.hpp>

namespace engine {

bool ProjectConfig::Save(const std::filesystem::path &path) const {
  nlohmann::json j;
  j["name"] = name;
  j["initialScene"] = initialScene;
  j["window"] = {
      {"width", windowWidth},
      {"height", windowHeight},
      {"title", windowTitle},
      {"fullscreen", fullscreen},
  };
  j["collisionLayersPath"] = collisionLayersPath;
  nlohmann::json bindings = nlohmann::json::object();
  for (const auto &[action, key] : inputBindings) {
    bindings[action] = key;
  }
  j["inputBindings"] = std::move(bindings);
  return WriteFileAtomic(path, j.dump(2));
}

bool ProjectConfig::Load(const std::filesystem::path &path) {
  std::string text;
  if (!ReadFileToString(path, text))
    return false;
  nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
  if (j.is_discarded() || !j.is_object())
    return false;

  if (auto it = j.find("name"); it != j.end() && it->is_string())
    name = it->get<std::string>();
  if (auto it = j.find("initialScene"); it != j.end() && it->is_string())
    initialScene = it->get<std::string>();
  if (auto it = j.find("collisionLayersPath"); it != j.end() && it->is_string())
    collisionLayersPath = it->get<std::string>();

  if (auto wit = j.find("window"); wit != j.end() && wit->is_object()) {
    if (auto it = wit->find("width"); it != wit->end() && it->is_number_integer())
      windowWidth = it->get<int>();
    if (auto it = wit->find("height"); it != wit->end() && it->is_number_integer())
      windowHeight = it->get<int>();
    if (auto it = wit->find("title"); it != wit->end() && it->is_string())
      windowTitle = it->get<std::string>();
    if (auto it = wit->find("fullscreen"); it != wit->end() && it->is_boolean())
      fullscreen = it->get<bool>();
  }

  if (auto bit = j.find("inputBindings"); bit != j.end() && bit->is_object()) {
    inputBindings.clear();
    for (auto it = bit->begin(); it != bit->end(); ++it) {
      if (it.value().is_string()) {
        inputBindings[it.key()] = it.value().get<std::string>();
      }
    }
  }
  return true;
}

} // namespace engine
