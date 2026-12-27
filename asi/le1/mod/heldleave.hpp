// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <string>

class UBioSFPanel;

namespace heldleave {

void FrameStart();
bool Up();
bool Stands();
bool Holds();
bool TakeHold();
bool Is(UBioSFPanel const* panel);
std::wstring Hint();
void Uninstall();

}
