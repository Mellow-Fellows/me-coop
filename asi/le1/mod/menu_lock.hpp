// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "LESDK/Headers.hpp"
#include "core/ui/gfx.hpp"

namespace menu_lock {

void OnPage(UBioSFHandler_HUD* hud, APawn* pawn, int page);

void FrameStart();

flash::Movie HudMovie();
UBioSFHandler_HUD* HudHandler();

void Uninstall();

}
