// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>

namespace placerule {

struct Item {
    bool traced = true;
    uint32_t before = 0;
};
constexpr Item Of(bool hostsAlone, uint32_t count) { return {!hostsAlone, count}; }

enum class Fire : uint8_t {
    NotYet,
    Here,
    Ended,
};
constexpr Fire Judge(uint32_t before, uint32_t ours, bool placeEnds) {
    return before == ours ? Fire::Here : placeEnds ? Fire::Ended : Fire::NotYet;
}

}
