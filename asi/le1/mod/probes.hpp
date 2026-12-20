// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

class UObject;
struct FFrame;

namespace probes {

bool Install();
void OnMapLoadEntry();
void OnScriptCall(UObject* self, FFrame* stack);
void FrameStart();

}
