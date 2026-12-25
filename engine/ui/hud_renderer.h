#pragma once

#include "../scene/components.h"

namespace engine {

enum class UIAnchor : int {
  TopLeft = 0,
  TopCenter = 1,
  TopRight = 2,
  CenterLeft = 3,
  Center = 4,
  CenterRight = 5,
  BottomLeft = 6,
  BottomCenter = 7,
  BottomRight = 8
};

// Renderizador de UI In-Game (HUD) baseado em primitivas 2D do raylib.
// 100% independente do ImGui do Editor — funciona tanto dentro do Viewport do
// Editor quanto em jogos standalone.
class HudRenderer {
public:
  static void Render(const Scene &scene, int viewportWidth, int viewportHeight);
  static bool IsEntityCanvasEnabled(const Scene &scene, Entity e);

  // Calcula retângulo ancorado responsivo (testável headless).
  static Rectangle ResolveAnchoredRect(UIAnchor anchor, float offsetX,
                                       float offsetY, float width, float height,
                                       int vpW, int vpH);

  // Projeta uma posição 3D do mundo para coordenadas 2D de tela.
  // Retorna false se o ponto estiver atrás da câmera.
  static bool ProjectWorldToScreen(Vector3 worldPos, const Camera3D &cam,
                                   int vpW, int vpH, Vector2 &outScreen);

  // Helpers imediatos 2D para telas de jogo (Inventário, Grimório, HUD).
  static void DrawPanel(Rectangle rec, Color bg, Color border,
                        float borderThickness = 1.0f);
  static void DrawBar(Rectangle rec, float ratio01, Color fill, Color bg,
                      Color border);
  static bool DrawButton(Rectangle rec, const char *label, int fontSize,
                         Color bg, Color hoverBg, Color border, Color textCol,
                         Vector2 mousePos, bool mousePressed);
};

} // namespace engine
