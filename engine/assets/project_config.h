#pragma once

#include <filesystem>
#include <string>
#include <unordered_map>

namespace engine {

// Manifesto de projeto (project.json) usado pelo runtime standalone
// (arcane_player) e pela CLI (arcane_cli).
struct ProjectConfig {
  std::string name = "ArcaneGame";
  std::string initialScene = "scenes/debug.scene";
  int windowWidth = 1280;
  int windowHeight = 720;
  std::string windowTitle = "Arcane Player";
  bool fullscreen = false;
  std::string collisionLayersPath = ".arcane/physics_layers.json";
  std::unordered_map<std::string, std::string> inputBindings{
      {"move_forward", "W"},
      {"move_backward", "S"},
      {"move_left", "A"},
      {"move_right", "D"},
      {"jump", "SPACE"},
      {"attack", "MOUSE_LEFT"},
  };

  bool Save(const std::filesystem::path &path) const;
  bool Load(const std::filesystem::path &path);
};

} // namespace engine
