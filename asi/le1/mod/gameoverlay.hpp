// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

namespace gameoverlay {

bool Install();
void Uninstall();
void FrameStart();
void Command(std::string const& arg);
void FocusPause(std::string const& arg);

}
