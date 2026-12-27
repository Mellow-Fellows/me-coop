// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "core/base/engine_table.hpp"

namespace mecoop::engine {

inline constexpr Conversation kConversation{
    .update = {0x2e0, 0x131ef20, 0xc87830},
    .start = {0x2d0, 0x131ef20, 0xc86b00},
    .interrupt = {0x9f0, 0x12969b0, 0xb60460},
    .skipNode = {0x300, 0x131ef20, 0xc86930},
    .nodeSkip = 0xc7b320,
    .flags = 0x2c0,
};

}
