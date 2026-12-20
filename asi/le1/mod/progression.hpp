// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "LESDK/Headers.hpp"

namespace progression {

bool Install();
void Uninstall();
void OnScriptCall(UObject* self, FFrame* stack);
void OnScriptReturn(UObject* self, FFrame* stack);
bool ScriptOverride(UObject* self, FFrame* stack, void* result);
void FrameStart();
void NewSession();

}
