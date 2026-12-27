// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once
#include <cmath>
#include <cstdint>

namespace mecoop::placement {

struct Axes {
    float x[3], y[3], z[3];
};

inline Axes AxesOf(int32_t pitch, int32_t yaw, int32_t roll) {
    constexpr double kUnit = 3.14159265358979323846 * 2.0 / 65536.0;
    double const sp = std::sin(pitch * kUnit), cp = std::cos(pitch * kUnit);
    double const sy = std::sin(yaw * kUnit), cy = std::cos(yaw * kUnit);
    double const sr = std::sin(roll * kUnit), cr = std::cos(roll * kUnit);
    Axes a;
    a.x[0] = static_cast<float>(cp * cy), a.x[1] = static_cast<float>(cp * sy), a.x[2] = static_cast<float>(sp);
    a.y[0] = static_cast<float>(sr * sp * cy - cr * sy), a.y[1] = static_cast<float>(sr * sp * sy + cr * cy), a.y[2] = static_cast<float>(-sr * cp);
    a.z[0] = static_cast<float>(-(cr * sp * cy + sr * sy)), a.z[1] = static_cast<float>(cy * sr - cr * sp * sy), a.z[2] = static_cast<float>(cr * cp);
    return a;
}

inline void ToFrame(Axes const& a, float const world[3], float rel[3]) {
    rel[0] = world[0] * a.x[0] + world[1] * a.x[1] + world[2] * a.x[2];
    rel[1] = world[0] * a.y[0] + world[1] * a.y[1] + world[2] * a.y[2];
    rel[2] = world[0] * a.z[0] + world[1] * a.z[1] + world[2] * a.z[2];
}

inline void FromFrame(Axes const& a, float const rel[3], float world[3]) {
    for (int i = 0; i < 3; ++i) world[i] = rel[0] * a.x[i] + rel[1] * a.y[i] + rel[2] * a.z[i];
}

}
