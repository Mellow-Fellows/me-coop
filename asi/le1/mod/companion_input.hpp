// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "LESDK/Headers.hpp"

namespace companion_input {

void OnScriptCall(UObject* self, FFrame* stack);

void FrameStart();

bool ScriptOverride(UObject* self, FFrame* stack, void* result);

void AnsweredCommand();

bool Install();

void SetEnabled(bool enabled);
bool Enabled();

ABioPawn* PossessedCompanion(APlayerController* pc);

void OrderPower(APlayerController* pc, ABioPawn* pawn, SFXName power);

void DrawWeapon(ABioPawn* pawn);

}
