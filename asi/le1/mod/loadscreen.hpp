// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

class UObject;

namespace loadscreen {

void FrameStart();
void OnLoadingMovie(UObject* manager, uintptr_t callerRva, bool after, bool started);
void Uninstall();

bool WaitLine(std::wstring const& text, bool quiet = false);
bool MapLoadScreenUp();
void EndWaitLine();
void LetGo(char const* why);

}
