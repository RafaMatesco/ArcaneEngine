#pragma once

#include "raylib.h"
#include "raymath.h"
#include <cmath>

namespace engine::physics {

inline bool OverlapsXZ(const BoundingBox& a, const BoundingBox& b) {
    return (a.min.x < b.max.x && a.max.x > b.min.x) &&
           (a.min.z < b.max.z && a.max.z > b.min.z);
}

inline bool OverlapsY(const BoundingBox& a, const BoundingBox& b) {
    return (a.min.y < b.max.y && a.max.y > b.min.y);
}

inline bool OverlapsAABB(const BoundingBox& a, const BoundingBox& b) {
    return OverlapsXZ(a, b) && OverlapsY(a, b);
}

inline BoundingBox MakeBoundsFromCenterSize(const Vector3& center, const Vector3& size) {
    const Vector3 half = Vector3Scale(size, 0.5f);
    return BoundingBox{
        Vector3Subtract(center, half),
        Vector3Add(center, half)
    };
}

inline BoundingBox MakeActorBounds(const Vector3& footPos, float radius, float height) {
    return BoundingBox{
        { footPos.x - radius, footPos.y,          footPos.z - radius },
        { footPos.x + radius, footPos.y + height, footPos.z + radius }
    };
}

// Interseção exata entre esfera (projétil) e cilindro vertical alinhado em Y (pé até cabeça de atores).
inline bool OverlapsVerticalCylinderSphere(const Vector3& cylBasePos, float cylRadius, float cylHeight,
                                           const Vector3& sphereCenter, float sphereRadius, float extraPad = 0.0f) {
    const bool insideY = (sphereCenter.y >= cylBasePos.y - sphereRadius) &&
                         (sphereCenter.y <= cylBasePos.y + cylHeight + sphereRadius);
    if (!insideY) return false;
    const float dx = sphereCenter.x - cylBasePos.x;
    const float dz = sphereCenter.z - cylBasePos.z;
    const float rSum = cylRadius + sphereRadius + extraPad;
    return (dx * dx + dz * dz) <= (rSum * rSum);
}

} // namespace engine::physics
