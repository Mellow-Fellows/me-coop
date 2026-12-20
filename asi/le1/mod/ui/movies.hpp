// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <cstdint>

namespace ui {

extern unsigned char const kOverlay[];
extern size_t const kOverlaySize;

struct DrawOp {
    uint8_t kind;
    float x, y, cx, cy;
};
struct DrawShape {
    uint32_t rgb;
    int mask;
    uint32_t first, count;
};
extern DrawOp const kMarkOps[];
extern size_t const kMarkOpCount;
extern DrawShape const kMarkShapes[];
extern size_t const kMarkShapeCount;
constexpr float kMarkFrame = 1254;

}
