// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstddef>
#include <cstdint>

namespace rec::clockrule {

enum class Flush : uint8_t {
    Items,
    Reader,
    Pass,
};

struct Due {
    bool time = false, dilation = false;
    bool Any() const { return time || dilation; }
};

struct Written {
    uint32_t time = 0, dilation = 0;
    bool timeKnown = false, dilationKnown = false;

    Due At(Flush flush, uint32_t timeNow, uint32_t dilationNow) {
        Due due;
        due.time = flush == Flush::Reader && (!timeKnown || timeNow != time);
        due.dilation = !dilationKnown || dilationNow != dilation;
        if (due.time) time = timeNow, timeKnown = true;
        if (due.dilation) dilation = dilationNow, dilationKnown = true;
        return due;
    }
    void PassHas(uint32_t timeNow) { time = timeNow, timeKnown = true; }
};

enum class Room : uint8_t { Free, Full, Over };
inline Room For(size_t have, size_t most, bool& told) {
    if (have < most) return Room::Free;
    if (told) return Room::Over;
    told = true;
    return Room::Full;
}

}
