#pragma once

#include "raylib.h"

#include <cstddef>
#include <vector>

namespace engine {

// DebugDraw: primitivas wireframe 3D em modo imediato, válidas por UM frame.
// Fluxo: o jogo/editor submete durante Update/Render -> RenderingServer::ExecuteScenePasses desenha e limpa.
// Desabilitado por padrão: Submit vira no-op (custo de um branch). Limite fixo evita crescimento ilimitado.
class DebugDraw {
public:
    static constexpr size_t kMaxPerKind = 16384;

    void SetEnabled(bool enabled) { enabled_ = enabled; if (!enabled) Clear(); }
    bool IsEnabled() const { return enabled_; }

    void Line(const Vector3& a, const Vector3& b, Color color);
    void Box(const Vector3& center, const Vector3& size, Color color);
    void Sphere(const Vector3& center, float radius, Color color);

    // Deve ser chamado dentro de BeginMode3D/EndMode3D. Não limpa as filas.
    void Execute() const;
    void Clear();

    size_t PrimitiveCount() const { return lines_.size() + boxes_.size() + spheres_.size(); }

private:
    struct LineItem   { Vector3 a, b; Color color; };
    struct BoxItem    { Vector3 center, size; Color color; };
    struct SphereItem { Vector3 center; float radius; Color color; };

    std::vector<LineItem> lines_;
    std::vector<BoxItem> boxes_;
    std::vector<SphereItem> spheres_;
    bool enabled_ = false;
};

} // namespace engine
