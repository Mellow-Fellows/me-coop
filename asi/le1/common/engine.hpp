// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "core/base/engine.hpp"

namespace mecoop {

using FarMoveActorFn = uint32_t(UWorld* world, AActor* actor, FVector const* destination, uint32_t test, uint32_t noCheck,
                                uint32_t attachedMove);
FarMoveActorFn* FarMoveActorTarget();

void SetRooted(UObject* o, bool on);

}
