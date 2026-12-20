// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

class UObject;
class UAudioDevice;
struct FFrame;

namespace soundprobe {

bool Install();
void OnMapLoadEntry();

void OnScriptCall(UObject* self, FFrame* stack);
void FrameStart();
void Command(std::string const& arg);
UAudioDevice* AudioDevice();
void Uninstall();

}
