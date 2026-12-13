#pragma once

#include <cstdint>
#include <cfloat>
#include <glm/glm.hpp>
#include <array>
#include <span>

namespace Hominem {

/// Linearly interpolates between a and b by t (0=a, 1=b).
/// Works with float, glm::vec2/3/4, or any type supporting + and scalar *.
template<typename T>
inline T Lerp(const T& a, const T& b, float t)
{
    return a + (b - a) * t;
}

/// How far elapsed is through duration, as a fraction clamped to [0,1].
/// duration <= 0 is treated as "already complete" (returns 1), matching a disabled timer.
inline float TimeProgress(float elapsed, float duration)
{
    if (duration <= 0.f) return 1.f;
    return glm::clamp(elapsed / duration, 0.f, 1.f);
}

/// PCG-style integer hash. Use to derive deterministic pseudo-random values
/// (e.g. per-instance shader seeds) from an index.
static inline uint32_t PCG_Hash(int32_t input)
{
    uint32_t seed = (uint32_t)input * 135193u + 812921u;
    seed = (seed ^ (seed >> 16)) * 0x45d9f3bu;
    return (seed ^ (seed >> 16)) * 0x45d9f3bu;
}

/// Transforms a local-space AABB by a matrix and returns the enclosing world-space AABB
/// (re-fit to the 8 transformed corners -- conservative, still axis-aligned).
inline void TransformAABB(const glm::vec3& localMin, const glm::vec3& localMax,
                           const glm::mat4& transform, glm::vec3& outMin, glm::vec3& outMax)
{
    outMin = glm::vec3( FLT_MAX);
    outMax = glm::vec3(-FLT_MAX);
    for (int i = 0; i < 8; i++)
    {
        const glm::vec3 corner(
            (i & 1) ? localMax.x : localMin.x,
            (i & 2) ? localMax.y : localMin.y,
            (i & 4) ? localMax.z : localMin.z);
        const glm::vec3 worldCorner = glm::vec3(transform * glm::vec4(corner, 1.f));
        outMin = glm::min(outMin, worldCorner);
        outMax = glm::max(outMax, worldCorner);
    }
}

/// Undoes glm::perspective (right handed, -1..1 depth) so callers don't have to pass near / far
inline void ExtractNearFar(const glm::mat4& proj, float& zNear, float& zFar)
{
    zNear = proj[3][2] / (proj[2][2] - 1.f);
    zFar  = proj[3][2] / (proj[2][2] + 1.f);
}

/// World-space corners of a view volume: [0..3] on the near plane, [4..7] on the far plane
/// farFraction < 1 pulls the far corners in along their rays, e.g. to cut the camera frustum
/// off at a shadow distance; positions on each ray are linear in view depth, so it's a lerp
inline std::array<glm::vec3, 8> FrustumCorners(const glm::mat4& invViewProj, float farFraction = 1.f)
{
    std::array<glm::vec3, 8> corners;
    for (int i = 0; i < 4; i++)
    {
        const glm::vec2 xy((i & 1) ? 1.f : -1.f, (i & 2) ? 1.f : -1.f);
        const glm::vec4 n = invViewProj * glm::vec4(xy, -1.f, 1.f);
        const glm::vec4 f = invViewProj * glm::vec4(xy,  1.f, 1.f);
        corners[i]     = glm::vec3(n) / n.w;
        corners[i + 4] = Lerp(corners[i], glm::vec3(f) / f.w, farFraction);
    }
    return corners;
}

/// Sphere centred on the points' average that contains all of them. Not the smallest possible
/// sphere, but stable: the same points always give the same result
inline void BoundingSphere(std::span<const glm::vec3> points, glm::vec3& center, float& radius)
{
    center = glm::vec3(0.f);
    for (const auto& p : points) center += p;
    center /= (float)points.size();

    radius = 0.f;
    for (const auto& p : points) radius = glm::max(radius, glm::length(p - center));
}

} // namespace Hominem
