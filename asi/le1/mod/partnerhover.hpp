// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <cstdint>

#include "core/lockstep/record.hpp"

class UBioSFPanel;

namespace partnerhover {

void Own(UBioSFPanel* panel, uint8_t* kind, mecoop::record::ScreenRow* row);
void Partner(int channel, UBioSFPanel* panel, uint8_t kind, mecoop::record::ScreenRow const& row, uint32_t rgb);
void Creation(int channel, UBioSFPanel* panel, float stageX, float stageY, uint32_t rgb);
void OwnFrame(uint32_t rgb);
void Uninstall();

}
