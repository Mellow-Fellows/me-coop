// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include "LESDK/Headers.hpp"

namespace useprompt {

bool Talks(ABioPlayerController* pc, AActor* selection);
bool InUseRange(ABioPlayerController* pc, AActor* selection);

bool ShepardOnly(ABioPlayerController* pc, AActor* selection);

UObject* ShepardsUse(ABioArtPlaceable* placeable, bool cached);

void FrameStart();

void Uninstall();

}
