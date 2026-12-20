// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

class APawn;

namespace hud_slots {

bool Install();
void Uninstall();

void FrameStart();
void OnMapLoadEntry();
bool MedigelCheckDiffers();
int RoleOf(APawn* pawn);
int ShepardRole();
void Command(std::string const& arg);

}
