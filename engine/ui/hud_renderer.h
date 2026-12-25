#pragma once

#include "../scene/components.h"

namespace engine {

// Renderizador de UI In-Game (HUD) baseado em primitivas 2D do raylib.
// 100% independente do ImGui do Editor — funciona tanto dentro do Viewport do
// Editor quanto em builds standalone (arcane_player).
class HudRenderer {
public:
  // Deve ser chamado em modo 2D (após EndMode3D, dentro do render target ou
  // framebuffer da janela).
  static void Render(const Scene &scene, int viewportWidth, int viewportHeight);

  // Retorna true se a entidade (e qualquer ancestral UICanvas) estiver ativa.
  static bool IsEntityCanvasEnabled(const Scene &scene, Entity e);
};

} // namespace engine
