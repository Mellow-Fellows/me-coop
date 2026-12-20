// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

class UObject;
class UFunction;
struct FFrame;

namespace overlay {

void Command(std::string const& arg);

float FrameRate();

bool Install();
bool ScriptOverride(UObject* self, FFrame* stack, void* result);

void FrameStart();

void OnProcessEvent(UObject* self, UFunction* function);

}
