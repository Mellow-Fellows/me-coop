// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>
#include <string>

namespace travel {

bool Install();
void Uninstall();

void NotePlotWrite();
void OnMapLoadEntry();

void FrameStart();
bool MadeByReplay();
bool Coming();
bool ReplayCalled();

void FollowHost(std::string const& area, std::string const& startPoint, bool skipCall);

}
