// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

#include "LESDK/Headers.hpp"

namespace hotbar {

bool Install();

void FrameStart();

void OnScriptReturn(UObject* self, FFrame* stack);

void Command(std::string const& arg);

}
