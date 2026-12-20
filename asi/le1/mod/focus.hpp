// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

class UObject;
class UFunction;
struct FFrame;

namespace focus {

bool Install();
void Uninstall();
void OnProcessEvent(UObject* self, UFunction* function);
void OnScriptCall(UObject* self, FFrame* stack);
void FrameStart();
void NewSession();

}
