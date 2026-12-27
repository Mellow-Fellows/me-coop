// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "core/base/engine_table.hpp"

namespace mecoop::engine {

inline constexpr LevelRaw kLevelRaw{
    .stages = {0x2f4, 0x2f8, 0x2fc, 0x304, 0x31c, 0x308, 0x30c, 0x328, 0x32c},
    .worldGate = 0x35c,
    .blockLists = {0x39c, 0x3ac},
};

}
