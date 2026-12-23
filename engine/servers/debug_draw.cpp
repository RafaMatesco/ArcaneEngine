#include "debug_draw.h"

namespace engine {

void DebugDraw::Line(const Vector3& a, const Vector3& b, Color color) {
    if (!enabled_ || lines_.size() >= kMaxPerKind) return;
    lines_.push_back({ a, b, color });
}

void DebugDraw::Box(const Vector3& center, const Vector3& size, Color color) {
    if (!enabled_ || boxes_.size() >= kMaxPerKind) return;
    boxes_.push_back({ center, size, color });
}

void DebugDraw::Sphere(const Vector3& center, float radius, Color color) {
    if (!enabled_ || spheres_.size() >= kMaxPerKind) return;
    spheres_.push_back({ center, radius, color });
}

void DebugDraw::Execute() const {
    for (const LineItem& l : lines_) DrawLine3D(l.a, l.b, l.color);
    for (const BoxItem& b : boxes_) DrawCubeWiresV(b.center, b.size, b.color);
    for (const SphereItem& s : spheres_) DrawSphereWires(s.center, s.radius, 8, 8, s.color);
}

void DebugDraw::Clear() {
    // clear() preserva a capacidade: sem realocação nos frames seguintes.
    lines_.clear();
    boxes_.clear();
    spheres_.clear();
}

} // namespace engine
