#pragma once

#include <algorithm>
#include <cmath>

// The curve that many controls of Stacker use (measured, see stacker-messung/MESSPLAN.md):
//   S(u, k) = (e^(k u) - 1) / (e^k - 1),   S(u, 0) = u,   u in 0..1
// This header has no JUCE dependency.
namespace ds
{
inline double expShape (double u, double k) noexcept
{
    u = std::clamp (u, 0.0, 1.0);
    if (std::abs (k) < 1.0e-9)
        return u;
    return std::expm1 (k * u) / std::expm1 (k);
}

inline float expShape (float u, float k) noexcept { return (float) expShape ((double) u, (double) k); }
} // namespace ds
