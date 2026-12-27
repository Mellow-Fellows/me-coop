// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once
#include <cstdint>

#include "LESDK/Headers.hpp"

namespace riders {

bool FarMove(AActor* actor, FVector const& to, bool attached);

struct Place {
    uint32_t baseKey = 0;
    FVector place{};
};
Place Now(AActor* actor);
bool WorldOf(Place const& at, FVector* world);
bool In(AActor* actor, uint32_t key, FVector* place);
bool Turned(FVector const& world, uint32_t key, FVector* turned);

enum class Put { Moved, Failed, NotHere };
Put Stand(APawn* pawn, Place const& at);
void StepOff(APawn* pawn, uint32_t key = 0);

}
