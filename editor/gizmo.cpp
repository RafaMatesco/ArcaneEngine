#include "gizmo.h"

#include <algorithm>
#include <cmath>

namespace editor {

namespace {

constexpr float kPi = 3.14159265358979323846f;

float SnapValue(float v, float step) {
    return (step > 1e-5f) ? std::round(v / step) * step : v;
}

// Distância mínima entre um raio (origin + t*dir, t>=0) e um segmento [a, b].
float RaySegmentDistance(const Ray& ray, const Vector3& a, const Vector3& b) {
    const Vector3 u = ray.direction;
    const Vector3 v = Vector3Subtract(b, a);
    const Vector3 w = Vector3Subtract(ray.position, a);
    const float uu = Vector3DotProduct(u, u);
    const float uv = Vector3DotProduct(u, v);
    const float vv = Vector3DotProduct(v, v);
    const float uw = Vector3DotProduct(u, w);
    const float vw = Vector3DotProduct(v, w);
    const float denom = uu * vv - uv * uv;

    float sN, sD = denom;
    float tN, tD = denom;
    if (denom < 1e-6f) {
        sN = 0.0f;
        sD = 1.0f;
        tN = vw;
        tD = vv;
    } else {
        sN = uv * vw - vv * uw;
        tN = uu * vw - uv * uw;
        if (sN < 0.0f) {
            sN = 0.0f;
            tN = vw;
            tD = vv;
        }
    }
    if (tN < 0.0f) {
        tN = 0.0f;
        sN = (-uw < 0.0f) ? 0.0f : -uw;
        sD = uu;
    } else if (tN > tD) {
        tN = tD;
        const float num = -uw + uv;
        sN = (num < 0.0f) ? 0.0f : num;
        sD = uu;
    }

    const float sc = (std::fabs(sN) < 1e-6f) ? 0.0f : (sN / sD);
    const float tc = (std::fabs(tN) < 1e-6f) ? 0.0f : (tN / tD);
    const Vector3 dP = Vector3Subtract(Vector3Add(w, Vector3Scale(u, sc)), Vector3Scale(v, tc));
    return Vector3Length(dP);
}

// Converte um vetor de deslocamento do espaço mundo para o espaço local do pai (parte linear inversa).
Vector3 WorldDeltaToParentLocal(const Vector3& worldDelta, const Matrix& parentWorld) {
    const Matrix inv = MatrixInvert(parentWorld);
    return Vector3{
        inv.m0 * worldDelta.x + inv.m4 * worldDelta.y + inv.m8 * worldDelta.z,
        inv.m1 * worldDelta.x + inv.m5 * worldDelta.y + inv.m9 * worldDelta.z,
        inv.m2 * worldDelta.x + inv.m6 * worldDelta.y + inv.m10 * worldDelta.z,
    };
}

} // namespace

Vector3 Gizmo::AxisDir(int axis) {
    if (axis == 0) return Vector3{ 1.0f, 0.0f, 0.0f };
    if (axis == 1) return Vector3{ 0.0f, 1.0f, 0.0f };
    return Vector3{ 0.0f, 0.0f, 1.0f };
}

float Gizmo::HandleScale(const Camera3D& cam, const Vector3& origin) {
    const float dist = Vector3Distance(cam.position, origin);
    return std::max(0.35f, dist * 0.16f);
}

float Gizmo::ClosestParamOnAxis(const Ray& ray, const Vector3& origin, const Vector3& axisDir) {
    const Vector3 u = ray.direction;
    const Vector3 v = axisDir;
    const Vector3 w = Vector3Subtract(ray.position, origin);
    const float a = Vector3DotProduct(u, u);
    const float b = Vector3DotProduct(u, v);
    const float c = Vector3DotProduct(v, v);
    const float d = Vector3DotProduct(u, w);
    const float e = Vector3DotProduct(v, w);
    const float denom = a * c - b * b;
    if (std::fabs(denom) < 1e-6f) return 0.0f;
    return (a * e - b * d) / denom;
}

bool Gizmo::RayPlanePoint(const Ray& ray, const Vector3& planeOrigin, const Vector3& planeNormal, Vector3& outHit) {
    const float denom = Vector3DotProduct(ray.direction, planeNormal);
    if (std::fabs(denom) < 1e-5f) return false;
    const float t = Vector3DotProduct(Vector3Subtract(planeOrigin, ray.position), planeNormal) / denom;
    if (t < 0.0f) return false;
    outHit = Vector3Add(ray.position, Vector3Scale(ray.direction, t));
    return true;
}

GizmoResult Gizmo::Update(const Camera3D& cam, int vpW, int vpH, Vector2 mouseLocal, bool lmbPressed, bool lmbDown,
                          bool ctrlHeld, engine::Transform3D& localTransform, const Matrix& parentWorld) {
    GizmoResult res;
    if (vpW < 16 || vpH < 16) return res;

    const Vector3 origin = Vector3Transform(localTransform.position, parentWorld);
    const float len = HandleScale(cam, origin);
    const Ray ray = GetScreenToWorldRayEx(mouseLocal, cam, vpW, vpH);
    const bool snap = snapEnabled || ctrlHeld;

    // 1. Detecção de hover quando não estamos arrastando
    if (activeAxis_ < 0) {
        hoveredAxis_ = -1;
        float bestDist = len * 0.16f;
        for (int axis = 0; axis < 3; ++axis) {
            const Vector3 dir = AxisDir(axis);
            float d = 1e9f;
            if (mode == GizmoMode::Rotate) {
                Vector3 hit;
                if (RayPlanePoint(ray, origin, dir, hit)) {
                    const float radial = Vector3Distance(hit, origin);
                    d = std::fabs(radial - len * 0.85f);
                }
            } else {
                d = RaySegmentDistance(ray, origin, Vector3Add(origin, Vector3Scale(dir, len)));
            }
            if (d < bestDist) {
                bestDist = d;
                hoveredAxis_ = axis;
            }
        }
        res.hovered = (hoveredAxis_ >= 0);

        if (lmbPressed && hoveredAxis_ >= 0) {
            activeAxis_ = hoveredAxis_;
            draggedChanged_ = false;
            dragOrigin_ = origin;
            startTransform_ = localTransform;
            const Vector3 dir = AxisDir(activeAxis_);
            if (mode == GizmoMode::Rotate) {
                Vector3 hit;
                if (RayPlanePoint(ray, origin, dir, hit)) {
                    dragStartVec_ = Vector3Normalize(Vector3Subtract(hit, origin));
                } else {
                    dragStartVec_ = AxisDir((activeAxis_ + 1) % 3);
                }
            } else {
                dragStartParam_ = ClosestParamOnAxis(ray, origin, dir);
            }
        }
    }

    // 2. Arraste ativo
    if (activeAxis_ >= 0) {
        res.hovered = true;
        res.active = true;

        if (!lmbDown) {
            res.finished = draggedChanged_;
            res.active = false;
            activeAxis_ = -1;
            draggedChanged_ = false;
            return res;
        }

        const Vector3 dir = AxisDir(activeAxis_);
        if (mode == GizmoMode::Translate) {
            const float cur = ClosestParamOnAxis(ray, dragOrigin_, dir);
            float delta = cur - dragStartParam_;
            if (snap) delta = SnapValue(delta, snapMove);
            const Vector3 localDelta = WorldDeltaToParentLocal(Vector3Scale(dir, delta), parentWorld);
            const Vector3 nextPos = Vector3Add(startTransform_.position, localDelta);
            if (Vector3DistanceSqr(nextPos, localTransform.position) > 1e-8f) {
                localTransform.position = nextPos;
                res.changed = true;
                draggedChanged_ = true;
            }
        } else if (mode == GizmoMode::Scale) {
            const float cur = ClosestParamOnAxis(ray, dragOrigin_, dir);
            float delta = cur - dragStartParam_;
            if (snap) delta = SnapValue(delta, snapScale);
            Vector3 nextScale = startTransform_.scale;
            if (activeAxis_ == 0) nextScale.x = std::max(0.01f, startTransform_.scale.x + delta);
            else if (activeAxis_ == 1) nextScale.y = std::max(0.01f, startTransform_.scale.y + delta);
            else nextScale.z = std::max(0.01f, startTransform_.scale.z + delta);
            if (Vector3DistanceSqr(nextScale, localTransform.scale) > 1e-8f) {
                localTransform.scale = nextScale;
                res.changed = true;
                draggedChanged_ = true;
            }
        } else if (mode == GizmoMode::Rotate) {
            Vector3 hit;
            if (RayPlanePoint(ray, dragOrigin_, dir, hit)) {
                const Vector3 curVec = Vector3Normalize(Vector3Subtract(hit, dragOrigin_));
                const float cosA = std::clamp(Vector3DotProduct(dragStartVec_, curVec), -1.0f, 1.0f);
                const Vector3 cross = Vector3CrossProduct(dragStartVec_, curVec);
                const float sinA = Vector3DotProduct(cross, dir);
                float deg = std::atan2(sinA, cosA) * RAD2DEG;
                if (snap) deg = SnapValue(deg, snapRotateDeg);
                Vector3 nextRot = startTransform_.rotationDeg;
                if (activeAxis_ == 0) nextRot.x = startTransform_.rotationDeg.x + deg;
                else if (activeAxis_ == 1) nextRot.y = startTransform_.rotationDeg.y + deg;
                else nextRot.z = startTransform_.rotationDeg.z + deg;
                if (Vector3DistanceSqr(nextRot, localTransform.rotationDeg) > 1e-6f) {
                    localTransform.rotationDeg = nextRot;
                    res.changed = true;
                    draggedChanged_ = true;
                }
            }
        }
    }

    return res;
}

void Gizmo::Draw(engine::DebugDraw& dd, const Camera3D& cam, const Vector3& origin) const {
    const float len = HandleScale(cam, origin);
    const Color baseColors[3] = {
        Color{ 235, 70, 70, 255 },   // X
        Color{ 85, 220, 95, 255 },   // Y
        Color{ 80, 145, 245, 255 },  // Z
    };
    const Color hi{ 255, 230, 70, 255 };

    for (int axis = 0; axis < 3; ++axis) {
        const bool lit = (activeAxis_ == axis) || (activeAxis_ < 0 && hoveredAxis_ == axis);
        const Color col = lit ? hi : baseColors[axis];
        const Vector3 dir = AxisDir(axis);

        if (mode == GizmoMode::Rotate) {
            const Vector3 u = AxisDir((axis + 1) % 3);
            const Vector3 v = AxisDir((axis + 2) % 3);
            const float r = len * 0.85f;
            constexpr int kSegs = 28;
            for (int i = 0; i < kSegs; ++i) {
                const float a0 = (2.0f * kPi * i) / kSegs;
                const float a1 = (2.0f * kPi * (i + 1)) / kSegs;
                const Vector3 p0 = Vector3Add(origin, Vector3Add(Vector3Scale(u, std::cos(a0) * r), Vector3Scale(v, std::sin(a0) * r)));
                const Vector3 p1 = Vector3Add(origin, Vector3Add(Vector3Scale(u, std::cos(a1) * r), Vector3Scale(v, std::sin(a1) * r)));
                dd.Line(p0, p1, col);
            }
        } else {
            const Vector3 tip = Vector3Add(origin, Vector3Scale(dir, len));
            dd.Line(origin, tip, col);
            const float cap = len * 0.12f;
            if (mode == GizmoMode::Translate) {
                const Vector3 u = AxisDir((axis + 1) % 3);
                const Vector3 v = AxisDir((axis + 2) % 3);
                const Vector3 back = Vector3Subtract(tip, Vector3Scale(dir, cap * 1.4f));
                dd.Line(tip, Vector3Add(back, Vector3Scale(u, cap * 0.6f)), col);
                dd.Line(tip, Vector3Subtract(back, Vector3Scale(u, cap * 0.6f)), col);
                dd.Line(tip, Vector3Add(back, Vector3Scale(v, cap * 0.6f)), col);
                dd.Line(tip, Vector3Subtract(back, Vector3Scale(v, cap * 0.6f)), col);
            } else {
                dd.Box(tip, Vector3{ cap, cap, cap }, col);
            }
        }
    }
}

} // namespace editor
