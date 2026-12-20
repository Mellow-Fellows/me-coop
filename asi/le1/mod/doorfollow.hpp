// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

class AActor;
class ABioDoor;
struct FVector;

namespace doorfollow {

bool Install();
void Uninstall();

void NewWorld();
void FrameStart();
void ScriptedChange(AActor* placeable);

int PlaneSide(ABioDoor* door, FVector const& p, float* distance);

void Command(std::string const& arg);

}
