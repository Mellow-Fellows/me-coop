// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

namespace partnerstatus {

void FrameStart();
void OnMapLoadEntry();
void Uninstall();
void Command(std::string const& arg);

}
