// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

#include "core/ui/pointers.hpp"

class UBioSFPanel;

namespace wheellook {

namespace game {
UBioSFPanel* Panel();
}

using pointers::kShepardRgb, pointers::kPlayer2Rgb, pointers::kPlayer3Rgb;
constexpr uint32_t PlayerRgb(int slot) {
    return pointers::Rgb(slot);
}

struct Arrow {
    uint16_t frame = 1;
    uint8_t indicator = 1;
};

struct Look {
    bool wheel = false;
    uint32_t ownRgb = 0;
    bool arrow = false;
    Arrow partner;
    uint32_t arrowRgb = 0;
    bool arrow2 = false;
    Arrow partner2;
    uint32_t arrow2Rgb = 0;
    int shepardPick = -1;
    int playerPick[2] = {-1, -1};
};

bool OwnArrow(Arrow* out);

void Apply(Look const& look);

std::string Status();

void Remove();

void TestTintFail(bool on);

void TestNewMovie();

}
