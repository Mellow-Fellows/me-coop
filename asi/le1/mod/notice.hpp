// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "core/ui/notice.hpp"

namespace notice {

enum class GameNo : unsigned char {
    Silent,
    UnableToStartPower,
    VehicleExitError,
};
void GameRefusal(GameNo feedback, char const* what);
void HeardRefusal(GameNo own, char const* what);

void PlayOwedSounds();

enum class Personal : unsigned char { Loot, Hack };
void Interrupted(Personal what);

}
