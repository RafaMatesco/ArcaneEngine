#pragma once

#include "engine/scene/components.h"
#include "engine/servers/debug_draw.h"

#include "raylib.h"
#include "raymath.h"

namespace editor {

enum class GizmoMode : uint8_t { Translate, Rotate, Scale };

struct GizmoResult {
    bool hovered = false;
    bool active = false;
    bool changed = false;
    bool finished = false; // soltou o mouse após modificar (momento de gravar 1 entrada de Undo)
};

// Gizmo 3D leve e imediato desenhado via DebugDraw (sem dependência externa).
// Opera nos eixos do mundo centrados na origem da entidade e converte deltas para o espaço local do pai.
class Gizmo {
public:
    GizmoMode mode = GizmoMode::Translate;
    bool snapEnabled = false;
    float snapMove = 0.5f;
    float snapRotateDeg = 15.0f;
    float snapScale = 0.25f;

    bool IsActive() const { return activeAxis_ >= 0; }
    int HoveredAxis() const { return hoveredAxis_; }
    void Cancel() { activeAxis_ = -1; }

    // Calcula tamanho aparente constante em tela (~15% da distância da câmera).
    static float HandleScale(const Camera3D& cam, const Vector3& origin);

    GizmoResult Update(const Camera3D& cam, int vpW, int vpH, Vector2 mouseLocal, bool lmbPressed, bool lmbDown,
                       bool ctrlHeld, engine::Transform3D& localTransform, const Matrix& parentWorld);

    void Draw(engine::DebugDraw& dd, const Camera3D& cam, const Vector3& origin) const;

private:
    static Vector3 AxisDir(int axis);
    static float ClosestParamOnAxis(const Ray& ray, const Vector3& origin, const Vector3& axisDir);
    static bool RayPlanePoint(const Ray& ray, const Vector3& planeOrigin, const Vector3& planeNormal, Vector3& outHit);

    int hoveredAxis_ = -1;
    int activeAxis_ = -1;
    bool draggedChanged_ = false;

    Vector3 dragOrigin_{};
    float dragStartParam_ = 0.0f;
    Vector3 dragStartVec_{};
    engine::Transform3D startTransform_{};
};

} // namespace editor
