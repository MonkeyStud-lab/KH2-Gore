#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace kh2gore::ground_blood {
// Calling convention of the ground query used by trap_bg_ground_pos (1/141).
// KH2 uses Y-down positions. Both vector arguments require 16-byte alignment.
using Trace = bool (*)(const float*, float*, float, float, int);
struct Surface {
    float x, y, z, dx, dz;
};

inline bool Height(Trace trace, float x, float y, float z, float depth, float& floor) {
    alignas(16) float from[4]{x, y, z, 1.f}, hit[4]{};
    if (!trace || !trace(from, hit, depth, 0.f, 4)) return false;
    if (!std::isfinite(hit[0]) || !std::isfinite(hit[1]) || !std::isfinite(hit[2]) ||
        std::fabs(hit[0] - x) > 1.f || std::fabs(hit[2] - z) > 1.f ||
        hit[1] < y - 1.f || hit[1] > y + depth + 1.f) return false;
    floor = hit[1];
    return true;
}

// Sample around the footprint as well as its center. A missing side or a
// discontinuity (ledge, stairs, wall) is a poor surface for a single flat mark.
inline bool FindSurface(Trace trace, float x, float y, float z, float radius, Surface& surface) {
    float center, left, right, front, back;
    if (!Height(trace, x, y - 20.f, z, 820.f, center)) return false;
    const float top = center - radius - 4.f, depth = 2.f * radius + 8.f;
    if (!Height(trace, x - radius, top, z, depth, left) ||
        !Height(trace, x + radius, top, z, depth, right) ||
        !Height(trace, x, top, z - radius, depth, front) ||
        !Height(trace, x, top, z + radius, depth, back)) return false;
    const float dx = (right - left) / (2.f * radius), dz = (back - front) / (2.f * radius);
    if (dx * dx + dz * dz > 1.f || std::fabs((left + right) * .5f - center) > 2.f ||
        std::fabs((front + back) * .5f - center) > 2.f) return false;
    surface = {x, center, z, dx, dz};
    return true;
}

constexpr unsigned LifeMs = 60000, FadeMs = 2000;
inline float Opacity(std::uint64_t age) {
    if (age >= LifeMs) return 0.f;
    return std::min(1.f, static_cast<float>(LifeMs - age) / FadeMs);
}
} // namespace kh2gore::ground_blood
